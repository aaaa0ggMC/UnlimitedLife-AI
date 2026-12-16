#pragma once

#include <algorithm>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <memory_resource>
#include <new>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace alib0 {

    /// 默认高性能哈希器：整型/枚举/指针采用 splitmix64 混合（避免 libstdc++ identity hash 导致的低位聚集），其余类型回退 std::hash
    template<class K>
    struct FlatHash {
        [[nodiscard]] inline constexpr std::size_t operator()(const K& key) const noexcept {
            if constexpr (std::is_integral_v<K> || std::is_enum_v<K>) {
                std::uint64_t x = static_cast<std::uint64_t>(key);
                x += 0x9e3779b97f4a7c15ULL;
                x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
                x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
                return static_cast<std::size_t>(x ^ (x >> 31));
            } else if constexpr (std::is_pointer_v<K>) {
                std::uint64_t x = reinterpret_cast<std::uintptr_t>(key);
                x += 0x9e3779b97f4a7c15ULL;
                x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
                x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
                return static_cast<std::size_t>(x ^ (x >> 31));
            } else {
                return std::hash<K>{}(key);
            }
        }
    };

    /// PMR 开放寻址扁平哈希表（1-byte H2 控制字节 + 连续槽位数组 + 2 的幂容量，零逐节点堆分配）
    /// 注：与标准 unordered_map 不同，rehash 会移动槽位地址；若需要值指针稳定，请配合 alib0::Hive 使用（如 SparseGrid2D）
    template<
        class K,
        class V,
        class Hash = FlatHash<K>,
        class KeyEqual = std::equal_to<K>
    >
    class FlatMap {
    public:
        using key_type = K;
        using mapped_type = V;
        using hasher = Hash;
        using key_equal = KeyEqual;
        using size_type = std::size_t;

        struct value_type {
            K first;
            V second;

            template<class KeyArg, class... ValArgs>
                requires (!std::same_as<std::remove_cvref_t<KeyArg>, value_type>)
            constexpr value_type(KeyArg&& k, ValArgs&&... args)
                : first(std::forward<KeyArg>(k))
                , second(std::forward<ValArgs>(args)...) {}

            value_type(const value_type&) = default;
            value_type(value_type&&) = default;
            value_type& operator=(const value_type&) = default;
            value_type& operator=(value_type&&) = default;
        };

        static constexpr std::uint8_t kCtrlEmpty = 0x00;
        static constexpr std::uint8_t kCtrlDeleted = 0x01;
        static constexpr std::uint8_t kCtrlOccupiedBit = 0x80;
        static constexpr size_type kMinCapacity = 8;

    private:
        template<class H, class Eq>
        static constexpr bool kIsTransparent =
            requires { typename H::is_transparent; typename Eq::is_transparent; };

        [[nodiscard]] static inline constexpr std::uint8_t make_h2(std::size_t h) noexcept {
            const std::uint64_t h64 = static_cast<std::uint64_t>(h);
            return static_cast<std::uint8_t>(kCtrlOccupiedBit | ((h64 >> 57) & 0x7FU));
        }

        [[nodiscard]] static inline constexpr size_type align_up(size_type n, size_type a) noexcept {
            return (n + a - 1) & ~(a - 1);
        }

        [[nodiscard]] static inline constexpr size_type next_pow2(size_type n) noexcept {
            if (n <= kMinCapacity) return kMinCapacity;
            return std::bit_ceil(n);
        }

        [[nodiscard]] static inline constexpr size_type capacity_for_elements(size_type count) {
            if (count == 0) return 0;
            constexpr size_type kMaxElements = (std::numeric_limits<size_type>::max() / 4) - 1;
            if (count > kMaxElements) {
                throw std::length_error("FlatMap capacity overflow");
            }
            // 保持负载率 <= 75%：capacity >= ceil(count * 4 / 3)
            const size_type min_cap = (count * 4 + 2) / 3;
            if (min_cap > (std::numeric_limits<size_type>::max() >> 1)) {
                throw std::length_error("FlatMap power-of-two capacity overflow");
            }
            return next_pow2(min_cap);
        }

        std::pmr::memory_resource* mr_ { std::pmr::get_default_resource() };
        std::byte* raw_ { nullptr };
        std::uint8_t* ctrl_ { nullptr };
        value_type* slots_ { nullptr };
        size_type capacity_ { 0 };
        size_type size_ { 0 };
        size_type tombstones_ { 0 };
        size_type alloc_bytes_ { 0 };
        size_type alloc_align_ { 0 };
        [[no_unique_address]] Hash hash_ {};
        [[no_unique_address]] KeyEqual eq_ {};

        void allocate_table(size_type cap) {
            constexpr size_type slot_align = alignof(value_type);
            const size_type block_align = std::max<size_type>(alignof(std::uint8_t), slot_align);
            if (cap > (std::numeric_limits<size_type>::max() - slot_align) / (sizeof(std::uint8_t) + sizeof(value_type))) {
                throw std::length_error("FlatMap allocation size overflow");
            }
            const size_type slots_off = align_up(cap * sizeof(std::uint8_t), slot_align);
            const size_type total_bytes = slots_off + cap * sizeof(value_type);

            auto* mem = static_cast<std::byte*>(mr_->allocate(total_bytes, block_align));
            raw_ = mem;
            ctrl_ = reinterpret_cast<std::uint8_t*>(mem);
            std::fill_n(ctrl_, cap, kCtrlEmpty);
            slots_ = reinterpret_cast<value_type*>(mem + slots_off);
            capacity_ = cap;
            size_ = 0;
            tombstones_ = 0;
            alloc_bytes_ = total_bytes;
            alloc_align_ = block_align;
        }

        void destroy_all_slots() noexcept {
            if (!ctrl_) return;
            if (size_ > 0) {
                if constexpr (!std::is_trivially_destructible_v<value_type>) {
                    for (size_type i = 0; i < capacity_; ++i) {
                        if ((ctrl_[i] & kCtrlOccupiedBit) != 0) {
                            std::destroy_at(std::launder(slots_ + i));
                        }
                    }
                }
                size_ = 0;
            }
            tombstones_ = 0;
        }

        void deallocate_table() noexcept {
            destroy_all_slots();
            if (raw_) {
                mr_->deallocate(raw_, alloc_bytes_, alloc_align_);
                raw_ = nullptr;
                ctrl_ = nullptr;
                slots_ = nullptr;
                capacity_ = 0;
                alloc_bytes_ = 0;
                alloc_align_ = 0;
            }
        }

        [[nodiscard]] inline bool needs_rehash_for_insert() const noexcept {
            return capacity_ == 0 || (size_ + tombstones_ + 1) * 4 > capacity_ * 3;
        }

        void grow_or_rehash() {
            if (capacity_ == 0) {
                allocate_table(kMinCapacity);
                return;
            }
            // 若墓碑过多但有效元素不到容量的一半，原地同容量重排清理墓碑
            const size_type new_cap = (size_ * 2 < capacity_) ? capacity_ : (capacity_ * 2);
            rehash_internal(new_cap);
        }

        void rehash_internal(size_type new_cap) {
            std::byte* old_raw = raw_;
            std::uint8_t* old_ctrl = ctrl_;
            value_type* old_slots = slots_;
            const size_type old_cap = capacity_;
            const size_type old_size = size_;
            const size_type old_tombstones = tombstones_;
            const size_type old_bytes = alloc_bytes_;
            const size_type old_align = alloc_align_;

            allocate_table(new_cap);

            if (old_raw) {
                constexpr bool kCanMoveSafely =
                    std::is_nothrow_move_constructible_v<value_type> &&
                    noexcept(hash_(std::declval<const K&>()));
                try {
                    const size_type mask = capacity_ - 1;
                    for (size_type i = 0; i < old_cap; ++i) {
                        if ((old_ctrl[i] & kCtrlOccupiedBit) == 0) continue;
                        auto* old_entry = std::launder(old_slots + i);
                        const std::size_t h = hash_(old_entry->first);
                        const std::uint8_t tag = make_h2(h);
                        size_type idx = h & mask;
                        while (ctrl_[idx] != kCtrlEmpty) {
                            idx = (idx + 1) & mask;
                        }
                        if constexpr (kCanMoveSafely || !std::is_copy_constructible_v<value_type>) {
                            std::construct_at(slots_ + idx, std::move(*old_entry));
                        } else {
                            std::construct_at(slots_ + idx, *old_entry);
                        }
                        ctrl_[idx] = tag;
                        ++size_;
                    }
                } catch (...) {
                    // 强异常安全回滚：销毁并释放新表，恢复旧表（可拷贝类型下旧表元素完好无损）
                    deallocate_table();
                    raw_ = old_raw;
                    ctrl_ = old_ctrl;
                    slots_ = old_slots;
                    capacity_ = old_cap;
                    size_ = old_size;
                    tombstones_ = old_tombstones;
                    alloc_bytes_ = old_bytes;
                    alloc_align_ = old_align;
                    throw;
                }

                if constexpr (!std::is_trivially_destructible_v<value_type>) {
                    for (size_type i = 0; i < old_cap; ++i) {
                        if ((old_ctrl[i] & kCtrlOccupiedBit) != 0) {
                            std::destroy_at(std::launder(old_slots + i));
                        }
                    }
                }
                mr_->deallocate(old_raw, old_bytes, old_align);
            }
        }

        template<class KeyLike>
        [[nodiscard]] inline size_type find_index(const KeyLike& key) const {
            if (size_ == 0) return capacity_;
            const std::size_t h = hash_(key);
            const std::uint8_t tag = make_h2(h);
            const size_type mask = capacity_ - 1;
            size_type idx = h & mask;
            while (true) {
                const std::uint8_t c = ctrl_[idx];
                if (c == tag) {
                    const auto* entry = std::launder(slots_ + idx);
                    if (eq_(entry->first, key)) {
                        return idx;
                    }
                } else if (c == kCtrlEmpty) {
                    return capacity_;
                }
                idx = (idx + 1) & mask;
            }
        }

    public:
        template<bool IsConst>
        class IteratorImpl {
        public:
            using iterator_category = std::forward_iterator_tag;
            using iterator_concept = std::forward_iterator_tag;
            using difference_type = std::ptrdiff_t;
            using value_type = FlatMap::value_type;
            using pointer = std::conditional_t<IsConst, const value_type*, value_type*>;
            using reference = std::conditional_t<IsConst, const value_type&, value_type&>;

            IteratorImpl() noexcept = default;
            IteratorImpl(const std::uint8_t* ctrl, pointer slots, size_type cap, size_type idx) noexcept
                : ctrl_(ctrl), slots_(slots), cap_(cap), idx_(idx) {
                advance_to_occupied();
            }

            template<bool OtherConst>
                requires (IsConst && !OtherConst)
            IteratorImpl(const IteratorImpl<OtherConst>& other) noexcept
                : ctrl_(other.ctrl_), slots_(other.slots_), cap_(other.cap_), idx_(other.idx_) {}

            [[nodiscard]] reference operator*() const noexcept {
                return *std::launder(slots_ + idx_);
            }
            [[nodiscard]] pointer operator->() const noexcept {
                return std::launder(slots_ + idx_);
            }

            IteratorImpl& operator++() noexcept {
                ++idx_;
                advance_to_occupied();
                return *this;
            }

            IteratorImpl operator++(int) noexcept {
                IteratorImpl tmp = *this;
                ++(*this);
                return tmp;
            }

            [[nodiscard]] bool operator==(const IteratorImpl& other) const noexcept {
                return idx_ == other.idx_ && ctrl_ == other.ctrl_;
            }

        private:
            friend class FlatMap;
            template<bool> friend class IteratorImpl;

            void advance_to_occupied() noexcept {
                while (idx_ < cap_ && (ctrl_[idx_] & kCtrlOccupiedBit) == 0) {
                    ++idx_;
                }
            }

            const std::uint8_t* ctrl_ { nullptr };
            pointer slots_ { nullptr };
            size_type cap_ { 0 };
            size_type idx_ { 0 };
        };

        using iterator = IteratorImpl<false>;
        using const_iterator = IteratorImpl<true>;

        explicit FlatMap(
            std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
            Hash hash = Hash(),
            KeyEqual eq = KeyEqual()
        ) noexcept
            : mr_(mr ? mr : std::pmr::get_default_resource())
            , hash_(std::move(hash))
            , eq_(std::move(eq)) {}

        explicit FlatMap(
            size_type initial_reserve,
            std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
            Hash hash = Hash(),
            KeyEqual eq = KeyEqual()
        )
            : mr_(mr ? mr : std::pmr::get_default_resource())
            , hash_(std::move(hash))
            , eq_(std::move(eq)) {
            if (initial_reserve > 0) {
                reserve(initial_reserve);
            }
        }

        /// 委托构造保证若拷贝中途抛异常，~FlatMap() 会自动清理已构造槽位并归还原始内存（防泄漏）
        FlatMap(const FlatMap& other)
            requires (std::copy_constructible<K> && std::copy_constructible<V>)
            : FlatMap(other.mr_, other.hash_, other.eq_) {
            if (other.size_ > 0) {
                reserve(other.size_);
                for (const auto& kv : other) {
                    try_emplace(kv.first, kv.second);
                }
            }
        }

        FlatMap(FlatMap&& other) noexcept(
            std::is_nothrow_move_constructible_v<Hash> &&
            std::is_nothrow_move_constructible_v<KeyEqual>
        )
            : mr_(other.mr_)
            , raw_(std::exchange(other.raw_, nullptr))
            , ctrl_(std::exchange(other.ctrl_, nullptr))
            , slots_(std::exchange(other.slots_, nullptr))
            , capacity_(std::exchange(other.capacity_, 0))
            , size_(std::exchange(other.size_, 0))
            , tombstones_(std::exchange(other.tombstones_, 0))
            , alloc_bytes_(std::exchange(other.alloc_bytes_, 0))
            , alloc_align_(std::exchange(other.alloc_align_, 0))
            , hash_(std::move(other.hash_))
            , eq_(std::move(other.eq_)) {}

        FlatMap& operator=(const FlatMap& other)
            requires (std::copy_constructible<K> && std::copy_constructible<V>)
        {
            if (this == &other) return *this;
            clear();
            hash_ = other.hash_;
            eq_ = other.eq_;
            if (other.size_ > 0) {
                reserve(other.size_);
                for (const auto& kv : other) {
                    try_emplace(kv.first, kv.second);
                }
            }
            return *this;
        }

        FlatMap& operator=(FlatMap&& other) noexcept(
            std::is_nothrow_move_assignable_v<Hash> &&
            std::is_nothrow_move_assignable_v<KeyEqual>
        ) {
            if (this == &other) return *this;
            deallocate_table();
            mr_ = other.mr_;
            raw_ = std::exchange(other.raw_, nullptr);
            ctrl_ = std::exchange(other.ctrl_, nullptr);
            slots_ = std::exchange(other.slots_, nullptr);
            capacity_ = std::exchange(other.capacity_, 0);
            size_ = std::exchange(other.size_, 0);
            tombstones_ = std::exchange(other.tombstones_, 0);
            alloc_bytes_ = std::exchange(other.alloc_bytes_, 0);
            alloc_align_ = std::exchange(other.alloc_align_, 0);
            hash_ = std::move(other.hash_);
            eq_ = std::move(other.eq_);
            return *this;
        }

        ~FlatMap() noexcept {
            deallocate_table();
        }

        [[nodiscard]] inline size_type size() const noexcept { return size_; }
        [[nodiscard]] inline bool empty() const noexcept { return size_ == 0; }
        [[nodiscard]] inline size_type capacity() const noexcept { return capacity_; }
        [[nodiscard]] inline std::pmr::memory_resource* memory_resource() const noexcept { return mr_; }

        [[nodiscard]] inline iterator begin() noexcept {
            return iterator(ctrl_, slots_, capacity_, 0);
        }
        [[nodiscard]] inline iterator end() noexcept {
            return iterator(ctrl_, slots_, capacity_, capacity_);
        }
        [[nodiscard]] inline const_iterator begin() const noexcept {
            return const_iterator(ctrl_, slots_, capacity_, 0);
        }
        [[nodiscard]] inline const_iterator end() const noexcept {
            return const_iterator(ctrl_, slots_, capacity_, capacity_);
        }
        [[nodiscard]] inline const_iterator cbegin() const noexcept { return begin(); }
        [[nodiscard]] inline const_iterator cend() const noexcept { return end(); }

        void clear() noexcept {
            destroy_all_slots();
            if (ctrl_) {
                std::fill_n(ctrl_, capacity_, kCtrlEmpty);
            }
        }

        void reserve(size_type expected_count) {
            const size_type req_cap = capacity_for_elements(expected_count);
            if (req_cap > capacity_) {
                rehash_internal(req_cap);
            }
        }

        void rehash(size_type min_capacity) {
            if (min_capacity > (std::numeric_limits<size_type>::max() >> 1)) {
                throw std::length_error("FlatMap::rehash capacity overflow");
            }
            const size_type req_cap = std::max(next_pow2(min_capacity), capacity_for_elements(size_));
            if (req_cap > 0 && req_cap != capacity_) {
                rehash_internal(req_cap);
            }
        }

        [[nodiscard]] inline iterator find(const K& key) {
            const size_type idx = find_index(key);
            return iterator(ctrl_, slots_, capacity_, idx);
        }

        [[nodiscard]] inline const_iterator find(const K& key) const {
            const size_type idx = find_index(key);
            return const_iterator(ctrl_, slots_, capacity_, idx);
        }

        template<class KeyLike>
            requires (kIsTransparent<Hash, KeyEqual>)
        [[nodiscard]] inline iterator find(const KeyLike& key) {
            const size_type idx = find_index(key);
            return iterator(ctrl_, slots_, capacity_, idx);
        }

        template<class KeyLike>
            requires (kIsTransparent<Hash, KeyEqual>)
        [[nodiscard]] inline const_iterator find(const KeyLike& key) const {
            const size_type idx = find_index(key);
            return const_iterator(ctrl_, slots_, capacity_, idx);
        }

        [[nodiscard]] inline bool contains(const K& key) const {
            return find_index(key) != capacity_;
        }

        template<class KeyLike>
            requires (kIsTransparent<Hash, KeyEqual>)
        [[nodiscard]] inline bool contains(const KeyLike& key) const {
            return find_index(key) != capacity_;
        }

        /// 高频快速查找：直接返回 V*（未命中返回 nullptr），避开迭代器构造开销
        [[nodiscard]] inline V* find_ptr(const K& key) {
            const size_type idx = find_index(key);
            return idx != capacity_ ? &std::launder(slots_ + idx)->second : nullptr;
        }

        [[nodiscard]] inline const V* find_ptr(const K& key) const {
            const size_type idx = find_index(key);
            return idx != capacity_ ? &std::launder(slots_ + idx)->second : nullptr;
        }

        template<class KeyLike>
            requires (kIsTransparent<Hash, KeyEqual>)
        [[nodiscard]] inline V* find_ptr(const KeyLike& key) {
            const size_type idx = find_index(key);
            return idx != capacity_ ? &std::launder(slots_ + idx)->second : nullptr;
        }

        template<class KeyLike>
            requires (kIsTransparent<Hash, KeyEqual>)
        [[nodiscard]] inline const V* find_ptr(const KeyLike& key) const {
            const size_type idx = find_index(key);
            return idx != capacity_ ? &std::launder(slots_ + idx)->second : nullptr;
        }

        template<class KeyArg, class... Args>
        std::pair<iterator, bool> try_emplace(KeyArg&& key, Args&&... args) {
            if (needs_rehash_for_insert()) {
                // 避免重复键触发无效 rehash：若表非空先快速检查是否已存在
                if (size_ > 0) {
                    const size_type existing = find_index(key);
                    if (existing != capacity_) {
                        return { iterator(ctrl_, slots_, capacity_, existing), false };
                    }
                }
                grow_or_rehash();
            }
            const std::size_t h = hash_(key);
            const std::uint8_t tag = make_h2(h);
            const size_type mask = capacity_ - 1;
            size_type idx = h & mask;
            size_type first_deleted = capacity_;

            while (true) {
                const std::uint8_t c = ctrl_[idx];
                if (c == tag) {
                    auto* entry = std::launder(slots_ + idx);
                    if (eq_(entry->first, key)) {
                        return { iterator(ctrl_, slots_, capacity_, idx), false };
                    }
                } else if (c == kCtrlEmpty) {
                    const size_type dst = (first_deleted != capacity_) ? first_deleted : idx;
                    std::construct_at(
                        slots_ + dst,
                        std::forward<KeyArg>(key),
                        std::forward<Args>(args)...
                    );
                    if (first_deleted != capacity_) {
                        --tombstones_;
                    }
                    ctrl_[dst] = tag;
                    ++size_;
                    return { iterator(ctrl_, slots_, capacity_, dst), true };
                } else if (c == kCtrlDeleted && first_deleted == capacity_) {
                    first_deleted = idx;
                }
                idx = (idx + 1) & mask;
            }
        }

        template<class KeyArg, class ValArg>
        std::pair<iterator, bool> insert_or_assign(KeyArg&& key, ValArg&& val) {
            auto [it, inserted] = try_emplace(std::forward<KeyArg>(key), std::forward<ValArg>(val));
            if (!inserted) {
                it->second = std::forward<ValArg>(val);
            }
            return { it, inserted };
        }

        V& operator[](const K& key) {
            auto [it, _] = try_emplace(key);
            return it->second;
        }

        V& operator[](K&& key) {
            auto [it, _] = try_emplace(std::move(key));
            return it->second;
        }

        bool erase(const K& key) {
            const size_type idx = find_index(key);
            if (idx == capacity_) return false;
            erase_at_index(idx);
            return true;
        }

        template<class KeyLike>
            requires (
                kIsTransparent<Hash, KeyEqual> &&
                !std::convertible_to<KeyLike, iterator> &&
                !std::convertible_to<KeyLike, const_iterator>
            )
        bool erase(const KeyLike& key) {
            const size_type idx = find_index(key);
            if (idx == capacity_) return false;
            erase_at_index(idx);
            return true;
        }

        /// 单次探测删除并取出值（供 SparseGrid2D 等索引表避免 find + erase 双重探测）
        [[nodiscard]] std::optional<V> take(const K& key) {
            const size_type idx = find_index(key);
            if (idx == capacity_) return std::nullopt;
            V out = std::move(std::launder(slots_ + idx)->second);
            erase_at_index(idx);
            return out;
        }

        iterator erase(const_iterator pos) noexcept {
            if (pos.idx_ >= capacity_ || (ctrl_[pos.idx_] & kCtrlOccupiedBit) == 0) {
                return end();
            }
            const size_type next_idx = pos.idx_ + 1;
            erase_at_index(pos.idx_);
            return iterator(ctrl_, slots_, capacity_, next_idx);
        }

    private:
        inline void erase_at_index(size_type idx) noexcept {
            if constexpr (!std::is_trivially_destructible_v<value_type>) {
                std::destroy_at(std::launder(slots_ + idx));
            }
            ctrl_[idx] = kCtrlDeleted;
            --size_;
            ++tombstones_;
        }
    };

} // namespace alib0

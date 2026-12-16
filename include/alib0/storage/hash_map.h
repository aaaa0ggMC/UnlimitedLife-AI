#pragma once

#include <alib0/storage/common.h>
#include <alib0/storage/flat_map.h>
#include <alib0/storage/hive.h>

#include <algorithm>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <memory_resource>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace alib0 {

    /// HashMap 默认 Hive 元素容器块策略（首块 16 槽，大表最高 2048 槽/块）
    inline constexpr HiveOptions hash_map_default_hive_options {
        .min_block_words = 1,
        .max_block_words = 32,
        .trim_empty_blocks = true,
        .min_block_slots = 16
    };

    template<class T>
    using DefaultHashMapHive = Hive<T, hash_map_default_hive_options>;

    /// 分离式高性能哈希表：开放寻址紧凑索引表（1-byte H2 控制字节） + 可插拔元素容器 ElementCont
    /// - 当 is_stable_address_v<ElementCont<...>> == true（默认 Hive）：
    ///     索引表存储 Entry*（8B），键为 const K 防篡改，插入/rehash 永不失效 V*/V&，不搬移 K/V
    /// - 当 is_stable_address_v<ElementCont<...>> == false（如 std::pmr::vector / std::vector）：
    ///     索引表存储 uint32_t 紧凑序号（4B），删除采用 O(1) swap-and-pop，遍历为纯连续数组扫描
    template<
        class K,
        class V,
        class Hash = FlatHash<K>,
        class KeyEqual = std::equal_to<K>,
        template<class> class ElementCont = DefaultHashMapHive
    >
    class HashMap {
    public:
        using key_type = K;
        using mapped_type = V;
        using hasher = Hash;
        using key_equal = KeyEqual;
        using size_type = std::size_t;

        static constexpr bool stable_address = is_stable_address_v<ElementCont<int>>;
        using stored_key_type = std::conditional_t<stable_address, const K, K>;

        struct value_type {
            stored_key_type first;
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

        using element_container_type = ElementCont<value_type>;
        using slot_ref_type = std::conditional_t<stable_address, value_type*, std::uint32_t>;

        using iterator = typename element_container_type::iterator;
        using const_iterator = typename element_container_type::const_iterator;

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
                throw std::length_error("HashMap capacity overflow");
            }
            const size_type min_cap = (count * 4 + 2) / 3;
            if (min_cap > (std::numeric_limits<size_type>::max() >> 1)) {
                throw std::length_error("HashMap power-of-two capacity overflow");
            }
            return next_pow2(min_cap);
        }

        static element_container_type make_elements(std::pmr::memory_resource* mr) {
            if constexpr (std::constructible_from<element_container_type, std::pmr::memory_resource*>) {
                return element_container_type(mr);
            } else {
                return element_container_type();
            }
        }

        std::pmr::memory_resource* mr_ { std::pmr::get_default_resource() };
        element_container_type elements_;
        std::byte* raw_ { nullptr };
        std::uint8_t* ctrl_ { nullptr };
        slot_ref_type* refs_ { nullptr };
        size_type capacity_ { 0 };
        size_type size_ { 0 };
        size_type tombstones_ { 0 };
        size_type alloc_bytes_ { 0 };
        size_type alloc_align_ { 0 };
        [[no_unique_address]] Hash hash_ {};
        [[no_unique_address]] KeyEqual eq_ {};

        [[nodiscard]] inline value_type* deref(slot_ref_type ref) noexcept {
            if constexpr (stable_address) {
                return ref;
            } else {
                return &elements_[ref];
            }
        }

        [[nodiscard]] inline const value_type* deref(slot_ref_type ref) const noexcept {
            if constexpr (stable_address) {
                return ref;
            } else {
                return &elements_[ref];
            }
        }

        void allocate_index(size_type cap) {
            constexpr size_type ref_align = alignof(slot_ref_type);
            const size_type block_align = std::max<size_type>(alignof(std::uint8_t), ref_align);
            if (cap > (std::numeric_limits<size_type>::max() - ref_align) / (sizeof(std::uint8_t) + sizeof(slot_ref_type))) {
                throw std::length_error("HashMap index allocation overflow");
            }
            const size_type refs_off = align_up(cap * sizeof(std::uint8_t), ref_align);
            const size_type total_bytes = refs_off + cap * sizeof(slot_ref_type);

            auto* mem = static_cast<std::byte*>(mr_->allocate(total_bytes, block_align));
            raw_ = mem;
            ctrl_ = reinterpret_cast<std::uint8_t*>(mem);
            std::fill_n(ctrl_, cap, kCtrlEmpty);
            refs_ = reinterpret_cast<slot_ref_type*>(mem + refs_off);
            capacity_ = cap;
            tombstones_ = 0;
            alloc_bytes_ = total_bytes;
            alloc_align_ = block_align;
        }

        void deallocate_index() noexcept {
            if (raw_) {
                mr_->deallocate(raw_, alloc_bytes_, alloc_align_);
                raw_ = nullptr;
                ctrl_ = nullptr;
                refs_ = nullptr;
                capacity_ = 0;
                tombstones_ = 0;
                alloc_bytes_ = 0;
                alloc_align_ = 0;
            }
        }

        [[nodiscard]] inline bool needs_rehash_for_insert() const noexcept {
            return capacity_ == 0 || (size_ + tombstones_ + 1) * 4 > capacity_ * 3;
        }

        void grow_or_rehash() {
            if (capacity_ == 0) {
                allocate_index(kMinCapacity);
                return;
            }
            const size_type new_cap = (size_ * 2 < capacity_) ? capacity_ : (capacity_ * 2);
            rehash_internal(new_cap);
        }

        void rehash_internal(size_type new_cap) {
            std::byte* old_raw = raw_;
            std::uint8_t* old_ctrl = ctrl_;
            slot_ref_type* old_refs = refs_;
            const size_type old_cap = capacity_;
            const size_type old_tombstones = tombstones_;
            const size_type old_bytes = alloc_bytes_;
            const size_type old_align = alloc_align_;

            allocate_index(new_cap);

            if (old_raw) {
                try {
                    const size_type mask = capacity_ - 1;
                    for (size_type i = 0; i < old_cap; ++i) {
                        if ((old_ctrl[i] & kCtrlOccupiedBit) == 0) continue;
                        const slot_ref_type ref = old_refs[i];
                        const value_type* entry = deref(ref);
                        const std::size_t h = hash_(entry->first);
                        const std::uint8_t tag = make_h2(h);
                        size_type idx = h & mask;
                        while (ctrl_[idx] != kCtrlEmpty) {
                            idx = (idx + 1) & mask;
                        }
                        ctrl_[idx] = tag;
                        refs_[idx] = ref;
                    }
                } catch (...) {
                    // 强异常安全回滚：释放新索引表并恢复旧索引表
                    deallocate_index();
                    raw_ = old_raw;
                    ctrl_ = old_ctrl;
                    refs_ = old_refs;
                    capacity_ = old_cap;
                    tombstones_ = old_tombstones;
                    alloc_bytes_ = old_bytes;
                    alloc_align_ = old_align;
                    throw;
                }
                mr_->deallocate(old_raw, old_bytes, old_align);
            }
        }

        template<class KeyLike>
        [[nodiscard]] inline size_type find_bucket(const KeyLike& key) const {
            if (size_ == 0) return capacity_;
            const std::size_t h = hash_(key);
            const std::uint8_t tag = make_h2(h);
            const size_type mask = capacity_ - 1;
            size_type idx = h & mask;
            while (true) {
                const std::uint8_t c = ctrl_[idx];
                if (c == tag) {
                    const value_type* entry = deref(refs_[idx]);
                    if (eq_(entry->first, key)) {
                        return idx;
                    }
                } else if (c == kCtrlEmpty) {
                    return capacity_;
                }
                idx = (idx + 1) & mask;
            }
        }

        template<class KeyArg, class... Args>
        slot_ref_type emplace_element(KeyArg&& key, Args&&... args) {
            if constexpr (stable_address) {
                auto it = elements_.emplace(std::forward<KeyArg>(key), std::forward<Args>(args)...);
                return &(*it);
            } else {
                if (elements_.size() >= std::numeric_limits<std::uint32_t>::max()) {
                    throw std::length_error("HashMap<vector> exceeded uint32_t index limit");
                }
                const std::uint32_t elem_idx = static_cast<std::uint32_t>(elements_.size());
                elements_.emplace_back(std::forward<KeyArg>(key), std::forward<Args>(args)...);
                return elem_idx;
            }
        }

        void erase_at_bucket(size_type bucket_idx) {
            const slot_ref_type ref = refs_[bucket_idx];

            if constexpr (stable_address) {
                ctrl_[bucket_idx] = kCtrlDeleted;
                --size_;
                ++tombstones_;
                elements_.erase_ptr(ref, Reporter::silent());
            } else {
                const std::uint32_t last_idx = static_cast<std::uint32_t>(elements_.size() - 1);
                size_type last_bucket = capacity_;
                if (ref != last_idx) {
                    // 先完成所有可能抛异常的哈希查找（并带步数上限防止无限循环），再提交状态
                    const std::size_t h = hash_(elements_[last_idx].first);
                    const std::uint8_t tag = make_h2(h);
                    const size_type mask = capacity_ - 1;
                    size_type idx = h & mask;
                    for (size_type step = 0; step < capacity_; ++step) {
                        const std::uint8_t c = ctrl_[idx];
                        if (c == tag && refs_[idx] == last_idx) {
                            last_bucket = idx;
                            break;
                        }
                        if (c == kCtrlEmpty) {
                            break;
                        }
                        idx = (idx + 1) & mask;
                    }

                    if constexpr (std::is_move_assignable_v<value_type>) {
                        elements_[ref] = std::move(elements_[last_idx]);
                    } else if constexpr (std::is_copy_assignable_v<value_type>) {
                        elements_[ref] = elements_[last_idx];
                    } else {
                        static_assert(
                            std::is_nothrow_move_constructible_v<value_type>,
                            "HashMap<vector>: non-assignable K/V must be nothrow-move-constructible for swap-and-pop"
                        );
                        std::destroy_at(&elements_[ref]);
                        std::construct_at(&elements_[ref], std::move(elements_[last_idx]));
                    }
                    if (last_bucket != capacity_) {
                        refs_[last_bucket] = ref;
                    }
                }
                ctrl_[bucket_idx] = kCtrlDeleted;
                --size_;
                ++tombstones_;
                elements_.pop_back();
            }
        }

    public:
        explicit HashMap(
            std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
            Hash hash = Hash(),
            KeyEqual eq = KeyEqual()
        )
            : mr_(mr ? mr : std::pmr::get_default_resource())
            , elements_(make_elements(mr_))
            , hash_(std::move(hash))
            , eq_(std::move(eq)) {}

        explicit HashMap(
            size_type initial_reserve,
            std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
            Hash hash = Hash(),
            KeyEqual eq = KeyEqual()
        )
            : mr_(mr ? mr : std::pmr::get_default_resource())
            , elements_(make_elements(mr_))
            , hash_(std::move(hash))
            , eq_(std::move(eq)) {
            if (initial_reserve > 0) {
                reserve(initial_reserve);
            }
        }

        /// 委托构造保证若拷贝中途抛异常，~HashMap() 自动清理已构造元素与原始索引内存（防泄漏）
        /// 注：不对拷贝构造施加前置 `std::copy_constructible<V>` 约束，以兼容自引用递归类型（如 `struct Entry { HashMap<string, Entry> subs; }`）
        HashMap(const HashMap& other)
            : HashMap(other, other.mr_) {}

        HashMap(const HashMap& other, std::pmr::memory_resource* mr)
            : HashMap(mr ? mr : other.mr_, other.hash_, other.eq_) {
            if (other.size_ > 0) {
                reserve(other.size_);
                for (const auto& kv : other.elements_) {
                    try_emplace(kv.first, kv.second);
                }
            }
        }

        HashMap(HashMap&& other, std::pmr::memory_resource* mr)
            : HashMap(mr ? mr : other.mr_, other.hash_, other.eq_) {
            if (mr_ == other.mr_) {
                *this = std::move(other);
            } else if (other.size_ > 0) {
                reserve(other.size_);
                for (auto& kv : other.elements_) {
                    if constexpr (stable_address) {
                        try_emplace(kv.first, std::move(kv.second));
                    } else {
                        try_emplace(std::move(kv.first), std::move(kv.second));
                    }
                }
                other.clear();
            }
        }

        HashMap& operator=(const HashMap& other) {
            if (this == &other) return *this;
            clear();
            hash_ = other.hash_;
            eq_ = other.eq_;
            if (other.size_ > 0) {
                reserve(other.size_);
                for (const auto& kv : other.elements_) {
                    try_emplace(kv.first, kv.second);
                }
            }
            return *this;
        }

        HashMap(HashMap&& other) noexcept(
            std::is_nothrow_move_constructible_v<element_container_type> &&
            std::is_nothrow_move_constructible_v<Hash> &&
            std::is_nothrow_move_constructible_v<KeyEqual>
        )
            : mr_(other.mr_)
            , elements_(std::move(other.elements_))
            , raw_(std::exchange(other.raw_, nullptr))
            , ctrl_(std::exchange(other.ctrl_, nullptr))
            , refs_(std::exchange(other.refs_, nullptr))
            , capacity_(std::exchange(other.capacity_, 0))
            , size_(std::exchange(other.size_, 0))
            , tombstones_(std::exchange(other.tombstones_, 0))
            , alloc_bytes_(std::exchange(other.alloc_bytes_, 0))
            , alloc_align_(std::exchange(other.alloc_align_, 0))
            , hash_(std::move(other.hash_))
            , eq_(std::move(other.eq_)) {}

        /// 移动赋值：
        /// - 当同 memory_resource 或稳定地址后端（Hive 支持接管 resource）时，O(1) 零分配接管；
        /// - 当非稳定地址 PMR 后端（如 std::pmr::vector）跨不同 memory_resource 时，保留当前 mr_ 并事务式迁入，避免跨资源混用、源表半残与 terminate
        HashMap& operator=(HashMap&& other) noexcept(
            stable_address &&
            std::is_nothrow_move_assignable_v<element_container_type> &&
            std::is_nothrow_move_assignable_v<Hash> &&
            std::is_nothrow_move_assignable_v<KeyEqual>
        ) {
            if (this == &other) return *this;
            if constexpr (!stable_address) {
                if (mr_ != other.mr_) {
                    HashMap tmp(mr_, other.hash_, other.eq_);
                    if (other.size_ > 0) {
                        tmp.reserve(other.size_);
                        for (auto& kv : other.elements_) {
                            if constexpr (std::is_nothrow_move_constructible_v<K> &&
                                          std::is_nothrow_move_constructible_v<V>) {
                                tmp.try_emplace(std::move(kv.first), std::move(kv.second));
                            } else if constexpr (std::copy_constructible<K> && std::copy_constructible<V>) {
                                tmp.try_emplace(kv.first, kv.second);
                            } else {
                                tmp.try_emplace(std::move(kv.first), std::move(kv.second));
                            }
                        }
                    }
                    *this = std::move(tmp); // 同 mr_，O(1) 接管
                    other.clear();
                    return *this;
                }
            }
            deallocate_index();
            mr_ = other.mr_;
            elements_ = std::move(other.elements_);
            raw_ = std::exchange(other.raw_, nullptr);
            ctrl_ = std::exchange(other.ctrl_, nullptr);
            refs_ = std::exchange(other.refs_, nullptr);
            capacity_ = std::exchange(other.capacity_, 0);
            size_ = std::exchange(other.size_, 0);
            tombstones_ = std::exchange(other.tombstones_, 0);
            alloc_bytes_ = std::exchange(other.alloc_bytes_, 0);
            alloc_align_ = std::exchange(other.alloc_align_, 0);
            hash_ = std::move(other.hash_);
            eq_ = std::move(other.eq_);
            return *this;
        }

        ~HashMap() noexcept {
            deallocate_index();
        }

        [[nodiscard]] inline size_type size() const noexcept { return size_; }
        [[nodiscard]] inline bool empty() const noexcept { return size_ == 0; }
        [[nodiscard]] inline size_type bucket_capacity() const noexcept { return capacity_; }
        [[nodiscard]] inline std::pmr::memory_resource* memory_resource() const noexcept { return mr_; }
        [[nodiscard]] inline const element_container_type& elements() const noexcept { return elements_; }

        [[nodiscard]] inline iterator begin() noexcept { return elements_.begin(); }
        [[nodiscard]] inline iterator end() noexcept { return elements_.end(); }
        [[nodiscard]] inline const_iterator begin() const noexcept { return elements_.begin(); }
        [[nodiscard]] inline const_iterator end() const noexcept { return elements_.end(); }
        [[nodiscard]] inline const_iterator cbegin() const noexcept { return elements_.cbegin(); }
        [[nodiscard]] inline const_iterator cend() const noexcept { return elements_.cend(); }

        template<class Fn>
        inline void for_each(Fn&& fn) {
            if constexpr (requires { elements_.for_each(std::forward<Fn>(fn)); }) {
                elements_.for_each(std::forward<Fn>(fn));
            } else {
                for (auto& kv : elements_) {
                    fn(kv);
                }
            }
        }

        template<class Fn>
        inline void for_each(Fn&& fn) const {
            if constexpr (requires { elements_.for_each(std::forward<Fn>(fn)); }) {
                elements_.for_each(std::forward<Fn>(fn));
            } else {
                for (const auto& kv : elements_) {
                    fn(kv);
                }
            }
        }

        void clear() noexcept {
            elements_.clear();
            size_ = 0;
            tombstones_ = 0;
            if (ctrl_) {
                std::fill_n(ctrl_, capacity_, kCtrlEmpty);
            }
        }

        /// 清空所有元素但同时保留索引表与元素容器容量（Hive 后端保留已分配块，适合每帧重建）
        void clear_keep_capacity() noexcept {
            if constexpr (requires { elements_.clear_keep_capacity(); }) {
                elements_.clear_keep_capacity();
            } else {
                elements_.clear();
            }
            size_ = 0;
            tombstones_ = 0;
            if (ctrl_) {
                std::fill_n(ctrl_, capacity_, kCtrlEmpty);
            }
        }

        void reserve(size_type expected_count) {
            if constexpr (requires { elements_.reserve(expected_count); }) {
                elements_.reserve(expected_count);
            }
            const size_type req_cap = capacity_for_elements(expected_count);
            if (req_cap > capacity_) {
                rehash_internal(req_cap);
            }
        }

        [[nodiscard]] inline V* find_ptr(const K& key) {
            const size_type idx = find_bucket(key);
            return idx != capacity_ ? &deref(refs_[idx])->second : nullptr;
        }

        [[nodiscard]] inline const V* find_ptr(const K& key) const {
            const size_type idx = find_bucket(key);
            return idx != capacity_ ? &deref(refs_[idx])->second : nullptr;
        }

        template<class KeyLike>
            requires (kIsTransparent<Hash, KeyEqual>)
        [[nodiscard]] inline V* find_ptr(const KeyLike& key) {
            const size_type idx = find_bucket(key);
            return idx != capacity_ ? &deref(refs_[idx])->second : nullptr;
        }

        template<class KeyLike>
            requires (kIsTransparent<Hash, KeyEqual>)
        [[nodiscard]] inline const V* find_ptr(const KeyLike& key) const {
            const size_type idx = find_bucket(key);
            return idx != capacity_ ? &deref(refs_[idx])->second : nullptr;
        }

        [[nodiscard]] inline bool contains(const K& key) const {
            return find_bucket(key) != capacity_;
        }

        template<class KeyLike>
            requires (kIsTransparent<Hash, KeyEqual>)
        [[nodiscard]] inline bool contains(const KeyLike& key) const {
            return find_bucket(key) != capacity_;
        }

        [[nodiscard]] inline size_type count(const K& key) const {
            return contains(key) ? 1u : 0u;
        }

        template<class KeyLike>
            requires (kIsTransparent<Hash, KeyEqual>)
        [[nodiscard]] inline size_type count(const KeyLike& key) const {
            return contains(key) ? 1u : 0u;
        }

        [[nodiscard]] inline iterator find(const K& key) {
            const size_type idx = find_bucket(key);
            if (idx == capacity_) return end();
            return ref_to_iterator(refs_[idx]);
        }

        [[nodiscard]] inline const_iterator find(const K& key) const {
            const size_type idx = find_bucket(key);
            if (idx == capacity_) return end();
            return ref_to_const_iterator(refs_[idx]);
        }

        template<class KeyLike>
            requires (kIsTransparent<Hash, KeyEqual>)
        [[nodiscard]] inline iterator find(const KeyLike& key) {
            const size_type idx = find_bucket(key);
            if (idx == capacity_) return end();
            return ref_to_iterator(refs_[idx]);
        }

        template<class KeyLike>
            requires (kIsTransparent<Hash, KeyEqual>)
        [[nodiscard]] inline const_iterator find(const KeyLike& key) const {
            const size_type idx = find_bucket(key);
            if (idx == capacity_) return end();
            return ref_to_const_iterator(refs_[idx]);
        }

        template<class KeyArg, class... Args>
        inline std::pair<V*, bool> emplace(KeyArg&& key, Args&&... args) {
            return try_emplace(std::forward<KeyArg>(key), std::forward<Args>(args)...);
        }

    private:
        [[nodiscard]] inline iterator ref_to_iterator(slot_ref_type ref) noexcept {
            if constexpr (stable_address) {
                return elements_.get_iterator(ref);
            } else {
                return elements_.begin() + static_cast<std::ptrdiff_t>(ref);
            }
        }

        [[nodiscard]] inline const_iterator ref_to_const_iterator(slot_ref_type ref) const noexcept {
            if constexpr (stable_address) {
                return elements_.get_iterator(ref);
            } else {
                return elements_.cbegin() + static_cast<std::ptrdiff_t>(ref);
            }
        }

    public:

        template<class KeyArg, class... Args>
        std::pair<V*, bool> try_emplace(KeyArg&& key, Args&&... args) {
            if (needs_rehash_for_insert()) {
                // 避免重复键在满载时触发无效 rehash
                if (size_ > 0) {
                    const size_type existing = find_bucket(key);
                    if (existing != capacity_) {
                        return { &deref(refs_[existing])->second, false };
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
                    value_type* entry = deref(refs_[idx]);
                    if (eq_(entry->first, key)) {
                        return { &entry->second, false };
                    }
                } else if (c == kCtrlEmpty) {
                    const size_type dst = (first_deleted != capacity_) ? first_deleted : idx;
                    const slot_ref_type ref = emplace_element(
                        std::forward<KeyArg>(key),
                        std::forward<Args>(args)...
                    );
                    if (first_deleted != capacity_) {
                        --tombstones_;
                    }
                    ctrl_[dst] = tag;
                    refs_[dst] = ref;
                    ++size_;
                    return { &deref(ref)->second, true };
                } else if (c == kCtrlDeleted && first_deleted == capacity_) {
                    first_deleted = idx;
                }
                idx = (idx + 1) & mask;
            }
        }

        template<class KeyArg, class ValArg>
        std::pair<V*, bool> insert_or_assign(KeyArg&& key, ValArg&& val) {
            auto [ptr, inserted] = try_emplace(std::forward<KeyArg>(key), std::forward<ValArg>(val));
            if (!inserted) {
                *ptr = std::forward<ValArg>(val);
            }
            return { ptr, inserted };
        }

        V& operator[](const K& key) {
            auto [ptr, _] = try_emplace(key);
            return *ptr;
        }

        V& operator[](K&& key) {
            auto [ptr, _] = try_emplace(std::move(key));
            return *ptr;
        }

        bool erase(const K& key) {
            const size_type idx = find_bucket(key);
            if (idx == capacity_) return false;
            erase_at_bucket(idx);
            return true;
        }

        template<class KeyLike>
            requires (kIsTransparent<Hash, KeyEqual>)
        bool erase(const KeyLike& key) {
            const size_type idx = find_bucket(key);
            if (idx == capacity_) return false;
            erase_at_bucket(idx);
            return true;
        }
    };

} // namespace alib0

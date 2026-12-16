#pragma once

#include <alib0/error.h>

#include <algorithm>
#include <bit>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <memory_resource>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace alib0 {

    /// Hive 错误码（以 ErrorXX 命名便于补全）
    enum class ErrorHive : std::int64_t {
        Ok = 0,
        InvalidIterator = 3001,
        PointerNotFound = 3002
    };

    /// Hive 编译期策略配置（NTTP）
    struct HiveOptions {
        std::size_t min_block_words = 1;  ///< 最小块 word 数（1 word = 64 槽）
        std::size_t max_block_words = 64; ///< 最大块 word 数（64 words = 4096 槽；与 min 相等即固定块大小）
        bool trim_empty_blocks = true;    ///< 块完全清空时是否归还给 memory_resource（至少保留 1 块避免抖动）
        std::size_t min_block_slots = 0;  ///< 首块槽位上限（0 表示按 min_block_words*64；设 8/16 可大幅降低小对象内存开销）
    };

    namespace internal {

        template<class T>
        struct HiveBlock {
            using word_t = std::uint64_t;
            static constexpr std::size_t kBitsPerWord = sizeof(word_t) * CHAR_BIT;
            static constexpr std::size_t kWordShift = 6;
            static constexpr std::size_t kBitMask = kBitsPerWord - 1;

            HiveBlock* prev = nullptr;
            HiveBlock* next = nullptr;
            HiveBlock* free_prev = nullptr;
            HiveBlock* free_next = nullptr;
            word_t* masks = nullptr;
            std::byte* slots_raw = nullptr;
            std::size_t word_count = 0;
            std::size_t capacity = 0;
            std::size_t occupied = 0;
            std::size_t scan_word_hint = 0;
            std::size_t alloc_bytes = 0;
            std::size_t alloc_align = 0;
            bool in_free_list = false;
            bool is_sentinel = false;

            static inline std::size_t align_up(std::size_t offset, std::size_t alignment) noexcept {
                return (offset + alignment - 1) & ~(alignment - 1);
            }

            static inline HiveBlock* allocate(
                std::pmr::memory_resource* mr,
                std::size_t words,
                std::size_t cap_override = 0
            ) {
                constexpr std::size_t kMaxSize = std::numeric_limits<std::size_t>::max();
                if (words == 0 || words > kMaxSize / kBitsPerWord) {
                    throw std::length_error("HiveBlock word count overflow");
                }
                const std::size_t max_cap = words * kBitsPerWord;
                const std::size_t cap = (cap_override > 0 && cap_override < max_cap)
                    ? cap_override
                    : max_cap;
                constexpr std::size_t slot_align = alignof(T);
                constexpr std::size_t slot_stride = align_up_constexpr(sizeof(T), slot_align);
                const std::size_t block_align = std::max({alignof(HiveBlock), alignof(word_t), slot_align});

                const std::size_t masks_off = align_up(sizeof(HiveBlock), alignof(word_t));
                const std::size_t masks_bytes = words * sizeof(word_t);
                if (masks_bytes > kMaxSize - masks_off - slot_align) {
                    throw std::length_error("HiveBlock metadata size overflow");
                }
                const std::size_t slots_off = align_up(masks_off + masks_bytes, slot_align);
                if (cap > (kMaxSize - slots_off) / slot_stride) {
                    throw std::length_error("HiveBlock allocation byte size overflow");
                }
                const std::size_t total_bytes = slots_off + cap * slot_stride;

                auto* base = static_cast<std::byte*>(mr->allocate(total_bytes, block_align));
                auto* blk = std::construct_at(reinterpret_cast<HiveBlock*>(base));
                blk->masks = reinterpret_cast<word_t*>(base + masks_off);
                std::fill_n(blk->masks, words, word_t{0});
                blk->slots_raw = base + slots_off;
                blk->word_count = words;
                blk->capacity = cap;
                blk->alloc_bytes = total_bytes;
                blk->alloc_align = block_align;
                return blk;
            }

            static constexpr std::size_t align_up_constexpr(std::size_t n, std::size_t a) noexcept {
                return (n + a - 1) & ~(a - 1);
            }

            static constexpr std::size_t slot_stride() noexcept {
                return align_up_constexpr(sizeof(T), alignof(T));
            }

            static inline void deallocate(std::pmr::memory_resource* mr, HiveBlock* blk) noexcept {
                const std::size_t bytes = blk->alloc_bytes;
                const std::size_t align = blk->alloc_align;
                std::destroy_at(blk);
                mr->deallocate(blk, bytes, align);
            }

            [[nodiscard]] inline T* slot_ptr(std::size_t idx) noexcept {
                return std::launder(reinterpret_cast<T*>(slots_raw + idx * slot_stride()));
            }

            [[nodiscard]] inline const T* slot_ptr(std::size_t idx) const noexcept {
                return std::launder(reinterpret_cast<const T*>(slots_raw + idx * slot_stride()));
            }

            [[nodiscard]] inline bool test(std::size_t idx) const noexcept {
                return ((masks[idx >> kWordShift] >> (idx & kBitMask)) & word_t{1}) != 0;
            }

            inline void set(std::size_t idx) noexcept {
                masks[idx >> kWordShift] |= (word_t{1} << (idx & kBitMask));
            }

            inline void reset(std::size_t idx) noexcept {
                masks[idx >> kWordShift] &= ~(word_t{1} << (idx & kBitMask));
            }

            /// 查找 >= start_pos 的第一个已占用槽位；若无返回 capacity
            [[nodiscard]] inline std::size_t find_next_occupied(std::size_t start_pos) const noexcept {
                if (start_pos >= capacity) {
                    return capacity;
                }
                std::size_t w = start_pos >> kWordShift;
                const std::size_t off = start_pos & kBitMask;
                word_t cur = masks[w] & (~word_t{0} << off);
                while (true) {
                    if (cur != 0) {
                        return (w << kWordShift) + static_cast<std::size_t>(std::countr_zero(cur));
                    }
                    if (++w >= word_count) {
                        return capacity;
                    }
                    cur = masks[w];
                }
            }

            /// 查找 <= start_pos 的最后一个已占用槽位；若无返回 capacity
            [[nodiscard]] inline std::size_t find_prev_occupied(std::size_t start_pos) const noexcept {
                if (capacity == 0) {
                    return capacity;
                }
                if (start_pos >= capacity) {
                    start_pos = capacity - 1;
                }
                std::size_t w = start_pos >> kWordShift;
                const std::size_t off = start_pos & kBitMask;
                const word_t low_mask = (off == kBitsPerWord - 1) ? ~word_t{0} : ((word_t{1} << (off + 1)) - 1);
                word_t cur = masks[w] & low_mask;
                while (true) {
                    if (cur != 0) {
                        return (w << kWordShift) + (kBitsPerWord - 1 - static_cast<std::size_t>(std::countl_zero(cur)));
                    }
                    if (w == 0) {
                        return capacity;
                    }
                    --w;
                    cur = masks[w];
                }
            }

            /// 查找一个空闲槽位（调用方保证 occupied < capacity）
            [[nodiscard]] inline std::size_t find_free_slot() noexcept {
                std::size_t w = scan_word_hint;
                while (w < word_count) {
                    const word_t inv = ~masks[w];
                    if (inv != 0) {
                        scan_word_hint = w;
                        return (w << kWordShift) + static_cast<std::size_t>(std::countr_zero(inv));
                    }
                    ++w;
                }
                for (w = 0; w < scan_word_hint; ++w) {
                    const word_t inv = ~masks[w];
                    if (inv != 0) {
                        scan_word_hint = w;
                        return (w << kWordShift) + static_cast<std::size_t>(std::countr_zero(inv));
                    }
                }
                return capacity;
            }
        };

    }

    /// 稳定地址无序块状容器（对标 C++26 P0447 std::hive，std::deque 的稳定地址上位）
    /// - O(1) 均摊 emplace / erase
    /// - 插入、删除永不失效其他元素的指针、引用与迭代器
    /// - 64-bit 硬件位图（countr_zero / countl_zero）加速跳过空洞
    template<class T, HiveOptions Opts = {}>
    struct Hive {
        static_assert(Opts.min_block_words >= 1, "HiveOptions::min_block_words must be >= 1");
        static_assert(Opts.max_block_words >= Opts.min_block_words, "max_block_words must be >= min_block_words");

        static constexpr HiveOptions options = Opts;
        static constexpr bool stable_address = true;
        using value_type = T;
        using size_type = std::size_t;
        using difference_type = std::ptrdiff_t;
        using reference = T&;
        using const_reference = const T&;
        using pointer = T*;
        using const_pointer = const T*;
        using Block = internal::HiveBlock<T>;

        template<bool IsConst>
        struct IteratorImpl {
            using iterator_category = std::bidirectional_iterator_tag;
            using iterator_concept = std::bidirectional_iterator_tag;
            using value_type = T;
            using difference_type = std::ptrdiff_t;
            using pointer = std::conditional_t<IsConst, const T*, T*>;
            using reference = std::conditional_t<IsConst, const T&, T&>;

            using BlockPtr = std::conditional_t<IsConst, const Block*, Block*>;

            BlockPtr block = nullptr;
            std::size_t index = 0;

            IteratorImpl() noexcept = default;
            inline IteratorImpl(BlockPtr b, std::size_t i) noexcept : block(b), index(i) {}

            template<bool OtherConst>
                requires (IsConst && !OtherConst)
            inline IteratorImpl(const IteratorImpl<OtherConst>& other) noexcept
                : block(other.block), index(other.index) {}

            [[nodiscard]] inline reference operator*() const noexcept {
                return *block->slot_ptr(index);
            }

            [[nodiscard]] inline pointer operator->() const noexcept {
                return block->slot_ptr(index);
            }

            inline IteratorImpl& operator++() noexcept {
                std::size_t next_idx = block->find_next_occupied(index + 1);
                if (next_idx < block->capacity) {
                    index = next_idx;
                    return *this;
                }
                BlockPtr cur = block->next;
                while (!cur->is_sentinel) {
                    if (cur->occupied > 0) {
                        block = cur;
                        index = cur->find_next_occupied(0);
                        return *this;
                    }
                    cur = cur->next;
                }
                block = cur;
                index = 0;
                return *this;
            }

            inline IteratorImpl operator++(int) noexcept {
                IteratorImpl tmp = *this;
                ++(*this);
                return tmp;
            }

            inline IteratorImpl& operator--() noexcept {
                if (!block->is_sentinel && index > 0) {
                    const std::size_t prev_idx = block->find_prev_occupied(index - 1);
                    if (prev_idx < block->capacity) {
                        index = prev_idx;
                        return *this;
                    }
                }
                BlockPtr cur = block->prev;
                while (!cur->is_sentinel) {
                    if (cur->occupied > 0) {
                        block = cur;
                        index = cur->find_prev_occupied(cur->capacity - 1);
                        return *this;
                    }
                    cur = cur->prev;
                }
                block = cur;
                index = 0;
                return *this;
            }

            inline IteratorImpl operator--(int) noexcept {
                IteratorImpl tmp = *this;
                --(*this);
                return tmp;
            }

            template<bool OtherConst>
            [[nodiscard]] inline bool operator==(const IteratorImpl<OtherConst>& other) const noexcept {
                return block == other.block && index == other.index;
            }
        };

        using iterator = IteratorImpl<false>;
        using const_iterator = IteratorImpl<true>;

    private:
        std::pmr::memory_resource* m_mr;
        Block m_sentinel {};
        Block* m_first_free = nullptr;
        std::size_t m_size = 0;
        std::size_t m_capacity = 0;
        std::size_t m_block_count = 0;
        std::size_t m_next_words = Opts.min_block_words;

        inline void init_sentinel() noexcept {
            m_sentinel.prev = &m_sentinel;
            m_sentinel.next = &m_sentinel;
            m_sentinel.is_sentinel = true;
        }

        inline void link_block_tail(Block* blk) noexcept {
            Block* tail = m_sentinel.prev;
            blk->prev = tail;
            blk->next = &m_sentinel;
            tail->next = blk;
            m_sentinel.prev = blk;
            ++m_block_count;
            m_capacity += blk->capacity;
        }

        inline void unlink_block(Block* blk) noexcept {
            blk->prev->next = blk->next;
            blk->next->prev = blk->prev;
            blk->prev = nullptr;
            blk->next = nullptr;
            --m_block_count;
            m_capacity -= blk->capacity;
        }

        inline void link_free_block(Block* blk) noexcept {
            if (blk->in_free_list) {
                return;
            }
            blk->free_prev = nullptr;
            blk->free_next = m_first_free;
            if (m_first_free != nullptr) {
                m_first_free->free_prev = blk;
            }
            m_first_free = blk;
            blk->in_free_list = true;
        }

        inline void unlink_free_block(Block* blk) noexcept {
            if (!blk->in_free_list) {
                return;
            }
            if (blk->free_prev != nullptr) {
                blk->free_prev->free_next = blk->free_next;
            } else {
                m_first_free = blk->free_next;
            }
            if (blk->free_next != nullptr) {
                blk->free_next->free_prev = blk->free_prev;
            }
            blk->free_prev = nullptr;
            blk->free_next = nullptr;
            blk->in_free_list = false;
        }

        inline Block* allocate_next_block() {
            const std::size_t words = m_next_words;
            const std::size_t cap_override = (m_block_count == 0 && Opts.min_block_slots > 0)
                ? Opts.min_block_slots
                : 0;
            Block* blk = Block::allocate(m_mr, words, cap_override);
            link_block_tail(blk);
            link_free_block(blk);
            if (m_next_words < Opts.max_block_words) {
                m_next_words = std::min(Opts.max_block_words, m_next_words * 2);
            }
            return blk;
        }

        inline void destroy_all_blocks() noexcept {
            Block* cur = m_sentinel.next;
            while (!cur->is_sentinel) {
                Block* nxt = cur->next;
                if constexpr (!std::is_trivially_destructible_v<T>) {
                    if (cur->occupied > 0) {
                        for (std::size_t w = 0; w < cur->word_count; ++w) {
                            auto word = cur->masks[w];
                            const std::size_t base = w << Block::kWordShift;
                            while (word != 0) {
                                const std::size_t idx = base + static_cast<std::size_t>(std::countr_zero(word));
                                std::destroy_at(cur->slot_ptr(idx));
                                word &= (word - 1);
                            }
                        }
                    }
                }
                Block::deallocate(m_mr, cur);
                cur = nxt;
            }
            init_sentinel();
            m_first_free = nullptr;
            m_size = 0;
            m_capacity = 0;
            m_block_count = 0;
            m_next_words = Opts.min_block_words;
        }

    public:
        inline explicit Hive(std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
            : m_mr(mr ? mr : std::pmr::get_default_resource()) {
            init_sentinel();
        }

        inline ~Hive() {
            destroy_all_blocks();
        }

        Hive(const Hive&) = delete;
        Hive& operator=(const Hive&) = delete;

        inline Hive(Hive&& other) noexcept
            : m_mr(other.m_mr)
            , m_first_free(other.m_first_free)
            , m_size(other.m_size)
            , m_capacity(other.m_capacity)
            , m_block_count(other.m_block_count)
            , m_next_words(other.m_next_words) {
            if (other.m_block_count == 0) {
                init_sentinel();
            } else {
                m_sentinel.next = other.m_sentinel.next;
                m_sentinel.prev = other.m_sentinel.prev;
                m_sentinel.next->prev = &m_sentinel;
                m_sentinel.prev->next = &m_sentinel;
                m_sentinel.is_sentinel = true;
            }
            other.init_sentinel();
            other.m_first_free = nullptr;
            other.m_size = 0;
            other.m_capacity = 0;
            other.m_block_count = 0;
            other.m_next_words = Opts.min_block_words;
        }

        inline Hive& operator=(Hive&& other) noexcept {
            if (this == &other) {
                return *this;
            }
            destroy_all_blocks();
            m_mr = other.m_mr;
            m_first_free = other.m_first_free;
            m_size = other.m_size;
            m_capacity = other.m_capacity;
            m_block_count = other.m_block_count;
            m_next_words = other.m_next_words;
            if (other.m_block_count == 0) {
                init_sentinel();
            } else {
                m_sentinel.next = other.m_sentinel.next;
                m_sentinel.prev = other.m_sentinel.prev;
                m_sentinel.next->prev = &m_sentinel;
                m_sentinel.prev->next = &m_sentinel;
                m_sentinel.is_sentinel = true;
            }
            other.init_sentinel();
            other.m_first_free = nullptr;
            other.m_size = 0;
            other.m_capacity = 0;
            other.m_block_count = 0;
            other.m_next_words = Opts.min_block_words;
            return *this;
        }

        [[nodiscard]] inline std::size_t size() const noexcept { return m_size; }
        [[nodiscard]] inline std::size_t capacity() const noexcept { return m_capacity; }
        [[nodiscard]] inline std::size_t block_count() const noexcept { return m_block_count; }
        [[nodiscard]] inline bool empty() const noexcept { return m_size == 0; }
        [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept { return m_mr; }

        inline void reserve(std::size_t min_cap) {
            while (m_capacity < min_cap) {
                allocate_next_block();
            }
        }

        /// O(1) 均摊原地构造，返回指向新元素的稳定迭代器
        template<class... Args>
        inline iterator emplace(Args&&... args) {
            Block* blk = m_first_free;
            if (blk == nullptr) [[unlikely]] {
                blk = allocate_next_block();
            }
            const std::size_t idx = blk->find_free_slot();
            T* slot = reinterpret_cast<T*>(blk->slots_raw + idx * Block::slot_stride());
            std::construct_at(slot, std::forward<Args>(args)...);
            blk->set(idx);
            ++blk->occupied;
            ++m_size;
            if (blk->occupied == blk->capacity) [[unlikely]] {
                unlink_free_block(blk);
            }
            return iterator(blk, idx);
        }

        inline iterator insert(const T& val) { return emplace(val); }
        inline iterator insert(T&& val) { return emplace(std::move(val)); }

        /// O(1) 删除元素，返回下一个有效迭代器（其余元素地址与迭代器不受影响）
        inline iterator erase(const_iterator pos, Reporter rep = Reporter()) {
            Block* blk = const_cast<Block*>(pos.block);
            if (blk == nullptr || blk->is_sentinel || pos.index >= blk->capacity || !blk->test(pos.index)) [[unlikely]] {
                rep.report(ErrorHive::InvalidIterator, "Hive::erase called with invalid iterator");
                return end();
            }

            iterator next_it(blk, pos.index);
            ++next_it;
            erase_slot_unchecked(blk, pos.index);
            return next_it;
        }

        /// O(1) 删除元素且不计算后继迭代器（供 HashMap 等仅需销毁的场景避免无用前向扫描）
        inline bool erase_discard(const_iterator pos, Reporter rep = Reporter()) {
            Block* blk = const_cast<Block*>(pos.block);
            if (blk == nullptr || blk->is_sentinel || pos.index >= blk->capacity || !blk->test(pos.index)) [[unlikely]] {
                rep.report(ErrorHive::InvalidIterator, "Hive::erase_discard called with invalid iterator");
                return false;
            }
            erase_slot_unchecked(blk, pos.index);
            return true;
        }

        /// 按元素指针反查迭代器（P0447 std::hive::get_iterator）
        [[nodiscard]] inline iterator get_iterator(const T* ptr) noexcept {
            if (ptr == nullptr) {
                return end();
            }
            const auto* raw = reinterpret_cast<const std::byte*>(ptr);
            constexpr std::size_t stride = Block::slot_stride();
            for (Block* cur = m_sentinel.next; !cur->is_sentinel; cur = cur->next) {
                const std::byte* begin_p = cur->slots_raw;
                const std::byte* end_p = begin_p + cur->capacity * stride;
                if (raw >= begin_p && raw < end_p) {
                    const std::size_t diff = static_cast<std::size_t>(raw - begin_p);
                    if (diff % stride != 0) {
                        return end();
                    }
                    const std::size_t idx = diff / stride;
                    return cur->test(idx) ? iterator(cur, idx) : end();
                }
            }
            return end();
        }

        [[nodiscard]] inline const_iterator get_iterator(const T* ptr) const noexcept {
            return const_cast<Hive*>(this)->get_iterator(ptr);
        }

        /// 直接按指针删除（跳过无用的后继迭代器计算）
        inline bool erase_ptr(const T* ptr, Reporter rep = Reporter()) {
            iterator it = get_iterator(ptr);
            if (it == end()) {
                rep.report(ErrorHive::PointerNotFound, "Hive::erase_ptr pointer does not belong to this Hive");
                return false;
            }
            erase_slot_unchecked(it.block, it.index);
            return true;
        }

        inline void clear() noexcept {
            destroy_all_blocks();
        }

        /// 清空所有元素但保留已分配块容量（适合每帧清空重建的热路径，避免重复向内存资源申请/释放块）
        inline void clear_keep_capacity() noexcept {
            if (m_size == 0) {
                return;
            }
            m_first_free = nullptr;
            for (Block* cur = m_sentinel.next; !cur->is_sentinel; cur = cur->next) {
                if (cur->occupied > 0) {
                    if constexpr (!std::is_trivially_destructible_v<T>) {
                        for (std::size_t w = 0; w < cur->word_count; ++w) {
                            auto word = cur->masks[w];
                            const std::size_t base = w << Block::kWordShift;
                            while (word != 0) {
                                const std::size_t bit = static_cast<std::size_t>(std::countr_zero(word));
                                std::destroy_at(cur->slot_ptr(base + bit));
                                word &= (word - 1);
                            }
                        }
                    }
                    std::fill_n(cur->masks, cur->word_count, typename Block::word_t{0});
                    cur->occupied = 0;
                    cur->scan_word_hint = 0;
                }
                cur->in_free_list = false;
                cur->free_prev = nullptr;
                cur->free_next = nullptr;
                link_free_block(cur);
            }
            m_size = 0;
        }

    private:
        inline void erase_slot_unchecked(Block* blk, std::size_t idx) noexcept {
            std::destroy_at(blk->slot_ptr(idx));
            blk->reset(idx);
            const std::size_t word_idx = idx >> Block::kWordShift;
            if (word_idx < blk->scan_word_hint) {
                blk->scan_word_hint = word_idx;
            }
            --blk->occupied;
            --m_size;

            if constexpr (Opts.trim_empty_blocks) {
                if (blk->occupied == 0 && m_block_count > 1) [[unlikely]] {
                    unlink_free_block(blk);
                    unlink_block(blk);
                    Block::deallocate(m_mr, blk);
                    return;
                }
            }

            if (blk->occupied + 1 == blk->capacity) {
                link_free_block(blk);
            }
        }

    public:

        [[nodiscard]] inline iterator begin() noexcept {
            for (Block* cur = m_sentinel.next; !cur->is_sentinel; cur = cur->next) {
                if (cur->occupied > 0) {
                    return iterator(cur, cur->find_next_occupied(0));
                }
            }
            return end();
        }

        [[nodiscard]] inline const_iterator begin() const noexcept {
            for (const Block* cur = m_sentinel.next; !cur->is_sentinel; cur = cur->next) {
                if (cur->occupied > 0) {
                    return const_iterator(cur, cur->find_next_occupied(0));
                }
            }
            return end();
        }

        [[nodiscard]] inline const_iterator cbegin() const noexcept { return begin(); }
        [[nodiscard]] inline iterator end() noexcept { return iterator(&m_sentinel, 0); }
        [[nodiscard]] inline const_iterator end() const noexcept { return const_iterator(&m_sentinel, 0); }
        [[nodiscard]] inline const_iterator cend() const noexcept { return end(); }

        /// 高速位图遍历（块内无跨块分支，直接 countr_zero 跳过空洞）
        template<class Fn>
        inline void for_each(Fn&& fn) {
            for (Block* cur = m_sentinel.next; !cur->is_sentinel; cur = cur->next) {
                if (cur->occupied == 0) {
                    continue;
                }
                for (std::size_t w = 0; w < cur->word_count; ++w) {
                    auto word = cur->masks[w];
                    const std::size_t base = w << Block::kWordShift;
                    while (word != 0) {
                        const std::size_t idx = base + static_cast<std::size_t>(std::countr_zero(word));
                        fn(*cur->slot_ptr(idx));
                        word &= (word - 1);
                    }
                }
            }
        }

        template<class Fn>
        inline void for_each(Fn&& fn) const {
            for (const Block* cur = m_sentinel.next; !cur->is_sentinel; cur = cur->next) {
                if (cur->occupied == 0) {
                    continue;
                }
                for (std::size_t w = 0; w < cur->word_count; ++w) {
                    auto word = cur->masks[w];
                    const std::size_t base = w << Block::kWordShift;
                    while (word != 0) {
                        const std::size_t idx = base + static_cast<std::size_t>(std::countr_zero(word));
                        fn(*cur->slot_ptr(idx));
                        word &= (word - 1);
                    }
                }
            }
        }
    };

}

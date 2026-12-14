#pragma once

#include <alib0/error.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <climits>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <memory_resource>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace alib0 {

    /// 存储模块错误码（以 ErrorXX 命名便于补全）
    enum class ErrorStorage : std::int64_t {
        Ok = 0,
        OutOfBounds = 2001,
        DoubleFree = 2002,
        NoFreeSlot = 2003
    };

    /// 槽位回收时若支持 cleanup() 则自动触发
    template<class T>
    concept StorageCleanable = requires(T& t) {
        t.cleanup();
    };

    /// 槽位复用时若支持 reset(Args...) 则原地重置（保留内部缓冲 capacity）
    template<class T, class... Args>
    concept StorageResettable = requires(T& t, Args&&... args) {
        t.reset(std::forward<Args>(args)...);
    };

    /// 单调增长位图（64-bit word，基于 std::pmr::vector，硬件 countr_zero / popcount 加速）
    struct BitSet {
        using word_t = std::uint64_t;
        using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

        static constexpr std::size_t bits_per_word = sizeof(word_t) * CHAR_BIT;
        static constexpr std::size_t word_shift = 6;
        static constexpr std::size_t bit_mask = bits_per_word - 1;

        std::pmr::vector<word_t> words;

        [[nodiscard]] static constexpr std::size_t word_count_for(std::size_t bit_count) noexcept {
            return (bit_count + bit_mask) >> word_shift;
        }

        inline explicit BitSet(
            std::size_t initial_bits = 0,
            std::pmr::memory_resource* mr = std::pmr::get_default_resource()
        ) : words(mr) {
            if (initial_bits > 0) {
                ensure(initial_bits);
            }
        }

        inline BitSet(const BitSet& other, std::pmr::memory_resource* mr)
            : words(other.words, mr) {}
        inline BitSet(BitSet&& other, std::pmr::memory_resource* mr)
            : words(std::move(other.words), mr) {}

        BitSet(const BitSet&) = default;
        BitSet(BitSet&&) noexcept = default;
        BitSet& operator=(const BitSet&) = default;
        BitSet& operator=(BitSet&&) = default;

        [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept {
            return words.get_allocator().resource();
        }

        [[nodiscard]] inline std::size_t word_size() const noexcept {
            return words.size();
        }

        inline void ensure(std::size_t bit_count) {
            const std::size_t need = word_count_for(bit_count);
            if (need > words.size()) {
                words.resize(need, 0);
            }
        }

        inline void set(std::size_t pos) {
            const std::size_t widx = pos >> word_shift;
            if (widx >= words.size()) [[unlikely]] {
                words.resize(widx + 1, 0);
            }
            words[widx] |= (word_t{1} << (pos & bit_mask));
        }

        inline bool reset(std::size_t pos, Reporter rep = Reporter()) {
            const std::size_t widx = pos >> word_shift;
            if (widx >= words.size()) [[unlikely]] {
                rep.report(ErrorStorage::OutOfBounds, "BitSet::reset out of bounds: pos={}", pos);
                return false;
            }
            words[widx] &= ~(word_t{1} << (pos & bit_mask));
            return true;
        }

        /// 无校验快速复位（调用方已保证 pos 在范围内）
        inline void reset_unchecked(std::size_t pos) noexcept {
            words[pos >> word_shift] &= ~(word_t{1} << (pos & bit_mask));
        }

        [[nodiscard]] inline bool test(std::size_t pos) const noexcept {
            const std::size_t widx = pos >> word_shift;
            if (widx >= words.size()) {
                return false;
            }
            return ((words[widx] >> (pos & bit_mask)) & word_t{1}) != 0;
        }

        [[nodiscard]] inline std::size_t count_1() const noexcept {
            std::size_t total = 0;
            for (word_t w : words) {
                total += static_cast<std::size_t>(std::popcount(w));
            }
            return total;
        }

        [[nodiscard]] inline std::size_t count_0(std::size_t total_bits) const noexcept {
            if (total_bits == 0) {
                return 0;
            }
            std::size_t ones = 0;
            const std::size_t full_words = total_bits >> word_shift;
            const std::size_t rem_bits = total_bits & bit_mask;
            const std::size_t limit = std::min(full_words, words.size());
            for (std::size_t i = 0; i < limit; ++i) {
                ones += static_cast<std::size_t>(std::popcount(words[i]));
            }
            if (rem_bits > 0 && full_words < words.size()) {
                const word_t tail_mask = (word_t{1} << rem_bits) - 1;
                ones += static_cast<std::size_t>(std::popcount(words[full_words] & tail_mask));
            }
            return total_bits - ones;
        }

        [[nodiscard]] inline std::optional<std::size_t> find_next_1(std::size_t start_pos = 0) const noexcept {
            std::size_t widx = start_pos >> word_shift;
            if (widx >= words.size()) {
                return std::nullopt;
            }
            const std::size_t offset = start_pos & bit_mask;
            word_t cur = words[widx] & (~word_t{0} << offset);
            while (true) {
                if (cur != 0) {
                    return (widx << word_shift) + static_cast<std::size_t>(std::countr_zero(cur));
                }
                if (++widx >= words.size()) {
                    return std::nullopt;
                }
                cur = words[widx];
            }
        }

        [[nodiscard]] inline std::optional<std::size_t> find_next_0(
            std::size_t start_pos,
            std::size_t max_bits
        ) const noexcept {
            if (start_pos >= max_bits) {
                return std::nullopt;
            }
            std::size_t widx = start_pos >> word_shift;
            if (widx >= words.size()) {
                return start_pos;
            }
            const std::size_t offset = start_pos & bit_mask;
            word_t cur = (~words[widx]) & (~word_t{0} << offset);
            while (true) {
                if (cur != 0) {
                    const std::size_t pos = (widx << word_shift) + static_cast<std::size_t>(std::countr_zero(cur));
                    return pos < max_bits ? std::optional<std::size_t>(pos) : std::nullopt;
                }
                ++widx;
                const std::size_t base = widx << word_shift;
                if (base >= max_bits) {
                    return std::nullopt;
                }
                if (widx >= words.size()) {
                    return base;
                }
                cur = ~words[widx];
            }
        }

        template<class Fn>
        inline void for_each_1(Fn&& fn, std::size_t max_bits = std::numeric_limits<std::size_t>::max()) const {
            std::size_t base = 0;
            for (word_t w : words) {
                while (w != 0) {
                    const std::size_t pos = base + static_cast<std::size_t>(std::countr_zero(w));
                    if (pos >= max_bits) {
                        return;
                    }
                    fn(pos);
                    w &= (w - 1);
                }
                base += bits_per_word;
                if (base >= max_bits) {
                    return;
                }
            }
        }

        template<class Fn>
        inline void for_each_0(Fn&& fn, std::size_t max_bits = std::numeric_limits<std::size_t>::max()) const {
            std::size_t base = 0;
            for (word_t w : words) {
                word_t inv = ~w;
                while (inv != 0) {
                    const std::size_t pos = base + static_cast<std::size_t>(std::countr_zero(inv));
                    if (pos >= max_bits) {
                        return;
                    }
                    fn(pos);
                    inv &= (inv - 1);
                }
                base += bits_per_word;
                if (base >= max_bits) {
                    return;
                }
            }
        }

        inline void fill(bool val = false) noexcept {
            const word_t fill_val = val ? ~word_t{0} : word_t{0};
            std::fill(words.begin(), words.end(), fill_val);
        }

        inline void clear() noexcept {
            words.clear();
        }

        [[nodiscard]] inline bool none() const noexcept {
            for (word_t w : words) {
                if (w != 0) {
                    return false;
                }
            }
            return true;
        }

        inline BitSet& bitwise_and(const BitSet& other) noexcept {
            const std::size_t min_sz = std::min(words.size(), other.words.size());
            for (std::size_t i = 0; i < min_sz; ++i) {
                words[i] &= other.words[i];
            }
            if (words.size() > min_sz) {
                std::fill(words.begin() + static_cast<std::ptrdiff_t>(min_sz), words.end(), 0);
            }
            return *this;
        }

        inline BitSet& bitwise_or(const BitSet& other) {
            if (other.words.size() > words.size()) {
                words.resize(other.words.size(), 0);
            }
            for (std::size_t i = 0; i < other.words.size(); ++i) {
                words[i] |= other.words[i];
            }
            return *this;
        }
    };

    namespace internal {
        /// 稳定地址分段存储：按 256 元素一块按需分配，扩容永不使既有元素地址失效，支持无锁按索引读取已发布槽位
        template<class T>
        struct ChunkedSlotStorage {
            static constexpr std::size_t kChunkBits = 8;
            static constexpr std::size_t kChunkSize = std::size_t{1} << kChunkBits;
            static constexpr std::size_t kChunkMask = kChunkSize - 1;
            static constexpr std::size_t kMaxChunks = 1024;
            static constexpr std::size_t kMaxSlots = kChunkSize * kMaxChunks;

            struct alignas(alignof(T)) RawSlot {
                std::byte storage[sizeof(T)];
            };

            struct Chunk {
                RawSlot slots[kChunkSize];
            };

            std::pmr::memory_resource* mr;
            std::array<std::atomic<Chunk*>, kMaxChunks> chunks {};
            std::size_t m_size = 0;
            std::size_t m_allocated_chunks = 0;

            inline explicit ChunkedSlotStorage(
                std::pmr::memory_resource* res = std::pmr::get_default_resource()
            ) noexcept : mr(res) {}

            inline ~ChunkedSlotStorage() {
                clear_and_free();
            }

            ChunkedSlotStorage(const ChunkedSlotStorage&) = delete;
            ChunkedSlotStorage& operator=(const ChunkedSlotStorage&) = delete;

            inline ChunkedSlotStorage(ChunkedSlotStorage&& other) noexcept
                : mr(other.mr)
                , m_size(other.m_size)
                , m_allocated_chunks(other.m_allocated_chunks) {
                for (std::size_t i = 0; i < m_allocated_chunks; ++i) {
                    chunks[i].store(other.chunks[i].exchange(nullptr, std::memory_order_relaxed), std::memory_order_relaxed);
                }
                other.m_size = 0;
                other.m_allocated_chunks = 0;
            }

            inline ChunkedSlotStorage& operator=(ChunkedSlotStorage&& other) noexcept {
                if (this == &other) {
                    return *this;
                }
                clear_and_free();
                mr = other.mr;
                m_size = other.m_size;
                m_allocated_chunks = other.m_allocated_chunks;
                for (std::size_t i = 0; i < m_allocated_chunks; ++i) {
                    chunks[i].store(other.chunks[i].exchange(nullptr, std::memory_order_relaxed), std::memory_order_relaxed);
                }
                other.m_size = 0;
                other.m_allocated_chunks = 0;
                return *this;
            }

            [[nodiscard]] inline std::size_t size() const noexcept { return m_size; }
            [[nodiscard]] inline std::size_t capacity() const noexcept { return m_allocated_chunks * kChunkSize; }
            [[nodiscard]] inline bool empty() const noexcept { return m_size == 0; }

            inline void reserve(std::size_t sz) {
                const std::size_t need_chunks = std::min(kMaxChunks, (sz + kChunkMask) >> kChunkBits);
                while (m_allocated_chunks < need_chunks) {
                    auto* mem = static_cast<Chunk*>(mr->allocate(sizeof(Chunk), alignof(Chunk)));
                    chunks[m_allocated_chunks].store(mem, std::memory_order_release);
                    ++m_allocated_chunks;
                }
            }

            template<class... Args>
            inline T& emplace_back(Args&&... args) {
                const std::size_t idx = m_size;
                const std::size_t cidx = idx >> kChunkBits;
                if (cidx >= m_allocated_chunks) [[unlikely]] {
                    auto* mem = static_cast<Chunk*>(mr->allocate(sizeof(Chunk), alignof(Chunk)));
                    chunks[cidx].store(mem, std::memory_order_release);
                    m_allocated_chunks = cidx + 1;
                }
                Chunk* c = chunks[cidx].load(std::memory_order_relaxed);
                T* ptr = std::construct_at(
                    reinterpret_cast<T*>(c->slots[idx & kChunkMask].storage),
                    std::forward<Args>(args)...
                );
                ++m_size;
                return *ptr;
            }

            [[nodiscard]] inline T& operator[](std::size_t idx) noexcept {
                Chunk* c = chunks[idx >> kChunkBits].load(std::memory_order_acquire);
                return *std::launder(reinterpret_cast<T*>(c->slots[idx & kChunkMask].storage));
            }

            [[nodiscard]] inline const T& operator[](std::size_t idx) const noexcept {
                const Chunk* c = chunks[idx >> kChunkBits].load(std::memory_order_acquire);
                return *std::launder(reinterpret_cast<const T*>(c->slots[idx & kChunkMask].storage));
            }

            inline void clear() noexcept {
                for (std::size_t i = 0; i < m_size; ++i) {
                    std::destroy_at(&(*this)[i]);
                }
                m_size = 0;
            }

        private:
            inline void clear_and_free() noexcept {
                clear();
                for (std::size_t i = 0; i < m_allocated_chunks; ++i) {
                    Chunk* c = chunks[i].exchange(nullptr, std::memory_order_relaxed);
                    if (c != nullptr) {
                        mr->deallocate(c, sizeof(Chunk), alignof(Chunk));
                    }
                }
                m_allocated_chunks = 0;
            }
        };
    }

    /// SlotPool 编译期策略（NTTP 结构化配置）
    struct SlotPoolOptions {
        bool use_freelist = true;    ///< 是否额外维护空闲索引栈（O(1) 弹出）
        bool use_scan_hint = true;   ///< 无 freelist 时是否维护扫描起始提示位
        bool stable_address = false; ///< true: 分段块存储，扩容永不失效既有元素地址
    };

    /// 线性槽位复用池（基于 std::pmr::vector<T> / 分段块 + BitSet）
    /// @tparam T    元素类型（若提供 reset(Args...) 则复用时原地重置）
    /// @tparam Opts 编译期策略配置（NTTP）
    template<class T, SlotPoolOptions Opts = {}>
    struct SlotPool {
        static constexpr SlotPoolOptions options = Opts;
        using value_type = T;
        using reference = T&;
        using const_reference = const T&;
        using StorageType = std::conditional_t<
            Opts.stable_address,
            internal::ChunkedSlotStorage<T>,
            std::pmr::vector<T>
        >;

        struct EmptyState {};

        StorageType data;
        BitSet free_bits; ///< 1 = 空闲，0 = 占用
        [[no_unique_address]] std::conditional_t<Opts.use_freelist, std::pmr::vector<std::size_t>, EmptyState> free_list;
        std::size_t m_free_count = 0;
        std::size_t m_scan_hint = 0; ///< 仅 !Opts.use_freelist && Opts.use_scan_hint 时使用

        inline explicit SlotPool(
            std::size_t reserve_size = 0,
            std::pmr::memory_resource* mr_data = std::pmr::get_default_resource(),
            std::pmr::memory_resource* mr_free = std::pmr::get_default_resource()
        ) : data(mr_data)
          , free_bits(reserve_size, mr_data)
          , free_list(make_free_list(mr_free)) {
            if (reserve_size > 0) {
                data.reserve(reserve_size);
                if constexpr (Opts.use_freelist) {
                    free_list.reserve(reserve_size);
                }
            }
        }

        inline ~SlotPool() {
            if constexpr (StorageCleanable<T>) {
                for_each([](T& item) { item.cleanup(); });
            }
        }

        SlotPool(const SlotPool&) = delete;
        SlotPool& operator=(const SlotPool&) = delete;
        SlotPool(SlotPool&&) noexcept = default;
        SlotPool& operator=(SlotPool&&) = default;

        inline void reserve(std::size_t sz) {
            data.reserve(sz);
            free_bits.ensure(sz);
            if constexpr (Opts.use_freelist) {
                free_list.reserve(sz);
            }
        }

        [[nodiscard]] inline std::size_t size() const noexcept { return data.size(); }
        [[nodiscard]] inline std::size_t capacity() const noexcept { return data.capacity(); }
        [[nodiscard]] inline bool empty() const noexcept { return data.empty(); }
        [[nodiscard]] inline std::size_t free_count() const noexcept { return m_free_count; }
        [[nodiscard]] inline std::size_t occupied_count() const noexcept {
            return data.size() >= m_free_count ? data.size() - m_free_count : 0;
        }

        [[nodiscard]] inline bool is_free(std::size_t idx) const noexcept {
            return idx < data.size() && free_bits.test(idx);
        }

        [[nodiscard]] inline bool is_occupied(std::size_t idx) const noexcept {
            return idx < data.size() && !free_bits.test(idx);
        }

        [[nodiscard]] inline reference operator[](std::size_t idx) noexcept { return data[idx]; }
        [[nodiscard]] inline const_reference operator[](std::size_t idx) const noexcept { return data[idx]; }

        /// 分配或复用一个槽位，返回 {index, T&}
        template<class... Args>
        inline std::pair<std::size_t, T&> acquire(Args&&... args) {
            if (m_free_count == 0) {
                const std::size_t idx = data.size();
                free_bits.ensure(idx + 1);
                T& ref = data.emplace_back(std::forward<Args>(args)...);
                return {idx, ref};
            }

            const std::size_t idx = pop_free_index();
            T& ref = data[idx];
            reinit_slot(ref, std::forward<Args>(args)...);
            free_bits.reset_unchecked(idx);
            --m_free_count;
            return {idx, ref};
        }

        /// 归还槽位
        inline bool release(std::size_t idx, Reporter rep = Reporter()) {
            if (idx >= data.size()) [[unlikely]] {
                rep.report(ErrorStorage::OutOfBounds, "SlotPool::release index {} out of bounds (size={})", idx, data.size());
                return false;
            }
            if (free_bits.test(idx)) [[unlikely]] {
                rep.report(ErrorStorage::DoubleFree, "SlotPool::release double free at index {}", idx);
                return false;
            }
            if constexpr (StorageCleanable<T>) {
                data[idx].cleanup();
            }
            free_bits.set(idx);
            ++m_free_count;
            if constexpr (Opts.use_freelist) {
                free_list.push_back(idx);
            } else if constexpr (Opts.use_scan_hint) {
                if (idx < m_scan_hint) {
                    m_scan_hint = idx;
                }
            }
            return true;
        }

        inline void clear() {
            if constexpr (StorageCleanable<T>) {
                for_each([](T& item) { item.cleanup(); });
            }
            data.clear();
            free_bits.clear();
            if constexpr (Opts.use_freelist) {
                free_list.clear();
            }
            m_free_count = 0;
            m_scan_hint = 0;
        }

        template<class Fn>
        inline void for_each(Fn&& fn) {
            free_bits.for_each_0([&](std::size_t pos) {
                if constexpr (requires { fn(pos, data[pos]); }) {
                    fn(pos, data[pos]);
                } else {
                    fn(data[pos]);
                }
            }, data.size());
        }

        template<class Fn>
        inline void for_each(Fn&& fn) const {
            free_bits.for_each_0([&](std::size_t pos) {
                if constexpr (requires { fn(pos, data[pos]); }) {
                    fn(pos, data[pos]);
                } else {
                    fn(data[pos]);
                }
            }, data.size());
        }

    private:
        static inline auto make_free_list(std::pmr::memory_resource* mr) {
            if constexpr (Opts.use_freelist) {
                return std::pmr::vector<std::size_t>(mr);
            } else {
                (void)mr;
                return EmptyState{};
            }
        }

        [[nodiscard]] inline std::size_t pop_free_index() noexcept {
            if constexpr (Opts.use_freelist) {
                const std::size_t idx = free_list.back();
                free_list.pop_back();
                return idx;
            } else if constexpr (Opts.use_scan_hint) {
                auto found = free_bits.find_next_1(m_scan_hint);
                if (!found.has_value() && m_scan_hint > 0) {
                    found = free_bits.find_next_1(0);
                }
                const std::size_t idx = *found;
                m_scan_hint = idx + 1;
                return idx;
            } else {
                return *free_bits.find_next_1(0);
            }
        }

        template<class... Args>
        static inline void reinit_slot(T& ref, Args&&... args) {
            if constexpr (StorageResettable<T, Args...>) {
                ref.reset(std::forward<Args>(args)...);
            } else if constexpr (std::is_nothrow_constructible_v<T, Args...>) {
                std::destroy_at(&ref);
                std::construct_at(&ref, std::forward<Args>(args)...);
            } else {
                T tmp(std::forward<Args>(args)...);
                if constexpr (std::is_move_assignable_v<T>) {
                    ref = std::move(tmp);
                } else {
                    std::destroy_at(&ref);
                    std::construct_at(&ref, std::move(tmp));
                }
            }
        }
    };

}

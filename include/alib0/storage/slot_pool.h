#pragma once

#include <alib0/storage/bitset.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <memory_resource>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace alib0 {

    namespace internal {
        /// 稳定地址分段存储：二级惰性目录 + 每块 256 元素，扩容永不使既有元素地址失效，支持无锁按索引读取已发布槽位
        template<class T>
        struct ChunkedSlotStorage {
            static constexpr std::size_t kChunkBits = 8;
            static constexpr std::size_t kChunkSize = std::size_t{1} << kChunkBits;
            static constexpr std::size_t kChunkMask = kChunkSize - 1;
            static constexpr std::size_t kDirBits = 10;
            static constexpr std::size_t kChunksPerDir = std::size_t{1} << kDirBits; // 1024 chunks / dir
            static constexpr std::size_t kDirMask = kChunksPerDir - 1;
            static constexpr std::size_t kMaxDirs = 64; // 最大 64 * 1024 * 256 = 16,777,216 槽位
            static constexpr std::size_t kMaxChunks = kMaxDirs * kChunksPerDir;
            static constexpr std::size_t kMaxSlots = kChunkSize * kMaxChunks;

            struct alignas(alignof(T)) RawSlot {
                std::byte storage[sizeof(T)];
            };

            struct Chunk {
                RawSlot slots[kChunkSize];
            };

            struct ChunkDir {
                std::array<std::atomic<Chunk*>, kChunksPerDir> chunks {};
            };

            std::pmr::memory_resource* mr;
            std::array<std::atomic<ChunkDir*>, kMaxDirs> dirs {};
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
                for (std::size_t d = 0; d < kMaxDirs; ++d) {
                    dirs[d].store(
                        other.dirs[d].exchange(nullptr, std::memory_order_relaxed),
                        std::memory_order_relaxed
                    );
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
                for (std::size_t d = 0; d < kMaxDirs; ++d) {
                    dirs[d].store(
                        other.dirs[d].exchange(nullptr, std::memory_order_relaxed),
                        std::memory_order_relaxed
                    );
                }
                other.m_size = 0;
                other.m_allocated_chunks = 0;
                return *this;
            }

            [[nodiscard]] inline std::size_t size() const noexcept { return m_size; }
            [[nodiscard]] inline std::size_t capacity() const noexcept { return m_allocated_chunks * kChunkSize; }
            [[nodiscard]] inline bool empty() const noexcept { return m_size == 0; }

            inline Chunk* ensure_chunk(std::size_t cidx) {
                if (cidx >= kMaxChunks) [[unlikely]] {
                    throw std::bad_alloc();
                }
                const std::size_t didx = cidx >> kDirBits;
                const std::size_t local_cidx = cidx & kDirMask;
                ChunkDir* dir = dirs[didx].load(std::memory_order_relaxed);
                if (dir == nullptr) [[unlikely]] {
                    void* raw_dir = mr->allocate(sizeof(ChunkDir), alignof(ChunkDir));
                    dir = ::new (raw_dir) ChunkDir {};
                    dirs[didx].store(dir, std::memory_order_release);
                }
                Chunk* c = dir->chunks[local_cidx].load(std::memory_order_relaxed);
                if (c == nullptr) [[unlikely]] {
                    c = static_cast<Chunk*>(mr->allocate(sizeof(Chunk), alignof(Chunk)));
                    dir->chunks[local_cidx].store(c, std::memory_order_release);
                }
                return c;
            }

            inline void reserve(std::size_t sz) {
                const std::size_t need_chunks = (sz >> kChunkBits) + ((sz & kChunkMask) != 0 ? 1u : 0u);
                if (need_chunks > kMaxChunks) [[unlikely]] {
                    throw std::bad_alloc();
                }
                while (m_allocated_chunks < need_chunks) {
                    (void)ensure_chunk(m_allocated_chunks);
                    ++m_allocated_chunks;
                }
            }

            template<class... Args>
            inline T& emplace_back(Args&&... args) {
                const std::size_t idx = m_size;
                const std::size_t cidx = idx >> kChunkBits;
                Chunk* c = nullptr;
                if (cidx >= m_allocated_chunks) [[unlikely]] {
                    c = ensure_chunk(cidx);
                    m_allocated_chunks = cidx + 1;
                } else {
                    ChunkDir* dir = dirs[cidx >> kDirBits].load(std::memory_order_relaxed);
                    c = dir->chunks[cidx & kDirMask].load(std::memory_order_relaxed);
                }
                T* ptr = std::construct_at(
                    reinterpret_cast<T*>(c->slots[idx & kChunkMask].storage),
                    std::forward<Args>(args)...
                );
                ++m_size;
                return *ptr;
            }

            [[nodiscard]] inline T& operator[](std::size_t idx) noexcept {
                const std::size_t cidx = idx >> kChunkBits;
                ChunkDir* dir = dirs[cidx >> kDirBits].load(std::memory_order_acquire);
                Chunk* c = dir->chunks[cidx & kDirMask].load(std::memory_order_acquire);
                return *std::launder(reinterpret_cast<T*>(c->slots[idx & kChunkMask].storage));
            }

            [[nodiscard]] inline const T& operator[](std::size_t idx) const noexcept {
                const std::size_t cidx = idx >> kChunkBits;
                const ChunkDir* dir = dirs[cidx >> kDirBits].load(std::memory_order_acquire);
                const Chunk* c = dir->chunks[cidx & kDirMask].load(std::memory_order_acquire);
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
                for (std::size_t d = 0; d < kMaxDirs; ++d) {
                    ChunkDir* dir = dirs[d].exchange(nullptr, std::memory_order_relaxed);
                    if (dir == nullptr) {
                        continue;
                    }
                    for (std::size_t c = 0; c < kChunksPerDir; ++c) {
                        Chunk* chunk = dir->chunks[c].exchange(nullptr, std::memory_order_relaxed);
                        if (chunk != nullptr) {
                            mr->deallocate(chunk, sizeof(Chunk), alignof(Chunk));
                        }
                    }
                    dir->~ChunkDir();
                    mr->deallocate(dir, sizeof(ChunkDir), alignof(ChunkDir));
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
        static constexpr bool stable_address = Opts.stable_address;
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

        inline ~SlotPool() noexcept {
            if constexpr (StorageCleanable<T>) {
                for_each([](T& item) noexcept {
                    try {
                        internal::invoke_storage_cleanup(item);
                    } catch (...) {
                    }
                });
            }
        }

        SlotPool(const SlotPool&) = delete;
        SlotPool& operator=(const SlotPool&) = delete;

        inline SlotPool(SlotPool&& other) noexcept
            : data(std::move(other.data))
            , free_bits(std::move(other.free_bits))
            , free_list(std::move(other.free_list))
            , m_free_count(std::exchange(other.m_free_count, 0))
            , m_scan_hint(std::exchange(other.m_scan_hint, 0)) {}

        inline SlotPool& operator=(SlotPool&& other) {
            if (this == &other) return *this;
            clear();
            data = std::move(other.data);
            free_bits = std::move(other.free_bits);
            free_list = std::move(other.free_list);
            m_free_count = std::exchange(other.m_free_count, 0);
            m_scan_hint = std::exchange(other.m_scan_hint, 0);
            return *this;
        }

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

            const std::size_t idx = peek_free_index();
            T& ref = data[idx];
            reinit_slot(ref, std::forward<Args>(args)...);
            commit_free_index(idx);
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
            // 先预留所有可能抛异常的缓冲，再执行 cleanup 与状态提交，保证异常安全
            if constexpr (Opts.use_freelist) {
                free_list.reserve(free_list.size() + 1);
            }
            free_bits.ensure(idx + 1);
            if constexpr (StorageCleanable<T>) {
                internal::invoke_storage_cleanup(data[idx]);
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
                for_each([](T& item) { internal::invoke_storage_cleanup(item); });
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

        [[nodiscard]] inline std::size_t peek_free_index() const noexcept {
            if constexpr (Opts.use_freelist) {
                return free_list.back();
            } else if constexpr (Opts.use_scan_hint) {
                auto found = free_bits.find_next_1(m_scan_hint);
                if (!found.has_value() && m_scan_hint > 0) {
                    found = free_bits.find_next_1(0);
                }
                return *found;
            } else {
                return *free_bits.find_next_1(0);
            }
        }

        inline void commit_free_index(std::size_t idx) noexcept {
            if constexpr (Opts.use_freelist) {
                free_list.pop_back();
            } else if constexpr (Opts.use_scan_hint) {
                m_scan_hint = idx + 1;
            } else {
                (void)idx;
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
                } else if constexpr (std::is_copy_assignable_v<T>) {
                    ref = tmp;
                } else {
                    static_assert(
                        std::is_nothrow_move_constructible_v<T>,
                        "SlotPool: non-assignable T without reset() must be nothrow-move-constructible to avoid dead slot on exception"
                    );
                    std::destroy_at(&ref);
                    std::construct_at(&ref, std::move(tmp));
                }
            }
        }
    };

}

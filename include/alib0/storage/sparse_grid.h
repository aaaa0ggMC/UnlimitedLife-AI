#pragma once

#include <alib0/storage/flat_map.h>
#include <alib0/storage/hive.h>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <utility>
#include <vector>

namespace alib0 {

    /// SparseGrid2D 默认 Hive 块策略（首块 16 槽，小网格不浪费内存，大网格最高 1024 槽/块）
    inline constexpr HiveOptions sparse_grid_default_hive_options {
        .min_block_words = 1,
        .max_block_words = 16,
        .trim_empty_blocks = true,
        .min_block_slots = 16
    };

    /// 高性能 2D 稀疏网格容器（Hive 稳定连续存储 + FlatMap O(1) 坐标索引，支持有符号/无符号 32-bit 坐标）
    /// - 适用场景：稀疏表格（alib0::table::Table）、无限分块画布（ave0::Canvas）、2D Tile/Chunk 网格
    /// - 值指针稳定性：元素存储于 Hive 中，插入/rehash 不会使 T* 失效
    template<
        class T,
        std::integral Coord = std::int32_t,
        HiveOptions Opts = sparse_grid_default_hive_options
    >
        requires (sizeof(Coord) <= 4)
    class SparseGrid2D {
    public:
        using coord_type = Coord;
        using value_type = T;
        using size_type = std::size_t;

        struct Entry {
            T value;

            template<class... Args>
            constexpr Entry(Coord cx, Coord cy, Args&&... args)
                : value(std::forward<Args>(args)...)
                , x_(cx)
                , y_(cy) {}

            Entry(const Entry&) = default;
            Entry(Entry&&) = default;
            Entry& operator=(const Entry&) = delete;
            Entry& operator=(Entry&&) = delete;

            [[nodiscard]] constexpr Coord x() const noexcept { return x_; }
            [[nodiscard]] constexpr Coord y() const noexcept { return y_; }

        private:
            friend class SparseGrid2D;
            Coord x_ {};
            Coord y_ {};
        };

        struct Bounds {
            Coord min_x {};
            Coord max_x {};
            Coord min_y {};
            Coord max_y {};
            bool valid { false };
        };

        using storage_type = Hive<Entry, Opts>;
        using iterator = typename storage_type::iterator;
        using const_iterator = typename storage_type::const_iterator;

        [[nodiscard]] static inline constexpr std::uint64_t pack_coord(Coord x, Coord y) noexcept {
            return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32)
                 | static_cast<std::uint64_t>(static_cast<std::uint32_t>(y));
        }

        explicit SparseGrid2D(std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
            : mr_(mr ? mr : std::pmr::get_default_resource())
            , storage_(mr_)
            , index_(mr_) {}

        SparseGrid2D(const SparseGrid2D& other)
            requires std::copy_constructible<T>
            : mr_(other.mr_)
            , storage_(mr_)
            , index_(mr_) {
            copy_from(other);
        }

        SparseGrid2D& operator=(const SparseGrid2D& other)
            requires std::copy_constructible<T>
        {
            if (this == &other) return *this;
            clear();
            copy_from(other);
            return *this;
        }

        SparseGrid2D(SparseGrid2D&& other) noexcept
            : mr_(other.mr_)
            , storage_(std::move(other.storage_))
            , index_(std::move(other.index_))
            , bounds_(other.bounds_)
            , bounds_dirty_(other.bounds_dirty_) {
            other.bounds_ = Bounds {};
            other.bounds_dirty_ = false;
        }

        SparseGrid2D& operator=(SparseGrid2D&& other) noexcept {
            if (this == &other) return *this;
            mr_ = other.mr_;
            storage_ = std::move(other.storage_);
            index_ = std::move(other.index_);
            bounds_ = other.bounds_;
            bounds_dirty_ = other.bounds_dirty_;
            other.bounds_ = Bounds {};
            other.bounds_dirty_ = false;
            return *this;
        }

        ~SparseGrid2D() noexcept = default;

        [[nodiscard]] inline size_type size() const noexcept { return storage_.size(); }
        [[nodiscard]] inline bool empty() const noexcept { return storage_.empty(); }
        [[nodiscard]] inline std::pmr::memory_resource* memory_resource() const noexcept { return mr_; }

        void reserve(size_type expected_count) {
            storage_.reserve(expected_count);
            index_.reserve(expected_count);
        }

        void clear() noexcept {
            index_.clear();
            storage_.clear();
            bounds_ = Bounds {};
            bounds_dirty_ = false;
        }

        /// 清空所有元素但保留 Hive 块容量与 FlatMap 索引容量
        void clear_keep_capacity() noexcept {
            index_.clear();
            storage_.clear_keep_capacity();
            bounds_ = Bounds {};
            bounds_dirty_ = false;
        }

        [[nodiscard]] inline Entry* find_entry(Coord x, Coord y) noexcept {
            Entry** pp = index_.find_ptr(pack_coord(x, y));
            return pp ? *pp : nullptr;
        }

        [[nodiscard]] inline const Entry* find_entry(Coord x, Coord y) const noexcept {
            Entry* const* pp = index_.find_ptr(pack_coord(x, y));
            return pp ? *pp : nullptr;
        }

        [[nodiscard]] inline T* find(Coord x, Coord y) noexcept {
            Entry* e = find_entry(x, y);
            return e ? &e->value : nullptr;
        }

        [[nodiscard]] inline const T* find(Coord x, Coord y) const noexcept {
            const Entry* e = find_entry(x, y);
            return e ? &e->value : nullptr;
        }

        [[nodiscard]] inline bool contains(Coord x, Coord y) const noexcept {
            return index_.contains(pack_coord(x, y));
        }

        /// O(1) 单次探测原地插入或返回已有值指针（保证返回的 T* 在后续插入/rehash 后依然稳定有效）
        template<class... Args>
        std::pair<T*, bool> try_emplace(Coord x, Coord y, Args&&... args) {
            const std::uint64_t key = pack_coord(x, y);
            auto [it, inserted] = index_.try_emplace(key, nullptr);
            if (!inserted) {
                return { &it->second->value, false };
            }
            try {
                auto hit = storage_.emplace(x, y, std::forward<Args>(args)...);
                Entry* ptr = &(*hit);
                it->second = ptr;
                expand_bounds(x, y);
                return { &ptr->value, true };
            } catch (...) {
                index_.erase(key);
                throw;
            }
        }

        bool erase(Coord x, Coord y) {
            const std::uint64_t key = pack_coord(x, y);
            auto taken = index_.take(key);
            if (!taken) return false;
            storage_.erase_ptr(*taken, Reporter::silent());
            if (storage_.empty()) {
                bounds_ = Bounds {};
                bounds_dirty_ = false;
            } else if (!bounds_dirty_ && bounds_.valid &&
                       (x == bounds_.min_x || x == bounds_.max_x ||
                        y == bounds_.min_y || y == bounds_.max_y)) {
                bounds_dirty_ = true;
            }
            return true;
        }

        /// 零值移动交换两列/两行（先预留索引容量保证重插零分配不抛异常，仅更新 Entry 坐标与 FlatMap 指针）
        void swap_x(Coord x1, Coord x2) {
            if (x1 == x2 || storage_.empty()) return;
            std::pmr::vector<Entry*> moved(mr_);
            storage_.for_each([&](Entry& e) {
                if (e.x_ == x1 || e.x_ == x2) {
                    moved.push_back(&e);
                }
            });
            if (moved.empty()) return;
            // 预留容量确保后续重插不会触发分配或 rehash 异常
            index_.reserve(index_.size() + moved.size());
            for (Entry* e : moved) {
                index_.erase(pack_coord(e->x_, e->y_));
            }
            for (Entry* e : moved) {
                e->x_ = (e->x_ == x1) ? x2 : x1;
                index_.try_emplace(pack_coord(e->x_, e->y_), e);
            }
            bounds_dirty_ = true;
        }

        void swap_y(Coord y1, Coord y2) {
            if (y1 == y2 || storage_.empty()) return;
            std::pmr::vector<Entry*> moved(mr_);
            storage_.for_each([&](Entry& e) {
                if (e.y_ == y1 || e.y_ == y2) {
                    moved.push_back(&e);
                }
            });
            if (moved.empty()) return;
            index_.reserve(index_.size() + moved.size());
            for (Entry* e : moved) {
                index_.erase(pack_coord(e->x_, e->y_));
            }
            for (Entry* e : moved) {
                e->y_ = (e->y_ == y1) ? y2 : y1;
                index_.try_emplace(pack_coord(e->x_, e->y_), e);
            }
            bounds_dirty_ = true;
        }

        [[nodiscard]] Bounds bounds() const noexcept {
            if (bounds_dirty_) {
                recompute_bounds();
            }
            return bounds_;
        }

        template<class Fn>
        inline void for_each(Fn&& fn) {
            storage_.for_each(std::forward<Fn>(fn));
        }

        template<class Fn>
        inline void for_each(Fn&& fn) const {
            storage_.for_each(std::forward<Fn>(fn));
        }

        [[nodiscard]] inline iterator begin() noexcept { return storage_.begin(); }
        [[nodiscard]] inline iterator end() noexcept { return storage_.end(); }
        [[nodiscard]] inline const_iterator begin() const noexcept { return storage_.begin(); }
        [[nodiscard]] inline const_iterator end() const noexcept { return storage_.end(); }
        [[nodiscard]] inline const_iterator cbegin() const noexcept { return storage_.cbegin(); }
        [[nodiscard]] inline const_iterator cend() const noexcept { return storage_.cend(); }

    private:
        void copy_from(const SparseGrid2D& other) {
            if (other.empty()) return;
            reserve(other.size());
            other.storage_.for_each([&](const Entry& e) {
                try_emplace(e.x_, e.y_, e.value);
            });
        }

        inline void expand_bounds(Coord x, Coord y) noexcept {
            if (bounds_dirty_) return;
            if (!bounds_.valid) {
                bounds_ = Bounds { x, x, y, y, true };
            } else {
                if (x < bounds_.min_x) bounds_.min_x = x;
                if (x > bounds_.max_x) bounds_.max_x = x;
                if (y < bounds_.min_y) bounds_.min_y = y;
                if (y > bounds_.max_y) bounds_.max_y = y;
            }
        }

        void recompute_bounds() const noexcept {
            Bounds b {};
            storage_.for_each([&](const Entry& e) {
                if (!b.valid) {
                    b = Bounds { e.x_, e.x_, e.y_, e.y_, true };
                } else {
                    if (e.x_ < b.min_x) b.min_x = e.x_;
                    if (e.x_ > b.max_x) b.max_x = e.x_;
                    if (e.y_ < b.min_y) b.min_y = e.y_;
                    if (e.y_ > b.max_y) b.max_y = e.y_;
                }
            });
            bounds_ = b;
            bounds_dirty_ = false;
        }

        std::pmr::memory_resource* mr_;
        storage_type storage_;
        FlatMap<std::uint64_t, Entry*> index_;
        mutable Bounds bounds_ {};
        mutable bool bounds_dirty_ { false };
    };

} // namespace alib0

#pragma once

#include <alib0/ecs/concepts.h>
#include <alib0/ecs/entity.h>
#include <alib0/storage/hive.h>

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <utility>
#include <vector>

namespace alib0::ecs {

    /// ECS 组件池默认 Hive 块策略（64 槽起跳，几何增长至 4096 槽/块，空块自动归还；登记于 REGISTRY.md）
    inline constexpr HiveOptions ecs_hive_options {
        .min_block_words = 1,
        .max_block_words = 64,
        .trim_empty_blocks = true,
        .min_block_slots = 0
    };

    /// ECS 分页稀疏索引页大小对数（2^12 = 4096 实体/页，惰性分配；登记于 REGISTRY.md）
    inline constexpr std::size_t ecs_sparse_page_shift = 12;

    namespace internal {

        /// 分页扁平稀疏表：O(1) 无哈希查找 + 按页惰性分配（稀疏组件不浪费内存）
        template<class ValueT>
        class PagedSparseMap {
        public:
            static constexpr std::size_t kPageSize = std::size_t{1} << ecs_sparse_page_shift;
            static constexpr std::size_t kPageMask = kPageSize - 1;

            struct Page {
                ValueT slots[kPageSize] {};
                std::size_t live_count { 0 };
            };

            explicit PagedSparseMap(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
                : m_pages(mem)
                , m_mem(mem) {}

            ~PagedSparseMap() {
                clear();
            }

            PagedSparseMap(const PagedSparseMap&) = delete;
            PagedSparseMap& operator=(const PagedSparseMap&) = delete;

            [[nodiscard]] inline ValueT* find(EntityId eid) noexcept {
                if (eid == 0) return nullptr;
                const std::size_t idx = static_cast<std::size_t>(eid - 1);
                const std::size_t page_idx = idx >> ecs_sparse_page_shift;
                if (page_idx >= m_pages.size() || m_pages[page_idx] == nullptr) {
                    return nullptr;
                }
                ValueT& slot = m_pages[page_idx]->slots[idx & kPageMask];
                return slot ? &slot : nullptr;
            }

            [[nodiscard]] inline const ValueT* find(EntityId eid) const noexcept {
                if (eid == 0) return nullptr;
                const std::size_t idx = static_cast<std::size_t>(eid - 1);
                const std::size_t page_idx = idx >> ecs_sparse_page_shift;
                if (page_idx >= m_pages.size() || m_pages[page_idx] == nullptr) {
                    return nullptr;
                }
                const ValueT& slot = m_pages[page_idx]->slots[idx & kPageMask];
                return slot ? &slot : nullptr;
            }

            inline void set(EntityId eid, ValueT val) {
                const std::size_t idx = static_cast<std::size_t>(eid - 1);
                const std::size_t page_idx = idx >> ecs_sparse_page_shift;
                if (page_idx >= m_pages.size()) {
                    m_pages.resize(page_idx + 1, nullptr);
                }
                Page*& pg = m_pages[page_idx];
                if (pg == nullptr) {
                    void* raw = m_mem->allocate(sizeof(Page), alignof(Page));
                    pg = ::new (raw) Page {};
                }
                ValueT& slot = pg->slots[idx & kPageMask];
                if (!slot) {
                    ++pg->live_count;
                }
                slot = std::move(val);
            }

            inline bool erase(EntityId eid) noexcept {
                if (eid == 0) return false;
                const std::size_t idx = static_cast<std::size_t>(eid - 1);
                const std::size_t page_idx = idx >> ecs_sparse_page_shift;
                if (page_idx >= m_pages.size() || m_pages[page_idx] == nullptr) {
                    return false;
                }
                Page*& pg = m_pages[page_idx];
                ValueT& slot = pg->slots[idx & kPageMask];
                if (!slot) {
                    return false;
                }
                slot = ValueT {};
                if (--pg->live_count == 0) {
                    pg->~Page();
                    m_mem->deallocate(pg, sizeof(Page), alignof(Page));
                    pg = nullptr;
                }
                return true;
            }

            inline void clear() noexcept {
                for (Page*& pg : m_pages) {
                    if (pg != nullptr) {
                        pg->~Page();
                        m_mem->deallocate(pg, sizeof(Page), alignof(Page));
                        pg = nullptr;
                    }
                }
                m_pages.clear();
            }

        private:
            std::pmr::vector<Page*> m_pages;
            std::pmr::memory_resource* m_mem;
        };

        /// 组件池变更监听钩子（供 ArchetypeGroup 维护缓存指针表；无监听时零开销）
        struct PoolObserver {
            void* ctx { nullptr };
            void (*on_add)(void*, Entity) { nullptr };
            void (*on_remove)(void*, EntityId) { nullptr };
            void (*on_clear)(void*) { nullptr };
        };

        /// 类型擦除组件池基类（无 RTTI 依赖）
        struct PoolBase {
            virtual ~PoolBase() = default;
            /// 移除指定实体的组件（不存在返回 false）
            virtual bool remove_by_id(EntityId entity_id) = 0;
            /// 判断实体是否挂载该组件
            [[nodiscard]] virtual bool has(EntityId entity_id) const noexcept = 0;
            /// 存活组件数量
            [[nodiscard]] virtual std::size_t size() const noexcept = 0;
            /// 清空全部组件（会触发 cleanup 钩子）
            virtual void clear() = 0;
            /// 注册/通知变更监听（供 ArchetypeGroup 自动同步）
            virtual void add_observer(PoolObserver obs) = 0;
            virtual void notify_added(Entity e) = 0;
        };

    } // namespace internal

    /// 基于 Hive 4K 块存储 + 分页稀疏索引的组件池（100% 稳定地址、零扩容搬迁、O(1) 无哈希查改）
    template<class T>
    struct ComponentPool final : public internal::PoolBase {
        struct Entry {
            EntityId entity_id { 0 };
            T value;

            template<class... Args>
            explicit Entry(EntityId eid, Args&&... args)
                : entity_id(eid)
                , value(std::forward<Args>(args)...) {}
        };

        using StorageT = Hive<Entry, ecs_hive_options>;
        using HiveIter = typename StorageT::iterator;

        struct SlotRef {
            HiveIter iter {};
            std::size_t slot_index { 0 };

            [[nodiscard]] inline explicit operator bool() const noexcept {
                return iter.block != nullptr;
            }
        };

        StorageT storage;
        internal::PagedSparseMap<SlotRef> sparse;
        std::pmr::vector<internal::PoolObserver> observers;
        std::pmr::vector<std::size_t> free_slots;
        std::size_t next_slot { 0 };
        std::pmr::memory_resource* mem_res;

        explicit ComponentPool(
            std::size_t reserve_count = 0,
            std::pmr::memory_resource* mem = std::pmr::get_default_resource()
        )
            : storage(mem)
            , sparse(mem)
            , observers(mem)
            , free_slots(mem)
            , mem_res(mem) {
            if (reserve_count > 0) {
                storage.reserve(reserve_count);
            }
        }

        ~ComponentPool() override {
            observers.clear();
            clear();
        }

        inline void add_observer(internal::PoolObserver obs) override {
            observers.push_back(obs);
        }

        inline void notify_added(Entity e) override {
            for (const auto& obs : observers) {
                if (obs.on_add != nullptr) {
                    obs.on_add(obs.ctx, e);
                }
            }
        }

        [[nodiscard]] inline bool has(EntityId entity_id) const noexcept override {
            return sparse.find(entity_id) != nullptr;
        }

        [[nodiscard]] inline std::size_t size() const noexcept override {
            return storage.size();
        }

        [[nodiscard]] inline T* get_raw(EntityId entity_id) noexcept {
            if (auto* ref = sparse.find(entity_id)) {
                return &ref->iter->value;
            }
            return nullptr;
        }

        [[nodiscard]] inline const T* get_raw(EntityId entity_id) const noexcept {
            if (const auto* ref = sparse.find(entity_id)) {
                return &ref->iter->value;
            }
            return nullptr;
        }

        template<class... Args>
        inline std::pair<T*, std::size_t> emplace_for_with_slot(EntityId entity_id, Args&&... args) {
            if (auto* existing = sparse.find(entity_id)) {
                return { &existing->iter->value, existing->slot_index };
            }
            std::size_t slot_idx = 0;
            if (!free_slots.empty()) {
                slot_idx = free_slots.back();
                free_slots.pop_back();
            } else {
                slot_idx = next_slot++;
            }
            HiveIter it = storage.emplace(entity_id, std::forward<Args>(args)...);
            sparse.set(entity_id, SlotRef { it, slot_idx });
            return { &it->value, slot_idx };
        }

        template<class... Args>
        inline T* emplace_for(EntityId entity_id, Args&&... args) {
            return emplace_for_with_slot(entity_id, std::forward<Args>(args)...).first;
        }

        inline bool remove_by_id(EntityId entity_id) override {
            auto* ref = sparse.find(entity_id);
            if (ref == nullptr) {
                return false;
            }
            for (const auto& obs : observers) {
                if (obs.on_remove != nullptr) {
                    obs.on_remove(obs.ctx, entity_id);
                }
            }
            HiveIter it = ref->iter;
            const std::size_t freed_slot = ref->slot_index;
            if constexpr (ComponentTraits<T>::cleanup) {
                it->value.cleanup();
            }
            if constexpr (ComponentTraits<T>::bind) {
                it->value.bind(Entity::null());
            }
            sparse.erase(entity_id);
            storage.erase(it);
            free_slots.push_back(freed_slot);
            return true;
        }

        inline void clear() override {
            for (const auto& obs : observers) {
                if (obs.on_clear != nullptr) {
                    obs.on_clear(obs.ctx);
                }
            }
            if constexpr (ComponentTraits<T>::cleanup || ComponentTraits<T>::bind) {
                storage.for_each([](Entry& entry) {
                    if constexpr (ComponentTraits<T>::cleanup) {
                        entry.value.cleanup();
                    }
                    if constexpr (ComponentTraits<T>::bind) {
                        entry.value.bind(Entity::null());
                    }
                });
            }
            storage.clear();
            sparse.clear();
            free_slots.clear();
            next_slot = 0;
        }
    };

} // namespace alib0::ecs

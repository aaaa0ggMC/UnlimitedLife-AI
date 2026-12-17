#pragma once

#include <alib0/ecs/component_pool.h>
#include <alib0/ecs/concepts.h>
#include <alib0/ecs/cycle_checker.h>
#include <alib0/ecs/entity.h>
#include <alib0/error.h>
#include <alib0/storage/hash_map.h>

#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <memory_resource>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace alib0::ecs {

    namespace internal {

        /// 编译期 FNV-1a 64-bit 哈希（保证跨 .so/.dll/可执行文件类型 ID 100% 一致，无需 RTTI 或 -rdynamic）
        [[nodiscard]] consteval std::uintptr_t ecs_fnv1a_64(const char* s) noexcept {
            std::uint64_t h = 14695981039346656037ULL;
            while (*s != '\0') {
                h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(*s++));
                h *= 1099511628211ULL;
            }
            return static_cast<std::uintptr_t>(h);
        }

        /// 无 RTTI 跨 DSO 唯一类型 ID（编译期常量）
        template<class T>
        [[nodiscard]] consteval std::uintptr_t ecs_type_id() noexcept {
            return ecs_fnv1a_64(__PRETTY_FUNCTION__);
        }

        /// 组合类型列表唯一 ID（用于缓存 ArchetypeGroup<Components...>）
        template<class... Ts>
        [[nodiscard]] consteval std::uintptr_t ecs_group_id() noexcept {
            return ecs_fnv1a_64(__PRETTY_FUNCTION__);
        }

    } // namespace internal

    struct EntityWrapper;
    template<class... Components>
    struct View;
    template<class... Components>
    struct ArchetypeGroup;

    /// ECS 核心实体管理器：Hive 4K 稳定块存储 + 分页稀疏索引 + 可选 ArchetypeGroup 指针缓存表
    struct EntityManager {
    private:
        friend struct EntityWrapper;
        template<class... Components>
        friend struct View;
        template<class... Components>
        friend struct ArchetypeGroup;

        struct EntitySlot {
            std::uint32_t version { 0 };
            bool alive { false };
        };

        struct PmrDeleter {
            std::pmr::memory_resource* mem { nullptr };
            void (*destroy)(void*, std::pmr::memory_resource*) { nullptr };

            void operator()(void* ptr) const noexcept {
                if (ptr != nullptr && destroy != nullptr) {
                    destroy(ptr, mem);
                }
            }
        };

        using PoolPtr = std::unique_ptr<void, PmrDeleter>;
        using GroupPtr = std::unique_ptr<void, PmrDeleter>;

        template<class T>
        static void destroy_pmr_obj(void* ptr, std::pmr::memory_resource* mem) noexcept {
            auto* obj = static_cast<T*>(ptr);
            obj->~T();
            mem->deallocate(obj, sizeof(T), alignof(T));
        }

        std::pmr::memory_resource* mem_res;
        std::size_t pool_reserve_size { 0 };
        std::pmr::vector<EntitySlot> entity_slots;
        std::pmr::vector<EntityId> free_entity_ids;
        std::size_t live_entity_count { 0 };

        // 注意析构顺序：component_pools 在 groups 之后销毁（声明顺序：pools 在前，groups 在后 -> groups 先析构，再销毁 pools）
        HashMap<std::uintptr_t, PoolPtr> component_pools;
        HashMap<std::uintptr_t, GroupPtr> archetype_groups;

        template<class T>
        [[nodiscard]] inline ComponentPool<T>* get_pool_unsafe() const noexcept {
            auto* ptr = component_pools.find_ptr(internal::ecs_type_id<T>());
            return ptr ? static_cast<ComponentPool<T>*>(ptr->get()) : nullptr;
        }

    public:
        template<class T>
        using ref_t = alib0::ecs::ref_t<T>;

        explicit EntityManager(
            std::size_t entity_reserve_size = 0,
            std::size_t pool_reserve = 0,
            std::pmr::memory_resource* mem = std::pmr::get_default_resource()
        )
            : mem_res(mem)
            , pool_reserve_size(pool_reserve)
            , entity_slots(mem)
            , free_entity_ids(mem)
            , component_pools(mem)
            , archetype_groups(mem) {
            if (entity_reserve_size > 0) {
                entity_slots.reserve(entity_reserve_size);
            }
        }

        EntityManager(const EntityManager&) = delete;
        EntityManager& operator=(const EntityManager&) = delete;

        [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept {
            return mem_res;
        }

        // ==================== 实体生命周期 ====================

        [[nodiscard]] inline bool is_valid(const Entity& e) const noexcept {
            if (e.id == 0 || e.id > entity_slots.size()) {
                return false;
            }
            const EntitySlot& slot = entity_slots[static_cast<std::size_t>(e.id - 1)];
            return slot.alive && slot.version == e.version;
        }

        [[nodiscard]] inline Entity get_entity_by_id(EntityId eid) const noexcept {
            if (eid == 0 || eid > entity_slots.size()) {
                return Entity::null();
            }
            const EntitySlot& slot = entity_slots[static_cast<std::size_t>(eid - 1)];
            if (!slot.alive) {
                return Entity::null();
            }
            return Entity { eid, slot.version };
        }

        [[nodiscard]] inline Entity create_entity() {
            if (!free_entity_ids.empty()) {
                const EntityId eid = free_entity_ids.back();
                free_entity_ids.pop_back();
                EntitySlot& slot = entity_slots[static_cast<std::size_t>(eid - 1)];
                slot.alive = true;
                ++live_entity_count;
                return Entity { eid, slot.version };
            }
            entity_slots.push_back(EntitySlot { .version = 0, .alive = true });
            ++live_entity_count;
            return Entity { static_cast<EntityId>(entity_slots.size()), 0 };
        }

        inline bool destroy_entity(const Entity& e, Reporter rep = Reporter::silent()) {
            if (!is_valid(e)) {
                rep.report(ErrorECS::InvalidEntity, "EntityManager::destroy_entity called on invalid or stale entity {}", e);
                return false;
            }
            for (auto& [_, ptr] : component_pools) {
                static_cast<internal::PoolBase*>(ptr.get())->remove_by_id(e.id);
            }
            EntitySlot& slot = entity_slots[static_cast<std::size_t>(e.id - 1)];
            slot.alive = false;
            ++slot.version;
            free_entity_ids.push_back(e.id);
            --live_entity_count;
            return true;
        }

        [[nodiscard]] inline std::size_t entity_count() const noexcept {
            return live_entity_count;
        }

        [[nodiscard]] inline std::size_t get_entity_pool_size() const noexcept {
            return entity_slots.size();
        }

        inline void clear() {
            free_entity_ids.reserve(entity_slots.size());
            for (auto& [_, ptr] : component_pools) {
                static_cast<internal::PoolBase*>(ptr.get())->clear();
            }
            // Reuse slots in ascending order without resurrecting pre-clear handles.
            free_entity_ids.clear();
            for (auto i = entity_slots.size(); i > 0; --i) {
                auto& slot = entity_slots[i - 1];
                if (slot.alive) ++slot.version;
                slot.alive = false;
                free_entity_ids.push_back(static_cast<EntityId>(i));
            }
            live_entity_count = 0;
        }

        // ==================== 组件池管理 ====================

        template<class T>
        inline ComponentPool<T>* add_component_pool() {
            const std::uintptr_t tid = internal::ecs_type_id<T>();
            auto it = component_pools.find(tid);
            if (it != component_pools.end()) {
                return static_cast<ComponentPool<T>*>(it->second.get());
            }
            void* raw = mem_res->allocate(sizeof(ComponentPool<T>), alignof(ComponentPool<T>));
            auto* pool = ::new (raw) ComponentPool<T>(pool_reserve_size, mem_res);
            component_pools.emplace(
                tid,
                PoolPtr(pool, PmrDeleter { mem_res, &EntityManager::destroy_pmr_obj<ComponentPool<T>> })
            );
            return pool;
        }

        template<class T>
        inline ComponentPool<T>& get_or_create_pool() {
            return *add_component_pool<T>();
        }

        template<class T>
        [[nodiscard]] inline ComponentPool<T>* get_component_pool() const noexcept {
            return get_pool_unsafe<T>();
        }

        // ==================== 组件增删查改与依赖注入 ====================

        template<class T>
        [[nodiscard]] inline bool has_component(const Entity& e) const noexcept {
            if (!is_valid(e)) return false;
            auto* p = get_pool_unsafe<T>();
            return (p != nullptr) && p->has(e.id);
        }

        template<class T>
        [[nodiscard]] inline T* get_component_raw(const Entity& e) const noexcept {
            if (!is_valid(e)) return nullptr;
            auto* p = get_pool_unsafe<T>();
            return (p != nullptr) ? p->get_raw(e.id) : nullptr;
        }

        template<class T>
        [[nodiscard]] inline std::optional<ref_t<T>> get_component(const Entity& e) const noexcept {
            if (T* ptr = get_component_raw<T>(e)) {
                return ref_t<T>(ptr);
            }
            return std::nullopt;
        }

        /// 挂载组件（支持 Dependency 自动递归挂载与编译期循环依赖检测；无效实体通过 Reporter 上报 ErrorECS::InvalidEntity）
        template<class T, class DepStack = ComponentStack<>, class... Args>
        inline ref_t<T> add_component(const Entity& e, Args&&... args) {
            return add_component_reported<T, DepStack>(e, Reporter(), std::forward<Args>(args)...);
        }

        template<class T, class DepStack = ComponentStack<>, class... Args>
        inline ref_t<T> add_component_reported(const Entity& e, Reporter rep, Args&&... args) {
            if (!is_valid(e)) {
                rep.report(
                    ErrorECS::InvalidEntity,
                    "EntityManager::add_component<{}> called on invalid or destroyed entity {}",
                    component_type_name<T>(),
                    e
                );
                return ref_t<T>(nullptr);
            }

            ComponentPool<T>* p = add_component_pool<T>();
            if (T* existing = p->get_raw(e.id)) {
                return ref_t<T>(existing);
            }

            auto create_and_bind = [&](auto&& deps) -> ref_t<T> {
                auto [comp, slot_idx] = p->emplace_for_with_slot(e.id, std::forward<Args>(args)...);
                if constexpr (ComponentTraits<T>::bind) {
                    comp->bind(e);
                }
                if constexpr (ComponentTraits<T>::dependency && ComponentTraits<T>::bind_dependency) {
                    comp->bind_dep(deps);
                }
                if constexpr (ComponentTraits<T>::slot_id) {
                    comp->slot(slot_idx);
                }
                p->notify_added(e);
                return ref_t<T>(comp);
            };

            if constexpr (ComponentTraits<T>::dependency) {
                using NextStack = typename DepStack::template add_t<T>;
                static_assert(!NextStack::template check_cycle<T>(), "Cyclic component dependency detected!");

                typename T::Dependency::deptup_t deps =
                    []<class... DepTs>(EntityManager& em, const Entity& ent, Reporter r, ComponentStack<DepTs...>) {
                        return std::make_tuple(
                            em.add_component_reported<DepTs, NextStack>(ent, r)...
                        );
                    }(*this, e, rep, typename T::Dependency {});

                return create_and_bind(deps);
            } else {
                return create_and_bind(std::ignore);
            }
        }

        /// 移除组件（成功返回 true；失败可通过 Reporter 获取 ErrorECS::InvalidEntity / PoolNotFound / ComponentNotFound）
        template<class T>
        inline bool remove_component(const Entity& e, Reporter rep = Reporter::silent()) {
            if (!is_valid(e)) {
                rep.report(ErrorECS::InvalidEntity, "EntityManager::remove_component called on invalid entity {}", e);
                return false;
            }
            ComponentPool<T>* p = get_pool_unsafe<T>();
            if (p == nullptr) {
                rep.report(ErrorECS::PoolNotFound, "EntityManager::remove_component: pool for {} not found", component_type_name<T>());
                return false;
            }
            if (!p->remove_by_id(e.id)) {
                rep.report(ErrorECS::ComponentNotFound, "EntityManager::remove_component: entity {} does not have {}", e, component_type_name<T>());
                return false;
            }
            return true;
        }

        // ==================== 批处理遍历 ====================

        /// 遍历所有存活的 T 组件（支持 `fn(T&)` 与 `fn(Entity, T&)` 两种签名）
        template<class T, IsForEachCallable<T> Fn>
        inline void update(Fn&& fn) {
            ComponentPool<T>* pool = get_pool_unsafe<T>();
            if (pool == nullptr) return;
            pool->storage.for_each([&](typename ComponentPool<T>::Entry& entry) {
                if constexpr (requires { fn(Entity {}, entry.value); }) {
                    fn(get_entity_by_id(entry.entity_id), entry.value);
                } else {
                    fn(entry.value);
                }
            });
        }

        /// 分发 `comp.update(args...)` 至所有存活的 T 组件
        template<class T, class... Args>
            requires (NeedUpdate<T, Args...> && !(sizeof...(Args) == 1 && (IsForEachCallable<Args, T> && ...)))
        inline void update(Args&&... args) {
            ComponentPool<T>* pool = get_pool_unsafe<T>();
            if (pool == nullptr) return;
            pool->storage.for_each([&](typename ComponentPool<T>::Entry& entry) {
                entry.value.update(args...);
            });
        }

        // ==================== 视图查询 & Archetype 缓存组 ====================

        /// 零维护开销即时多组件联合查询视图（自动选最小组件池做主遍历 + O(1) 分页稀疏表过滤）
        template<class... Components>
            requires (sizeof...(Components) >= 1)
        [[nodiscard]] inline View<Components...> view() noexcept;

        /// 获取或创建 Archetype 指针缓存组（基于 Hive 稳定地址直接缓存 (Entity, Components*...) 稠密数组，高频遍历零稀疏查表）
        template<class... Components>
            requires (sizeof...(Components) >= 1)
        [[nodiscard]] inline ArchetypeGroup<Components...>& group();

        /// 便捷实体包装器
        [[nodiscard]] inline EntityWrapper wrap(const Entity& e) noexcept;
        [[nodiscard]] inline EntityWrapper create_wrapper();
    };

    // ==================== EntityWrapper ====================

    struct EntityWrapper {
    private:
        EntityManager& em;
        Entity e {};

    public:
        inline explicit EntityWrapper(EntityManager& manager)
            : em(manager)
            , e(manager.create_entity()) {}

        inline EntityWrapper(EntityManager& manager, const Entity& et) noexcept
            : em(manager) {
            set_entity(et);
        }

        [[nodiscard]] inline Entity get_entity() const noexcept { return e; }
        [[nodiscard]] inline bool is_null() const noexcept { return e.is_null(); }
        [[nodiscard]] inline bool is_valid() const noexcept { return em.is_valid(e); }
        [[nodiscard]] inline explicit operator bool() const noexcept { return is_valid(); }
        [[nodiscard]] inline operator Entity() const noexcept { return e; }

        inline void set_entity(const Entity& et) noexcept {
            e = em.is_valid(et) ? et : Entity::null();
        }

        template<class T>
        [[nodiscard]] inline bool has() const noexcept {
            return em.has_component<T>(e);
        }

        template<class T>
        [[nodiscard]] inline T* get_raw() const noexcept {
            return em.get_component_raw<T>(e);
        }

        template<class T>
        [[nodiscard]] inline std::optional<ref_t<T>> get() const noexcept {
            return em.get_component<T>(e);
        }

        template<class T, class... Args>
        inline ref_t<T> add(Args&&... args) {
            return em.add_component<T>(e, std::forward<Args>(args)...);
        }

        template<class... Cs>
        inline std::tuple<ref_t<Cs>...> adds() {
            return std::make_tuple(em.add_component<Cs>(e)...);
        }

        template<class T>
        inline bool remove(Reporter rep = Reporter::silent()) {
            return em.remove_component<T>(e, rep);
        }

        inline bool destroy(Reporter rep = Reporter::silent()) {
            const bool ok = em.destroy_entity(e, rep);
            e = Entity::null();
            return ok;
        }
    };

    // ==================== 即时多组件联合视图 View<Components...> ====================

    template<class... Components>
    struct View {
        static_assert(sizeof...(Components) >= 1, "View requires at least one component type");

        using PoolTuple = std::tuple<ComponentPool<Components>*...>;

        EntityManager* em { nullptr };
        PoolTuple pools {};
        std::size_t lead_index { 0 };
        bool valid_pools { false };

        explicit View(EntityManager& manager) noexcept
            : em(&manager)
            , pools(manager.get_component_pool<Components>()...) {
            std::size_t best_size = std::numeric_limits<std::size_t>::max();
            bool all_present = true;
            std::size_t idx = 0;
            std::apply([&](auto*... ps) {
                (([&](auto* p) {
                    if (p == nullptr) {
                        all_present = false;
                    } else if (p->size() < best_size) {
                        best_size = p->size();
                        lead_index = idx;
                    }
                    ++idx;
                })(ps), ...);
            }, pools);
            valid_pools = all_present && best_size > 0;
        }

        /// 高速回调遍历（直接走最小组件池的 Hive::for_each + O(1) 分页稀疏表直查，零迭代器状态开销）
        template<class Fn>
        inline void each(Fn&& fn) const {
            if (!valid_pools) return;
            dispatch_each<0>(std::forward<Fn>(fn));
        }

        /// `each` 别名（兼容 alib5::ecs::View::for_each）
        template<class Fn>
        inline void for_each(Fn&& fn) const {
            each(std::forward<Fn>(fn));
        }

        /// 统计同时满足全部组件的实体数量
        [[nodiscard]] inline std::size_t count() const noexcept {
            if (!valid_pools) return 0;
            if constexpr (sizeof...(Components) == 1) {
                return std::get<0>(pools)->size();
            } else {
                std::size_t n = 0;
                each([&](auto&...) noexcept { ++n; });
                return n;
            }
        }

        /// 判断当前视图是否为空
        [[nodiscard]] inline bool empty() const noexcept {
            if (!valid_pools) return true;
            if constexpr (sizeof...(Components) == 1) {
                return std::get<0>(pools)->size() == 0;
            } else {
                return begin() == end();
            }
        }

        /// 前向迭代器，支持 `for (auto [e, a, b] : em.view<A, B>())` 结构化绑定（始终以最小组件池为驱动游标）
        struct Iterator {
            using iterator_category = std::forward_iterator_tag;
            using difference_type = std::ptrdiff_t;
            using value_type = std::tuple<Entity, Components&...>;

            template<std::size_t I>
            struct LeadRange {
                using PoolT = std::tuple_element_t<I, std::tuple<ComponentPool<Components>...>>;
                typename PoolT::HiveIter cur {};
                typename PoolT::HiveIter end_it {};
            };

            template<class Seq>
            struct VariantHelper;
            template<std::size_t... Is>
            struct VariantHelper<std::index_sequence<Is...>> {
                using type = std::variant<LeadRange<Is>...>;
            };

            using CursorVariant = typename VariantHelper<std::make_index_sequence<sizeof...(Components)>>::type;

            const View* view { nullptr };
            CursorVariant cursor {};

            Iterator() noexcept = default;
            Iterator(const View* v, CursorVariant c) noexcept
                : view(v), cursor(std::move(c)) {
                advance_to_match();
            }

            inline void advance_to_match() noexcept {
                if (view == nullptr) return;
                std::visit([&]<std::size_t I>(LeadRange<I>& rng) noexcept {
                    while (rng.cur != rng.end_it) {
                        const EntityId eid = rng.cur->entity_id;
                        if (all_match<I>(eid, std::make_index_sequence<sizeof...(Components)>{})) {
                            return;
                        }
                        ++rng.cur;
                    }
                }, cursor);
            }

            template<std::size_t LeadI, std::size_t... Is>
            [[nodiscard]] inline bool all_match(EntityId eid, std::index_sequence<Is...>) const noexcept {
                return ((Is == LeadI || std::get<Is>(view->pools)->has(eid)) && ...);
            }

            template<std::size_t LeadI, std::size_t... Is>
            [[nodiscard]] inline value_type make_tuple_at(
                const LeadRange<LeadI>& rng,
                EntityId eid,
                std::index_sequence<Is...>
            ) const noexcept {
                return value_type {
                    view->em->get_entity_by_id(eid),
                    deref_one<LeadI, Is>(rng, eid)...
                };
            }

            template<std::size_t LeadI, std::size_t I>
            [[nodiscard]] inline auto& deref_one(const LeadRange<LeadI>& rng, EntityId eid) const noexcept {
                if constexpr (I == LeadI) {
                    return rng.cur->value;
                } else {
                    return *std::get<I>(view->pools)->get_raw(eid);
                }
            }

            [[nodiscard]] inline value_type operator*() const noexcept {
                return std::visit([&]<std::size_t I>(const LeadRange<I>& rng) noexcept -> value_type {
                    return make_tuple_at<I>(rng, rng.cur->entity_id, std::make_index_sequence<sizeof...(Components)>{});
                }, cursor);
            }

            inline Iterator& operator++() noexcept {
                std::visit([](auto& rng) noexcept { ++rng.cur; }, cursor);
                advance_to_match();
                return *this;
            }

            inline Iterator operator++(int) noexcept {
                Iterator tmp = *this;
                ++(*this);
                return tmp;
            }

            [[nodiscard]] inline bool operator==(const Iterator& other) const noexcept {
                if (view == nullptr && other.view == nullptr) return true;
                if (cursor.index() != other.cursor.index()) return false;
                return std::visit([&]<std::size_t I>(const LeadRange<I>& a) noexcept {
                    return a.cur == std::get<I>(other.cursor).cur;
                }, cursor);
            }
        };

        [[nodiscard]] inline Iterator begin() const noexcept {
            if (!valid_pools) {
                return Iterator {};
            }
            return make_iter<0>(false);
        }

        [[nodiscard]] inline Iterator end() const noexcept {
            if (!valid_pools) {
                return Iterator {};
            }
            return make_iter<0>(true);
        }

    private:
        template<std::size_t LeadIdx>
        [[nodiscard]] inline Iterator make_iter(bool is_end) const noexcept {
            if constexpr (LeadIdx < sizeof...(Components)) {
                if (lead_index == LeadIdx) {
                    auto* p = std::get<LeadIdx>(pools);
                    typename Iterator::template LeadRange<LeadIdx> rng {
                        is_end ? p->storage.end() : p->storage.begin(),
                        p->storage.end()
                    };
                    return Iterator { this, typename Iterator::CursorVariant(std::in_place_index<LeadIdx>, rng) };
                }
                return make_iter<LeadIdx + 1>(is_end);
            }
            return Iterator {};
        }
        template<std::size_t LeadIdx, class Fn>
        inline void dispatch_each(Fn&& fn) const {
            if constexpr (LeadIdx < sizeof...(Components)) {
                if (lead_index == LeadIdx) {
                    auto* lead_pool = std::get<LeadIdx>(pools);
                    lead_pool->storage.for_each([&](auto& entry) {
                        const EntityId eid = entry.entity_id;
                        invoke_if_all_present<LeadIdx>(eid, entry.value, fn, std::make_index_sequence<sizeof...(Components)>{});
                    });
                } else {
                    dispatch_each<LeadIdx + 1>(std::forward<Fn>(fn));
                }
            }
        }

        template<std::size_t LeadIdx, class LeadComp, class Fn, std::size_t... Is>
        inline void invoke_if_all_present(
            EntityId eid,
            LeadComp& lead_val,
            Fn& fn,
            std::index_sequence<Is...>
        ) const {
            std::tuple<Components*...> ptrs {
                ([&]() -> std::tuple_element_t<Is, std::tuple<Components*...>> {
                    if constexpr (Is == LeadIdx) {
                        return &lead_val;
                    } else {
                        return std::get<Is>(pools)->get_raw(eid);
                    }
                })()...
            };
            const bool ok = ((Is == LeadIdx || std::get<Is>(ptrs) != nullptr) && ...);
            if (!ok) return;

            if constexpr (requires { fn(Entity {}, *std::get<Is>(ptrs)...); }) {
                fn(em->get_entity_by_id(eid), *std::get<Is>(ptrs)...);
            } else {
                fn(*std::get<Is>(ptrs)...);
            }
        }
    };

    // ==================== Archetype 指针缓存组 ArchetypeGroup<Components...> ====================

    /// 基于 Hive 稳定指针的稠密 Archetype 指针缓存表：订阅组件池增删事件，O(1) swap-and-pop 维护，遍历零稀疏查表
    template<class... Components>
    struct ArchetypeGroup {
        using RowTuple = std::tuple<Entity, Components*...>;
        using PoolTuple = std::tuple<ComponentPool<Components>*...>;

        struct RowIndex {
            std::size_t plus_one { 0 };
            [[nodiscard]] inline explicit operator bool() const noexcept { return plus_one != 0; }
        };

        EntityManager* em { nullptr };
        PoolTuple pools {};
        std::pmr::vector<RowTuple> rows;
        internal::PagedSparseMap<RowIndex> entity_to_row;

        explicit ArchetypeGroup(EntityManager& manager)
            : em(&manager)
            , pools(manager.add_component_pool<Components>()...)
            , rows(manager.get_allocator())
            , entity_to_row(manager.get_allocator()) {
            // 1. 回填当前已满足所有组件的实体
            View<Components...> init_view(manager);
            init_view.each([this](Entity e, Components&... comps) {
                insert_row(e, &comps...);
            });

            // 2. 向各组件池注册轻量级变更观察者
            const internal::PoolObserver obs {
                .ctx = this,
                .on_add = &ArchetypeGroup::handle_add,
                .on_remove = &ArchetypeGroup::handle_remove,
                .on_clear = &ArchetypeGroup::handle_clear
            };
            std::apply([&](auto*... ps) {
                (ps->add_observer(obs), ...);
            }, pools);
        }

        [[nodiscard]] inline std::size_t size() const noexcept { return rows.size(); }
        [[nodiscard]] inline bool empty() const noexcept { return rows.empty(); }

        /// 最高速遍历：直接线性扫描稠密指针元组，零稀疏表查表、零分支过滤
        template<class Fn>
        inline void each(Fn&& fn) {
            for (auto& row : rows) {
                invoke_row(row, fn, std::make_index_sequence<sizeof...(Components)>{});
            }
        }

        struct Iterator {
            using iterator_category = std::random_access_iterator_tag;
            using difference_type = std::ptrdiff_t;
            using value_type = std::tuple<Entity, Components&...>;

            RowTuple* ptr { nullptr };

            template<std::size_t... Is>
            [[nodiscard]] inline value_type deref(std::index_sequence<Is...>) const noexcept {
                return value_type { std::get<0>(*ptr), *std::get<Is + 1>(*ptr)... };
            }

            [[nodiscard]] inline value_type operator*() const noexcept {
                return deref(std::make_index_sequence<sizeof...(Components)>{});
            }

            [[nodiscard]] inline value_type operator[](difference_type n) const noexcept {
                return *(*this + n);
            }

            inline Iterator& operator++() noexcept { ++ptr; return *this; }
            inline Iterator operator++(int) noexcept { Iterator t = *this; ++ptr; return t; }
            inline Iterator& operator--() noexcept { --ptr; return *this; }
            inline Iterator operator--(int) noexcept { Iterator t = *this; --ptr; return t; }
            inline Iterator& operator+=(difference_type n) noexcept { ptr += n; return *this; }
            inline Iterator& operator-=(difference_type n) noexcept { ptr -= n; return *this; }
            [[nodiscard]] inline Iterator operator+(difference_type n) const noexcept { return Iterator { ptr + n }; }
            [[nodiscard]] inline Iterator operator-(difference_type n) const noexcept { return Iterator { ptr - n }; }
            [[nodiscard]] friend inline Iterator operator+(difference_type n, const Iterator& it) noexcept { return Iterator { it.ptr + n }; }
            [[nodiscard]] inline difference_type operator-(const Iterator& o) const noexcept { return ptr - o.ptr; }
            [[nodiscard]] inline bool operator==(const Iterator& o) const noexcept { return ptr == o.ptr; }
            [[nodiscard]] inline auto operator<=>(const Iterator& o) const noexcept { return ptr <=> o.ptr; }
        };

        [[nodiscard]] inline Iterator begin() noexcept { return Iterator { rows.data() }; }
        [[nodiscard]] inline Iterator end() noexcept { return Iterator { rows.data() + rows.size() }; }

    private:
        template<class Fn, std::size_t... Is>
        static inline void invoke_row(RowTuple& row, Fn& fn, std::index_sequence<Is...>) {
            if constexpr (requires { fn(std::get<0>(row), *std::get<Is + 1>(row)...); }) {
                fn(std::get<0>(row), *std::get<Is + 1>(row)...);
            } else {
                fn(*std::get<Is + 1>(row)...);
            }
        }

        inline void insert_row(Entity e, Components*... ptrs) {
            if (entity_to_row.find(e.id) != nullptr) {
                return;
            }
            const std::size_t idx = rows.size();
            rows.emplace_back(e, ptrs...);
            entity_to_row.set(e.id, RowIndex { idx + 1 });
        }

        static void handle_add(void* ctx, Entity e) {
            auto* self = static_cast<ArchetypeGroup*>(ctx);
            if (self->entity_to_row.find(e.id) != nullptr) {
                return;
            }
            std::tuple<Components*...> ptrs = std::apply([&](auto*... ps) {
                return std::make_tuple(ps->get_raw(e.id)...);
            }, self->pools);
            const bool all_ok = std::apply([](auto*... ps) {
                return ((ps != nullptr) && ...);
            }, ptrs);
            if (all_ok) {
                std::apply([&](auto*... ps) {
                    self->insert_row(e, ps...);
                }, ptrs);
            }
        }

        static void handle_remove(void* ctx, EntityId eid) {
            auto* self = static_cast<ArchetypeGroup*>(ctx);
            auto* slot = self->entity_to_row.find(eid);
            if (slot == nullptr) {
                return;
            }
            const std::size_t idx = slot->plus_one - 1;
            const std::size_t last = self->rows.size() - 1;
            if (idx != last) {
                self->rows[idx] = self->rows[last];
                const EntityId moved_eid = std::get<0>(self->rows[idx]).id;
                self->entity_to_row.set(moved_eid, RowIndex { idx + 1 });
            }
            self->rows.pop_back();
            self->entity_to_row.erase(eid);
        }

        static void handle_clear(void* ctx) {
            auto* self = static_cast<ArchetypeGroup*>(ctx);
            self->rows.clear();
            self->entity_to_row.clear();
        }
    };

    // ==================== EntityManager 尾置内联实现 ====================

    template<class... Components>
        requires (sizeof...(Components) >= 1)
    inline View<Components...> EntityManager::view() noexcept {
        return View<Components...>(*this);
    }

    template<class... Components>
        requires (sizeof...(Components) >= 1)
    inline ArchetypeGroup<Components...>& EntityManager::group() {
        const std::uintptr_t gid = internal::ecs_group_id<Components...>();
        auto it = archetype_groups.find(gid);
        if (it != archetype_groups.end()) {
            return *static_cast<ArchetypeGroup<Components...>*>(it->second.get());
        }
        void* raw = mem_res->allocate(sizeof(ArchetypeGroup<Components...>), alignof(ArchetypeGroup<Components...>));
        auto* grp = ::new (raw) ArchetypeGroup<Components...>(*this);
        archetype_groups.emplace(
            gid,
            GroupPtr(grp, PmrDeleter { mem_res, &EntityManager::destroy_pmr_obj<ArchetypeGroup<Components...>> })
        );
        return *grp;
    }

    inline EntityWrapper EntityManager::wrap(const Entity& e) noexcept {
        return EntityWrapper(*this, e);
    }

    inline EntityWrapper EntityManager::create_wrapper() {
        return EntityWrapper(*this);
    }

} // namespace alib0::ecs

#pragma once

#include <alib0/ecs/entity.h>

#include <concepts>
#include <cstddef>
#include <format>
#include <iterator>
#include <meta>
#include <string_view>
#include <utility>

namespace alib0::ecs {

    /// 组件移除或池清空时立即执行清理钩子
    template<class T>
    concept NeedCleanup = requires(T& t) { t.cleanup(); };

    /// 可选标记基类（零虚表开销）
    struct INeedCleanup {};

    /// 组件就地重置钩子（可选）
    template<class T, class... Args>
    concept NeedReset = requires(T& t, Args&&... args) {
        t.reset(std::forward<Args>(args)...);
    };

    struct INeedReset {};

    /// 实体绑定钩子：创建时传入宿主 Entity，销毁/移除时传入 Entity::null()
    template<class T>
    concept NeedBind = requires(T& t, Entity e) { t.bind(e); };

    struct IBindEntity {
        Entity bound_entity {};

        inline void bind(const Entity& e) noexcept {
            bound_entity = e;
        }

        [[nodiscard]] inline const Entity& get_bound() const noexcept {
            return bound_entity;
        }
    };

    /// 槽位索引注入钩子：创建时注入实体关联的 0-based 槽位号
    template<class T>
    concept NeedSlotId = requires(T& t, std::size_t index) { t.slot(index); };

    struct ISlotComponent {
        std::size_t m_slot { 0 };

        inline void slot(std::size_t i) noexcept {
            m_slot = i;
        }

        [[nodiscard]] inline std::size_t get_slot() const noexcept {
            return m_slot;
        }
    };

    /// 组件依赖声明约束：要求声明 `using Dependency = ComponentStack<...>;`
    template<class T>
    concept NeedDependency = requires { typename T::Dependency; };

    /// 组件依赖注入钩子：接收 `Dependency::deptup_t`
    template<class T, class Tup>
    concept NeedBindDependency = requires(T& t, Tup& tup) {
        t.bind_dep(tup);
    };

    /// 统一更新钩子：供 `EntityManager::update<T>(args...)` 分发
    template<class T, class... Args>
    concept NeedUpdate = requires(T& t, Args&&... args) {
        t.update(std::forward<Args>(args)...);
    };

    /// 面向组件池遍历的可调用对象约束（支持 `fn(Comp&)` 或 `fn(Entity, Comp&)`）
    template<class Fn, class CompT>
    concept IsForEachCallable =
        requires(Fn&& fn, CompT& c) { std::forward<Fn>(fn)(c); } ||
        requires(Fn&& fn, Entity e, CompT& c) { std::forward<Fn>(fn)(e, c); };

    /// 编译期反射提取类型显示名（严格在 consteval lambda 内捕获 std::meta::exception，完全无 RTTI 依赖）
    template<class T>
    [[nodiscard]] consteval std::string_view component_type_name() noexcept {
        return []() consteval -> std::string_view {
            try {
                return std::meta::display_string_of(^^T);
            } catch (const std::meta::exception&) {
                return "<unknown>";
            }
        }();
    }

    /// 静态聚合检测组件支持的全部可选行为
    template<class T>
    struct ComponentTraits {
        static constexpr bool dependency = NeedDependency<T>;

        static constexpr bool compute_bind_dependency() noexcept {
            if constexpr (dependency) {
                return NeedBindDependency<T, typename T::Dependency::deptup_t>;
            } else {
                return false;
            }
        }

        static constexpr bool bind_dependency = compute_bind_dependency();
        static constexpr bool cleanup = NeedCleanup<T>;
        static constexpr bool bind = NeedBind<T>;
        static constexpr bool slot_id = NeedSlotId<T>;

        template<class... Args>
        static constexpr bool reset = NeedReset<T, Args...>;

        template<class... Args>
        static constexpr bool update = NeedUpdate<T, Args...>;

        template<class Target>
        static void write_to_log(Target& target) {
            constexpr auto yn = [](bool v) noexcept -> std::string_view { return v ? "Y" : "N"; };
            std::format_to(
                std::back_inserter(target),
                "\n{}:\n"
                "\tDependency            :{}\n"
                "\tCleanup               :{}\n"
                "\tBindEntity            :{}\n"
                "\tBindSlotId            :{}\n"
                "\tBindDependency        :{}\n"
                "\tHasEmptyReset         :{}\n"
                "\tHasEmptyUpdate        :{}",
                component_type_name<T>(),
                yn(dependency),
                yn(cleanup),
                yn(bind),
                yn(slot_id),
                yn(bind_dependency),
                yn(requires(T& t) { t.reset(); }),
                yn(requires(T& t) { t.update(); })
            );
        }

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            write_to_log(ctx.cache_str);
            return std::move(ctx);
        }
    };

} // namespace alib0::ecs

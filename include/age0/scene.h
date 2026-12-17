#pragma once

#include <age0/components.h>
#include <age0/context.h>
#include <age0/error.h>
#include <age0/render_target.h>
#include <alib0/ecs.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace age0 {

    class Scene;

    namespace internal {
        /// 场景共享生命周期哨兵：供 Camera / RenderTarget 等持有 std::weak_ptr，
        /// 避免 Scene 移动或析构后原始 Scene* 悬空；同时承载层级结构版本号。
        struct SceneLifetime {
            Scene*                     scene { nullptr };
            alib0::ecs::EntityManager* ecs { nullptr };
            u64                        scene_id { 0 };
            u64                        hierarchy_version { 1 };
            bool                       alive { false };
        };
    } // namespace internal

    /// 场景系统唯一句柄（用于 remove_update_system / remove_render_system）
    using SystemId = u64;

    /// 场景创建规格
    struct SceneCreateInfo {
        std::string name { "DefaultScene" };
        usize entity_reserve { 256 };
        usize pool_reserve { 64 };
    };

    /// AGE0 场景对象：以 alib0::ecs::EntityManager 为底座，提供实体/组件管理、按序 Update/Render 系统管线与 RenderTarget 双分发绘制
    class Scene {
    public:
        using Entity         = alib0::ecs::Entity;
        using EntityId       = alib0::ecs::EntityId;
        using EntityWrapper  = alib0::ecs::EntityWrapper;
        using UpdateSystemFn = std::function<void(Scene&, f32)>;
        using RenderSystemFn = std::function<void(Scene&, RenderTarget&)>;

        Scene() noexcept = default;
        ~Scene();

        Scene(const Scene&) = delete;
        Scene& operator=(const Scene&) = delete;

        Scene(Scene&& other) noexcept;
        Scene& operator=(Scene&& other) noexcept;

        /// 依赖 Context 创建场景（共享 Context 生命周期控制块）
        bool create(
            Context& ctx,
            const SceneCreateInfo& info = {},
            Reporter rep = Reporter::silent()
        );

        void destroy() noexcept;

        [[nodiscard]] bool valid() const noexcept;
        [[nodiscard]] explicit operator bool() const noexcept { return valid(); }

        [[nodiscard]] std::string_view name() const noexcept { return m_name; }
        void set_name(std::string_view new_name) { m_name.assign(new_name.data(), new_name.size()); }

        [[nodiscard]] bool enabled() const noexcept { return m_enabled; }
        void set_enabled(bool flag) noexcept { m_enabled = flag; }

        // ==================== ECS 实体与组件快捷接口 ====================

        [[nodiscard]] inline alib0::ecs::EntityManager& ecs() noexcept { return *m_ecs; }
        [[nodiscard]] inline const alib0::ecs::EntityManager& ecs() const noexcept { return *m_ecs; }

        [[nodiscard]] inline Entity create_entity() {
            return m_ecs->create_entity();
        }

        /// 创建实体并返回流式 EntityWrapper，支持 `scene.spawn().add<Transform2D>(...).add<Tag>("hero")`
        [[nodiscard]] inline EntityWrapper spawn() {
            return m_ecs->wrap(m_ecs->create_entity());
        }

        [[nodiscard]] inline EntityWrapper wrap(Entity e) noexcept {
            return m_ecs->wrap(e);
        }

        bool destroy_entity(Entity e, Reporter rep = Reporter::silent());

        [[nodiscard]] inline bool is_valid(Entity e) const noexcept {
            return m_ecs && m_ecs->is_valid(e);
        }

        [[nodiscard]] inline usize entity_count() const noexcept {
            return m_ecs ? m_ecs->entity_count() : 0;
        }

        void clear_entities();

        // ==================== 父子层级关系与世界矩阵级联 ====================

        /// 将 child 挂载到 parent 下（自动缓存父级 Transform* 指针并维护 Children，含环路检测）
        bool set_parent(Entity child, Entity parent, Reporter rep = Reporter::silent());

        /// 解除 child 的父子关系（恢复为根节点）
        bool detach_parent(Entity child) noexcept;

        /// 显式执行一次零递归层级世界矩阵级联更新（Scene::update 末尾也会自动调用）
        void update_hierarchy();

        template<class CompT, class... Args>
        inline auto add(Entity e, Args&&... args) {
            return m_ecs->add_component<CompT>(e, std::forward<Args>(args)...);
        }

        template<class CompT>
        [[nodiscard]] inline bool has(Entity e) const noexcept {
            return m_ecs && m_ecs->has_component<CompT>(e);
        }

        template<class CompT>
        [[nodiscard]] inline auto get(Entity e) const noexcept {
            return m_ecs->get_component<CompT>(e);
        }

        template<class CompT>
        [[nodiscard]] inline CompT* get_raw(Entity e) const noexcept {
            return m_ecs ? m_ecs->get_component_raw<CompT>(e) : nullptr;
        }

        template<class CompT>
        inline bool remove(Entity e) noexcept {
            if (!m_ecs || !is_valid(e)) return false;
            if constexpr (std::is_same_v<CompT, Parent>) {
                return detach_parent(e);
            } else {
                if constexpr (std::is_same_v<CompT, Transform>) {
                    if (auto* kids = get_raw<Children>(e)) {
                        for (Entity child : kids->entities) {
                            if (auto* cp = get_raw<Parent>(child); cp && cp->entity == e) {
                                cp->transform     = nullptr;
                                cp->cache_version = 0;
                                if (auto* ctf = get_raw<Transform>(child)) {
                                    ctf->dm_mark();
                                }
                            }
                        }
                    }
                }
                return m_ecs->remove_component<CompT>(e);
            }
        }

        template<class... Comps>
        [[nodiscard]] inline auto view() noexcept {
            return m_ecs->view<Comps...>();
        }

        template<class... Comps>
        [[nodiscard]] inline auto& group() {
            return m_ecs->group<Comps...>();
        }

        // ==================== 系统管线与 RenderTarget 双分发 ====================

        /// 注册逻辑更新系统（按 order 从小到大稳定排序执行）
        SystemId add_update_system(UpdateSystemFn fn, i32 order = 0, std::string_view sys_name = {});

        /// 注册渲染系统（由 scene.draw(target) / target.draw(scene) 按 order 从小到大执行）
        SystemId add_render_system(RenderSystemFn fn, i32 order = 0, std::string_view sys_name = {});

        bool remove_update_system(SystemId id) noexcept;
        bool remove_render_system(SystemId id) noexcept;

        /// 执行本帧所有已注册的 Update 系统（enabled() == false 时跳过）
        void update(f32 dt);

        /// 响应 `target.draw(scene)` 双分发：按优先级执行全部 Render 系统
        void draw(RenderTarget& target);

        [[nodiscard]] const std::shared_ptr<internal::ContextState>& context_state() const noexcept {
            return m_ctx;
        }

        /// 返回场景生命周期弱引用哨兵（用于 Camera / RenderTarget 安全检测 Scene 移动与销毁）
        [[nodiscard]] inline std::weak_ptr<internal::SceneLifetime> lifetime_token() const noexcept {
            return m_lifetime;
        }

        /// 当前场景唯一身份 ID（每次 create / clear 递增，防止不同场景或清空重建后阴影缓存键碰撞）
        [[nodiscard]] inline u64 scene_id() const noexcept {
            return m_lifetime ? m_lifetime->scene_id : 0;
        }

        /// 生成包含 scene_id、entity.id、entity.version 与 light_type 的非零 Shadow Atlas 缓存键
        [[nodiscard]] static u64 compute_shadow_owner_key(u64 scene_id, Entity e, u8 light_type) noexcept;

        [[nodiscard]] inline u64 shadow_owner_key(Entity e, u8 light_type) const noexcept {
            return compute_shadow_owner_key(scene_id(), e, light_type);
        }

    private:
        void install_hierarchy_observers();

        struct UpdateEntry {
            SystemId id { 0 };
            i32 order { 0 };
            std::string name {};
            UpdateSystemFn fn {};
        };

        struct RenderEntry {
            SystemId id { 0 };
            i32 order { 0 };
            std::string name {};
            RenderSystemFn fn {};
        };

        std::shared_ptr<internal::ContextState> m_ctx {};
        std::shared_ptr<internal::SceneLifetime> m_lifetime {};
        std::unique_ptr<alib0::ecs::EntityManager> m_ecs {};
        std::string m_name {};
        bool m_enabled { true };
        SystemId m_next_system_id { 0 };
        u64 m_hierarchy_stamp { 0 };
        u64 m_last_cleaned_children_version { 0 };
        std::vector<u64> m_last_local_version {};
        std::vector<UpdateEntry> m_update_systems {};
        std::vector<RenderEntry> m_render_systems {};
    };

    static_assert(Drawable<Scene>, "age0::Scene must satisfy age0::Drawable");

} // namespace age0

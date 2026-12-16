#pragma once

#include <age0/context.h>
#include <age0/error.h>
#include <age0/render_target.h>
#include <alib0/ecs.h>

#include <cmath>
#include <functional>
#include <glm/gtc/matrix_transform.hpp>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace age0 {

    /// 场景系统唯一句柄（用于 remove_update_system / remove_render_system）
    using SystemId = u64;

    /// 基础 2D 变换组件（平移 / 旋转(弧度) / 缩放 / 局部锚点）
    struct Transform2D {
        vec2 position { 0.0f, 0.0f };
        f32  rotation { 0.0f };
        vec2 scale    { 1.0f, 1.0f };
        vec2 origin   { 0.0f, 0.0f };

        [[nodiscard]] inline mat3 matrix() const noexcept {
            const f32 c = std::cos(rotation);
            const f32 s = std::sin(rotation);
            const f32 sx = scale.x;
            const f32 sy = scale.y;
            const f32 a =  c * sx;
            const f32 b =  s * sx;
            const f32 d = -s * sy;
            const f32 e =  c * sy;
            const f32 tx = position.x - (a * origin.x + d * origin.y);
            const f32 ty = position.y - (b * origin.x + e * origin.y);
            // GLM mat3 按列主序构造
            return mat3(
                vec3(a,  b,  0.0f),
                vec3(d,  e,  0.0f),
                vec3(tx, ty, 1.0f)
            );
        }

        [[nodiscard]] inline mat4 matrix4(f32 z = 0.0f) const noexcept {
            const mat3 m = matrix();
            return mat4(
                vec4(m[0].x, m[0].y, 0.0f, 0.0f),
                vec4(m[1].x, m[1].y, 0.0f, 0.0f),
                vec4(0.0f,   0.0f,   1.0f, 0.0f),
                vec4(m[2].x, m[2].y, z,    1.0f)
            );
        }
    };

    /// 基础 3D 变换组件（平移 / 欧拉角(弧度 XYZ) / 缩放）
    struct Transform3D {
        vec3 position       { 0.0f, 0.0f, 0.0f };
        vec3 rotation_euler { 0.0f, 0.0f, 0.0f };
        vec3 scale          { 1.0f, 1.0f, 1.0f };

        [[nodiscard]] inline mat4 matrix() const noexcept {
            mat4 m(1.0f);
            m = glm::translate(m, position);
            if (rotation_euler.z != 0.0f) m = glm::rotate(m, rotation_euler.z, vec3(0.0f, 0.0f, 1.0f));
            if (rotation_euler.y != 0.0f) m = glm::rotate(m, rotation_euler.y, vec3(0.0f, 1.0f, 0.0f));
            if (rotation_euler.x != 0.0f) m = glm::rotate(m, rotation_euler.x, vec3(1.0f, 0.0f, 0.0f));
            m = glm::scale(m, scale);
            return m;
        }
    };

    /// 实体名称标签组件
    struct Tag {
        std::string name {};
    };

    /// 实体可见性与渲染层级组件
    struct Visibility {
        bool visible { true };
        i32  layer   { 0 };
    };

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

        inline bool destroy_entity(Entity e, Reporter rep = Reporter::silent()) {
            return m_ecs && m_ecs->destroy_entity(e, rep);
        }

        [[nodiscard]] inline bool is_valid(Entity e) const noexcept {
            return m_ecs && m_ecs->is_valid(e);
        }

        [[nodiscard]] inline usize entity_count() const noexcept {
            return m_ecs ? m_ecs->entity_count() : 0;
        }

        inline void clear_entities() {
            if (m_ecs) m_ecs->clear();
        }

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
            return m_ecs && m_ecs->remove_component<CompT>(e);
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

    private:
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
        std::unique_ptr<alib0::ecs::EntityManager> m_ecs {};
        std::string m_name {};
        bool m_enabled { true };
        SystemId m_next_system_id { 0 };
        std::vector<UpdateEntry> m_update_systems {};
        std::vector<RenderEntry> m_render_systems {};
    };

    static_assert(Drawable<Scene>, "age0::Scene must satisfy age0::Drawable");

} // namespace age0

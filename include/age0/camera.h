#pragma once

#include <age0/components.h>
#include <age0/scene.h>

#include <string_view>

namespace age0 {

    /// ECS 复合相机对象（继承 alib0::ecs::EntityWrapper，延续 AGE Camera / fog CameraEntity 设计）：
    /// 自动挂载 Tag + Transform + Viewer + Projector + CameraController 并缓存组件引用
    class Camera : public alib0::ecs::EntityWrapper {
    public:
        explicit Camera(Scene& scene, std::string_view tag_name = "camera")
            : alib0::ecs::EntityWrapper(scene.ecs())
            , m_scene(&scene) {
            (void)add<Tag>(Tag { .name = std::string(tag_name) });
            m_transform  = add<Transform>();
            m_viewer     = add<Viewer>();
            m_projector  = add<Projector>();
            m_controller = add<CameraController>();
        }

        [[nodiscard]] inline bool valid() const noexcept {
            return m_scene != nullptr && m_scene->valid() && m_scene->is_valid(entity());
        }
        [[nodiscard]] inline explicit operator bool() const noexcept { return valid(); }

        [[nodiscard]] inline Scene* scene() const noexcept { return m_scene; }
        [[nodiscard]] inline alib0::ecs::Entity entity() const noexcept { return get_entity(); }

        [[nodiscard]] inline Transform& transform() noexcept { return *m_transform; }
        [[nodiscard]] inline const Transform& transform() const noexcept { return *m_transform; }

        [[nodiscard]] inline Viewer& viewer() noexcept { return *m_viewer; }
        [[nodiscard]] inline const Viewer& viewer() const noexcept { return *m_viewer; }

        [[nodiscard]] inline Projector& projector() noexcept { return *m_projector; }
        [[nodiscard]] inline const Projector& projector() const noexcept { return *m_projector; }

        [[nodiscard]] inline CameraController& controller() noexcept { return *m_controller; }
        [[nodiscard]] inline const CameraController& controller() const noexcept { return *m_controller; }

        inline void set_viewport(f32 width, f32 height) noexcept {
            if (m_projector) m_projector->set_viewport(width, height);
        }

        [[nodiscard]] inline const mat4& view_matrix() noexcept {
            return m_viewer->build_view_matrix(*m_transform);
        }

        [[nodiscard]] inline const mat4& projection_matrix() noexcept {
            return m_projector->build_projection_matrix();
        }

        [[nodiscard]] inline const mat4& vp_matrix() noexcept {
            return m_viewer->build_vp_matrix(*m_transform, *m_projector);
        }

    private:
        Scene* m_scene { nullptr };
        alib0::ecs::ref_t<Transform>        m_transform {};
        alib0::ecs::ref_t<Viewer>           m_viewer {};
        alib0::ecs::ref_t<Projector>        m_projector {};
        alib0::ecs::ref_t<CameraController> m_controller {};
    };

} // namespace age0

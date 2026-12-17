#pragma once

#include <age0/components.h>
#include <age0/scene.h>

#include <string_view>

namespace age0 {

    /// ECS 复合相机对象（继承 alib0::ecs::EntityWrapper，延续 AGE Camera / fog CameraEntity 设计）：
    /// 自动挂载 Tag + Transform + Viewer + Projector + CameraController，并通过 SceneLifetime 哨兵追踪 Scene 生命周期
    class Camera : public alib0::ecs::EntityWrapper {
    public:
        explicit Camera(Scene& scene, std::string_view tag_name = "camera")
            : alib0::ecs::EntityWrapper(scene.ecs())
            , m_scene_lifetime(scene.lifetime_token()) {
            (void)add<Tag>(Tag { .name = std::string(tag_name) });
            m_transform  = add<Transform>();
            m_viewer     = add<Viewer>();
            m_projector  = add<Projector>();
            m_controller = add<CameraController>();
        }

        [[nodiscard]] inline bool valid() const noexcept {
            const auto life = m_scene_lifetime.lock();
            if (!life || !life->alive || life->scene == nullptr || !life->scene->valid()) {
                return false;
            }
            const auto e = entity();
            if (!life->scene->is_valid(e)) {
                return false;
            }
            return life->scene->has<Transform>(e)
                && life->scene->has<Viewer>(e)
                && life->scene->has<Projector>(e);
        }
        [[nodiscard]] inline explicit operator bool() const noexcept { return valid(); }

        [[nodiscard]] inline Scene* scene() const noexcept {
            const auto life = m_scene_lifetime.lock();
            return (life && life->alive && life->scene != nullptr && life->scene->valid())
                ? life->scene
                : nullptr;
        }
        [[nodiscard]] inline alib0::ecs::Entity entity() const noexcept { return get_entity(); }

        [[nodiscard]] inline Transform& transform() noexcept {
            if (auto* sc = scene()) {
                if (auto* p = sc->get_raw<Transform>(entity())) return *p;
            }
            return *m_transform;
        }
        [[nodiscard]] inline const Transform& transform() const noexcept {
            if (const auto* sc = scene()) {
                if (const auto* p = sc->get_raw<Transform>(entity())) return *p;
            }
            return *m_transform;
        }

        [[nodiscard]] inline Viewer& viewer() noexcept {
            if (auto* sc = scene()) {
                if (auto* p = sc->get_raw<Viewer>(entity())) return *p;
            }
            return *m_viewer;
        }
        [[nodiscard]] inline const Viewer& viewer() const noexcept {
            if (const auto* sc = scene()) {
                if (const auto* p = sc->get_raw<Viewer>(entity())) return *p;
            }
            return *m_viewer;
        }

        [[nodiscard]] inline Projector& projector() noexcept {
            if (auto* sc = scene()) {
                if (auto* p = sc->get_raw<Projector>(entity())) return *p;
            }
            return *m_projector;
        }
        [[nodiscard]] inline const Projector& projector() const noexcept {
            if (const auto* sc = scene()) {
                if (const auto* p = sc->get_raw<Projector>(entity())) return *p;
            }
            return *m_projector;
        }

        [[nodiscard]] inline CameraController& controller() noexcept {
            if (auto* sc = scene()) {
                if (auto* p = sc->get_raw<CameraController>(entity())) return *p;
            }
            return *m_controller;
        }
        [[nodiscard]] inline const CameraController& controller() const noexcept {
            if (const auto* sc = scene()) {
                if (const auto* p = sc->get_raw<CameraController>(entity())) return *p;
            }
            return *m_controller;
        }

        inline void set_viewport(f32 width, f32 height) noexcept {
            if (auto* sc = scene()) {
                if (auto* p = sc->get_raw<Projector>(entity())) {
                    p->set_viewport(width, height);
                }
            }
        }

        [[nodiscard]] inline const mat4& view_matrix() noexcept {
            static const mat4 kIdentity { 1.0f };
            if (auto* sc = scene()) {
                auto* v  = sc->get_raw<Viewer>(entity());
                auto* tf = sc->get_raw<Transform>(entity());
                if (v && tf) return v->build_view_matrix(*tf);
            }
            return kIdentity;
        }

        [[nodiscard]] inline const mat4& projection_matrix() noexcept {
            static const mat4 kIdentity { 1.0f };
            if (auto* sc = scene()) {
                if (auto* p = sc->get_raw<Projector>(entity())) {
                    return p->build_projection_matrix();
                }
            }
            return kIdentity;
        }

        [[nodiscard]] inline const mat4& vp_matrix() noexcept {
            static const mat4 kIdentity { 1.0f };
            if (auto* sc = scene()) {
                auto* v  = sc->get_raw<Viewer>(entity());
                auto* tf = sc->get_raw<Transform>(entity());
                auto* p  = sc->get_raw<Projector>(entity());
                if (v && tf && p) return v->build_vp_matrix(*tf, *p);
            }
            return kIdentity;
        }

    private:
        std::weak_ptr<internal::SceneLifetime> m_scene_lifetime {};
        alib0::ecs::ref_t<Transform>           m_transform {};
        alib0::ecs::ref_t<Viewer>              m_viewer {};
        alib0::ecs::ref_t<Projector>           m_projector {};
        alib0::ecs::ref_t<CameraController>    m_controller {};
    };

} // namespace age0

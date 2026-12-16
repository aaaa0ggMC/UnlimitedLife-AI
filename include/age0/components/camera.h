#pragma once

#include <age0/components/dirty_marker.h>
#include <age0/components/transform.h>
#include <age0/error.h>

#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>

namespace age0 {

    /// 视图矩阵组件（对应 AGE comps::Viewer，按 Transform 版本号懒惰重建 view_matrix）
    struct Viewer {
        mat4 view_matrix { 1.0f };
        u64  dm_transform { 0 };

        inline void reset() noexcept {
            view_matrix = mat4(1.0f);
            dm_transform = 0;
        }

        [[nodiscard]] inline const mat4& build_view_matrix(Transform& transform) noexcept {
            if (transform.dm_version(dm_transform)) {
                view_matrix = glm::inverse(transform.build_model_matrix());
            }
            return view_matrix;
        }
    };

    /// 投影模式
    enum class ProjectionKind : u8 {
        Perspective  = 0,
        Orthographic = 1
    };

    /// 投影矩阵组件（对应 AGE comps::Projector，支持透视 3D 与正交 2D/UI，含裁剪空间 Y 翻转）
    struct Projector : DirtyMarker {
        ProjectionKind kind { ProjectionKind::Perspective };

        // Perspective 参数
        f32 fov_rad    { glm::radians(45.0f) };
        f32 aspect     { 16.0f / 9.0f };
        f32 near_plane { 0.1f };
        f32 far_plane  { 500.0f };

        // Orthographic 参数
        f32 ortho_left   { 0.0f };
        f32 ortho_right  { 1280.0f };
        f32 ortho_bottom { 720.0f };
        f32 ortho_top    { 0.0f };
        f32 ortho_near   { -1.0f };
        f32 ortho_far    { 1.0f };

        bool flip_y { true }; ///< 适配 Vulkan 裁剪空间 Y 轴朝下
        mat4 proj_matrix { 1.0f };

        inline void reset() noexcept {
            kind         = ProjectionKind::Perspective;
            fov_rad      = glm::radians(45.0f);
            aspect       = 16.0f / 9.0f;
            near_plane   = 0.1f;
            far_plane    = 500.0f;
            ortho_left   = 0.0f;
            ortho_right  = 1280.0f;
            ortho_bottom = 720.0f;
            ortho_top    = 0.0f;
            ortho_near   = -1.0f;
            ortho_far    = 1.0f;
            flip_y       = true;
            proj_matrix  = mat4(1.0f);
            dm_mark();
        }

        /// 宽高比未变时不标脏，可每帧直接调用
        inline void set_viewport(f32 width, f32 height) noexcept {
            if (width <= 0.0f || height <= 0.0f) return;
            if (kind == ProjectionKind::Perspective) {
                const f32 next = width / height;
                if (next == aspect) return;
                aspect = next;
                dm_mark();
            } else {
                if (ortho_right == width && ortho_bottom == height && ortho_left == 0.0f && ortho_top == 0.0f) {
                    return;
                }
                ortho_left   = 0.0f;
                ortho_right  = width;
                ortho_top    = 0.0f;
                ortho_bottom = height;
                dm_mark();
            }
        }

        inline void set_perspective(f32 fov_deg, f32 new_aspect, f32 near_z = 0.1f, f32 far_z = 500.0f) noexcept {
            kind       = ProjectionKind::Perspective;
            fov_rad    = glm::radians(fov_deg);
            aspect     = new_aspect;
            near_plane = near_z;
            far_plane  = far_z;
            dm_mark();
        }

        inline void set_orthographic(
            f32 left,
            f32 right,
            f32 bottom,
            f32 top,
            f32 near_z = -1.0f,
            f32 far_z = 1.0f
        ) noexcept {
            kind         = ProjectionKind::Orthographic;
            ortho_left   = left;
            ortho_right  = right;
            ortho_bottom = bottom;
            ortho_top    = top;
            ortho_near   = near_z;
            ortho_far    = far_z;
            dm_mark();
        }

        [[nodiscard]] inline const mat4& build_projection_matrix() noexcept {
            if (!dm_check()) return proj_matrix;
            dm_clear();
            if (kind == ProjectionKind::Perspective) {
                proj_matrix = glm::perspective(fov_rad, aspect, near_plane, far_plane);
                if (flip_y) {
                    proj_matrix[1][1] *= -1.0f;
                }
            } else {
                proj_matrix = glm::ortho(ortho_left, ortho_right, ortho_bottom, ortho_top, ortho_near, ortho_far);
            }
            return proj_matrix;
        }
    };

    /// 通用相机视角控制状态组件（适用于 FPS / 自由漫游 / 编辑器相机）
    struct CameraController {
        f32 yaw_deg     { 0.0f };
        f32 pitch_deg   { 0.0f };
        f32 sensitivity { 0.08f }; ///< 度/像素
        f32 move_speed  { 6.0f };  ///< 世界单位/秒

        inline void reset() noexcept {
            yaw_deg     = 0.0f;
            pitch_deg   = 0.0f;
            sensitivity = 0.08f;
            move_speed  = 6.0f;
        }

        inline void add_look_delta(f32 dx, f32 dy) noexcept {
            yaw_deg   -= dx * sensitivity;
            pitch_deg -= dy * sensitivity;
            pitch_deg  = std::clamp(pitch_deg, -89.0f, 89.0f);
        }

        inline void apply_to(Transform& transform) const noexcept {
            transform.set_yaw_pitch(yaw_deg, pitch_deg);
        }
    };

    /// 相机 ECS 组件（整合 Viewer + Projector，按 Transform 与 Projector 版本号懒惰重建 vp_matrix）
    struct Camera {
        Viewer    viewer {};
        Projector projector {};
        mat4      vp_matrix { 1.0f };
        u64       dm_transform { 0 };
        u64       dm_projector { 0 };
        bool      active { true };

        inline void reset() noexcept {
            viewer.reset();
            projector.reset();
            vp_matrix    = mat4(1.0f);
            dm_transform = 0;
            dm_projector = 0;
            active       = true;
        }

        inline void set_viewport(f32 width, f32 height) noexcept {
            projector.set_viewport(width, height);
        }

        [[nodiscard]] inline const mat4& view_matrix(Transform& transform) noexcept {
            return viewer.build_view_matrix(transform);
        }

        [[nodiscard]] inline const mat4& projection_matrix() noexcept {
            return projector.build_projection_matrix();
        }

        /// 按需懒惰求值并返回 vp_matrix = P * V（Transform 与 Projector 均未变时零开销复用缓存）
        [[nodiscard]] inline const mat4& build_vp_matrix(Transform& transform) noexcept {
            const bool tf_dirty = transform.dm_version(dm_transform);
            const bool pr_dirty = projector.dm_version(dm_projector);
            if (tf_dirty || pr_dirty) {
                const mat4& v = viewer.build_view_matrix(transform);
                const mat4& p = projector.build_projection_matrix();
                vp_matrix = p * v;
            }
            return vp_matrix;
        }
    };

} // namespace age0

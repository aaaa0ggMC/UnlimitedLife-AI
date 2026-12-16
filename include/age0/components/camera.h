#pragma once

#include <age0/components/dirty_marker.h>
#include <age0/components/transform.h>
#include <age0/error.h>

#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>

namespace age0 {

    /// 视图矩阵组件（对应 AGE comps::Viewer，按 Transform / Projector 版本号懒惰重建 view_matrix 与 vp_matrix）
    struct Viewer {
        mat4 view_matrix { 1.0f };
        mat4 vp_matrix   { 1.0f };
        u64  dm_transform { 0 };
        u64  dm_vp_transform { 0 };
        u64  dm_vp_projector { 0 };

        inline void reset() noexcept {
            view_matrix     = mat4(1.0f);
            vp_matrix       = mat4(1.0f);
            dm_transform    = 0;
            dm_vp_transform = 0;
            dm_vp_projector = 0;
        }

        [[nodiscard]] inline const mat4& build_view_matrix(Transform& transform) noexcept {
            if (transform.dm_version(dm_transform)) {
                view_matrix = glm::inverse(transform.build_model_matrix());
            }
            return view_matrix;
        }

        template<class ProjectorT>
        [[nodiscard]] inline const mat4& build_vp_matrix(Transform& transform, ProjectorT& projector) noexcept {
            const bool tf_dirty = transform.dm_version(dm_vp_transform);
            const bool pr_dirty = projector.dm_version(dm_vp_projector);
            if (tf_dirty || pr_dirty) {
                const mat4& v = build_view_matrix(transform);
                const mat4& p = projector.build_projection_matrix();
                vp_matrix = p * v;
            }
            return vp_matrix;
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

        // ==================== 常用预设（俗称 + 学名） ====================

        /// 学名：标准透视投影（Perspective Projection）
        [[nodiscard]] static inline Projector perspective(
            f32 aspect = 16.0f / 9.0f,
            f32 fov_deg = 45.0f,
            f32 near_z = 0.1f,
            f32 far_z = 500.0f
        ) noexcept {
            Projector p;
            p.set_perspective(fov_deg, aspect, near_z, far_z);
            return p;
        }

        /// 俗称：经典 3D 透视投影（等价于 perspective）
        [[nodiscard]] static inline Projector classic(
            f32 aspect = 16.0f / 9.0f,
            f32 fov_deg = 45.0f,
            f32 near_z = 0.1f,
            f32 far_z = 500.0f
        ) noexcept {
            return perspective(aspect, fov_deg, near_z, far_z);
        }

        /// 宽视场第一人称透视投影（75° FOV）
        [[nodiscard]] static inline Projector fps(f32 aspect = 16.0f / 9.0f) noexcept {
            return perspective(aspect, 75.0f, 0.05f, 1000.0f);
        }

        /// 学名：标准正交投影（Orthographic Projection，自定义六裁剪面）
        [[nodiscard]] static inline Projector orthographic(
            f32 left,
            f32 right,
            f32 bottom,
            f32 top,
            f32 near_z = -1.0f,
            f32 far_z = 1.0f
        ) noexcept {
            Projector p;
            p.set_orthographic(left, right, bottom, top, near_z, far_z);
            return p;
        }

        /// 学名：屏幕空间正交投影（左上角为 (0,0)，Y 轴向下）
        [[nodiscard]] static inline Projector screen_orthographic(
            f32 width = 1280.0f,
            f32 height = 720.0f,
            f32 near_z = -1.0f,
            f32 far_z = 1.0f
        ) noexcept {
            return orthographic(0.0f, width, height, 0.0f, near_z, far_z);
        }

        /// 俗称：UI / HUD 正交投影（等价于 screen_orthographic）
        [[nodiscard]] static inline Projector ui(
            f32 width = 1280.0f,
            f32 height = 720.0f
        ) noexcept {
            return screen_orthographic(width, height, -1.0f, 1.0f);
        }

        /// 学名：中心原点正交投影（用于 2D 世界或等轴测平行视图）
        [[nodiscard]] static inline Projector centered_orthographic(
            f32 width,
            f32 height,
            f32 near_z = -100.0f,
            f32 far_z = 100.0f
        ) noexcept {
            const f32 hw = width * 0.5f;
            const f32 hh = height * 0.5f;
            return orthographic(-hw, hw, -hh, hh, near_z, far_z);
        }

        /// 等轴测平行投影（Isometric / Parallel Projection）
        [[nodiscard]] static inline Projector isometric(
            f32 half_height = 10.0f,
            f32 aspect = 16.0f / 9.0f,
            f32 near_z = -500.0f,
            f32 far_z = 500.0f
        ) noexcept {
            const f32 hw = half_height * aspect;
            return orthographic(-hw, hw, -half_height, half_height, near_z, far_z);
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

} // namespace age0

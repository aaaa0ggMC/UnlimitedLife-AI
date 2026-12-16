#pragma once

#include <age0/components/dirty_marker.h>
#include <age0/error.h>

#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace age0 {

    using glm::quat;

    /// 3D 变换组件（四元数旋转 + DirtyMarker 懒惰求值 model_matrix，延续 AGE/fog 约定）
    struct Transform : DirtyMarker {
        vec3 position { 0.0f, 0.0f, 0.0f };
        vec3 scale    { 1.0f, 1.0f, 1.0f };
        quat rotation { 1.0f, 0.0f, 0.0f, 0.0f };
        mat4 model_matrix { 1.0f }; ///< 局部 TRS 矩阵
        mat4 world_matrix { 1.0f }; ///< 世界矩阵（无 Parent 时等于 model_matrix，有 Parent 时由 HierarchySystem 级联更新）
        u64  world_version { 1 };
        u64  world_stamp   { 0 };

        Transform() noexcept { reset(); }

        inline void reset() noexcept {
            position      = vec3(0.0f);
            scale         = vec3(1.0f);
            rotation      = quat(1.0f, 0.0f, 0.0f, 0.0f);
            model_matrix  = mat4(1.0f);
            world_matrix  = mat4(1.0f);
            world_version = 1;
            world_stamp   = 0;
            dm_mark();
        }

        inline Transform& set_position(const vec3& pos) noexcept {
            if (pos == position) return *this;
            position = pos;
            dm_mark();
            return *this;
        }

        inline Transform& translate(const vec3& delta) noexcept {
            if (delta == vec3(0.0f)) return *this;
            position += delta;
            dm_mark();
            return *this;
        }

        inline Transform& set_scale(const vec3& s) noexcept {
            if (s == scale) return *this;
            scale = s;
            dm_mark();
            return *this;
        }

        inline Transform& scale_by(const vec3& factor) noexcept {
            if (factor == vec3(1.0f)) return *this;
            scale *= factor;
            dm_mark();
            return *this;
        }

        inline Transform& set_rotation(const quat& q) noexcept {
            const quat norm = glm::normalize(q);
            if (norm == rotation) return *this;
            rotation = norm;
            dm_mark();
            return *this;
        }

        inline Transform& rotate(const vec3& axis, f32 rad) noexcept {
            if (rad == 0.0f || glm::dot(axis, axis) == 0.0f) return *this;
            rotation = glm::normalize(glm::angleAxis(rad, glm::normalize(axis)) * rotation);
            dm_mark();
            return *this;
        }

        /// 由偏航角(yaw) + 俯仰角(pitch)（度）设置旋转（R = Ry(yaw) * Rx(pitch)，相机看向 -Z）
        inline Transform& set_yaw_pitch(f32 yaw_deg, f32 pitch_deg) noexcept {
            const quat next = glm::angleAxis(glm::radians(yaw_deg), vec3(0.0f, 1.0f, 0.0f))
                            * glm::angleAxis(glm::radians(pitch_deg), vec3(1.0f, 0.0f, 0.0f));
            if (next == rotation) return *this;
            rotation = next;
            dm_mark();
            return *this;
        }

        /// 使实体朝向目标点（本地 -Z 对准 target）
        inline Transform& look_at(const vec3& target, const vec3& world_up = vec3(0.0f, 1.0f, 0.0f)) noexcept {
            const vec3 diff = target - position;
            if (glm::dot(diff, diff) < 1e-12f) return *this;
            const mat4 view = glm::lookAt(position, target, world_up);
            rotation = glm::normalize(glm::quat_cast(glm::inverse(view)));
            dm_mark();
            return *this;
        }

        [[nodiscard]] inline const mat4& build_model_matrix() noexcept {
            if (!dm_check()) return model_matrix;
            dm_clear();
            model_matrix = glm::translate(mat4(1.0f), position)
                         * glm::mat4_cast(rotation)
                         * glm::scale(mat4(1.0f), scale);
            return model_matrix;
        }

        [[nodiscard]] inline const mat4& world() const noexcept { return world_matrix; }

        /// 本地坐标轴（quat * vec3 保持与渲染朝向一致）
        [[nodiscard]] inline vec3 right() const noexcept          { return rotation * vec3(1.0f, 0.0f, 0.0f); }
        [[nodiscard]] inline vec3 up() const noexcept             { return rotation * vec3(0.0f, 1.0f, 0.0f); }
        [[nodiscard]] inline vec3 forward() const noexcept        { return rotation * vec3(0.0f, 0.0f, 1.0f); }
        [[nodiscard]] inline vec3 view_direction() const noexcept { return -forward(); }
    };

    /// 2D 变换组件（平移 / 旋转(弧度) / 缩放 / 局部锚点 + 懒惰矩阵缓存）
    struct Transform2D : DirtyMarker {
        vec2 position { 0.0f, 0.0f };
        f32  rotation { 0.0f };
        vec2 scale    { 1.0f, 1.0f };
        vec2 origin   { 0.0f, 0.0f };
        mat3 cached_matrix { 1.0f };

        inline void reset() noexcept {
            position      = vec2(0.0f);
            rotation      = 0.0f;
            scale         = vec2(1.0f);
            origin        = vec2(0.0f);
            cached_matrix = mat3(1.0f);
            dm_mark();
        }

        inline Transform2D& set_position(vec2 pos) noexcept {
            if (pos == position) return *this;
            position = pos;
            dm_mark();
            return *this;
        }

        inline Transform2D& translate(vec2 delta) noexcept {
            if (delta == vec2(0.0f)) return *this;
            position += delta;
            dm_mark();
            return *this;
        }

        inline Transform2D& set_rotation(f32 rad) noexcept {
            if (rad == rotation) return *this;
            rotation = rad;
            dm_mark();
            return *this;
        }

        inline Transform2D& rotate(f32 delta_rad) noexcept {
            if (delta_rad == 0.0f) return *this;
            rotation += delta_rad;
            dm_mark();
            return *this;
        }

        inline Transform2D& set_scale(vec2 s) noexcept {
            if (s == scale) return *this;
            scale = s;
            dm_mark();
            return *this;
        }

        inline Transform2D& set_origin(vec2 o) noexcept {
            if (o == origin) return *this;
            origin = o;
            dm_mark();
            return *this;
        }

        [[nodiscard]] inline const mat3& build_matrix() noexcept {
            if (!dm_check()) return cached_matrix;
            dm_clear();
            const f32 c  = std::cos(rotation);
            const f32 s  = std::sin(rotation);
            const f32 a  =  c * scale.x;
            const f32 b  =  s * scale.x;
            const f32 d  = -s * scale.y;
            const f32 e  =  c * scale.y;
            const f32 tx = position.x - (a * origin.x + d * origin.y);
            const f32 ty = position.y - (b * origin.x + e * origin.y);
            cached_matrix = mat3(
                vec3(a,  b,  0.0f),
                vec3(d,  e,  0.0f),
                vec3(tx, ty, 1.0f)
            );
            return cached_matrix;
        }

        [[nodiscard]] inline mat4 build_matrix4(f32 z = 0.0f) noexcept {
            const mat3& m = build_matrix();
            return mat4(
                vec4(m[0].x, m[0].y, 0.0f, 0.0f),
                vec4(m[1].x, m[1].y, 0.0f, 0.0f),
                vec4(0.0f,   0.0f,   1.0f, 0.0f),
                vec4(m[2].x, m[2].y, z,    1.0f)
            );
        }
    };

} // namespace age0

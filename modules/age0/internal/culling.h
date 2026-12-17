#pragma once

#include <age0/types.h>

#include <array>
#include <cmath>

namespace age0::internal {

    /// 基于 MVP 矩阵的 Gribb-Hartmann 6 平面齐次裁剪空间 AABB 视锥剔除（天然免疫 w <= 0 透视翻转与大物体中心出界误剔除）
    /// depth_zero_to_one=true 对应 Vulkan [0, 1] 深度范围（GLM_FORCE_DEPTH_ZERO_TO_ONE），false 对应 [-1, 1]
    [[nodiscard]] inline bool is_aabb_visible_in_mvp(
        const mat4& mvp,
        const vec3& aabb_min,
        const vec3& aabb_max,
        bool depth_zero_to_one = true
    ) noexcept {
        if (aabb_min.x > aabb_max.x || aabb_min.y > aabb_max.y || aabb_min.z > aabb_max.z) {
            return true;
        }
        const vec3 center = (aabb_min + aabb_max) * 0.5f;
        const vec3 extent = (aabb_max - aabb_min) * 0.5f;

        const vec4 r0 { mvp[0][0], mvp[1][0], mvp[2][0], mvp[3][0] };
        const vec4 r1 { mvp[0][1], mvp[1][1], mvp[2][1], mvp[3][1] };
        const vec4 r2 { mvp[0][2], mvp[1][2], mvp[2][2], mvp[3][2] };
        const vec4 r3 { mvp[0][3], mvp[1][3], mvp[2][3], mvp[3][3] };

        const std::array<vec4, 6> planes {
            r3 + r0,                             // Left:   -w <= x
            r3 - r0,                             // Right:   x <= w
            r3 + r1,                             // Bottom: -w <= y
            r3 - r1,                             // Top:     y <= w
            depth_zero_to_one ? r2 : (r3 + r2),  // Near:    0 <= z (ZO) / -w <= z (NO)
            r3 - r2                              // Far:     z <= w
        };

        for (const vec4& p : planes) {
            const vec3 n { p.x, p.y, p.z };
            const vec3 abs_n { std::abs(p.x), std::abs(p.y), std::abs(p.z) };
            const f32 max_dist = glm::dot(n, center) + glm::dot(abs_n, extent) + p.w;
            const f32 eps = 1e-5f * (glm::length(n) + std::abs(p.w));
            if (max_dist < -eps) {
                return false;
            }
        }
        return true;
    }

} // namespace age0::internal

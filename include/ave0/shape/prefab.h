#pragma once

#include <ave0/shape/shape.h>

namespace ave0 {

    /// 程序化几何生成器（box / cube / plane / sphere / torus，统一 CCW 绕序与单位法线）
    struct Prefab {
        [[nodiscard]] static Shape box(f32 width, f32 height, f32 depth, f32 uv_scale = 1.0f);
        [[nodiscard]] static Shape cube(f32 length, f32 uv_scale = 1.0f);
        [[nodiscard]] static Shape plane(f32 width, f32 depth, f32 uv_scale = 1.0f);
        [[nodiscard]] static Shape sphere(u32 precision, f32 radius = 1.0f, f32 uv_scale = 1.0f);
        [[nodiscard]] static Shape torus(u32 precision, f32 inner_radius, f32 ring_radius, f32 uv_scale = 1.0f);
    };

} // namespace ave0

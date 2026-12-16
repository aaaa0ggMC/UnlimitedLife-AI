#pragma once

#include <age0/error.h>

namespace age0 {

    /// Clustered Forward+ 光照管线常量（登记于 REGISTRY.md；与 Froxel 体积雾共享视锥 3D 划分约定）
    inline constexpr usize age0_max_local_lights               = 1024;
    inline constexpr u32   age0_cluster_dim_x                  = 16;
    inline constexpr u32   age0_cluster_dim_y                  = 9;
    inline constexpr u32   age0_cluster_dim_z                  = 24;
    inline constexpr u32   age0_cluster_total_count            = age0_cluster_dim_x * age0_cluster_dim_y * age0_cluster_dim_z;
    inline constexpr u32   age0_cluster_max_lights_per_cluster = 64;

    /// Cached Time-Sliced Shadow Atlas 与每帧材质 SSBO 常量（登记于 REGISTRY.md）
    inline constexpr u32   age0_shadow_atlas_size              = 2048;
    inline constexpr u32   age0_shadow_atlas_grid              = 4;
    inline constexpr u32   age0_shadow_atlas_max_tiles         = age0_shadow_atlas_grid * age0_shadow_atlas_grid;
    inline constexpr u32   age0_max_materials_per_frame        = 2048;

    /// RenderTarget 默认 3D 物体着色器的光照模式（通过 Vulkan Specialization Constants 编译期特化）
    enum class LightingMode : u8 {
        Unlit      = 0, ///< 无光照法线/半球着色（驱动编译期 DCE 裁除所有光照循环）
        BlinnPhong = 1, ///< 经典 Blinn-Phong 光照（方向光 + 局部点/聚光灯 + 镜面高光）
        Pbr        = 2  ///< Cook-Torrance GGX PBR（方向光 + 局部点/聚光灯 + ACES 色调映射）
    };

    [[nodiscard]] inline constexpr std::string_view lighting_mode_name(LightingMode m) noexcept {
        switch (m) {
        case LightingMode::Unlit:      return "Unlit";
        case LightingMode::BlinnPhong: return "Blinn-Phong";
        case LightingMode::Pbr:        return "PBR (GGX)";
        }
        return "Unknown";
    }

    /// 方向光 ECS 组件（如太阳/月光，direction 为指向光源的向量）
    struct DirectionalLight {
        vec3  direction              { 0.45f, 0.78f, 0.50f }; ///< 指向光源的向量（内部自动归一化）
        Color color                  { Color::from_rgba8(255, 244, 224) };
        f32   intensity              { 2.2f };
        Color ambient                { Color::from_rgba8(38, 52, 72) };
        bool  cast_shadow            { true };
        u8    shadow_update_interval { 1 };     ///< 0 = 静态永久缓存，1 = 每帧，N = 每 N 帧分帧轮转更新
        f32   shadow_bias            { 0.002f };
        f32   shadow_ortho_extent    { 10.0f }; ///< 正交阴影覆盖半宽（世界单位）
        bool  enabled                { true };

        inline void reset() noexcept {
            direction              = { 0.45f, 0.78f, 0.50f };
            color                  = Color::from_rgba8(255, 244, 224);
            intensity              = 2.2f;
            ambient                = Color::from_rgba8(38, 52, 72);
            cast_shadow            = true;
            shadow_update_interval = 1;
            shadow_bias            = 0.002f;
            shadow_ortho_extent    = 10.0f;
            enabled                = true;
        }
    };

    /// 点光源 ECS 组件（位置从同一实体的 Transform::world() 自动读取，支持 Parent 挂接）
    struct PointLight {
        Color color                  { Color::white() };
        f32   intensity              { 4.0f };
        f32   range                  { 12.0f };
        bool  cast_shadow            { false };
        u8    shadow_update_interval { 2 };
        f32   shadow_bias            { 0.003f };
        bool  enabled                { true };

        inline void reset() noexcept {
            color                  = Color::white();
            intensity              = 4.0f;
            range                  = 12.0f;
            cast_shadow            = false;
            shadow_update_interval = 2;
            shadow_bias            = 0.003f;
            enabled                = true;
        }
    };

    /// 聚光灯 ECS 组件（位置与朝向从同一实体的 Transform::world() 读取，支持 Parent 挂接）
    struct SpotLight {
        Color color                  { Color::white() };
        f32   intensity              { 6.0f };
        f32   range                  { 16.0f };
        f32   inner_cone_deg         { 18.0f };
        f32   outer_cone_deg         { 32.0f };
        bool  cast_shadow            { false };
        u8    shadow_update_interval { 1 };
        f32   shadow_bias            { 0.002f };
        bool  enabled                { true };

        inline void reset() noexcept {
            color                  = Color::white();
            intensity              = 6.0f;
            range                  = 16.0f;
            inner_cone_deg         = 18.0f;
            outer_cone_deg         = 32.0f;
            cast_shadow            = false;
            shadow_update_interval = 1;
            shadow_bias            = 0.002f;
            enabled                = true;
        }
    };

    /// 矩形区域光（面光源）ECS 组件（中心、右轴 +X、上轴 +Y 与发光朝向 -Z 均从同一实体的 Transform::world() 读取）
    struct AreaLight {
        Color color                  { Color::white() };
        f32   intensity              { 6.0f };
        f32   width                  { 2.0f };
        f32   height                 { 1.2f };
        f32   range                  { 14.0f };
        bool  two_sided              { false };
        bool  cast_shadow            { false };
        u8    shadow_update_interval { 2 };
        f32   shadow_bias            { 0.0025f };
        bool  enabled                { true };

        inline void reset() noexcept {
            color                  = Color::white();
            intensity              = 6.0f;
            width                  = 2.0f;
            height                 = 1.2f;
            range                  = 14.0f;
            two_sided              = false;
            cast_shadow            = false;
            shadow_update_interval = 2;
            shadow_bias            = 0.0025f;
            enabled                = true;
        }
    };

} // namespace age0

#pragma once

#include <age0/error.h>
#include <age0/render_types.h>

namespace age0 {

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
        f32   studio_reflection      { 0.0f }; ///< PBR 程序化摄影棚反射强度，0 保留原半球环境光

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
            studio_reflection      = 0.0f;
        }
    };

    /// 点光源 ECS 组件（位置从同一实体的 Transform::world() 自动读取，支持 Parent 挂接）
    struct PointLight {
        Color color                  { Color::white() };
        f32   intensity              { 4.0f };
        f32   range                  { 12.0f };
        bool  cast_shadow            { false };  ///< 一个 Atlas Tile 内含 3×2 六面，按面剔除和绘制
        u8    shadow_update_interval { 2 };      ///< 六面同步更新；移动灯建议 1，静态场景可设 0 永久缓存
        f32   shadow_bias            { 0.003f }; ///< 点光源沿投影轴的接收偏移（世界单位）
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

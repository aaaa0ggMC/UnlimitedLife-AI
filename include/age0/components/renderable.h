#pragma once

#include <age0/components/dirty_marker.h>
#include <age0/error.h>

namespace age0 {

    /// 引擎级轻量资源句柄类型（不暴露任何 ave0 / Vulkan 资源对象）
    using MeshId     = u64;
    using MaterialId = u64;
    using TextureId  = u64;
    using ShaderId   = u64;

    /// 无效资源句柄哨兵常量（登记于 REGISTRY.md）
    inline constexpr MeshId     kInvalidMeshId     = 0;
    inline constexpr MaterialId kInvalidMaterialId = 0;
    inline constexpr TextureId  kInvalidTextureId  = 0;
    inline constexpr ShaderId   kInvalidShaderId   = 0;

    /// 渲染队列分类（决定排序与混合阶段）
    enum class RenderQueue : u8 {
        Opaque      = 0, ///< 不透明几何体（优先从近到远绘制）
        AlphaTest   = 1, ///< Alpha 裁剪几何体（植被/镂空）
        Transparent = 2, ///< 半透明物体（从远到近排序混合）
        Overlay     = 3  ///< 顶层叠加（UI / HUD / 调试线框）
    };

    /// 通用可渲染网格组件（不含底层 GPU 资源所有权，由 Context/ResourceRegistry 解析句柄）
    struct Renderable : DirtyMarker {
        MeshId      mesh           { kInvalidMeshId };
        MaterialId  material       { kInvalidMaterialId };
        u32         submesh_index  { 0 };
        RenderQueue queue          { RenderQueue::Opaque };
        i32         sort_order     { 0 };
        u32         layer_mask     { 0xFFFFFFFFu };
        Color       tint           { Color::white() };
        bool        visible        { true };
        bool        cast_shadow    { true };
        bool        receive_shadow { true };
        bool        instanced      { false }; ///< true 时允许渲染系统合批实例化绘制

        inline void reset() noexcept {
            mesh           = kInvalidMeshId;
            material       = kInvalidMaterialId;
            submesh_index  = 0;
            queue          = RenderQueue::Opaque;
            sort_order     = 0;
            layer_mask     = 0xFFFFFFFFu;
            tint           = Color::white();
            visible        = true;
            cast_shadow    = true;
            receive_shadow = true;
            instanced      = false;
            dm_mark();
        }

        [[nodiscard]] inline bool valid() const noexcept {
            return mesh != kInvalidMeshId;
        }
    };

    /// 2D 精灵组件（类 SFML Sprite 数据面，配合 Transform2D 使用）
    struct Sprite : DirtyMarker {
        TextureId texture    { kInvalidTextureId };
        Rect      uv_rect    { 0.0f, 0.0f, 1.0f, 1.0f };
        vec2      size       { 1.0f, 1.0f };
        Color     tint       { Color::white() };
        i32       sort_order { 0 };
        bool      visible    { true };

        inline void reset() noexcept {
            texture    = kInvalidTextureId;
            uv_rect    = Rect { 0.0f, 0.0f, 1.0f, 1.0f };
            size       = vec2(1.0f, 1.0f);
            tint       = Color::white();
            sort_order = 0;
            visible    = true;
            dm_mark();
        }
    };

    /// 表面材质参数组件（纯数据，不绑定底层管线对象）
    struct MaterialParams : DirtyMarker {
        Color     base_color        { Color::white() };
        Color     emissive          { Color::transparent() };
        f32       emissive_strength { 1.0f };
        f32       metallic          { 0.0f };
        f32       roughness         { 0.5f };
        f32       specular          { 0.08f };
        f32       shininess         { 24.0f };
        f32       checker_scale     { 0.0f }; ///< >0 时启用世界空间棋盘/石砖程序化纹理（建筑地板/基座演示用）
        TextureId albedo_map        { kInvalidTextureId };
        TextureId normal_map        { kInvalidTextureId };

        inline void reset() noexcept {
            base_color        = Color::white();
            emissive          = Color::transparent();
            emissive_strength = 1.0f;
            metallic          = 0.0f;
            roughness         = 0.5f;
            specular          = 0.08f;
            shininess         = 24.0f;
            checker_scale     = 0.0f;
            albedo_map        = kInvalidTextureId;
            normal_map        = kInvalidTextureId;
            dm_mark();
        }
    };

} // namespace age0

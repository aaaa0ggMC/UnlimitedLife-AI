#pragma once

#include <age0/error.h>
#include <age0/render_types.h>

namespace age0 {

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

} // namespace age0

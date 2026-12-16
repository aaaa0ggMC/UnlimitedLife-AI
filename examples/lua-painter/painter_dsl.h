#pragma once

#include "stroke_tape.h"

#include <alib0/lua.h>
#include <ave0/image.h>

#include <optional>
#include <string>
#include <vector>

namespace lua_painter {

    /// Lua 侧可选字段笔刷补丁（C++26 `<meta>` 自动反序列化）
    struct BrushPatch {
        std::optional<ave0::strokes::Color> color;
        std::optional<ave0::u32> radius;
        std::optional<ave0::strokes::BrushShape> shape;
        std::optional<ave0::strokes::BlendMode> blend;
        std::optional<ave0::f32> hardness;
        std::optional<ave0::f32> spacing;
    };

    /// Lua 侧油漆桶选项（C++26 `<meta>` 自动反序列化）
    struct FillSpec {
        std::optional<bool> require_closed;
        std::optional<ave0::u8> tolerance;
        std::optional<ave0::strokes::BlendMode> blend;
        std::optional<ave0::strokes::Color> boundary_color;
    };

    /// Lua 侧图片加载返回值（C++26 `<meta>` 自动反射）
    struct ImageInfo {
        ave0::u32 width { 0 };
        ave0::u32 height { 0 };
        ave0::u32 channels { 0 };
    };

    /// Lua 侧画布包围盒查询返回值（C++26 `<meta>` 自动反射）
    struct BoundsInfo {
        bool valid { false };
        ave0::i32 min_x { 0 };
        ave0::i32 max_x { 0 };
        ave0::i32 min_y { 0 };
        ave0::i32 max_y { 0 };
        ave0::u64 width { 0 };
        ave0::u64 height { 0 };
    };

    /// Lua 侧油漆桶返回值（C++26 `<meta>` 自动序列化为 Lua Table）
    struct FillReport {
        bool ok { false };
        std::string status;
        ave0::u64 pixels { 0 };
        bool cache_hit { false };
    };

    struct LayerStats {
        std::string name;
        ave0::u64 draw_calls { 0 };
        double elapsed_ms { 0.0 };
    };

    /// Lua 绘图会话状态（维护局部坐标偏移栈、笔刷栈、图层遥测与可选 `StrokeTape` 录制）
    struct PainterSession {
        ave0::Canvas& canvas;
        ave0::strokes::Painter& painter;
        StrokeTape* tape { nullptr };
        std::string current_layer { "root" };
        std::vector<ave0::ivec2> offset_stack { { 0, 0 } };
        std::vector<ave0::strokes::Brush> brush_stack {};
        std::vector<LayerStats> layers {};
        ave0::u64 total_draw_calls { 0 };
        ave0::u64 active_layer_calls { 0 };

        [[nodiscard]] ave0::ivec2 origin() const noexcept { return offset_stack.back(); }

        [[nodiscard]] ave0::ivec2 map_pt(ave0::i32 x, ave0::i32 y) const noexcept {
            const auto o = origin();
            return { x + o.x, y + o.y };
        }

        void count_call() noexcept {
            ++total_draw_calls;
            ++active_layer_calls;
        }

        void record(std::string summary, StrokePayload payload);
        void apply_brush_patch(const BrushPatch& p) noexcept;
    };

    /// 将 Agent 友好的分层绘图 DSL 注入到指定的 `ExecutionContext`
    void bind_painter_dsl(alib0::lua::ExecutionContext& ctx, PainterSession& session);

} // namespace lua_painter

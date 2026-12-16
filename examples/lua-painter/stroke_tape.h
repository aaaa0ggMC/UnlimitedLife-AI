#pragma once

#include <ave0/image.h>

#include <cstddef>
#include <string>
#include <variant>
#include <vector>

namespace lua_painter {

    struct OpFillRect {
        ave0::i32 x { 0 };
        ave0::i32 y { 0 };
        ave0::u32 w { 0 };
        ave0::u32 h { 0 };
        ave0::strokes::Color color {};
    };

    struct OpGradientV {
        ave0::i32 x { 0 };
        ave0::i32 y { 0 };
        ave0::u32 w { 0 };
        ave0::u32 h { 0 };
        ave0::strokes::Color top {};
        ave0::strokes::Color bottom {};
    };

    struct OpStamp {
        ave0::i32 x { 0 };
        ave0::i32 y { 0 };
    };

    struct OpSetPixel {
        ave0::i32 x { 0 };
        ave0::i32 y { 0 };
        ave0::strokes::Color color {};
    };

    struct OpBlitPixels {
        ave0::i32 x { 0 };
        ave0::i32 y { 0 };
        ave0::Pixels pixels {};
    };

    struct OpLine {
        ave0::i32 x0 { 0 };
        ave0::i32 y0 { 0 };
        ave0::i32 x1 { 0 };
        ave0::i32 y1 { 0 };
    };

    struct OpRect {
        ave0::i32 x { 0 };
        ave0::i32 y { 0 };
        ave0::u32 w { 0 };
        ave0::u32 h { 0 };
        bool filled { false };
    };

    struct OpCircle {
        ave0::i32 cx { 0 };
        ave0::i32 cy { 0 };
        ave0::u32 r { 0 };
        bool filled { false };
    };

    struct OpEllipse {
        ave0::i32 cx { 0 };
        ave0::i32 cy { 0 };
        ave0::u32 rx { 0 };
        ave0::u32 ry { 0 };
        bool filled { false };
    };

    struct OpPolyline {
        std::vector<ave0::ivec2> points {};
        bool closed { false };
    };

    struct OpPolygon {
        std::vector<ave0::ivec2> points {};
        bool filled { true };
    };

    struct OpQuadBezier {
        ave0::ivec2 p0 {};
        ave0::ivec2 p1 {};
        ave0::ivec2 p2 {};
        ave0::u32 segments { 0 };
    };

    struct OpCubicBezier {
        ave0::ivec2 p0 {};
        ave0::ivec2 p1 {};
        ave0::ivec2 p2 {};
        ave0::ivec2 p3 {};
        ave0::u32 segments { 0 };
    };

    struct OpFloodFill {
        ave0::i32 x { 0 };
        ave0::i32 y { 0 };
        ave0::strokes::Color color {};
        ave0::strokes::FillOptions opts {};
    };

    struct OpBreakpoint {
        std::string label {};
    };

    using StrokePayload = std::variant<
        OpFillRect,
        OpGradientV,
        OpStamp,
        OpSetPixel,
        OpBlitPixels,
        OpLine,
        OpRect,
        OpCircle,
        OpEllipse,
        OpPolyline,
        OpPolygon,
        OpQuadBezier,
        OpCubicBezier,
        OpFloodFill,
        OpBreakpoint
    >;

    struct StrokeOp {
        std::string layer {};
        std::string summary {};
        ave0::strokes::Brush brush {};
        StrokePayload payload {};

        [[nodiscard]] bool is_breakpoint() const noexcept {
            return std::holds_alternative<OpBreakpoint>(payload);
        }
    };

    /// 笔触录制带：完整记录 Lua 脚本发出的每一步笔触与 `breakpoint(...)`，支持任意步数重放与调试跳转
    class StrokeTape {
    public:
        void push(StrokeOp op);

        [[nodiscard]] std::size_t size() const noexcept { return ops_.size(); }
        [[nodiscard]] bool empty() const noexcept { return ops_.empty(); }
        [[nodiscard]] const StrokeOp& operator[](std::size_t i) const noexcept { return ops_[i]; }
        [[nodiscard]] const std::vector<StrokeOp>& ops() const noexcept { return ops_; }
        [[nodiscard]] const std::vector<std::size_t>& breakpoint_indices() const noexcept { return breakpoints_; }

        /// 执行单条笔触到目标 Canvas / Painter
        static void execute_one(const StrokeOp& op, ave0::Canvas& canvas, ave0::strokes::Painter& painter);

        /// 从 0 重放前 `count` 条笔触（会先清空 canvas 并依次重放）
        void replay_prefix(std::size_t count, ave0::Canvas& canvas, ave0::strokes::Painter& painter) const;

        /// 增量执行区间 `[from, to)` 内的笔触（用于正向播放零重绘）
        void replay_range(std::size_t from, std::size_t to, ave0::Canvas& canvas, ave0::strokes::Painter& painter) const;

    private:
        std::vector<StrokeOp> ops_ {};
        std::vector<std::size_t> breakpoints_ {};
    };

} // namespace lua_painter

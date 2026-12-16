#include "stroke_tape.h"

#include <algorithm>

namespace lua_painter {

    using namespace ave0;
    using namespace ave0::strokes;

    void StrokeTape::push(StrokeOp op) {
        const std::size_t idx = ops_.size();
        if (op.is_breakpoint()) {
            breakpoints_.push_back(idx);
        }
        ops_.push_back(std::move(op));
    }

    void StrokeTape::execute_one(const StrokeOp& op, Canvas& canvas, Painter& painter) {
        painter.set_brush(op.brush);
        std::visit([&](const auto& cmd) {
            using T = std::decay_t<decltype(cmd)>;
            if constexpr (std::same_as<T, OpFillRect>) {
                (void)canvas.fill_rect(cmd.x, cmd.y, cmd.w, cmd.h, cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
            } else if constexpr (std::same_as<T, OpGradientV>) {
                if (cmd.w == 0 || cmd.h == 0) return;
                const double denom = (cmd.h > 1) ? static_cast<double>(cmd.h - 1) : 1.0;
                for (u32 row = 0; row < cmd.h; ++row) {
                    const double t = static_cast<double>(row) / denom;
                    const u8 r = static_cast<u8>(cmd.top.r + (cmd.bottom.r - cmd.top.r) * t);
                    const u8 g = static_cast<u8>(cmd.top.g + (cmd.bottom.g - cmd.top.g) * t);
                    const u8 b = static_cast<u8>(cmd.top.b + (cmd.bottom.b - cmd.top.b) * t);
                    const u8 a = static_cast<u8>(cmd.top.a + (cmd.bottom.a - cmd.top.a) * t);
                    (void)canvas.fill_rect(cmd.x, cmd.y + static_cast<i32>(row), cmd.w, 1, r, g, b, a);
                }
            } else if constexpr (std::same_as<T, OpStamp>) {
                painter.stamp(cmd.x, cmd.y);
            } else if constexpr (std::same_as<T, OpSetPixel>) {
                canvas[cmd.x][cmd.y].set(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
            } else if constexpr (std::same_as<T, OpBlitPixels>) {
                (void)canvas.blit(cmd.x, cmd.y, cmd.pixels);
            } else if constexpr (std::same_as<T, OpLine>) {
                painter.line(cmd.x0, cmd.y0, cmd.x1, cmd.y1);
            } else if constexpr (std::same_as<T, OpRect>) {
                painter.rect(cmd.x, cmd.y, cmd.w, cmd.h, cmd.filled);
            } else if constexpr (std::same_as<T, OpCircle>) {
                painter.circle(cmd.cx, cmd.cy, cmd.r, cmd.filled);
            } else if constexpr (std::same_as<T, OpEllipse>) {
                painter.ellipse(cmd.cx, cmd.cy, cmd.rx, cmd.ry, cmd.filled);
            } else if constexpr (std::same_as<T, OpPolyline>) {
                painter.polyline(cmd.points, cmd.closed);
            } else if constexpr (std::same_as<T, OpPolygon>) {
                painter.polygon(cmd.points, cmd.filled);
            } else if constexpr (std::same_as<T, OpQuadBezier>) {
                painter.quadratic_bezier(cmd.p0, cmd.p1, cmd.p2, cmd.segments);
            } else if constexpr (std::same_as<T, OpCubicBezier>) {
                painter.cubic_bezier(cmd.p0, cmd.p1, cmd.p2, cmd.p3, cmd.segments);
            } else if constexpr (std::same_as<T, OpFloodFill>) {
                (void)painter.flood_fill(cmd.x, cmd.y, cmd.color, cmd.opts);
            } else if constexpr (std::same_as<T, OpBreakpoint>) {
                // 断点本身不修改像素
            }
        }, op.payload);
    }

    void StrokeTape::replay_prefix(std::size_t count, Canvas& canvas, Painter& painter) const {
        canvas.clear();
        const std::size_t n = std::min(count, ops_.size());
        for (std::size_t i = 0; i < n; ++i) {
            execute_one(ops_[i], canvas, painter);
        }
    }

    void StrokeTape::replay_range(std::size_t from, std::size_t to, Canvas& canvas, Painter& painter) const {
        const std::size_t end = std::min(to, ops_.size());
        for (std::size_t i = from; i < end; ++i) {
            execute_one(ops_[i], canvas, painter);
        }
    }

} // namespace lua_painter

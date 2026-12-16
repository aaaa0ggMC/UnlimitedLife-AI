#include "painter_dsl.h"
#include "color_utils.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <stdexcept>
#include <string_view>

namespace lua_painter {

    using namespace ave0;
    using namespace ave0::strokes;

    void PainterSession::record(std::string summary, StrokePayload payload) {
        if (!tape) return;
        tape->push(StrokeOp {
            .layer = current_layer,
            .summary = std::move(summary),
            .brush = painter.brush(),
            .payload = std::move(payload)
        });
    }

    void PainterSession::apply_brush_patch(const BrushPatch& p) noexcept {
        Brush b = painter.brush();
        if (p.color)    b.color = *p.color;
        if (p.radius)   b.radius = *p.radius;
        if (p.shape)    b.shape = *p.shape;
        if (p.blend)    b.blend = *p.blend;
        if (p.hardness) b.hardness = *p.hardness;
        if (p.spacing)  b.spacing = *p.spacing;
        painter.set_brush(b);
    }

    void bind_painter_dsl(alib0::lua::ExecutionContext& ctx, PainterSession& s) {
        ctx.register_enum<BlendMode>();
        ctx.register_enum<BrushShape>();

        // 1. 颜色构造工具
        ctx.set_function("rgb", [](int r, int g, int b) {
            return Color {
                static_cast<u8>(std::clamp(r, 0, 255)),
                static_cast<u8>(std::clamp(g, 0, 255)),
                static_cast<u8>(std::clamp(b, 0, 255)),
                255
            };
        });
        ctx.set_function("rgba", [](int r, int g, int b, int a) {
            return Color {
                static_cast<u8>(std::clamp(r, 0, 255)),
                static_cast<u8>(std::clamp(g, 0, 255)),
                static_cast<u8>(std::clamp(b, 0, 255)),
                static_cast<u8>(std::clamp(a, 0, 255))
            };
        });
        ctx.set_function("hex", [](std::string_view code) {
            return parse_hex_color(code).value_or(Color::White());
        });
        ctx.set_function("hsv", [](double h, double sat, double val, std::optional<double> alpha) {
            return hsv_to_color(h, sat, val, alpha.value_or(1.0));
        });

        auto pal = ctx.create_subtable("palette");
        pal.set("White", Color::White());
        pal.set("Black", Color::Black());
        pal.set("Red", Color::Red());
        pal.set("Green", Color::Green());
        pal.set("Blue", Color::Blue());
        pal.set("Yellow", Color::Yellow());
        pal.set("Cyan", Color::Cyan());
        pal.set("Magenta", Color::Magenta());
        pal.set("Transparent", Color::Transparent());

        // 2. 笔刷配置与状态栈
        ctx.set_function("brush", [&s](const BrushPatch& patch) {
            s.apply_brush_patch(patch);
        });
        ctx.set_function("color", [&s](const alib0::lua::Object& col) {
            s.painter.set_color(decode_color_arg(col, s.painter.brush().color));
        });
        ctx.set_function("radius", [&s](u32 r) {
            s.painter.set_radius(r);
        });
        ctx.set_function("shape", [&s](BrushShape sh) {
            s.painter.brush().shape = sh;
        });
        ctx.set_function("blend", [&s](BlendMode bm) {
            s.painter.set_blend(bm);
        });
        ctx.set_function("with_brush", [&s](const BrushPatch& patch, const alib0::lua::Function& fn) {
            s.brush_stack.push_back(s.painter.brush());
            s.apply_brush_patch(patch);
            alib0::Error local_err(4);
            (void)fn.call<void>(alib0::Reporter(local_err));
            s.painter.set_brush(s.brush_stack.back());
            s.brush_stack.pop_back();
            if (local_err.has_error()) {
                throw std::runtime_error(std::string(local_err.records.front().message));
            }
        });

        // 3. 逻辑图层、局部坐标平移栈与断点标记
        ctx.set_function("with_offset", [&s](i32 dx, i32 dy, const alib0::lua::Function& fn) {
            const auto cur = s.origin();
            s.offset_stack.push_back({ cur.x + dx, cur.y + dy });
            alib0::Error local_err(4);
            (void)fn.call<void>(alib0::Reporter(local_err));
            s.offset_stack.pop_back();
            if (local_err.has_error()) {
                throw std::runtime_error(std::string(local_err.records.front().message));
            }
        });

        ctx.set_function("layer", [&s](std::string name, const alib0::lua::Function& fn) {
            const u64 prev_calls = s.active_layer_calls;
            std::string prev_layer = std::move(s.current_layer);
            s.current_layer = name;
            s.active_layer_calls = 0;
            const auto t0 = std::chrono::steady_clock::now();

            alib0::Error local_err(4);
            (void)fn.call<void>(alib0::Reporter(local_err));

            const auto t1 = std::chrono::steady_clock::now();
            const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            s.layers.push_back(LayerStats {
                .name = std::move(name),
                .draw_calls = s.active_layer_calls,
                .elapsed_ms = ms
            });
            s.active_layer_calls = prev_calls;
            s.current_layer = std::move(prev_layer);

            if (local_err.has_error()) {
                throw std::runtime_error(std::string(local_err.records.front().message));
            }
        });

        auto add_bp = [&s](std::optional<std::string> label) {
            std::string text = label.value_or("breakpoint");
            std::string summary = std::format("[BP] {}", text);
            s.record(std::move(summary), OpBreakpoint { .label = std::move(text) });
        };
        ctx.set_function("breakpoint", add_bp);
        ctx.set_function("bp", add_bp);

        // 4. 背景与渐变原语
        ctx.set_function("fill_rect", [&s](i32 x, i32 y, u32 w, u32 h, const alib0::lua::Object& col) {
            const auto p = s.map_pt(x, y);
            const Color c = decode_color_arg(col, s.painter.brush().color);
            (void)s.canvas.fill_rect(p.x, p.y, w, h, c.r, c.g, c.b, c.a);
            s.count_call();
            s.record(std::format("fill_rect({}, {}, {}x{})", p.x, p.y, w, h), OpFillRect { p.x, p.y, w, h, c });
        });

        ctx.set_function("gradient_v", [&s](i32 x, i32 y, u32 w, u32 h,
                                            const alib0::lua::Object& top_obj,
                                            const alib0::lua::Object& bot_obj) {
            if (w == 0 || h == 0) return;
            const auto p = s.map_pt(x, y);
            const Color c0 = decode_color_arg(top_obj, Color::Black());
            const Color c1 = decode_color_arg(bot_obj, Color::White());
            const double denom = (h > 1) ? static_cast<double>(h - 1) : 1.0;
            for (u32 row = 0; row < h; ++row) {
                const double t = static_cast<double>(row) / denom;
                const u8 r = static_cast<u8>(c0.r + (c1.r - c0.r) * t);
                const u8 g = static_cast<u8>(c0.g + (c1.g - c0.g) * t);
                const u8 b = static_cast<u8>(c0.b + (c1.b - c0.b) * t);
                const u8 a = static_cast<u8>(c0.a + (c1.a - c0.a) * t);
                (void)s.canvas.fill_rect(p.x, p.y + static_cast<i32>(row), w, 1, r, g, b, a);
            }
            s.count_call();
            s.record(std::format("gradient_v({}, {}, {}x{})", p.x, p.y, w, h), OpGradientV { p.x, p.y, w, h, c0, c1 });
        });

        // 5. 绘图原语（含像素级读写与图片加载，供外部 Lua stroke 插件实现自定义算法）
        ctx.set_function("canvas_bounds", [&s]() {
            const CanvasBounds b = s.canvas.bounds();
            return BoundsInfo {
                .valid = b.valid,
                .min_x = b.min_x,
                .max_x = b.max_x,
                .min_y = b.min_y,
                .max_y = b.max_y,
                .width = b.valid ? b.width() : 0,
                .height = b.valid ? b.height() : 0
            };
        });
        ctx.set_function("load_image", [&s](std::string_view path, std::optional<i32> ox, std::optional<i32> oy) {
            alib0::Error io_err(4);
            alib0::Reporter rep(io_err);
            auto entry = alib0::load_entry(path, rep);
            Pixels px = Pixels::load(entry.open(alib0::OpenMode::Read), 4, rep);
            if (!px.valid()) {
                throw std::runtime_error(
                    io_err.has_error()
                        ? std::string(io_err.records.front().message)
                        : ("Failed to load image: " + std::string(path))
                );
            }
            const auto p = s.map_pt(ox.value_or(0), oy.value_or(0));
            const ImageInfo info { px.width(), px.height(), px.channels() };
            (void)s.canvas.blit(p.x, p.y, px);
            s.count_call();
            if (s.tape) {
                s.record(std::format("load_image('{}', {}, {})", path, p.x, p.y),
                         OpBlitPixels { p.x, p.y, std::move(px) });
            }
            return info;
        });
        ctx.set_function("get_pixel", [&s](i32 x, i32 y) {
            const auto p = s.map_pt(x, y);
            const auto px = s.canvas[p.x][p.y];
            return Color {
                static_cast<u8>(px.r),
                static_cast<u8>(px.g),
                static_cast<u8>(px.b),
                static_cast<u8>(px.a)
            };
        });
        ctx.set_function("set_pixel", [&s](i32 x, i32 y, const alib0::lua::Object& col) {
            const auto p = s.map_pt(x, y);
            const Color c = decode_color_arg(col, s.painter.brush().color);
            s.canvas[p.x][p.y].set(c.r, c.g, c.b, c.a);
            s.count_call();
            s.record(std::format("set_pixel({}, {})", p.x, p.y), OpSetPixel { p.x, p.y, c });
        });
        ctx.set_function("stamp", [&s](i32 x, i32 y) {
            const auto p = s.map_pt(x, y);
            s.painter.stamp(p.x, p.y);
            s.count_call();
            s.record(std::format("stamp({}, {})", p.x, p.y), OpStamp { p.x, p.y });
        });
        ctx.set_function("dot", [&s](i32 x, i32 y) {
            const auto p = s.map_pt(x, y);
            s.painter.dot(p.x, p.y);
            s.count_call();
            s.record(std::format("dot({}, {})", p.x, p.y), OpStamp { p.x, p.y });
        });
        ctx.set_function("line", [&s](i32 x0, i32 y0, i32 x1, i32 y1) {
            const auto p0 = s.map_pt(x0, y0);
            const auto p1 = s.map_pt(x1, y1);
            s.painter.line(p0.x, p0.y, p1.x, p1.y);
            s.count_call();
            s.record(std::format("line({},{})->({},{})", p0.x, p0.y, p1.x, p1.y), OpLine { p0.x, p0.y, p1.x, p1.y });
        });
        ctx.set_function("rect", [&s](i32 x, i32 y, u32 w, u32 h, std::optional<bool> filled) {
            const auto p = s.map_pt(x, y);
            const bool f = filled.value_or(false);
            s.painter.rect(p.x, p.y, w, h, f);
            s.count_call();
            s.record(std::format("rect({}, {}, {}x{})", p.x, p.y, w, h), OpRect { p.x, p.y, w, h, f });
        });
        ctx.set_function("circle", [&s](i32 cx, i32 cy, u32 r, std::optional<bool> filled) {
            const auto p = s.map_pt(cx, cy);
            const bool f = filled.value_or(false);
            s.painter.circle(p.x, p.y, r, f);
            s.count_call();
            s.record(std::format("circle({}, {}, r={})", p.x, p.y, r), OpCircle { p.x, p.y, r, f });
        });
        ctx.set_function("ellipse", [&s](i32 cx, i32 cy, u32 rx, u32 ry, std::optional<bool> filled) {
            const auto p = s.map_pt(cx, cy);
            const bool f = filled.value_or(false);
            s.painter.ellipse(p.x, p.y, rx, ry, f);
            s.count_call();
            s.record(std::format("ellipse({}, {}, {}x{})", p.x, p.y, rx, ry), OpEllipse { p.x, p.y, rx, ry, f });
        });

        auto convert_points = [&s](const std::vector<std::array<i32, 2>>& raw) {
            std::vector<ivec2> pts;
            pts.reserve(raw.size());
            const auto o = s.origin();
            for (const auto& xy : raw) {
                pts.push_back(ivec2 { xy[0] + o.x, xy[1] + o.y });
            }
            return pts;
        };

        ctx.set_function("polyline", [&s, convert_points](
            const std::vector<std::array<i32, 2>>& raw,
            std::optional<bool> closed
        ) {
            auto pts = convert_points(raw);
            const bool cl = closed.value_or(false);
            s.painter.polyline(pts, cl);
            s.count_call();
            s.record(std::format("polyline({} pts)", pts.size()), OpPolyline { std::move(pts), cl });
        });

        ctx.set_function("polygon", [&s, convert_points](
            const std::vector<std::array<i32, 2>>& raw,
            std::optional<bool> filled
        ) {
            auto pts = convert_points(raw);
            const bool f = filled.value_or(true);
            s.painter.polygon(pts, f);
            s.count_call();
            s.record(std::format("polygon({} pts)", pts.size()), OpPolygon { std::move(pts), f });
        });

        ctx.set_function("quad_bezier", [&s](
            std::array<i32, 2> p0,
            std::array<i32, 2> p1,
            std::array<i32, 2> p2,
            std::optional<u32> segments
        ) {
            const auto a = s.map_pt(p0[0], p0[1]);
            const auto b = s.map_pt(p1[0], p1[1]);
            const auto c = s.map_pt(p2[0], p2[1]);
            const u32 seg = segments.value_or(0);
            s.painter.quadratic_bezier(a, b, c, seg);
            s.count_call();
            s.record("quad_bezier", OpQuadBezier { a, b, c, seg });
        });

        ctx.set_function("cubic_bezier", [&s](
            std::array<i32, 2> p0,
            std::array<i32, 2> p1,
            std::array<i32, 2> p2,
            std::array<i32, 2> p3,
            std::optional<u32> segments
        ) {
            const auto a = s.map_pt(p0[0], p0[1]);
            const auto b = s.map_pt(p1[0], p1[1]);
            const auto c = s.map_pt(p2[0], p2[1]);
            const auto d = s.map_pt(p3[0], p3[1]);
            const u32 seg = segments.value_or(0);
            s.painter.cubic_bezier(a, b, c, d, seg);
            s.count_call();
            s.record("cubic_bezier", OpCubicBezier { a, b, c, d, seg });
        });

        // 6. 闭区域智能油漆桶填充
        ctx.set_function("flood_fill", [&s](
            i32 x,
            i32 y,
            const alib0::lua::Object& col,
            std::optional<FillSpec> spec
        ) {
            FillOptions opts {};
            if (spec.has_value()) {
                if (spec->require_closed) opts.require_closed = *spec->require_closed;
                if (spec->tolerance)      opts.tolerance = *spec->tolerance;
                if (spec->blend)          opts.blend = *spec->blend;
                if (spec->boundary_color) opts.boundary_color = *spec->boundary_color;
            }
            const auto p = s.map_pt(x, y);
            const Color c = decode_color_arg(col);
            const FillResult r = s.painter.flood_fill(p.x, p.y, c, opts);
            s.count_call();
            s.record(std::format("flood_fill({}, {})", p.x, p.y), OpFloodFill { p.x, p.y, c, opts });
            return FillReport {
                .ok = r.ok(),
                .status = std::string(alib0::enum_name(r.status)),
                .pixels = r.pixels_filled,
                .cache_hit = r.cache_hit
            };
        });
    }

} // namespace lua_painter

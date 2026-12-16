#include <alib0/extra/table.h>
#include <alib0/io.h>
#include <alib0/lua.h>
#include <ave0/image.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace ave0;
using namespace ave0::strokes;

namespace {

    // ==================== C++26 <meta> 零样板反射配置结构 ====================

    /// Lua 侧可选字段笔刷补丁：`brush({ color = ..., radius = 12, shape = "SoftCircle", blend = "Additive" })`
    struct BrushPatch {
        std::optional<Color> color;
        std::optional<u32> radius;
        std::optional<BrushShape> shape;
        std::optional<BlendMode> blend;
        std::optional<f32> hardness;
        std::optional<f32> spacing;
    };

    /// Lua 侧油漆桶选项：`flood_fill(x, y, col, { tolerance = 60, require_closed = true, blend = "Replace" })`
    struct FillSpec {
        std::optional<bool> require_closed;
        std::optional<u8> tolerance;
        std::optional<BlendMode> blend;
    };

    /// Lua 侧油漆桶返回值（自动反射为 Lua Table）
    struct FillReport {
        bool ok { false };
        std::string status;
        u64 pixels { 0 };
        bool cache_hit { false };
    };

    struct LayerStats {
        std::string name;
        u64 draw_calls { 0 };
        double elapsed_ms { 0.0 };
    };

    /// 十六进制色码解析：支持 `#RGB` / `#RGBA` / `#RRGGBB` / `#RRGGBBAA`
    [[nodiscard]] std::optional<Color> parse_hex_color(std::string_view hex) noexcept {
        if (!hex.empty() && hex.front() == '#') {
            hex.remove_prefix(1);
        }
        auto nibble = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
            if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
            return -1;
        };
        auto byte_at = [&](std::size_t pos) -> int {
            const int hi = nibble(hex[pos]);
            const int lo = nibble(hex[pos + 1]);
            return (hi < 0 || lo < 0) ? -1 : ((hi << 4) | lo);
        };

        if (hex.size() == 3 || hex.size() == 4) {
            const int r = nibble(hex[0]);
            const int g = nibble(hex[1]);
            const int b = nibble(hex[2]);
            const int a = (hex.size() == 4) ? nibble(hex[3]) : 15;
            if (r < 0 || g < 0 || b < 0 || a < 0) return std::nullopt;
            return Color {
                static_cast<u8>(r * 17),
                static_cast<u8>(g * 17),
                static_cast<u8>(b * 17),
                static_cast<u8>(a * 17)
            };
        }
        if (hex.size() == 6 || hex.size() == 8) {
            const int r = byte_at(0);
            const int g = byte_at(2);
            const int b = byte_at(4);
            const int a = (hex.size() == 8) ? byte_at(6) : 255;
            if (r < 0 || g < 0 || b < 0 || a < 0) return std::nullopt;
            return Color {
                static_cast<u8>(r),
                static_cast<u8>(g),
                static_cast<u8>(b),
                static_cast<u8>(a)
            };
        }
        return std::nullopt;
    }

    /// HSV(h in [0, 360), s/v in [0, 1]) -> RGBA8
    [[nodiscard]] Color hsv_to_color(double h, double s, double v, double a = 1.0) noexcept {
        h = std::fmod(h, 360.0);
        if (h < 0.0) h += 360.0;
        s = std::clamp(s, 0.0, 1.0);
        v = std::clamp(v, 0.0, 1.0);
        a = std::clamp(a, 0.0, 1.0);

        const double c = v * s;
        const double x = c * (1.0 - std::abs(std::fmod(h / 60.0, 2.0) - 1.0));
        const double m = v - c;
        double r = 0.0, g = 0.0, b = 0.0;
        if (h < 60.0)       { r = c; g = x; b = 0; }
        else if (h < 120.0) { r = x; g = c; b = 0; }
        else if (h < 180.0) { r = 0; g = c; b = x; }
        else if (h < 240.0) { r = 0; g = x; b = c; }
        else if (h < 300.0) { r = x; g = 0; b = c; }
        else                { r = c; g = 0; b = x; }

        return Color {
            static_cast<u8>(std::clamp((r + m) * 255.0, 0.0, 255.0)),
            static_cast<u8>(std::clamp((g + m) * 255.0, 0.0, 255.0)),
            static_cast<u8>(std::clamp((b + m) * 255.0, 0.0, 255.0)),
            static_cast<u8>(std::clamp(a * 255.0, 0.0, 255.0))
        };
    }

    /// 将 Lua 传入的 Color（支持 `{r,g,b,a}` 表或 `"#rrggbb[aa]"` 字符串）统一解码
    [[nodiscard]] Color decode_color_arg(const alib0::lua::Object& obj, Color fallback = Color::White()) {
        if (obj.is_string()) {
            auto sv = obj.as<std::string>();
            if (sv.has_value()) {
                if (auto c = parse_hex_color(*sv)) {
                    return *c;
                }
            }
            return fallback;
        }
        return obj.as_or<Color>(fallback);
    }

    /// Lua 画布运行期状态（维护局部坐标偏移栈、笔刷栈与图层遥测）
    struct PainterSession {
        Canvas& canvas;
        Painter& painter;
        std::vector<ivec2> offset_stack { { 0, 0 } };
        std::vector<Brush> brush_stack {};
        std::vector<LayerStats> layers {};
        u64 total_draw_calls { 0 };
        u64 active_layer_calls { 0 };

        [[nodiscard]] ivec2 origin() const noexcept { return offset_stack.back(); }

        [[nodiscard]] ivec2 map_pt(i32 x, i32 y) const noexcept {
            const auto o = origin();
            return { x + o.x, y + o.y };
        }

        void count_call() noexcept {
            ++total_draw_calls;
            ++active_layer_calls;
        }

        void apply_brush_patch(const BrushPatch& p) noexcept {
            Brush b = painter.brush();
            if (p.color)    b.color = *p.color;
            if (p.radius)   b.radius = *p.radius;
            if (p.shape)    b.shape = *p.shape;
            if (p.blend)    b.blend = *p.blend;
            if (p.hardness) b.hardness = *p.hardness;
            if (p.spacing)  b.spacing = *p.spacing;
            painter.set_brush(b);
        }
    };

    /// 将 Agent 友好的分层绘图 DSL 注入到隔离的 `ExecutionContext`
    void bind_painter_dsl(alib0::lua::ExecutionContext& ctx, PainterSession& s) {
        // 枚举注册（Lua 中既可直接写字符串 "Additive"，也可写 BlendMode.Additive）
        ctx.register_enum<BlendMode>();
        ctx.register_enum<BrushShape>();

        // 1. 颜色构造工具（Agent 最友好的 4 种方式）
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

        // 3. 逻辑图层与局部坐标平移栈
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

            if (local_err.has_error()) {
                throw std::runtime_error(std::string(local_err.records.front().message));
            }
        });

        // 4. 背景与渐变原语
        ctx.set_function("fill_rect", [&s](i32 x, i32 y, u32 w, u32 h, const alib0::lua::Object& col) {
            const auto p = s.map_pt(x, y);
            const Color c = decode_color_arg(col, s.painter.brush().color);
            (void)s.canvas.fill_rect(p.x, p.y, w, h, c.r, c.g, c.b, c.a);
            s.count_call();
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
        });

        // 5. 绘图原语（点、线、矩形、圆、椭圆、折线、多边形、贝塞尔）
        ctx.set_function("stamp", [&s](i32 x, i32 y) {
            const auto p = s.map_pt(x, y);
            s.painter.stamp(p.x, p.y);
            s.count_call();
        });
        ctx.set_function("dot", [&s](i32 x, i32 y) {
            const auto p = s.map_pt(x, y);
            s.painter.dot(p.x, p.y);
            s.count_call();
        });
        ctx.set_function("line", [&s](i32 x0, i32 y0, i32 x1, i32 y1) {
            const auto p0 = s.map_pt(x0, y0);
            const auto p1 = s.map_pt(x1, y1);
            s.painter.line(p0.x, p0.y, p1.x, p1.y);
            s.count_call();
        });
        ctx.set_function("rect", [&s](i32 x, i32 y, u32 w, u32 h, std::optional<bool> filled) {
            const auto p = s.map_pt(x, y);
            s.painter.rect(p.x, p.y, w, h, filled.value_or(false));
            s.count_call();
        });
        ctx.set_function("circle", [&s](i32 cx, i32 cy, u32 r, std::optional<bool> filled) {
            const auto p = s.map_pt(cx, cy);
            s.painter.circle(p.x, p.y, r, filled.value_or(false));
            s.count_call();
        });
        ctx.set_function("ellipse", [&s](i32 cx, i32 cy, u32 rx, u32 ry, std::optional<bool> filled) {
            const auto p = s.map_pt(cx, cy);
            s.painter.ellipse(p.x, p.y, rx, ry, filled.value_or(false));
            s.count_call();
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
            const auto pts = convert_points(raw);
            s.painter.polyline(pts, closed.value_or(false));
            s.count_call();
        });

        ctx.set_function("polygon", [&s, convert_points](
            const std::vector<std::array<i32, 2>>& raw,
            std::optional<bool> filled
        ) {
            const auto pts = convert_points(raw);
            s.painter.polygon(pts, filled.value_or(true));
            s.count_call();
        });

        ctx.set_function("quad_bezier", [&s](
            std::array<i32, 2> p0,
            std::array<i32, 2> p1,
            std::array<i32, 2> p2,
            std::optional<u32> segments
        ) {
            s.painter.quadratic_bezier(
                s.map_pt(p0[0], p0[1]),
                s.map_pt(p1[0], p1[1]),
                s.map_pt(p2[0], p2[1]),
                segments.value_or(0)
            );
            s.count_call();
        });

        ctx.set_function("cubic_bezier", [&s](
            std::array<i32, 2> p0,
            std::array<i32, 2> p1,
            std::array<i32, 2> p2,
            std::array<i32, 2> p3,
            std::optional<u32> segments
        ) {
            s.painter.cubic_bezier(
                s.map_pt(p0[0], p0[1]),
                s.map_pt(p1[0], p1[1]),
                s.map_pt(p2[0], p2[1]),
                s.map_pt(p3[0], p3[1]),
                segments.value_or(0)
            );
            s.count_call();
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
            }
            const auto p = s.map_pt(x, y);
            const FillResult r = s.painter.flood_fill(p.x, p.y, decode_color_arg(col), opts);
            s.count_call();
            return FillReport {
                .ok = r.ok(),
                .status = std::string(alib0::enum_name(r.status)),
                .pixels = r.pixels_filled,
                .cache_hit = r.cache_hit
            };
        });
    }

} // namespace

int main(int argc, char** argv) {
    std::string script_path;
    std::string out_path = "lua_painter_out.png";
    SaveOption save_mode = SaveOption::Full;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if ((arg == "-s" || arg == "--script") && i + 1 < argc) {
            script_path = argv[++i];
        } else if ((arg == "-o" || arg == "--out") && i + 1 < argc) {
            out_path = argv[++i];
        } else if (arg == "--clip") {
            save_mode = SaveOption::Clip;
        } else if (arg == "-h" || arg == "--help") {
            std::printf(
                "Usage: lua-painter [--script <scene.lua>] [--out <output.png>] [--clip]\n"
                "  Default script: examples/lua-painter/demo_scene.lua\n"
            );
            return 0;
        } else if (script_path.empty()) {
            script_path = std::string(arg);
        }
    }

    if (script_path.empty()) {
        if (std::filesystem::exists("examples/lua-painter/demo_scene.lua")) {
            script_path = "examples/lua-painter/demo_scene.lua";
        } else if (std::filesystem::exists("demo_scene.lua")) {
            script_path = "demo_scene.lua";
        } else {
            std::fprintf(stderr, "[lua-painter] Could not find demo_scene.lua; pass --script <file.lua>\n");
            return 1;
        }
    }

    Canvas canvas(CanvasConfig {
        .chunk_size = 128,
        .channels = 4,
        .fill_color = { 10, 14, 28, 255 },
        .max_chunks = 512,
        .max_export_bytes = 128ULL * 1024ULL * 1024ULL
    });
    Painter painter(canvas);
    PainterSession session { .canvas = canvas, .painter = painter };

    // 在沙箱安全库 + 隔离 ExecutionContext 中运行 Lua 绘图脚本
    alib0::lua::State lua(alib0::lua::Lib::Safe);
    auto ctx = lua.create_context(alib0::lua::EnvMode::InheritGlobal);
    bind_painter_dsl(ctx, session);

    alib0::Error err;
    alib0::Reporter rep(err);

    const auto t_start = std::chrono::steady_clock::now();
    auto entry = alib0::load_entry(script_path, rep);
    const bool ran = ctx.exec_io<void>(entry.open(alib0::OpenMode::Read), script_path, rep);
    const auto t_end = std::chrono::steady_clock::now();
    const double total_ms = std::chrono::duration<double, std::milli>(t_end - t_start).count();

    if (!ran || err.has_error()) {
        std::fprintf(stderr, "[lua-painter] Script execution failed:\n");
        for (const auto& rec : err.records) {
            std::fprintf(stderr, "  [code %lld] %.*s\n",
                         static_cast<long long>(rec.code),
                         static_cast<int>(rec.message.size()),
                         rec.message.data());
        }
        return 1;
    }

    const auto ext = canvas.estimate_extent(save_mode);
    const bool saved = canvas.save(
        alib0::load_entry(out_path, rep).open(alib0::OpenMode::Write),
        ImageFileFormat::Png,
        save_mode
    );

    if (!saved) {
        std::fprintf(stderr, "[lua-painter] Failed to save PNG to %s\n", out_path.c_str());
        return 1;
    }

    // 输出图层与渲染诊断表
    alib0::Table tbl(alib0::TableConfig::unicode_rounded());
    tbl[0][0] << "Layer / Metric";
    tbl[0][1] << "Draw Calls";
    tbl[0][2] << "Time (ms)";
    std::size_t row = 1;
    for (const auto& ls : session.layers) {
        tbl[row][0] << ls.name;
        tbl[row][1] << ls.draw_calls;
        tbl[row][2] << std::format("{:.2f}", ls.elapsed_ms);
        ++row;
    }
    tbl[row][0] << "TOTAL (" << alib0::lua::lua_backend_name() << ")";
    tbl[row][1] << session.total_draw_calls;
    tbl[row][2] << std::format("{:.2f}", total_ms);

    std::printf("%s\n", tbl.str().c_str());
    std::printf(
        "[lua-painter] Exported %ux%u PNG (%zu chunks, %llu px) -> %s\n",
        ext.width,
        ext.height,
        canvas.chunk_count(),
        static_cast<unsigned long long>(canvas.pixel_count()),
        out_path.c_str()
    );
    return 0;
}

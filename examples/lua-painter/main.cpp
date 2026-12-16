#include "color_utils.h"
#include "lua_stroker.h"
#include "painter_dsl.h"
#include "stroke_tape.h"
#include "viewer.h"

#include <alib0/command.h>
#include <alib0/extra/table.h>
#include <alib0/io.h>
#include <alib0/lua.h>
#include <ave0/image.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>

namespace {

    using namespace ave0;
    using namespace ave0::strokes;
    using namespace lua_painter;

    /// `lua-painter render` 反射选项结构体（C++26 `<meta>` 自动注册 CLI 选项与帮助文档）
    struct RenderOpts {
        [[=alib0::attr::short_name('s'), =alib0::attr::desc("Lua scene script path"), =alib0::attr::value_name("FILE")]]
        std::string script = "examples/lua-painter/demo_scene.lua";

        [[=alib0::attr::short_name('o'), =alib0::attr::desc("Output PNG file path"), =alib0::attr::value_name("PNG")]]
        std::string out = "lua_painter_out.png";

        [[=alib0::attr::short_name('b'), =alib0::attr::desc("Canvas background hex color"), =alib0::attr::value_name("HEX")]]
        std::string bg = "#0a0e1c";

        [[=alib0::attr::short_name('c'), =alib0::attr::desc("Export clipped bounds instead of full canvas")]]
        bool clip = false;
    };

    /// `lua-painter view` 反射选项结构体（逐笔触时间轴回放 + 断点调试）
    struct ViewOpts {
        [[=alib0::attr::short_name('s'), =alib0::attr::desc("Lua scene script path"), =alib0::attr::value_name("FILE")]]
        std::string script = "examples/lua-painter/demo_scene.lua";

        [[=alib0::attr::short_name('d'), =alib0::attr::desc("Total playback duration in seconds"), =alib0::attr::value_name("SEC")]]
        double duration = 4.0;

        [[=alib0::attr::short_name('p'), =alib0::attr::rename("pause-bp"), =alib0::attr::desc("Pause automatically when hitting breakpoint()")]]
        bool pause_bp = false;

        [[=alib0::attr::short_name('b'), =alib0::attr::desc("Canvas background hex color"), =alib0::attr::value_name("HEX")]]
        std::string bg = "#0a0e1c";

        [[=alib0::attr::desc("Run headless without opening a GUI window (exports PNG sequence)")]]
        bool headless = false;

        [[=alib0::attr::rename("bp-only"), =alib0::attr::desc("In headless mode, export only explicit breakpoint() frames + final frame")]]
        bool bp_only = false;

        [[=alib0::attr::rename("frames-dir"), =alib0::attr::desc("Output directory for headless PNG sequence"), =alib0::attr::value_name("DIR")]]
        std::string frames_dir = "lua_painter_frames";

        [[=alib0::attr::rename("max-frames"), =alib0::attr::desc("Maximum sampled frames in headless mode"), =alib0::attr::value_name("N")]]
        int max_frames = 16;

        [[=alib0::attr::short_name('o'), =alib0::attr::desc("PNG path for 'Save Current Frame' button"), =alib0::attr::value_name("PNG")]]
        std::string out = "lua_painter_frame.png";
    };

    [[nodiscard]] std::string resolve_script_path(std::string path) {
        if (std::filesystem::exists(path)) {
            return path;
        }
        if (path == "examples/lua-painter/demo_scene.lua" && std::filesystem::exists("demo_scene.lua")) {
            return "demo_scene.lua";
        }
        return path;
    }

    [[nodiscard]] CanvasConfig make_canvas_config(std::string_view bg_hex) {
        const Color bg = parse_hex_color(bg_hex).value_or(Color { 10, 14, 28, 255 });
        return CanvasConfig {
            .chunk_size = 128,
            .channels = 4,
            .fill_color = { bg.r, bg.g, bg.b, bg.a },
            .max_chunks = 512,
            .max_export_bytes = 128ULL * 1024ULL * 1024ULL
        };
    }

    void print_errors(const alib0::Error& err) {
        for (const auto& rec : err.records) {
            std::fprintf(stderr, "  [code %lld] %.*s\n",
                         static_cast<long long>(rec.code),
                         static_cast<int>(rec.message.size()),
                         rec.message.data());
        }
    }

    int run_render(const RenderOpts& opts) {
        const std::string script_path = resolve_script_path(opts.script);
        Canvas canvas(make_canvas_config(opts.bg));
        Painter painter(canvas);
        PainterSession session { .canvas = canvas, .painter = painter };

        alib0::lua::State lua(alib0::lua::Lib::Safe);
        auto ctx = lua.create_context(alib0::lua::EnvMode::InheritGlobal);
        bind_painter_dsl(ctx, session);

        const std::string base_dir = std::filesystem::path(script_path).parent_path().string();
        LuaStroker stroker(canvas, ctx, base_dir);
        bind_lua_stroker(ctx, stroker);

        alib0::Error err;
        alib0::Reporter rep(err);

        const auto t0 = std::chrono::steady_clock::now();
        auto entry = alib0::load_entry(script_path, rep);
        const bool ran = ctx.exec_io<void>(entry.open(alib0::OpenMode::Read), script_path, rep);
        const auto t1 = std::chrono::steady_clock::now();
        const double total_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        const std::size_t stroke_plugins = stroker.stroke_count();
        const std::uint64_t dirty_events = stroker.observed_dirty_events();
        stroker.detach();

        if (!ran || err.has_error()) {
            std::fprintf(stderr, "[lua-painter] Script execution failed:\n");
            print_errors(err);
            return 1;
        }

        const SaveOption mode = opts.clip ? SaveOption::Clip : SaveOption::Full;
        const auto ext = canvas.estimate_extent(mode);
        const bool saved = canvas.save(
            alib0::load_entry(opts.out, alib0::Reporter::silent()).open(alib0::OpenMode::Write),
            ImageFileFormat::Png,
            mode,
            90,
            rep
        );
        if (!saved) {
            std::fprintf(stderr, "[lua-painter] Failed to save PNG to %s\n", opts.out.c_str());
            return 1;
        }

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
            "[lua-painter] Exported %ux%u PNG (%zu chunks, %llu px, %zu lua stroke(s), %llu dirty events) -> %s\n",
            ext.width,
            ext.height,
            canvas.chunk_count(),
            static_cast<unsigned long long>(canvas.pixel_count()),
            stroke_plugins,
            static_cast<unsigned long long>(dirty_events),
            opts.out.c_str()
        );
        return 0;
    }

    int run_view(const ViewOpts& opts) {
        const std::string script_path = resolve_script_path(opts.script);
        const CanvasConfig cfg = make_canvas_config(opts.bg);
        Canvas record_canvas(cfg);
        Painter record_painter(record_canvas);
        StrokeTape tape;
        PainterSession session {
            .canvas = record_canvas,
            .painter = record_painter,
            .tape = &tape
        };

        alib0::lua::State lua(alib0::lua::Lib::Safe);
        auto ctx = lua.create_context(alib0::lua::EnvMode::InheritGlobal);
        bind_painter_dsl(ctx, session);

        const std::string base_dir = std::filesystem::path(script_path).parent_path().string();
        LuaStroker stroker(record_canvas, ctx, base_dir);
        bind_lua_stroker(ctx, stroker);

        alib0::Error err;
        alib0::Reporter rep(err);

        auto entry = alib0::load_entry(script_path, rep);
        const bool ran = ctx.exec_io<void>(entry.open(alib0::OpenMode::Read), script_path, rep);
        stroker.detach();
        if (!ran || err.has_error()) {
            std::fprintf(stderr, "[lua-painter] Script execution failed during tape recording:\n");
            print_errors(err);
            return 1;
        }

        const CanvasBounds full_bounds = record_canvas.bounds();
        const Color bg = parse_hex_color(opts.bg).value_or(Color { 10, 14, 28, 255 });
        ViewConfig vcfg {
            .duration_sec = opts.duration,
            .pause_on_breakpoints = opts.pause_bp,
            .headless = opts.headless,
            .breakpoints_only = opts.bp_only,
            .max_frames = opts.max_frames,
            .frames_dir = opts.frames_dir,
            .save_path = opts.out,
            .bg_color = bg
        };

        const bool ok = run_interactive_view(tape, cfg, full_bounds, vcfg, rep);
        if (!ok || err.has_error()) {
            std::fprintf(stderr, "[lua-painter] View playback failed:\n");
            print_errors(err);
            return 1;
        }
        return 0;
    }

} // namespace

int main(int argc, const char* argv[]) {
    alib0::Command cmd;
    cmd.set_name("lua-painter")
       .set_version("v0.2.0")
       .set_description("Agent-friendly layered Lua 2D Canvas painter with timed stroke playback & breakpoints")
       .option(alib0::OptionSpec::flag("help", 'h', "Show help message"))
       .example("lua-painter render -s examples/lua-painter/demo_scene.lua -o out.png", "Render Lua script to PNG")
       .example("lua-painter view -d 5.0", "Open interactive stroke playback & breakpoint viewer")
       .example("lua-painter view --headless --bp-only --frames-dir /tmp/bp", "Export breakpoint snapshots headlessly");

    int exit_code = 0;

    cmd.on<RenderOpts>("render", [&](const alib0::CommandContext& ctx, const RenderOpts& opts) {
        if (ctx.flag("help")) {
            std::printf("%s\n", cmd.help_str("render").c_str());
            return alib0::CommandResult::stop(0);
        }
        exit_code = run_render(opts);
        return alib0::CommandResult::stop(exit_code);
    }).desc("Render a Lua scene script directly to a PNG image");

    cmd.on<ViewOpts>("view", [&](const alib0::CommandContext& ctx, const ViewOpts& opts) {
        if (ctx.flag("help")) {
            std::printf("%s\n", cmd.help_str("view").c_str());
            return alib0::CommandResult::stop(0);
        }
        exit_code = run_view(opts);
        return alib0::CommandResult::stop(exit_code);
    }).desc("Play back strokes over time with breakpoint pausing (GUI window or --headless)");

    cmd.on("help", [&](const alib0::CommandContext&) {
        std::printf("%s\n", cmd.help_str().c_str());
        return alib0::CommandResult::stop(0);
    }).desc("Display CLI help overview");

    // 无子命令时：--help 打印帮助，否则默认运行 render
    if (argc <= 1) {
        return run_render(RenderOpts{});
    }

    alib0::Error cli_err;
    auto summary = cmd.from_args(argc, argv, true, alib0::Reporter(cli_err));
    if (!summary.matched) {
        // 兼容 `lua-painter -h` / `lua-painter --help`
        if (std::string_view(argv[1]) == "-h" || std::string_view(argv[1]) == "--help") {
            std::printf("%s\n", cmd.help_str().c_str());
            return 0;
        }
        std::fprintf(stderr, "[lua-painter] Unknown command or option. Run `lua-painter help`.\n");
        if (cli_err.has_error()) {
            print_errors(cli_err);
        }
        return 2;
    }
    if (!summary.ok || cli_err.has_error()) {
        std::fprintf(stderr, "[lua-painter] CLI error:\n");
        print_errors(cli_err);
        return 2;
    }
    return exit_code;
}

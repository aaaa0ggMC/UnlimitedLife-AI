#include "app.h"
#include "perf_test.h"

#include <alib0/command.h>
#include <alib0/log.h>

#include <charconv>
#include <string_view>

using enum alib0::LogLevel;

namespace {

    auto parse_u32(std::string_view sv, ave0::u32& out) -> bool {
        ave0::u32 val = 0;
        const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
        if (ec != std::errc{} || ptr != sv.data() + sv.size() || val == 0) {
            return false;
        }
        out = val;
        return true;
    }

    auto print_usage(alib0::Logger& lg) -> void {
        lg(Info) << "Usage:\n"
                 << "  text-rendering [--width N] [--height N] [--no-validation] [--legacy-rp]\n"
                 << "  text-rendering perf-test [--frames N] [--warmup N] [--width N] [--height N] [--validation] [--out <file.json>]\n"
                 << "Controls: F1 toggle UI, Mouse Wheel zoom, Middle/Right Drag pan, ESC quit." << alib0::endlog;
    }

} // namespace

auto main(int argc, const char* argv[]) -> int {
    alib0::LogSystem log_sys;
    log_sys.add_mod<alib0::ConsoleTarget>("console");
    alib0::Logger lg(log_sys, "TextPlayground");

    alib0::Command cmd;
    cmd.set_name("text-rendering");

    cmd.on("help", [&](const alib0::CommandContext& /*ctx*/) -> alib0::CommandResult {
        print_usage(lg);
        return alib0::CommandResult::stop(0);
    });

    cmd.on("perf-test", [&](const alib0::CommandContext& ctx) -> alib0::CommandResult {
        text_playground::PerfTestConfig pcfg {};
        const auto args = ctx.remains();
        for (std::size_t i = 0; i < args.size(); ++i) {
            const std::string_view arg = args[i];
            if (arg == "-h" || arg == "--help") {
                print_usage(lg);
                return alib0::CommandResult::stop(0);
            }
            if (arg == "--validation") {
                pcfg.enable_validation = true;
            } else if (arg == "--frames" && i + 1 < args.size()) {
                if (!parse_u32(args[++i], pcfg.measured_frames)) {
                    lg(Error) << "Invalid --frames value." << alib0::endlog;
                    return alib0::CommandResult::stop(2);
                }
            } else if (arg == "--warmup" && i + 1 < args.size()) {
                if (!parse_u32(args[++i], pcfg.warmup_frames)) {
                    lg(Error) << "Invalid --warmup value." << alib0::endlog;
                    return alib0::CommandResult::stop(2);
                }
            } else if (arg == "--width" && i + 1 < args.size()) {
                if (!parse_u32(args[++i], pcfg.width)) {
                    lg(Error) << "Invalid --width value." << alib0::endlog;
                    return alib0::CommandResult::stop(2);
                }
            } else if (arg == "--height" && i + 1 < args.size()) {
                if (!parse_u32(args[++i], pcfg.height)) {
                    lg(Error) << "Invalid --height value." << alib0::endlog;
                    return alib0::CommandResult::stop(2);
                }
            } else if (arg == "--out" && i + 1 < args.size()) {
                pcfg.output_json_path = std::string(args[++i]);
            } else {
                lg(Error) << "Unknown perf-test argument: " << alib0::log::quote(arg) << alib0::endlog;
                return alib0::CommandResult::stop(2);
            }
        }
        return alib0::CommandResult::stop(text_playground::run_perf_test(pcfg));
    });

    cmd.set_default([&](const alib0::CommandContext& ctx) -> alib0::CommandResult {
        text_playground::AppConfig cfg {};
        const auto args = ctx.remains();
        for (std::size_t i = 0; i < args.size(); ++i) {
            const std::string_view arg = args[i];
            if (arg == "-h" || arg == "--help") {
                print_usage(lg);
                return alib0::CommandResult::stop(0);
            }
            if (arg == "--no-validation") {
                cfg.enable_validation = false;
            } else if (arg == "--legacy-rp") {
                cfg.legacy_render_pass = true;
            } else if (arg == "--width" && i + 1 < args.size()) {
                if (!parse_u32(args[++i], cfg.width)) {
                    lg(Error) << "Invalid --width value." << alib0::endlog;
                    return alib0::CommandResult::stop(2);
                }
            } else if (arg == "--height" && i + 1 < args.size()) {
                if (!parse_u32(args[++i], cfg.height)) {
                    lg(Error) << "Invalid --height value." << alib0::endlog;
                    return alib0::CommandResult::stop(2);
                }
            } else {
                lg(Error) << "Unknown argument: " << alib0::log::quote(arg) << alib0::endlog;
                return alib0::CommandResult::stop(2);
            }
        }

        text_playground::Application app(cfg);
        if (!app.setup()) {
            lg(Error) << "Application setup failed." << alib0::endlog;
            return alib0::CommandResult::stop(1);
        }
        return alib0::CommandResult::stop(app.run());
    });

    const auto summary = cmd.from_args(argc, argv);
    return summary.last_code;
}

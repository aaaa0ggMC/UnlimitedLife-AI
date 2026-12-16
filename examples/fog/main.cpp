#include "app.h"
#include <alib0/command.h>
#include <algorithm>
#include <cstdlib>

using enum alib0::LogLevel;

namespace {
    using Command = alib0::Command;
    using CommandContext = alib0::CommandContext;
    using CommandResult = alib0::CommandResult;

    auto print_help(Command& cmd, alib0::Logger& lg) -> CommandResult {
        lg(Info) << cmd.help(true) << alib0::endlog;
        return CommandResult::ok();
    }

    /// 路由之后还有剩余 token：多半是子命令拼错，打印帮助并返回失败
    auto usage_error(const CommandContext& ctx, Command& cmd, alib0::Logger& lg) -> CommandResult {
        lg(Error) << "Unknown argument: " << quote(ctx.remains().front()) << alib0::endlog;
        (void)print_help(cmd, lg);
        return CommandResult::stop(2);
    }
}

auto main(int argc, const char* argv[]) -> int {
    alib0::LogSystem log_sys;
    log_sys.add_mod<alib0::ConsoleTarget>("console");
    alib0::Logger lg(log_sys, "Fog Entry");

    Command cmd;
    cmd.set_name("fog");
    cmd.on("radiance-check", [&](const CommandContext& ctx) -> CommandResult {
        if (!ctx.remains().empty()) return usage_error(ctx, cmd, lg);
        return CommandResult::stop(check_radiance_gpu());
    });
    cmd.on("editor-check", [&](const CommandContext& ctx) -> CommandResult {
        if (!ctx.remains().empty()) return usage_error(ctx, cmd, lg);
        return CommandResult::stop(check_editor());
    });
    cmd.on("help", [&](const CommandContext& ctx) -> CommandResult {
        if (!ctx.remains().empty()) return usage_error(ctx, cmd, lg);
        return print_help(cmd, lg);
    });

    cmd.set_default([&](const CommandContext& ctx) -> CommandResult {
        if (!ctx.remains().empty()) return usage_error(ctx, cmd, lg);

        // 读取配置：生成 Schema、编译 Schema、校验、反序列化一条龙。
        // FOG_CONFIG / FOG_MASCOT_SIZE 用于一次性截帧，不改变默认配置。
        const char* configured = std::getenv("FOG_CONFIG");
        const std::string_view config_path = configured && *configured ? std::string_view(configured) : config_file;
        AppConfig config;
        alib0::Error cfg_err;
        alib0::Reporter cfg_rep(cfg_err);
        if (!alib0::load_config(
                alib0::load_entry(config_path, cfg_rep).open(alib0::OpenMode::Read, alib0::IOBackend::Mixed, cfg_rep),
                config, alib0::data::JSON{}, cfg_rep)) {
            lg(Info) << "Failed to load " << quote(config_path) << ", using default config: "
                     << alib0::format_error_summary(cfg_err) << alib0::endlog;
        } else {
            lg(Info) << "Overriding configuration with " << quote(config_path) << " ..." << alib0::endlog;
        }
        if (const char* size = std::getenv("FOG_MASCOT_SIZE"); size && *size) {
            const auto pixels = static_cast<ave0::u32>(std::max(128L, std::strtol(size, nullptr, 10)));
            config.window.width = pixels;
            config.window.height = pixels;
        }

        App app(config);
        app.setup();
        return CommandResult::stop(app.run());
    });

    const auto summary = cmd.from_args(argc, argv);
    return summary.last_code;
}

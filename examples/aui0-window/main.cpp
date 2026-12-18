#include "app.h"

#include <alib0/command.h>

int main(int argc, const char* argv[]) {
    alib0::LogSystem logs;
    logs.add_mod<alib0::ConsoleTarget>("console");
    alib0::Logger log(logs, "aui0-window");
    alib0::Error err;
    alib0::Command cmd;
    cmd.set_name("aui0-window");
    cmd.option(alib0::OptionSpec::flag("headless"));
    cmd.option(alib0::OptionSpec::flag("debug"));
    cmd.option(alib0::OptionSpec::flag("validation"));
    cmd.option(alib0::OptionSpec::value("width"));
    cmd.option(alib0::OptionSpec::value("height"));
    cmd.option(alib0::OptionSpec::value("font"));
    cmd.set_default([&](const alib0::CommandContext& ctx) {
        aui_window::AppConfig cfg {};
        if (ctx.has_opt("width")) cfg.width = ctx.opt_or<ave0::u32>("width", 0);
        if (ctx.has_opt("height")) cfg.height = ctx.opt_or<ave0::u32>("height", 0);
        if (!cfg.width || !cfg.height || !ctx.remains().empty()) return alib0::CommandResult::stop(2);
        cfg.headless = ctx.flag("headless");
        cfg.debug = ctx.flag("debug");
        cfg.validation = ctx.flag("validation");
        cfg.font = ctx.opt_or<std::string>("font", "");
        aui_window::Application app(cfg, log);
        return alib0::CommandResult::stop(app.setup() ? app.run() : 1);
    });
    const auto result = cmd.from_args(argc, argv, true, err);
    if (!result.ok || result.last_code == 2) {
        log.error("Usage: aui0-window [--headless] [--debug] [--validation] [--width N] [--height N] [--font PATH]");
        return 2;
    }
    return result.last_code;
}

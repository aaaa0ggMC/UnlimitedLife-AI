#include "app.h"

#include <alib0/command.h>
#include <alib0/data/config.h>

auto main(int argc, const char* argv[]) -> int {
    alib0::LogSystem logs;
    logs.add_mod<alib0::ConsoleTarget>("console");
    alib0::Logger log(logs, "Experimental");
    alib0::Error err;

    alib0::Command cmd;
    cmd.set_name("experimental");
    cmd.option(alib0::OptionSpec::flag("headless"));
    cmd.option(alib0::OptionSpec::flag("waves"));
    cmd.set_default([&](const alib0::CommandContext& ctx) {
        if (!ctx.remains().empty()) return alib0::CommandResult::stop(2);

        experimental::AppConfig cfg {};
        auto config = alib0::load_entry("examples/experimental/config.json", err).open();
        if (!alib0::load_config(config, cfg, alib0::data::JSON{}, err)) {
            log.error("Config: {}", alib0::format_error_summary(err));
            return alib0::CommandResult::stop(1);
        }
        cfg.headless = ctx.flag("headless");
        if (ctx.flag("waves")) cfg.program = experimental::Program::Waves;

        experimental::Application app(cfg, log);
        if (!app.setup()) return alib0::CommandResult::stop(1);
        return alib0::CommandResult::stop(app.run());
    });

    const auto args = cmd.from_args(argc, argv, true, err);
    if (!args.ok || args.last_code == 2) {
        log.error("Usage: experimental [--headless] [--waves]");
        return 2;
    }
    return args.last_code;
}

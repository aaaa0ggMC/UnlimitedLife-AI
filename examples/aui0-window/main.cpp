#include "app.h"

#include <alib0/command.h>

int main(int argc, const char* argv[]) {
    alib0::LogSystem logs;
    logs.add_mod<alib0::ConsoleTarget>("console");
    alib0::Logger log(logs, "aui0-window");
    alib0::Error err;

    alib0::Command cmd;
    cmd.set_name("aui0-window")
       .set_default<aui_window::AppConfig>([&](const alib0::CommandContext& ctx, const aui_window::AppConfig& cfg) {
           if (!cfg.width || !cfg.height || !ctx.remains().empty()) return alib0::CommandResult::stop(2);
           aui_window::Application app(cfg, log);
           return alib0::CommandResult::stop(app.setup() ? app.run() : 1);
       }, err);

    const auto result = cmd.from_args(argc, argv, true, err);
    if (!result.ok || result.last_code == 2) {
        log.error("Usage: aui0-window [--headless] [--debug] [--validation] [--width N] [--height N] [--font PATH]");
        return 2;
    }
    return result.last_code;
}

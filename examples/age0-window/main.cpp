#include "app.h"

#include <alib0/command.h>

int main(int argc, const char* argv[]) {
    alib0::Logger log(alib0::alogger);
    alib0::Error err;

    alib0::Command cmd;
    cmd.set_name("age0-window")
       .set_default<age0_window::AppConfig>([&](const alib0::CommandContext&, const age0_window::AppConfig& cfg) -> alib0::CommandResult {
           if (cfg.help) {
               log.info("Usage: age0-window [-v|--validation] [-H|--headless] [-f|--frames N]");
               return alib0::CommandResult::stop(0);
           }
           age0_window::Application app(cfg, log);
           if (!app.setup()) {
               return alib0::CommandResult::stop(1);
           }
           return alib0::CommandResult::stop(app.run());
       }, err);

    const auto summary = cmd.from_args(argc, argv, true, err);
    if (!summary.ok) {
        log.error("Invalid command line arguments (use --help for usage)");
        return 2;
    }
    return summary.last_code;
}

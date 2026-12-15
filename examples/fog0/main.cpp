#include "fog_types.h"

#include <alib0/command.h>

#include <iostream>
#include <string>

int main(int argc, const char* argv[]) {
    alib0::Command cmd;
    cmd.add_option(alib0::router_root_node, { .long_name = "assets",     .short_name = 'a', .is_flag = false, .default_value = "assets/fog",          .description = "Fog assets directory (shaders/textures)" });
    cmd.add_option(alib0::router_root_node, { .long_name = "out",        .short_name = 'o', .is_flag = false, .default_value = "/tmp/fog0_render.tga", .description = "Output TGA path for render-check" });
    cmd.add_option(alib0::router_root_node, { .long_name = "width",      .short_name = 'W', .is_flag = false, .default_value = "1280",                .description = "Offscreen render width" });
    cmd.add_option(alib0::router_root_node, { .long_name = "height",     .short_name = 'H', .is_flag = false, .default_value = "720",                 .description = "Offscreen render height" });
    cmd.add_option(alib0::router_root_node, { .long_name = "validation", .short_name = 'v', .is_flag = true,  .default_value = "",                    .description = "Enable Vulkan validation layers" });

    cmd.on("help", [&](const alib0::CommandContext&) {
        std::cout << cmd.help().str() << "\n";
        return alib0::CommandResult::ok();
    }).desc("Show command help");

    cmd.on("radiance-check", [&](const alib0::CommandContext& ctx) {
        const auto assets = std::string(ctx.opt("assets").to_or<std::string_view>("assets/fog"));
        const bool val    = ctx.flag("validation");
        return alib0::CommandResult::ok(fog0::run_radiance_check(assets, val));
    }).desc("Run 76,800-case GPU volumetric radiance & froxel compute regression");

    cmd.on("render-check", [&](const alib0::CommandContext& ctx) {
        const auto assets = std::string(ctx.opt("assets").to_or<std::string_view>("assets/fog"));
        const auto out    = std::string(ctx.opt("out").to_or<std::string_view>("/tmp/fog0_render.tga"));
        const auto w      = ctx.opt("width").to_or<ave0::u32>(1280);
        const auto h      = ctx.opt("height").to_or<ave0::u32>(720);
        const bool val    = ctx.flag("validation");
        return alib0::CommandResult::ok(fog0::run_render_check(assets, out, w, h, val));
    }).desc("Render full offscreen volumetric fog frame on GPU and verify pixels");

    cmd.on("all", [&](const alib0::CommandContext& ctx) {
        const auto assets = std::string(ctx.opt("assets").to_or<std::string_view>("assets/fog"));
        const auto out    = std::string(ctx.opt("out").to_or<std::string_view>("/tmp/fog0_render.tga"));
        const auto w      = ctx.opt("width").to_or<ave0::u32>(1280);
        const auto h      = ctx.opt("height").to_or<ave0::u32>(720);
        const bool val    = ctx.flag("validation");
        const int r1 = fog0::run_radiance_check(assets, val);
        const int r2 = fog0::run_render_check(assets, out, w, h, val);
        return alib0::CommandResult::ok((r1 == 0 && r2 == 0) ? 0 : 1);
    }).desc("Run both radiance-check and render-check");

    if (argc <= 1) {
        std::cout << cmd.help().str() << "\n";
        return 0;
    }

    const auto summary = cmd.from_args(argc, argv);
    if (summary.results.empty()) {
        std::cerr << "Unknown command. Run `fog0 help`.\n";
        return 2;
    }
    return summary.results.back().code;
}

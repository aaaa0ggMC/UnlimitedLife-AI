#include <alib0/command.h>
#include <alib0/data/config.h>
#include <alib0/log.h>
#include <ave0/profile/renderer.h>
#include <ave0/reflect/vertex.h>
#include <ave0/shape/prefab.h>
#include <ave0/window/glfw_window.h>

#include <glm/gtc/matrix_transform.hpp>

#include <chrono>
#include <span>
#include <thread>

namespace {
    struct Config {
        ave0::u32 width;
        ave0::u32 height;
        float degrees_per_second;
        bool validation;
    };

    struct Transform {
        glm::mat4 model;
        glm::mat4 view_projection;
    };

    auto create_pass(ave0::GraphicsPass& pass, ave0::RenderProfile& profile, alib0::Reporter rep) -> bool {
        ave0::GraphicsPassDesc desc {};
        desc.vertex_input = ave0::vertex_layout<ave0::Shape::Vertex>().build();
        desc.push_constants = {{ VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Transform) }};
        if (profile.headless()) {
            const auto& target = profile.offscreen_target();
            desc.color_format = target.color_format();
            desc.depth_format = target.depth_format();
            desc.render_pass = target.render_pass();
        } else {
            desc.color_format = profile.swapchain().format();
            desc.depth_format = profile.depth_image().format();
            desc.render_pass = profile.device().using_dynamic_rendering() ? VK_NULL_HANDLE : profile.render_pass().handle();
        }
        return pass.create(profile.device(),
            alib0::load_entry("build/experimental/shaders/cube.vert.spv", rep).open(),
            alib0::load_entry("build/experimental/shaders/cube.frag.spv", rep).open(), desc, rep);
    }
}

auto main(int argc, const char* argv[]) -> int {
    alib0::LogSystem logs;
    logs.add_mod<alib0::ConsoleTarget>("console");
    alib0::Logger log(logs, "Experimental");
    alib0::Error err;
    alib0::Reporter rep(err);
    const auto fail = [&](std::string_view step) {
        log.error("{}: {}", step, alib0::format_error_summary(err));
        return 1;
    };

    bool headless = false;
    alib0::Command cmd;
    cmd.set_name("experimental");
    cmd.option(alib0::OptionSpec::flag("headless"));
    cmd.set_default([&](const alib0::CommandContext& ctx) {
        headless = ctx.flag("headless");
        return alib0::CommandResult::ok(ctx.remains().empty() ? 0 : 2);
    });
    const auto args = cmd.from_args(argc, argv, true, rep);
    if (!args.ok || args.last_code != 0) {
        log.error("Usage: experimental [--headless]");
        return 2;
    }

    Config cfg {};
    auto config = alib0::load_entry("examples/experimental/config.json", rep).open();
    if (!alib0::load_config(config, cfg, alib0::data::JSON{}, rep)) return fail("Config");

    ave0::Context context;
    ave0::Input input;
    ave0::GlfwWindow window;
    if (!headless) {
        if (!window.create({ .ctx = &context, .title = "AVE0 Experimental - Cube",
                             .width = cfg.width, .height = cfg.height }, rep)) return fail("Window");
        window.bind_input(input);
    }

    ave0::RenderProfile profile;
    auto spec = headless
        ? ave0::WithProfile::offscreen(cfg.width, cfg.height, ave0::Format::R8G8B8A8Srgb, &context, cfg.validation)
        : ave0::WithProfile::windowed(window, &context, cfg.validation);
    spec.instance.app_name = "experimental";
    if (!profile.build(spec, rep)) return fail("RenderProfile");
    ave0::Renderer renderer(profile);

    const auto cube = ave0::Prefab::cube(1.0f);
    const auto bytes = std::span(cube.vertices).size_bytes() + std::span(cube.indices).size_bytes();
    const auto usage = ave0::BufferUsage::Vertex | ave0::BufferUsage::Index | ave0::BufferUsage::TransferDst;
    ave0::ArenaBuffer geometry;
    if (!geometry.create(profile.device(), bytes, usage, ave0::MemoryUsage::GpuOnly, false, rep)) {
        return fail("Geometry");
    }
    const auto vertices = geometry.alloc_and_upload(cube.vertices, profile.upload_context(), 4, rep);
    const auto indices = geometry.alloc_and_upload(cube.indices, profile.upload_context(), 4, rep);
    ave0::GraphicsPass pass;
    if (!create_pass(pass, profile, rep)) return fail("GraphicsPass");

    const auto view = glm::lookAt(glm::vec3(0.0f, 1.35f, 2.7f), glm::vec3(0.0f), glm::vec3(0, 1, 0));
    const auto draw = [&](auto& frame, VkExtent2D size, float seconds) {
        const float angle = glm::radians(35.0f + cfg.degrees_per_second * seconds);
        const auto model = glm::rotate(glm::mat4(1.0f), angle, glm::vec3(0, 1, 0));
        const float aspect = static_cast<float>(size.width) / size.height;
        auto proj = glm::perspectiveRH_ZO(glm::radians(45.0f), aspect, 0.1f, 20.0f);
        proj[1][1] *= -1.0f; // Vulkan 的视口 Y 轴向下。

        frame.bind_pipeline(pass);
        frame.bind_vertex_buffer(vertices);
        frame.bind_index_buffer(indices);
        frame.push_constant(Transform { model, proj * view });
        frame.draw_indexed(static_cast<ave0::u32>(cube.index_count()));
    };

    const glm::vec3 clear(0.012f, 0.018f, 0.035f);
    if (headless) {
        auto& target = profile.offscreen_target();
        if (!renderer.render_offscreen(clear.r, clear.g, clear.b, 1.0f, [&](ave0::OffscreenRecorder& frame) {
            draw(frame, target.extent(), 0.0f);
        }, rep)) return fail("Offscreen render");

        const auto path = "build/experimental/cube.png";
        auto out = alib0::load_entry(path, alib0::Reporter::silent()).open(
            alib0::OpenMode::Write, alib0::IOBackend::Mixed, rep);
        if (!out.is_open() || !target.color_image().save(profile.upload_context(), out, ave0::ImageFileFormat::Png, 90, rep)) {
            return fail("Save PNG");
        }
        log.info("Saved {} ({}x{})", path, cfg.width, cfg.height);
        return 0;
    }

    const auto start = std::chrono::steady_clock::now();
    log.info("Cube: {} vertices, {} indices. Esc to exit.", cube.vertex_count(), cube.index_count());
    int result = 0;
    while (!window.should_close()) {
        window.poll_events();
        if (window.should_close() || input.is_key_just_pressed(ave0::KeyCode::Escape)) break;
        input.end_frame();

        const auto fb = window.framebuffer_size();
        if (fb.empty()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        const auto extent = profile.swapchain().extent();
        if (renderer.swapchain_dirty() || fb.width != extent.width || fb.height != extent.height) {
            const auto format = profile.swapchain().format();
            if (!renderer.recreate_swapchain(fb, rep) ||
                (profile.swapchain().format() != format && !create_pass(pass, profile, rep))) {
                result = fail("Resize");
                break;
            }
        }

        auto frame = renderer.acquire_frame();
        if (!frame) {
            const auto status = renderer.last_acquire_result();
            if (renderer.swapchain_dirty() || status == VK_TIMEOUT || status == VK_NOT_READY) continue;
            log.error("Frame acquisition failed: {}", static_cast<int>(status));
            result = 1;
            break;
        }

        const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
        frame.begin(clear.r, clear.g, clear.b);
        draw(frame, profile.swapchain().extent(), seconds);
        frame.end();
        if (frame.state() == ave0::FrameState::Failed) {
            log.error("Frame failed: {}", static_cast<int>(frame.result()));
            result = 1;
            break;
        }
    }
    renderer.wait_idle();
    return result;
}

#include "app.h"

#include <ave0/reflect/vertex.h>
#include <ave0/shape/prefab.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <span>
#include <thread>

namespace experimental {
namespace {
    struct Transform {
        glm::mat4 model;
        glm::mat4 view_projection;
    };

    struct UiLayout {
        glm::vec2 size;
        glm::vec2 button_offset;
        glm::vec2 button_half_size;
        int selected;
        int hovered;
    };

    auto layout(VkExtent2D extent, Program program, int hovered) -> UiLayout {
        const glm::vec2 size(extent.width, extent.height);
        const float scale = std::min({ 1.0f, size.x / 360.0f, size.y / 400.0f });
        return { size, { 34 * scale, size.y * 0.25f + 48 * scale },
                 { 28 * scale, 20 * scale }, static_cast<int>(program), hovered };
    }

    auto fullscreen_pass() -> ave0::GraphicsPassDesc {
        ave0::GraphicsPassDesc desc {};
        desc.depth_test = false;
        desc.depth_write = false;
        desc.cull_mode = VK_CULL_MODE_NONE;
        return desc;
    }

    const auto view = glm::lookAt(glm::vec3(0.0f, 1.35f, 2.7f), glm::vec3(0.0f), glm::vec3(0, 1, 0));
} // namespace

auto Application::fail(std::string_view step) -> bool {
    m_log.error("{}: {}", step, alib0::format_error_summary(m_err));
    return false;
}

auto Application::setup() -> bool {
    if (!m_cfg.headless) {
        if (!m_window.create({ .ctx = &m_context, .title = "AVE0 Experimental - Offscreen",
                               .width = m_cfg.width, .height = m_cfg.height }, m_err)) return fail("Window");
        m_window.bind_input(m_input);
        m_window.on<ave0::WindowResizeEvent>([this](const auto& ev) {
            m_window_size = { ev.width, ev.height };
        });
    }

    auto spec = m_cfg.headless
        ? ave0::WithProfile::offscreen(m_cfg.width, m_cfg.height, ave0::Format::R8G8B8A8Srgb, &m_context, m_cfg.validation)
        : ave0::WithProfile::windowed(m_window, &m_context, m_cfg.validation);
    spec.instance.app_name = "experimental";
    if (!m_profile.build(spec, m_err)) return fail("RenderProfile");
    m_renderer = ave0::Renderer(m_profile);

    if (!m_sampler.create(m_profile.device(), {}, m_err)) return fail("Sampler");
    const auto size = m_cfg.headless ? m_profile.offscreen_target().extent() : m_profile.swapchain().extent();
    return setup_geometry() && create_ui_pass() && setup_targets(size) && create_scene_passes();
}

auto Application::setup_geometry() -> bool {
    const auto cube = ave0::Prefab::cube(1.0f);
    const auto bytes = std::span(cube.vertices).size_bytes() + std::span(cube.indices).size_bytes();
    const auto usage = ave0::BufferUsage::Vertex | ave0::BufferUsage::Index | ave0::BufferUsage::TransferDst;
    if (!m_geometry.create(m_profile.device(), bytes, usage, ave0::MemoryUsage::GpuOnly, false, m_err)) {
        return fail("Geometry");
    }
    m_vertices = m_geometry.alloc_and_upload(cube.vertices, m_profile.upload_context(), 4, m_err);
    m_indices = m_geometry.alloc_and_upload(cube.indices, m_profile.upload_context(), 4, m_err);
    m_index_count = static_cast<ave0::u32>(cube.index_count());
    if (!m_cfg.headless) {
        m_log.info("Click an icon or press Tab to switch Cube / Waves. Esc to exit.");
    }
    return true;
}

auto Application::setup_targets(VkExtent2D size) -> bool {
    // 每个在途帧独占颜色和深度附件。交换链重建已等待设备空闲。
    const auto count = m_cfg.headless ? 1u : m_profile.sync().frame_count();
    const ave0::OffscreenTargetCreateInfo info {
        .width = std::max(1u, size.width / 2), .height = std::max(1u, size.height / 2),
        .color_format = ave0::Format::R8G8B8A8Srgb, .enable_depth = true
    };
    if (!m_pool.create(m_profile.device(), {
            .max_sets = count, .pool_sizes = {{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count }}
        }, m_err)) return fail("UI descriptor pool");

    m_slots.resize(count);
    for (auto& slot : m_slots) {
        if (!slot.target.create(m_profile.device(), info, m_err)) return fail("Scene target");
        slot.texture = m_pool.allocate(m_ui_pass.descriptor_set_layout(), m_err);
        if (!slot.texture) return fail("Scene texture");
        slot.texture.updater().image(0, m_sampler, slot.target.color_image()).commit();
    }
    return true;
}

auto Application::create_scene_passes() -> bool {
    const auto& target = m_slots.front().target;
    ave0::GraphicsPassDesc desc {};
    desc.color_format = target.color_format();
    desc.depth_format = target.depth_format();
    desc.render_pass = target.render_pass();
    desc.vertex_input = ave0::vertex_layout<ave0::Shape::Vertex>().build();
    desc.push_constants = {{ VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Transform) }};
    if (!m_cube_pass.create(m_profile.device(),
            alib0::load_entry("build/experimental/shaders/cube.vert.spv", m_err).open(),
            alib0::load_entry("build/experimental/shaders/cube.frag.spv", m_err).open(), desc, m_err)) {
        return fail("Cube pass");
    }

    auto waves = fullscreen_pass();
    waves.color_format = target.color_format();
    waves.depth_format = target.depth_format();
    waves.render_pass = target.render_pass();
    waves.push_constants = {{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float) }};
    if (!m_waves_pass.create(m_profile.device(),
            alib0::load_entry("build/experimental/shaders/fullscreen.vert.spv", m_err).open(),
            alib0::load_entry("build/experimental/shaders/waves.frag.spv", m_err).open(), waves, m_err)) {
        return fail("Waves pass");
    }
    return true;
}

auto Application::create_ui_pass() -> bool {
    auto desc = fullscreen_pass();
    desc.bindings = { ave0::DescriptorBinding::combined_image_sampler(0) };
    desc.push_constants = {{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(UiLayout) }};
    if (m_profile.headless()) {
        const auto& target = m_profile.offscreen_target();
        desc.color_format = target.color_format();
        desc.depth_format = target.depth_format();
        desc.render_pass = target.render_pass();
    } else {
        desc.color_format = m_profile.swapchain().format();
        desc.depth_format = m_profile.depth_image().format();
        desc.render_pass = m_profile.device().using_dynamic_rendering() ? VK_NULL_HANDLE : m_profile.render_pass().handle();
    }
    if (!m_ui_pass.create(m_profile.device(),
            alib0::load_entry("build/experimental/shaders/fullscreen.vert.spv", m_err).open(),
            alib0::load_entry("build/experimental/shaders/ui.frag.spv", m_err).open(), desc, m_err)) {
        return fail("UI pass");
    }
    return true;
}

auto Application::draw_cube(ave0::OffscreenRecorder& frame, float seconds) const -> void {
    const auto size = frame.target().extent();
    const float angle = glm::radians(35.0f + m_cfg.degrees_per_second * seconds);
    const auto model = glm::rotate(glm::mat4(1.0f), angle, glm::vec3(0, 1, 0));
    const float aspect = static_cast<float>(size.width) / size.height;
    auto proj = glm::perspectiveRH_ZO(glm::radians(45.0f), aspect, 0.1f, 20.0f);
    proj[1][1] *= -1.0f; // Vulkan 的视口 Y 轴向下。

    frame.bind_pipeline(m_cube_pass);
    frame.bind_vertex_buffer(m_vertices);
    frame.bind_index_buffer(m_indices);
    frame.push_constant(Transform { model, proj * view });
    frame.draw_indexed(m_index_count);
}

auto Application::record_scene(VkCommandBuffer cmd, SceneSlot& slot, float seconds) const -> void {
    slot.target.begin(cmd, 0.012f, 0.018f, 0.035f);
    ave0::OffscreenRecorder frame(cmd, slot.target);
    switch (m_program) {
    case Program::Cube:
        draw_cube(frame, seconds);
        break;
    case Program::Waves:
        frame.bind_pipeline(m_waves_pass);
        frame.push_constant(seconds);
        frame.draw(3);
        break;
    }
    slot.target.end(cmd);
    // Dynamic Rendering 在 end 中已同步；Legacy 的最终布局转换还需要向采样阶段发布写入。
    if (slot.target.render_pass() != VK_NULL_HANDLE) {
        ave0::UploadContext::cmd_memory_barrier(cmd,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    }
}

auto Application::draw_ui(auto& frame, const SceneSlot& slot, VkExtent2D size) const -> void {
    frame.bind_pipeline(m_ui_pass);
    frame.bind_descriptor_set(0, slot.texture.handle());
    frame.push_constant(layout(size, m_program, m_hovered));
    frame.draw(3);
}

auto Application::run() -> int {
    if (m_cfg.headless) return render_offscreen() ? 0 : 1;

    const bool ok = run_windowed();
    m_renderer.wait_idle();
    return ok ? 0 : 1;
}

auto Application::render_offscreen() -> bool {
    auto& slot = m_slots.front();
    auto& target = m_profile.offscreen_target();
    if (!m_profile.upload_context().submit_immediate([&](VkCommandBuffer cmd) {
        record_scene(cmd, slot, 0.0f);
        target.begin(cmd);
        ave0::OffscreenRecorder frame(cmd, target);
        draw_ui(frame, slot, target.extent());
        target.end(cmd);
    }, m_err)) return fail("Offscreen render");

    const auto path = m_program == Program::Cube ? "build/experimental/cube.png" : "build/experimental/waves.png";
    auto out = alib0::load_entry(path, m_err).open(alib0::OpenMode::Write, alib0::native::Sync{}, m_err);
    if (!out.is_open() || !target.color_image().save(m_profile.upload_context(), out, ave0::ImageFileFormat::Png, 90, m_err)) {
        return fail("Save PNG");
    }
    m_log.info("Saved {} ({}x{})", path, m_cfg.width, m_cfg.height);
    return true;
}

auto Application::handle_input() -> void {
    const auto previous = m_program;
    if (m_input.is_key_just_pressed(ave0::KeyCode::Tab)) {
        m_program = m_program == Program::Cube ? Program::Waves : Program::Cube;
    }
    m_hovered = -1;
    if (!m_window_size.empty()) {
        const auto ui = layout(m_profile.swapchain().extent(), m_program, m_hovered);
        const auto mouse = m_input.mouse_pos();
        const glm::vec2 pos = (glm::vec2(mouse.x, mouse.y) /
            glm::vec2(m_window_size.width, m_window_size.height) - 0.5f) * ui.size;
        const auto d = glm::abs(glm::abs(pos.x) - ui.button_offset.x);
        if (d <= ui.button_half_size.x && glm::abs(pos.y - ui.button_offset.y) <= ui.button_half_size.y) {
            m_hovered = pos.x < 0 ? 0 : 1;
            if (m_input.is_mouse_just_pressed(ave0::MouseButton::Left)) {
                m_program = static_cast<Program>(m_hovered);
            }
        }
    }
    if (m_program != previous) m_log.info("Program: {}", m_program == Program::Cube ? "Cube" : "Waves");
    m_input.end_frame();
}

auto Application::run_windowed() -> bool {
    const auto start = std::chrono::steady_clock::now();
    while (!m_window.should_close()) {
        m_window.poll_events();
        if (m_window.should_close() || m_input.is_key_just_pressed(ave0::KeyCode::Escape)) break;

        const auto fb = m_window.framebuffer_size();
        if (fb.empty()) {
            m_input.end_frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        const auto extent = m_profile.swapchain().extent();
        if (m_renderer.swapchain_dirty() || fb.width != extent.width || fb.height != extent.height) {
            const auto format = m_profile.swapchain().format();
            if (!m_renderer.recreate_swapchain(fb, m_err)) return fail("Resize");
            if (m_profile.swapchain().format() != format && !create_ui_pass()) return false;
            if (!setup_targets(m_profile.swapchain().extent())) return false;
        }
        handle_input();

        auto frame = m_renderer.acquire_frame();
        if (!frame) {
            const auto status = m_renderer.last_acquire_result();
            if (m_renderer.swapchain_dirty() || status == VK_TIMEOUT || status == VK_NOT_READY) continue;
            m_log.error("Frame acquisition failed: {}", static_cast<int>(status));
            return false;
        }

        const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
        auto& slot = m_slots[frame.frame_slot()];
        frame.begin(0, 0, 0, 1, [&](VkCommandBuffer cmd) { record_scene(cmd, slot, seconds); });
        draw_ui(frame, slot, m_profile.swapchain().extent());
        frame.end();
        if (frame.state() == ave0::FrameState::Failed) {
            m_log.error("Frame failed: {}", static_cast<int>(frame.result()));
            return false;
        }
    }
    return true;
}

} // namespace experimental

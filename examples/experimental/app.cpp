#include "app.h"

#include <ave0/reflect/vertex.h>
#include <ave0/shape/prefab.h>

#include <glm/gtc/matrix_transform.hpp>

#include <chrono>
#include <span>
#include <thread>

namespace experimental {
namespace {
    struct Transform {
        glm::mat4 model;
        glm::mat4 view_projection;
    };

    const glm::vec3 clear(0.012f, 0.018f, 0.035f);
    const auto view = glm::lookAt(glm::vec3(0.0f, 1.35f, 2.7f), glm::vec3(0.0f), glm::vec3(0, 1, 0));
} // namespace

auto Application::fail(std::string_view step) -> bool {
    m_log.error("{}: {}", step, alib0::format_error_summary(m_err));
    return false;
}

auto Application::setup() -> bool {
    if (!m_cfg.headless) {
        if (!m_window.create({ .ctx = &m_context, .title = "AVE0 Experimental - Cube",
                               .width = m_cfg.width, .height = m_cfg.height }, m_err)) return fail("Window");
        m_window.bind_input(m_input);
    }

    auto spec = m_cfg.headless
        ? ave0::WithProfile::offscreen(m_cfg.width, m_cfg.height, ave0::Format::R8G8B8A8Srgb, &m_context, m_cfg.validation)
        : ave0::WithProfile::windowed(m_window, &m_context, m_cfg.validation);
    spec.instance.app_name = "experimental";
    if (!m_profile.build(spec, m_err)) return fail("RenderProfile");
    m_renderer = ave0::Renderer(m_profile);

    return setup_geometry() && create_pass();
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
        m_log.info("Cube: {} vertices, {} indices. Esc to exit.", cube.vertex_count(), m_index_count);
    }
    return true;
}

auto Application::create_pass() -> bool {
    ave0::GraphicsPassDesc desc {};
    desc.vertex_input = ave0::vertex_layout<ave0::Shape::Vertex>().build();
    desc.push_constants = {{ VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Transform) }};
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
    if (!m_pass.create(m_profile.device(),
            alib0::load_entry("build/experimental/shaders/cube.vert.spv", m_err).open(),
            alib0::load_entry("build/experimental/shaders/cube.frag.spv", m_err).open(), desc, m_err)) {
        return fail("GraphicsPass");
    }
    return true;
}

auto Application::draw(auto& frame, VkExtent2D size, float seconds) const -> void {
    const float angle = glm::radians(35.0f + m_cfg.degrees_per_second * seconds);
    const auto model = glm::rotate(glm::mat4(1.0f), angle, glm::vec3(0, 1, 0));
    const float aspect = static_cast<float>(size.width) / size.height;
    auto proj = glm::perspectiveRH_ZO(glm::radians(45.0f), aspect, 0.1f, 20.0f);
    proj[1][1] *= -1.0f; // Vulkan 的视口 Y 轴向下。

    frame.bind_pipeline(m_pass);
    frame.bind_vertex_buffer(m_vertices);
    frame.bind_index_buffer(m_indices);
    frame.push_constant(Transform { model, proj * view });
    frame.draw_indexed(m_index_count);
}

auto Application::run() -> int {
    if (m_cfg.headless) return render_offscreen() ? 0 : 1;

    const bool ok = run_windowed();
    m_renderer.wait_idle();
    return ok ? 0 : 1;
}

auto Application::render_offscreen() -> bool {
    auto& target = m_profile.offscreen_target();
    if (!m_renderer.render_offscreen(clear.r, clear.g, clear.b, 1.0f, [&](ave0::OffscreenRecorder& frame) {
        draw(frame, target.extent(), 0.0f);
    }, m_err)) return fail("Offscreen render");

    const auto path = "build/experimental/cube.png";
    auto out = alib0::load_entry(path, m_err).open(alib0::OpenMode::Write, alib0::native::Sync{}, m_err);
    if (!out.is_open() || !target.color_image().save(m_profile.upload_context(), out, ave0::ImageFileFormat::Png, 90, m_err)) {
        return fail("Save PNG");
    }
    m_log.info("Saved {} ({}x{})", path, m_cfg.width, m_cfg.height);
    return true;
}

auto Application::run_windowed() -> bool {
    const auto start = std::chrono::steady_clock::now();
    while (!m_window.should_close()) {
        m_window.poll_events();
        if (m_window.should_close() || m_input.is_key_just_pressed(ave0::KeyCode::Escape)) break;
        m_input.end_frame();

        const auto fb = m_window.framebuffer_size();
        if (fb.empty()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        const auto extent = m_profile.swapchain().extent();
        if (m_renderer.swapchain_dirty() || fb.width != extent.width || fb.height != extent.height) {
            const auto format = m_profile.swapchain().format();
            if (!m_renderer.recreate_swapchain(fb, m_err)) return fail("Resize");
            if (m_profile.swapchain().format() != format && !create_pass()) return false;
        }

        auto frame = m_renderer.acquire_frame();
        if (!frame) {
            const auto status = m_renderer.last_acquire_result();
            if (m_renderer.swapchain_dirty() || status == VK_TIMEOUT || status == VK_NOT_READY) continue;
            m_log.error("Frame acquisition failed: {}", static_cast<int>(status));
            return false;
        }

        const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
        frame.begin(clear.r, clear.g, clear.b);
        draw(frame, m_profile.swapchain().extent(), seconds);
        frame.end();
        if (frame.state() == ave0::FrameState::Failed) {
            m_log.error("Frame failed: {}", static_cast<int>(frame.result()));
            return false;
        }
    }
    return true;
}

} // namespace experimental

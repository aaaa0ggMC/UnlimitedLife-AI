#include "app.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>

namespace age0_window {

namespace {

    std::string find_system_font() {
        static constexpr const char* kCandidates[] = {
            "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/noto/NotoSans-Regular.ttf",
            "/usr/share/fonts/TTF/DejaVuSans.ttf"
        };
        for (const char* p : kCandidates) {
            if (std::filesystem::exists(p)) return p;
        }
        return {};
    }

} // namespace

Application::Application(AppConfig cfg, alib0::Logger& log) noexcept
    : m_cfg(std::move(cfg))
    , m_log(log) {}

bool Application::setup() {
    if (!m_ctx.create(age0::ContextCreateInfo {
            .app_name = "AGE0 Stanford Dragon Showcase",
            .enable_validation = m_cfg.validation,
            .headless = m_cfg.headless
        }, m_err)) {
        m_log.error("Failed to create age0::Context");
        return false;
    }

    if (!m_surface.create(m_ctx, age0::RenderSurfaceCreateInfo {
            .title = "AGE0 — Stanford Dragon (Drag/WASD: Orbit, Scroll: Zoom, Space: Pause, B: Text Backend, ESC: Quit)",
            .width = 1280,
            .height = 720,
            .style = age0::WindowStyle::Resizable,
            .present_mode = age0::PresentMode::VSync,
            .enable_depth = true,
            .headless = m_cfg.headless
        }, m_err)) {
        m_log.error("Failed to create age0::RenderSurface");
        return false;
    }

    if (!m_target.bind(m_surface, m_err)) {
        m_log.error("Failed to bind RenderTarget to RenderSurface");
        return false;
    }

    if (!m_scene.create(m_ctx, age0::SceneCreateInfo { .name = "DragonScene" }, m_err)) {
        m_log.error("Failed to create age0::Scene");
        return false;
    }

    // 1. 创建并绑定 3D 透视相机（ECS 复合对象）与默认 PBR 光照模式
    m_camera.emplace(m_scene, "MainCamera");
    m_camera->projector() = age0::Projector::classic(16.0f / 9.0f, 45.0f, 0.05f, 100.0f);
    m_camera->transform().set_position({ 0.0f, 0.4f, m_cam_dist }).look_at({ 0.0f, 0.0f, 0.0f });
    if (!m_target.bind_camera(*m_camera, true, m_err)) {
        m_log.error("Failed to bind Camera to RenderTarget");
        return false;
    }
    m_target.set_lighting_mode(age0::LightingMode::Pbr);

    // 挂载场景光源：主方向光 + 两盏环绕彩色点光源（ECS 组件）
    auto sun = m_scene.create_entity();
    (void)m_scene.add<age0::Tag>(sun, age0::Tag { .name = "SunLight" });
    (void)m_scene.add<age0::DirectionalLight>(sun, age0::DirectionalLight {
        .direction = { 0.55f, 0.80f, 0.45f },
        .color     = age0::Color::from_rgba8(255, 245, 228),
        .intensity = 2.4f,
        .ambient   = age0::Color::from_rgba8(30, 42, 60)
    });

    m_point_light_a = m_scene.create_entity();
    (void)m_scene.add<age0::Transform>(m_point_light_a)->set_position({ 2.4f, 1.0f, 1.8f });
    (void)m_scene.add<age0::PointLight>(m_point_light_a, age0::PointLight {
        .color     = age0::Color::from_rgba8(255, 140, 80),
        .intensity = 10.0f,
        .range     = 10.0f
    });

    m_point_light_b = m_scene.create_entity();
    (void)m_scene.add<age0::Transform>(m_point_light_b)->set_position({ -2.4f, 0.6f, 1.6f });
    (void)m_scene.add<age0::PointLight>(m_point_light_b, age0::PointLight {
        .color     = age0::Color::from_rgba8(80, 185, 255),
        .intensity = 10.0f,
        .range     = 10.0f
    });

    // 2. 加载斯坦福龙（或回退内置球体），通过包围盒自动居中并归一化到 2.4 单位尺寸
    alib0::Clock load_clock;
    std::string loaded_label = "Procedural Sphere";
    bool loaded_ok = false;
    if (!m_cfg.model.empty() && std::filesystem::exists(m_cfg.model)) {
        loaded_ok = m_model.load(m_ctx, alib0::load_entry(m_cfg.model, m_err), m_err);
        if (loaded_ok) {
            loaded_label = std::filesystem::path(m_cfg.model).filename().string();
        }
    }
    if (!loaded_ok) {
        loaded_ok = m_model.create_from_mesh(m_ctx, age0::MeshData::sphere(1.0f, 32, 48, "FallbackSphere"), {}, m_err);
    }

    age0::u32 tri_count = 0;
    if (loaded_ok) {
        m_model_root = m_scene.create_entity();
        (void)m_scene.add<age0::Tag>(m_model_root, age0::Tag { .name = "ModelPivot" });
        (void)m_scene.add<age0::Transform>(m_model_root);

        const auto spawned = m_model.instantiate(m_scene, m_model_root, m_err);
        if (!m_model.meshes().empty()) {
            const auto minfo = m_ctx.mesh_info(m_model.meshes()[0]);
            if (minfo.valid) {
                tri_count = minfo.index_count / 3;
                const age0::vec3 center = (minfo.aabb_min + minfo.aabb_max) * 0.5f;
                const age0::vec3 extent = minfo.aabb_max - minfo.aabb_min;
                const float max_dim = std::max({ extent.x, extent.y, extent.z, 1e-4f });
                const float norm_scale = 2.4f / max_dim;
                for (auto e : spawned) {
                    if (auto* tf = m_scene.get_raw<age0::Transform>(e)) {
                        tf->set_scale(age0::vec3(norm_scale));
                        tf->set_position(-center * norm_scale);
                    }
                }
            }
        }
        m_scene.update_hierarchy();
    }

    const auto stats = m_ctx.staging_stats();
    m_log.info("AGE0 initialized | device='{}' | dynamic_rendering={} | model='{}' ({} tris, {:.1f} ms) | staging={} slots ({} KiB, {} grows)",
        m_ctx.device_name().empty() ? "<headless>" : m_ctx.device_name(),
        m_ctx.using_dynamic_rendering(),
        loaded_label,
        tri_count,
        load_clock.get_offset(),
        stats.active_thread_slots,
        stats.total_staging_bytes / 1024,
        stats.auto_grows
    );

    setup_input_bindings();

    // 3. 加载系统字体并挂载文字叠层（自动探测 #embed 着色器 + 自动合批）
    if (const auto font_path = find_system_font(); !font_path.empty()) {
        if (m_ctx.add_font("default", alib0::load_entry(font_path, m_err), m_err)) {
            m_backends = m_ctx.available_text_backends();
            for (age0::usize i = 0; i < m_backends.size(); ++i) {
                if (m_backends[i] == m_ctx.text_backend()) {
                    m_backend_idx = i;
                    break;
                }
            }

            (void)m_title_text.create(
                m_ctx,
                std::format("AGE0 — {} ({} tris)", loaded_label, tri_count),
                age0::TextStyle { .font_size = 34.0f, .color = age0::Color::white() },
                m_err
            );
            m_title_text.set_position({ 32.0f, 48.0f, 0.0f });

            (void)m_hint_text.create(
                m_ctx,
                std::format("Light: {} [L] | Text: {} [B] | Drag/WASD: Orbit  Scroll: Zoom  [Space] Pause  [ESC] Quit",
                    age0::lighting_mode_name(m_target.lighting_mode()),
                    age0::text_backend_name(m_ctx.text_backend())),
                age0::TextStyle { .font_size = 18.0f, .color = age0::Color::from_rgba8(205, 222, 240) },
                m_err
            );
            m_hint_text.set_position({ 32.0f, 88.0f, 0.0f });

            m_scene.add_render_system([this](age0::Scene&, age0::RenderTarget& rt) {
                if (m_title_text.valid()) rt.draw(m_title_text);
                if (m_hint_text.valid())  rt.draw(m_hint_text);
            }, 10, "HudTextOverlay");
        }
    }

    m_surface.on<age0::EventFramebufferResizing>([this](age0::EventFramebufferResizing& ev) -> bool {
        m_log.info("[Listener] Framebuffer resizing -> {}x{}", ev.width, ev.height);
        return true;
    });

    m_frame_clock.reset();
    return true;
}

void Application::setup_input_bindings() {
    auto& in = m_surface.input();
    in.bind_action("toggle_pause", age0::Key::Space);

    in.bind_axis("orbit_x", age0::Key::A, age0::Key::D, 1.5f);
    in.add_axis_source("orbit_x", age0::Input::AxisSource::mouse_x(0.008f, age0::MouseButton::Left));
    in.add_axis_source("orbit_x", age0::Input::AxisSource::touch_x(0.008f));

    in.bind_axis("orbit_y", age0::Key::S, age0::Key::W, 1.2f);
    in.add_axis_source("orbit_y", age0::Input::AxisSource::mouse_y(0.008f, age0::MouseButton::Left));
    in.add_axis_source("orbit_y", age0::Input::AxisSource::touch_y(0.008f));

    in.bind_axis("zoom", age0::Input::AxisSource::scroll_y(-0.25f));
    in.add_axis_source("zoom", age0::Input::AxisSource::touch_pinch(-0.01f));
}

void Application::handle_events() {
    m_surface.poll_events();

    while (auto ev = m_surface.poll_event()) {
        if (ev->is<age0::EventClosed>()) {
            m_surface.close();
        } else if (const auto* k = ev->get_if<age0::EventKey>()) {
            if (k->pressed && !k->repeat) {
                if (k->key == age0::Key::Escape) {
                    m_surface.close();
                } else if (k->key == age0::Key::V) {
                    const auto next = (m_surface.present_mode() == age0::PresentMode::VSync)
                        ? age0::PresentMode::Mailbox
                        : age0::PresentMode::VSync;
                    m_surface.set_present_mode(next);
                    m_log.info("[Event] Switched PresentMode -> {}",
                        next == age0::PresentMode::VSync ? "VSync" : "Mailbox");
                } else if (k->key == age0::Key::L) {
                    const auto next = static_cast<age0::LightingMode>((static_cast<age0::u8>(m_target.lighting_mode()) + 1) % 3);
                    m_target.set_lighting_mode(next);
                    m_log.info("[Event] Switched LightingMode -> {}", age0::lighting_mode_name(next));
                    if (m_hint_text.valid()) {
                        m_hint_text.set_string(std::format(
                            "Light: {} [L] | Text: {} [B] | Drag/WASD: Orbit  Scroll: Zoom  [Space] Pause  [ESC] Quit",
                            age0::lighting_mode_name(m_target.lighting_mode()),
                            age0::text_backend_name(m_ctx.text_backend())
                        ));
                    }
                } else if (k->key == age0::Key::B && !m_backends.empty()) {
                    m_backend_idx = (m_backend_idx + 1) % m_backends.size();
                    const auto next = m_backends[m_backend_idx];
                    if (m_ctx.set_text_backend(next, m_err)) {
                        m_log.info("[Event] Switched TextBackend -> {}", age0::text_backend_name(next));
                        if (m_hint_text.valid()) {
                            m_hint_text.set_string(std::format(
                                "Light: {} [L] | Text: {} [B] | Drag/WASD: Orbit  Scroll: Zoom  [Space] Pause  [ESC] Quit",
                                age0::lighting_mode_name(m_target.lighting_mode()),
                                age0::text_backend_name(next)
                            ));
                        }
                    }
                }
            }
        }
    }
}

void Application::update(float dt) {
    const auto& in = m_surface.input();
    if (in.is_action_just_pressed("toggle_pause")) {
        m_paused = !m_paused;
    }

    if (!m_paused) {
        m_yaw += dt * 0.55f;
        m_light_angle += dt * 1.1f;
    }
    if (m_point_light_a.is_valid()) {
        if (auto* tf = m_scene.get_raw<age0::Transform>(m_point_light_a)) {
            tf->set_position({ 2.6f * std::cos(m_light_angle), 0.9f, 2.6f * std::sin(m_light_angle) });
        }
    }
    if (m_point_light_b.is_valid()) {
        if (auto* tf = m_scene.get_raw<age0::Transform>(m_point_light_b)) {
            tf->set_position({ -2.6f * std::cos(m_light_angle * 0.8f), -0.4f, 2.6f * std::sin(m_light_angle * 0.8f) });
        }
    }
    m_yaw   += in.axis_value("orbit_x") * (in.is_mouse_down(age0::MouseButton::Left) ? 1.0f : dt);
    m_pitch  = std::clamp(m_pitch + in.axis_value("orbit_y") * (in.is_mouse_down(age0::MouseButton::Left) ? 1.0f : dt), -1.2f, 1.2f);
    m_cam_dist = std::clamp(m_cam_dist + in.axis_value("zoom"), 1.2f, 12.0f);

    if (m_model_root.is_valid()) {
        if (auto* tf = m_scene.get_raw<age0::Transform>(m_model_root)) {
            const age0::quat rot_y = glm::angleAxis(m_yaw, age0::vec3(0.0f, 1.0f, 0.0f));
            const age0::quat rot_x = glm::angleAxis(m_pitch, age0::vec3(1.0f, 0.0f, 0.0f));
            tf->set_rotation(rot_x * rot_y);
        }
    }

    if (m_camera && m_camera->valid()) {
        m_camera->transform().set_position({ 0.0f, 0.25f, m_cam_dist }).look_at({ 0.0f, 0.0f, 0.0f });
    }

    m_scene.update(dt);
}

void Application::render() {
    const age0::Color clear_color = age0::Color::from_rgba8(20, 26, 36);
    if (m_target.begin_frame(clear_color, m_err)) {
        m_target.draw(m_scene);
        (void)m_target.end_frame(m_err);
    }
}

int Application::run() {
    while (m_surface.is_open()) {
        const float dt = static_cast<float>(m_frame_clock.get_offset() * 0.001);
        m_frame_clock.clear_offset();

        handle_events();
        update(dt);
        render();

        ++m_frame_count;
        if (m_cfg.max_frames > 0 && m_frame_count >= m_cfg.max_frames) {
            m_surface.close();
        }
    }

    m_log.info("AGE0 clean exit after {} frames", m_frame_count);
    return 0;
}

} // namespace age0_window

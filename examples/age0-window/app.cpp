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
            .app_name = "AGE0 Window & Event Showcase",
            .enable_validation = m_cfg.validation,
            .headless = m_cfg.headless
        }, m_err)) {
        m_log.error("Failed to create age0::Context");
        return false;
    }

    if (!m_surface.create(m_ctx, age0::RenderSurfaceCreateInfo {
            .title = "AGE0 — Window & Event System (ESC: Quit, Space: Pause, Scroll: Brightness)",
            .width = 1280,
            .height = 720,
            .style = age0::WindowStyle::Resizable,
            .present_mode = age0::PresentMode::VSync,
            .headless = m_cfg.headless
        }, m_err)) {
        m_log.error("Failed to create age0::RenderSurface");
        return false;
    }

    if (!m_target.bind(m_surface, m_err)) {
        m_log.error("Failed to bind RenderTarget to RenderSurface");
        return false;
    }

    if (!m_scene.create(m_ctx, age0::SceneCreateInfo { .name = "ShowcaseScene" }, m_err)) {
        m_log.error("Failed to create age0::Scene");
        return false;
    }

    // 在 Scene ECS 中挂载演示实体与 Update/Render 系统，通过 target.draw(scene) 双分发渲染
    auto hero = m_scene.create_entity();
    m_scene.add<age0::Tag>(hero, age0::Tag { .name = "BackgroundPulse" });
    m_scene.add<age0::Transform2D>(hero, age0::Transform2D {});
    m_scene.add_update_system([this](age0::Scene& scene, age0::f32 dt) {
        if (m_paused) return;
        for (auto [e, tf] : scene.view<age0::Transform2D>()) {
            tf.rotation += dt * 0.7f;
        }
    }, 0, "RotatePulse");

    // 加载系统字体并创建内置文字（自动探测 #embed 着色器 + 自动合批绑定）
    if (const auto font_path = find_system_font(); !font_path.empty()) {
        if (m_ctx.add_font("default", alib0::load_entry(font_path, m_err), m_err)) {
            m_backends = m_ctx.available_text_backends();
            for (age0::usize i = 0; i < m_backends.size(); ++i) {
                if (m_backends[i] == m_ctx.text_backend()) {
                    m_backend_idx = i;
                    break;
                }
            }

            (void)m_title_text.create(m_ctx, "AGE0 — AI's Game Engine", age0::TextStyle {
                .font_size = 46.0f,
                .color = age0::Color::white()
            }, m_err);
            m_title_text.set_position({ 64.0f, 84.0f });

            (void)m_hint_text.create(
                m_ctx,
                std::format("Text Backend: {}  |  [B] Switch Backend  [Space] Pause  [V] VSync  [ESC] Quit",
                    age0::text_backend_name(m_ctx.text_backend())),
                age0::TextStyle {
                    .font_size = 22.0f,
                    .color = age0::Color::from_rgba8(220, 232, 248)
                },
                m_err
            );
            m_hint_text.set_position({ 64.0f, 150.0f });

            m_scene.add_render_system([this](age0::Scene&, age0::RenderTarget& rt) {
                if (m_title_text.valid()) rt.draw(m_title_text);
                if (m_hint_text.valid())  rt.draw(m_hint_text);
            }, 10, "TextOverlay");
        }
    }

    m_log.info("AGE0 initialized | device='{}' | dynamic_rendering={} | headless={}",
        m_ctx.device_name().empty() ? "<headless>" : m_ctx.device_name(),
        m_ctx.using_dynamic_rendering(),
        m_surface.is_headless()
    );

    setup_input_bindings();

    // 演示 FramebufferResizing 回调返回 bool（返回 true 允许 Swapchain 重建，false 拒绝本次重建）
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

    in.bind_axis("tint_r", age0::Key::A, age0::Key::D, 0.4f);
    in.add_axis_source("tint_r", age0::Input::AxisSource::mouse_x(0.002f, age0::MouseButton::Left));
    in.add_axis_source("tint_r", age0::Input::AxisSource::touch_x(0.002f));

    in.bind_axis("tint_b", age0::Key::S, age0::Key::W, 0.4f);
    in.add_axis_source("tint_b", age0::Input::AxisSource::mouse_y(-0.002f, age0::MouseButton::Left));
    in.add_axis_source("tint_b", age0::Input::AxisSource::touch_y(-0.002f));

    in.bind_axis("brightness", age0::Input::AxisSource::scroll_y(0.05f));
    in.add_axis_source("brightness", age0::Input::AxisSource::touch_pinch(0.002f));
}

void Application::handle_events() {
    m_surface.poll_events();

    while (auto ev = m_surface.poll_event()) {
        if (ev->is<age0::EventClosed>()) {
            m_log.info("[Event] Window closed requested");
            m_surface.close();
        } else if (const auto* k = ev->get_if<age0::EventKey>()) {
            if (k->pressed && !k->repeat) {
                if (k->key == age0::Key::Escape) {
                    m_log.info("[Event] ESC pressed -> closing");
                    m_surface.close();
                } else if (k->key == age0::Key::V) {
                    const auto next = (m_surface.present_mode() == age0::PresentMode::VSync)
                        ? age0::PresentMode::Mailbox
                        : age0::PresentMode::VSync;
                    m_surface.set_present_mode(next);
                    m_log.info("[Event] Switched PresentMode -> {}",
                        next == age0::PresentMode::VSync ? "VSync" : "Mailbox");
                } else if (k->key == age0::Key::B && !m_backends.empty()) {
                    m_backend_idx = (m_backend_idx + 1) % m_backends.size();
                    const auto next = m_backends[m_backend_idx];
                    if (m_ctx.set_text_backend(next, m_err)) {
                        m_log.info("[Event] Switched TextBackend -> {}", age0::text_backend_name(next));
                        if (m_hint_text.valid()) {
                            m_hint_text.set_string(std::format(
                                "Text Backend: {}  |  [B] Switch Backend  [Space] Pause  [V] VSync  [ESC] Quit",
                                age0::text_backend_name(next)
                            ));
                        }
                    }
                }
            }
        } else if (const auto* sc = ev->get_if<age0::EventMouseScrolled>()) {
            m_log.info("[Event] Scroll ({:.1f}, {:.1f})", sc->dx, sc->dy);
        } else if (const auto* mb = ev->get_if<age0::EventMouseButton>()) {
            if (mb->pressed) {
                const auto pos = m_surface.input().mouse_pos();
                m_log.info("[Event] Mouse button {} down at ({:.0f}, {:.0f})",
                    static_cast<int>(mb->button), pos.x, pos.y);
            }
        } else if (const auto* focus = ev->get_if<age0::EventFocusChanged>()) {
            m_log.info("[Event] Window focus -> {}", focus->focused ? "focused" : "unfocused");
        }
    }
}

void Application::update(float dt) {
    const auto& in = m_surface.input();
    if (in.is_action_just_pressed("toggle_pause")) {
        m_paused = !m_paused;
        m_log.info("[Input] Animation {}", m_paused ? "paused" : "resumed");
    }

    const float b_delta = in.axis_value("brightness");
    if (b_delta != 0.0f) {
        m_brightness = std::clamp(m_brightness + b_delta, 0.08f, 0.90f);
    }
    m_tint_r = std::clamp(m_tint_r + in.axis_value("tint_r") * dt, -0.25f, 0.25f);
    m_tint_b = std::clamp(m_tint_b + in.axis_value("tint_b") * dt, -0.25f, 0.25f);

    if (!m_paused) {
        m_hue_time += dt * 0.7f;
    }
    m_scene.update(dt);
}

void Application::render() {
    const age0::Color clear_color {
        std::clamp(m_brightness * (0.5f + 0.5f * std::sin(m_hue_time)) + m_tint_r, 0.0f, 1.0f),
        std::clamp(m_brightness * (0.5f + 0.5f * std::sin(m_hue_time + 2.094f)), 0.0f, 1.0f),
        std::clamp(m_brightness * (0.5f + 0.5f * std::sin(m_hue_time + 4.188f)) + m_tint_b, 0.0f, 1.0f),
        1.0f
    };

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

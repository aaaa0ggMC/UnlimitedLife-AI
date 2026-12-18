#include <aui0/render/host.h>

#include <thread>
#include <utility>

namespace aui0::render {

bool UIHost::init(ui::Context& ui, UIHostConfig cfg, alib0::Reporter rep) {
    shutdown();
    m_owned_ctx = std::make_unique<ave0::Context>();
    m_ctx = m_owned_ctx.get();
    m_headless = cfg.headless;

    if (!m_headless) {
        m_owned_window = std::make_unique<ave0::PlatformWindow>();
        if (!m_owned_window->create({
                .ctx = m_ctx,
                .title = cfg.title,
                .width = cfg.width,
                .height = cfg.height,
                .native_handle = cfg.native_window_handle,
            }, rep)) {
            shutdown();
            return false;
        }
        m_window = m_owned_window.get();
    }
    return finish_init(ui, std::move(cfg), rep);
}

bool UIHost::from_window(ave0::Context& ctx, ave0::WindowBase& window, ui::Context& ui,
                         UIHostConfig cfg, alib0::Reporter rep) {
    shutdown();
    m_ctx = &ctx;
    m_window = &window;
    m_headless = cfg.headless || window.backend() == ave0::WindowBackend::Headless;
    const auto fb = window.framebuffer_size();
    const auto win = window.window_size();
    if (cfg.binding.initial_window_size.empty() && !win.empty()) {
        cfg.binding.initial_window_size = win;
    }
    if (!fb.empty() && m_headless) {
        cfg.width = fb.width;
        cfg.height = fb.height;
    }
    return finish_init(ui, std::move(cfg), rep);
}

bool UIHost::finish_init(ui::Context& ui, UIHostConfig cfg, alib0::Reporter rep) {
    m_ui = &ui;
    m_clear_color = cfg.clear_color;
    m_quit = false;
    m_failed = false;
    m_resize_settled = false;

    if (m_window) {
        if (cfg.binding.initial_window_size.empty()) {
            const auto win = m_window->window_size();
            cfg.binding.initial_window_size = win.empty() ? ave0::WindowExtent{cfg.width, cfg.height} : win;
        }
        auto user_resize_end = std::move(cfg.binding.on_resize_end);
        cfg.binding.on_resize_end = [this, cb = std::move(user_resize_end)](ave0::WindowExtent ext) mutable {
            m_resize_settled = true;
            if (cb) cb(ext);
        };
        m_binding.bind(*m_window, ui, std::move(cfg.binding));
        ui.set_clipboard({
            .userdata = m_window,
            .get_text = [](void* ud) -> std::string {
                return static_cast<ave0::WindowBase*>(ud)->clipboard_text();
            },
            .set_text = [](void* ud, std::string_view sv) {
                static_cast<ave0::WindowBase*>(ud)->set_clipboard_text(sv);
            },
        });
    }

    auto spec = m_headless
        ? ave0::WithProfile::offscreen(cfg.width, cfg.height, cfg.offscreen_format, m_ctx, cfg.validation)
        : ave0::WithProfile::windowed(*m_window, m_ctx, cfg.validation);
    spec.instance.app_name = cfg.app_name.empty() ? cfg.title : cfg.app_name;

    if (!m_profile.build(spec, rep)) {
        shutdown();
        return false;
    }
    m_renderer = ave0::Renderer(m_profile);
    if (!m_ui_renderer.init(m_profile, ui, std::move(cfg.renderer), rep)) {
        shutdown();
        return false;
    }
    m_last_frame = Clock::now();
    return true;
}

void UIHost::shutdown() noexcept {
    if (m_profile.device().valid()) {
        m_renderer.wait_idle();
    }
    // 仅解绑窗口并清理活跃交互，保留通过 `on<EventT>` / `bind_input` 预注册的下游渠道。
    if (m_ui && m_window && m_ui->clipboard().userdata == m_window) {
        m_ui->set_clipboard({});
    }
    m_binding.detach_window();
    m_ui_renderer.shutdown();
    m_renderer = ave0::Renderer {};
    m_profile.destroy();
    m_owned_window.reset();
    m_owned_ctx.reset();
    m_window = nullptr;
    m_ctx = nullptr;
    m_ui = nullptr;
    m_headless = false;
    m_quit = false;
    m_resize_settled = false;
}

bool UIHost::render_offscreen(const ui::DebugOptions& debug, alib0::Reporter rep) {
    if (!valid() || !m_headless) {
        m_failed = true;
        rep.report(ave0::ErrorAve::InvalidArgument, "UIHost::render_offscreen requires a valid headless host");
        return false;
    }
    auto& target = m_profile.offscreen_target();
    if (!m_ui_renderer.update(target.extent(), debug, false, rep)) {
        m_failed = true;
        return false;
    }
    if (!m_renderer.render_offscreen(
            m_clear_color[0], m_clear_color[1], m_clear_color[2], m_clear_color[3],
            [&](ave0::OffscreenRecorder& rec) { m_ui_renderer.draw(rec.cmd()); }, rep)) {
        m_failed = true;
        return false;
    }
    return true;
}

bool UIHost::step(const ui::DebugOptions& debug, alib0::Reporter rep) {
    if (!valid() || m_headless || !m_window) {
        m_failed = true;
        rep.report(ave0::ErrorAve::InvalidArgument, "UIHost::step requires a valid windowed host");
        return false;
    }
    const auto now = Clock::now();
    m_ui_renderer.advance_transition(std::chrono::duration<double>(now - m_last_frame).count());
    m_last_frame = now;

    m_window->poll_events();
    m_window->process_events();
    if (should_close()) return false;

    const auto fb = m_window->framebuffer_size();
    if (fb.empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        return true;
    }

    const auto extent = m_profile.swapchain().extent();
    const bool need_recreate = m_renderer.swapchain_dirty()
        || (m_resize_settled && (fb.width != extent.width || fb.height != extent.height));
    if (need_recreate) {
        if (!m_renderer.recreate_swapchain(fb, rep)) {
            m_failed = true;
            return false;
        }
        m_resize_settled = false;
    }

    const VkExtent2D layout_extent { fb.width, fb.height };
    m_ui->tick(std::chrono::duration<double>(Clock::now().time_since_epoch()).count());
    if (!m_ui_renderer.update(layout_extent, debug, true, rep)) {
        m_failed = true;
        return false;
    }

    auto frame = m_renderer.acquire_frame();
    if (!frame) {
        const auto status = m_renderer.last_acquire_result();
        if (m_renderer.swapchain_dirty() || status == VK_TIMEOUT || status == VK_NOT_READY) return true;
        m_failed = true;
        rep.report(ave0::ErrorAve::InvalidArgument, "UIHost acquire_frame failed (VkResult={})", static_cast<int>(status));
        return false;
    }

    frame.begin(m_clear_color[0], m_clear_color[1], m_clear_color[2], m_clear_color[3]);
    if (!frame.is_recording()) {
        m_failed = true;
        rep.report(ave0::ErrorAve::InvalidArgument, "UIHost frame.begin failed (VkResult={})", static_cast<int>(frame.result()));
        return false;
    }
    m_ui_renderer.draw(frame.cmd());
    frame.end();
    if (frame.state() == ave0::FrameState::Failed) {
        m_failed = true;
        rep.report(ave0::ErrorAve::InvalidArgument, "UIHost frame submit/present failed (VkResult={})", static_cast<int>(frame.result()));
        return false;
    }
    return true;
}

bool UIHost::run(const ui::DebugOptions& debug, std::function<bool()> on_frame, alib0::Reporter rep) {
    m_failed = false;
    while (!should_close()) {
        if (!step(debug, rep)) break;
        if (on_frame && !on_frame()) break;
    }
    if (m_profile.device().valid()) m_renderer.wait_idle();
    return !m_failed;
}

} // namespace aui0::render

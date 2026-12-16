#include "app.h"
#include "atlas_backend.h"

#include <algorithm>
#include <cstring>
#include <string_view>

using enum alib0::LogLevel;

namespace text_playground {

    namespace {
        constexpr std::string_view kDefaultSampleText =
            "The quick brown fox jumps over the lazy dog. 0123456789\n"
            "天地玄黄，宇宙洪荒。文字渲染试验场 —— Glyph / Atlas / MSDF / Slug\n"
            "AVE0 + C++26 · Kerning: AV Wa To fi fl -> != >= <= {} [] ()";
    } // namespace

    Application::Application(AppConfig cfg_in)
        : cfg(std::move(cfg_in))
        , lg(log_sys, "TextPlayground") {
        log_sys.add_mod<alib0::ConsoleTarget>("console");
        const std::size_t n = std::min(kDefaultSampleText.size(), state.sample_text.size() - 1);
        std::memcpy(state.sample_text.data(), kDefaultSampleText.data(), n);
        state.sample_text[n] = '\0';
    }

    Application::~Application() {
        shutdown();
    }

    auto Application::setup() -> bool {
        if (initialized) return true;

        if (!setup_window())   { shutdown(); return false; }
        if (!setup_renderer()) { shutdown(); return false; }
        if (!setup_imgui())    { shutdown(); return false; }
        if (!setup_backends()) { shutdown(); return false; }

        initialized = true;
        return true;
    }

    auto Application::setup_window() -> bool {
        window.emplace();
        ave0::CreateWindowInfo wci {
            .ctx = &context,
            .title = cfg.title,
            .width = cfg.width,
            .height = cfg.height,
            .style = ave0::WindowStyle::Resizable
        };
        alib0::Error err;
        if (!window->create(wci, alib0::Reporter(err))) {
            lg(Error) << "Failed to create window: " << alib0::format_error_summary(err) << alib0::endlog;
            return false;
        }
        window->bind_input(&input);
        window->on<ave0::AfterWindowFramebufferResizeEvent>(
            [this](const ave0::AfterWindowFramebufferResizeEvent& ev) {
                if (ev.width == 0 || ev.height == 0) return;
                alib0::Error err;
                if (renderer.recreate_swapchain({ ev.width, ev.height }, alib0::Reporter(err))) {
                    imgui.fix_swapchain_image_count(profile.swapchain().image_count());
                    state.ui_dirty = true;
                    lg.info("Recreated swapchain: {}x{}", ev.width, ev.height);
                } else if (err.has_error()) {
                    lg(Error) << "Swapchain recreate failed: "
                              << alib0::format_error_summary(err) << alib0::endlog;
                }
            }
        );
        return true;
    }

    auto Application::setup_renderer() -> bool {
        ave0::ProfileSpec spec {};
        spec.ctx = &context;
        spec.window = &(*window);
        spec.instance.app_name = "text-rendering";
        spec.instance.engine_name = "ave0";
        spec.instance.api_version = ave0::ApiVersion(0, 1, 3, 0);
        spec.instance.enable_validation = cfg.enable_validation;
        spec.device.rendering_mode = cfg.legacy_render_pass
            ? ave0::DynamicRenderingMode::ForceLegacy
            : ave0::DynamicRenderingMode::Auto;
        spec.swapchain.enable_depth = false;

        alib0::Error err;
        if (!profile.build(spec, alib0::Reporter(err))) {
            lg(Error) << "RenderProfile::build failed: " << alib0::format_error_summary(err) << alib0::endlog;
            return false;
        }
        renderer.bind(profile);

        const auto ext = window->framebuffer_size();
        lg.info("Framebuffer: {}x{}, backend: {}",
                ext.width, ext.height,
                profile.device().using_dynamic_rendering() ? "dynamic rendering" : "legacy render pass");
        return true;
    }

    auto Application::setup_imgui() -> bool {
        ave0::imgui::Config ui_cfg {};
        ui_cfg.font_path = cfg.ui_font_path;
        ui_cfg.font_size_px = 15.0f;
        ui_cfg.chinese_glyphs = true;
        ui_cfg.ui_scale = cfg.ui_scale;
        ui_cfg.enable_docking = true;
        ui_cfg.disable_ini = true;

        alib0::Error err;
        if (!imgui.bind(profile, ui_cfg, alib0::Reporter(err))) {
            lg(Error) << "ave0::imgui::Layer::bind failed: " << alib0::format_error_summary(err) << alib0::endlog;
            return false;
        }
        return true;
    }

    auto Application::setup_backends() -> bool {
        backends.clear();
        backends.push_back(std::make_unique<FreeTypeAtlasRenderer>());
        backends.push_back(std::make_unique<NullTextRenderer>());

        for (auto& backend : backends) {
            alib0::Error err;
            if (!backend->setup(profile, alib0::Reporter(err))) {
                lg(Error) << "Backend '" << backend->name() << "' setup failed: "
                          << alib0::format_error_summary(err) << alib0::endlog;
                return false;
            }
            lg.info("Registered text renderer backend: {}", backend->name());
        }
        state.active_backend = 0;
        return true;
    }

    auto Application::shutdown() -> void {
        if (profile.valid()) {
            renderer.wait_idle();
        }
        for (auto& backend : backends) {
            if (backend) backend->shutdown();
        }
        backends.clear();

        imgui.destroy();
        profile.destroy();
        if (window) {
            window->destroy();
            window.reset();
        }
        initialized = false;
    }

} // namespace text_playground

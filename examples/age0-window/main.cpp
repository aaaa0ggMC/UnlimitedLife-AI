#include <age0/age0.h>
#include <alib0/command.h>
#include <alib0/log.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <string_view>

// 编译期守卫：验证 age0 公开头文件完全不泄漏 Vulkan / GLFW
#if defined(VK_VERSION_1_0) || defined(GLFW_VERSION_MAJOR)
#error "age0 public headers must not expose Vulkan or GLFW!"
#endif

namespace {

    struct Options {
        bool validation { false };
        bool headless { false };
        age0::u64 max_frames { 0 }; // 0 表示不限制帧数，持续运行直到用户关闭
    };

    int run_app(const Options& opts, alib0::Logger& log) {
        alib0::Error err;

        age0::Context ctx;
        if (!ctx.create(age0::ContextCreateInfo {
                .app_name = "AGE0 Window & Event Showcase",
                .enable_validation = opts.validation,
                .headless = opts.headless
            }, err)) {
            log.error("Failed to create age0::Context");
            return 1;
        }

        age0::RenderSurface surface;
        if (!surface.create(ctx, age0::RenderSurfaceCreateInfo {
                .title = "AGE0 — Window & Event System (ESC: Quit, Space: Pause, Scroll: Brightness)",
                .width = 1280,
                .height = 720,
                .style = age0::WindowStyle::Resizable,
                .present_mode = age0::PresentMode::VSync,
                .headless = opts.headless
            }, err)) {
            log.error("Failed to create age0::RenderSurface");
            return 1;
        }

        age0::RenderTarget target;
        if (!target.bind(surface, err)) {
            log.error("Failed to bind RenderTarget to RenderSurface");
            return 1;
        }

        log.info("AGE0 initialized | device='{}' | dynamic_rendering={} | headless={}",
            ctx.device_name().empty() ? "<headless>" : ctx.device_name(),
            ctx.using_dynamic_rendering(),
            surface.is_headless()
        );

        // 绑定命名动作与轴
        surface.input().bind_action("toggle_pause", age0::Key::Space);
        surface.input().bind_axis("tint_r", age0::Key::A, age0::Key::D);
        surface.input().bind_axis("tint_b", age0::Key::S, age0::Key::W);

        // 演示 FramebufferResizing 回调返回 bool（返回 true 允许 Swapchain 重建，false 拒绝本次重建）
        surface.on<age0::EventFramebufferResizing>([&](age0::EventFramebufferResizing& ev) -> bool {
            log.info("[Listener] Framebuffer resizing -> {}x{}", ev.width, ev.height);
            return true;
        });

        bool paused = false;
        float hue_time = 0.0f;
        float brightness = 0.35f;
        float tint_r = 0.0f;
        float tint_b = 0.0f;
        age0::u64 frame_count = 0;

        auto last_tp = std::chrono::steady_clock::now();

        while (surface.is_open()) {
            const auto now = std::chrono::steady_clock::now();
            const float dt = std::chrono::duration<float>(now - last_tp).count();
            last_tp = now;

            // 1. 轮询平台事件并更新 Input 边沿状态
            surface.poll_events();

            // 2. SFML 3 风格逐个消费事件队列
            while (auto ev = surface.poll_event()) {
                if (ev->is<age0::EventClosed>()) {
                    log.info("[Event] Window closed requested");
                    surface.close();
                } else if (const auto* k = ev->get_if<age0::EventKey>()) {
                    if (k->pressed && !k->repeat) {
                        if (k->key == age0::Key::Escape) {
                            log.info("[Event] ESC pressed -> closing");
                            surface.close();
                        } else if (k->key == age0::Key::V) {
                            const auto next = (surface.present_mode() == age0::PresentMode::VSync)
                                ? age0::PresentMode::Mailbox
                                : age0::PresentMode::VSync;
                            surface.set_present_mode(next);
                            log.info("[Event] Switched PresentMode -> {}",
                                next == age0::PresentMode::VSync ? "VSync" : "Mailbox");
                        }
                    }
                } else if (const auto* sc = ev->get_if<age0::EventMouseScrolled>()) {
                    brightness = std::clamp(brightness + static_cast<float>(sc->dy) * 0.05f, 0.08f, 0.90f);
                    log.info("[Event] Scroll ({:.1f}, {:.1f}) -> brightness={:.2f}", sc->dx, sc->dy, brightness);
                } else if (const auto* mb = ev->get_if<age0::EventMouseButton>()) {
                    if (mb->pressed) {
                        const auto pos = surface.input().mouse_pos();
                        log.info("[Event] Mouse button {} down at ({:.0f}, {:.0f})",
                            static_cast<int>(mb->button), pos.x, pos.y);
                    }
                } else if (const auto* focus = ev->get_if<age0::EventFocusChanged>()) {
                    log.info("[Event] Window focus -> {}", focus->focused ? "focused" : "unfocused");
                }
            }

            // 3. 帧边沿 Input 查询
            if (surface.input().is_action_just_pressed("toggle_pause")) {
                paused = !paused;
                log.info("[Input] Animation {}", paused ? "paused" : "resumed");
            }
            tint_r = std::clamp(tint_r + surface.input().axis_value("tint_r") * dt * 0.4f, -0.25f, 0.25f);
            tint_b = std::clamp(tint_b + surface.input().axis_value("tint_b") * dt * 0.4f, -0.25f, 0.25f);

            if (!paused) {
                hue_time += dt * 0.7f;
            }

            const age0::Color clear_color {
                std::clamp(brightness * (0.5f + 0.5f * std::sin(hue_time)) + tint_r, 0.0f, 1.0f),
                std::clamp(brightness * (0.5f + 0.5f * std::sin(hue_time + 2.094f)), 0.0f, 1.0f),
                std::clamp(brightness * (0.5f + 0.5f * std::sin(hue_time + 4.188f)) + tint_b, 0.0f, 1.0f),
                1.0f
            };

            // 4. 统一 RenderTarget 渲染提交（自动处理最小化暂停与 Swapchain 重建）
            if (target.begin_frame(clear_color, err)) {
                (void)target.end_frame(err);
            }

            ++frame_count;
            if (opts.max_frames > 0 && frame_count >= opts.max_frames) {
                surface.close();
            }
        }

        log.info("AGE0 clean exit after {} frames", frame_count);
        return 0;
    }

} // namespace

int main(int argc, const char* argv[]) {
    alib0::Logger log(alib0::alogger);
    alib0::Error err;

    alib0::Command cmd;
    cmd.set_name("age0-window")
       .option(alib0::OptionSpec::flag("validation", 'v', "Enable graphics validation layers"), err)
       .option(alib0::OptionSpec::flag("headless", 'H', "Run with virtual headless surface"), err)
       .option(alib0::OptionSpec::flag("help", 'h', "Show help message"), err)
       .option(alib0::OptionSpec::value("frames", 'f', "0", "Max frames before auto-exit (0 = unlimited)", false, "N"), err);

    cmd.set_default([&](const alib0::CommandContext& ctx) -> alib0::CommandResult {
        if (ctx.flag("help")) {
            log.info("Usage: age0-window [-v|--validation] [-H|--headless] [-f|--frames N]");
            return alib0::CommandResult::stop(0);
        }
        Options opts {};
        opts.validation = ctx.flag("validation");
        opts.headless   = ctx.flag("headless");
        opts.max_frames = ctx.opt<age0::u64>("frames");
        return alib0::CommandResult::stop(run_app(opts, log));
    });

    const auto summary = cmd.from_args(argc, argv, true, err);
    if (!summary.ok) {
        log.error("Invalid command line arguments (use --help for usage)");
        return 2;
    }
    return summary.last_code;
}

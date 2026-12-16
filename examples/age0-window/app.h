#pragma once

#include <age0/age0.h>
#include <alib0/attributes.h>
#include <alib0/clock.h>
#include <alib0/log.h>

// 编译期守卫：验证 age0 公开头文件完全不泄漏 Vulkan / GLFW
#if defined(VK_VERSION_1_0) || defined(GLFW_VERSION_MAJOR)
#error "age0 public headers must not expose Vulkan or GLFW!"
#endif

namespace age0_window {

    struct AppConfig {
        [[=alib0::attr::short_name('v'), =alib0::attr::desc("Enable graphics validation layers")]]
        bool validation { false };

        [[=alib0::attr::short_name('H'), =alib0::attr::desc("Run with virtual headless surface")]]
        bool headless { false };

        [[=alib0::attr::short_name('h'), =alib0::attr::desc("Show help message")]]
        bool help { false };

        [[=alib0::attr::short_name('f'), =alib0::attr::rename("frames"), =alib0::attr::desc("Max frames before auto-exit (0 = unlimited)"), =alib0::attr::value_name("N")]]
        age0::u64 max_frames { 0 };
    };

    class Application {
    public:
        explicit Application(AppConfig cfg, alib0::Logger& log) noexcept;

        [[nodiscard]] bool setup();
        [[nodiscard]] int run();

    private:
        void setup_input_bindings();
        void handle_events();
        void update(float dt);
        void render();

        AppConfig m_cfg {};
        alib0::Logger& m_log;
        alib0::Error m_err {};
        alib0::Clock m_frame_clock {};

        age0::Context m_ctx {};
        age0::RenderSurface m_surface {};
        age0::RenderTarget m_target {};
        age0::Scene m_scene {};
        age0::Text m_title_text {};
        age0::Text m_hint_text {};
        std::vector<age0::TextBackend> m_backends {};
        age0::usize m_backend_idx { 0 };

        bool m_paused { false };
        float m_hue_time { 0.0f };
        float m_brightness { 0.35f };
        float m_tint_r { 0.0f };
        float m_tint_b { 0.0f };
        age0::u64 m_frame_count { 0 };
    };

} // namespace age0_window

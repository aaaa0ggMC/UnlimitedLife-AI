#pragma once

#include <alib0/attributes.h>
#include <alib0/log.h>
#include <ave0/profile/renderer.h>
#include <ave0/window/glfw_window.h>

#include <string_view>

namespace experimental {

    struct AppConfig {
        ave0::u32 width {};
        ave0::u32 height {};
        float degrees_per_second {};
        bool validation {};

        [[=alib0::attr::skip]]
        bool headless { false };
    };

    class Application {
    public:
        explicit Application(AppConfig cfg, alib0::Logger& log) noexcept
            : m_cfg(cfg), m_log(log) {}

        Application(const Application&) = delete;
        Application& operator=(const Application&) = delete;

        [[nodiscard]] auto setup() -> bool;
        [[nodiscard]] auto run() -> int;

    private:
        auto setup_geometry() -> bool;
        auto create_pass() -> bool;
        auto draw(auto& frame, VkExtent2D size, float seconds) const -> void;
        auto render_offscreen() -> bool;
        auto run_windowed() -> bool;
        auto fail(std::string_view step) -> bool;

        AppConfig m_cfg;
        alib0::Logger& m_log;
        alib0::Error m_err {};

        // 逆序析构：先释放 GPU 资源，再销毁设备和窗口。
        ave0::Context m_context {};
        ave0::Input m_input {};
        ave0::GlfwWindow m_window {};
        ave0::RenderProfile m_profile {};
        ave0::Renderer m_renderer {};
        ave0::ArenaBuffer m_geometry {};
        ave0::BufferSlice m_vertices {};
        ave0::BufferSlice m_indices {};
        ave0::u32 m_index_count {};
        ave0::GraphicsPass m_pass {};
    };

} // namespace experimental

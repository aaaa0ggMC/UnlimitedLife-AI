#pragma once

#include <alib0/attributes.h>
#include <alib0/log.h>
#include <ave0/profile/renderer.h>
#include <ave0/render/descriptor_pool.h>
#include <ave0/window/glfw_window.h>

#include <string_view>
#include <vector>

namespace experimental {

    enum class Program : int { Cube, Waves };

    struct AppConfig {
        ave0::u32 width {};
        ave0::u32 height {};
        float degrees_per_second {};
        bool validation {};

        [[=alib0::attr::skip]]
        bool headless { false };
        [[=alib0::attr::skip]]
        Program program { Program::Cube };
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
        struct SceneSlot {
            ave0::OffscreenTarget target;
            ave0::DescriptorSet texture;
        };

        auto setup_geometry() -> bool;
        auto setup_targets(VkExtent2D size) -> bool;
        auto create_scene_passes() -> bool;
        auto create_ui_pass() -> bool;
        auto handle_input() -> void;
        auto draw_cube(ave0::OffscreenRecorder& frame, float seconds) const -> void;
        auto record_scene(VkCommandBuffer cmd, SceneSlot& slot, float seconds) const -> void;
        auto draw_ui(auto& frame, const SceneSlot& slot, VkExtent2D size) const -> void;
        auto render_offscreen() -> bool;
        auto run_windowed() -> bool;
        auto fail(std::string_view step) -> bool;

        AppConfig m_cfg;
        alib0::Logger& m_log;
        alib0::Error m_err {};
        Program m_program { m_cfg.program };
        int m_hovered { -1 };
        ave0::WindowExtent m_window_size { m_cfg.width, m_cfg.height };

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
        ave0::Sampler m_sampler {};
        std::vector<SceneSlot> m_slots;
        ave0::GraphicsPass m_cube_pass {};
        ave0::GraphicsPass m_waves_pass {};
        ave0::GraphicsPass m_ui_pass {};
        ave0::DescriptorPool m_pool {};
    };

} // namespace experimental

#pragma once

#include <alib0/log.h>
#include <aui0/ui.h>
#include <ave0/profile/renderer.h>
#include <ave0/render/descriptor_pool.h>
#include <ave0/window/glfw_window.h>

#include <array>
#include <string_view>

namespace aui_window {
    struct AppConfig {
        ave0::u32 width = 960, height = 600;
        bool headless {}, debug {}, validation {};
    };

    class Application {
        using Node = aui0::layout::UINode;
        using Entity = alib0::ecs::Entity;
    public:
        Application(AppConfig cfg, alib0::Logger& log) : m_cfg(cfg), m_log(log) {}
        bool setup();
        int run();

    private:
        void build_ui();
        void style_button(Node* button);
        void focus_next(bool reverse);
        void update_status();
        void handle_input(VkExtent2D size);
        bool create_ui_pass();
        bool update_texture(VkExtent2D size);
        void draw(auto& frame) const;
        bool render_offscreen();
        bool run_windowed();
        bool fail(std::string_view step);

        AppConfig m_cfg;
        alib0::Logger& m_log;
        alib0::Error m_err {};
        aui0::ui::Context m_ui;
        aui0::ui::SoftwareRenderer m_ui_renderer;
        aui0::ui::DebugOptions m_debug {};
        std::array<Node*, 3> m_buttons {};
        Node* m_status {};
        Node* m_rotated {};
        Entity m_focused = Entity::null();
        unsigned m_clicks {};
        bool m_uploaded {};

        ave0::WindowExtent m_window_size {m_cfg.width, m_cfg.height};
        ave0::Context m_context {};
        ave0::Input m_input {};
        ave0::GlfwWindow m_window {};
        ave0::RenderProfile m_profile {};
        ave0::Renderer m_renderer {};
        ave0::Sampler m_sampler {};
        ave0::Image m_ui_image {};
        ave0::GraphicsPass m_ui_pass {};
        ave0::DescriptorPool m_pool {};
        ave0::DescriptorSet m_texture {};
    };
} // namespace aui_window

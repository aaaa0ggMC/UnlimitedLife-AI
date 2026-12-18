#pragma once

#include <alib0/log.h>
#include <aui0/render.h>
#include <ave0/window/glfw_window.h>

#include <array>
#include <string>
#include <string_view>

namespace aui_window {
    struct AppConfig {
        ave0::u32 width = 960, height = 600;
        bool headless {}, debug {}, validation {};
        std::string font;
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
        bool handle_input(VkExtent2D size);
        bool render_offscreen();
        bool run_windowed();
        bool fail(std::string_view step);

        AppConfig m_cfg;
        alib0::Logger& m_log;
        alib0::Error m_err {};
        aui0::ui::Context m_ui;
        aui0::ui::DebugOptions m_debug {};
        std::array<Node*, 3> m_buttons {};
        Node* m_status {};
        Node* m_rotated {};
        Entity m_focused = Entity::null();
        unsigned m_clicks {};
        bool m_cjk {};

        ave0::WindowExtent m_window_size {m_cfg.width, m_cfg.height};
        ave0::Context m_context {};
        ave0::Input m_input {};
        ave0::GlfwWindow m_window {};
        ave0::RenderProfile m_profile {};
        ave0::Renderer m_renderer {};
        aui0::render::UIRenderer m_ui_renderer;
    };
} // namespace aui_window

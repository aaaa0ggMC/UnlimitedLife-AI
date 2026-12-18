#pragma once

#include <alib0/log.h>
#include <aui0/render.h>
#include <ave0/window/glfw_window.h>

#include <aui0/ui/widgets.h>
#include <string>
#include <string_view>

namespace aui_window {
    struct AppConfig {
        ave0::u32 width = 1120, height = 700;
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
        void build_basics(Node* page);
        void build_values(Node* page);
        void build_layout(Node* page);
        Node* add_item(std::size_t index);
        void heading(Node* parent, const char* title);
        void sync_scroll(VkExtent2D size, float offset);
        void update_status();
        void handle_key(const ave0::KeyEvent& ev);
        aui0::layout::Point mouse_px() const;
        bool render_offscreen();
        bool run_windowed();
        bool fail(std::string_view step);

        AppConfig m_cfg;
        alib0::Logger& m_log;
        alib0::Error m_err {};
        aui0::ui::Context m_ui;
        aui0::ui::DebugOptions m_debug {};
        aui0::ui::ScrollViewHandle m_scroll;
        Node *m_tabs {}, *m_backend {}, *m_status {}, *m_interaction {};
        Node *m_primary {}, *m_grid {}, *m_first {}, *m_second {}, *m_preview {}, *m_log_line {};
        Node *m_angle {}, *m_progress {}, *m_rotated {};
        unsigned m_clicks {};
        bool m_cjk {}, m_quit {}, m_failed {}, m_status_dirty {true}, m_scroll_dirty {};

        ave0::WindowExtent m_window_size {m_cfg.width, m_cfg.height};
        ave0::Context m_context {};
        ave0::Input m_input {};
        ave0::GlfwWindow m_window {};
        ave0::RenderProfile m_profile {};
        ave0::Renderer m_renderer {};
        aui0::render::UIRenderer m_ui_renderer;
    };
} // namespace aui_window

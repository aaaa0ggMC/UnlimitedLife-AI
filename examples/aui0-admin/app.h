#pragma once

#include <alib0/log.h>
#include <aui0/render.h>
#include <ave0/window/glfw_window.h>

#include <aui0/ui/widgets.h>
#include <aui0/dsl.h>
#include <array>
#include <string>
#include <string_view>

namespace aui_admin {
    struct AppConfig {
        ave0::u32 width = 1440, height = 900;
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
        Node* node(std::string_view id) { return m_doc.find(m_ui, id); }
        bool build_ui();
        void toggle_theme();
        void toggle_nav();
        void navigate(int index);
        void refresh(bool animate);
        void build_heatmap();
        void heatmap();
        void plot(Node* canvas, int series, bool spark);
        void sync_scroll(VkExtent2D size);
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
        aui0::dsl::Document m_doc;
        std::array<Node*, 112> m_cells {};
        std::array<Node*, 10> m_bars {}, m_amounts {}, m_labels {};
        int m_nav {}, m_range {}, m_metric {}, m_day {111}, m_hover_day {-1};
        bool m_compact {}, m_quit {}, m_failed {}, m_scroll_dirty {true};

        ave0::WindowExtent m_window_size {m_cfg.width, m_cfg.height};
        ave0::Context m_context {};
        ave0::Input m_input {};
        ave0::GlfwWindow m_window {};
        ave0::RenderProfile m_profile {};
        ave0::Renderer m_renderer {};
        aui0::render::UIRenderer m_ui_renderer;
    };
} // namespace aui_admin

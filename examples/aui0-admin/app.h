#pragma once

#include <alib0/log.h>
#include <aui0/lua.h>
#include <aui0/render.h>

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
    public:
        Application(AppConfig cfg, alib0::Logger& log) : m_cfg(cfg), m_log(log) {}
        bool setup();
        int run();

    private:
        bool build_ui();
        void toggle_theme();
        void toggle_nav();
        void navigate(int index);
        void refresh(bool animate);
        void hover_cell(int day);
        void select_cell(int day);
        void update_heatmap_cell(int day);
        void update_heatmap_detail();
        void refresh_heatmap_all();
        void plot(aui0::ui::UIHandle canvas, int series, bool spark);
        void handle_key(const ave0::KeyEvent& ev);
        bool render_offscreen();
        bool fail(std::string_view step);

        AppConfig m_cfg;
        alib0::Logger& m_log;
        alib0::Error m_err {};
        aui0::ui::Context m_ui;
        aui0::lua::Bridge m_lua;
        aui0::ui::DebugOptions m_debug {};
        static constexpr int day_count = 16 * 7;
        std::array<aui0::ui::UIHandle, day_count> m_cells {};
        int m_nav {}, m_range {}, m_metric {}, m_day {day_count - 1}, m_hover_day {-1};
        bool m_compact {}, m_failed {};
        aui0::render::UIHost m_host;
    };
} // namespace aui_admin

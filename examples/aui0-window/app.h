#pragma once

#include <alib0/log.h>
#include <aui0/lua.h>
#include <aui0/render.h>
#include <aui0/ui/widgets.h>

#include <array>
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
        using Handle = aui0::ui::UIHandle;
        using Entity = alib0::ecs::Entity;
    public:
        Application(AppConfig cfg, alib0::Logger& log) : m_cfg(cfg), m_log(log) {}
        bool setup();
        int run();

    private:
        bool build_ui();
        void build_basics(Node* page);
        void build_values(Node* page);
        void build_layout(Node* page);
        void build_forms(Node* page);
        bool build_effects(Node* page);
        void build_imgui(Node* page);
        void update_imgui_values();
        Node* add_item(std::size_t index);
        void heading(Node* parent, const char* title);
        void trigger_transition(aui0::render::TransitionKind kind, const char* label);
        void replay_easings();
        void update_wave(double phase);
        void update_status();
        void handle_key(const ave0::KeyEvent& ev);
        bool render_offscreen();
        bool fail(std::string_view step);

        AppConfig m_cfg;
        alib0::Logger& m_log;
        alib0::Error m_err {};
        aui0::ui::Context m_ui;
        aui0::lua::Bridge m_lua;
        aui0::render::UIHost m_host;
        aui0::ui::DebugOptions m_debug {};

        aui0::ui::ScrollView m_scroll;
        Handle m_tabs, m_backend, m_status, m_interaction;
        Handle m_primary, m_grid, m_first, m_second, m_preview, m_log_line;
        Handle m_angle, m_progress, m_rotated;
        Handle m_banner, m_banner_text, m_wave, m_tip_btn;
        Handle m_distance, m_count, m_position, m_samples, m_scale, m_color;
        Handle m_numeric_text, m_color_text;
        aui0::ui::TextArea m_textarea;
        aui0::ui::Select m_select;
        aui0::ui::Dialog m_dialog;
        std::array<Handle, 4> m_anim_pills {};

        unsigned m_clicks {};
        unsigned m_accent_idx {};
        double m_wave_phase {};
        bool m_cjk {}, m_failed {}, m_status_dirty {true};
    };
} // namespace aui_window

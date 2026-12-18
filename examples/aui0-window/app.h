#pragma once

#include <alib0/log.h>
#include <aui0/ui.h>
#include <ave0/profile/renderer.h>
#include <ave0/render/descriptor_pool.h>
#include <ave0/text.h>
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
        void refresh_measurer();
        void style_button(Node* button);
        void focus_next(bool reverse);
        void update_status();
        bool handle_input(VkExtent2D size);
        bool create_text_pass();
        bool redraw_layer(VkExtent2D size);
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
        aui0::ui::DebugOptions m_debug {};
        std::array<Node*, 3> m_buttons {};
        Node* m_status {};
        Node* m_rotated {};
        Entity m_focused = Entity::null();
        unsigned m_clicks {};
        bool m_cjk {}, m_ui_dirty = true, m_redrawn {};

        ave0::WindowExtent m_window_size {m_cfg.width, m_cfg.height};
        ave0::Context m_context {};
        ave0::Input m_input {};
        ave0::GlfwWindow m_window {};
        ave0::RenderProfile m_profile {};
        ave0::Renderer m_renderer {};
        ave0::Sampler m_sampler {};
        ave0::GlyphPool m_pool;
        ave0::FontId m_font_id {};
        ave0::MappedLinearArena m_rect_arena, m_text_arena;
        ave0::OffscreenTarget m_ui_target;
        ave0::GraphicsPass m_rect_pass, m_text_pass;
        ave0::GraphicsPass m_ui_pass {};
        ave0::DescriptorPool m_descriptors {};
        ave0::DescriptorSet m_texture {};
    };
} // namespace aui_window

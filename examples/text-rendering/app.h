#pragma once

#include "renderer_backend.h"
#include "text_scene.h"

#include <alib0/clock.h>
#include <alib0/log.h>
#include <ave0/ave0.h>
#include <ave0/extra/imgui.h>
#include <ave0/window/glfw_window.h>

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace text_playground {

    struct AppConfig {
        ave0::u32 width { 1280 };
        ave0::u32 height { 800 };
        std::string title { "Text Rendering Playground" };
        bool enable_validation { true };
        bool legacy_render_pass { false };
        std::string ui_font_path { "assets/test_data/wqy-microhei.ttf" };
        float ui_scale { 1.15f };
        double ui_refresh_hz { 60.0 };
    };

    struct PlaygroundState {
        float global_font_scale { 1.0f };
        float zoom { 1.0f };
        float pan_x { 0.0f };
        float pan_y { 0.0f };
        std::array<float, 3> bg_color { 0.09f, 0.10f, 0.13f };
        bool show_guides { true };
        bool ui_visible { true };
        bool ui_dirty { true };
        std::size_t active_backend { 0 };
        int selected_entity_idx { 0 };
        int selected_snippet_idx { 0 };

        // 实时帧率统计（供 ImGui 面板显示）
        double smoothed_fps { 0.0 };
        double smoothed_frame_ms { 0.0 };
        std::array<float, 120> frame_ms_history {};
        std::size_t history_cursor { 0 };
    };

    /// Text Rendering Playground 应用主体（参考 examples/fog 的 Application 分层）
    class Application {
    public:
        explicit Application(AppConfig cfg = {});
        ~Application();

        Application(const Application&) = delete;
        Application& operator=(const Application&) = delete;

        [[nodiscard]] auto setup() -> bool;
        auto run() -> int;
        auto shutdown() -> void;

    private:
        [[nodiscard]] auto setup_window() -> bool;
        [[nodiscard]] auto setup_renderer() -> bool;
        [[nodiscard]] auto setup_imgui() -> bool;
        [[nodiscard]] auto setup_backends() -> bool;

        auto handle_input() -> bool;
        auto build_ui() -> void;
        auto render_frame(double elapsed_sec, double dt_sec) -> void;

        AppConfig cfg {};
        PlaygroundState state {};
        TextScene scene {};
        std::vector<TextDrawItem> draw_items {};

        alib0::LogSystem log_sys {};
        alib0::Logger lg;

        // 声明顺序即析构逆序：先释放 backends / imgui，再释放 renderer / profile / window
        ave0::Context context {};
        std::optional<ave0::GlfwWindow> window {};
        ave0::Input input {};
        ave0::RenderProfile profile {};
        ave0::Renderer renderer {};
        ave0::imgui::Layer imgui {};

        std::vector<std::unique_ptr<ITextRenderer>> backends {};
        bool initialized { false };
    };

} // namespace text_playground

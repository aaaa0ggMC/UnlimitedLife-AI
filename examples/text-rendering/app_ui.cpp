#include "app.h"

#include <imgui.h>

#include <algorithm>
#include <string>

namespace text_playground {

    auto NullTextRenderer::on_ui() -> void {
        ImGui::TextWrapped("Placeholder baseline backend. Add new ITextRenderer implementations "
                           "(Bitmap Atlas / SDF / MSDF / Slug) and register them in setup_backends().");
    }

    auto Application::build_ui() -> void {
        ImGui::SetNextWindowPos(ImVec2(16.0f, 16.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(390.0f, 640.0f), ImGuiCond_FirstUseEver);

        if (!ImGui::Begin("Text Rendering Playground")) {
            ImGui::End();
            return;
        }

        // 1. 性能统计面板
        if (ImGui::CollapsingHeader("Performance", ImGuiTreeNodeFlags_DefaultOpen)) {
            const auto ext = profile.swapchain().extent();
            ImGui::Text("Render: %.1f FPS (%.2f ms) | UI: %.0f Hz",
                        state.smoothed_fps, state.smoothed_frame_ms, cfg.ui_refresh_hz);
            ImGui::Text("Viewport: %ux%u | %s",
                        ext.width, ext.height,
                        profile.device().using_dynamic_rendering() ? "Dynamic Rendering" : "Legacy RenderPass");

            float max_ms = 2.0f;
            for (float v : state.frame_ms_history) {
                max_ms = std::max(max_ms, v);
            }
            ImGui::PlotLines(
                "Frame ms",
                state.frame_ms_history.data(),
                static_cast<int>(state.frame_ms_history.size()),
                static_cast<int>(state.history_cursor),
                nullptr,
                0.0f,
                max_ms * 1.15f,
                ImVec2(-1.0f, 52.0f)
            );
        }

        // 2. 渲染后端切换
        if (ImGui::CollapsingHeader("Renderer Backend", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (!backends.empty()) {
                const std::string cur_name(backends[state.active_backend]->name());
                if (ImGui::BeginCombo("Backend", cur_name.c_str())) {
                    for (std::size_t i = 0; i < backends.size(); ++i) {
                        const bool selected = (i == state.active_backend);
                        const std::string label(backends[i]->name());
                        if (ImGui::Selectable(label.c_str(), selected)) {
                            state.active_backend = i;
                        }
                        if (selected) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
                const std::string desc(backends[state.active_backend]->description());
                ImGui::TextWrapped("%s", desc.c_str());
            } else {
                ImGui::TextDisabled("No backends registered.");
            }
        }

        // 3. 公共测试参数
        if (ImGui::CollapsingHeader("Playground Controls", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::InputTextMultiline(
                "Sample Text",
                state.sample_text.data(),
                state.sample_text.size(),
                ImVec2(-1.0f, 110.0f)
            );
            ImGui::SliderFloat("Font Size (px)", &state.font_size_px, 6.0f, 256.0f, "%.1f");
            ImGui::SliderFloat("Zoom", &state.zoom, 0.1f, 32.0f, "%.2fx", ImGuiSliderFlags_Logarithmic);
            ImGui::DragFloat2("Pan (px)", &state.pan_x, 1.0f);
            if (ImGui::Button("Reset View")) {
                state.zoom = 1.0f;
                state.pan_x = 0.0f;
                state.pan_y = 0.0f;
            }
            ImGui::ColorEdit3("Text Color", state.text_color.data());
            ImGui::ColorEdit3("Background", state.bg_color.data());
            ImGui::Checkbox("Show Guides / Baselines", &state.show_guides);
        }

        // 4. 当前后端专属调试面板
        if (ImGui::CollapsingHeader("Backend Settings", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (!backends.empty() && state.active_backend < backends.size()) {
                backends[state.active_backend]->on_ui();
            }
        }

        ImGui::Separator();
        ImGui::TextDisabled("F1: Toggle UI | Wheel: Zoom | Mid/Right Drag: Pan | ESC: Quit");

        ImGui::End();
    }

} // namespace text_playground

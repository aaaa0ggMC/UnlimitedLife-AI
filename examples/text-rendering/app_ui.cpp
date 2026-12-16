#include "app.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <string>

namespace text_playground {

    auto NullTextRenderer::on_ui() -> void {
        ImGui::TextWrapped("Placeholder baseline backend for measuring bare render pass overhead.");
    }

    auto Application::build_ui() -> void {
        ImGui::SetNextWindowPos(ImVec2(14.0f, 14.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(400.0f, 760.0f), ImGuiCond_FirstUseEver);

        if (!ImGui::Begin("Text Rendering Playground")) {
            ImGui::End();
            return;
        }

        // 1. 性能统计面板
        if (ImGui::CollapsingHeader("Performance", ImGuiTreeNodeFlags_DefaultOpen)) {
            const auto ext = profile.swapchain().extent();
            float peak_ms = 0.0f;
            for (float v : state.frame_ms_history) {
                peak_ms = std::max(peak_ms, v);
            }
            ImGui::Text("Render: %.1f FPS (%.2f ms, peak %.2f ms) | UI: %.0f Hz",
                        state.smoothed_fps, state.smoothed_frame_ms, peak_ms, cfg.ui_refresh_hz);
            ImGui::Text("Viewport: %ux%u | Entities: %zu | %s",
                        ext.width, ext.height, scene.entity_count(),
                        profile.device().using_dynamic_rendering() ? "Dynamic" : "Legacy");

            const float max_ms = std::max(2.0f, peak_ms);
            ImGui::PlotLines(
                "Frame ms",
                state.frame_ms_history.data(),
                static_cast<int>(state.frame_ms_history.size()),
                static_cast<int>(state.history_cursor),
                nullptr,
                0.0f,
                max_ms * 1.15f,
                ImVec2(-1.0f, 48.0f)
            );
        }

        // 2. 场景 Cases 切换器
        if (ImGui::CollapsingHeader("Test Cases (ECS)", ImGuiTreeNodeFlags_DefaultOpen)) {
            const auto cases = TextScene::all_cases();
            const auto cur_idx = static_cast<std::size_t>(scene.current_case());
            const std::string cur_title(cases[cur_idx].title);
            if (ImGui::BeginCombo("Case", cur_title.c_str())) {
                for (const auto& c : cases) {
                    const bool selected = (c.id == scene.current_case());
                    const std::string label(c.title);
                    if (ImGui::Selectable(label.c_str(), selected)) {
                        scene.load_case(c.id);
                        state.selected_entity_idx = 0;
                    }
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            const std::string desc(cases[cur_idx].description);
            ImGui::TextWrapped("%s", desc.c_str());

            ImGui::SliderFloat("Anim Speed", &scene.anim_speed, 0.0f, 3.0f, "%.2fx");
            if (scene.current_case() == SceneCaseId::RandomDynamicStream) {
                ImGui::SliderFloat("Stream Rate (Hz)", &scene.stream_rate_hz, 1.0f, 60.0f, "%.1f Hz");
            }
            ImGui::SliderFloat("Global Font Scale", &state.global_font_scale, 0.4f, 3.0f, "%.2fx");
            ImGui::SliderFloat("Zoom", &state.zoom, 0.1f, 32.0f, "%.2fx", ImGuiSliderFlags_Logarithmic);
            ImGui::DragFloat2("Pan (px)", &state.pan_x, 1.0f);
            if (ImGui::Button("Reset View")) {
                state.zoom = 1.0f;
                state.pan_x = 0.0f;
                state.pan_y = 0.0f;
                state.global_font_scale = 1.0f;
            }
            ImGui::SameLine();
            if (ImGui::Button("Reload Case")) {
                scene.load_case(scene.current_case());
                state.selected_entity_idx = 0;
            }
            ImGui::ColorEdit3("Background", state.bg_color.data());
        }

        // 3. ECS 文字实体编辑器（内置中文预置库，解决 Linux ImGui 无中文 IME 问题）
        if (ImGui::CollapsingHeader("ECS Entity Editor")) {
            const auto snippets = TextScene::preset_snippets();
            const auto& entities = scene.entities();

            if (ImGui::Button("+ Add Entity")) {
                const auto& snip = snippets[static_cast<std::size_t>(state.selected_snippet_idx) % snippets.size()];
                scene.add_entity(
                    "Custom #" + std::to_string(entities.size() + 1),
                    std::string(snip.content),
                    { 460.0f, 140.0f + static_cast<float>((entities.size() % 8) * 55) },
                    26.0f
                );
                state.selected_entity_idx = static_cast<int>(scene.entities().size()) - 1;
            }
            ImGui::SameLine();
            if (!entities.empty() && ImGui::Button("- Remove Selected")) {
                const int idx = std::clamp(state.selected_entity_idx, 0, static_cast<int>(entities.size()) - 1);
                scene.remove_entity(entities[static_cast<std::size_t>(idx)]);
                state.selected_entity_idx = std::max(0, std::min(state.selected_entity_idx, static_cast<int>(scene.entities().size()) - 1));
            }

            if (!scene.entities().empty()) {
                state.selected_entity_idx = std::clamp(state.selected_entity_idx, 0, static_cast<int>(scene.entities().size()) - 1);
                const auto sel_e = scene.entities()[static_cast<std::size_t>(state.selected_entity_idx)];
                auto& em = scene.entity_manager();

                auto* tag = em.get_component_raw<TextTag>(sel_e);
                auto* tr = em.get_component_raw<TextTransform>(sel_e);
                auto* content = em.get_component_raw<TextContent>(sel_e);
                auto* anim = em.get_component_raw<TextAnimation>(sel_e);

                const char* cur_label = tag ? tag->name.c_str() : "Entity";
                if (ImGui::BeginCombo("Entity", cur_label)) {
                    for (std::size_t i = 0; i < scene.entities().size(); ++i) {
                        const auto e = scene.entities()[i];
                        auto* t = em.get_component_raw<TextTag>(e);
                        char buf[96];
                        std::snprintf(buf, sizeof(buf), "[%zu] %s", i, t ? t->name.c_str() : "Entity");
                        const bool is_sel = (static_cast<int>(i) == state.selected_entity_idx);
                        if (ImGui::Selectable(buf, is_sel)) {
                            state.selected_entity_idx = static_cast<int>(i);
                        }
                        if (is_sel) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }

                if (tr && content && anim) {
                    ImGui::Checkbox("Visible", &content->visible);
                    ImGui::DragFloat2("Position", &tr->pos.x, 1.0f);
                    ImGui::SliderAngle("Rotation", &tr->rotation_rad, -180.0f, 180.0f);
                    ImGui::SliderFloat("Wave Amp (px)", &anim->wave_amp_px, 0.0f, 24.0f, "%.1f");
                    tr->wave_amp_px = anim->wave_amp_px;
                    ImGui::SliderFloat("Font Size (px)", &content->font_size_px, 8.0f, 160.0f, "%.1f");
                    ImGui::ColorEdit4("Color", content->color.data());

                    // 预置中文/双语文本一键替换（无需系统 IME）
                    const std::string snip_label(snippets[static_cast<std::size_t>(state.selected_snippet_idx)].label);
                    if (ImGui::BeginCombo("Preset Text", snip_label.c_str())) {
                        for (std::size_t i = 0; i < snippets.size(); ++i) {
                            const bool is_sel = (static_cast<int>(i) == state.selected_snippet_idx);
                            const std::string lbl(snippets[i].label);
                            if (ImGui::Selectable(lbl.c_str(), is_sel)) {
                                state.selected_snippet_idx = static_cast<int>(i);
                                content->text = std::string(snippets[i].content);
                            }
                            if (is_sel) ImGui::SetItemDefaultFocus();
                        }
                        ImGui::EndCombo();
                    }

                    std::array<char, 1024> edit_buf {};
                    const std::size_t n = std::min(content->text.size(), edit_buf.size() - 1);
                    std::memcpy(edit_buf.data(), content->text.data(), n);
                    if (ImGui::InputTextMultiline("Text (ASCII/Paste)", edit_buf.data(), edit_buf.size(), ImVec2(-1.0f, 70.0f))) {
                        content->text = edit_buf.data();
                    }
                }
            }
        }

        // 4. 渲染后端切换与专属参数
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
                ImGui::Separator();
                backends[state.active_backend]->on_ui();
            }
        }

        ImGui::Separator();
        ImGui::TextDisabled("F1: Toggle UI | Wheel: Zoom | Mid/Right Drag: Pan | ESC: Quit");

        ImGui::End();
    }

} // namespace text_playground

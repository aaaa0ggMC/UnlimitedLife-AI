#include "app.h"

#include <algorithm>
#include <chrono>
#include <cmath>

using enum alib0::LogLevel;

namespace text_playground {

    auto Application::handle_input() -> bool {
        window->process_events();

        if (input.is_key_just_pressed(ave0::KeyCode::F1)) {
            state.ui_visible = !state.ui_visible;
            if (state.ui_visible) state.ui_dirty = true;
        }
        if (input.is_key_just_pressed(ave0::KeyCode::Escape)) {
            return false;
        }

        // 半自动输入门卫：当 ImGui 捕获鼠标时抑制场景视角/画布缩放平移
        ave0::imgui::fix_input_capture(input);
        if (!imgui.want_capture_mouse()) {
            const float scroll_y = input.scroll_delta().y;
            if (std::abs(scroll_y) > 1e-6f) {
                const float factor = std::pow(1.12f, scroll_y);
                state.zoom = std::clamp(state.zoom * factor, 0.1f, 32.0f);
            }
            if (input.is_mouse_down(ave0::MouseButton::Middle) ||
                input.is_mouse_down(ave0::MouseButton::Right)) {
                const auto delta = input.mouse_delta();
                state.pan_x += delta.x;
                state.pan_y += delta.y;
            }
        }

        input.end_frame();
        return true;
    }

    auto Application::render_frame(double elapsed_sec, double dt_sec) -> void {
        const auto fb = window->framebuffer_size();
        if (fb.empty()) return; // 窗口最小化时暂不绘制
        if (renderer.swapchain_dirty()) {
            alib0::Error err;
            if (renderer.recreate_if_dirty(fb, alib0::Reporter(err))) {
                imgui.fix_swapchain_image_count(profile.swapchain().image_count());
                state.ui_dirty = true;
            } else if (err.has_error()) {
                lg(Error) << "Swapchain recreate failed: " << alib0::format_error_summary(err) << alib0::endlog;
                return;
            }
        }

        // 推进 ECS 场景动画与随机流，并收集本帧全部待绘制文本项
        scene.update(dt_sec, elapsed_sec);
        scene.collect_draw_items(draw_items, state.global_font_scale);

        const auto ext = profile.swapchain().extent();
        TextRenderContext ctx {};
        ctx.viewport_width = ext.width;
        ctx.viewport_height = ext.height;
        ctx.time_sec = elapsed_sec;
        ctx.dt_sec = dt_sec;
        ctx.items = draw_items;
        ctx.zoom = state.zoom;
        ctx.pan_x = state.pan_x;
        ctx.pan_y = state.pan_y;
        ctx.bg_color = state.bg_color;
        ctx.show_guides = state.show_guides;

        if (!backends.empty() && state.active_backend < backends.size()) {
            if (backends[state.active_backend]->pre_render(ctx)) {
                state.ui_dirty = true;
                if (state.ui_visible) {
                    imgui.begin_frame();
                    build_ui();
                    imgui.end_frame();
                    state.ui_dirty = false;
                }
            }
        }

        if (auto frame = renderer.acquire_frame()) {
            frame.begin(state.bg_color[0], state.bg_color[1], state.bg_color[2], 1.0f);

            if (!backends.empty() && state.active_backend < backends.size()) {
                ctx.cmd = frame.cmd();
                backends[state.active_backend]->render(ctx);
            }

            if (state.ui_visible) {
                imgui.render(frame.cmd());
            }
            frame.end();
        }
    }

    auto Application::run() -> int {
        if (!initialized) return 1;

        ave0::FPSDetective detective;
        detective.start();

        lg.info("Controls: F1 toggle UI, Mouse Wheel zoom, Middle/Right Drag pan, ESC quit.");

        alib0::RateLimiter ui_limiter(cfg.ui_refresh_hz);

        const auto start_tp = std::chrono::steady_clock::now();
        auto prev_tp = start_tp;

        while (!window->should_close()) {
            window->poll_events();
            if (window->should_close()) break;

            const auto now_tp = std::chrono::steady_clock::now();
            const double elapsed_sec = std::chrono::duration<double>(now_tp - start_tp).count();
            const double dt_sec = std::max(1e-6, std::chrono::duration<double>(now_tp - prev_tp).count());
            prev_tp = now_tp;

            const double frame_ms = dt_sec * 1000.0;
            const double inst_fps = 1.0 / dt_sec;
            if (state.smoothed_fps <= 0.0) {
                state.smoothed_fps = inst_fps;
                state.smoothed_frame_ms = frame_ms;
            } else {
                constexpr double alpha = 0.08;
                state.smoothed_fps = state.smoothed_fps * (1.0 - alpha) + inst_fps * alpha;
                state.smoothed_frame_ms = state.smoothed_frame_ms * (1.0 - alpha) + frame_ms * alpha;
            }

            if (!handle_input()) break;

            if (state.ui_visible && (state.ui_dirty || !imgui.has_draw_data() || ui_limiter.trig.test(false))) {
                ui_limiter.trig.reset();
                state.ui_dirty = false;
                state.frame_ms_history[state.history_cursor] = static_cast<float>(state.smoothed_frame_ms);
                state.history_cursor = (state.history_cursor + 1) % state.frame_ms_history.size();

                imgui.begin_frame();
                build_ui();
                imgui.end_frame();
            }

            render_frame(elapsed_sec, dt_sec);
            detective.next_frame();
        }

        lg(Info) << "\n" << detective.calc().to_table() << alib0::endlog;
        return 0;
    }

} // namespace text_playground

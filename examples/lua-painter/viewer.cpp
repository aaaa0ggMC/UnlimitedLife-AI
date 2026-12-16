#include "viewer.h"

#include <alib0/extra/table.h>
#include <alib0/io.h>
#include <alib0/lua/compat.h>
#include <ave0/profile.h>
#include <ave0/profile/renderer.h>
#include <ave0/window/glfw_window.h>

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

namespace lua_painter {

    using namespace ave0;
    using namespace ave0::strokes;

    namespace {

        void init_canvas_with_bounds(
            Canvas& canvas,
            const CanvasBounds& bounds,
            Color bg
        ) {
            canvas.clear();
            if (!bounds.valid) return;
            const u32 w = static_cast<u32>(bounds.max_x - bounds.min_x + 1);
            const u32 h = static_cast<u32>(bounds.max_y - bounds.min_y + 1);
            (void)canvas.fill_rect(bounds.min_x, bounds.min_y, w, h, bg.r, bg.g, bg.b, bg.a);
        }

        std::string sanitize_filename(std::string_view s) {
            std::string out;
            out.reserve(s.size());
            for (char c : s) {
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '_' || c == '-') {
                    out.push_back(c);
                } else {
                    out.push_back('_');
                }
            }
            return out.empty() ? std::string("step") : out;
        }

        void check_vk(VkResult err) {
            if (err != VK_SUCCESS) {
                std::fprintf(stderr, "[lua-painter][ImGui/Vk] VkResult=%d\n", static_cast<int>(err));
            }
        }

        [[nodiscard]] constexpr bool is_srgb_swapchain_format(VkFormat fmt) noexcept {
            return fmt == VK_FORMAT_B8G8R8A8_SRGB
                || fmt == VK_FORMAT_R8G8B8A8_SRGB
                || fmt == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
        }

    } // namespace

    bool run_headless_view(
        const StrokeTape& tape,
        const CanvasConfig& canvas_cfg,
        const CanvasBounds& full_bounds,
        const ViewConfig& cfg,
        alib0::Reporter rep
    ) {
        std::error_code ec;
        std::filesystem::create_directories(cfg.frames_dir, ec);
        if (ec) {
            std::fprintf(stderr, "[lua-painter] Failed to create frames dir '%s': %s\n",
                         cfg.frames_dir.c_str(), ec.message().c_str());
            return false;
        }

        // 收集要导出的步数点（断点优先，或均匀采样）
        struct CapturePoint {
            std::size_t step; // 执行前 step 条操作（1..tape.size()）
            std::string tag;
        };
        std::vector<CapturePoint> points;

        if (cfg.breakpoints_only) {
            for (std::size_t bp_idx : tape.breakpoint_indices()) {
                const auto& bp = std::get<OpBreakpoint>(tape[bp_idx].payload);
                points.push_back({ bp_idx + 1, "bp_" + sanitize_filename(bp.label) });
            }
            if (points.empty() || points.back().step != tape.size()) {
                points.push_back({ tape.size(), "final" });
            }
        } else {
            const std::size_t total = tape.size();
            const std::size_t limit = static_cast<std::size_t>(std::max(1, cfg.max_frames));
            if (total <= limit) {
                for (std::size_t i = 1; i <= total; ++i) {
                    const auto& op = tape[i - 1];
                    std::string tag = op.is_breakpoint()
                        ? ("bp_" + sanitize_filename(std::get<OpBreakpoint>(op.payload).label))
                        : sanitize_filename(op.layer);
                    points.push_back({ i, std::move(tag) });
                }
            } else {
                // 均匀采样 + 保留所有显式断点
                std::vector<std::size_t> steps;
                for (std::size_t k = 1; k <= limit; ++k) {
                    const std::size_t st = std::max<std::size_t>(1, (k * total) / limit);
                    steps.push_back(st);
                }
                for (std::size_t bp_idx : tape.breakpoint_indices()) {
                    steps.push_back(bp_idx + 1);
                }
                std::sort(steps.begin(), steps.end());
                steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
                for (std::size_t st : steps) {
                    const auto& op = tape[st - 1];
                    std::string tag = op.is_breakpoint()
                        ? ("bp_" + sanitize_filename(std::get<OpBreakpoint>(op.payload).label))
                        : sanitize_filename(op.layer);
                    points.push_back({ st, std::move(tag) });
                }
            }
        }

        Canvas canvas(canvas_cfg);
        Painter painter(canvas);
        init_canvas_with_bounds(canvas, full_bounds, cfg.bg_color);

        alib0::Table tbl(alib0::TableConfig::unicode_rounded());
        tbl[0][0] << "Frame";
        tbl[0][1] << "Step";
        tbl[0][2] << "Layer";
        tbl[0][3] << "Event";
        tbl[0][4] << "Output PNG";

        std::size_t executed = 0;
        std::size_t row = 1;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const auto& cp = points[i];
            tape.replay_range(executed, cp.step, canvas, painter);
            executed = cp.step;

            const std::string fname = std::format(
                "{}/frame_{:03}_{:04}_{}.png",
                cfg.frames_dir, i + 1, cp.step, cp.tag
            );
            const bool ok = canvas.save(
                alib0::load_entry(fname, alib0::Reporter::silent()).open(alib0::OpenMode::Write),
                ImageFileFormat::Png,
                SaveOption::Full,
                90,
                rep
            );
            if (!ok) {
                std::fprintf(stderr, "[lua-painter] Failed to export frame %s\n", fname.c_str());
                return false;
            }
            const auto& op = tape[cp.step - 1];
            tbl[row][0] << (i + 1);
            tbl[row][1] << cp.step << "/" << tape.size();
            tbl[row][2] << op.layer;
            tbl[row][3] << op.summary;
            tbl[row][4] << fname;
            ++row;
        }

        std::printf("%s\n", tbl.str().c_str());
        std::printf(
            "[lua-painter] Headless view exported %zu frame(s) (duration=%.2fs, %zu breakpoints) -> %s/\n",
            points.size(), cfg.duration_sec, tape.breakpoint_indices().size(), cfg.frames_dir.c_str()
        );
        return true;
    }

    bool run_interactive_view(
        const StrokeTape& tape,
        const CanvasConfig& canvas_cfg,
        const CanvasBounds& full_bounds,
        const ViewConfig& cfg,
        alib0::Reporter rep
    ) {
        if (cfg.headless) {
            return run_headless_view(tape, canvas_cfg, full_bounds, cfg, rep);
        }

        // 1. 创建 GLFW 窗口（无图形环境时自动回退至 headless 导出）
        GlfwWindow window;
        CreateWindowInfo win_info {};
        win_info.title = "lua-painter — Stroke Playback & Breakpoint Viewer";
        win_info.width = 1280;
        win_info.height = 800;
        win_info.style = WindowStyle::Resizable;

        alib0::Error win_err;
        if (!window.create(win_info, alib0::Reporter(win_err))) {
            std::fprintf(
                stderr,
                "[lua-painter] No GUI display available (%s), falling back to --headless frame export.\n",
                win_err.has_error() ? std::string(win_err.records.front().message).c_str() : "GLFW init failed"
            );
            return run_headless_view(tape, canvas_cfg, full_bounds, cfg, rep);
        }

        // 2. 通过 ave0::RenderProfile 一键构建 Vulkan 环境（自动开启 VK_KHR_swapchain、Dynamic Rendering / Legacy 自适应与 Swapchain 重建）
        ProfileSpec spec {};
        spec.window = &window;
        spec.instance.app_name = "lua-painter";
        spec.swapchain.enable_depth = false;

        RenderProfile profile;
        if (!profile.build(spec, rep)) {
            return false;
        }
        Renderer renderer(profile);

        Sampler sampler;
        SamplerCreateInfo samp_ci {};
        samp_ci.mag_filter = VK_FILTER_NEAREST;
        samp_ci.min_filter = VK_FILTER_LINEAR;
        if (!sampler.create(profile.device(), samp_ci, rep)) {
            return false;
        }

        // 3. 初始化 ImGui (GLFW + Vulkan)，自动匹配 RenderProfile 的 Dynamic Rendering / Legacy RenderPass
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.IniFilename = nullptr;
        ImGui::StyleColorsDark();

        ImGui_ImplGlfw_InitForVulkan(window.glfw_handle(), true);

        const bool use_dyn = profile.device().using_dynamic_rendering();
        const VkFormat color_fmt = profile.swapchain().format();
        VkPipelineRenderingCreateInfo rendering_info {};
        rendering_info.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        rendering_info.colorAttachmentCount = 1;
        rendering_info.pColorAttachmentFormats = &color_fmt;

        ImGui_ImplVulkan_InitInfo vk_info {};
        vk_info.ApiVersion = VK_API_VERSION_1_3;
        vk_info.Instance = profile.instance().handle();
        vk_info.PhysicalDevice = profile.physical_device().handle();
        vk_info.Device = profile.device().handle();
        vk_info.QueueFamily = profile.physical_device().info().indices.graphics.value();
        vk_info.Queue = profile.device().graphics_queue();
        vk_info.DescriptorPoolSize = 32;
        vk_info.MinImageCount = 2;
        vk_info.ImageCount = std::max<u32>(2, profile.swapchain().image_count());
        vk_info.UseDynamicRendering = use_dyn;
        vk_info.CheckVkResultFn = check_vk;
        if (use_dyn) {
            vk_info.PipelineInfoMain.PipelineRenderingCreateInfo = rendering_info;
        } else {
            vk_info.PipelineInfoMain.RenderPass = profile.render_pass().handle();
        }
        ImGui_ImplVulkan_Init(&vk_info);

        const Format canvas_tex_format = is_srgb_swapchain_format(color_fmt)
            ? Format::R8G8B8A8Srgb
            : Format::R8G8B8A8Unorm;

        // 4. 笔触回放状态机
        Canvas view_canvas(canvas_cfg);
        Painter view_painter(view_canvas);
        init_canvas_with_bounds(view_canvas, full_bounds, cfg.bg_color);

        const std::size_t total_ops = tape.size();
        std::size_t current_step = 0;
        std::size_t rendered_step = static_cast<std::size_t>(-1);
        bool playing = (total_ops > 0);
        bool pause_on_bp = cfg.pause_on_breakpoints;
        float duration_sec = static_cast<float>(std::max(0.2, cfg.duration_sec));
        double step_accum = 0.0;
        std::string status_banner = "Playing...";

        // 拖拽进度条或连续回退时在两次重绘间留出 35ms 间隙，保证 UI 流畅响应；松手后立即补齐到精确目标步
        constexpr auto kScrubRefreshGap = std::chrono::milliseconds(35);
        bool timeline_scrubbing = false;
        auto last_upload_done = std::chrono::steady_clock::now() - kScrubRefreshGap;

        // 关键帧快照缓存（加速往回拖拽）；严格受总字节预算限制，超限时不再新增缓存
        struct Keyframe {
            std::size_t step { 0 };
            i32 origin_x { 0 };
            i32 origin_y { 0 };
            Pixels pixels {};
        };
        constexpr std::size_t kKeyframeCacheBudgetBytes = 64ULL * 1024ULL * 1024ULL; // 64 MiB 上限
        constexpr std::size_t kMaxKeyframes = 32;
        std::vector<Keyframe> keyframes;
        std::size_t keyframe_cache_bytes = 0;

        const std::size_t est_frame_bytes = full_bounds.valid
            ? static_cast<std::size_t>(full_bounds.width()) * static_cast<std::size_t>(full_bounds.height()) * 4ULL
            : 0ULL;
        const std::size_t max_kf_slots = (est_frame_bytes > 0 && est_frame_bytes <= kKeyframeCacheBudgetBytes / 2)
            ? std::min<std::size_t>(kMaxKeyframes, kKeyframeCacheBudgetBytes / est_frame_bytes)
            : 0;
        const std::size_t keyframe_stride = (max_kf_slots >= 2 && total_ops >= 64)
            ? std::max<std::size_t>(1, total_ops / max_kf_slots)
            : 0;

        auto maybe_store_keyframe = [&](std::size_t step) {
            if (keyframe_stride == 0 || step == 0 || step >= total_ops) return;
            if (keyframes.size() >= max_kf_slots) return;
            const auto it = std::lower_bound(
                keyframes.begin(), keyframes.end(), step,
                [](const Keyframe& kf, std::size_t s) { return kf.step < s; }
            );
            if (it != keyframes.end() && it->step == step) return;

            const CanvasBounds b = view_canvas.bounds();
            if (!b.valid) return;
            const std::size_t snap_bytes =
                static_cast<std::size_t>(b.width()) * static_cast<std::size_t>(b.height()) * 4ULL;
            if (keyframe_cache_bytes + snap_bytes > kKeyframeCacheBudgetBytes) return;

            Pixels snap = view_canvas.to_pixels(SaveOption::Full, alib0::Reporter::silent());
            if (!snap.valid()) return;
            const std::size_t actual_bytes =
                static_cast<std::size_t>(snap.width()) * static_cast<std::size_t>(snap.height()) *
                static_cast<std::size_t>(snap.channels());
            if (keyframe_cache_bytes + actual_bytes > kKeyframeCacheBudgetBytes) return;

            keyframe_cache_bytes += actual_bytes;
            keyframes.insert(it, Keyframe { step, b.min_x, b.min_y, std::move(snap) });
        };

        auto replay_advance_with_keyframes = [&](std::size_t from, std::size_t to) {
            if (from >= to) return;
            if (keyframe_stride == 0) {
                tape.replay_range(from, to, view_canvas, view_painter);
                return;
            }
            std::size_t cursor = from;
            while (cursor < to) {
                const std::size_t next_kf = ((cursor / keyframe_stride) + 1) * keyframe_stride;
                const std::size_t chunk_end = std::min(to, next_kf);
                tape.replay_range(cursor, chunk_end, view_canvas, view_painter);
                cursor = chunk_end;
                if (cursor == next_kf) {
                    maybe_store_keyframe(cursor);
                }
            }
        };

        Image gpu_canvas;
        VkDescriptorSet canvas_tex_ds = VK_NULL_HANDLE;
        u32 tex_w = 1, tex_h = 1;

        auto upload_current_canvas = [&]() {
            if (rendered_step == current_step) return;
            if (rendered_step == static_cast<std::size_t>(-1) || current_step < rendered_step) {
                std::size_t start_step = 0;
                const auto it = std::upper_bound(
                    keyframes.begin(), keyframes.end(), current_step,
                    [](std::size_t s, const Keyframe& kf) { return s < kf.step; }
                );
                if (it != keyframes.begin()) {
                    const auto& kf = *std::prev(it);
                    view_canvas.clear();
                    (void)view_canvas.blit(kf.origin_x, kf.origin_y, kf.pixels);
                    start_step = kf.step;
                } else {
                    init_canvas_with_bounds(view_canvas, full_bounds, cfg.bg_color);
                }
                replay_advance_with_keyframes(start_step, current_step);
            } else {
                replay_advance_with_keyframes(rendered_step, current_step);
            }
            rendered_step = current_step;

            Pixels px = view_canvas.to_pixels(SaveOption::Full, rep);
            if (!px.valid()) return;

            renderer.wait_idle();
            if (canvas_tex_ds != VK_NULL_HANDLE) {
                ImGui_ImplVulkan_RemoveTexture(canvas_tex_ds);
                canvas_tex_ds = VK_NULL_HANDLE;
            }
            gpu_canvas = Image::from_pixels(
                profile.device(),
                profile.upload_context(),
                px,
                canvas_tex_format,
                rep
            );
            if (gpu_canvas.valid()) {
                tex_w = px.width();
                tex_h = px.height();
                canvas_tex_ds = ImGui_ImplVulkan_AddTexture(
                    sampler.handle(),
                    gpu_canvas.view(),
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                );
            }
            last_upload_done = std::chrono::steady_clock::now();
        };

        upload_current_canvas();

        auto last_time = std::chrono::steady_clock::now();

        while (!window.should_close()) {
            window.poll_events();

            // 窗口尺寸变化或 Swapchain 过期时自动无缝重建
            const WindowExtent fb_now = window.framebuffer_size();
            if (fb_now.empty()) {
                continue;
            }
            const VkExtent2D sc_ext = profile.swapchain().extent();
            if (fb_now.width != sc_ext.width || fb_now.height != sc_ext.height) {
                renderer.mark_swapchain_dirty();
            }
            if (renderer.swapchain_dirty()) {
                (void)renderer.recreate_if_dirty(fb_now, rep);
                continue;
            }

            const auto now = std::chrono::steady_clock::now();
            const double dt = std::chrono::duration<double>(now - last_time).count();
            last_time = now;

            // 自动播放推进（按 duration_sec 均匀分配所有笔触）
            if (playing && current_step < total_ops) {
                const double ops_per_sec = static_cast<double>(std::max<std::size_t>(1, total_ops)) /
                                           std::max<double>(0.1, static_cast<double>(duration_sec));
                step_accum += dt * ops_per_sec;
                while (step_accum >= 1.0 && current_step < total_ops) {
                    step_accum -= 1.0;
                    ++current_step;
                    const auto& op = tape[current_step - 1];
                    if (pause_on_bp && op.is_breakpoint()) {
                        playing = false;
                        step_accum = 0.0;
                        status_banner = std::format("Paused at {}", op.summary);
                        break;
                    }
                }
                if (current_step >= total_ops) {
                    playing = false;
                    status_banner = "Playback complete";
                }
            }

            if (rendered_step != current_step) {
                const bool throttling = timeline_scrubbing
                    || (current_step < rendered_step && ImGui::IsKeyDown(ImGuiKey_LeftArrow));
                const bool gap_ready = (std::chrono::steady_clock::now() - last_upload_done) >= kScrubRefreshGap;
                if (!throttling || gap_ready) {
                    upload_current_canvas();
                }
            }

            // ImGui 帧
            ImGui_ImplVulkan_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();

            // 快捷键
            if (ImGui::IsKeyPressed(ImGuiKey_Space)) {
                if (current_step >= total_ops) {
                    current_step = 0;
                }
                playing = !playing;
                status_banner = playing ? "Playing..." : "Paused";
            }
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) && current_step < total_ops) {
                playing = false;
                ++current_step;
                status_banner = "Stepped forward";
            }
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) && current_step > 0) {
                playing = false;
                --current_step;
                status_banner = "Stepped back";
            }

            // 左侧控制与断点面板
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            const float panel_w = 320.0f;
            ImGui::SetNextWindowPos(vp->WorkPos);
            ImGui::SetNextWindowSize(ImVec2(panel_w, vp->WorkSize.y));
            ImGui::Begin("Playback & Breakpoints", nullptr,
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);

            ImGui::Text("Backend: %.*s (%s)",
                        static_cast<int>(alib0::lua::lua_backend_name().size()),
                        alib0::lua::lua_backend_name().data(),
                        use_dyn ? "DynRender" : "RenderPass");
            ImGui::Text("Step: %zu / %zu", current_step, total_ops);
            if (keyframe_stride > 0) {
                ImGui::Text("Cache: %zu KF (%.1f / %.0f MiB)",
                            keyframes.size(),
                            static_cast<double>(keyframe_cache_bytes) / (1024.0 * 1024.0),
                            static_cast<double>(kKeyframeCacheBudgetBytes) / (1024.0 * 1024.0));
            }
            if (current_step > 0 && current_step <= total_ops) {
                const auto& cur = tape[current_step - 1];
                ImGui::Text("Layer: %s", cur.layer.c_str());
                ImGui::TextWrapped("Op: %s", cur.summary.c_str());
            } else {
                ImGui::Text("Layer: (empty)");
                ImGui::Text("Op: (start)");
            }
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "%s", status_banner.c_str());
            ImGui::Separator();

            if (ImGui::Button(playing ? "Pause (Space)" : "Play (Space)")) {
                if (!playing && current_step >= total_ops) {
                    current_step = 0;
                }
                playing = !playing;
                status_banner = playing ? "Playing..." : "Paused";
            }
            ImGui::SameLine();
            if (ImGui::Button("Restart")) {
                current_step = 0;
                playing = true;
                step_accum = 0.0;
                status_banner = "Restarted";
            }

            if (ImGui::Button("< Prev") && current_step > 0) {
                playing = false;
                --current_step;
            }
            ImGui::SameLine();
            if (ImGui::Button("Next >") && current_step < total_ops) {
                playing = false;
                ++current_step;
            }
            ImGui::SameLine();
            if (ImGui::Button("Next BP")) {
                playing = false;
                for (std::size_t bp_idx : tape.breakpoint_indices()) {
                    if (bp_idx + 1 > current_step) {
                        current_step = bp_idx + 1;
                        status_banner = std::format("Jumped to {}", tape[bp_idx].summary);
                        break;
                    }
                }
            }

            int step_i = static_cast<int>(current_step);
            if (ImGui::SliderInt("Timeline", &step_i, 0, static_cast<int>(total_ops))) {
                playing = false;
                current_step = static_cast<std::size_t>(std::clamp(step_i, 0, static_cast<int>(total_ops)));
            }
            timeline_scrubbing = ImGui::IsItemActive();
            ImGui::SliderFloat("Duration (s)", &duration_sec, 0.5f, 30.0f, "%.1fs");
            ImGui::Checkbox("Pause on Breakpoints", &pause_on_bp);

            if (ImGui::Button("Save Current Frame PNG")) {
                upload_current_canvas();
                const bool ok = view_canvas.save(
                    alib0::load_entry(cfg.save_path, alib0::Reporter::silent()).open(alib0::OpenMode::Write),
                    ImageFileFormat::Png,
                    SaveOption::Full,
                    90,
                    rep
                );
                status_banner = ok ? ("Saved -> " + cfg.save_path) : "Save failed!";
            }

            ImGui::Separator();
            ImGui::Text("Breakpoints (%zu):", tape.breakpoint_indices().size());
            ImGui::BeginChild("bp_list", ImVec2(0, 0), true);
            for (std::size_t i = 0; i < tape.breakpoint_indices().size(); ++i) {
                const std::size_t bp_idx = tape.breakpoint_indices()[i];
                const auto& op = tape[bp_idx];
                const bool selected = (current_step == bp_idx + 1);
                const std::string item = std::format("#{:03} {} ({})", bp_idx + 1, op.summary, op.layer);
                if (ImGui::Selectable(item.c_str(), selected)) {
                    playing = false;
                    current_step = bp_idx + 1;
                    status_banner = std::format("Jumped to {}", op.summary);
                }
            }
            ImGui::EndChild();
            ImGui::End();

            // 右侧画布预览窗口
            ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + panel_w, vp->WorkPos.y));
            ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x - panel_w, vp->WorkSize.y));
            ImGui::Begin("Canvas Preview", nullptr,
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
            if (canvas_tex_ds != VK_NULL_HANDLE) {
                const ImVec2 avail = ImGui::GetContentRegionAvail();
                const float sx = avail.x / static_cast<float>(std::max<u32>(1, tex_w));
                const float sy = avail.y / static_cast<float>(std::max<u32>(1, tex_h));
                const float scale = std::min(sx, sy);
                const ImVec2 draw_sz(static_cast<float>(tex_w) * scale, static_cast<float>(tex_h) * scale);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (avail.x - draw_sz.x) * 0.5f));
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(0.0f, (avail.y - draw_sz.y) * 0.5f));
                ImGui::Image(reinterpret_cast<ImTextureID>(canvas_tex_ds), draw_sz);
            }
            ImGui::End();

            ImGui::Render();

            // 通过 ave0::Renderer + FrameRecorder 提交与呈现
            if (auto frame = renderer.acquire_frame()) {
                frame.begin(0.06f, 0.08f, 0.13f, 1.0f);
                ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), frame.cmd());
                frame.end();
            }
        }

        renderer.wait_idle();
        if (canvas_tex_ds != VK_NULL_HANDLE) {
            ImGui_ImplVulkan_RemoveTexture(canvas_tex_ds);
        }
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        return true;
    }

} // namespace lua_painter

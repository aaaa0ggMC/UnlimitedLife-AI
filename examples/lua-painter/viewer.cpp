#include "viewer.h"

#include <alib0/extra/table.h>
#include <alib0/io.h>
#include <alib0/lua/compat.h>
#include <ave0/render.h>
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

        // 2. 初始化 ave0 Vulkan 管线（Instance -> Surface -> PhysicalDevice -> Device -> Swapchain -> RenderPass）
        Instance instance;
        InstanceCreateInfo inst_ci {};
        inst_ci.app_name = "lua-painter";
        inst_ci.extensions = window.required_instance_extensions();
        if (!instance.create(inst_ci, rep)) return false;

        Surface surface;
        if (!surface.create(instance, window, rep)) return false;

        auto phys_opt = PhysicalDevice::select_best(instance, &surface, rep);
        if (!phys_opt.has_value()) return false;
        PhysicalDevice phys = std::move(*phys_opt);

        Device device;
        DeviceCreateInfo dev_ci {};
        if (!device.create(instance, phys, dev_ci, rep)) return false;

        auto fb_ext = window.framebuffer_size();
        Swapchain swapchain;
        SwapchainCreateInfo sc_ci {};
        sc_ci.desired_extent = VkExtent2D { fb_ext.width, fb_ext.height };
        if (!swapchain.create(device, surface, sc_ci, rep)) return false;

        RenderPass render_pass;
        RenderPassCreateInfo rp_ci {};
        rp_ci.color_format = swapchain.format();
        if (!render_pass.create(device, rp_ci, rep)) return false;

        std::vector<Framebuffer> framebuffers;
        auto build_framebuffers = [&]() -> bool {
            framebuffers.clear();
            framebuffers.resize(swapchain.image_count());
            for (u32 i = 0; i < swapchain.image_count(); ++i) {
                const VkImageView view = swapchain.views()[i].handle();
                if (!framebuffers[i].create(device, render_pass.handle(), { &view, 1 }, swapchain.extent(), 1, rep)) {
                    return false;
                }
            }
            return true;
        };
        if (!build_framebuffers()) return false;

        CommandPool cmd_pool;
        CommandPoolCreateInfo cp_ci {};
        cp_ci.queue_family_index = phys.info().indices.graphics.value();
        if (!cmd_pool.create(device, cp_ci, rep)) return false;

        const u32 frames_in_flight = ave0_default_frames_in_flight;
        auto cmd_buffers = cmd_pool.allocate(frames_in_flight, VK_COMMAND_BUFFER_LEVEL_PRIMARY, rep);
        if (cmd_buffers.size() != frames_in_flight) return false;

        SyncObjects sync;
        if (!sync.create(device, frames_in_flight, swapchain.image_count(), rep)) return false;

        UploadContext upload;
        if (!upload.create(device, rep)) return false;

        Sampler sampler;
        SamplerCreateInfo samp_ci {};
        samp_ci.mag_filter = VK_FILTER_NEAREST;
        samp_ci.min_filter = VK_FILTER_LINEAR;
        if (!sampler.create(device, samp_ci, rep)) return false;

        // 3. 初始化 ImGui (GLFW + Vulkan)
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.IniFilename = nullptr;
        ImGui::StyleColorsDark();

        ImGui_ImplGlfw_InitForVulkan(window.glfw_handle(), true);

        ImGui_ImplVulkan_InitInfo vk_info {};
        vk_info.ApiVersion = VK_API_VERSION_1_3;
        vk_info.Instance = instance.handle();
        vk_info.PhysicalDevice = phys.handle();
        vk_info.Device = device.handle();
        vk_info.QueueFamily = phys.info().indices.graphics.value();
        vk_info.Queue = device.graphics_queue();
        vk_info.DescriptorPoolSize = 32;
        vk_info.MinImageCount = 2;
        vk_info.ImageCount = std::max<u32>(2, swapchain.image_count());
        vk_info.UseDynamicRendering = false;
        vk_info.PipelineInfoMain.RenderPass = render_pass.handle();
        vk_info.CheckVkResultFn = check_vk;
        ImGui_ImplVulkan_Init(&vk_info);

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

        Image gpu_canvas;
        VkDescriptorSet canvas_tex_ds = VK_NULL_HANDLE;
        u32 tex_w = 1, tex_h = 1;

        auto upload_current_canvas = [&]() {
            if (rendered_step == current_step) return;
            if (rendered_step == static_cast<std::size_t>(-1) || current_step < rendered_step) {
                init_canvas_with_bounds(view_canvas, full_bounds, cfg.bg_color);
                tape.replay_range(0, current_step, view_canvas, view_painter);
            } else {
                tape.replay_range(rendered_step, current_step, view_canvas, view_painter);
            }
            rendered_step = current_step;

            Pixels px = view_canvas.to_pixels(SaveOption::Full, rep);
            if (!px.valid()) return;

            vkDeviceWaitIdle(device.handle());
            if (canvas_tex_ds != VK_NULL_HANDLE) {
                ImGui_ImplVulkan_RemoveTexture(canvas_tex_ds);
                canvas_tex_ds = VK_NULL_HANDLE;
            }
            gpu_canvas = Image::from_pixels(device, upload, px, Format::R8G8B8A8Unorm, rep);
            if (gpu_canvas.valid()) {
                tex_w = px.width();
                tex_h = px.height();
                canvas_tex_ds = ImGui_ImplVulkan_AddTexture(
                    sampler.handle(),
                    gpu_canvas.view(),
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                );
            }
        };

        upload_current_canvas();

        u32 frame_idx = 0;
        auto last_time = std::chrono::steady_clock::now();

        while (!window.should_close()) {
            window.poll_events();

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

            upload_current_canvas();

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

            ImGui::Text("Backend: %.*s",
                        static_cast<int>(alib0::lua::lua_backend_name().size()),
                        alib0::lua::lua_backend_name().data());
            ImGui::Text("Step: %zu / %zu", current_step, total_ops);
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
            ImGui::SliderFloat("Duration (s)", &duration_sec, 0.5f, 30.0f, "%.1fs");
            ImGui::Checkbox("Pause on Breakpoints", &pause_on_bp);

            if (ImGui::Button("Save Current Frame PNG")) {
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

            // Vulkan 提交帧
            if (!sync.wait_frame(frame_idx, UINT64_MAX, rep)) break;
            u32 image_index = 0;
            const VkResult acq = vkAcquireNextImageKHR(
                device.handle(),
                swapchain.handle(),
                UINT64_MAX,
                sync.frame(frame_idx).image_available,
                VK_NULL_HANDLE,
                &image_index
            );
            if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
                vkDeviceWaitIdle(device.handle());
                auto ext_now = window.framebuffer_size();
                if (ext_now.width > 0 && ext_now.height > 0) {
                    sc_ci.desired_extent = VkExtent2D { ext_now.width, ext_now.height };
                    sc_ci.old_swapchain = swapchain.handle();
                    Swapchain next_sc;
                    if (next_sc.create(device, surface, sc_ci, rep)) {
                        swapchain = std::move(next_sc);
                        (void)sync.resize_swapchain_images(swapchain.image_count(), rep);
                        (void)build_framebuffers();
                    }
                }
                continue;
            }
            if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) break;

            (void)sync.wait_image_in_flight(image_index, frame_idx, UINT64_MAX, rep);
            (void)sync.reset_frame(frame_idx, rep);

            VkCommandBuffer cmd = cmd_buffers[frame_idx];
            vkResetCommandBuffer(cmd, 0);
            VkCommandBufferBeginInfo bi {};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkBeginCommandBuffer(cmd, &bi);

            VkClearValue clear_val {};
            clear_val.color = { { 0.06f, 0.08f, 0.13f, 1.0f } };
            VkRenderPassBeginInfo rpbi {};
            rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            rpbi.renderPass = render_pass.handle();
            rpbi.framebuffer = framebuffers[image_index].handle();
            rpbi.renderArea.extent = swapchain.extent();
            rpbi.clearValueCount = 1;
            rpbi.pClearValues = &clear_val;
            vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

            ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);

            vkCmdEndRenderPass(cmd);
            vkEndCommandBuffer(cmd);

            const VkSemaphore wait_sem = sync.frame(frame_idx).image_available;
            const VkSemaphore sig_sem = sync.render_finished(image_index);
            const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            VkSubmitInfo si {};
            si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.waitSemaphoreCount = 1;
            si.pWaitSemaphores = &wait_sem;
            si.pWaitDstStageMask = &wait_stage;
            si.commandBufferCount = 1;
            si.pCommandBuffers = &cmd;
            si.signalSemaphoreCount = 1;
            si.pSignalSemaphores = &sig_sem;
            vkQueueSubmit(device.graphics_queue(), 1, &si, sync.frame(frame_idx).in_flight);

            const VkSwapchainKHR sc_handle = swapchain.handle();
            VkPresentInfoKHR pi {};
            pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
            pi.waitSemaphoreCount = 1;
            pi.pWaitSemaphores = &sig_sem;
            pi.swapchainCount = 1;
            pi.pSwapchains = &sc_handle;
            pi.pImageIndices = &image_index;
            vkQueuePresentKHR(device.present_queue(), &pi);

            frame_idx = (frame_idx + 1) % frames_in_flight;
        }

        vkDeviceWaitIdle(device.handle());
        if (canvas_tex_ds != VK_NULL_HANDLE) {
            ImGui_ImplVulkan_RemoveTexture(canvas_tex_ds);
        }
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        return true;
    }

} // namespace lua_painter

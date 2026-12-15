#include "fog_engine.h"

#include <alib0/clock.h>
#include <alib0/log.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <imgui.h>
#if !defined(__ANDROID__)
#include <imgui_impl_glfw.h>
#endif
#include <imgui_impl_vulkan.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string>

namespace fog0 {

namespace {

    void require_ok(bool cond, std::string_view msg) {
        if (!cond) throw std::runtime_error(std::string(msg));
    }

    [[nodiscard]] glm::quat camera_quat(ave0::f32 yaw_deg, ave0::f32 pitch_deg) noexcept {
        return glm::angleAxis(glm::radians(yaw_deg), ave0::vec3(0.0f, 1.0f, 0.0f))
             * glm::angleAxis(glm::radians(pitch_deg), ave0::vec3(1.0f, 0.0f, 0.0f));
    }

} // namespace

int run_interactive(
    std::string_view assets_dir,
    ave0::u32 width,
    ave0::u32 height,
    bool enable_validation
) {
#if defined(__ANDROID__)
    (void)assets_dir; (void)width; (void)height; (void)enable_validation;
    std::cerr << "[fog0] Interactive GLFW window is desktop-only.\n";
    return 1;
#else
    try {
        alib0::LogSystemConfig log_cfg {};
        log_cfg.consumer_count = 0; // 同步直出，保证控制台日志即时刷新不丢失
        alib0::LogSystem log_sys(log_cfg);
        log_sys.add_mod<alib0::ConsoleTarget>("console");
        alib0::Logger lg(log_sys, "Fog");

        ave0::Context ctx;
        ave0::Error err;
        ave0::Reporter rep(err);

        ave0::GlfwWindow window;
        require_ok(window.create(ave0::CreateWindowInfo {
            .ctx    = &ctx,
            .title  = "Fog Simulation",
            .width  = width,
            .height = height,
            .style  = ave0::WindowStyle::Resizable
        }, rep), "Failed to create GLFW window");

        ave0::Input input;
        window.bind_input(&input);

        bool framebuffer_resized = false;
        window.on_resize([&](ave0::u32, ave0::u32) { framebuffer_resized = true; });

        ave0::ProfileSpec spec {};
        spec.ctx = &ctx;
        spec.window = &window;
        spec.instance.app_name = "fog";
        spec.instance.enable_validation = enable_validation;
        spec.swapchain.enable_depth = true;
        spec.swapchain.image_usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

        ave0::RenderProfile profile;
        require_ok(profile.build(spec, rep), "RenderProfile::build failed");
        lg(alib0::LogLevel::Info) << "RenderProfile Build Report:\n" << profile.report().to_table() << alib0::endlog;

        const auto& dev = profile.device();
        const bool use_dyn = dev.using_dynamic_rendering();
        const VkFormat color_fmt = profile.swapchain().format();
        const VkFormat depth_fmt = profile.depth_image().format();

        FogEngine engine;
        require_ok(engine.init(profile, assets_dir, color_fmt, depth_fmt,
            use_dyn ? VK_NULL_HANDLE : profile.render_pass().handle(), rep),
            "FogEngine::init failed");

        lg(alib0::LogLevel::Info) << "Scene ready: " << engine.opaque_count() << " opaque cubes, "
            << engine.water_count() << " water cubes, dragon=" << (engine.has_dragon() ? "loaded" : "none")
            << ", point lights=" << engine.scene.lights.size() << alib0::endlog;

        // Initialize ImGui (with Chinese font wqy-microhei.ttf if present)
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGui::StyleColorsDark();
        ImGuiIO& io = ImGui::GetIO();
        const std::string font_path = std::format("{}/test_data/wqy-microhei.ttf", assets_dir);
        if (std::filesystem::exists(font_path)) {
            io.Fonts->AddFontFromFileTTF(font_path.c_str(), 17.0f, nullptr, io.Fonts->GetGlyphRangesChineseFull());
        }
        ImGui_ImplGlfw_InitForVulkan(window.glfw_handle(), true);

        VkPipelineRenderingCreateInfo imgui_dyn {};
        imgui_dyn.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        imgui_dyn.colorAttachmentCount    = 1;
        imgui_dyn.pColorAttachmentFormats = &color_fmt;
        imgui_dyn.depthAttachmentFormat   = depth_fmt;

        ImGui_ImplVulkan_InitInfo vk_ui {};
        vk_ui.ApiVersion          = profile.instance().api_version().to_vk();
        vk_ui.Instance            = profile.instance().handle();
        vk_ui.PhysicalDevice      = profile.physical_device().handle();
        vk_ui.Device              = dev.handle();
        vk_ui.QueueFamily         = dev.queue_families().graphics.value_or(0);
        vk_ui.Queue               = dev.graphics_queue();
        vk_ui.DescriptorPoolSize  = 32;
        vk_ui.MinImageCount       = 2;
        vk_ui.ImageCount          = std::max<ave0::u32>(2, profile.swapchain().image_count());
        vk_ui.UseDynamicRendering = use_dyn;
        if (use_dyn) vk_ui.PipelineInfoMain.PipelineRenderingCreateInfo = imgui_dyn;
        else         vk_ui.PipelineInfoMain.RenderPass = profile.render_pass().handle();
        require_ok(ImGui_ImplVulkan_Init(&vk_ui), "ImGui_ImplVulkan_Init failed");

        struct ImGuiGuard {
            const ave0::Device* d;
            ~ImGuiGuard() {
                if (d) d->wait_idle();
                ImGui_ImplVulkan_Shutdown();
                ImGui_ImplGlfw_Shutdown();
                ImGui::DestroyContext();
            }
        } imgui_guard { &dev };

        // Exact original Fog camera starting pose
        ave0::vec3 cam_pos(10.0f, 8.0f, 14.0f);
        ave0::f32 cam_yaw   = 30.0f;
        ave0::f32 cam_pitch = -22.0f;
        bool ui_visible = true;

        ave0::FPSDetective fps;
        fps.start();
        alib0::Clock frame_clock(true);
        ave0::f64 prev_ms = 0.0;
        ave0::u32 frame_idx = 0;
        FogGpuTimings gpu_ms {};

        lg(alib0::LogLevel::Info) << "Controls: M lock cursor, WASD move, Space/E up, Shift/Q down, F1 toggle UI, ESC quit." << alib0::endlog;

        while (!window.should_close()) {
            window.poll_events();
            if (window.should_close()) break;

            const ave0::f64 now_ms = frame_clock.now().first;
            const ave0::f32 dt = std::clamp(static_cast<ave0::f32>((now_ms - prev_ms) * 0.001), 0.0001f, 0.1f);
            prev_ms = now_ms;
            const ave0::f32 time_sec = static_cast<ave0::f32>(now_ms * 0.001);

            if (input.is_key_just_pressed(ave0::KeyCode::Escape)) break;
            if (input.is_key_just_pressed(ave0::KeyCode::F1)) ui_visible = !ui_visible;
            if (input.is_key_just_pressed(ave0::KeyCode::M)) {
                const bool lock = (window.cursor_mode() != ave0::CursorMode::Disabled);
                window.set_cursor_mode(lock ? ave0::CursorMode::Disabled : ave0::CursorMode::Normal);
            }

            if (window.cursor_mode() == ave0::CursorMode::Disabled) {
                const auto md = input.mouse_delta();
                cam_yaw   -= md.x * 0.065f;
                cam_pitch = std::clamp(cam_pitch - md.y * 0.065f, -89.0f, 89.0f);
            }

            const glm::quat rot = camera_quat(cam_yaw, cam_pitch);
            const ave0::vec3 forward = rot * ave0::vec3(0.0f, 0.0f, -1.0f);
            const ave0::vec3 right   = rot * ave0::vec3(1.0f, 0.0f, 0.0f);
            if (!ImGui::GetIO().WantCaptureKeyboard) {
                ave0::vec3 move(0.0f);
                if (input.is_key_down(ave0::KeyCode::W)) move += forward;
                if (input.is_key_down(ave0::KeyCode::S)) move -= forward;
                if (input.is_key_down(ave0::KeyCode::D)) move += right;
                if (input.is_key_down(ave0::KeyCode::A)) move -= right;
                if (glm::dot(move, move) > 0.0f) move = glm::normalize(move);
                if (input.is_key_down(ave0::KeyCode::Space) || input.is_key_down(ave0::KeyCode::E)) move.y += 1.0f;
                if (input.is_key_down(ave0::KeyCode::LeftShift) || input.is_key_down(ave0::KeyCode::RightShift) || input.is_key_down(ave0::KeyCode::Q)) move.y -= 1.0f;
                cam_pos += move * (6.0f * dt);
            }
            input.end_frame();

            // Build Chinese ImGui UI
            ImGui_ImplVulkan_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
            if (ui_visible) {
                ImGui::SetNextWindowPos(ImVec2(14, 14), ImGuiCond_FirstUseEver);
                ImGui::SetNextWindowSize(ImVec2(370, 560), ImGuiCond_FirstUseEver);
                if (ImGui::Begin("Fog Simulation · AVE0 控制台")) {
                    auto& s = engine.settings;
                    ImGui::Text("GPU: %s", profile.physical_device().info().device_name().data());
                    ImGui::Text("FPS: %.1f (%.2f ms) | GPU: %.2f ms",
                        io.Framerate, 1000.0f / std::max(io.Framerate, 0.001f), gpu_ms.total_ms);
                    ImGui::Text("  Shadow %.2f ms | Froxel %.2f ms | Main %.2f ms",
                        gpu_ms.shadows_ms, gpu_ms.froxel_ms, gpu_ms.main_ms);
                    ImGui::Text("场景: %u 方块 + %u 水面 | 龙: %s | 点光: %zu",
                        engine.opaque_count(), engine.water_count(),
                        engine.has_dragon() ? "已加载" : "未加载", engine.scene.lights.size());
                    ImGui::Separator();

                    if (ImGui::BeginCombo("场景预设", preset_name(s.active_preset))) {
                        for (int i = 0; i < scene_preset_count; ++i) {
                            const bool sel = (s.active_preset == i);
                            if (ImGui::Selectable(preset_name(i), sel)) engine.apply_preset(i);
                            if (sel) ImGui::SetItemDefaultFocus();
                        }
                        ImGui::EndCombo();
                    }

                    if (ImGui::CollapsingHeader("全局雾与大气", ImGuiTreeNodeFlags_DefaultOpen)) {
                        ImGui::SliderFloat("基础密度", &s.density, 0.0f, 0.15f, "%.4f");
                        ImGui::SliderFloat("近地雾密度", &s.mist_density, 0.0f, 0.20f, "%.4f");
                        ImGui::SliderFloat("高度衰减", &s.height_falloff, 0.05f, 2.0f);
                        ImGui::SliderFloat("噪声扰动", &s.noise_amount, 0.0f, 1.0f);
                        ImGui::ColorEdit3("雾颜色", &s.fog_color.x);
                    }
                    if (ImGui::CollapsingHeader("Froxel 体积与阴影", ImGuiTreeNodeFlags_DefaultOpen)) {
                        ImGui::SliderFloat("各向异性 g", &s.anisotropy, -0.85f, 0.85f);
                        ImGui::SliderFloat("散射反照率", &s.scattering_albedo, 0.1f, 1.0f);
                        ImGui::Checkbox("时间重投影 (Temporal)", &s.temporal);
                        ImGui::Checkbox("太阳阴影 (2048)", &s.shadows);
                        ImGui::Checkbox("局部点光源", &s.local_lights_enabled);
                        ImGui::SameLine();
                        ImGui::Checkbox("点光阴影", &s.point_shadows_enabled);
                        constexpr const char* dbg_modes[] = { "0 · 完整合成", "1 · 透射率 T", "2 · 体积散射", "3 · 太阳阴影" };
                        ImGui::Combo("调试视图", &s.debug, dbg_modes, 4);
                    }
                    if (ImGui::CollapsingHeader("光照、曝光与风效")) {
                        ImGui::SliderFloat3("太阳方向", &s.sun_direction.x, -1.0f, 1.0f);
                        ImGui::ColorEdit3("太阳颜色", &s.sun_color.x);
                        ImGui::SliderFloat("环境光", &s.ambient, 0.0f, 1.0f);
                        ImGui::SliderFloat("曝光 EV", &s.exposure_ev, -3.0f, 3.0f);
                        ImGui::Checkbox("ACES 色调映射", &s.tone_mapping);
                        ImGui::SliderFloat("树叶风速", &s.surface_wind, 0.0f, 3.0f);
                        ImGui::SliderFloat("水面波纹", &s.water_normal, 0.0f, 3.0f);
                    }
                    ImGui::Separator();
                    ImGui::TextDisabled("M: 锁鼠标 | WASD+Space/Shift | F1: UI | ESC: 退出");
                }
                ImGui::End();
            }
            ImGui::Render();

            const auto& sync = profile.sync().frame(frame_idx);
            (void)profile.sync().wait_frame(frame_idx, UINT64_MAX, rep);
            engine.read_gpu_timings(gpu_ms);

            ave0::u32 img_idx = 0;
            const VkResult acq = vkAcquireNextImageKHR(
                dev.handle(), profile.swapchain().handle(), UINT64_MAX,
                sync.image_available, VK_NULL_HANDLE, &img_idx
            );
            if (acq == VK_ERROR_OUT_OF_DATE_KHR || framebuffer_resized) {
                framebuffer_resized = false;
                const auto ext = window.framebuffer_size();
                if (!ext.empty()) {
                    (void)profile.recreate_swapchain(ext, rep);
                    engine.reset_temporal_history();
                }
                continue;
            }
            if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) continue;
            (void)profile.sync().reset_frame(frame_idx, rep);

            const auto ext = profile.swapchain().extent();
            const ave0::mat4 view = glm::lookAt(cam_pos, cam_pos + forward, rot * ave0::vec3(0.0f, 1.0f, 0.0f));
            ave0::mat4 proj = glm::perspective(glm::radians(60.0f),
                static_cast<ave0::f32>(ext.width) / static_cast<ave0::f32>(std::max(ext.height, 1u)), 0.1f, 300.0f);
            proj[1][1] *= -1.0f;

            const VkCommandBuffer cmd = profile.command_buffers()[frame_idx];
            vkResetCommandBuffer(cmd, 0);
            VkCommandBufferBeginInfo bi {};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            vkBeginCommandBuffer(cmd, &bi);

            engine.record_frame(
                cmd,
                profile.swapchain().images()[img_idx],
                profile.swapchain().views()[img_idx].handle(),
                profile.depth_image().handle(),
                profile.depth_image().view(),
                use_dyn ? VK_NULL_HANDLE : profile.framebuffers()[img_idx].handle(),
                ext,
                cam_pos, view, proj, time_sec, dt,
                false, // swapchain is B8G8R8A8_SRGB
                true,  // transition to PRESENT_SRC_KHR
                [](VkCommandBuffer c) { ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), c); }
            );
            vkEndCommandBuffer(cmd);

            const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            VkSubmitInfo si {};
            si.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.waitSemaphoreCount   = 1;
            si.pWaitSemaphores      = &sync.image_available;
            si.pWaitDstStageMask    = &wait_stage;
            si.commandBufferCount   = 1;
            si.pCommandBuffers      = &cmd;
            si.signalSemaphoreCount = 1;
            si.pSignalSemaphores    = &sync.render_finished;
            vkQueueSubmit(dev.graphics_queue(), 1, &si, sync.in_flight);

            const VkSwapchainKHR sc = profile.swapchain().handle();
            VkPresentInfoKHR pi {};
            pi.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
            pi.waitSemaphoreCount = 1;
            pi.pWaitSemaphores    = &sync.render_finished;
            pi.swapchainCount     = 1;
            pi.pSwapchains        = &sc;
            pi.pImageIndices      = &img_idx;
            const VkResult pres = vkQueuePresentKHR(dev.present_queue(), &pi);
            if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR || framebuffer_resized) {
                framebuffer_resized = false;
                const auto cur_ext = window.framebuffer_size();
                if (!cur_ext.empty()) {
                    (void)profile.recreate_swapchain(cur_ext, rep);
                    engine.reset_temporal_history();
                }
            }

            frame_idx = (frame_idx + 1) % profile.sync().frame_count();
            (void)fps.next_frame();
        }

        dev.wait_idle();
        lg(alib0::LogLevel::Info) << "\n" << fps.calc().to_table() << alib0::endlog;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[fog0] Interactive FAIL: " << e.what() << "\n";
        return 1;
    }
#endif
}

} // namespace fog0

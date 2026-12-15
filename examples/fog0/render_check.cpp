#include "fog_engine.h"

#include <alib0/log.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

#include <algorithm>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string>

namespace fog0 {

namespace {

    void require_ok(bool cond, std::string_view msg) {
        if (!cond) throw std::runtime_error(std::string(msg));
    }

} // namespace

int run_render_check(
    std::string_view assets_dir,
    std::string_view out_png,
    ave0::u32 width,
    ave0::u32 height,
    bool enable_validation
) {
    try {
        alib0::LogSystemConfig log_cfg {};
        log_cfg.consumer_count = 0;
        alib0::LogSystem log_sys(log_cfg);
        log_sys.add_mod<alib0::ConsoleTarget>("console");
        alib0::Logger lg(log_sys, "Fog");

        ave0::Context ctx;
        ave0::RenderProfile profile;
        ave0::Error err;
        ave0::Reporter rep(err);

        require_ok(profile.build_headless(&ctx, enable_validation, rep),
            "RenderProfile::build_headless failed");
        require_ok(profile.device().using_dynamic_rendering(),
            "Offscreen render-check requires Dynamic Rendering");

        lg(alib0::LogLevel::Info) << "RenderProfile Build Report:\n" << profile.report().to_table() << alib0::endlog;

        const auto& dev = profile.device();

        ave0::Image color_img, depth_img;
        require_ok(color_img.create(dev, ave0::ImageCreateInfo {
            .width  = width,
            .height = height,
            .format = VK_FORMAT_R8G8B8A8_UNORM,
            .usage  = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
        }, rep), "Cannot create offscreen color image");
        depth_img = ave0::Image::create_depth(dev, width, height, VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_1_BIT, rep);
        require_ok(depth_img.valid(), "Cannot create offscreen depth image");

        FogEngine engine;
        require_ok(engine.init(profile, assets_dir, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT, VK_NULL_HANDLE, rep),
            "FogEngine::init failed");

        const VkDeviceSize readback_bytes = VkDeviceSize(width) * height * 4;
        auto readback = ave0::Buffer::create_storage(dev, readback_bytes, ave0::MemoryUsage::GpuToCpu, rep);
        require_ok(readback.valid(), "Cannot create readback buffer");

        // Exact original Fog camera starting pose: (10, 8, 14), yaw=30, pitch=-22
        const ave0::vec3 cam_pos(10.0f, 8.0f, 14.0f);
        const glm::quat rot = glm::angleAxis(glm::radians(30.0f), ave0::vec3(0.0f, 1.0f, 0.0f))
                             * glm::angleAxis(glm::radians(-22.0f), ave0::vec3(1.0f, 0.0f, 0.0f));
        const ave0::vec3 forward = rot * ave0::vec3(0.0f, 0.0f, -1.0f);
        const ave0::vec3 up      = rot * ave0::vec3(0.0f, 1.0f, 0.0f);
        const ave0::mat4 view = glm::lookAt(cam_pos, cam_pos + forward, up);
        ave0::mat4 proj = glm::perspective(glm::radians(60.0f),
            static_cast<ave0::f32>(width) / static_cast<ave0::f32>(height), 0.1f, 300.0f);
        proj[1][1] *= -1.0f;

        require_ok(profile.upload_context().submit_immediate([&](VkCommandBuffer cmd) {
            engine.record_frame(
                cmd,
                color_img.handle(), color_img.view(),
                depth_img.handle(), depth_img.view(),
                VK_NULL_HANDLE,
                { width, height },
                cam_pos, view, proj,
                1.0f, 1.0f / 60.0f,
                true,  // manual sRGB encoding for UNORM PNG readback
                false  // keep in COLOR_ATTACHMENT_OPTIMAL before copy
            );

            ave0::UploadContext::cmd_transition_image_layout(cmd, color_img.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            VkBufferImageCopy region {};
            region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            region.imageExtent      = { width, height, 1 };
            vkCmdCopyImageToBuffer(cmd, color_img.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                readback.handle(), 1, &region);
            ave0::UploadContext::cmd_memory_barrier(cmd,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
        }, rep), "Offscreen frame submission failed");

        FogGpuTimings timing {};
        engine.read_gpu_timings(timing);

        require_ok(readback.invalidate(0, VK_WHOLE_SIZE, rep), "readback invalidate failed");
        const auto* px = static_cast<const ave0::u8*>(readback.mapped_data());
        require_ok(px != nullptr, "readback not mapped");

        if (!out_png.empty()) {
            std::vector<ave0::u8> opaque(px, px + ave0::usize(width) * height * 4);
            for (ave0::usize i = 3; i < opaque.size(); i += 4) opaque[i] = 255;
            require_ok(stbi_write_png(std::string(out_png).c_str(),
                static_cast<int>(width), static_cast<int>(height), 4, opaque.data(), static_cast<int>(width * 4)) != 0,
                "stbi_write_png failed");
        }

        lg(alib0::LogLevel::Info) << std::format(
            "Full Scene Offscreen Render PASS ({}x{} on {}): Shadows={:.3f}ms | Froxel={:.3f}ms | Main={:.3f}ms | Total={:.3f}ms | Out={}",
            width, height, profile.physical_device().info().device_name(),
            timing.shadows_ms, timing.froxel_ms, timing.main_ms, timing.total_ms, out_png
        ) << alib0::endlog;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[fog0] Offscreen Render FAIL: " << e.what() << "\n";
        return 1;
    }
}

} // namespace fog0

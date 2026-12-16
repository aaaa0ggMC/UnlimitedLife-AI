/**
 * @file app_capture.cpp
 * @brief 答辩吉祥物截帧：固定机位渲染 dragon，透明背景，交换链图像读回 TGA。
 * @version 5.0
 * @date 2026-10-27
 */
#include "app.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using enum alib0::LogLevel;

namespace {

/// TGA 2.0：32 位 BGRA、top-left origin（描述符 0x28），PIL 可直接读。
[[nodiscard]] bool write_tga(const std::string& path, std::uint32_t width, std::uint32_t height,
                             const std::uint8_t* pixels, bool source_rgba) {
    std::ofstream file(path, std::ios::binary);
    if(!file) return false;
    std::uint8_t header[18] {
        0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        static_cast<std::uint8_t>(width & 0xff), static_cast<std::uint8_t>((width >> 8) & 0xff),
        static_cast<std::uint8_t>(height & 0xff), static_cast<std::uint8_t>((height >> 8) & 0xff),
        32, 0x28,
    };
    file.write(reinterpret_cast<const char*>(header), sizeof(header));
    if(source_rgba) {
        std::vector<std::uint8_t> row(width * 4);
        for(std::uint32_t y = 0; y < height; ++y) {
            const std::uint8_t* src = pixels + static_cast<std::size_t>(y) * width * 4;
            for(std::uint32_t x = 0; x < width; ++x) {
                row[x * 4 + 0] = src[x * 4 + 2];
                row[x * 4 + 1] = src[x * 4 + 1];
                row[x * 4 + 2] = src[x * 4 + 0];
                row[x * 4 + 3] = src[x * 4 + 3];
            }
            file.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
        }
    } else {
        file.write(reinterpret_cast<const char*>(pixels),
            static_cast<std::streamsize>(static_cast<std::size_t>(width) * height * 4));
    }
    return static_cast<bool>(file);
}

} // namespace

void App::setup_mascot_camera() {
    auto& transform = camera.transform();
    const float orbit = glm::radians(mascot.orbit_deg);
    const float elevation = glm::radians(mascot.elevation_deg);
    // eye - target：水平环绕 + 抬升；相机看向 target。
    const glm::vec3 offset {
        std::sin(orbit) * std::cos(elevation),
        std::sin(elevation),
        std::cos(orbit) * std::cos(elevation),
    };
    transform.position = mascot.target + offset * std::max(mascot.distance, 0.5f);
    const glm::vec3 view = -offset;
    const float pitch = glm::degrees(std::asin(std::clamp(view.y, -1.0f, 1.0f)));
    const float yaw = glm::degrees(std::atan2(-view.x, -view.z));
    camera.tilt().yaw_deg = yaw;
    camera.tilt().pitch_deg = pitch;
    transform.set_yaw_pitch(yaw, pitch);
    camera.projection().fov_rad = glm::radians(std::clamp(mascot.fov_deg, 12.0f, 90.0f));
    camera.projection().far_plane = 300.0f;

    // 主光相对相机固定：左上方偏后，避免环绕到逆光时整个龙变黑。
    auto& light = *sunlight_ref;
    const glm::vec3 camera_right = glm::normalize(glm::cross(view, glm::vec3(0.0f, 1.0f, 0.0f)));
    const float side = std::clamp(env.mascot_light_side, 0.0f, 1.0f);
    light.direction = glm::normalize(-view * (0.55f - 0.40f * side)
        + glm::vec3(0.0f, 0.82f - 0.20f * side, 0.0f) - camera_right * (0.35f + 0.55f * side));
    light.color = { 1.0f, 0.95f, 0.84f };
    light.ambient = std::clamp(env.mascot_ambient, 0.0f, 1.0f);
    light.specular = true;

    // 参考 fog 场景的黄昏灯笼：左前暖橙、右前冷青、背后深蓝轮廓。
    // 三盏都不投阴影（局部雾只需要光的颜色/强度），阴影仍由太阳方向光承担。
    const glm::vec3 up { 0.0f, 1.0f, 0.0f };
    const glm::vec3 forward = -view;
    const glm::vec3 right = glm::normalize(camera_right);
    local_lights.clear();
    local_lights.push_back(LocalLight{
        .tag = "mascot-warm",
        .position = mascot.target - right * 3.4f + forward * 2.7f - up * 0.15f,
        .color = { 1.0f, 0.42f, 0.10f },
        .intensity = 58.0f,
        .range = 10.0f,
        .radius = 0.055f,
        .enabled = true,
        .cast_shadow = false,
    });
    local_lights.push_back(LocalLight{
        .tag = "mascot-cool",
        .position = mascot.target + right * 3.0f + forward * 1.8f + up * 0.55f,
        .color = { 0.22f, 0.78f, 1.0f },
        .intensity = 14.0f,
        .range = 10.0f,
        .radius = 0.055f,
        .enabled = true,
        .cast_shadow = false,
    });
    local_lights.push_back(LocalLight{
        .tag = "mascot-back",
        .position = mascot.target - forward * 4.0f + right * 1.5f + up * 2.1f,
        .color = { 0.25f, 0.45f, 1.0f },
        .intensity = 22.0f,
        .range = 11.0f,
        .radius = 0.08f,
        .enabled = true,
        .cast_shadow = false,
    });
    local_lights_enabled = true;
    local_light_shadows = false;

    fog_phase = 0.0f;
    animation_paused = true;
    volume.temporal = true;
    volume.jitter = true;
    volume.shadows = true;
    volume.surface_shadow_radius = 2;
    volume.sun_extent = 5.2f;
    volume.debug = env.mascot_debug;
    volume.exposure_ev = env.mascot_exposure;
    // 只留全局高度雾：龙腹更浓、背部更薄，噪声让雾在龙体上呈团状，而不是整块灰纱。
    volume.weather = 0;
    applied_weather = 0;
    cfg.fog.density = std::clamp(env.mascot_fog, 0.0f, 0.5f);
    cfg.fog.mist_density = std::clamp(env.mascot_mist, 0.0f, 0.5f);
    cfg.fog.height_falloff = 0.25f;
    cfg.fog.ground_y = -0.5f;
    cfg.fog.noise_amount = 1.0f;
    cfg.fog.noise_scale = 0.16f;
    cfg.fog.anim_amplitude = 0.30f;
    fog.params().color = { 0.64f, 0.78f, 0.94f };
    fog.params().start = 0.0f;
}

bool App::capture_swapchain_tga(const std::string& path) {
    if(!profile.valid() || !profile.swapchain().valid() || profile.swapchain().images().empty()) return false;

    const VkDevice device = profile.device().handle();
    const VkSwapchainKHR swapchain = profile.swapchain().handle();
    const VkExtent2D extent = profile.swapchain().extent();
    const VkFormat format = profile.swapchain().format();
    if(extent.width == 0 || extent.height == 0) return false;

    // 先 acquire 并用 Fence 等待交换链归还所有权，随后直接走 ave0::UploadContext::readback_image 回读像素
    VkFence acquire_fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fence_info {};
    fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if(vkCreateFence(device, &fence_info, nullptr, &acquire_fence) != VK_SUCCESS) return false;

    std::uint32_t image_index = 0;
    const VkResult acquire = vkAcquireNextImageKHR(
        device, swapchain, UINT64_MAX, VK_NULL_HANDLE, acquire_fence, &image_index);
    if(acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) {
        lg.error("mascot capture: acquire failed ({}).", static_cast<int>(acquire));
        vkDestroyFence(device, acquire_fence, nullptr);
        return false;
    }
    bool ok = (vkWaitForFences(device, 1, &acquire_fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS);
    vkDestroyFence(device, acquire_fence, nullptr);

    std::vector<ave0::u8> pixels;
    if(ok) {
        const VkImage image = profile.swapchain().images().at(image_index);
        ok = profile.upload_context().readback_image(
            image, extent,
            ave0::ImageLayout::PresentSrc,
            ave0::ImageLayout::PresentSrc,
            pixels
        );
    }

    // 把 acquire 来的图像还回交换链，避免连续截帧耗尽可用槽位
    VkPresentInfoKHR present_info {};
    present_info.sType          = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present_info.swapchainCount = 1;
    present_info.pSwapchains    = &swapchain;
    present_info.pImageIndices  = &image_index;
    const VkResult presented = vkQueuePresentKHR(profile.device().present_queue(), &present_info);
    if(presented != VK_SUCCESS && presented != VK_SUBOPTIMAL_KHR) {
        lg.error("mascot capture: present back failed ({}).", static_cast<int>(presented));
        ok = false;
    }
    vkQueueWaitIdle(profile.device().present_queue());

    if(!ok) return false;

    const bool bgra = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM
        || format == VK_FORMAT_B8G8R8A8_SNORM;
    const bool rgba = format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM
        || format == VK_FORMAT_R8G8B8A8_SNORM || format == VK_FORMAT_A8B8G8R8_SRGB_PACK32
        || format == VK_FORMAT_A8B8G8R8_UNORM_PACK32;
    if(!bgra && !rgba) {
        lg.error("mascot capture: unsupported swapchain format {}.", static_cast<int>(format));
        return false;
    }
    return write_tga(path, extent.width, extent.height, pixels.data(), rgba);
}

auto App::run_mascot() -> int {
    if(!window || !profile.valid()) return 1;
    setup_mascot_camera();

    const int frames = std::max(mascot.frames, 3);
    for(int frame = 0; frame < frames; ++frame) {
        window->poll_events();
        if(window->should_close()) break;
        render_scene();
    }
    profile.device().wait_idle();
    if(!capture_swapchain_tga(mascot.output)) {
        lg.error("mascot capture failed: {}", mascot.output);
        return 1;
    }
    lg.info("mascot capture written: {}", mascot.output);
    return 0;
}

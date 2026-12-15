#pragma once

#include <ave0/context.h>
#include <ave0/core/vk_info.h>
#include <ave0/render/descriptor_pool.h>
#include <ave0/render/device.h>
#include <ave0/render/swapchain.h>
#include <ave0/render/sync_objects.h>
#include <ave0/window/window_base.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ave0 {

    /// Instance 构建规格
    struct InstanceSpec {
        std::string app_name { "AVE0 App" };
        Version app_version { 1, 0, 0 };
        std::string engine_name { "AVE0" };
        Version engine_version { 1, 0, 0 };
        ApiVersion api_version { ave0_vk_1_3 };
        bool enable_validation { false };
        std::vector<std::string> extra_extensions {};
        std::vector<std::string> extra_layers {};
    };

    /// 逻辑设备与渲染模式规格
    struct DeviceSpec {
        using SelectDeviceFn = std::function<std::optional<usize>(const std::vector<PhysicalDevice>&)>;

        DynamicRenderingMode rendering_mode { DynamicRenderingMode::Auto };
        std::vector<std::string> extra_extensions {};
        VkPhysicalDeviceFeatures enabled_features {};
        bool enable_vma { true };
        SelectDeviceFn select_device {}; ///< 可选自定义物理设备选择回调（返回候选数组下标）
    };

    /// 交换链与深度附件规格
    struct SwapchainSpec {
        SwapchainPolicy policy {};
        VkImageUsageFlags image_usage { VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT };
        bool enable_depth { true };
    };

    /// 命令池、同步帧数与描述符池规格
    struct PoolSpec {
        u32 frames_in_flight { ave0_default_frames_in_flight };
        DescriptorPoolCreateInfo descriptor_pool {};
    };

    /// 结构化分组的 RenderProfile 总配置（替代旧 AVE 的扁平 ProfileWith 巨型结构）
    struct ProfileSpec {
        Context* ctx { nullptr };
        WindowBase* window { nullptr }; ///< 传 nullptr 或 HeadlessWindow 自动进入无头模式
        InstanceSpec instance {};
        DeviceSpec device {};
        SwapchainSpec swapchain {};
        PoolSpec pool {};

        [[nodiscard]] inline bool is_headless() const noexcept {
            return window == nullptr || window->backend() == WindowBackend::Headless;
        }
    };

} // namespace ave0

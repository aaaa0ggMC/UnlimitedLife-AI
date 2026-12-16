#pragma once

#include <ave0/context.h>
#include <ave0/core/vk_info.h>
#include <ave0/render/debug_messenger.h>
#include <ave0/render/descriptor_pool.h>
#include <ave0/render/device.h>
#include <ave0/render/instance.h>
#include <ave0/render/physical_device.h>
#include <ave0/render/surface.h>
#include <ave0/render/swapchain.h>
#include <ave0/render/sync_objects.h>
#include <ave0/window/window_base.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ave0 {

    /// Instance 构建规格（支持必需/可选扩展与 Layer 协商，以及 DebugMessenger 精细配置）
    struct InstanceSpec {
        std::string app_name { "AVE0 App" };
        Version app_version { 1, 0, 0 };
        std::string engine_name { "AVE0" };
        Version engine_version { 1, 0, 0 };
        ApiVersion api_version { ave0_vk_1_3 };
        bool enable_validation { false };
        /// 独立控制是否创建 DebugMessenger（false 时仅在 enable_validation=true 且校验层可用时自动创建）
        bool enable_debug_messenger { false };
        DebugMessengerCreateInfo debug_messenger {};
        /// 必需的额外 Instance 扩展（缺失则构建失败）
        std::vector<std::string> extra_extensions {};
        /// 可选 Instance 扩展（缺失仅记录于报告，不中断构建）
        std::vector<std::string> optional_extensions {};
        /// 必需的额外 Instance Layer（缺失则构建失败）
        std::vector<std::string> extra_layers {};
        /// 可选 Instance Layer（缺失仅记录于报告，不中断构建）
        std::vector<std::string> optional_layers {};
    };

    /// 逻辑设备与渲染模式规格
    struct DeviceSpec {
        using SelectDeviceFn    = std::function<std::optional<usize>(const std::vector<PhysicalDevice>&)>;
        using ConfigureDeviceFn = std::function<void(const PhysicalDevice&, DeviceCreateInfo&)>;

        DynamicRenderingMode rendering_mode { DynamicRenderingMode::Auto };
        /// 必需的额外设备扩展（候选设备缺失则过滤）
        std::vector<std::string> extra_extensions {};
        /// 可选设备扩展（若选中设备支持则自动启用，不支持则跳过并记录）
        std::vector<std::string> optional_extensions {};
        VkPhysicalDeviceFeatures enabled_features {};
        bool enable_vma { true };
        /// 是否强制要求 Compute 队列（无头计算预设自动置 true；允许纯 Compute-only 设备）
        bool require_compute { false };
        /// 是否要求 Graphics 队列（纯 Compute-only 无头模式可置 false）
        bool require_graphics { true };
        SelectDeviceFn select_device {};       ///< 可选自定义物理设备选择回调（返回候选数组下标）
        ConfigureDeviceFn configure_device {}; ///< 可选 Device 创建前配置钩子（可补充 p_next / features / extensions）
    };

    /// 交换链与深度附件规格
    struct SwapchainSpec {
        using ConfigureSwapchainFn = std::function<void(const SwapchainSupportDetails&, SwapchainCreateInfo&)>;

        SwapchainPolicy policy {};
        /// 必需的交换链图像用途（Surface 不支持则失败）
        ImageUsageField image_usage { ImageUsage::ColorAttachment };
        /// 可选的交换链图像用途（Surface 支持时自动合入，不支持时优雅裁剪）
        ImageUsageField optional_image_usage {};
        bool enable_depth { true };
        /// 可选 Swapchain 创建前配置钩子（先查询 SwapchainSupportDetails 再回调）
        ConfigureSwapchainFn configure_swapchain {};
    };

    /// 离屏渲染目标规格（可用于无窗口离屏截帧 / 烘焙 / 后处理 / CI 渲染验证）
    struct OffscreenSpec {
        bool enabled { false };
        u32 width { 1280 };
        u32 height { 720 };
        FormatField color_format { Format::R8G8B8A8Unorm };
        FormatField depth_format { Format::Undefined }; ///< Format::Undefined 且 enable_depth=true 时自动查询设备最佳深度格式
        bool enable_depth { true };
        ImageUsageField color_usage {
            ImageUsage::ColorAttachment | ImageUsage::Sampled | ImageUsage::TransferSrc
        };
        ImageLayoutField final_color_layout { ImageLayout::ShaderReadOnly };
    };

    /// 命令池、同步帧数与描述符池规格
    struct PoolSpec {
        u32 frames_in_flight { ave0_default_frames_in_flight };
        DescriptorPoolCreateInfo descriptor_pool {};
    };

    /// 可选外部核心 Vulkan 对象借用（non-owning：注入后跳过对应阶段，Profile::destroy() 不会销毁外部对象）
    struct ExternalHandles {
        const Instance*       instance { nullptr };
        const PhysicalDevice* physical_device { nullptr };
        const Device*         device { nullptr };
        const Surface*        surface { nullptr };
    };

    /// 结构化分组的 RenderProfile 总配置（别名为 WithProfile，提供开箱即用的工厂预设并支持二次定制）
    struct ProfileSpec {
        Context* ctx { nullptr };
        WindowBase* window { nullptr }; ///< 传 nullptr 或 HeadlessWindow 自动进入无头模式
        InstanceSpec instance {};
        DeviceSpec device {};
        SwapchainSpec swapchain {};
        OffscreenSpec target {}; ///< 离屏渲染目标配置（target.enabled=true 时在 CreateOffscreenTarget 阶段创建）
        PoolSpec pool {};
        ExternalHandles external {}; ///< 可选借用外部 Instance / PhysicalDevice / Device / Surface
        std::function<void()> before_device_destroy {}; ///< 可选 Device 销毁前回调，供业务提前释放外部子资源

        [[nodiscard]] inline bool is_headless() const noexcept {
            return (window == nullptr || window->backend() == WindowBackend::Headless)
                && external.surface == nullptr;
        }

        [[nodiscard]] static inline ProfileSpec default_spec(
            WindowBase* window = nullptr,
            Context* ctx = nullptr
        ) {
            ProfileSpec s {};
            s.ctx    = ctx;
            s.window = window;
            return s;
        }

        /// 窗口绘制预设（面向桌面/移动端实时交互渲染）
        [[nodiscard]] static inline ProfileSpec windowed(
            WindowBase& window,
            Context* ctx = nullptr,
            bool enable_validation = false
        ) {
            ProfileSpec s {};
            s.ctx                            = ctx;
            s.window                         = &window;
            s.instance.enable_validation     = enable_validation;
            s.swapchain.image_usage          = ImageUsage::ColorAttachment;
            s.swapchain.optional_image_usage = ImageUsage::TransferSrc;
            s.swapchain.enable_depth         = true;
            s.target.enabled                 = false;
            return s;
        }

        /// 离屏渲染预设（无需窗口与 Swapchain，直接绘制到 `RenderProfile::offscreen_target()` 并支持 CPU 回读）
        [[nodiscard]] static inline ProfileSpec offscreen(
            u32 width = 1280,
            u32 height = 720,
            FormatField color_format = Format::R8G8B8A8Unorm,
            Context* ctx = nullptr,
            bool enable_validation = false
        ) {
            ProfileSpec s {};
            s.ctx                        = ctx;
            s.window                     = nullptr;
            s.instance.enable_validation = enable_validation;
            s.swapchain.enable_depth     = false;
            s.target.enabled             = true;
            s.target.width               = width;
            s.target.height              = height;
            s.target.color_format        = color_format;
            s.target.enable_depth        = true;
            s.target.color_usage         = ImageUsage::ColorAttachment | ImageUsage::Sampled | ImageUsage::TransferSrc;
            s.target.final_color_layout  = ImageLayout::ShaderReadOnly;
            return s;
        }

        /// 纯无头计算 / CI 预设（允许 Compute-only 设备，不创建窗口、交换链、深度图或离屏目标）
        [[nodiscard]] static inline ProfileSpec headless_compute(
            Context* ctx = nullptr,
            bool enable_validation = false
        ) {
            ProfileSpec s {};
            s.ctx                        = ctx;
            s.window                     = nullptr;
            s.instance.enable_validation = enable_validation;
            s.device.require_compute     = true;
            s.device.require_graphics    = false;
            s.swapchain.enable_depth     = false;
            s.target.enabled             = false;
            return s;
        }
    };

    /// 便捷别名：支持 `auto spec = ave0::WithProfile::windowed(win);` / `WithProfile::offscreen(512, 512);`
    using WithProfile = ProfileSpec;

} // namespace ave0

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
        ImageUsageField image_usage { ImageUsage::ColorAttachment };
        bool enable_depth { true };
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

    /// 结构化分组的 RenderProfile 总配置（别名为 WithProfile，提供开箱即用的工厂预设并支持二次定制）
    ///
    /// 默认值（`ProfileSpec{}` / `WithProfile::default_spec()`）：
    /// - `instance`：Vulkan 1.3、`enable_validation = false`
    /// - `device`：`DynamicRenderingMode::Auto`（优先 Vulkan 1.3 / `VK_KHR_dynamic_rendering`，不支持时回退 Legacy）、`enable_vma = true`
    /// - `swapchain`：三缓冲策略、`ImageUsage::ColorAttachment`、`enable_depth = true`
    /// - `offscreen`：`enabled = false`
    /// - `pool`：`frames_in_flight = 2`、默认 256 sets `DescriptorPool`
    ///
    /// 条件分支（视运行环境与配置而定）：
    /// - 若 `window == nullptr` 或为 `HeadlessWindow`：自动跳过 `CreateSurface` 与 `CreateSwapchain`
    /// - 若设备启用了 Dynamic Rendering：自动跳过 `CreateRenderPass` 与 `CreateFramebuffers`（仅 Legacy 模式创建）
    /// - 若 `instance.enable_validation == false` 或系统缺少校验层：跳过 `DebugMessenger`
    /// - 若 `swapchain.enable_depth == false` 且 `offscreen.enabled == false`：跳过 `CreateImages`
    /// - 若 `offscreen.enabled == true`：在 `CreateImages` 阶段自动构建 `RenderProfile::offscreen_target()`
    ///   （Dynamic Rendering 下仅建颜色/深度 Image；Legacy 模式下同时在其内部配齐 RenderPass 与 Framebuffer）
    struct ProfileSpec {
        Context* ctx { nullptr };
        WindowBase* window { nullptr }; ///< 传 nullptr 或 HeadlessWindow 自动进入无头模式
        InstanceSpec instance {};
        DeviceSpec device {};
        SwapchainSpec swapchain {};
        OffscreenSpec target {}; ///< 离屏渲染目标配置（target.enabled=true 时在 CreateImages 阶段自动创建）
        PoolSpec pool {};

        [[nodiscard]] inline bool is_headless() const noexcept {
            return window == nullptr || window->backend() == WindowBackend::Headless;
        }

        /// 默认配置预设（自动根据 window 是否有效切换窗口/无头模式）
        ///
        /// 指定阶段：
        /// - 必选：`InstanceExtensions`、`InstanceLayers`、`CreateInstance`、`SelectPhysicalDevice`、`CreateDevice`、
        ///   `CreateSyncObjects`、`CreateCommandPool`、`AllocateCommandBuffers`、`CreateDescriptorPool`
        /// - 条件：`DebugMessenger`（validation 开启且可用）、`CreateSurface`/`CreateSwapchain`（传入有效窗口）、
        ///   `CreateImages`（窗口启用深度或开启 offscreen）、`CreateRenderPass`/`CreateFramebuffers`（仅窗口 + Legacy 回退）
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
        ///
        /// 指定阶段：
        /// - 执行：`InstanceExtensions`、`InstanceLayers`、`CreateInstance`、`CreateSurface`、`SelectPhysicalDevice`、
        ///   `CreateDevice`、`CreateSwapchain`、`CreateImages`（深度图）、`CreateSyncObjects`、
        ///   `CreateCommandPool`、`AllocateCommandBuffers`、`CreateDescriptorPool`
        /// - 条件：`DebugMessenger`（`enable_validation == true` 且校验层可用时执行）；
        ///   `CreateRenderPass` 与 `CreateFramebuffers`（仅当 `device.rendering_mode` 回退至 Legacy RenderPass 时执行，
        ///   默认开启 Dynamic Rendering 时自动跳过）
        [[nodiscard]] static inline ProfileSpec windowed(
            WindowBase& window,
            Context* ctx = nullptr,
            bool enable_validation = false
        ) {
            ProfileSpec s {};
            s.ctx                        = ctx;
            s.window                     = &window;
            s.instance.enable_validation = enable_validation;
            s.swapchain.image_usage      = ImageUsage::ColorAttachment | ImageUsage::TransferSrc;
            s.swapchain.enable_depth     = true;
            s.target.enabled             = false;
            return s;
        }

        /// 离屏渲染预设（无需窗口与 Swapchain，直接绘制到 `RenderProfile::offscreen_target()` 并支持 CPU 回读）
        ///
        /// 指定阶段：
        /// - 执行：`InstanceExtensions`、`InstanceLayers`、`CreateInstance`、`SelectPhysicalDevice`、`CreateDevice`、
        ///   `CreateImages`（构建 `offscreen_target()` 颜色 + 可选深度图；Legacy 模式下同时内置 RenderPass/Framebuffer）、
        ///   `CreateSyncObjects`、`CreateCommandPool`、`AllocateCommandBuffers`、`CreateDescriptorPool`
        /// - 跳过：`CreateSurface`、`CreateSwapchain`、`CreateRenderPass`、`CreateFramebuffers`（均因无头跳过）
        /// - 条件：`DebugMessenger`（`enable_validation == true` 且校验层可用时执行）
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

        /// 纯无头计算 / CI 预设（不创建窗口、交换链、深度图或离屏目标）
        ///
        /// 指定阶段：
        /// - 执行：`InstanceExtensions`、`InstanceLayers`、`CreateInstance`、`SelectPhysicalDevice`、`CreateDevice`、
        ///   `CreateSyncObjects`、`CreateCommandPool`、`AllocateCommandBuffers`、`CreateDescriptorPool`
        /// - 跳过：`CreateSurface`、`CreateSwapchain`、`CreateImages`、`CreateRenderPass`、`CreateFramebuffers`
        /// - 条件：`DebugMessenger`（`enable_validation == true` 且校验层可用时执行）
        [[nodiscard]] static inline ProfileSpec headless_compute(
            Context* ctx = nullptr,
            bool enable_validation = false
        ) {
            ProfileSpec s {};
            s.ctx                        = ctx;
            s.window                     = nullptr;
            s.instance.enable_validation = enable_validation;
            s.swapchain.enable_depth     = false;
            s.target.enabled             = false;
            return s;
        }
    };

    /// 便捷别名：支持 `auto spec = ave0::WithProfile::windowed(win);` / `WithProfile::offscreen(512, 512);`
    using WithProfile = ProfileSpec;

} // namespace ave0

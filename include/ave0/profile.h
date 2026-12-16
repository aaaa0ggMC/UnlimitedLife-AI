#pragma once

#include <ave0/profile/fps_detective.h>
#include <ave0/profile/pipeline.h>
#include <ave0/profile/report.h>
#include <ave0/profile/specs.h>
#include <ave0/render.h>

#include <vector>

namespace ave0 {

    /// 引擎级 Vulkan 渲染环境总管（由声明式 BuildPipeline 驱动构建与交换链重建）
    class RenderProfile {
    public:
        RenderProfile() = default;
        ~RenderProfile() { destroy(); }

        RenderProfile(const RenderProfile&) = delete;
        RenderProfile& operator=(const RenderProfile&) = delete;

        /// 按给定规格执行完整 15 阶段构建流水线（支持窗口模式、离屏模式与无头计算模式）
        ///
        /// 默认配置（`WithProfile::default_spec()`）：
        /// - Vulkan 1.3、`DynamicRenderingMode::Auto`、VMA 开启、2 帧在飞、256 sets `DescriptorPool`、`UploadContext` 自动就绪。
        ///
        /// 视情况而定（条件分支）：
        /// - **Dynamic Rendering 开启时**：自动跳过 `CreateRenderPass` 与 `CreateFramebuffers`（仅 Legacy 回退时创建）。
        /// - **无头模式（`window == nullptr` 或 `HeadlessWindow`）**：自动跳过 `CreateSurface` 与 `CreateSwapchain`。
        /// - **离屏模式（`spec.offscreen.enabled == true`）**：在 `CreateImages` 阶段自动构建 `offscreen_target()`。
        /// - **校验层（`instance.enable_validation`）**：关闭或系统无 `VK_LAYER_KHRONOS_validation` 时跳过 `DebugMessenger`。
        bool build(const ProfileSpec& spec, Reporter rep = Reporter::silent());

        /// 一键无头模式构建（等价于 `build(WithProfile::headless_compute(ctx, enable_validation), rep)`）
        bool build_headless(Context* ctx = nullptr, bool enable_validation = false, Reporter rep = Reporter::silent());

        /// 一键离屏渲染构建（等价于 `build(WithProfile::offscreen(width, height, color_format, ctx, enable_validation), rep)`）
        inline bool build_offscreen(
            u32 width,
            u32 height,
            FormatField color_format = Format::R8G8B8A8Unorm,
            Context* ctx = nullptr,
            bool enable_validation = false,
            Reporter rep = Reporter::silent()
        ) {
            return build(ProfileSpec::offscreen(width, height, color_format, ctx, enable_validation), rep);
        }

        /// 重建 Swapchain 及全部下游依赖阶段（通过 BuildPipeline::run_from(CreateSwapchain) 保证依赖链条完整）
        bool recreate_swapchain(WindowExtent new_extent, Reporter rep = Reporter::silent());

        /// 从当前绑定的 WindowBase 自动读取帧缓冲尺寸并重建 Swapchain
        inline bool recreate_swapchain(Reporter rep = Reporter::silent()) {
            if (m_spec.window == nullptr) {
                rep.report(ErrorAve::VkCreateSwapchain, "RenderProfile::recreate_swapchain: no window bound");
                return false;
            }
            return recreate_swapchain(m_spec.window->framebuffer_size(), rep);
        }

        /// 严格按依赖逆序释放所有 Vulkan 资源
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_device.valid(); }
        [[nodiscard]] inline bool headless() const noexcept { return m_spec.is_headless(); }

        [[nodiscard]] inline const ProfileSpec& spec() const noexcept { return m_spec; }
        [[nodiscard]] inline const RenderBuildReport& report() const noexcept { return m_report; }

        [[nodiscard]] inline Instance& instance() noexcept { return m_instance; }
        [[nodiscard]] inline const Instance& instance() const noexcept { return m_instance; }
        [[nodiscard]] inline DebugMessenger& debug_messenger() noexcept { return m_debug; }
        [[nodiscard]] inline Surface& surface() noexcept { return m_surface; }
        [[nodiscard]] inline const PhysicalDevice& physical_device() const noexcept { return m_physical; }
        [[nodiscard]] inline Device& device() noexcept { return m_device; }
        [[nodiscard]] inline const Device& device() const noexcept { return m_device; }
        [[nodiscard]] inline Swapchain& swapchain() noexcept { return m_swapchain; }
        [[nodiscard]] inline const Swapchain& swapchain() const noexcept { return m_swapchain; }
        [[nodiscard]] inline Image& depth_image() noexcept { return m_depth_image; }
        [[nodiscard]] inline RenderTarget& offscreen_target() noexcept { return m_offscreen_target; }
        [[nodiscard]] inline const RenderTarget& offscreen_target() const noexcept { return m_offscreen_target; }
        [[nodiscard]] inline bool has_offscreen_target() const noexcept { return m_offscreen_target.valid(); }
        [[nodiscard]] inline SyncObjects& sync() noexcept { return m_sync; }
        [[nodiscard]] inline RenderPass& render_pass() noexcept { return m_render_pass; }
        [[nodiscard]] inline const std::vector<Framebuffer>& framebuffers() const noexcept { return m_framebuffers; }
        [[nodiscard]] inline CommandPool& command_pool() noexcept { return m_command_pool; }
        [[nodiscard]] inline const std::vector<VkCommandBuffer>& command_buffers() const noexcept { return m_command_buffers; }
        [[nodiscard]] inline DescriptorPool& descriptor_pool() noexcept { return m_descriptor_pool; }
        [[nodiscard]] inline UploadContext& upload_context() noexcept { return m_upload_context; }

    private:
        ProfileSpec m_spec {};
        RenderBuildReport m_report {};

        // 声明顺序即析构逆序：最后销毁 Instance
        Instance m_instance {};
        DebugMessenger m_debug {};
        Surface m_surface {};
        PhysicalDevice m_physical {};
        Device m_device {};
        Swapchain m_swapchain {};
        Image m_depth_image {};
        RenderTarget m_offscreen_target {};
        SyncObjects m_sync {};
        RenderPass m_render_pass {};
        std::vector<Framebuffer> m_framebuffers {};
        CommandPool m_command_pool {};
        std::vector<VkCommandBuffer> m_command_buffers {};
        DescriptorPool m_descriptor_pool {};
        UploadContext m_upload_context {};
    };

} // namespace ave0

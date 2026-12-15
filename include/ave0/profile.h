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

        /// 按给定规格执行完整 15 阶段构建流水线（支持窗口模式与无头模式）
        bool build(const ProfileSpec& spec, Reporter rep = Reporter::silent());

        /// 一键无头模式构建（跳过 Surface / Swapchain / RenderPass / Framebuffer，适合 Compute / CI）
        bool build_headless(Context* ctx = nullptr, bool enable_validation = false, Reporter rep = Reporter::silent());

        /// 重建 Swapchain 及依赖图像/帧缓冲（内部直接复用 BuildPipeline 尾部子流水线）
        bool recreate_swapchain(WindowExtent new_extent, Reporter rep = Reporter::silent());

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
        SyncObjects m_sync {};
        RenderPass m_render_pass {};
        std::vector<Framebuffer> m_framebuffers {};
        CommandPool m_command_pool {};
        std::vector<VkCommandBuffer> m_command_buffers {};
        DescriptorPool m_descriptor_pool {};
        UploadContext m_upload_context {};
    };

} // namespace ave0

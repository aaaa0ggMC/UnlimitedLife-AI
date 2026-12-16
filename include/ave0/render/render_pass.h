#pragma once

#include <ave0/error.h>
#include <ave0/render/device.h>

#include <vulkan/vulkan.h>

#include <span>
#include <vector>

namespace ave0 {

    struct RenderPassCreateInfo {
        VkFormat color_format { VK_FORMAT_B8G8R8A8_SRGB };
        VkFormat depth_format { VK_FORMAT_UNDEFINED }; ///< VK_FORMAT_UNDEFINED 表示无深度附件
        VkSampleCountFlagBits samples { VK_SAMPLE_COUNT_1_BIT };
        VkAttachmentLoadOp color_load_op { VK_ATTACHMENT_LOAD_OP_CLEAR };
        VkImageLayout final_color_layout { VK_IMAGE_LAYOUT_PRESENT_SRC_KHR };
    };

    /// 传统 Vulkan VkRenderPass RAII 封装（Legacy 回退或自定义子通道使用）
    class RenderPass {
    public:
        RenderPass() noexcept = default;
        ~RenderPass() { destroy(); }

        RenderPass(const RenderPass&) = delete;
        RenderPass& operator=(const RenderPass&) = delete;

        RenderPass(RenderPass&& other) noexcept;
        RenderPass& operator=(RenderPass&& other) noexcept;

        bool create(const Device& device, const RenderPassCreateInfo& info, Reporter rep = Reporter::silent());
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkRenderPass handle() const noexcept { return m_handle; }

    private:
        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
        VkRenderPass m_handle { VK_NULL_HANDLE };
    };

    /// 传统 Vulkan VkFramebuffer RAII 封装
    class Framebuffer {
    public:
        Framebuffer() noexcept = default;
        ~Framebuffer() { destroy(); }

        Framebuffer(const Framebuffer&) = delete;
        Framebuffer& operator=(const Framebuffer&) = delete;

        Framebuffer(Framebuffer&& other) noexcept;
        Framebuffer& operator=(Framebuffer&& other) noexcept;

        bool create(
            const Device& device,
            VkRenderPass render_pass,
            std::span<const VkImageView> attachments,
            VkExtent2D extent,
            u32 layers = 1,
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkFramebuffer handle() const noexcept { return m_handle; }

    private:
        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
        VkFramebuffer m_handle { VK_NULL_HANDLE };
    };

    /// 深度-only 阴影通道 RAII 封装（管理 VkRenderPass + 每张交换链图像的 Framebuffer）
    class DepthRenderPass {
    public:
        DepthRenderPass() noexcept = default;
        ~DepthRenderPass() { destroy(); }

        DepthRenderPass(const DepthRenderPass&) = delete;
        DepthRenderPass& operator=(const DepthRenderPass&) = delete;
        DepthRenderPass(DepthRenderPass&& other) noexcept;
        DepthRenderPass& operator=(DepthRenderPass&& other) noexcept;

        bool create(
            const Device& device,
            VkFormat depth_format,
            VkExtent2D extent,
            std::span<const VkImageView> attachment_views,
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        void begin(VkCommandBuffer cmd, u32 image_index) const noexcept;
        void end(VkCommandBuffer cmd) const noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_render_pass != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkRenderPass render_pass() const noexcept { return m_render_pass; }
        [[nodiscard]] inline VkExtent2D extent() const noexcept { return m_extent; }
        [[nodiscard]] inline usize framebuffer_count() const noexcept { return m_framebuffers.size(); }

    private:
        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
        VkRenderPass m_render_pass { VK_NULL_HANDLE };
        VkExtent2D m_extent { 0, 0 };
        std::vector<Framebuffer> m_framebuffers {};
    };

} // namespace ave0

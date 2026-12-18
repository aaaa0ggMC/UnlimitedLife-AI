#pragma once

#include <ave0/core/vk_enums.h>
#include <ave0/error.h>
#include <ave0/render/device.h>
#include <ave0/render/image.h>
#include <ave0/render/render_pass.h>

#include <vulkan/vulkan.h>

namespace ave0 {

    /// 离屏渲染目标规格（同时支持 Dynamic Rendering 与 Legacy RenderPass/Framebuffer）
    struct OffscreenTargetCreateInfo {
        u32 width { 1 };
        u32 height { 1 };
        FormatField color_format { Format::R8G8B8A8Unorm };
        FormatField depth_format { Format::Undefined }; ///< Format::Undefined 且 enable_depth=true 时自动查询设备最佳深度格式
        bool enable_depth { false };
        ImageUsageField color_usage {
            ImageUsage::ColorAttachment | ImageUsage::Sampled | ImageUsage::TransferSrc
        };
        SampleCountField samples { SampleCount::S1 };
        ImageLayoutField final_color_layout { ImageLayout::ShaderReadOnly };
    };

    /// 通用离屏渲染目标 RAII 封装（托管颜色 Image + 可选深度 Image，Legacy 模式下自动配齐 RenderPass 与 Framebuffer）
    class OffscreenTarget {
    public:
        OffscreenTarget() noexcept = default;
        ~OffscreenTarget() { destroy(); }

        OffscreenTarget(const OffscreenTarget&) = delete;
        OffscreenTarget& operator=(const OffscreenTarget&) = delete;

        OffscreenTarget(OffscreenTarget&& other) noexcept;
        OffscreenTarget& operator=(OffscreenTarget&& other) noexcept;

        bool create(
            const Device& device,
            const OffscreenTargetCreateInfo& info,
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        /// 开始离屏渲染通道（自动适配 Dynamic Rendering / Legacy RenderPass 并设置全视口与裁剪矩形）。
        /// preserve_color 为 true 时使用 VK_ATTACHMENT_LOAD_OP_LOAD 保留上一帧颜色缓冲（用于局部脏区重绘）。
        void begin(
            VkCommandBuffer cmd,
            f32 clear_r = 0.0f,
            f32 clear_g = 0.0f,
            f32 clear_b = 0.0f,
            f32 clear_a = 1.0f,
            f32 clear_depth = 1.0f,
            u32 clear_stencil = 0,
            bool preserve_color = false
        ) noexcept;

        /// 结束离屏渲染通道并将颜色图像转换至 final_color_layout
        void end(VkCommandBuffer cmd) noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_color.valid(); }
        [[nodiscard]] inline const Device* device() const noexcept { return m_device; }
        [[nodiscard]] inline VkExtent2D extent() const noexcept { return m_color.extent(); }
        [[nodiscard]] inline Image& color_image() noexcept { return m_color; }
        [[nodiscard]] inline const Image& color_image() const noexcept { return m_color; }
        [[nodiscard]] inline Image& depth_image() noexcept { return m_depth; }
        [[nodiscard]] inline const Image& depth_image() const noexcept { return m_depth; }
        [[nodiscard]] inline bool has_depth() const noexcept { return m_depth.valid(); }
        [[nodiscard]] inline VkFormat color_format() const noexcept { return m_color.format(); }
        [[nodiscard]] inline VkFormat depth_format() const noexcept { return m_depth.format(); }
        [[nodiscard]] inline VkRenderPass render_pass() const noexcept { return m_render_pass.handle(); }
        [[nodiscard]] inline VkFramebuffer framebuffer() const noexcept { return m_framebuffer.handle(); }
        [[nodiscard]] inline VkImageLayout final_color_layout() const noexcept { return m_final_color_layout; }

    private:
        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
        Image m_color {};
        Image m_depth {};
        RenderPass m_render_pass {};
        RenderPass m_load_render_pass {};
        Framebuffer m_framebuffer {};
        VkImageLayout m_final_color_layout { VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    };

} // namespace ave0

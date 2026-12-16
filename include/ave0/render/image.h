#pragma once

#include <ave0/error.h>
#include <ave0/render/buffer.h>
#include <ave0/render/device.h>

#include <alib0/io.h>

#include <vulkan/vulkan.h>

#include <cstddef>
#include <span>

namespace ave0 {

    class UploadContext;

    struct ImageViewCreateInfo {
        VkImage image { VK_NULL_HANDLE };
        VkFormat format { VK_FORMAT_R8G8B8A8_SRGB };
        VkImageAspectFlags aspect { VK_IMAGE_ASPECT_COLOR_BIT };
        VkImageViewType view_type { VK_IMAGE_VIEW_TYPE_2D };
        u32 base_mip_level { 0 };
        u32 level_count { 1 };
        u32 base_array_layer { 0 };
        u32 layer_count { 1 };
    };

    /// 独立 VkImageView RAII 封装（可用于 Swapchain 外部图像或自定义视图）
    class ImageView {
    public:
        ImageView() noexcept = default;
        ~ImageView() { destroy(); }

        ImageView(const ImageView&) = delete;
        ImageView& operator=(const ImageView&) = delete;

        ImageView(ImageView&& other) noexcept;
        ImageView& operator=(ImageView&& other) noexcept;

        bool create(const Device& device, const ImageViewCreateInfo& info, Reporter rep = Reporter::silent());
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkImageView handle() const noexcept { return m_handle; }

    private:
        const Device* m_device { nullptr };
        VkImageView m_handle { VK_NULL_HANDLE };
    };

    /// 判断 Vulkan 像素格式是否包含模板通道（Stencil）
    [[nodiscard]] constexpr bool format_has_stencil(VkFormat fmt) noexcept {
        return fmt == VK_FORMAT_D32_SFLOAT_S8_UINT ||
               fmt == VK_FORMAT_D24_UNORM_S8_UINT ||
               fmt == VK_FORMAT_D16_UNORM_S8_UINT ||
               fmt == VK_FORMAT_S8_UINT;
    }

    struct ImageCreateInfo {
        u32 width { 1 };
        u32 height { 1 };
        u32 depth { 1 };
        u32 mip_levels { 1 };
        u32 array_layers { 1 };
        VkImageType image_type { VK_IMAGE_TYPE_2D };
        VkFormat format { VK_FORMAT_R8G8B8A8_SRGB };
        VkImageUsageFlags usage { VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT };
        VkImageAspectFlags aspect { VK_IMAGE_ASPECT_COLOR_BIT };
        VkSampleCountFlagBits samples { VK_SAMPLE_COUNT_1_BIT };
        VkImageTiling tiling { VK_IMAGE_TILING_OPTIMAL };
        VkImageCreateFlags flags { 0 };
        bool create_view { true };
    };

    /// 基于 VMA 的 Vulkan VkImage + 可选 VkImageView RAII 封装
    class Image {
    public:
        Image() noexcept = default;
        ~Image() { destroy(); }

        Image(const Image&) = delete;
        Image& operator=(const Image&) = delete;

        Image(Image&& other) noexcept;
        Image& operator=(Image&& other) noexcept;

        bool create(const Device& device, const ImageCreateInfo& info, Reporter rep = Reporter::silent());
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkImage handle() const noexcept { return m_handle; }
        [[nodiscard]] inline VkImageView view() const noexcept { return m_view.handle(); }
        [[nodiscard]] inline VkFormat format() const noexcept { return m_format; }
        [[nodiscard]] inline VkExtent2D extent() const noexcept { return m_extent; }
        [[nodiscard]] inline VkExtent3D extent_3d() const noexcept { return VkExtent3D { m_extent.width, m_extent.height, m_depth }; }
        [[nodiscard]] inline u32 depth() const noexcept { return m_depth; }
        [[nodiscard]] inline u32 array_layers() const noexcept { return m_array_layers; }
        [[nodiscard]] inline u32 mip_levels() const noexcept { return m_mip_levels; }
        [[nodiscard]] inline VkImageAspectFlags aspect() const noexcept { return m_aspect; }
        [[nodiscard]] inline VkImageLayout layout() const noexcept { return m_layout; }
        inline void set_layout(VkImageLayout layout) noexcept { m_layout = layout; }

        [[nodiscard]] static Image create_depth(
            const Device& device,
            u32 width,
            u32 height,
            VkFormat depth_format = VK_FORMAT_D32_SFLOAT,
            VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT,
            Reporter rep = Reporter::silent()
        );

        [[nodiscard]] static Image load(
            const Device& device,
            const UploadContext& upload,
            alib0::IOContext& io,
            VkFormat format = VK_FORMAT_R8G8B8A8_UNORM,
            Reporter rep = Reporter::silent()
        );

        [[nodiscard]] static inline Image load(
            const Device& device,
            const UploadContext& upload,
            alib0::IOContext&& io,
            VkFormat format = VK_FORMAT_R8G8B8A8_UNORM,
            Reporter rep = Reporter::silent()
        ) {
            return load(device, upload, io, format, rep);
        }

    private:
        const Device* m_device { nullptr };
        VkImage m_handle { VK_NULL_HANDLE };
        VmaAllocationHandle m_allocation { nullptr };
        ImageView m_view {};
        VkFormat m_format { VK_FORMAT_UNDEFINED };
        VkExtent2D m_extent { 0, 0 };
        u32 m_depth { 1 };
        u32 m_array_layers { 1 };
        u32 m_mip_levels { 1 };
        VkImageAspectFlags m_aspect { VK_IMAGE_ASPECT_COLOR_BIT };
        VkImageLayout m_layout { VK_IMAGE_LAYOUT_UNDEFINED };
    };

} // namespace ave0

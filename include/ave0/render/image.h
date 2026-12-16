#pragma once

#include <ave0/error.h>
#include <ave0/image/pixels.h>
#include <ave0/image/strokes.h>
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
        FormatField format { Format::R8G8B8A8Srgb };
        ImageAspectField aspect { ImageAspect::Color };
        ImageViewTypeField view_type { ImageViewType::D2 };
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
        std::shared_ptr<DeviceState> m_device_state {};
        VkImageView m_handle { VK_NULL_HANDLE };
    };

    /// 判断 Vulkan 像素格式是否包含模板通道（Stencil）
    [[nodiscard]] constexpr bool format_has_stencil(FormatField fmt) noexcept {
        return fmt == Format::D32SfloatS8Uint ||
               fmt == Format::D24UnormS8Uint ||
               fmt == Format::D16UnormS8Uint ||
               fmt == Format::S8Uint;
    }

    struct ImageCreateInfo {
        u32 width { 1 };
        u32 height { 1 };
        u32 depth { 1 };
        u32 mip_levels { 1 };
        u32 array_layers { 1 };
        ImageTypeField image_type { ImageType::D2 };
        FormatField format { Format::R8G8B8A8Srgb };
        ImageUsageField usage { ImageUsage::Sampled | ImageUsage::TransferDst };
        ImageAspectField aspect { ImageAspect::Color };
        SampleCountField samples { SampleCount::S1 };
        ImageTilingField tiling { ImageTiling::Optimal };
        ImageCreateFlagField flags { ImageCreateFlag::None };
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
            FormatField depth_format = Format::D32Sfloat,
            SampleCountField samples = SampleCount::S1,
            Reporter rep = Reporter::silent()
        );

        [[nodiscard]] static Image from_pixels(
            const Device& device,
            const UploadContext& upload,
            const Pixels& pixels,
            FormatField format = Format::R8G8B8A8Unorm,
            Reporter rep = Reporter::silent()
        );

        [[nodiscard]] static Image load(
            const Device& device,
            const UploadContext& upload,
            alib0::IOContext& io,
            FormatField format = Format::R8G8B8A8Unorm,
            Reporter rep = Reporter::silent()
        );

        [[nodiscard]] static inline Image load(
            const Device& device,
            const UploadContext& upload,
            alib0::IOContext&& io,
            FormatField format = Format::R8G8B8A8Unorm,
            Reporter rep = Reporter::silent()
        ) {
            return load(device, upload, io, format, rep);
        }

        /// 将 GPU Image 回读为 CPU Pixels（自动处理 BGRA -> RGBA 转换；要求创建时带 ImageUsage::TransferSrc）
        [[nodiscard]] Pixels to_pixels(
            const UploadContext& upload,
            Reporter rep = Reporter::silent()
        ) const;

        /// 将 GPU Image 回读并编码写入 alib0::IOContext（支持 PNG / TGA / JPG / BMP）
        bool save(
            const UploadContext& upload,
            alib0::IOContext& io,
            ImageFileFormat file_format = ImageFileFormat::Png,
            int jpg_quality = 90,
            Reporter rep = Reporter::silent()
        ) const;

        inline bool save(
            const UploadContext& upload,
            alib0::IOContext&& io,
            ImageFileFormat file_format = ImageFileFormat::Png,
            int jpg_quality = 90,
            Reporter rep = Reporter::silent()
        ) const {
            return save(upload, io, file_format, jpg_quality, rep);
        }

        /// 将 GPU Image 回读并直接贴图到 CPU 无限画布 `Canvas` 的任意正负坐标
        bool blit_to(
            const UploadContext& upload,
            Canvas& dst,
            i32 dst_x,
            i32 dst_y,
            bool skip_transparent = false,
            Reporter rep = Reporter::silent()
        ) const;

        /// 将 GPU Image 回读后通过 `strokes::Painter` 做 UV 缩放/裁剪/平铺/混合绘制到 Canvas
        bool draw_to(
            const UploadContext& upload,
            strokes::Painter& painter,
            i32 dst_x,
            i32 dst_y,
            u32 dst_w,
            u32 dst_h,
            const strokes::SampleOptions& opts = strokes::SampleOptions{},
            vec2 uv_min = { 0.0f, 0.0f },
            vec2 uv_max = { 1.0f, 1.0f },
            Reporter rep = Reporter::silent()
        ) const;

        /// 将 GPU Image 回读后通过 `strokes::Painter` 做任意四边形 UV 变形映射（旋转/梯形/错切）绘制到 Canvas
        bool draw_quad_to(
            const UploadContext& upload,
            strokes::Painter& painter,
            strokes::UvVertex v0,
            strokes::UvVertex v1,
            strokes::UvVertex v2,
            strokes::UvVertex v3,
            const strokes::SampleOptions& opts = strokes::SampleOptions{},
            Reporter rep = Reporter::silent()
        ) const;

    private:
        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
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

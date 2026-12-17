#include <ave0/image/pixels.h>
#include <ave0/render/image_interop.h>
#include <ave0/render/image.h>
#include <ave0/render/upload_context.h>

namespace ave0 {

namespace {

[[nodiscard]] constexpr bool is_bgra_format(VkFormat fmt) noexcept {
    return fmt == VK_FORMAT_B8G8R8A8_SRGB ||
           fmt == VK_FORMAT_B8G8R8A8_UNORM ||
           fmt == VK_FORMAT_B8G8R8A8_SNORM;
}

} // namespace

Image Image::from_pixels(
    const Device& device,
    const UploadContext& upload,
    const Pixels& pixels,
    FormatField format,
    Reporter rep
) {
    if (!pixels.valid()) {
        rep.report(ErrorAve::VkImageUpload, "Image::from_pixels: invalid Pixels");
        return {};
    }

    const Pixels rgba = (pixels.channels() == 4) ? pixels : pixels.convert_channels(4);
    Image img;
    const bool ok = img.create(device, ImageCreateInfo {
        .width  = rgba.width(),
        .height = rgba.height(),
        .format = format,
        .usage  = ImageUsage::Sampled | ImageUsage::TransferDst | ImageUsage::TransferSrc
    }, rep);
    if (!ok) {
        return {};
    }

    if (!upload.upload_image(rgba.data(), static_cast<VkDeviceSize>(rgba.byte_size()), img, rep)) {
        img.destroy();
    }
    return img;
}

Image Image::load(
    const Device& device,
    const UploadContext& upload,
    alib0::IOContext& io,
    FormatField format,
    Reporter rep
) {
    Pixels pixels = Pixels::load(io, 4, rep);
    if (!pixels.valid()) {
        return {};
    }
    return from_pixels(device, upload, pixels, format, rep);
}

Pixels Image::to_pixels(const UploadContext& upload, Reporter rep) const {
    if (!valid()) {
        rep.report(ErrorAve::VkImageUpload, "Image::to_pixels: invalid Image");
        return {};
    }
    std::vector<u8> raw;
    if (!upload.readback_image(*this, raw, 4, rep)) {
        return {};
    }
    return Pixels::from_bytes(
        m_extent.width,
        m_extent.height,
        4,
        raw,
        is_bgra_format(m_format)
    );
}

bool Image::save(
    const UploadContext& upload,
    alib0::IOContext& io,
    ImageFileFormat file_format,
    int jpg_quality,
    Reporter rep
) const {
    Pixels pixels = to_pixels(upload, rep);
    if (!pixels.valid()) {
        return false;
    }
    return pixels.save(io, file_format, jpg_quality, rep);
}

bool blit_image_to_canvas(
    const Image& image,
    const UploadContext& upload,
    Canvas& dst,
    i32 dst_x,
    i32 dst_y,
    bool skip_transparent,
    Reporter rep
) {
    Pixels pixels = image.to_pixels(upload, rep);
    if (!pixels.valid()) {
        return false;
    }
    return dst.blit(dst_x, dst_y, pixels, skip_transparent);
}

bool draw_image_to_painter(
    const Image& image,
    const UploadContext& upload,
    strokes::Painter& painter,
    i32 dst_x,
    i32 dst_y,
    u32 dst_w,
    u32 dst_h,
    const strokes::SampleOptions& opts,
    vec2 uv_min,
    vec2 uv_max,
    Reporter rep
) {
    if (!painter.valid()) {
        rep.report(ErrorAve::InvalidArgument, "draw_image_to_painter: detached Painter");
        return false;
    }
    Pixels pixels = image.to_pixels(upload, rep);
    if (!pixels.valid()) {
        return false;
    }
    painter.blit_rect(dst_x, dst_y, dst_w, dst_h, pixels, uv_min, uv_max, opts);
    return true;
}

bool draw_image_quad_to_painter(
    const Image& image,
    const UploadContext& upload,
    strokes::Painter& painter,
    strokes::UvVertex v0,
    strokes::UvVertex v1,
    strokes::UvVertex v2,
    strokes::UvVertex v3,
    const strokes::SampleOptions& opts,
    Reporter rep
) {
    if (!painter.valid()) {
        rep.report(ErrorAve::InvalidArgument, "draw_image_quad_to_painter: detached Painter");
        return false;
    }
    Pixels pixels = image.to_pixels(upload, rep);
    if (!pixels.valid()) {
        return false;
    }
    painter.textured_quad(v0, v1, v2, v3, pixels, opts);
    return true;
}

} // namespace ave0

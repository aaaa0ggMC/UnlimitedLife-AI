#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>

#include <ave0/render/image.h>
#include <ave0/render/upload_context.h>

#include <string>

namespace ave0 {

Image Image::create_from_file(
    const Device& device,
    const UploadContext& upload,
    std::string_view path,
    VkFormat format,
    Reporter rep
) {
    int w = 0, h = 0, ch = 0;
    stbi_uc* pixels = stbi_load(std::string(path).c_str(), &w, &h, &ch, STBI_rgb_alpha);
    if (!pixels || w <= 0 || h <= 0) {
        rep.report(ErrorAve::VkImageUpload,
            "Image::create_from_file: stbi_load failed for '{}'", path);
        return {};
    }

    Image img;
    const bool ok = img.create(device, ImageCreateInfo {
        .width  = static_cast<u32>(w),
        .height = static_cast<u32>(h),
        .format = format,
        .usage  = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT
    }, rep);

    if (ok) {
        const VkDeviceSize byte_size = static_cast<VkDeviceSize>(w) * static_cast<VkDeviceSize>(h) * 4;
        if (!upload.upload_image(pixels, byte_size, img, rep)) {
            img.destroy();
        }
    }
    stbi_image_free(pixels);
    return img;
}

} // namespace ave0

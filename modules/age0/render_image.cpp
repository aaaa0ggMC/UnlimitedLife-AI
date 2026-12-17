#include "internal/state_access.h"
#include "internal/surface_state.h"

#include <cstring>

namespace age0 {

RenderImage::~RenderImage() {
    destroy();
}

RenderImage::RenderImage(RenderImage&& other) noexcept = default;
RenderImage& RenderImage::operator=(RenderImage&& other) noexcept = default;

bool RenderImage::create(Context& ctx, const RenderImageCreateInfo& info, Reporter rep) {
    if (!ctx.valid()) {
        rep.report(ErrorAge::NotInitialized, "RenderImage::create requires a valid age0::Context");
        return false;
    }
    if (info.width == 0 || info.height == 0) {
        rep.report(ErrorAge::InvalidArgument, "RenderImage dimensions must be non-zero ({}x{})", info.width, info.height);
        return false;
    }

    destroy();

    auto st = std::make_shared<internal::RenderImageState>();
    st->ctx = internal::StateAccess::get(ctx);
    st->config = info;

    if (!st->ctx->ensure_device(nullptr, rep)) {
        return false;
    }

    ave0::OffscreenTargetCreateInfo rtci {};
    rtci.width              = info.width;
    rtci.height             = info.height;
    rtci.color_format       = static_cast<ave0::Format>(internal::to_vk_format(info.format));
    rtci.enable_depth       = info.enable_depth;
    rtci.color_usage        = ave0::ImageUsage::ColorAttachment | ave0::ImageUsage::Sampled | ave0::ImageUsage::TransferSrc;
    rtci.final_color_layout = ave0::ImageLayout::ShaderReadOnly;

    if (!st->target.create(st->ctx->device, rtci, rep)) {
        rep.report(ErrorAge::ImageCreateFailed, "Failed to create offscreen RenderImage ({}x{})", info.width, info.height);
        return false;
    }

    const auto graphics_family = st->ctx->physical_device.info().indices.graphics.value_or(0);
    if (!st->cmd_pool.create(st->ctx->device, ave0::CommandPoolCreateInfo { .queue_family_index = graphics_family }, rep)) {
        rep.report(ErrorAge::ImageCreateFailed, "Failed to create RenderImage command pool");
        return false;
    }

    auto cmds = st->cmd_pool.allocate(1, VK_COMMAND_BUFFER_LEVEL_PRIMARY, rep);
    if (cmds.empty()) {
        rep.report(ErrorAge::ImageCreateFailed, "Failed to allocate RenderImage command buffer");
        return false;
    }
    st->cmd = cmds[0];

    VkFenceCreateInfo fci {};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vkCreateFence(st->ctx->device.handle(), &fci, nullptr, &st->fence) != VK_SUCCESS) {
        rep.report(ErrorAge::ImageCreateFailed, "Failed to create RenderImage sync fence");
        return false;
    }

    m_state = std::move(st);
    return true;
}

void RenderImage::destroy() noexcept {
    m_state.reset();
}

bool RenderImage::valid() const noexcept {
    return m_state && m_state->target.valid();
}

Extent2D RenderImage::size() const noexcept {
    if (!m_state) return {};
    const auto ext = m_state->target.extent();
    return Extent2D { ext.width, ext.height };
}

ImageFormat RenderImage::format() const noexcept {
    return m_state ? m_state->config.format : ImageFormat::RGBA8Unorm;
}

bool RenderImage::has_depth() const noexcept {
    return m_state && m_state->target.has_depth();
}

bool RenderImage::readback_rgba8(std::vector<u8>& out_rgba, Reporter rep) const {
    if (!valid()) {
        rep.report(ErrorAge::NotInitialized, "RenderImage::readback_rgba8 called on invalid image");
        return false;
    }
    if (m_state->config.format == ImageFormat::RGBA16F) {
        rep.report(ErrorAge::NotSupported, "RenderImage::readback_rgba8 does not support RGBA16F format");
        return false;
    }
    if (m_state->device_lost) {
        rep.report(ErrorAge::ReadbackFailed, "RenderImage::readback_rgba8 called on device-lost image");
        return false;
    }
    if (m_state->active_recorder.load(std::memory_order_acquire) != nullptr) {
        rep.report(ErrorAge::ReadbackFailed, "RenderImage::readback_rgba8 cannot run while a RenderTarget is recording into this image");
        return false;
    }

    const auto& dev = m_state->ctx->device;
    if (m_state->fence_pending) {
        if (vkWaitForFences(dev.handle(), 1, &m_state->fence, VK_TRUE, ave0::ave0_default_acquire_timeout_ns) != VK_SUCCESS) {
            rep.report(ErrorAge::ReadbackFailed, "Timed out waiting for pending RenderImage submission before readback");
            return false;
        }
        m_state->fence_pending = false;
        m_state->has_valid_content = true;
    }
    if (!m_state->has_valid_content) {
        rep.report(ErrorAge::ReadbackFailed, "RenderImage::readback_rgba8 called before any frame completed rendering");
        return false;
    }

    const VkImageLayout src_layout = m_state->target.color_image().layout();
    if (src_layout == VK_IMAGE_LAYOUT_UNDEFINED) {
        rep.report(ErrorAge::ReadbackFailed, "RenderImage::readback_rgba8: color image layout is UNDEFINED");
        return false;
    }
    const VkImageLayout dst_layout = m_state->target.final_color_layout();

    const auto ext  = m_state->target.extent();
    const VkDeviceSize byte_size = static_cast<VkDeviceSize>(ext.width) * ext.height * 4;

    ave0::Buffer staging {};
    ave0::BufferCreateInfo bci {};
    bci.size         = byte_size;
    bci.usage        = ave0::BufferUsage::TransferDst;
    bci.memory_usage = ave0::MemoryUsage::GpuToCpu;
    if (!staging.create(dev, bci, rep)) {
        rep.report(ErrorAge::ReadbackFailed, "Failed to create staging buffer for RenderImage readback");
        return false;
    }

    bool ok = false;
    {
        std::lock_guard lock(m_state->ctx->queue_mutex);
        ok = m_state->ctx->upload_ctx.submit_immediate([&](VkCommandBuffer cmd) {
            ave0::UploadContext::cmd_image_barrier(
                cmd,
                m_state->target.color_image().handle(),
                src_layout,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_READ_BIT,
                { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
            );

            VkBufferImageCopy region {};
            region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            region.imageExtent      = { ext.width, ext.height, 1 };
            vkCmdCopyImageToBuffer(
                cmd,
                m_state->target.color_image().handle(),
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                staging.handle(),
                1,
                &region
            );

            ave0::UploadContext::cmd_image_barrier(
                cmd,
                m_state->target.color_image().handle(),
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                dst_layout,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT,
                { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
            );
        }, rep);
    }

    if (!ok) {
        rep.report(ErrorAge::ReadbackFailed, "Failed to submit RenderImage readback copy");
        return false;
    }
    m_state->target.color_image().set_layout(dst_layout);

    // 必须在有效映射范围内执行 invalidate，再读取非一致性内存
    void* mapped = staging.map(rep);
    if (!mapped) {
        rep.report(ErrorAge::ReadbackFailed, "Failed to map staging buffer for RenderImage readback");
        return false;
    }
    if (!staging.invalidate(0, byte_size, rep)) {
        staging.unmap();
        rep.report(ErrorAge::ReadbackFailed, "Failed to invalidate staging buffer for RenderImage readback");
        return false;
    }

    out_rgba.resize(static_cast<usize>(byte_size));
    std::memcpy(out_rgba.data(), mapped, static_cast<usize>(byte_size));
    staging.unmap();

    if (m_state->config.format == ImageFormat::BGRA8Unorm) {
        for (usize i = 0; i + 3 < out_rgba.size(); i += 4) {
            std::swap(out_rgba[i], out_rgba[i + 2]);
        }
    }

    return true;
}

} // namespace age0

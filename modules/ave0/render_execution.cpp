#include <ave0/render/command.h>
#include <ave0/render/command_context.h>
#include <ave0/render/descriptor_pool.h>
#include <ave0/render/pipeline.h>
#include <ave0/render/query_pool.h>
#include <ave0/render/render_pass.h>
#include <ave0/render/offscreen_target.h>
#include <ave0/render/upload_context.h>
#include <ave0/render/swapchain.h>
#include <ave0/render/sync_objects.h>

#include <array>
#include <cstring>
#include <utility>

namespace ave0 {

namespace internal {

    [[nodiscard]] inline const VkAllocationCallbacks* vk_alloc_of(const Device* dev) noexcept {
        return (dev && dev->instance() && dev->instance()->context())
            ? dev->instance()->context()->vk_allocator()
            : nullptr;
    }

} // namespace internal

// ============================================================================
// Swapchain
// ============================================================================

Swapchain::Swapchain(Swapchain&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE))
    , m_format(other.m_format)
    , m_color_space(other.m_color_space)
    , m_extent(other.m_extent)
    , m_present_mode(other.m_present_mode)
    , m_image_usage(other.m_image_usage)
    , m_images(std::move(other.m_images))
    , m_views(std::move(other.m_views)) {}

Swapchain& Swapchain::operator=(Swapchain&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device       = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_handle       = std::exchange(other.m_handle, VK_NULL_HANDLE);
        m_format       = other.m_format;
        m_color_space  = other.m_color_space;
        m_extent       = other.m_extent;
        m_present_mode = other.m_present_mode;
        m_image_usage  = other.m_image_usage;
        m_images       = std::move(other.m_images);
        m_views        = std::move(other.m_views);
    }
    return *this;
}

bool Swapchain::create(
    const Device& device,
    const Surface& surface,
    const SwapchainCreateInfo& info,
    Reporter rep
) {
    destroy();
    if (!device.valid() || !surface.valid()) {
        rep.report(ErrorAve::VkCreateSwapchain, "Swapchain::create: invalid Device or Surface");
        return false;
    }

    const auto support = device.physical_device().query_swapchain_support(surface.handle());
    if (!support.adequate()) {
        rep.report(ErrorAve::VkCreateSwapchain, "Swapchain::create: surface has no formats or present modes");
        return false;
    }

    const VkSurfaceFormatKHR chosen_fmt  = info.policy.choose_format(support.formats);
    const VkPresentModeKHR chosen_mode   = info.policy.choose_present_mode(support.present_modes);
    const VkExtent2D chosen_extent       = info.policy.choose_extent(support.capabilities, info.desired_extent);
    const u32 image_count                = info.policy.choose_image_count(support.capabilities);

    if (chosen_extent.width == 0 || chosen_extent.height == 0) {
        rep.report(ErrorAve::VkCreateSwapchain, "Swapchain::create: chosen extent is 0x0 (window minimized?)");
        return false;
    }

    VkCompositeAlphaFlagBitsKHR chosen_alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    for (const auto candidate : {
             VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
             VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
             VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
             VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR }) {
        if ((support.capabilities.supportedCompositeAlpha & candidate) != 0) {
            chosen_alpha = candidate;
            break;
        }
    }

    VkSurfaceTransformFlagBitsKHR chosen_transform = support.capabilities.currentTransform;
#if defined(__ANDROID__)
    if ((support.capabilities.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) != 0) {
        chosen_transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    }
#endif

    VkSwapchainCreateInfoKHR ci {};
    ci.sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    ci.surface          = surface.handle();
    ci.minImageCount    = image_count;
    ci.imageFormat      = chosen_fmt.format;
    ci.imageColorSpace  = chosen_fmt.colorSpace;
    if ((info.image_usage & support.capabilities.supportedUsageFlags) != info.image_usage) {
        rep.report(ErrorAve::VkCreateSwapchain,
            "Swapchain::create: requested image_usage (0x{:x}) not supported by surface (0x{:x})",
            static_cast<u32>(info.image_usage), static_cast<u32>(support.capabilities.supportedUsageFlags));
        return false;
    }
    const VkImageUsageFlags final_usage =
        info.image_usage | (info.optional_image_usage & support.capabilities.supportedUsageFlags);

    ci.imageExtent      = chosen_extent;
    ci.imageArrayLayers = 1;
    ci.imageUsage       = final_usage;
    ci.preTransform     = chosen_transform;
    ci.compositeAlpha   = chosen_alpha;
    ci.presentMode      = chosen_mode;
    ci.clipped          = VK_TRUE;
    ci.oldSwapchain     = info.old_swapchain;

    const auto& idx = device.queue_families();
    u32 qf_indices[2] = { idx.graphics.value_or(0), idx.present.value_or(0) };
    if (idx.graphics && idx.present && *idx.graphics != *idx.present) {
        ci.imageSharingMode      = VK_SHARING_MODE_CONCURRENT;
        ci.queueFamilyIndexCount = 2;
        ci.pQueueFamilyIndices   = qf_indices;
    } else {
        ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }

    if (info.out_old_retired != nullptr && info.old_swapchain != VK_NULL_HANDLE) {
        *info.out_old_retired = true;
    }
    const VkResult res = vkCreateSwapchainKHR(device.handle(), &ci, internal::vk_alloc_of(&device), &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateSwapchain,
            "vkCreateSwapchainKHR failed (VkResult={})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }

    m_device       = &device;
    m_device_state = device.shared_state();
    m_format       = chosen_fmt.format;
    m_color_space  = chosen_fmt.colorSpace;
    m_extent       = chosen_extent;
    m_present_mode = chosen_mode;
    m_image_usage  = final_usage;

    u32 actual_count = 0;
    VkResult img_res = VK_INCOMPLETE;
    while (img_res == VK_INCOMPLETE) {
        img_res = vkGetSwapchainImagesKHR(device.handle(), m_handle, &actual_count, nullptr);
        if (img_res != VK_SUCCESS) {
            rep.report(ErrorAve::VkCreateSwapchain,
                "vkGetSwapchainImagesKHR (count) failed (VkResult={})", static_cast<i32>(img_res));
            destroy();
            return false;
        }
        m_images.resize(actual_count);
        img_res = vkGetSwapchainImagesKHR(device.handle(), m_handle, &actual_count, m_images.data());
        if (img_res == VK_INCOMPLETE) {
            continue;
        }
        if (img_res != VK_SUCCESS) {
            rep.report(ErrorAve::VkCreateSwapchain,
                "vkGetSwapchainImagesKHR (data) failed (VkResult={})", static_cast<i32>(img_res));
            destroy();
            return false;
        }
        m_images.resize(actual_count);
    }

    m_views.reserve(actual_count);
    for (VkImage img : m_images) {
        ImageView view;
        if (!view.create(device, ImageViewCreateInfo {
            .image  = img,
            .format = m_format,
            .aspect = VK_IMAGE_ASPECT_COLOR_BIT
        }, rep)) {
            destroy();
            return false;
        }
        m_views.push_back(std::move(view));
    }
    return true;
}

void Swapchain::destroy() noexcept {
    m_views.clear();
    m_images.clear();
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(m_device_state->handle, m_handle, m_device_state->allocator);
    }
    m_handle = VK_NULL_HANDLE;
    m_device = nullptr;
    m_device_state.reset();
    m_format = VK_FORMAT_UNDEFINED;
    m_color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    m_extent = { 0, 0 };
    m_image_usage = 0;
}

// ============================================================================
// SyncObjects
// ============================================================================

SyncObjects::SyncObjects(SyncObjects&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_frames(std::move(other.m_frames))
    , m_render_finished(std::move(other.m_render_finished))
    , m_images_in_flight(std::move(other.m_images_in_flight)) {}

SyncObjects& SyncObjects::operator=(SyncObjects&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device           = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_frames           = std::move(other.m_frames);
        m_render_finished  = std::move(other.m_render_finished);
        m_images_in_flight = std::move(other.m_images_in_flight);
    }
    return *this;
}

bool SyncObjects::create(const Device& device, u32 frames_in_flight, u32 swapchain_image_count, Reporter rep) {
    destroy();
    if (!device.valid() || frames_in_flight == 0) {
        rep.report(ErrorAve::VkCreateSyncObjects, "SyncObjects::create: invalid Device or frame count");
        return false;
    }

    const auto* alloc = internal::vk_alloc_of(&device);
    VkSemaphoreCreateInfo sci {};
    sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    VkFenceCreateInfo fci {};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    m_device = &device;
    m_device_state = device.shared_state();
    m_frames.resize(frames_in_flight);

    for (auto& f : m_frames) {
        if (vkCreateSemaphore(device.handle(), &sci, alloc, &f.image_available) != VK_SUCCESS ||
            vkCreateSemaphore(device.handle(), &sci, alloc, &f.render_finished) != VK_SUCCESS ||
            vkCreateFence(device.handle(), &fci, alloc, &f.in_flight) != VK_SUCCESS) {
            destroy();
            rep.report(ErrorAve::VkCreateSyncObjects, "Failed to create frame sync primitives");
            return false;
        }
    }

    const u32 img_count = swapchain_image_count > 0 ? swapchain_image_count : frames_in_flight;
    if (!resize_swapchain_images(img_count, rep)) {
        destroy();
        return false;
    }
    return true;
}

bool SyncObjects::resize_swapchain_images(u32 swapchain_image_count, Reporter rep) {
    if (!m_device || !m_device->valid() || swapchain_image_count == 0) {
        rep.report(ErrorAve::VkCreateSyncObjects, "SyncObjects::resize_swapchain_images: invalid Device or image count");
        return false;
    }
    destroy_image_semaphores();

    const auto* alloc = internal::vk_alloc_of(m_device);
    VkSemaphoreCreateInfo sci {};
    sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    m_render_finished.assign(swapchain_image_count, VK_NULL_HANDLE);
    m_images_in_flight.assign(swapchain_image_count, VK_NULL_HANDLE);
    for (auto& sem : m_render_finished) {
        if (vkCreateSemaphore(m_device->handle(), &sci, alloc, &sem) != VK_SUCCESS) {
            destroy_image_semaphores();
            rep.report(ErrorAve::VkCreateSyncObjects, "Failed to create per-swapchain-image render_finished semaphore");
            return false;
        }
    }
    return true;
}

void SyncObjects::destroy_image_semaphores() noexcept {
    if (m_device && m_device->valid()) {
        const auto* alloc = internal::vk_alloc_of(m_device);
        for (const auto sem : m_render_finished) {
            if (sem != VK_NULL_HANDLE) vkDestroySemaphore(m_device->handle(), sem, alloc);
        }
    }
    m_render_finished.clear();
    m_images_in_flight.clear();
}

void SyncObjects::destroy() noexcept {
    destroy_image_semaphores();
    if (m_device && m_device->valid()) {
        const auto* alloc = internal::vk_alloc_of(m_device);
        for (const auto& f : m_frames) {
            if (f.image_available != VK_NULL_HANDLE) vkDestroySemaphore(m_device->handle(), f.image_available, alloc);
            if (f.render_finished != VK_NULL_HANDLE) vkDestroySemaphore(m_device->handle(), f.render_finished, alloc);
            if (f.in_flight       != VK_NULL_HANDLE) vkDestroyFence(m_device->handle(), f.in_flight, alloc);
        }
    }
    m_frames.clear();
    m_device = nullptr;
}

bool SyncObjects::wait_image_in_flight(u32 image_index, u32 frame_idx, u64 timeout_ns, Reporter rep) {
    if (!m_device || image_index >= m_images_in_flight.size() || frame_idx >= m_frames.size()) {
        return false;
    }
    const VkFence prev = m_images_in_flight[image_index];
    const VkFence cur  = m_frames[frame_idx].in_flight;
    if (prev != VK_NULL_HANDLE && prev != cur) {
        const VkResult res = vkWaitForFences(m_device->handle(), 1, &prev, VK_TRUE, timeout_ns);
        if (res != VK_SUCCESS) {
            rep.report(ErrorAve::VkDrawFrame, "vkWaitForFences(image_in_flight) failed ({})", static_cast<i32>(res));
            return false;
        }
    }
    m_images_in_flight[image_index] = cur;
    return true;
}

bool SyncObjects::wait_frame(u32 idx, u64 timeout_ns, Reporter rep) const {
    if (!m_device || idx >= m_frames.size()) return false;
    const VkResult res = vkWaitForFences(m_device->handle(), 1, &m_frames[idx].in_flight, VK_TRUE, timeout_ns);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkDrawFrame, "vkWaitForFences failed ({})", static_cast<i32>(res));
        return false;
    }
    return true;
}

bool SyncObjects::reset_frame(u32 idx, Reporter rep) const {
    if (!m_device || idx >= m_frames.size()) return false;
    const VkResult res = vkResetFences(m_device->handle(), 1, &m_frames[idx].in_flight);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkDrawFrame, "vkResetFences failed ({})", static_cast<i32>(res));
        return false;
    }
    return true;
}

// ============================================================================
// RenderPass & Framebuffer
// ============================================================================

RenderPass::RenderPass(RenderPass&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE)) {}

RenderPass& RenderPass::operator=(RenderPass&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
    }
    return *this;
}

bool RenderPass::create(const Device& device, const RenderPassCreateInfo& info, Reporter rep) {
    destroy();
    if (!device.valid()) {
        rep.report(ErrorAve::VkCreateRenderPass, "RenderPass::create: invalid Device");
        return false;
    }

    std::vector<VkAttachmentDescription> attachments;
    const bool has_color = (info.color_format != VK_FORMAT_UNDEFINED);
    VkAttachmentReference color_ref {};
    if (has_color) {
        VkAttachmentDescription color {};
        color.format         = info.color_format;
        color.samples        = info.samples;
        color.loadOp         = info.color_load_op;
        color.storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
        color.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.initialLayout  = color.loadOp != VK_ATTACHMENT_LOAD_OP_LOAD ? VK_IMAGE_LAYOUT_UNDEFINED :
            (info.final_color_layout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : info.final_color_layout);
        color.finalLayout    = info.final_color_layout;
        attachments.push_back(color);

        color_ref.attachment = 0;
        color_ref.layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }

    const bool has_depth = (info.depth_format != VK_FORMAT_UNDEFINED);
    VkAttachmentReference depth_ref {};
    if (has_depth) {
        VkAttachmentDescription depth {};
        depth.format         = info.depth_format;
        depth.samples        = info.samples;
        depth.loadOp         = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth.storeOp        = has_color ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
        depth.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depth.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.initialLayout  = VK_IMAGE_LAYOUT_UNDEFINED;
        depth.finalLayout    = has_color
            ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
            : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        attachments.push_back(depth);

        depth_ref.attachment = has_color ? 1u : 0u;
        depth_ref.layout     = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    }

    VkSubpassDescription subpass {};
    subpass.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount    = has_color ? 1u : 0u;
    subpass.pColorAttachments       = has_color ? &color_ref : nullptr;
    subpass.pDepthStencilAttachment = has_depth ? &depth_ref : nullptr;

    std::array<VkSubpassDependency, 2> deps {};
    auto& dep = deps[0];
    dep.srcSubpass    = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass    = 0;
    dep.srcStageMask  = (has_color ? static_cast<VkPipelineStageFlags>(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT) : VkPipelineStageFlags{0}) |
                        (has_depth ? static_cast<VkPipelineStageFlags>(VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT) : VkPipelineStageFlags{0});
    dep.dstStageMask  = dep.srcStageMask;
    // Keep dependencies identical for compatible CLEAR and LOAD passes.
    if (has_color) dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep.dstAccessMask = (has_color ? static_cast<VkAccessFlags>(VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT) : VkAccessFlags{0}) |
                        (has_depth ? static_cast<VkAccessFlags>(VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT) : VkAccessFlags{0});

    // 两次离屏绘制之间可进行片元采样。CLEAR 和 LOAD 使用相同的双向依赖。
    const bool sampled = has_color && info.final_color_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    if (sampled) {
        dep.srcStageMask |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dep.srcAccessMask |= VK_ACCESS_SHADER_READ_BIT;
        deps[1] = {
            0, VK_SUBPASS_EXTERNAL,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0
        };
    }

    VkRenderPassCreateInfo rpci {};
    rpci.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = static_cast<u32>(attachments.size());
    rpci.pAttachments    = attachments.data();
    rpci.subpassCount    = 1;
    rpci.pSubpasses      = &subpass;
    rpci.dependencyCount = sampled ? 2u : 1u;
    rpci.pDependencies   = deps.data();

    const VkResult res = vkCreateRenderPass(device.handle(), &rpci, internal::vk_alloc_of(&device), &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateRenderPass, "vkCreateRenderPass failed ({})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }
    m_device = &device;
    m_device_state = device.shared_state();
    return true;
}

void RenderPass::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        vkDestroyRenderPass(m_device_state->handle, m_handle, m_device_state->allocator);
    }
    m_handle = VK_NULL_HANDLE;
    m_device = nullptr;
    m_device_state.reset();
}

Framebuffer::Framebuffer(Framebuffer&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE)) {}

Framebuffer& Framebuffer::operator=(Framebuffer&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
    }
    return *this;
}

bool Framebuffer::create(
    const Device& device,
    VkRenderPass render_pass,
    std::span<const VkImageView> attachments,
    VkExtent2D extent,
    u32 layers,
    Reporter rep
) {
    destroy();
    if (!device.valid() || render_pass == VK_NULL_HANDLE) {
        rep.report(ErrorAve::VkCreateFramebuffer, "Framebuffer::create: invalid Device or RenderPass");
        return false;
    }

    VkFramebufferCreateInfo ci {};
    ci.sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    ci.renderPass      = render_pass;
    ci.attachmentCount = static_cast<u32>(attachments.size());
    ci.pAttachments    = attachments.data();
    ci.width           = extent.width;
    ci.height          = extent.height;
    ci.layers          = layers;

    const VkResult res = vkCreateFramebuffer(device.handle(), &ci, internal::vk_alloc_of(&device), &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateFramebuffer, "vkCreateFramebuffer failed ({})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }
    m_device = &device;
    m_device_state = device.shared_state();
    return true;
}

void Framebuffer::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(m_device_state->handle, m_handle, m_device_state->allocator);
    }
    m_handle = VK_NULL_HANDLE;
    m_device = nullptr;
    m_device_state.reset();
}

// ============================================================================
// CommandPool
// ============================================================================

CommandPool::CommandPool(CommandPool&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE)) {}

CommandPool& CommandPool::operator=(CommandPool&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
    }
    return *this;
}

bool CommandPool::create(const Device& device, const CommandPoolCreateInfo& info, Reporter rep) {
    destroy();
    if (!device.valid()) {
        rep.report(ErrorAve::VkCreateCommandPool, "CommandPool::create: invalid Device");
        return false;
    }

    VkCommandPoolCreateInfo ci {};
    ci.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    ci.flags            = info.flags;
    ci.queueFamilyIndex = info.queue_family_index;

    const VkResult res = vkCreateCommandPool(device.handle(), &ci, internal::vk_alloc_of(&device), &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateCommandPool, "vkCreateCommandPool failed ({})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }
    m_device = &device;
    m_device_state = device.shared_state();
    return true;
}

void CommandPool::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        vkDestroyCommandPool(m_device_state->handle, m_handle, m_device_state->allocator);
    }
    m_handle = VK_NULL_HANDLE;
    m_device = nullptr;
    m_device_state.reset();
}

std::vector<VkCommandBuffer> CommandPool::allocate(
    u32 count,
    VkCommandBufferLevel level,
    Reporter rep
) const {
    if (!valid() || !m_device || count == 0) return {};

    VkCommandBufferAllocateInfo ai {};
    ai.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ai.commandPool        = m_handle;
    ai.level              = level;
    ai.commandBufferCount = count;

    std::vector<VkCommandBuffer> out(count, VK_NULL_HANDLE);
    const VkResult res = vkAllocateCommandBuffers(m_device->handle(), &ai, out.data());
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkAllocateCommandBuffers,
            "vkAllocateCommandBuffers failed ({})", static_cast<i32>(res));
        return {};
    }
    return out;
}

bool CommandPool::reset(VkCommandPoolResetFlags flags, Reporter rep) const {
    if (!valid() || !m_device) return false;
    const VkResult res = vkResetCommandPool(m_device->handle(), m_handle, flags);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateCommandPool, "vkResetCommandPool failed ({})", static_cast<i32>(res));
        return false;
    }
    return true;
}

// ============================================================================
// DescriptorSetLayout & DescriptorPool
// ============================================================================

DescriptorSetLayout::DescriptorSetLayout(DescriptorSetLayout&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE)) {}

DescriptorSetLayout& DescriptorSetLayout::operator=(DescriptorSetLayout&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
    }
    return *this;
}

bool DescriptorSetLayout::create(
    const Device& device,
    const DescriptorSetLayoutInfo& info,
    Reporter rep
) {
    destroy();
    if (!device.valid()) {
        rep.report(ErrorAve::VkCreateDescriptorLayout, "DescriptorSetLayout::create: invalid Device");
        return false;
    }

    std::vector<VkDescriptorSetLayoutBinding> vk_bindings;
    vk_bindings.reserve(info.bindings.size());
    std::vector<VkDescriptorBindingFlags> binding_flags;
    bool has_binding_flags = false;
    for (const auto& b : info.bindings) {
        vk_bindings.push_back(static_cast<VkDescriptorSetLayoutBinding>(b));
        if (b.binding_flags != 0) has_binding_flags = true;
    }

    VkDescriptorSetLayoutBindingFlagsCreateInfo flags_ci {};
    const void* p_next = info.p_next;
    if (has_binding_flags) {
        binding_flags.reserve(info.bindings.size());
        for (const auto& b : info.bindings) {
            binding_flags.push_back(b.binding_flags);
        }
        flags_ci.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
        flags_ci.pNext         = info.p_next;
        flags_ci.bindingCount  = static_cast<u32>(binding_flags.size());
        flags_ci.pBindingFlags = binding_flags.data();
        p_next = &flags_ci;
    }

    VkDescriptorSetLayoutCreateInfo ci {};
    ci.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    ci.pNext        = p_next;
    ci.flags        = info.flags;
    ci.bindingCount = static_cast<u32>(vk_bindings.size());
    ci.pBindings    = vk_bindings.empty() ? nullptr : vk_bindings.data();

    const VkResult res = vkCreateDescriptorSetLayout(device.handle(), &ci, internal::vk_alloc_of(&device), &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateDescriptorLayout,
            "vkCreateDescriptorSetLayout failed ({})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }
    m_device = &device;
    m_device_state = device.shared_state();
    return true;
}

void DescriptorSetLayout::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(m_device_state->handle, m_handle, m_device_state->allocator);
    }
    m_handle = VK_NULL_HANDLE;
    m_device = nullptr;
    m_device_state.reset();
}

DescriptorPool::DescriptorPool(DescriptorPool&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE)) {}

DescriptorPool& DescriptorPool::operator=(DescriptorPool&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
    }
    return *this;
}

bool DescriptorPool::create(const Device& device, const DescriptorPoolCreateInfo& info, Reporter rep) {
    destroy();
    if (!device.valid()) {
        rep.report(ErrorAve::VkCreateDescriptorPool, "DescriptorPool::create: invalid Device");
        return false;
    }

    VkDescriptorPoolCreateInfo ci {};
    ci.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    ci.flags         = info.flags;
    ci.maxSets       = info.max_sets;
    ci.poolSizeCount = static_cast<u32>(info.pool_sizes.size());
    ci.pPoolSizes    = info.pool_sizes.empty() ? nullptr : info.pool_sizes.data();

    const VkResult res = vkCreateDescriptorPool(device.handle(), &ci, internal::vk_alloc_of(&device), &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateDescriptorPool,
            "vkCreateDescriptorPool failed ({})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }
    m_device = &device;
    m_device_state = device.shared_state();
    return true;
}

void DescriptorPool::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(m_device_state->handle, m_handle, m_device_state->allocator);
    }
    m_handle = VK_NULL_HANDLE;
    m_device = nullptr;
    m_device_state.reset();
}

static void write_descriptor_set_impl(
    const Device* device,
    VkDescriptorSet set,
    std::span<const DescriptorWrite> writes
) {
    if (!device || !device->valid() || set == VK_NULL_HANDLE || writes.empty()) return;
    std::vector<VkWriteDescriptorSet> vk_writes;
    vk_writes.reserve(writes.size());
    for (const auto& w : writes) {
        VkWriteDescriptorSet vw {};
        vw.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        vw.dstSet          = set;
        vw.dstBinding      = w.binding;
        vw.dstArrayElement = w.array_element;
        vw.descriptorCount = 1;
        vw.descriptorType  = w.type;
        if (w.is_image) {
            vw.pImageInfo = &w.image_info;
        } else {
            vw.pBufferInfo = &w.buffer_info;
        }
        vk_writes.push_back(vw);
    }
    vkUpdateDescriptorSets(
        device->handle(),
        static_cast<u32>(vk_writes.size()),
        vk_writes.data(),
        0,
        nullptr
    );
}

void DescriptorUpdater::commit() const {
    write_descriptor_set_impl(m_device, m_set, m_writes);
}

void DescriptorSet::write(std::span<const DescriptorWrite> writes) const {
    write_descriptor_set_impl(m_device, m_handle, writes);
}

DescriptorSet DescriptorPool::allocate(VkDescriptorSetLayout layout, Reporter rep) const {
    if (!valid() || !m_device || layout == VK_NULL_HANDLE) return {};

    VkDescriptorSetAllocateInfo ai {};
    ai.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    ai.descriptorPool     = m_handle;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts        = &layout;

    VkDescriptorSet set = VK_NULL_HANDLE;
    const VkResult res = vkAllocateDescriptorSets(m_device->handle(), &ai, &set);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateDescriptorPool,
            "vkAllocateDescriptorSets failed ({})", static_cast<i32>(res));
        return {};
    }
    return DescriptorSet(m_device, set);
}

std::vector<DescriptorSet> DescriptorPool::allocate_batch(
    std::span<const VkDescriptorSetLayout> layouts,
    Reporter rep
) const {
    if (!valid() || !m_device || layouts.empty()) return {};

    VkDescriptorSetAllocateInfo ai {};
    ai.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    ai.descriptorPool     = m_handle;
    ai.descriptorSetCount = static_cast<u32>(layouts.size());
    ai.pSetLayouts        = layouts.data();

    std::vector<VkDescriptorSet> raw(layouts.size(), VK_NULL_HANDLE);
    const VkResult res = vkAllocateDescriptorSets(m_device->handle(), &ai, raw.data());
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateDescriptorPool,
            "vkAllocateDescriptorSets (batch={}) failed ({})", layouts.size(), static_cast<i32>(res));
        return {};
    }

    std::vector<DescriptorSet> out;
    out.reserve(raw.size());
    for (VkDescriptorSet s : raw) {
        out.emplace_back(m_device, s);
    }
    return out;
}

std::vector<DescriptorSet> DescriptorPool::allocate_many(
    VkDescriptorSetLayout layout,
    u32 count,
    Reporter rep
) const {
    if (count == 0 || layout == VK_NULL_HANDLE) return {};
    std::vector<VkDescriptorSetLayout> layouts(count, layout);
    return allocate_batch(layouts, rep);
}

void DescriptorPool::write(
    VkDescriptorSet set,
    std::span<const DescriptorWrite> writes
) const {
    if (!valid()) return;
    write_descriptor_set_impl(m_device, set, writes);
}

DescriptorSet DescriptorPool::allocate_and_write(
    VkDescriptorSetLayout layout,
    std::span<const DescriptorWrite> writes,
    Reporter rep
) const {
    const DescriptorSet set = allocate(layout, rep);
    if (set.valid()) {
        set.write(writes);
    }
    return set;
}

bool DescriptorPool::reset(Reporter rep) const {
    if (!valid() || !m_device) return false;
    const VkResult res = vkResetDescriptorPool(m_device->handle(), m_handle, 0);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateDescriptorPool, "vkResetDescriptorPool failed ({})", static_cast<i32>(res));
        return false;
    }
    return true;
}

// ============================================================================
// QueryPool
// ============================================================================

QueryPool::QueryPool(QueryPool&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE))
    , m_count(std::exchange(other.m_count, 0)) {}

QueryPool& QueryPool::operator=(QueryPool&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
        m_count  = std::exchange(other.m_count, 0);
    }
    return *this;
}

bool QueryPool::create(const Device& device, u32 query_count, VkQueryType query_type, Reporter rep) {
    destroy();
    if (!device.valid() || query_count == 0) {
        rep.report(ErrorAve::VkCreateQueryPool, "QueryPool::create: invalid Device or count");
        return false;
    }

    VkQueryPoolCreateInfo ci {};
    ci.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    ci.queryType  = query_type;
    ci.queryCount = query_count;

    const VkResult res = vkCreateQueryPool(device.handle(), &ci, internal::vk_alloc_of(&device), &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateQueryPool, "vkCreateQueryPool failed ({})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }
    m_device = &device;
    m_device_state = device.shared_state();
    m_count  = query_count;
    return true;
}

void QueryPool::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        vkDestroyQueryPool(m_device_state->handle, m_handle, m_device_state->allocator);
    }
    m_handle = VK_NULL_HANDLE;
    m_device = nullptr;
    m_device_state.reset();
    m_count  = 0;
}

void QueryPool::cmd_reset(VkCommandBuffer cmd, u32 first_query, u32 count) const noexcept {
    if (!valid() || first_query >= m_count) return;
    const u32 n = (count == 0) ? (m_count - first_query) : count;
    if (n == 0 || first_query + n > m_count) return;
    vkCmdResetQueryPool(cmd, m_handle, first_query, n);
}

void QueryPool::cmd_write_timestamp(
    VkCommandBuffer cmd,
    VkPipelineStageFlagBits stage,
    u32 query_index
) const noexcept {
    if (!valid() || query_index >= m_count) return;
    vkCmdWriteTimestamp(cmd, stage, m_handle, query_index);
}

std::vector<u64> QueryPool::get_results(u32 first_query, u32 count, Reporter rep) const {
    if (!valid() || !m_device || first_query >= m_count) return {};
    const u32 n = (count == 0) ? (m_count - first_query) : count;
    if (n == 0 || n > (m_count - first_query)) {
        rep.report(ErrorAve::VkCreateQueryPool, "QueryPool::get_results: query range [{}, +{}) exceeds count {}",
            first_query, n, m_count);
        return {};
    }
    std::vector<u64> out(n, 0);
    const VkResult res = vkGetQueryPoolResults(
        m_device->handle(),
        m_handle,
        first_query,
        n,
        out.size() * sizeof(u64),
        out.data(),
        sizeof(u64),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT
    );
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateQueryPool, "vkGetQueryPoolResults failed ({})", static_cast<i32>(res));
        return {};
    }
    return out;
}

// ============================================================================
// ShaderModule, PipelineLayout, GraphicsPipeline, ComputePipeline
// ============================================================================

ShaderModule::ShaderModule(ShaderModule&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE)) {}

ShaderModule& ShaderModule::operator=(ShaderModule&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
    }
    return *this;
}

bool ShaderModule::create_from_spirv(
    const Device& device,
    std::span<const u32> spirv_words,
    Reporter rep
) {
    destroy();
    if (!device.valid() || spirv_words.empty()) {
        rep.report(ErrorAve::VkCreateShaderModule, "ShaderModule: invalid Device or empty SPIR-V");
        return false;
    }

    VkShaderModuleCreateInfo ci {};
    ci.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = spirv_words.size_bytes();
    ci.pCode    = spirv_words.data();

    const VkResult res = vkCreateShaderModule(device.handle(), &ci, internal::vk_alloc_of(&device), &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateShaderModule, "vkCreateShaderModule failed ({})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }
    m_device = &device;
    m_device_state = device.shared_state();
    return true;
}

bool ShaderModule::load(const Device& device, alib0::IOContext& io, Reporter rep) {
    if (!io.is_open()) {
        rep.report(ErrorAve::VkCreateShaderModule, "ShaderModule::load: IOContext is not open");
        return false;
    }
    const auto bytes = io.read_all_bytes(rep);
    if (!bytes || bytes->empty() || (bytes->size() % sizeof(u32)) != 0) {
        rep.report(ErrorAve::VkCreateShaderModule,
            "ShaderModule::load: invalid SPIR-V byte size");
        return false;
    }
    std::vector<u32> words(bytes->size() / sizeof(u32));
    std::memcpy(words.data(), bytes->data(), bytes->size());
    return create_from_spirv(device, words, rep);
}

void ShaderModule::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        vkDestroyShaderModule(m_device_state->handle, m_handle, m_device_state->allocator);
    }
    m_handle = VK_NULL_HANDLE;
    m_device = nullptr;
    m_device_state.reset();
}

PipelineLayout::PipelineLayout(PipelineLayout&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE)) {}

PipelineLayout& PipelineLayout::operator=(PipelineLayout&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
    }
    return *this;
}

bool PipelineLayout::create(
    const Device& device,
    std::span<const VkDescriptorSetLayout> set_layouts,
    std::span<const VkPushConstantRange> push_constants,
    Reporter rep
) {
    destroy();
    if (!device.valid()) {
        rep.report(ErrorAve::VkCreatePipelineLayout, "PipelineLayout::create: invalid Device");
        return false;
    }

    VkPipelineLayoutCreateInfo ci {};
    ci.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    ci.setLayoutCount         = static_cast<u32>(set_layouts.size());
    ci.pSetLayouts            = set_layouts.empty() ? nullptr : set_layouts.data();
    ci.pushConstantRangeCount = static_cast<u32>(push_constants.size());
    ci.pPushConstantRanges    = push_constants.empty() ? nullptr : push_constants.data();

    const VkResult res = vkCreatePipelineLayout(device.handle(), &ci, internal::vk_alloc_of(&device), &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreatePipelineLayout, "vkCreatePipelineLayout failed ({})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }
    m_device = &device;
    m_device_state = device.shared_state();
    return true;
}

void PipelineLayout::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(m_device_state->handle, m_handle, m_device_state->allocator);
    }
    m_handle = VK_NULL_HANDLE;
    m_device = nullptr;
    m_device_state.reset();
}

GraphicsPipeline::GraphicsPipeline(GraphicsPipeline&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE)) {}

GraphicsPipeline& GraphicsPipeline::operator=(GraphicsPipeline&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
    }
    return *this;
}

bool GraphicsPipeline::create(const Device& device, const GraphicsPipelineDesc& desc, Reporter rep) {
    destroy();
    if (!device.valid() || desc.layout == VK_NULL_HANDLE || desc.vertex_shader == VK_NULL_HANDLE) {
        rep.report(ErrorAve::VkCreateGraphicsPipeline,
            "GraphicsPipeline::create: invalid Device, layout, or vertex shader");
        return false;
    }

    std::vector<VkPipelineShaderStageCreateInfo> stages;
    VkPipelineShaderStageCreateInfo vs {};
    vs.sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vs.stage               = VK_SHADER_STAGE_VERTEX_BIT;
    vs.module              = desc.vertex_shader;
    vs.pName               = desc.vertex_entry.c_str();
    vs.pSpecializationInfo = desc.vertex_specialization;
    stages.push_back(vs);

    if (desc.fragment_shader != VK_NULL_HANDLE) {
        VkPipelineShaderStageCreateInfo fs {};
        fs.sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        fs.stage               = VK_SHADER_STAGE_FRAGMENT_BIT;
        fs.module              = desc.fragment_shader;
        fs.pName               = desc.fragment_entry.c_str();
        fs.pSpecializationInfo = desc.fragment_specialization;
        stages.push_back(fs);
    }

    const auto vi_holder = desc.vertex_input.to_create_info();
    const auto vi_info   = vi_holder.info();

    VkPipelineInputAssemblyStateCreateInfo ia {};
    ia.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = desc.topology;

    VkPipelineViewportStateCreateInfo vp {};
    vp.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount  = 1;

    VkPipelineRasterizationStateCreateInfo rs {};
    rs.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode             = desc.polygon_mode;
    rs.cullMode                = desc.cull_mode;
    rs.frontFace               = desc.front_face;
    rs.lineWidth               = 1.0f;
    rs.depthBiasEnable         = desc.depth_bias_enable ? VK_TRUE : VK_FALSE;
    rs.depthBiasConstantFactor = desc.depth_bias_constant;
    rs.depthBiasSlopeFactor    = desc.depth_bias_slope;

    VkPipelineMultisampleStateCreateInfo ms {};
    ms.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = desc.samples;

    VkPipelineDepthStencilStateCreateInfo ds {};
    ds.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable  = desc.depth_test ? VK_TRUE : VK_FALSE;
    ds.depthWriteEnable = desc.depth_write ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp   = desc.depth_compare;

    VkPipelineColorBlendAttachmentState cb_att {};
    cb_att.colorWriteMask      = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                 VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    cb_att.blendEnable         = desc.blend_enable ? VK_TRUE : VK_FALSE;
    cb_att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    cb_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cb_att.colorBlendOp        = VK_BLEND_OP_ADD;
    cb_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cb_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cb_att.alphaBlendOp        = VK_BLEND_OP_ADD;

    const bool no_color = desc.depth_only || (desc.render_pass == VK_NULL_HANDLE && desc.color_formats.empty());
    std::vector<VkPipelineColorBlendAttachmentState> cb_atts;
    if (!no_color) {
        if (!desc.blend_attachments.empty()) {
            cb_atts = desc.blend_attachments;
        } else {
            const usize att_count = (desc.render_pass == VK_NULL_HANDLE)
                ? desc.color_formats.size()
                : usize { 1 };
            cb_atts.assign(att_count, cb_att);
        }
    }
    VkPipelineColorBlendStateCreateInfo cb {};
    cb.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = static_cast<u32>(cb_atts.size());
    cb.pAttachments    = cb_atts.empty() ? nullptr : cb_atts.data();

    constexpr std::array dyn_states { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn {};
    dyn.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = static_cast<u32>(dyn_states.size());
    dyn.pDynamicStates    = dyn_states.data();

    VkPipelineRenderingCreateInfo dyn_render {};
    dyn_render.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    dyn_render.colorAttachmentCount    = static_cast<u32>(desc.color_formats.size());
    dyn_render.pColorAttachmentFormats = desc.color_formats.empty() ? nullptr : desc.color_formats.data();
    dyn_render.depthAttachmentFormat   = desc.depth_format;
    dyn_render.stencilAttachmentFormat = format_has_stencil(desc.depth_format) ? desc.depth_format : VK_FORMAT_UNDEFINED;

    VkGraphicsPipelineCreateInfo pci {};
    pci.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pci.pNext               = (desc.render_pass == VK_NULL_HANDLE) ? &dyn_render : nullptr;
    pci.stageCount          = static_cast<u32>(stages.size());
    pci.pStages             = stages.data();
    pci.pVertexInputState   = &vi_info;
    pci.pInputAssemblyState = &ia;
    pci.pViewportState      = &vp;
    pci.pRasterizationState = &rs;
    pci.pMultisampleState   = &ms;
    pci.pDepthStencilState  = &ds;
    pci.pColorBlendState    = &cb;
    pci.pDynamicState       = &dyn;
    pci.layout              = desc.layout;
    pci.renderPass          = desc.render_pass;
    pci.subpass             = desc.subpass;

    const VkResult res = vkCreateGraphicsPipelines(
        device.handle(),
        VK_NULL_HANDLE,
        1,
        &pci,
        internal::vk_alloc_of(&device),
        &m_handle
    );
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateGraphicsPipeline,
            "vkCreateGraphicsPipelines failed ({})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }
    m_device = &device;
    m_device_state = device.shared_state();
    return true;
}

void GraphicsPipeline::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        vkDestroyPipeline(m_device_state->handle, m_handle, m_device_state->allocator);
    }
    m_handle = VK_NULL_HANDLE;
    m_device = nullptr;
    m_device_state.reset();
}

ComputePipeline::ComputePipeline(ComputePipeline&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE)) {}

ComputePipeline& ComputePipeline::operator=(ComputePipeline&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
    }
    return *this;
}

bool ComputePipeline::create(const Device& device, const ComputePipelineDesc& desc, Reporter rep) {
    destroy();
    if (!device.valid() || desc.layout == VK_NULL_HANDLE || desc.compute_shader == VK_NULL_HANDLE) {
        rep.report(ErrorAve::VkCreateComputePipeline,
            "ComputePipeline::create: invalid Device, layout, or compute shader");
        return false;
    }

    VkPipelineShaderStageCreateInfo cs {};
    cs.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cs.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
    cs.module = desc.compute_shader;
    cs.pName  = desc.entry.c_str();

    VkComputePipelineCreateInfo pci {};
    pci.sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pci.stage  = cs;
    pci.layout = desc.layout;

    const VkResult res = vkCreateComputePipelines(
        device.handle(),
        VK_NULL_HANDLE,
        1,
        &pci,
        internal::vk_alloc_of(&device),
        &m_handle
    );
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateComputePipeline,
            "vkCreateComputePipelines failed ({})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }
    m_device = &device;
    m_device_state = device.shared_state();
    return true;
}

void ComputePipeline::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        vkDestroyPipeline(m_device_state->handle, m_handle, m_device_state->allocator);
    }
    m_handle = VK_NULL_HANDLE;
    m_device = nullptr;
    m_device_state.reset();
}

// ==================== DepthRenderPass ====================

DepthRenderPass::DepthRenderPass(DepthRenderPass&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_render_pass(std::exchange(other.m_render_pass, VK_NULL_HANDLE))
    , m_extent(std::exchange(other.m_extent, VkExtent2D { 0, 0 }))
    , m_framebuffers(std::move(other.m_framebuffers)) {}

DepthRenderPass& DepthRenderPass::operator=(DepthRenderPass&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device       = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_render_pass  = std::exchange(other.m_render_pass, VK_NULL_HANDLE);
        m_extent       = std::exchange(other.m_extent, VkExtent2D { 0, 0 });
        m_framebuffers = std::move(other.m_framebuffers);
    }
    return *this;
}

bool DepthRenderPass::create(
    const Device& device,
    VkFormat depth_format,
    VkExtent2D extent,
    std::span<const VkImageView> attachment_views,
    Reporter rep
) {
    destroy();
    if (!device.valid() || depth_format == VK_FORMAT_UNDEFINED || extent.width == 0 || extent.height == 0 || attachment_views.empty()) {
        rep.report(ErrorAve::VkCreateRenderPass, "DepthRenderPass::create: invalid arguments");
        return false;
    }

    VkAttachmentDescription depth_att {};
    depth_att.format         = depth_format;
    depth_att.samples        = VK_SAMPLE_COUNT_1_BIT;
    depth_att.loadOp         = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_att.storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
    depth_att.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depth_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth_att.initialLayout  = VK_IMAGE_LAYOUT_UNDEFINED;
    depth_att.finalLayout    = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

    VkAttachmentReference depth_ref { 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

    VkSubpassDescription subpass {};
    subpass.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.pDepthStencilAttachment = &depth_ref;

    std::array<VkSubpassDependency, 2> deps {};
    deps[0] = {
        VK_SUBPASS_EXTERNAL, 0,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0
    };
    deps[1] = {
        0, VK_SUBPASS_EXTERNAL,
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0
    };

    VkRenderPassCreateInfo rpci {};
    rpci.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = 1;
    rpci.pAttachments    = &depth_att;
    rpci.subpassCount    = 1;
    rpci.pSubpasses      = &subpass;
    rpci.dependencyCount = static_cast<u32>(deps.size());
    rpci.pDependencies   = deps.data();

    const VkResult res = vkCreateRenderPass(device.handle(), &rpci, internal::vk_alloc_of(&device), &m_render_pass);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateRenderPass, "DepthRenderPass: vkCreateRenderPass failed ({})", static_cast<i32>(res));
        m_render_pass = VK_NULL_HANDLE;
        return false;
    }

    m_device = &device;
    m_device_state = device.shared_state();
    m_extent = extent;
    m_framebuffers.resize(attachment_views.size());
    for (usize i = 0; i < attachment_views.size(); ++i) {
        if (!m_framebuffers[i].create(device, m_render_pass, std::span<const VkImageView>(&attachment_views[i], 1), extent, 1, rep)) {
            destroy();
            return false;
        }
    }
    return true;
}

void DepthRenderPass::destroy() noexcept {
    m_framebuffers.clear();
    if (m_render_pass != VK_NULL_HANDLE && m_device && m_device->valid()) {
        vkDestroyRenderPass(m_device->handle(), m_render_pass, internal::vk_alloc_of(m_device));
    }
    m_render_pass = VK_NULL_HANDLE;
    m_device = nullptr;
    m_device_state.reset();
    m_extent = { 0, 0 };
}

void DepthRenderPass::begin(VkCommandBuffer cmd, u32 image_index) const noexcept {
    if (!valid() || image_index >= m_framebuffers.size()) return;
    VkClearValue clear {};
    clear.depthStencil = { 1.0f, 0 };
    VkRenderPassBeginInfo bi {};
    bi.sType             = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    bi.renderPass        = m_render_pass;
    bi.framebuffer       = m_framebuffers[image_index].handle();
    bi.renderArea.offset = { 0, 0 };
    bi.renderArea.extent = m_extent;
    bi.clearValueCount   = 1;
    bi.pClearValues      = &clear;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport vp { 0.0f, 0.0f, static_cast<f32>(m_extent.width), static_cast<f32>(m_extent.height), 0.0f, 1.0f };
    VkRect2D sc { { 0, 0 }, m_extent };
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
}

void DepthRenderPass::end(VkCommandBuffer cmd) const noexcept {
    if (!valid()) return;
    vkCmdEndRenderPass(cmd);
}

// ============================================================================
// OffscreenTarget (Offscreen Color + optional Depth)
// ============================================================================

OffscreenTarget::OffscreenTarget(OffscreenTarget&& other) noexcept
    : m_device(std::exchange(other.m_device, nullptr))
    , m_device_state(std::move(other.m_device_state))
    , m_color(std::move(other.m_color))
    , m_depth(std::move(other.m_depth))
    , m_render_pass(std::move(other.m_render_pass))
    , m_load_render_pass(std::move(other.m_load_render_pass))
    , m_framebuffer(std::move(other.m_framebuffer))
    , m_final_color_layout(other.m_final_color_layout) {}

OffscreenTarget& OffscreenTarget::operator=(OffscreenTarget&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device             = std::exchange(other.m_device, nullptr);
        m_device_state = std::move(other.m_device_state);
        m_color              = std::move(other.m_color);
        m_depth              = std::move(other.m_depth);
        m_render_pass        = std::move(other.m_render_pass);
        m_load_render_pass   = std::move(other.m_load_render_pass);
        m_framebuffer        = std::move(other.m_framebuffer);
        m_final_color_layout = other.m_final_color_layout;
    }
    return *this;
}

bool OffscreenTarget::create(
    const Device& device,
    const OffscreenTargetCreateInfo& info,
    Reporter rep
) {
    destroy();
    if (!device.valid() || info.width == 0 || info.height == 0) {
        rep.report(ErrorAve::VkCreateImage, "OffscreenTarget::create: invalid Device or zero extent");
        return false;
    }

    const ImageUsage usage = info.color_usage.value() | ImageUsage::ColorAttachment;
    if (!m_color.create(device, ImageCreateInfo {
        .width      = info.width,
        .height     = info.height,
        .format     = info.color_format,
        .usage      = usage,
        .aspect     = ImageAspect::Color,
        .samples    = info.samples,
        .create_view = true
    }, rep)) {
        destroy();
        return false;
    }

    VkFormat resolved_depth = VK_FORMAT_UNDEFINED;
    if (info.enable_depth || info.depth_format != Format::Undefined) {
        resolved_depth = (info.depth_format != Format::Undefined)
            ? info.depth_format.vk()
            : device.physical_device().find_depth_format().value_or(VK_FORMAT_D32_SFLOAT);
        m_depth = Image::create_depth(device, info.width, info.height, resolved_depth, info.samples, rep);
        if (!m_depth.valid()) {
            destroy();
            return false;
        }
    }

    m_final_color_layout = info.final_color_layout.vk();

    if (!device.using_dynamic_rendering()) {
        RenderPassCreateInfo pass {
            .color_format       = m_color.format(),
            .depth_format       = resolved_depth,
            .samples            = info.samples.vk(),
            .color_load_op      = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .final_color_layout = m_final_color_layout
        };
        if (!m_render_pass.create(device, pass, rep)) {
            destroy();
            return false;
        }
        pass.color_load_op = VK_ATTACHMENT_LOAD_OP_LOAD;
        if (!m_load_render_pass.create(device, pass, rep)) {
            destroy();
            return false;
        }

        std::vector<VkImageView> views { m_color.view() };
        if (m_depth.valid()) {
            views.push_back(m_depth.view());
        }
        if (!m_framebuffer.create(
            device, m_render_pass.handle(), views,
            VkExtent2D { info.width, info.height }, 1, rep
        )) {
            destroy();
            return false;
        }
    }

    m_device = &device;
    m_device_state = device.shared_state();
    return true;
}

void OffscreenTarget::destroy() noexcept {
    m_framebuffer.destroy();
    m_load_render_pass.destroy();
    m_render_pass.destroy();
    m_depth.destroy();
    m_color.destroy();
    m_device = nullptr;
}

void OffscreenTarget::begin(
    VkCommandBuffer cmd,
    f32 clear_r,
    f32 clear_g,
    f32 clear_b,
    f32 clear_a,
    f32 clear_depth,
    u32 clear_stencil,
    bool preserve_color
) noexcept {
    if (!valid() || !m_device || cmd == VK_NULL_HANDLE) return;
    if (m_color.layout() == VK_IMAGE_LAYOUT_UNDEFINED) preserve_color = false;
    const VkExtent2D ext = m_color.extent();

    if (m_device->using_dynamic_rendering()) {
        UploadContext::cmd_image_barrier(
            cmd,
            m_color.handle(),
            m_color.layout(),
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            preserve_color ? VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                           : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
        );
        m_color.set_layout(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

        if (m_depth.valid()) {
            UploadContext::cmd_image_barrier(
                cmd,
                m_depth.handle(),
                m_depth.layout(),
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                0,
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                { m_depth.aspect(), 0, 1, 0, 1 }
            );
            m_depth.set_layout(VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        }

        VkRenderingAttachmentInfo color_att {};
        color_att.sType            = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        color_att.imageView        = m_color.view();
        color_att.imageLayout      = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color_att.loadOp           = preserve_color ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
        color_att.storeOp          = VK_ATTACHMENT_STORE_OP_STORE;
        color_att.clearValue.color = { { clear_r, clear_g, clear_b, clear_a } };

        VkRenderingAttachmentInfo depth_att {};
        if (m_depth.valid()) {
            depth_att.sType                   = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            depth_att.imageView               = m_depth.view();
            depth_att.imageLayout             = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            depth_att.loadOp                  = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depth_att.storeOp                 = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            depth_att.clearValue.depthStencil = { clear_depth, clear_stencil };
        }

        VkRenderingInfo ri {};
        ri.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
        ri.renderArea           = { { 0, 0 }, ext };
        ri.layerCount           = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments    = &color_att;
        ri.pDepthAttachment     = m_depth.valid() ? &depth_att : nullptr;
        ri.pStencilAttachment   = (m_depth.valid() && format_has_stencil(m_depth.format())) ? &depth_att : nullptr;

        m_device->cmd_begin_rendering(cmd, ri);
    } else {
        std::array<VkClearValue, 2> clears {};
        clears[0].color        = { { clear_r, clear_g, clear_b, clear_a } };
        clears[1].depthStencil = { clear_depth, clear_stencil };

        VkRenderPassBeginInfo rbi {};
        rbi.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rbi.renderPass      = preserve_color && m_load_render_pass.valid() ? m_load_render_pass.handle() : m_render_pass.handle();
        rbi.framebuffer     = m_framebuffer.handle();
        rbi.renderArea      = { { 0, 0 }, ext };
        rbi.clearValueCount = m_depth.valid() ? 2u : 1u;
        rbi.pClearValues    = clears.data();

        vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    }

    GraphicsContext(*m_device, cmd).set_viewport_scissor(ext);
}

void OffscreenTarget::end(VkCommandBuffer cmd) noexcept {
    if (!valid() || !m_device || cmd == VK_NULL_HANDLE) return;

    if (m_device->using_dynamic_rendering()) {
        m_device->cmd_end_rendering(cmd);
        if (m_final_color_layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL &&
            m_final_color_layout != VK_IMAGE_LAYOUT_UNDEFINED) {
            UploadContext::cmd_image_barrier(
                cmd,
                m_color.handle(),
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                m_final_color_layout,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_MEMORY_READ_BIT,
                { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
            );
            m_color.set_layout(m_final_color_layout);
        }
    } else {
        vkCmdEndRenderPass(cmd);
        m_color.set_layout(m_final_color_layout);
    }
}

bool QueryPool::try_get_results(std::span<u64> out, u32 first_query) const noexcept {
    if (!valid() || !m_device || out.empty() || first_query >= m_count || out.size() > (m_count - first_query)) {
        return false;
    }
    const VkResult res = vkGetQueryPoolResults(
        m_device->handle(),
        m_handle,
        first_query,
        static_cast<u32>(out.size()),
        out.size_bytes(),
        out.data(),
        sizeof(u64),
        VK_QUERY_RESULT_64_BIT
    );
    return res == VK_SUCCESS;
}

} // namespace ave0

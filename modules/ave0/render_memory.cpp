#ifdef __ANDROID__
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#endif
#include <vk_mem_alloc.h>

#include <ave0/render/buffer.h>
#include <ave0/render/image.h>
#include <ave0/render/sampler.h>
#include <ave0/render/upload_context.h>

#include <cstring>
#include <utility>

namespace ave0 {

namespace internal {

    [[nodiscard]] inline VmaAllocationCreateInfo make_vma_alloc_info(
        MemoryUsage usage,
        bool persistent_map
    ) noexcept {
        VmaAllocationCreateInfo ai {};
        switch (usage) {
        case MemoryUsage::GpuOnly:
            ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
            break;
        case MemoryUsage::CpuToGpu:
            ai.usage = VMA_MEMORY_USAGE_AUTO;
            ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
            if (persistent_map) ai.flags |= VMA_ALLOCATION_CREATE_MAPPED_BIT;
            break;
        case MemoryUsage::GpuToCpu:
            ai.usage = VMA_MEMORY_USAGE_AUTO;
            ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
            if (persistent_map) ai.flags |= VMA_ALLOCATION_CREATE_MAPPED_BIT;
            break;
        }
        return ai;
    }

} // namespace internal

// ============================================================================
// Buffer
// ============================================================================

Buffer::Buffer(Buffer&& other) noexcept
    : m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE))
    , m_allocation(std::exchange(other.m_allocation, nullptr))
    , m_size(std::exchange(other.m_size, 0))
    , m_memory_usage(other.m_memory_usage)
    , m_mapped(std::exchange(other.m_mapped, nullptr))
    , m_persistent_mapped(std::exchange(other.m_persistent_mapped, false)) {}

Buffer& Buffer::operator=(Buffer&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device_state = std::move(other.m_device_state);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
        m_allocation = std::exchange(other.m_allocation, nullptr);
        m_size = std::exchange(other.m_size, 0);
        m_memory_usage = other.m_memory_usage;
        m_mapped = std::exchange(other.m_mapped, nullptr);
        m_persistent_mapped = std::exchange(other.m_persistent_mapped, false);
    }
    return *this;
}

bool Buffer::create(const Device& device, const BufferCreateInfo& info, Reporter rep) {
    return create_on(device.shared_state(), info, rep);
}

bool Buffer::create_on(const std::shared_ptr<DeviceState>& state, const BufferCreateInfo& info, Reporter rep) {
    destroy();
    if (!state || !state->handle || !state->vma) {
        rep.report(ErrorAve::VkCreateBuffer, "Buffer::create: invalid Device or VMA allocator");
        return false;
    }
    if (info.size == 0) {
        rep.report(ErrorAve::VkCreateBuffer, "Buffer::create: size must be > 0");
        return false;
    }
    if (info.usage == BufferUsage::None) {
        rep.report(ErrorAve::VkCreateBuffer, "Buffer::create: usage must be non-zero");
        return false;
    }

    VkBufferCreateInfo bci {};
    bci.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size        = info.size;
    bci.usage       = info.usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    const bool want_map = info.persistent_map && (info.memory_usage != MemoryUsage::GpuOnly);
    const VmaAllocationCreateInfo aci = internal::make_vma_alloc_info(info.memory_usage, want_map);
    VmaAllocationInfo alloc_info {};

    const VkResult res = vmaCreateBuffer(
        state->vma,
        &bci,
        &aci,
        &m_handle,
        &m_allocation,
        &alloc_info
    );
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateBuffer,
            "vmaCreateBuffer failed (size={}, VkResult={})", info.size, static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        m_allocation = nullptr;
        return false;
    }

    m_device_state      = state;
    m_size              = info.size;
    m_memory_usage      = info.memory_usage;
    m_persistent_mapped = want_map;
    m_mapped            = want_map ? alloc_info.pMappedData : nullptr;
    return true;
}

void Buffer::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->vma) {
        if (m_mapped && !m_persistent_mapped) {
            vmaUnmapMemory(m_device_state->vma, m_allocation);
        }
        vmaDestroyBuffer(m_device_state->vma, m_handle, m_allocation);
    }
    m_device_state.reset();
    m_handle            = VK_NULL_HANDLE;
    m_allocation        = nullptr;
    m_size              = 0;
    m_mapped            = nullptr;
    m_persistent_mapped = false;
}

void* Buffer::map(Reporter rep) {
    if (!valid() || !m_device_state || !m_device_state->vma) {
        rep.report(ErrorAve::VkMapBuffer, "Buffer::map: invalid buffer");
        return nullptr;
    }
    if (m_mapped) return m_mapped;
    const VkResult res = vmaMapMemory(m_device_state->vma, m_allocation, &m_mapped);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkMapBuffer, "vmaMapMemory failed (VkResult={})", static_cast<i32>(res));
        m_mapped = nullptr;
        return nullptr;
    }
    return m_mapped;
}

void Buffer::unmap() noexcept {
    if (m_mapped && !m_persistent_mapped && m_device_state && m_device_state->vma) {
        vmaUnmapMemory(m_device_state->vma, m_allocation);
        m_mapped = nullptr;
    }
}

bool Buffer::write(const void* data, VkDeviceSize size, VkDeviceSize offset, Reporter rep) {
    if (!data || size == 0) return true;
    if (!valid() || offset > m_size || size > (m_size - offset)) {
        rep.report(ErrorAve::VkMapBuffer,
            "Buffer::write: out of bounds (offset={}, size={}, capacity={})", offset, size, m_size);
        return false;
    }
    const bool already_mapped = (m_mapped != nullptr);
    void* ptr = already_mapped ? m_mapped : map(rep);
    if (!ptr) return false;

    std::memcpy(static_cast<std::byte*>(ptr) + offset, data, static_cast<usize>(size));
    const bool ok = flush(offset, size, rep);
    if (!already_mapped) unmap();
    return ok;
}

bool Buffer::flush(VkDeviceSize offset, VkDeviceSize size, Reporter rep) const {
    if (!valid() || !m_device_state || !m_device_state->vma) return false;
    const VkResult res = vmaFlushAllocation(m_device_state->vma, m_allocation, offset, size);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkMapBuffer, "vmaFlushAllocation failed (VkResult={})", static_cast<i32>(res));
        return false;
    }
    return true;
}

bool Buffer::invalidate(VkDeviceSize offset, VkDeviceSize size, Reporter rep) const {
    if (!valid() || !m_device_state || !m_device_state->vma) return false;
    const VkResult res = vmaInvalidateAllocation(m_device_state->vma, m_allocation, offset, size);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkMapBuffer, "vmaInvalidateAllocation failed (VkResult={})", static_cast<i32>(res));
        return false;
    }
    return true;
}

Buffer Buffer::create_staging(const Device& device, VkDeviceSize size, Reporter rep) {
    return staging_on(device.shared_state(), size, rep);
}

Buffer Buffer::staging_on(const std::shared_ptr<DeviceState>& state, VkDeviceSize size, Reporter rep) {
    Buffer buf;
    (void)buf.create_on(state, BufferCreateInfo {
        .size           = size,
        .usage          = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .memory_usage   = MemoryUsage::CpuToGpu,
        .persistent_map = true
    }, rep);
    return buf;
}

Buffer Buffer::create_uniform(const Device& device, VkDeviceSize size, Reporter rep) {
    Buffer buf;
    (void)buf.create(device, BufferCreateInfo {
        .size           = size,
        .usage          = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        .memory_usage   = MemoryUsage::CpuToGpu,
        .persistent_map = true
    }, rep);
    return buf;
}

Buffer Buffer::create_vertex(const Device& device, VkDeviceSize size, Reporter rep) {
    Buffer buf;
    (void)buf.create(device, BufferCreateInfo {
        .size           = size,
        .usage          = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .memory_usage   = MemoryUsage::GpuOnly,
        .persistent_map = false
    }, rep);
    return buf;
}

Buffer Buffer::create_index(const Device& device, VkDeviceSize size, Reporter rep) {
    Buffer buf;
    (void)buf.create(device, BufferCreateInfo {
        .size           = size,
        .usage          = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .memory_usage   = MemoryUsage::GpuOnly,
        .persistent_map = false
    }, rep);
    return buf;
}

Buffer Buffer::create_storage(const Device& device, VkDeviceSize size, MemoryUsage usage, Reporter rep) {
    Buffer buf;
    (void)buf.create(device, BufferCreateInfo {
        .size           = size,
        .usage          = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .memory_usage   = usage,
        .persistent_map = (usage != MemoryUsage::GpuOnly)
    }, rep);
    return buf;
}

// ============================================================================
// ImageView
// ============================================================================

ImageView::ImageView(ImageView&& other) noexcept
    : m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE)) {}

ImageView& ImageView::operator=(ImageView&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device_state = std::move(other.m_device_state);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
    }
    return *this;
}

bool ImageView::create(const Device& device, const ImageViewCreateInfo& info, Reporter rep) {
    destroy();
    if (!device.valid() || info.image == VK_NULL_HANDLE) {
        rep.report(ErrorAve::VkCreateImageView, "ImageView::create: invalid Device or VkImage");
        return false;
    }

    VkImageViewCreateInfo ci {};
    ci.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ci.image                           = info.image;
    ci.viewType                        = info.view_type;
    ci.format                          = info.format;
    ci.subresourceRange.aspectMask     = info.aspect;
    ci.subresourceRange.baseMipLevel   = info.base_mip_level;
    ci.subresourceRange.levelCount     = info.level_count;
    ci.subresourceRange.baseArrayLayer = info.base_array_layer;
    ci.subresourceRange.layerCount     = info.layer_count;

    const VkAllocationCallbacks* alloc = (device.instance() && device.instance()->context())
        ? device.instance()->context()->vk_allocator()
        : nullptr;
    const VkResult res = vkCreateImageView(device.handle(), &ci, alloc, &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateImageView,
            "vkCreateImageView failed (VkResult={})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }
    m_device_state = device.shared_state();
    return true;
}

void ImageView::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        vkDestroyImageView(m_device_state->handle, m_handle, m_device_state->allocator);
    }
    m_handle = VK_NULL_HANDLE;
    m_device_state.reset();
}

// ============================================================================
// Image
// ============================================================================

Image::Image(Image&& other) noexcept
    : m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE))
    , m_allocation(std::exchange(other.m_allocation, nullptr))
    , m_view(std::move(other.m_view))
    , m_format(other.m_format)
    , m_extent(other.m_extent)
    , m_depth(other.m_depth)
    , m_array_layers(other.m_array_layers)
    , m_mip_levels(other.m_mip_levels)
    , m_aspect(other.m_aspect)
    , m_layout(other.m_layout) {}

Image& Image::operator=(Image&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device_state = std::move(other.m_device_state);
        m_handle       = std::exchange(other.m_handle, VK_NULL_HANDLE);
        m_allocation   = std::exchange(other.m_allocation, nullptr);
        m_view         = std::move(other.m_view);
        m_format       = other.m_format;
        m_extent       = other.m_extent;
        m_depth        = other.m_depth;
        m_array_layers = other.m_array_layers;
        m_mip_levels   = other.m_mip_levels;
        m_aspect       = other.m_aspect;
        m_layout       = other.m_layout;
    }
    return *this;
}

bool Image::create(const Device& device, const ImageCreateInfo& info, Reporter rep) {
    destroy();
    if (!device.valid() || !device.vma_allocator()) {
        rep.report(ErrorAve::VkCreateImage, "Image::create: invalid Device or VMA allocator");
        return false;
    }
    if (info.width == 0 || info.height == 0) {
        rep.report(ErrorAve::VkCreateImage, "Image::create: width/height must be > 0");
        return false;
    }

    VkImageCreateInfo ici {};
    ici.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.flags         = info.flags;
    ici.imageType     = info.image_type;
    ici.format        = info.format;
    ici.extent        = VkExtent3D { info.width, info.height, (info.image_type == VK_IMAGE_TYPE_3D) ? info.depth : 1u };
    ici.mipLevels     = info.mip_levels;
    ici.arrayLayers   = info.array_layers;
    ici.samples       = info.samples;
    ici.tiling        = info.tiling;
    ici.usage         = info.usage;
    ici.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo aci {};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

    const VkResult res = vmaCreateImage(
        device.vma_allocator(),
        &ici,
        &aci,
        &m_handle,
        &m_allocation,
        nullptr
    );
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateImage,
            "vmaCreateImage failed ({}x{}, VkResult={})", info.width, info.height, static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        m_allocation = nullptr;
        return false;
    }

    m_device_state = device.shared_state();
    m_format       = info.format;
    m_extent       = VkExtent2D { info.width, info.height };
    m_depth        = (info.image_type == VK_IMAGE_TYPE_3D) ? info.depth : 1u;
    m_array_layers = info.array_layers;
    m_mip_levels   = info.mip_levels;
    m_aspect       = info.aspect;
    m_layout       = VK_IMAGE_LAYOUT_UNDEFINED;

    if (info.create_view) {
        VkImageViewType view_type = VK_IMAGE_VIEW_TYPE_2D;
        if (info.image_type == VK_IMAGE_TYPE_1D) {
            view_type = (info.array_layers > 1) ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D;
        } else if (info.image_type == VK_IMAGE_TYPE_3D) {
            view_type = VK_IMAGE_VIEW_TYPE_3D;
        } else if ((info.flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT) != 0 &&
                   info.array_layers >= 6 && (info.array_layers % 6) == 0) {
            view_type = (info.array_layers > 6) ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE;
        } else if (info.array_layers > 1) {
            view_type = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        }
        const bool view_ok = m_view.create(device, ImageViewCreateInfo {
            .image       = m_handle,
            .format      = info.format,
            .aspect      = info.aspect,
            .view_type   = view_type,
            .level_count = info.mip_levels,
            .layer_count = info.array_layers
        }, rep);
        if (!view_ok) {
            destroy();
            return false;
        }
    }
    return true;
}

void Image::destroy() noexcept {
    m_view.destroy();
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->vma) {
        vmaDestroyImage(m_device_state->vma, m_handle, m_allocation);
    }
    m_device_state.reset();
    m_handle     = VK_NULL_HANDLE;
    m_allocation = nullptr;
    m_format     = VK_FORMAT_UNDEFINED;
    m_extent     = { 0, 0 };
    m_mip_levels = 1;
    m_layout     = VK_IMAGE_LAYOUT_UNDEFINED;
}

Image Image::create_depth(
    const Device& device,
    u32 width,
    u32 height,
    FormatField depth_format,
    SampleCountField samples,
    Reporter rep
) {
    const ImageAspect depth_aspect = format_has_stencil(depth_format)
        ? ImageAspect::DepthStencil
        : ImageAspect::Depth;
    Image img;
    (void)img.create(device, ImageCreateInfo {
        .width        = width,
        .height       = height,
        .mip_levels   = 1,
        .array_layers = 1,
        .format       = depth_format,
        .usage        = ImageUsage::DepthStencilAttachment,
        .aspect       = depth_aspect,
        .samples      = samples,
        .create_view  = true
    }, rep);
    return img;
}

// ============================================================================
// Sampler
// ============================================================================

Sampler::Sampler(Sampler&& other) noexcept
    : m_device_state(std::move(other.m_device_state))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE)) {}

Sampler& Sampler::operator=(Sampler&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device_state = std::move(other.m_device_state);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
    }
    return *this;
}

bool Sampler::create(const Device& device, const SamplerCreateInfo& info, Reporter rep) {
    destroy();
    if (!device.valid()) {
        rep.report(ErrorAve::VkCreateSampler, "Sampler::create: invalid Device");
        return false;
    }

    bool enable_aniso = info.anisotropy_enable;
    f32 max_aniso = info.max_anisotropy;
    if (enable_aniso) {
        if (device.physical_device().info().features.samplerAnisotropy == VK_FALSE) {
            rep.report(ErrorAve::VkCreateSampler,
                "Sampler::create: anisotropy requested but physical device lacks samplerAnisotropy");
            return false;
        }
        if (max_aniso < 1.0f) {
            rep.report(ErrorAve::VkCreateSampler,
                "Sampler::create: max_anisotropy ({}) must be >= 1.0", max_aniso);
            return false;
        }
        const f32 dev_max = device.physical_device().info().properties.limits.maxSamplerAnisotropy;
        if (dev_max >= 1.0f && max_aniso > dev_max) {
            max_aniso = dev_max;
        }
    }

    VkSamplerCreateInfo ci {};
    ci.sType                   = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    ci.magFilter               = info.mag_filter;
    ci.minFilter               = info.min_filter;
    ci.mipmapMode              = info.mipmap_mode;
    ci.addressModeU            = info.address_u;
    ci.addressModeV            = info.address_v;
    ci.addressModeW            = info.address_w;
    ci.mipLodBias              = info.mip_lod_bias;
    ci.anisotropyEnable        = enable_aniso ? VK_TRUE : VK_FALSE;
    ci.maxAnisotropy           = max_aniso;
    ci.compareEnable           = info.compare_enable ? VK_TRUE : VK_FALSE;
    ci.compareOp               = info.compare_op;
    ci.minLod                  = info.min_lod;
    ci.maxLod                  = info.max_lod;
    ci.borderColor             = info.border_color;
    ci.unnormalizedCoordinates = info.unnormalized_coordinates ? VK_TRUE : VK_FALSE;

    const VkAllocationCallbacks* alloc = (device.instance() && device.instance()->context())
        ? device.instance()->context()->vk_allocator()
        : nullptr;
    const VkResult res = vkCreateSampler(device.handle(), &ci, alloc, &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateSampler, "vkCreateSampler failed (VkResult={})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }
    m_device_state = device.shared_state();
    return true;
}

void Sampler::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        vkDestroySampler(m_device_state->handle, m_handle, m_device_state->allocator);
    }
    m_handle = VK_NULL_HANDLE;
    m_device_state.reset();
}

// ============================================================================
// UploadContext
// ============================================================================

UploadContext::UploadContext(UploadContext&& other) noexcept
    : m_device_state(std::move(other.m_device_state))
    , m_pool(std::exchange(other.m_pool, VK_NULL_HANDLE))
    , m_fence(std::exchange(other.m_fence, VK_NULL_HANDLE))
    , m_queue(std::exchange(other.m_queue, VK_NULL_HANDLE)) {}

UploadContext& UploadContext::operator=(UploadContext&& other) noexcept {
    if (this != &other) {
        destroy();
        m_device_state = std::move(other.m_device_state);
        m_pool   = std::exchange(other.m_pool, VK_NULL_HANDLE);
        m_fence  = std::exchange(other.m_fence, VK_NULL_HANDLE);
        m_queue  = std::exchange(other.m_queue, VK_NULL_HANDLE);
    }
    return *this;
}

bool UploadContext::create(const Device& device, Reporter rep) {
    destroy();
    if (!device.valid() || !device.queue_families().graphics) {
        rep.report(ErrorAve::VkCreateCommandPool, "UploadContext::create: invalid Device or graphics queue");
        return false;
    }

    const VkAllocationCallbacks* alloc = (device.instance() && device.instance()->context())
        ? device.instance()->context()->vk_allocator()
        : nullptr;

    VkCommandPoolCreateInfo pci {};
    pci.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = *device.queue_families().graphics;

    VkResult res = vkCreateCommandPool(device.handle(), &pci, alloc, &m_pool);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateCommandPool,
            "UploadContext: vkCreateCommandPool failed (VkResult={})", static_cast<i32>(res));
        return false;
    }

    VkFenceCreateInfo fci {};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    res = vkCreateFence(device.handle(), &fci, alloc, &m_fence);
    if (res != VK_SUCCESS) {
        vkDestroyCommandPool(device.handle(), m_pool, alloc);
        m_pool = VK_NULL_HANDLE;
        rep.report(ErrorAve::VkCreateSyncObjects,
            "UploadContext: vkCreateFence failed (VkResult={})", static_cast<i32>(res));
        return false;
    }

    m_device_state = device.shared_state();
    m_queue  = device.graphics_queue();
    return true;
}

void UploadContext::destroy() noexcept {
    if (m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
        if (m_fence != VK_NULL_HANDLE) vkDestroyFence(m_device_state->handle, m_fence, m_device_state->allocator);
        if (m_pool  != VK_NULL_HANDLE) vkDestroyCommandPool(m_device_state->handle, m_pool, m_device_state->allocator);
    }
    m_device_state.reset();
    m_pool   = VK_NULL_HANDLE;
    m_fence  = VK_NULL_HANDLE;
    m_queue  = VK_NULL_HANDLE;
}

bool UploadContext::submit_immediate(
    const std::function<void(VkCommandBuffer)>& record_fn,
    Reporter rep
) const {
    if (!valid() || !record_fn) {
        rep.report(ErrorAve::VkDrawFrame, "UploadContext::submit_immediate: invalid context or callback");
        return false;
    }

    VkCommandBufferAllocateInfo ai {};
    ai.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ai.commandPool        = m_pool;
    ai.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkResult res = vkAllocateCommandBuffers(m_device_state->handle, &ai, &cmd);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkAllocateCommandBuffers,
            "UploadContext: vkAllocateCommandBuffers failed ({})", static_cast<i32>(res));
        return false;
    }

    VkCommandBufferBeginInfo bi {};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

    res = vkBeginCommandBuffer(cmd, &bi);
    if (res != VK_SUCCESS) {
        vkFreeCommandBuffers(m_device_state->handle, m_pool, 1, &cmd);
        rep.report(ErrorAve::VkDrawFrame, "UploadContext: vkBeginCommandBuffer failed ({})", static_cast<i32>(res));
        return false;
    }

    try {
        record_fn(cmd);
    } catch (...) {
        vkFreeCommandBuffers(m_device_state->handle, m_pool, 1, &cmd);
        throw;
    }

    res = vkEndCommandBuffer(cmd);
    if (res != VK_SUCCESS) {
        vkFreeCommandBuffers(m_device_state->handle, m_pool, 1, &cmd);
        rep.report(ErrorAve::VkDrawFrame, "UploadContext: vkEndCommandBuffer failed ({})", static_cast<i32>(res));
        return false;
    }

    if (vkResetFences(m_device_state->handle, 1, &m_fence) != VK_SUCCESS) {
        vkFreeCommandBuffers(m_device_state->handle, m_pool, 1, &cmd);
        rep.report(ErrorAve::VkDrawFrame, "UploadContext: fence reset failed");
        return false;
    }

    VkSubmitInfo si {};
    si.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers    = &cmd;

    res = vkQueueSubmit(m_queue, 1, &si, m_fence);
    if (res == VK_SUCCESS) {
        res = vkWaitForFences(m_device_state->handle, 1, &m_fence, VK_TRUE, UINT64_MAX);
    }

    vkFreeCommandBuffers(m_device_state->handle, m_pool, 1, &cmd);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkDrawFrame, "UploadContext: submit/wait failed ({})", static_cast<i32>(res));
        return false;
    }
    return true;
}

bool UploadContext::upload_buffer(
    const void* src_data,
    VkDeviceSize size,
    Buffer& dst_buffer,
    VkDeviceSize dst_offset,
    Reporter rep
) const {
    if (!valid() || !dst_buffer.valid() || dst_buffer.m_device_state != m_device_state) {
        rep.report(ErrorAve::VkCreateBuffer, "UploadContext::upload_buffer: invalid context or target buffer");
        return false;
    }
    if (size == 0) return true;
    if (!src_data || dst_offset > dst_buffer.size() || size > dst_buffer.size() - dst_offset) {
        rep.report(ErrorAve::VkCreateBuffer, "UploadContext::upload_buffer: invalid source or destination range");
        return false;
    }

    Buffer staging = Buffer::staging_on(m_device_state, size, rep);
    if (!staging.valid() || !staging.write(src_data, size, 0, rep)) {
        return false;
    }

    return submit_immediate([&](VkCommandBuffer cmd) {
        VkBufferCopy region {};
        region.srcOffset = 0;
        region.dstOffset = dst_offset;
        region.size      = size;
        vkCmdCopyBuffer(cmd, staging.handle(), dst_buffer.handle(), 1, &region);
    }, rep);
}

void UploadContext::cmd_transition_image_layout(
    VkCommandBuffer cmd,
    VkImage image,
    VkImageAspectFlags aspect,
    VkImageLayout old_layout,
    VkImageLayout new_layout,
    u32 mip_levels,
    u32 array_layers
) noexcept {
    VkImageMemoryBarrier barrier {};
    barrier.sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout                       = old_layout;
    barrier.newLayout                       = new_layout;
    barrier.srcQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
    barrier.image                           = image;
    barrier.subresourceRange.aspectMask     = aspect;
    barrier.subresourceRange.baseMipLevel   = 0;
    barrier.subresourceRange.levelCount     = mip_levels;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount     = array_layers;

    VkPipelineStageFlags src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkPipelineStageFlags dst_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;

    if (old_layout == VK_IMAGE_LAYOUT_UNDEFINED && new_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_UNDEFINED && new_layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        dst_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR) {
        barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.dstAccessMask = 0;
        src_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dst_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    } else {
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        src_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        dst_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    }

    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

namespace internal {
    // Core Vulkan uncompressed color formats are grouped by texel width.
    static u32 texel_bytes(VkFormat f) noexcept {
        if (f < VK_FORMAT_R4G4_UNORM_PACK8) return 0;
        if (f == VK_FORMAT_R4G4_UNORM_PACK8) return 1;
        if (f <= VK_FORMAT_A1R5G5B5_UNORM_PACK16) return 2;
        if (f <= VK_FORMAT_R8_SRGB) return 1;
        if (f <= VK_FORMAT_R8G8_SRGB) return 2;
        if (f <= VK_FORMAT_B8G8R8_SRGB) return 3;
        if (f <= VK_FORMAT_A2B10G10R10_SINT_PACK32) return 4;
        if (f <= VK_FORMAT_R16G16B16A16_SFLOAT) return 2 * (1 + (f - VK_FORMAT_R16_UNORM) / 7);
        if (f <= VK_FORMAT_R32G32B32A32_SFLOAT) return 4 * (1 + (f - VK_FORMAT_R32_UINT) / 3);
        if (f <= VK_FORMAT_R64G64B64A64_SFLOAT) return 8 * (1 + (f - VK_FORMAT_R64_UINT) / 3);
        if (f <= VK_FORMAT_E5B9G9R9_UFLOAT_PACK32) return 4;
        return 0;
    }

    static bool fits_upload(const Image& image, VkExtent3D extent, VkDeviceSize bytes) noexcept {
        const auto limit = image.extent_3d();
        const auto stride = texel_bytes(image.format());
        if (!stride || !extent.width || !extent.height || !extent.depth ||
            extent.width > limit.width || extent.height > limit.height || extent.depth > limit.depth) return false;
        return bytes / stride / extent.width / extent.height / extent.depth >= image.array_layers();
    }
}

bool UploadContext::upload_image(
    const void* pixels,
    VkDeviceSize byte_size,
    Image& dst_image,
    Reporter rep
) const {
    if (!valid() || !dst_image.valid() || dst_image.m_device_state != m_device_state || !pixels || byte_size == 0) {
        rep.report(ErrorAve::VkImageUpload, "UploadContext::upload_image: invalid arguments");
        return false;
    }

    const VkExtent3D extent { dst_image.extent().width, dst_image.extent().height, 1 };
    if (!internal::fits_upload(dst_image, extent, byte_size)) {
        rep.report(ErrorAve::VkImageUpload, "Invalid image region, unsupported format or insufficient pixel bytes");
        return false;
    }
    Buffer staging = Buffer::staging_on(m_device_state, byte_size, rep);
    if (!staging.valid() || !staging.write(pixels, byte_size, 0, rep)) {
        return false;
    }

    const bool ok = submit_immediate([&](VkCommandBuffer cmd) {
        cmd_transition_image_layout(
            cmd, dst_image.handle(), dst_image.aspect(),
            dst_image.layout(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            dst_image.mip_levels(), dst_image.array_layers()
        );

        VkBufferImageCopy region {};
        region.imageSubresource.aspectMask = dst_image.aspect();
        region.imageSubresource.mipLevel   = 0;
        region.imageSubresource.layerCount = dst_image.array_layers();
        region.imageExtent = VkExtent3D { dst_image.extent().width, dst_image.extent().height, 1 };

        vkCmdCopyBufferToImage(
            cmd, staging.handle(), dst_image.handle(),
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region
        );

        cmd_transition_image_layout(
            cmd, dst_image.handle(), dst_image.aspect(),
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            dst_image.mip_levels(), dst_image.array_layers()
        );
    }, rep);

    if (ok) {
        dst_image.set_layout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    return ok;
}

bool UploadContext::upload_image_3d(
    const void* pixels,
    VkDeviceSize byte_size,
    Image& dst_image,
    VkExtent3D extent,
    VkPipelineStageFlags final_stage,
    Reporter rep
) const {
    if (!valid() || !dst_image.valid() || dst_image.m_device_state != m_device_state || !pixels || byte_size == 0) {
        rep.report(ErrorAve::VkImageUpload, "UploadContext::upload_image_3d: invalid arguments");
        return false;
    }

    if (!internal::fits_upload(dst_image, extent, byte_size)) {
        rep.report(ErrorAve::VkImageUpload, "Invalid image region, unsupported format or insufficient pixel bytes");
        return false;
    }
    Buffer staging = Buffer::staging_on(m_device_state, byte_size, rep);
    if (!staging.valid() || !staging.write(pixels, byte_size, 0, rep)) {
        return false;
    }

    const bool ok = submit_immediate([&](VkCommandBuffer cmd) {
        const VkImageSubresourceRange range {
            dst_image.aspect(), 0, dst_image.mip_levels(), 0, dst_image.array_layers()
        };
        const VkImageLayout old_layout = dst_image.layout();
        const VkPipelineStageFlags pre_src_stage = (old_layout == VK_IMAGE_LAYOUT_UNDEFINED)
            ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT
            : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        const VkAccessFlags pre_src_access = (old_layout == VK_IMAGE_LAYOUT_UNDEFINED)
            ? VkAccessFlags{0}
            : VkAccessFlags{VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};

        cmd_image_barrier(
            cmd,
            dst_image.handle(),
            old_layout,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            pre_src_stage,
            pre_src_access,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            range
        );

        VkBufferImageCopy region {};
        region.imageSubresource = { dst_image.aspect(), 0, 0, dst_image.array_layers() };
        region.imageExtent      = extent;
        vkCmdCopyBufferToImage(
            cmd,
            staging.handle(),
            dst_image.handle(),
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1,
            &region
        );

        cmd_image_barrier(
            cmd,
            dst_image.handle(),
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            final_stage,
            VK_ACCESS_SHADER_READ_BIT,
            range
        );
    }, rep);

    if (ok) {
        dst_image.set_layout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    return ok;
}

bool UploadContext::copy_sampled_image(const Image& src, Image& dst, Reporter rep) const {
    constexpr auto read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr auto from = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    constexpr auto to = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    const auto compatible = [this](const Image& image) {
        return image.valid() && image.m_device_state == m_device_state &&
               image.aspect() == VK_IMAGE_ASPECT_COLOR_BIT && image.depth() == 1 &&
               image.array_layers() == 1 && image.mip_levels() == 1;
    };
    if (!valid() || !compatible(src) || !compatible(dst) || src.handle() == dst.handle() ||
        src.format() != dst.format() || src.extent().width != dst.extent().width ||
        src.extent().height != dst.extent().height) {
        rep.report(ErrorAve::InvalidArgument, "UploadContext::copy_sampled_image: incompatible color images");
        return false;
    }
    const bool fresh = dst.layout() == VK_IMAGE_LAYOUT_UNDEFINED;
    if (src.layout() != read || (!fresh && dst.layout() != read)) {
        rep.report(ErrorAve::InvalidArgument, "UploadContext::copy_sampled_image: unexpected image layout");
        return false;
    }

    const bool ok = submit_immediate([&](VkCommandBuffer cmd) {
        constexpr VkAccessFlags prior_access = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        cmd_image_barrier(cmd, src.handle(), read, from,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, prior_access,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        cmd_image_barrier(cmd, dst.handle(), dst.layout(), to,
            fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            fresh ? VkAccessFlags{} : prior_access,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);

        VkImageCopy region {};
        region.srcSubresource = region.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        region.extent = src.extent_3d();
        vkCmdCopyImage(cmd, src.handle(), from, dst.handle(), to, 1, &region);

        cmd_image_barrier(cmd, src.handle(), from, read,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        cmd_image_barrier(cmd, dst.handle(), to, read,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    }, rep);
    if (ok) dst.set_layout(read);
    return ok;
}

bool UploadContext::readback_image(
    const Image& image, std::vector<u8>& out_bytes, u32 bytes_per_pixel, Reporter rep
) const {
    if (!image.valid() || image.m_device_state != m_device_state ||
        bytes_per_pixel != internal::texel_bytes(image.format())) {
        rep.report(ErrorAve::VkImageUpload, "Invalid readback image, device or pixel size");
        return false;
    }
    return readback_image(image.handle(), image.extent(), image.layout(), image.layout(),
                          out_bytes, bytes_per_pixel, image.aspect(), rep);
}

bool UploadContext::readback_image(
    VkImage src_image,
    VkExtent2D extent,
    ImageLayoutField current_layout,
    ImageLayoutField restore_layout,
    std::vector<u8>& out_bytes,
    u32 bytes_per_pixel,
    ImageAspectField aspect,
    Reporter rep
) const {
    if (!valid() || src_image == VK_NULL_HANDLE ||
        extent.width == 0 || extent.height == 0 || bytes_per_pixel == 0 ||
        extent.width > out_bytes.max_size() / extent.height / bytes_per_pixel) {
        rep.report(ErrorAve::VkImageUpload, "UploadContext::readback_image: invalid arguments");
        return false;
    }

    const VkDeviceSize byte_size =
        static_cast<VkDeviceSize>(extent.width) *
        static_cast<VkDeviceSize>(extent.height) *
        static_cast<VkDeviceSize>(bytes_per_pixel);

    Buffer readback;
    if (!readback.create_on(m_device_state, BufferCreateInfo {
        .size           = byte_size,
        .usage          = BufferUsage::TransferDst,
        .memory_usage   = MemoryUsage::GpuToCpu,
        .persistent_map = true
    }, rep)) {
        return false;
    }

    const VkImageSubresourceRange range { aspect.vk(), 0, 1, 0, 1 };
    const bool ok = submit_immediate([&](VkCommandBuffer cmd) {
        if (current_layout != ImageLayout::TransferSrc) {
            cmd_image_barrier(
                cmd,
                src_image,
                current_layout.vk(),
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_READ_BIT,
                range
            );
        }

        VkBufferImageCopy region {};
        region.imageSubresource = { aspect.vk(), 0, 0, 1 };
        region.imageExtent      = VkExtent3D { extent.width, extent.height, 1 };
        vkCmdCopyImageToBuffer(
            cmd,
            src_image,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            readback.handle(),
            1,
            &region
        );

        const VkImageLayout target_layout = (restore_layout == ImageLayout::Undefined)
            ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
            : restore_layout.vk();
        if (target_layout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
            cmd_image_barrier(
                cmd,
                src_image,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                target_layout,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                range
            );
        }
    }, rep);

    if (!ok) {
        return false;
    }

    if (!readback.invalidate(0, byte_size, rep)) return false;
    const void* mapped = readback.mapped_data();
    if (!mapped) {
        mapped = readback.map(rep);
    }
    if (!mapped) {
        return false;
    }

    out_bytes.resize(static_cast<usize>(byte_size));
    std::memcpy(out_bytes.data(), mapped, static_cast<usize>(byte_size));
    return true;
}

} // namespace ave0

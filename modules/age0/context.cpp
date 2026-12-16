#include "internal/state.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string_view>

namespace age0 {

namespace {

    std::atomic<void*> g_android_native_window { nullptr };

    bool has_string(const std::vector<std::string>& list, std::string_view value) noexcept {
        return std::any_of(list.begin(), list.end(), [value](const std::string& s) {
            return s == value;
        });
    }

} // namespace

void set_android_native_window(void* native_window) noexcept {
    g_android_native_window.store(native_window, std::memory_order_release);
}

void* android_native_window() noexcept {
    return g_android_native_window.load(std::memory_order_acquire);
}

namespace internal {

VkFormat to_vk_format(ImageFormat fmt) noexcept {
    switch (fmt) {
    case ImageFormat::RGBA8Unorm: return VK_FORMAT_R8G8B8A8_UNORM;
    case ImageFormat::RGBA8Srgb:  return VK_FORMAT_R8G8B8A8_SRGB;
    case ImageFormat::BGRA8Unorm: return VK_FORMAT_B8G8R8A8_UNORM;
    case ImageFormat::RGBA16F:    return VK_FORMAT_R16G16B16A16_SFLOAT;
    }
    return VK_FORMAT_R8G8B8A8_UNORM;
}

VkPresentModeKHR to_vk_present_mode(PresentMode mode) noexcept {
    switch (mode) {
    case PresentMode::VSync:     return VK_PRESENT_MODE_FIFO_KHR;
    case PresentMode::Mailbox:   return VK_PRESENT_MODE_MAILBOX_KHR;
    case PresentMode::Immediate: return VK_PRESENT_MODE_IMMEDIATE_KHR;
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

ave0::WindowStyle to_ave_window_style(WindowStyle style) noexcept {
    switch (style) {
    case WindowStyle::Default:    return ave0::WindowStyle::Default;
    case WindowStyle::Borderless: return ave0::WindowStyle::Borderless;
    case WindowStyle::Resizable:  return ave0::WindowStyle::Resizable;
    case WindowStyle::Fullscreen: return ave0::WindowStyle::Fullscreen;
    }
    return ave0::WindowStyle::Resizable;
}

ave0::CursorMode to_ave_cursor_mode(CursorMode mode) noexcept {
    switch (mode) {
    case CursorMode::Normal:   return ave0::CursorMode::Normal;
    case CursorMode::Hidden:   return ave0::CursorMode::Hidden;
    case CursorMode::Disabled: return ave0::CursorMode::Disabled;
    }
    return ave0::CursorMode::Normal;
}

bool ContextState::ensure_instance(std::span<const std::string> extra_extensions, Reporter rep) {
    if (instance.valid()) {
        return true;
    }

    ave0::InstanceCreateInfo ici {};
    ici.ctx            = &ave_ctx;
    ici.app_name       = config.app_name;
    ici.app_version    = ave0::Version {
        static_cast<ave0::u16>(config.app_version_major),
        static_cast<ave0::u16>(config.app_version_minor),
        static_cast<ave0::u16>(config.app_version_patch)
    };
    ici.engine_name    = "AGE0";
    ici.engine_version = ave0::Version { 0, 1, 0 };
    ici.api_version    = ave0::ave0_vk_1_3;

    for (const auto& ext : extra_extensions) {
        if (!has_string(ici.extensions, ext)) {
            ici.extensions.push_back(ext);
        }
    }

    bool enable_debug_utils = false;
    if (config.enable_validation) {
        const auto layers = ave0::Instance::enumerate_layers(Reporter::silent());
        const bool has_validation = std::any_of(layers.begin(), layers.end(), [](const ave0::LayerProperties& lp) {
            return lp.name == ave0::ave0_validation_layer_name;
        });
        if (has_validation) {
            ici.layers.emplace_back(ave0::ave0_validation_layer_name);
        }
        const auto exts = ave0::Instance::enumerate_extensions(nullptr, Reporter::silent());
        const bool has_debug_ext = std::any_of(exts.begin(), exts.end(), [](const ave0::ExtensionProperties& ep) {
            return ep.name == VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
        });
        if (has_debug_ext) {
            if (!has_string(ici.extensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
                ici.extensions.emplace_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            }
            enable_debug_utils = true;
        }
    }

    if (!instance.create(ici, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create graphics instance");
        return false;
    }

    if (enable_debug_utils) {
        ave0::DebugMessengerCreateInfo dmci {};
        (void)debug_messenger.create(instance, dmci, Reporter::silent());
    }

    return true;
}

bool ContextState::ensure_device(const ave0::Surface* surface, Reporter rep) {
    if (device.valid()) {
        if (surface != nullptr && !has_swapchain_extension) {
            rep.report(
                ErrorAge::BackendInitFailed,
                "AGE0 graphics device was initialized without presentation support; create RenderSurface before offscreen-only resources on devices lacking swapchain"
            );
            return false;
        }
        return true;
    }

    if (!ensure_instance({}, rep)) {
        return false;
    }

    auto selected = ave0::PhysicalDevice::select_best(instance, surface, rep);
    if (!selected.has_value()) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to select a suitable graphics device");
        return false;
    }
    physical_device = std::move(*selected);

    ave0::DeviceCreateInfo dci {};
    dci.rendering_mode = config.prefer_dynamic_rendering
        ? ave0::DynamicRenderingMode::Auto
        : ave0::DynamicRenderingMode::ForceLegacy;
    dci.enable_vma = true;

    const bool want_swapchain = (surface != nullptr) || physical_device.info().supports_swapchain;
    if (want_swapchain) {
        dci.extensions.emplace_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }

    if (!device.create(instance, physical_device, dci, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create logical graphics device");
        return false;
    }
    has_swapchain_extension = want_swapchain;

    const auto graphics_family = physical_device.info().indices.graphics.value_or(0);
    if (!command_pool.create(device, ave0::CommandPoolCreateInfo { .queue_family_index = graphics_family }, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create shared command pool");
        return false;
    }

    if (!upload_ctx.create(device, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create shared upload context");
        return false;
    }

    return true;
}

ThreadUploadSlot* ContextState::lease_upload_slot(Reporter rep) {
    if (!device.valid()) {
        rep.report(ErrorAge::NotInitialized, "ContextState::lease_upload_slot requires initialized Device");
        return nullptr;
    }

    {
        std::lock_guard lock(upload_pool_mutex);
        if (!free_upload_slots.empty()) {
            ThreadUploadSlot* reused = free_upload_slots.back();
            free_upload_slots.pop_back();
            return reused;
        }
    }

    auto slot = std::make_unique<ThreadUploadSlot>();
    slot->device_state = device.shared_state();

    const auto graphics_family = physical_device.info().indices.graphics.value_or(0);
    if (!slot->cmd_pool.create(device, ave0::CommandPoolCreateInfo { .queue_family_index = graphics_family }, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to create pooled upload command pool");
        return nullptr;
    }

    auto cmds = slot->cmd_pool.allocate(1, VK_COMMAND_BUFFER_LEVEL_PRIMARY, rep);
    if (cmds.empty()) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to allocate pooled upload command buffer");
        return nullptr;
    }
    slot->cmd = cmds[0];

    VkFenceCreateInfo fci {};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vkCreateFence(device.handle(), &fci, nullptr, &slot->fence) != VK_SUCCESS) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to create pooled upload fence");
        return nullptr;
    }

    const usize chunk_bytes = std::max<usize>(config.staging_chunk_bytes, 64u * 1024u);
    if (!slot->staging.create(device, ave0::BufferCreateInfo {
            .size           = static_cast<VkDeviceSize>(chunk_bytes),
            .usage          = ave0::BufferUsage::TransferSrc,
            .memory_usage   = ave0::MemoryUsage::CpuToGpu,
            .persistent_map = true
        }, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to allocate pooled persistent staging buffer ({} bytes)", chunk_bytes);
        return nullptr;
    }
    slot->staging_ptr = slot->staging.map(rep);
    if (!slot->staging_ptr) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to map pooled staging buffer");
        return nullptr;
    }
    slot->staging_size = chunk_bytes;

    ThreadUploadSlot* raw = slot.get();
    {
        std::lock_guard lock(upload_pool_mutex);
        upload_pool.push_back(std::move(slot));
    }
    return raw;
}

void ContextState::release_upload_slot(ThreadUploadSlot* slot) noexcept {
    if (!slot) return;
    std::lock_guard lock(upload_pool_mutex);
    free_upload_slots.push_back(slot);
}

bool ContextState::upload_buffer_mt(
    const void* src,
    VkDeviceSize size,
    ave0::Buffer& dst,
    VkDeviceSize dst_offset,
    Reporter rep,
    u32* out_chunk_count
) {
    if (out_chunk_count) *out_chunk_count = 0;
    if (!src || size == 0) return true;
    if (!dst.valid()) {
        rep.report(ErrorAge::InvalidArgument, "ContextState::upload_buffer_mt called with invalid destination buffer");
        return false;
    }

    ThreadUploadSlot* slot = lease_upload_slot(rep);
    if (!slot) return false;
    struct SlotGuard {
        ContextState* owner;
        ThreadUploadSlot* slot;
        ~SlotGuard() noexcept { owner->release_upload_slot(slot); }
    } guard { this, slot };

    const auto* src_bytes = static_cast<const u8*>(src);
    VkDeviceSize uploaded = 0;
    u32 chunk_count = 0;

    while (uploaded < size) {
        const VkDeviceSize chunk = std::min<VkDeviceSize>(size - uploaded, static_cast<VkDeviceSize>(slot->staging_size));
        ++chunk_count;

        // 1. 无锁：写入本线程专属持久映射 staging buffer
        std::memcpy(slot->staging_ptr, src_bytes + uploaded, static_cast<usize>(chunk));
        (void)slot->staging.flush(0, chunk, rep);

        // 2. 无锁：录制本线程专属 CommandBuffer
        if (vkResetFences(device.handle(), 1, &slot->fence) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "upload_buffer_mt: vkResetFences failed");
            return false;
        }
        if (vkResetCommandBuffer(slot->cmd, 0) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "upload_buffer_mt: vkResetCommandBuffer failed");
            return false;
        }

        VkCommandBufferBeginInfo bi {};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(slot->cmd, &bi) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "upload_buffer_mt: vkBeginCommandBuffer failed");
            return false;
        }

        VkBufferCopy region {};
        region.srcOffset = 0;
        region.dstOffset = dst_offset + uploaded;
        region.size      = chunk;
        vkCmdCopyBuffer(slot->cmd, slot->staging.handle(), dst.handle(), 1, &region);

        if (vkEndCommandBuffer(slot->cmd) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "upload_buffer_mt: vkEndCommandBuffer failed");
            return false;
        }

        // 3. 极短锁：仅保护 vkQueueSubmit
        VkSubmitInfo si {};
        si.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &slot->cmd;

        VkResult sub = VK_SUCCESS;
        {
            std::lock_guard lock(queue_mutex);
            sub = vkQueueSubmit(device.graphics_queue(), 1, &si, slot->fence);
        }
        if (sub != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "upload_buffer_mt: vkQueueSubmit failed ({})", static_cast<i32>(sub));
            return false;
        }

        // 4. 无锁：等待本线程专属 Fence 完成本分片拷贝
        if (vkWaitForFences(device.handle(), 1, &slot->fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "upload_buffer_mt: vkWaitForFences failed");
            return false;
        }

        uploaded += chunk;
    }

    if (out_chunk_count) *out_chunk_count = chunk_count;
    ++slot->total_uploads;
    slot->total_chunks += chunk_count;

    // 5. 自动扩容监测：若本次上传分片数达到阈值且未触及上限，则安全扩容本线程 Staging 供后续上传零分片复用
    const usize max_bytes = std::max(config.staging_max_chunk_bytes, slot->staging_size);
    if (config.staging_grow_chunk_threshold > 0 &&
        chunk_count >= config.staging_grow_chunk_threshold &&
        slot->staging_size < max_bytes) {
        const usize needed = static_cast<usize>((size + 65535ULL) & ~65535ULL);
        const usize next_size = std::min(max_bytes, std::max(slot->staging_size * 2, needed));
        if (next_size > slot->staging_size) {
            ave0::Buffer grown {};
            if (grown.create(device, ave0::BufferCreateInfo {
                    .size           = static_cast<VkDeviceSize>(next_size),
                    .usage          = ave0::BufferUsage::TransferSrc,
                    .memory_usage   = ave0::MemoryUsage::CpuToGpu,
                    .persistent_map = true
                }, Reporter::silent())) {
                if (void* mapped = grown.map(Reporter::silent())) {
                    slot->staging      = std::move(grown);
                    slot->staging_ptr  = mapped;
                    slot->staging_size = next_size;
                    ++slot->auto_grows;
                }
            }
        }
    }

    return true;
}

} // namespace internal

Context::~Context() {
    destroy();
}

Context::Context(Context&& other) noexcept = default;
Context& Context::operator=(Context&& other) noexcept = default;

bool Context::create(const ContextCreateInfo& info, Reporter rep) {
    if (m_state) {
        rep.report(ErrorAge::AlreadyCreated, "age0::Context is already created");
        return false;
    }

    auto st = std::make_shared<internal::ContextState>();
    st->config = info;
    m_state = std::move(st);
    return true;
}

void Context::destroy() noexcept {
    m_state.reset();
}

bool Context::valid() const noexcept {
    return m_state != nullptr;
}

alib0::stable_string_view Context::intern(std::string_view text) {
    if (!m_state) return {};
    return m_state->ave_ctx.intern(text);
}

std::string_view Context::device_name() const noexcept {
    if (!m_state || !m_state->physical_device.valid()) return {};
    return m_state->physical_device.info().device_name();
}

bool Context::using_dynamic_rendering() const noexcept {
    return m_state && m_state->device.valid() && m_state->device.using_dynamic_rendering();
}

bool Context::is_headless() const noexcept {
    return m_state && m_state->config.headless;
}

StagingStats Context::staging_stats() const noexcept {
    StagingStats stats {};
    if (!m_state) return stats;
    std::lock_guard lock(m_state->upload_pool_mutex);
    stats.active_thread_slots = m_state->upload_pool.size();
    for (const auto& slot : m_state->upload_pool) {
        if (!slot) continue;
        stats.total_staging_bytes += slot->staging_size;
        stats.total_uploads       += slot->total_uploads;
        stats.total_chunks        += slot->total_chunks;
        stats.auto_grows          += slot->auto_grows;
    }
    return stats;
}

} // namespace age0

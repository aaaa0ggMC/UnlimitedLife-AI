#include "internal/context_state.h"
#include "internal/surface_state.h"

#include <algorithm>
#include <atomic>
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
    std::lock_guard lock(instance_mutex);
    if (instance.valid()) {
        const auto& enabled = instance.enabled_extensions();
        for (const auto& ext : extra_extensions) {
            if (!has_string(enabled, ext)) {
                rep.report(
                    ErrorAge::BackendInitFailed,
                    "AGE0 graphics instance was already created without required extension '{}'; create RenderSurface before offscreen-only resources (RenderImage/Model/Font)",
                    ext
                );
                return false;
            }
        }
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
    std::lock_guard lock(device_mutex);
    if (device.valid()) {
        if (surface != nullptr) {
            const bool has_surface_ext = has_string(instance.enabled_extensions(), VK_KHR_SURFACE_EXTENSION_NAME);
            if (!has_surface_ext || !has_swapchain_extension) {
                rep.report(
                    ErrorAge::BackendInitFailed,
                    "AGE0 graphics device was initialized without presentation support; create RenderSurface before offscreen-only resources"
                );
                return false;
            }
            const auto present_family = physical_device.info().indices.present;
            if (!present_family.has_value() || device.present_queue() == VK_NULL_HANDLE) {
                rep.report(
                    ErrorAge::BackendInitFailed,
                    "AGE0 graphics device was initialized without a present queue; create RenderSurface before offscreen-only resources (RenderImage/Model/Font)"
                );
                return false;
            }
            VkBool32 present_supported = VK_FALSE;
            const VkResult res = vkGetPhysicalDeviceSurfaceSupportKHR(
                physical_device.handle(),
                *present_family,
                surface->handle(),
                &present_supported
            );
            if (res != VK_SUCCESS || present_supported != VK_TRUE) {
                rep.report(
                    ErrorAge::BackendInitFailed,
                    "AGE0 graphics device present queue family {} does not support the target surface",
                    *present_family
                );
                return false;
            }
        }
        return true;
    }

    if (config.headless && surface != nullptr) {
        rep.report(ErrorAge::InvalidArgument, "AGE0 cannot initialize a presentation surface on a headless Context");
        return false;
    }

    if (!ensure_instance({}, rep)) {
        return false;
    }

    const bool has_surface_ext = has_string(instance.enabled_extensions(), VK_KHR_SURFACE_EXTENSION_NAME);
    if (surface != nullptr && !has_surface_ext) {
        rep.report(
            ErrorAge::BackendInitFailed,
            "AGE0 requires VK_KHR_surface instance extension to initialize a presentation device"
        );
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

    const bool want_swapchain = (surface != nullptr) ||
        (!config.headless && has_surface_ext && physical_device.info().supports_swapchain);
    if (want_swapchain) {
        if (!physical_device.info().supports_swapchain) {
            rep.report(ErrorAge::BackendInitFailed, "AGE0 selected graphics device does not support VK_KHR_swapchain");
            return false;
        }
        dci.extensions.emplace_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }

    if (!device.create(instance, physical_device, dci, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create logical graphics device");
        return false;
    }
    if (surface != nullptr && device.present_queue() == VK_NULL_HANDLE) {
        device.destroy();
        rep.report(ErrorAge::BackendInitFailed, "AGE0 logical device did not acquire a valid present queue");
        return false;
    }
    has_swapchain_extension = want_swapchain;

    const auto graphics_family = physical_device.info().indices.graphics.value_or(0);
    if (!command_pool.create(device, ave0::CommandPoolCreateInfo { .queue_family_index = graphics_family }, rep)) {
        device.destroy();
        has_swapchain_extension = false;
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create shared command pool");
        return false;
    }

    if (!upload_ctx.create(device, rep)) {
        command_pool.destroy();
        device.destroy();
        has_swapchain_extension = false;
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create shared upload context");
        return false;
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
    if (!m_state) return {};
    std::lock_guard lock(m_state->device_mutex);
    if (!m_state->physical_device.valid()) return {};
    return m_state->physical_device.info().device_name();
}

bool Context::using_dynamic_rendering() const noexcept {
    if (!m_state) return false;
    std::lock_guard lock(m_state->device_mutex);
    return m_state->device.valid() && m_state->device.using_dynamic_rendering();
}

bool Context::is_headless() const noexcept {
    return m_state && m_state->config.headless;
}

bool Context::supports_graphics_compute() const noexcept {
    if (!m_state) return false;
    std::lock_guard lock(m_state->device_mutex);
    if (!m_state->physical_device.valid()) return false;
    const auto& info = m_state->physical_device.info();
    if (!info.indices.graphics.has_value()) return false;
    const u32 gf = *info.indices.graphics;
    return gf < info.queue_families.size() &&
           (info.queue_families[gf].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0;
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

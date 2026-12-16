#include <ave0/render/debug_messenger.h>
#include <ave0/render/device.h>
#include <ave0/render/instance.h>
#include <ave0/render/physical_device.h>
#include <ave0/render/surface.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <set>
#include <utility>

namespace ave0 {

// ============================================================================
// Instance
// ============================================================================

Instance::Instance(Instance&& other) noexcept
    : m_ctx(std::exchange(other.m_ctx, nullptr))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE))
    , m_api_version(other.m_api_version)
    , m_extensions(std::move(other.m_extensions))
    , m_layers(std::move(other.m_layers)) {}

Instance& Instance::operator=(Instance&& other) noexcept {
    if (this != &other) {
        destroy();
        m_ctx = std::exchange(other.m_ctx, nullptr);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
        m_api_version = other.m_api_version;
        m_extensions = std::move(other.m_extensions);
        m_layers = std::move(other.m_layers);
    }
    return *this;
}

ApiVersion Instance::query_api_version() noexcept {
    u32 raw = VK_API_VERSION_1_0;
    const auto fn = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion")
    );
    if (fn && fn(&raw) == VK_SUCCESS) {
        return ApiVersion::from_vk(raw);
    }
    return ave0_vk_1_0;
}

std::vector<ExtensionProperties> Instance::enumerate_extensions(
    const char* layer_name,
    Reporter rep
) {
    u32 count = 0;
    VkResult res = vkEnumerateInstanceExtensionProperties(layer_name, &count, nullptr);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateInstance,
            "vkEnumerateInstanceExtensionProperties(count) failed ({})", static_cast<i32>(res));
        return {};
    }
    std::vector<VkExtensionProperties> raw(count);
    if (count > 0) {
        res = vkEnumerateInstanceExtensionProperties(layer_name, &count, raw.data());
        if (res != VK_SUCCESS) {
            rep.report(ErrorAve::VkCreateInstance,
                "vkEnumerateInstanceExtensionProperties(list) failed ({})", static_cast<i32>(res));
            return {};
        }
    }
    std::vector<ExtensionProperties> out;
    out.reserve(raw.size());
    for (const auto& e : raw) {
        out.emplace_back(e);
    }
    return out;
}

std::vector<LayerProperties> Instance::enumerate_layers(Reporter rep) {
    u32 count = 0;
    VkResult res = vkEnumerateInstanceLayerProperties(&count, nullptr);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateInstance,
            "vkEnumerateInstanceLayerProperties(count) failed ({})", static_cast<i32>(res));
        return {};
    }
    std::vector<VkLayerProperties> raw(count);
    if (count > 0) {
        res = vkEnumerateInstanceLayerProperties(&count, raw.data());
        if (res != VK_SUCCESS) {
            rep.report(ErrorAve::VkCreateInstance,
                "vkEnumerateInstanceLayerProperties(list) failed ({})", static_cast<i32>(res));
            return {};
        }
    }
    std::vector<LayerProperties> out;
    out.reserve(raw.size());
    for (const auto& l : raw) {
        out.emplace_back(l);
    }
    return out;
}

bool Instance::create(const InstanceCreateInfo& info, Reporter rep) {
    destroy();

    const ApiVersion loader_ver = query_api_version();
    const ApiVersion chosen_ver = (info.api_version.to_vk() <= loader_ver.to_vk())
        ? info.api_version
        : loader_ver;

    VkApplicationInfo app_info {};
    app_info.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName   = info.app_name.c_str();
    app_info.applicationVersion = info.app_version.to_vk();
    app_info.pEngineName        = info.engine_name.c_str();
    app_info.engineVersion      = info.engine_version.to_vk();
    app_info.apiVersion         = chosen_ver.to_vk();

    std::vector<const char*> ext_ptrs;
    ext_ptrs.reserve(info.extensions.size());
    for (const auto& e : info.extensions) ext_ptrs.push_back(e.c_str());

    std::vector<const char*> layer_ptrs;
    layer_ptrs.reserve(info.layers.size());
    for (const auto& l : info.layers) layer_ptrs.push_back(l.c_str());

    VkInstanceCreateInfo ci {};
    ci.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pNext                   = info.p_next;
    ci.flags                   = info.flags;
    ci.pApplicationInfo        = &app_info;
    ci.enabledExtensionCount   = static_cast<u32>(ext_ptrs.size());
    ci.ppEnabledExtensionNames = ext_ptrs.empty() ? nullptr : ext_ptrs.data();
    ci.enabledLayerCount       = static_cast<u32>(layer_ptrs.size());
    ci.ppEnabledLayerNames     = layer_ptrs.empty() ? nullptr : layer_ptrs.data();

    const VkAllocationCallbacks* alloc = info.ctx ? info.ctx->vk_allocator() : nullptr;
    const VkResult res = vkCreateInstance(&ci, alloc, &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateInstance,
            "vkCreateInstance failed (VkResult={})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }

    m_ctx = info.ctx;
    m_api_version = chosen_ver;
    m_extensions = info.extensions;
    m_layers = info.layers;
    return true;
}

void Instance::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE) {
        const VkAllocationCallbacks* alloc = m_ctx ? m_ctx->vk_allocator() : nullptr;
        vkDestroyInstance(m_handle, alloc);
        m_handle = VK_NULL_HANDLE;
    }
    m_ctx = nullptr;
    m_extensions.clear();
    m_layers.clear();
}

// ============================================================================
// DebugMessenger
// ============================================================================

DebugMessenger::DebugMessenger(DebugMessenger&& other) noexcept
    : m_instance(std::exchange(other.m_instance, nullptr))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE))
    , m_state(std::move(other.m_state)) {}

DebugMessenger& DebugMessenger::operator=(DebugMessenger&& other) noexcept {
    if (this != &other) {
        destroy();
        m_instance = std::exchange(other.m_instance, nullptr);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
        m_state = std::move(other.m_state);
    }
    return *this;
}

VkDebugUtilsMessengerCreateInfoEXT DebugMessenger::make_vk_create_info(
    VkDebugUtilsMessageSeverityFlagsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT type,
    PFN_vkDebugUtilsMessengerCallbackEXT fn,
    void* user_data
) noexcept {
    VkDebugUtilsMessengerCreateInfoEXT ci {};
    ci.sType           = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    ci.messageSeverity = severity;
    ci.messageType     = type;
    ci.pfnUserCallback = fn;
    ci.pUserData       = user_data;
    return ci;
}

VKAPI_ATTR VkBool32 VKAPI_CALL DebugMessenger::vk_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT type,
    const VkDebugUtilsMessengerCallbackDataEXT* data,
    void* user_data
) noexcept {
    if (!data) return VK_FALSE;
    auto* state = static_cast<CallbackState*>(user_data);
    if (state && state->callback) {
        try {
            state->callback(severity, type, *data);
        } catch (...) {
            // 禁止异常跨越 Vulkan C ABI 边界传播
        }
    } else if (data->pMessage) {
        std::fprintf(stderr, "[AVE0 Vulkan Validation] %s\n", data->pMessage);
    }
    return VK_FALSE;
}

bool DebugMessenger::create(
    const Instance& instance,
    const DebugMessengerCreateInfo& info,
    Reporter rep
) {
    destroy();
    if (!instance.valid()) {
        rep.report(ErrorAve::VkCreateDebugMessenger, "DebugMessenger::create: invalid Instance");
        return false;
    }

    const auto fn = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance.handle(), "vkCreateDebugUtilsMessengerEXT")
    );
    if (!fn) {
        rep.report(ErrorAve::VkCreateDebugMessenger,
            "vkCreateDebugUtilsMessengerEXT unavailable (is VK_EXT_debug_utils enabled?)");
        return false;
    }

    auto state = std::make_unique<CallbackState>(CallbackState { .callback = info.callback });
    const auto ci = make_vk_create_info(info.severity, info.type, &DebugMessenger::vk_callback, state.get());
    const VkAllocationCallbacks* alloc = instance.context() ? instance.context()->vk_allocator() : nullptr;
    const VkResult res = fn(instance.handle(), &ci, alloc, &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateDebugMessenger,
            "vkCreateDebugUtilsMessengerEXT failed (VkResult={})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }

    m_state = std::move(state);
    m_instance = &instance;
    return true;
}

void DebugMessenger::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_instance && m_instance->valid()) {
        const auto fn = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(m_instance->handle(), "vkDestroyDebugUtilsMessengerEXT")
        );
        if (fn) {
            const VkAllocationCallbacks* alloc = m_instance->context() ? m_instance->context()->vk_allocator() : nullptr;
            fn(m_instance->handle(), m_handle, alloc);
        }
    }
    m_handle = VK_NULL_HANDLE;
    m_instance = nullptr;
    m_state.reset();
}

// ============================================================================
// Surface
// ============================================================================

Surface::Surface(Surface&& other) noexcept
    : m_instance(std::exchange(other.m_instance, nullptr))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE)) {}

Surface& Surface::operator=(Surface&& other) noexcept {
    if (this != &other) {
        destroy();
        m_instance = std::exchange(other.m_instance, nullptr);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
    }
    return *this;
}

bool Surface::create(const Instance& instance, const WindowBase& window, Reporter rep) {
    destroy();
    if (!instance.valid()) {
        rep.report(ErrorAve::VkCreateSurface, "Surface::create: invalid Instance");
        return false;
    }
    const VkAllocationCallbacks* alloc = instance.context() ? instance.context()->vk_allocator() : nullptr;
    m_handle = window.create_surface(instance.handle(), alloc, rep);
    if (m_handle == VK_NULL_HANDLE) {
        return false;
    }
    m_instance = &instance;
    return true;
}

void Surface::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE && m_instance && m_instance->valid()) {
        const VkAllocationCallbacks* alloc = m_instance->context() ? m_instance->context()->vk_allocator() : nullptr;
        vkDestroySurfaceKHR(m_instance->handle(), m_handle, alloc);
    }
    m_handle = VK_NULL_HANDLE;
    m_instance = nullptr;
}

// ============================================================================
// PhysicalDevice
// ============================================================================

std::vector<u32> QueueFamilyIndices::unique_families() const {
    std::set<u32> s;
    if (graphics) s.insert(*graphics);
    if (present)  s.insert(*present);
    if (compute)  s.insert(*compute);
    if (transfer) s.insert(*transfer);
    return std::vector<u32>(s.begin(), s.end());
}

bool PhysicalDeviceInfo::has_extension(std::string_view name) const noexcept {
    return std::ranges::any_of(extensions, [&](const ExtensionProperties& e) {
        return e.name == name;
    });
}

u64 default_score_physical_device(const PhysicalDeviceInfo& info, bool require_surface) noexcept {
    if (!info.indices.complete(require_surface)) return 0;
    if (require_surface && !info.supports_swapchain) return 0;

    u64 score = 100;
    if (info.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
        score += ave0_gpu_score_discrete;
    } else if (info.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
        score += ave0_gpu_score_integrated;
    }

    // 显存容量加分（按 256MB 粒度，防止溢出）
    u64 vram_bytes = 0;
    for (u32 i = 0; i < info.memory_properties.memoryHeapCount; ++i) {
        const auto& heap = info.memory_properties.memoryHeaps[i];
        if ((heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0) {
            vram_bytes += heap.size;
        }
    }
    score += vram_bytes / (256ULL * 1024ULL * 1024ULL);

    if (info.supports_dynamic_rendering) score += ave0_gpu_score_dynamic_rendering;
    if (info.indices.compute && info.indices.compute != info.indices.graphics) {
        score += ave0_gpu_score_dedicated_compute;
    }
    if (info.indices.transfer && info.indices.transfer != info.indices.graphics) {
        score += ave0_gpu_score_dedicated_transfer;
    }
    return score;
}

std::vector<PhysicalDevice> PhysicalDevice::enumerate(
    const Instance& instance,
    const Surface* surface,
    Reporter rep
) {
    if (!instance.valid()) {
        rep.report(ErrorAve::VkSelectPhysicalDevice, "PhysicalDevice::enumerate: invalid Instance");
        return {};
    }

    u32 count = 0;
    VkResult res = vkEnumeratePhysicalDevices(instance.handle(), &count, nullptr);
    if (res != VK_SUCCESS || count == 0) {
        rep.report(ErrorAve::VkSelectPhysicalDevice,
            "No Vulkan physical devices found (VkResult={}, count={})", static_cast<i32>(res), count);
        return {};
    }

    std::vector<VkPhysicalDevice> handles(count);
    res = vkEnumeratePhysicalDevices(instance.handle(), &count, handles.data());
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkSelectPhysicalDevice,
            "vkEnumeratePhysicalDevices failed (VkResult={})", static_cast<i32>(res));
        return {};
    }

    const bool require_surface = (surface != nullptr && surface->valid());
    std::vector<PhysicalDevice> out;
    out.reserve(count);

    for (VkPhysicalDevice dev : handles) {
        PhysicalDeviceInfo info {};
        vkGetPhysicalDeviceProperties(dev, &info.properties);
        vkGetPhysicalDeviceFeatures(dev, &info.features);
        vkGetPhysicalDeviceMemoryProperties(dev, &info.memory_properties);

        u32 qf_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(dev, &qf_count, nullptr);
        info.queue_families.resize(qf_count);
        if (qf_count > 0) {
            vkGetPhysicalDeviceQueueFamilyProperties(dev, &qf_count, info.queue_families.data());
        }

        // 优先选择同时支持 Graphics + Present 的统一队列族，避免不必要的 CONCURRENT 共享模式
        for (u32 i = 0; i < qf_count; ++i) {
            if (info.queue_families[i].queueCount == 0) continue;
            const auto flags = info.queue_families[i].queueFlags;
            const bool has_graphics = (flags & VK_QUEUE_GRAPHICS_BIT) != 0;
            bool has_present = false;
            if (require_surface) {
                VkBool32 present_ok = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(dev, i, surface->handle(), &present_ok);
                has_present = (present_ok == VK_TRUE);
            }
            if (has_graphics && has_present) {
                info.indices.graphics = i;
                info.indices.present  = i;
                break;
            }
        }
        for (u32 i = 0; i < qf_count; ++i) {
            if (info.queue_families[i].queueCount == 0) continue;
            const auto flags = info.queue_families[i].queueFlags;
            if ((flags & VK_QUEUE_GRAPHICS_BIT) != 0 && !info.indices.graphics) {
                info.indices.graphics = i;
            }
            if ((flags & VK_QUEUE_COMPUTE_BIT) != 0 && (flags & VK_QUEUE_GRAPHICS_BIT) == 0 && !info.indices.compute) {
                info.indices.compute = i;
            }
            if ((flags & VK_QUEUE_TRANSFER_BIT) != 0 &&
                (flags & VK_QUEUE_GRAPHICS_BIT) == 0 &&
                (flags & VK_QUEUE_COMPUTE_BIT) == 0 &&
                !info.indices.transfer) {
                info.indices.transfer = i;
            }
            if (require_surface && !info.indices.present) {
                VkBool32 present_ok = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(dev, i, surface->handle(), &present_ok);
                if (present_ok == VK_TRUE) {
                    info.indices.present = i;
                }
            }
        }
        // 回退：仅在带 VK_QUEUE_COMPUTE_BIT / VK_QUEUE_TRANSFER_BIT 的族中回退（绝不选不含 COMPUTE 位的族）
        if (!info.indices.compute) {
            if (info.indices.graphics && (info.queue_families[*info.indices.graphics].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0) {
                info.indices.compute = info.indices.graphics;
            } else {
                for (u32 i = 0; i < qf_count; ++i) {
                    if ((info.queue_families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0) {
                        info.indices.compute = i;
                        break;
                    }
                }
            }
        }
        if (!info.indices.transfer) {
            if (info.indices.graphics && (info.queue_families[*info.indices.graphics].queueFlags & VK_QUEUE_TRANSFER_BIT) != 0) {
                info.indices.transfer = info.indices.graphics;
            } else if (info.indices.compute && (info.queue_families[*info.indices.compute].queueFlags & VK_QUEUE_TRANSFER_BIT) != 0) {
                info.indices.transfer = info.indices.compute;
            }
        }

        u32 ext_count = 0;
        if (vkEnumerateDeviceExtensionProperties(dev, nullptr, &ext_count, nullptr) == VK_SUCCESS && ext_count > 0) {
            std::vector<VkExtensionProperties> raw_exts(ext_count);
            if (vkEnumerateDeviceExtensionProperties(dev, nullptr, &ext_count, raw_exts.data()) == VK_SUCCESS) {
                info.extensions.reserve(ext_count);
                for (const auto& e : raw_exts) {
                    info.extensions.emplace_back(e);
                }
            }
        }

        info.supports_swapchain = info.has_extension(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        if (require_surface && info.supports_swapchain) {
            PhysicalDevice tmp(dev, info);
            if (!tmp.query_swapchain_support(surface->handle()).adequate()) {
                info.supports_swapchain = false;
            }
        }

        // 真正查询 VkPhysicalDeviceDynamicRenderingFeatures::dynamicRendering 特性位（而非仅凭版本号/扩展名推定）
        const bool api_1_3 = (info.properties.apiVersion >= VK_API_VERSION_1_3) &&
                             (instance.api_version().to_vk() >= VK_API_VERSION_1_3);
        const bool can_query_dyn = api_1_3 || info.has_extension(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
        if (can_query_dyn) {
            VkPhysicalDeviceDynamicRenderingFeatures dyn_q {};
            dyn_q.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
            VkPhysicalDeviceFeatures2 feats2 {};
            feats2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            feats2.pNext = &dyn_q;
            auto fn_get_feats2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
                vkGetInstanceProcAddr(instance.handle(), "vkGetPhysicalDeviceFeatures2")
            );
            if (!fn_get_feats2) {
                fn_get_feats2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
                    vkGetInstanceProcAddr(instance.handle(), "vkGetPhysicalDeviceFeatures2KHR")
                );
            }
            if (fn_get_feats2) {
                fn_get_feats2(dev, &feats2);
                info.supports_dynamic_rendering = (dyn_q.dynamicRendering == VK_TRUE);
            } else {
                info.supports_dynamic_rendering = false;
            }
        } else {
            info.supports_dynamic_rendering = false;
        }

        info.score = default_score_physical_device(info, require_surface);
        out.emplace_back(dev, std::move(info));
    }

    std::ranges::sort(out, [](const PhysicalDevice& a, const PhysicalDevice& b) {
        return a.info().score > b.info().score;
    });
    return out;
}

std::optional<PhysicalDevice> PhysicalDevice::select_best(
    const Instance& instance,
    const Surface* surface,
    Reporter rep
) {
    auto list = enumerate(instance, surface, rep);
    if (list.empty() || list.front().info().score == 0) {
        rep.report(ErrorAve::VkSelectPhysicalDevice, "No suitable Vulkan physical device found");
        return std::nullopt;
    }
    return std::move(list.front());
}

SwapchainSupportDetails PhysicalDevice::query_swapchain_support(VkSurfaceKHR surface) const {
    SwapchainSupportDetails details {};
    if (m_handle == VK_NULL_HANDLE || surface == VK_NULL_HANDLE) return details;

    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_handle, surface, &details.capabilities);

    u32 fmt_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_handle, surface, &fmt_count, nullptr);
    if (fmt_count > 0) {
        details.formats.resize(fmt_count);
        vkGetPhysicalDeviceSurfaceFormatsKHR(m_handle, surface, &fmt_count, details.formats.data());
    }

    u32 mode_count = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(m_handle, surface, &mode_count, nullptr);
    if (mode_count > 0) {
        details.present_modes.resize(mode_count);
        vkGetPhysicalDeviceSurfacePresentModesKHR(m_handle, surface, &mode_count, details.present_modes.data());
    }
    return details;
}

std::optional<u32> PhysicalDevice::find_memory_type(
    u32 type_filter,
    VkMemoryPropertyFlags properties
) const noexcept {
    const auto& mem = m_info.memory_properties;
    for (u32 i = 0; i < mem.memoryTypeCount; ++i) {
        if ((type_filter & (1u << i)) != 0 &&
            (mem.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<VkFormat> PhysicalDevice::find_supported_format(
    std::span<const VkFormat> candidates,
    VkImageTiling tiling,
    VkFormatFeatureFlags features
) const noexcept {
    if (m_handle == VK_NULL_HANDLE) return std::nullopt;
    for (const VkFormat fmt : candidates) {
        VkFormatProperties props {};
        vkGetPhysicalDeviceFormatProperties(m_handle, fmt, &props);
        if (tiling == VK_IMAGE_TILING_LINEAR && (props.linearTilingFeatures & features) == features) {
            return fmt;
        }
        if (tiling == VK_IMAGE_TILING_OPTIMAL && (props.optimalTilingFeatures & features) == features) {
            return fmt;
        }
    }
    return std::nullopt;
}

std::optional<VkFormat> PhysicalDevice::find_depth_format() const noexcept {
    constexpr std::array candidates {
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_D32_SFLOAT_S8_UINT,
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D16_UNORM
    };
    return find_supported_format(
        candidates,
        VK_IMAGE_TILING_OPTIMAL,
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT
    );
}

// ============================================================================
// Device
// ============================================================================

Device::Device(Device&& other) noexcept
    : m_instance(std::exchange(other.m_instance, nullptr))
    , m_physical(std::move(other.m_physical))
    , m_handle(std::exchange(other.m_handle, VK_NULL_HANDLE))
    , m_vma(std::exchange(other.m_vma, nullptr))
    , m_graphics_queue(std::exchange(other.m_graphics_queue, VK_NULL_HANDLE))
    , m_present_queue(std::exchange(other.m_present_queue, VK_NULL_HANDLE))
    , m_compute_queue(std::exchange(other.m_compute_queue, VK_NULL_HANDLE))
    , m_transfer_queue(std::exchange(other.m_transfer_queue, VK_NULL_HANDLE))
    , m_using_dynamic_rendering(std::exchange(other.m_using_dynamic_rendering, false))
    , m_fn_begin_rendering(std::exchange(other.m_fn_begin_rendering, nullptr))
    , m_fn_end_rendering(std::exchange(other.m_fn_end_rendering, nullptr)) {}

Device& Device::operator=(Device&& other) noexcept {
    if (this != &other) {
        destroy();
        m_instance = std::exchange(other.m_instance, nullptr);
        m_physical = std::move(other.m_physical);
        m_handle = std::exchange(other.m_handle, VK_NULL_HANDLE);
        m_vma = std::exchange(other.m_vma, nullptr);
        m_graphics_queue = std::exchange(other.m_graphics_queue, VK_NULL_HANDLE);
        m_present_queue = std::exchange(other.m_present_queue, VK_NULL_HANDLE);
        m_compute_queue = std::exchange(other.m_compute_queue, VK_NULL_HANDLE);
        m_transfer_queue = std::exchange(other.m_transfer_queue, VK_NULL_HANDLE);
        m_using_dynamic_rendering = std::exchange(other.m_using_dynamic_rendering, false);
        m_fn_begin_rendering = std::exchange(other.m_fn_begin_rendering, nullptr);
        m_fn_end_rendering = std::exchange(other.m_fn_end_rendering, nullptr);
    }
    return *this;
}

bool Device::create(
    const Instance& instance,
    const PhysicalDevice& physical_device,
    const DeviceCreateInfo& info,
    Reporter rep
) {
    destroy();
    if (!instance.valid() || !physical_device.valid()) {
        rep.report(ErrorAve::VkCreateDevice, "Device::create: invalid Instance or PhysicalDevice");
        return false;
    }

    const auto families = physical_device.info().indices.unique_families();
    if (families.empty()) {
        rep.report(ErrorAve::VkCreateDevice, "Device::create: no queue families available");
        return false;
    }

    const f32 priority = 1.0f;
    std::vector<VkDeviceQueueCreateInfo> queue_cis;
    queue_cis.reserve(families.size());
    for (const u32 fam : families) {
        VkDeviceQueueCreateInfo qci {};
        qci.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = fam;
        qci.queueCount       = 1;
        qci.pQueuePriorities = &priority;
        queue_cis.push_back(qci);
    }

    std::vector<std::string> exts = info.extensions;
    const auto has_ext = [&](std::string_view name) {
        return std::ranges::any_of(exts, [&](const std::string& s) { return s == name; });
    };

    bool want_dynamic = false;
    const bool api_1_3 = (physical_device.info().properties.apiVersion >= VK_API_VERSION_1_3) &&
                         (instance.api_version().to_vk() >= VK_API_VERSION_1_3);

    if (info.rendering_mode == DynamicRenderingMode::ForceDynamic) {
        if (!physical_device.info().supports_dynamic_rendering) {
            rep.report(ErrorAve::VkCreateDevice, "Dynamic Rendering forced but not supported by GPU");
            return false;
        }
        want_dynamic = true;
    } else if (info.rendering_mode == DynamicRenderingMode::Auto) {
        want_dynamic = physical_device.info().supports_dynamic_rendering;
    }

    if (want_dynamic && !api_1_3) {
        if (!has_ext(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME)) {
            exts.emplace_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
        }
        // Vulkan < 1.3 使用 KHR_dynamic_rendering 时的显式依赖扩展（按物理设备支持自动补齐）
        if (physical_device.info().has_extension(VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME) &&
            !has_ext(VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME)) {
            exts.emplace_back(VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME);
        }
        if (physical_device.info().has_extension(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME) &&
            !has_ext(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME)) {
            exts.emplace_back(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME);
        }
    }

    VkPhysicalDeviceDynamicRenderingFeatures dyn_feat {};
    dyn_feat.sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
    dyn_feat.dynamicRendering = VK_TRUE;
    dyn_feat.pNext            = const_cast<void*>(info.p_next);

    std::vector<const char*> ext_ptrs;
    ext_ptrs.reserve(exts.size());
    for (const auto& e : exts) ext_ptrs.push_back(e.c_str());

    bool pnext_has_features2 = false;
    for (const auto* p = static_cast<const VkBaseInStructure*>(info.p_next); p != nullptr; p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
            pnext_has_features2 = true;
            break;
        }
    }

    VkDeviceCreateInfo dci {};
    dci.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.pNext                   = want_dynamic ? static_cast<const void*>(&dyn_feat) : info.p_next;
    dci.queueCreateInfoCount    = static_cast<u32>(queue_cis.size());
    dci.pQueueCreateInfos       = queue_cis.data();
    dci.enabledExtensionCount   = static_cast<u32>(ext_ptrs.size());
    dci.ppEnabledExtensionNames = ext_ptrs.empty() ? nullptr : ext_ptrs.data();
    dci.pEnabledFeatures        = pnext_has_features2 ? nullptr : &info.enabled_features;

    const VkAllocationCallbacks* alloc = instance.context() ? instance.context()->vk_allocator() : nullptr;
    const VkResult res = vkCreateDevice(physical_device.handle(), &dci, alloc, &m_handle);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateDevice,
            "vkCreateDevice failed (VkResult={})", static_cast<i32>(res));
        m_handle = VK_NULL_HANDLE;
        return false;
    }

    m_instance = &instance;
    m_physical = physical_device;
    m_using_dynamic_rendering = want_dynamic;

    const auto& idx = m_physical.info().indices;
    if (idx.graphics) vkGetDeviceQueue(m_handle, *idx.graphics, 0, &m_graphics_queue);
    if (idx.present)  vkGetDeviceQueue(m_handle, *idx.present,  0, &m_present_queue);
    if (idx.compute)  vkGetDeviceQueue(m_handle, *idx.compute,  0, &m_compute_queue);
    if (idx.transfer) vkGetDeviceQueue(m_handle, *idx.transfer, 0, &m_transfer_queue);

    if (m_using_dynamic_rendering) {
        m_fn_begin_rendering = reinterpret_cast<PFN_vkCmdBeginRenderingKHR>(
            vkGetDeviceProcAddr(m_handle, api_1_3 ? "vkCmdBeginRendering" : "vkCmdBeginRenderingKHR")
        );
        m_fn_end_rendering = reinterpret_cast<PFN_vkCmdEndRenderingKHR>(
            vkGetDeviceProcAddr(m_handle, api_1_3 ? "vkCmdEndRendering" : "vkCmdEndRenderingKHR")
        );
        if (!m_fn_begin_rendering || !m_fn_end_rendering) {
            if (info.rendering_mode == DynamicRenderingMode::ForceDynamic) {
                destroy();
                rep.report(ErrorAve::VkCreateDevice, "Dynamic Rendering forced but vkCmdBegin/EndRendering entry points unavailable");
                return false;
            }
            m_using_dynamic_rendering = false;
            m_fn_begin_rendering = nullptr;
            m_fn_end_rendering = nullptr;
        }
    }

    if (info.enable_vma) {
        m_vma = internal::create_vma_allocator(instance, physical_device, m_handle, rep);
        if (!m_vma) {
            destroy();
            return false;
        }
    }
    return true;
}

void Device::destroy() noexcept {
    if (m_handle != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(m_handle);
    }
    if (m_vma) {
        internal::destroy_vma_allocator(m_vma);
        m_vma = nullptr;
    }
    if (m_handle != VK_NULL_HANDLE) {
        const VkAllocationCallbacks* alloc = (m_instance && m_instance->context())
            ? m_instance->context()->vk_allocator()
            : nullptr;
        vkDestroyDevice(m_handle, alloc);
        m_handle = VK_NULL_HANDLE;
    }
    m_instance = nullptr;
    m_graphics_queue = VK_NULL_HANDLE;
    m_present_queue  = VK_NULL_HANDLE;
    m_compute_queue  = VK_NULL_HANDLE;
    m_transfer_queue = VK_NULL_HANDLE;
    m_using_dynamic_rendering = false;
    m_fn_begin_rendering = nullptr;
    m_fn_end_rendering   = nullptr;
}

VkResult Device::wait_idle() const noexcept {
    if (m_handle != VK_NULL_HANDLE) {
        return vkDeviceWaitIdle(m_handle);
    }
    return VK_SUCCESS;
}

void Device::cmd_begin_rendering(VkCommandBuffer cmd, const VkRenderingInfo& info) const noexcept {
    if (m_fn_begin_rendering) {
        m_fn_begin_rendering(cmd, &info);
    }
}

void Device::cmd_end_rendering(VkCommandBuffer cmd) const noexcept {
    if (m_fn_end_rendering) {
        m_fn_end_rendering(cmd);
    }
}

} // namespace ave0

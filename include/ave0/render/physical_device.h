#pragma once

#include <ave0/core/vk_info.h>
#include <ave0/error.h>
#include <ave0/render/instance.h>
#include <ave0/render/surface.h>

#include <vulkan/vulkan.h>

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ave0 {

    /// 物理设备评分常量（避免魔数）
    inline constexpr u64 ave0_gpu_score_discrete          = 10000;
    inline constexpr u64 ave0_gpu_score_integrated        = 2000;
    inline constexpr u64 ave0_gpu_score_dynamic_rendering = 500;
    inline constexpr u64 ave0_gpu_score_dedicated_compute = 200;
    inline constexpr u64 ave0_gpu_score_dedicated_transfer = 200;

    struct QueueFamilyIndices {
        std::optional<u32> graphics {};
        std::optional<u32> present {};
        std::optional<u32> compute {};
        std::optional<u32> transfer {};

        [[nodiscard]] inline bool has_graphics() const noexcept { return graphics.has_value(); }
        [[nodiscard]] inline bool has_present()  const noexcept { return present.has_value(); }
        [[nodiscard]] inline bool complete(bool require_present) const noexcept {
            return graphics.has_value() && (!require_present || present.has_value());
        }

        [[nodiscard]] std::vector<u32> unique_families() const;
    };

    struct SwapchainSupportDetails {
        VkSurfaceCapabilitiesKHR capabilities {};
        std::vector<VkSurfaceFormatKHR> formats {};
        std::vector<VkPresentModeKHR> present_modes {};

        [[nodiscard]] inline bool adequate() const noexcept {
            return !formats.empty() && !present_modes.empty();
        }
    };

    struct PhysicalDeviceInfo {
        VkPhysicalDeviceProperties properties {};
        VkPhysicalDeviceFeatures features {};
        VkPhysicalDeviceMemoryProperties memory_properties {};
        std::vector<VkQueueFamilyProperties> queue_families {};
        std::vector<ExtensionProperties> extensions {};
        QueueFamilyIndices indices {};
        bool supports_swapchain { false };
        bool supports_dynamic_rendering { false };
        u64 score { 0 };

        [[nodiscard]] bool has_extension(std::string_view name) const noexcept;
        [[nodiscard]] inline std::string_view device_name() const noexcept {
            return properties.deviceName;
        }
        [[nodiscard]] inline ApiVersion api_version() const noexcept {
            return ApiVersion::from_vk(properties.apiVersion);
        }
    };

    /// 默认 GPU 评分器（独显优先 + 显存容量 + Dynamic Rendering + 专用异步队列）
    [[nodiscard]] u64 default_score_physical_device(
        const PhysicalDeviceInfo& info,
        bool require_surface
    ) noexcept;

    /// 物理设备查询与选卡封装（支持有 Surface 与无头 Headless 双模式）
    class PhysicalDevice {
    public:
        PhysicalDevice() noexcept = default;
        PhysicalDevice(VkPhysicalDevice handle, PhysicalDeviceInfo info) noexcept
            : m_handle(handle)
            , m_info(std::move(info)) {}

        [[nodiscard]] static std::vector<PhysicalDevice> enumerate(
            const Instance& instance,
            const Surface* surface = nullptr,
            Reporter rep = Reporter::silent()
        );

        [[nodiscard]] static std::optional<PhysicalDevice> select_best(
            const Instance& instance,
            const Surface* surface = nullptr,
            Reporter rep = Reporter::silent()
        );

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkPhysicalDevice handle() const noexcept { return m_handle; }
        [[nodiscard]] inline const PhysicalDeviceInfo& info() const noexcept { return m_info; }

        [[nodiscard]] SwapchainSupportDetails query_swapchain_support(VkSurfaceKHR surface) const;

        [[nodiscard]] std::optional<u32> find_memory_type(
            u32 type_filter,
            VkMemoryPropertyFlags properties
        ) const noexcept;

        [[nodiscard]] std::optional<VkFormat> find_supported_format(
            std::span<const VkFormat> candidates,
            VkImageTiling tiling,
            VkFormatFeatureFlags features
        ) const noexcept;

        [[nodiscard]] std::optional<VkFormat> find_depth_format() const noexcept;

    private:
        VkPhysicalDevice m_handle { VK_NULL_HANDLE };
        PhysicalDeviceInfo m_info {};
    };

} // namespace ave0

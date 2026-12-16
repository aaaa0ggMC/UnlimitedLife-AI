#pragma once

#include <ave0/error.h>
#include <ave0/render/device.h>
#include <ave0/render/image.h>
#include <ave0/render/surface.h>

#include <vulkan/vulkan.h>

#include <algorithm>
#include <limits>
#include <span>
#include <vector>

namespace ave0 {

    /// 默认交换链期望帧缓冲数量（三缓冲）
    inline constexpr u32 ave0_default_swapchain_image_count = 3;

    /// 纯逻辑 Swapchain 参数选择策略（无 GPU 依赖，可独立单测）
    struct SwapchainPolicy {
        VkFormat preferred_format { VK_FORMAT_B8G8R8A8_SRGB };
        VkColorSpaceKHR preferred_color_space { VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
        VkPresentModeKHR preferred_present_mode { VK_PRESENT_MODE_MAILBOX_KHR };
        u32 preferred_image_count { ave0_default_swapchain_image_count };

        [[nodiscard]] VkSurfaceFormatKHR choose_format(
            std::span<const VkSurfaceFormatKHR> available
        ) const noexcept {
            if (available.empty()) {
                return VkSurfaceFormatKHR { preferred_format, preferred_color_space };
            }
            if (available.size() == 1 && available[0].format == VK_FORMAT_UNDEFINED) {
                return VkSurfaceFormatKHR { preferred_format, available[0].colorSpace };
            }
            for (const auto& f : available) {
                if (f.format == preferred_format && f.colorSpace == preferred_color_space) {
                    return f;
                }
            }
            for (const auto& f : available) {
                if (f.format == VK_FORMAT_B8G8R8_SRGB && f.colorSpace == preferred_color_space) {
                    return f;
                }
            }
            return available.front();
        }

        [[nodiscard]] VkPresentModeKHR choose_present_mode(
            std::span<const VkPresentModeKHR> available
        ) const noexcept {
            for (const auto m : available) {
                if (m == preferred_present_mode) return m;
            }
            return VK_PRESENT_MODE_FIFO_KHR; // Vulkan 规范保证 FIFO 必然存在
        }

        [[nodiscard]] VkExtent2D choose_extent(
            const VkSurfaceCapabilitiesKHR& caps,
            VkExtent2D desired
        ) const noexcept {
            if (caps.currentExtent.width != std::numeric_limits<u32>::max()) {
                return caps.currentExtent;
            }
            return VkExtent2D {
                .width  = std::clamp(desired.width,  caps.minImageExtent.width,  caps.maxImageExtent.width),
                .height = std::clamp(desired.height, caps.minImageExtent.height, caps.maxImageExtent.height)
            };
        }

        [[nodiscard]] u32 choose_image_count(const VkSurfaceCapabilitiesKHR& caps) const noexcept {
            u32 count = std::max(preferred_image_count, caps.minImageCount);
            if (caps.maxImageCount > 0 && count > caps.maxImageCount) {
                count = caps.maxImageCount;
            }
            return count;
        }
    };

    struct SwapchainCreateInfo {
        VkExtent2D desired_extent { 1280, 720 };
        SwapchainPolicy policy {};
        VkImageUsageFlags image_usage { VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT };
        VkImageUsageFlags optional_image_usage { 0 };
        VkSwapchainKHR old_swapchain { VK_NULL_HANDLE };
        /// 若非空且实际调用了 vkCreateSwapchainKHR(old_swapchain != VK_NULL_HANDLE)，则置为 true
        /// （Vulkan 规范：一旦调用 vkCreateSwapchainKHR，即使创建失败，旧 swapchain 也已进入 retired 状态）
        bool* out_old_retired { nullptr };
    };

    /// Vulkan VkSwapchainKHR 与对应 ImageView 列表 RAII 封装
    class Swapchain {
    public:
        Swapchain() noexcept = default;
        ~Swapchain() { destroy(); }

        Swapchain(const Swapchain&) = delete;
        Swapchain& operator=(const Swapchain&) = delete;

        Swapchain(Swapchain&& other) noexcept;
        Swapchain& operator=(Swapchain&& other) noexcept;

        bool create(
            const Device& device,
            const Surface& surface,
            const SwapchainCreateInfo& info,
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkSwapchainKHR handle() const noexcept { return m_handle; }
        [[nodiscard]] inline VkFormat format() const noexcept { return m_format; }
        [[nodiscard]] inline VkColorSpaceKHR color_space() const noexcept { return m_color_space; }
        [[nodiscard]] inline VkExtent2D extent() const noexcept { return m_extent; }
        [[nodiscard]] inline VkPresentModeKHR present_mode() const noexcept { return m_present_mode; }
        [[nodiscard]] inline VkImageUsageFlags image_usage() const noexcept { return m_image_usage; }
        [[nodiscard]] inline u32 image_count() const noexcept { return static_cast<u32>(m_images.size()); }
        [[nodiscard]] inline const std::vector<VkImage>& images() const noexcept { return m_images; }
        [[nodiscard]] inline const std::vector<ImageView>& views() const noexcept { return m_views; }

    private:
        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
        VkSwapchainKHR m_handle { VK_NULL_HANDLE };
        VkFormat m_format { VK_FORMAT_UNDEFINED };
        VkColorSpaceKHR m_color_space { VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
        VkExtent2D m_extent { 0, 0 };
        VkPresentModeKHR m_present_mode { VK_PRESENT_MODE_FIFO_KHR };
        VkImageUsageFlags m_image_usage { 0 };
        std::vector<VkImage> m_images {};
        std::vector<ImageView> m_views {};
    };

} // namespace ave0

#pragma once

#include <ave0/error.h>
#include <ave0/render/instance.h>

#include <vulkan/vulkan.h>

#include <functional>
#include <memory>

namespace ave0 {

    struct DebugMessengerCreateInfo {
        VkDebugUtilsMessageSeverityFlagsEXT severity {
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT
        };
        VkDebugUtilsMessageTypeFlagsEXT type {
            VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT
        };
        using Callback = std::function<void(
            VkDebugUtilsMessageSeverityFlagBitsEXT,
            VkDebugUtilsMessageTypeFlagsEXT,
            const VkDebugUtilsMessengerCallbackDataEXT&
        )>;
        Callback callback {};
    };

    /// Vulkan VK_EXT_debug_utils 调试信使 RAII 封装
    class DebugMessenger {
    public:
        DebugMessenger() noexcept = default;
        ~DebugMessenger() { destroy(); }

        DebugMessenger(const DebugMessenger&) = delete;
        DebugMessenger& operator=(const DebugMessenger&) = delete;

        DebugMessenger(DebugMessenger&& other) noexcept;
        DebugMessenger& operator=(DebugMessenger&& other) noexcept;

        bool create(
            const Instance& instance,
            const DebugMessengerCreateInfo& info = {},
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkDebugUtilsMessengerEXT handle() const noexcept { return m_handle; }

        /// 构造可用于 VkInstanceCreateInfo::pNext 的临时 CreateInfo
        [[nodiscard]] static VkDebugUtilsMessengerCreateInfoEXT make_vk_create_info(
            VkDebugUtilsMessageSeverityFlagsEXT severity,
            VkDebugUtilsMessageTypeFlagsEXT type,
            PFN_vkDebugUtilsMessengerCallbackEXT fn,
            void* user_data
        ) noexcept;

    private:
        struct CallbackState {
            DebugMessengerCreateInfo::Callback callback {};
        };

        static VKAPI_ATTR VkBool32 VKAPI_CALL vk_callback(
            VkDebugUtilsMessageSeverityFlagBitsEXT severity,
            VkDebugUtilsMessageTypeFlagsEXT type,
            const VkDebugUtilsMessengerCallbackDataEXT* data,
            void* user_data
        ) noexcept;

        std::shared_ptr<InstanceState> m_instance_state {};
        VkDebugUtilsMessengerEXT m_handle { VK_NULL_HANDLE };
        std::unique_ptr<CallbackState> m_state {};
    };

} // namespace ave0

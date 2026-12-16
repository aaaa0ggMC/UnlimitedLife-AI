#pragma once

#include <ave0/error.h>
#include <ave0/render/device.h>

#include <vulkan/vulkan.h>

#include <vector>

namespace ave0 {

    struct CommandPoolCreateInfo {
        u32 queue_family_index { 0 };
        VkCommandPoolCreateFlags flags { VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
    };

    /// Vulkan VkCommandPool 及主/次级命令缓冲分配管理 RAII 封装
    class CommandPool {
    public:
        CommandPool() noexcept = default;
        ~CommandPool() { destroy(); }

        CommandPool(const CommandPool&) = delete;
        CommandPool& operator=(const CommandPool&) = delete;

        CommandPool(CommandPool&& other) noexcept;
        CommandPool& operator=(CommandPool&& other) noexcept;

        bool create(const Device& device, const CommandPoolCreateInfo& info, Reporter rep = Reporter::silent());
        void destroy() noexcept;

        [[nodiscard]] std::vector<VkCommandBuffer> allocate(
            u32 count,
            VkCommandBufferLevel level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            Reporter rep = Reporter::silent()
        ) const;

        bool reset(VkCommandPoolResetFlags flags = 0, Reporter rep = Reporter::silent()) const;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkCommandPool handle() const noexcept { return m_handle; }

    private:
        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
        VkCommandPool m_handle { VK_NULL_HANDLE };
    };

} // namespace ave0

#pragma once

#include <ave0/core/vk_bindings.h>
#include <ave0/error.h>
#include <ave0/render/device.h>

#include <vulkan/vulkan.h>

#include <span>
#include <vector>

namespace ave0 {

    /// Vulkan VkDescriptorSetLayout RAII 封装
    class DescriptorSetLayout {
    public:
        DescriptorSetLayout() noexcept = default;
        ~DescriptorSetLayout() { destroy(); }

        DescriptorSetLayout(const DescriptorSetLayout&) = delete;
        DescriptorSetLayout& operator=(const DescriptorSetLayout&) = delete;

        DescriptorSetLayout(DescriptorSetLayout&& other) noexcept;
        DescriptorSetLayout& operator=(DescriptorSetLayout&& other) noexcept;

        bool create(
            const Device& device,
            const DescriptorSetLayoutInfo& info,
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkDescriptorSetLayout handle() const noexcept { return m_handle; }

    private:
        const Device* m_device { nullptr };
        VkDescriptorSetLayout m_handle { VK_NULL_HANDLE };
    };

    struct DescriptorPoolCreateInfo {
        u32 max_sets { 256 };
        std::vector<VkDescriptorPoolSize> pool_sizes {
            { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         128 },
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 128 },
            { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         64  },
            { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          32  }
        };
        VkDescriptorPoolCreateFlags flags { VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT };
    };

    /// Vulkan VkDescriptorPool RAII 封装
    class DescriptorPool {
    public:
        DescriptorPool() noexcept = default;
        ~DescriptorPool() { destroy(); }

        DescriptorPool(const DescriptorPool&) = delete;
        DescriptorPool& operator=(const DescriptorPool&) = delete;

        DescriptorPool(DescriptorPool&& other) noexcept;
        DescriptorPool& operator=(DescriptorPool&& other) noexcept;

        bool create(
            const Device& device,
            const DescriptorPoolCreateInfo& info = {},
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        [[nodiscard]] VkDescriptorSet allocate(
            VkDescriptorSetLayout layout,
            Reporter rep = Reporter::silent()
        ) const;

        bool reset(Reporter rep = Reporter::silent()) const;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkDescriptorPool handle() const noexcept { return m_handle; }

    private:
        const Device* m_device { nullptr };
        VkDescriptorPool m_handle { VK_NULL_HANDLE };
    };

} // namespace ave0

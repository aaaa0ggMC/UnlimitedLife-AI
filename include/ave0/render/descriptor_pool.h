#pragma once

#include <ave0/core/vk_bindings.h>
#include <ave0/error.h>
#include <ave0/render/buffer.h>
#include <ave0/render/device.h>
#include <ave0/render/image.h>
#include <ave0/render/sampler.h>

#include <vulkan/vulkan.h>

#include <initializer_list>
#include <span>
#include <vector>

namespace ave0 {

    /// 描述符单条写入项（支持 UBO / SSBO / CombinedImageSampler / StorageImage，含数组元素偏移）
    struct DescriptorWrite {
        u32 binding { 0 };
        VkDescriptorType type { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER };
        VkDescriptorBufferInfo buffer_info {};
        VkDescriptorImageInfo image_info {};
        bool is_image { false };
        u32 array_element { 0 };

        [[nodiscard]] static inline DescriptorWrite ubo(
            u32 binding,
            const Buffer& buf,
            VkDeviceSize offset = 0,
            VkDeviceSize range = VK_WHOLE_SIZE,
            u32 array_element = 0
        ) noexcept {
            return DescriptorWrite {
                .binding       = binding,
                .type          = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .buffer_info   = { buf.handle(), offset, range },
                .is_image      = false,
                .array_element = array_element
            };
        }

        [[nodiscard]] static inline DescriptorWrite ssbo(
            u32 binding,
            const Buffer& buf,
            VkDeviceSize offset = 0,
            VkDeviceSize range = VK_WHOLE_SIZE,
            u32 array_element = 0
        ) noexcept {
            return DescriptorWrite {
                .binding       = binding,
                .type          = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .buffer_info   = { buf.handle(), offset, range },
                .is_image      = false,
                .array_element = array_element
            };
        }

        [[nodiscard]] static inline DescriptorWrite image(
            u32 binding,
            const Sampler& sampler,
            VkImageView view,
            VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            u32 array_element = 0
        ) noexcept {
            return DescriptorWrite {
                .binding       = binding,
                .type          = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .image_info    = { sampler.handle(), view, layout },
                .is_image      = true,
                .array_element = array_element
            };
        }

        [[nodiscard]] static inline DescriptorWrite image(
            u32 binding,
            const Sampler& sampler,
            const Image& img,
            VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            u32 array_element = 0
        ) noexcept {
            return image(binding, sampler, img.view(), layout, array_element);
        }

        [[nodiscard]] static inline DescriptorWrite storage_image(
            u32 binding,
            VkImageView view,
            VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL,
            u32 array_element = 0
        ) noexcept {
            return DescriptorWrite {
                .binding       = binding,
                .type          = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .image_info    = { VK_NULL_HANDLE, view, layout },
                .is_image      = true,
                .array_element = array_element
            };
        }
    };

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

        void write(
            VkDescriptorSet set,
            std::span<const DescriptorWrite> writes
        ) const;

        [[nodiscard]] VkDescriptorSet allocate_and_write(
            VkDescriptorSetLayout layout,
            std::span<const DescriptorWrite> writes,
            Reporter rep = Reporter::silent()
        ) const;

        [[nodiscard]] inline VkDescriptorSet allocate_and_write(
            VkDescriptorSetLayout layout,
            std::initializer_list<DescriptorWrite> writes,
            Reporter rep = Reporter::silent()
        ) const {
            return allocate_and_write(layout, std::span<const DescriptorWrite>(writes.begin(), writes.size()), rep);
        }

        bool reset(Reporter rep = Reporter::silent()) const;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkDescriptorPool handle() const noexcept { return m_handle; }

    private:
        const Device* m_device { nullptr };
        VkDescriptorPool m_handle { VK_NULL_HANDLE };
    };

} // namespace ave0

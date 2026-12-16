#pragma once

#include <ave0/core/vk_bindings.h>
#include <ave0/error.h>
#include <ave0/render/buffer.h>
#include <ave0/render/buffer_slice.h>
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

        [[nodiscard]] static inline DescriptorWrite ubo(
            u32 binding,
            const BufferSlice& slice,
            u32 array_element = 0
        ) noexcept {
            return DescriptorWrite {
                .binding       = binding,
                .type          = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .buffer_info   = slice.descriptor_info(),
                .is_image      = false,
                .array_element = array_element
            };
        }

        [[nodiscard]] static inline DescriptorWrite dynamic_ubo(
            u32 binding,
            const Buffer& buf,
            VkDeviceSize offset = 0,
            VkDeviceSize range = VK_WHOLE_SIZE,
            u32 array_element = 0
        ) noexcept {
            return DescriptorWrite {
                .binding       = binding,
                .type          = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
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

        [[nodiscard]] static inline DescriptorWrite ssbo(
            u32 binding,
            const BufferSlice& slice,
            u32 array_element = 0
        ) noexcept {
            return DescriptorWrite {
                .binding       = binding,
                .type          = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .buffer_info   = slice.descriptor_info(),
                .is_image      = false,
                .array_element = array_element
            };
        }

        [[nodiscard]] static inline DescriptorWrite dynamic_ssbo(
            u32 binding,
            const Buffer& buf,
            VkDeviceSize offset = 0,
            VkDeviceSize range = VK_WHOLE_SIZE,
            u32 array_element = 0
        ) noexcept {
            return DescriptorWrite {
                .binding       = binding,
                .type          = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC,
                .buffer_info   = { buf.handle(), offset, range },
                .is_image      = false,
                .array_element = array_element
            };
        }

        [[nodiscard]] static inline DescriptorWrite image(
            u32 binding,
            const Sampler& sampler,
            VkImageView view,
            ImageLayoutField layout = ImageLayout::ShaderReadOnly,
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
            ImageLayoutField layout = ImageLayout::ShaderReadOnly,
            u32 array_element = 0
        ) noexcept {
            return image(binding, sampler, img.view(), layout, array_element);
        }

        [[nodiscard]] static inline DescriptorWrite storage_image(
            u32 binding,
            VkImageView view,
            ImageLayoutField layout = ImageLayout::General,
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

    class DescriptorSet;

    /// 链式批量描述符更新器：收集多条 DescriptorWrite，调用 commit() 一次性提交 vkUpdateDescriptorSets
    class DescriptorUpdater {
    public:
        DescriptorUpdater(const Device* device, VkDescriptorSet set) noexcept
            : m_device(device), m_set(set) {}

        inline DescriptorUpdater& add(const DescriptorWrite& w) {
            m_writes.push_back(w);
            return *this;
        }
        inline DescriptorUpdater& ubo(u32 binding, const Buffer& buf, VkDeviceSize offset = 0, VkDeviceSize range = VK_WHOLE_SIZE, u32 array_element = 0) {
            return add(DescriptorWrite::ubo(binding, buf, offset, range, array_element));
        }
        inline DescriptorUpdater& ubo(u32 binding, const BufferSlice& slice, u32 array_element = 0) {
            return add(DescriptorWrite::ubo(binding, slice, array_element));
        }
        inline DescriptorUpdater& dynamic_ubo(u32 binding, const Buffer& buf, VkDeviceSize offset = 0, VkDeviceSize range = VK_WHOLE_SIZE, u32 array_element = 0) {
            return add(DescriptorWrite::dynamic_ubo(binding, buf, offset, range, array_element));
        }
        inline DescriptorUpdater& ssbo(u32 binding, const Buffer& buf, VkDeviceSize offset = 0, VkDeviceSize range = VK_WHOLE_SIZE, u32 array_element = 0) {
            return add(DescriptorWrite::ssbo(binding, buf, offset, range, array_element));
        }
        inline DescriptorUpdater& ssbo(u32 binding, const BufferSlice& slice, u32 array_element = 0) {
            return add(DescriptorWrite::ssbo(binding, slice, array_element));
        }
        inline DescriptorUpdater& dynamic_ssbo(u32 binding, const Buffer& buf, VkDeviceSize offset = 0, VkDeviceSize range = VK_WHOLE_SIZE, u32 array_element = 0) {
            return add(DescriptorWrite::dynamic_ssbo(binding, buf, offset, range, array_element));
        }
        inline DescriptorUpdater& image(u32 binding, const Sampler& sampler, VkImageView view, ImageLayoutField layout = ImageLayout::ShaderReadOnly, u32 array_element = 0) {
            return add(DescriptorWrite::image(binding, sampler, view, layout, array_element));
        }
        inline DescriptorUpdater& image(u32 binding, const Sampler& sampler, const Image& img, ImageLayoutField layout = ImageLayout::ShaderReadOnly, u32 array_element = 0) {
            return add(DescriptorWrite::image(binding, sampler, img, layout, array_element));
        }
        inline DescriptorUpdater& storage_image(u32 binding, VkImageView view, ImageLayoutField layout = ImageLayout::General, u32 array_element = 0) {
            return add(DescriptorWrite::storage_image(binding, view, layout, array_element));
        }

        void commit() const;

    private:
        const Device* m_device { nullptr };
        VkDescriptorSet m_set { VK_NULL_HANDLE };
        std::vector<DescriptorWrite> m_writes {};
    };

    /// 轻量非所有权 VkDescriptorSet 句柄封装（生命周期由所属 DescriptorPool 统一管理，支持就地 write 与链式 updater）
    class DescriptorSet {
    public:
        constexpr DescriptorSet() noexcept = default;
        constexpr DescriptorSet(const Device* device, VkDescriptorSet handle) noexcept
            : m_device(device), m_handle(handle) {}

        [[nodiscard]] constexpr bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] constexpr explicit operator bool() const noexcept { return valid(); }
        [[nodiscard]] constexpr VkDescriptorSet handle() const noexcept { return m_handle; }
        [[nodiscard]] constexpr operator VkDescriptorSet() const noexcept { return m_handle; }
        [[nodiscard]] constexpr const Device* device() const noexcept { return m_device; }

        void write(std::span<const DescriptorWrite> writes) const;
        inline void write(std::initializer_list<DescriptorWrite> writes) const {
            write(std::span<const DescriptorWrite>(writes.begin(), writes.size()));
        }

        [[nodiscard]] inline DescriptorUpdater updater() const noexcept {
            return DescriptorUpdater(m_device, m_handle);
        }

        [[nodiscard]] friend constexpr bool operator==(const DescriptorSet& a, const DescriptorSet& b) noexcept {
            return a.m_handle == b.m_handle;
        }
        [[nodiscard]] friend constexpr bool operator==(const DescriptorSet& a, VkDescriptorSet b) noexcept {
            return a.m_handle == b;
        }

    private:
        const Device* m_device { nullptr };
        VkDescriptorSet m_handle { VK_NULL_HANDLE };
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
        std::shared_ptr<DeviceState> m_device_state {};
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

        [[nodiscard]] DescriptorSet allocate(
            VkDescriptorSetLayout layout,
            Reporter rep = Reporter::silent()
        ) const;

        [[nodiscard]] std::vector<DescriptorSet> allocate_batch(
            std::span<const VkDescriptorSetLayout> layouts,
            Reporter rep = Reporter::silent()
        ) const;

        [[nodiscard]] std::vector<DescriptorSet> allocate_many(
            VkDescriptorSetLayout layout,
            u32 count,
            Reporter rep = Reporter::silent()
        ) const;

        void write(
            VkDescriptorSet set,
            std::span<const DescriptorWrite> writes
        ) const;

        inline void write(
            VkDescriptorSet set,
            std::initializer_list<DescriptorWrite> writes
        ) const {
            write(set, std::span<const DescriptorWrite>(writes.begin(), writes.size()));
        }

        [[nodiscard]] DescriptorSet allocate_and_write(
            VkDescriptorSetLayout layout,
            std::span<const DescriptorWrite> writes,
            Reporter rep = Reporter::silent()
        ) const;

        [[nodiscard]] inline DescriptorSet allocate_and_write(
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
        std::shared_ptr<DeviceState> m_device_state {};
        VkDescriptorPool m_handle { VK_NULL_HANDLE };
    };

} // namespace ave0

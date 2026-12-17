#pragma once

#include <ave0/error.h>
#include <ave0/render/device.h>

#include <vulkan/vulkan.h>

#include <cstddef>
#include <span>

struct VmaAllocation_T;

namespace ave0 {

    using VmaAllocationHandle = VmaAllocation_T*;

    enum class MemoryUsage : u8 {
        GpuOnly  = 0, ///< DEVICE_LOCAL（不可 CPU 映射，经 staging 上传）
        CpuToGpu = 1, ///< HOST_VISIBLE 持久映射（UBO / 动态顶点 / Staging）
        GpuToCpu = 2  ///< HOST_VISIBLE + HOST_CACHED（回读截屏 / Compute 结果）
    };

    struct BufferCreateInfo {
        VkDeviceSize size { 0 };
        BufferUsageField usage { BufferUsage::None };
        MemoryUsage memory_usage { MemoryUsage::GpuOnly };
        bool persistent_map { false };
    };

    /// 基于 VMA 的 Vulkan VkBuffer RAII 封装（对外完全隐藏 VMA 头文件）
    class Buffer {
    public:
        Buffer() noexcept = default;
        ~Buffer() { destroy(); }

        Buffer(const Buffer&) = delete;
        Buffer& operator=(const Buffer&) = delete;

        Buffer(Buffer&& other) noexcept;
        Buffer& operator=(Buffer&& other) noexcept;

        bool create(const Device& device, const BufferCreateInfo& info, Reporter rep = Reporter::silent());
        void destroy() noexcept;

        [[nodiscard]] void* map(Reporter rep = Reporter::silent());
        void unmap() noexcept;

        bool write(const void* data, VkDeviceSize size, VkDeviceSize offset = 0, Reporter rep = Reporter::silent());
        bool flush(VkDeviceSize offset = 0, VkDeviceSize size = VK_WHOLE_SIZE, Reporter rep = Reporter::silent()) const;
        bool invalidate(VkDeviceSize offset = 0, VkDeviceSize size = VK_WHOLE_SIZE, Reporter rep = Reporter::silent()) const;

        template<class T>
        bool write_span(std::span<const T> items, VkDeviceSize offset = 0, Reporter rep = Reporter::silent()) {
            return write(items.data(), static_cast<VkDeviceSize>(items.size_bytes()), offset, rep);
        }

        template<class T>
        bool upload(const T& value, VkDeviceSize offset = 0, Reporter rep = Reporter::silent()) {
            return write(&value, static_cast<VkDeviceSize>(sizeof(T)), offset, rep);
        }

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkBuffer handle() const noexcept { return m_handle; }
        [[nodiscard]] inline VkDeviceSize size() const noexcept { return m_size; }
        [[nodiscard]] inline void* mapped_data() const noexcept { return m_mapped; }
        [[nodiscard]] inline MemoryUsage memory_usage() const noexcept { return m_memory_usage; }

        /// 便捷工厂方法
        [[nodiscard]] static Buffer create_staging(const Device& device, VkDeviceSize size, Reporter rep = Reporter::silent());
        [[nodiscard]] static Buffer create_uniform(const Device& device, VkDeviceSize size, Reporter rep = Reporter::silent());
        [[nodiscard]] static Buffer create_vertex(const Device& device, VkDeviceSize size, Reporter rep = Reporter::silent());
        [[nodiscard]] static Buffer create_index(const Device& device, VkDeviceSize size, Reporter rep = Reporter::silent());
        [[nodiscard]] static Buffer create_storage(const Device& device, VkDeviceSize size, MemoryUsage usage = MemoryUsage::GpuOnly, Reporter rep = Reporter::silent());

    private:
        friend class UploadContext;
        bool create_on(const std::shared_ptr<DeviceState>& state, const BufferCreateInfo& info, Reporter rep);
        static Buffer staging_on(const std::shared_ptr<DeviceState>& state, VkDeviceSize size, Reporter rep);
        std::shared_ptr<DeviceState> m_device_state {};
        VkBuffer m_handle { VK_NULL_HANDLE };
        VmaAllocationHandle m_allocation { nullptr };
        VkDeviceSize m_size { 0 };
        MemoryUsage m_memory_usage { MemoryUsage::GpuOnly };
        void* m_mapped { nullptr };
        bool m_persistent_mapped { false };
    };

} // namespace ave0

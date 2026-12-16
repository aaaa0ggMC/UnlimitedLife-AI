#pragma once

#include <ave0/error.h>
#include <ave0/render/buffer.h>
#include <ave0/render/buffer_slice.h>
#include <ave0/render/device.h>
#include <ave0/render/image.h>

#include <alib0/terminate.h>

#include <vulkan/vulkan.h>

#include <functional>
#include <vector>

namespace ave0 {

    /// 一次性同步上传上下文（专用 CommandPool + Fence，支持立即命令提交与 Staging 拷贝）
    class UploadContext {
    public:
        UploadContext() noexcept = default;
        ~UploadContext() { destroy(); }

        UploadContext(const UploadContext&) = delete;
        UploadContext& operator=(const UploadContext&) = delete;

        UploadContext(UploadContext&& other) noexcept;
        UploadContext& operator=(UploadContext&& other) noexcept;

        bool create(const Device& device, Reporter rep = Reporter::silent());
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept {
            return m_pool != VK_NULL_HANDLE && m_fence != VK_NULL_HANDLE;
        }

        /// 录制并同步等待一次单次提交命令缓冲
        bool submit_immediate(
            const std::function<void(VkCommandBuffer)>& record_fn,
            Reporter rep = Reporter::silent()
        ) const;

        /// 经临时 Staging Buffer 将主机数据上传至 GPU-Only 目标缓冲
        bool upload_buffer(
            const void* src_data,
            VkDeviceSize size,
            Buffer& dst_buffer,
            VkDeviceSize dst_offset = 0,
            Reporter rep = Reporter::silent()
        ) const;

        /// 经临时 Staging Buffer 将像素数据上传至 GPU 图像并转换布局至 SHADER_READ_ONLY_OPTIMAL
        bool upload_image(
            const void* pixels,
            VkDeviceSize byte_size,
            Image& dst_image,
            Reporter rep = Reporter::silent()
        ) const;

        /// 经临时 Staging Buffer 将 3D 体积像素数据上传至 GPU 3D 图像并转换布局至 SHADER_READ_ONLY_OPTIMAL
        bool upload_image_3d(
            const void* pixels,
            VkDeviceSize byte_size,
            Image& dst_image,
            VkExtent3D extent,
            VkPipelineStageFlags final_stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            Reporter rep = Reporter::silent()
        ) const;

        /// 将 GPU 图像内容回读至 CPU 内存（自动经 GpuToCpu 缓冲拷贝并恢复原布局）
        bool readback_image(
            VkImage src_image,
            VkExtent2D extent,
            ImageLayoutField current_layout,
            ImageLayoutField restore_layout,
            std::vector<u8>& out_bytes,
            u32 bytes_per_pixel = 4,
            ImageAspectField aspect = ImageAspect::Color,
            Reporter rep = Reporter::silent()
        ) const;

        /// 将 ave0::Image 内容回读至 CPU 内存（要求图像创建时带 ImageUsage::TransferSrc）
        inline bool readback_image(
            const Image& src_image,
            std::vector<u8>& out_bytes,
            u32 bytes_per_pixel = 4,
            Reporter rep = Reporter::silent()
        ) const {
            if (!src_image.valid()) {
                rep.report(ErrorAve::VkImageUpload, "UploadContext::readback_image: invalid Image");
                return false;
            }
            return readback_image(
                src_image.handle(),
                src_image.extent(),
                src_image.layout(),
                src_image.layout(),
                out_bytes,
                bytes_per_pixel,
                src_image.aspect(),
                rep
            );
        }

        /// 辅助函数：录制精细图像内存屏障
        static inline void cmd_image_barrier(
            VkCommandBuffer cmd,
            VkImage image,
            VkImageLayout old_layout,
            VkImageLayout new_layout,
            VkPipelineStageFlags src_stage,
            VkAccessFlags src_access,
            VkPipelineStageFlags dst_stage,
            VkAccessFlags dst_access,
            VkImageSubresourceRange subresource_range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
        ) noexcept {
            VkImageMemoryBarrier barrier {};
            barrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.srcAccessMask       = src_access;
            barrier.dstAccessMask       = dst_access;
            barrier.oldLayout           = old_layout;
            barrier.newLayout           = new_layout;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image               = image;
            barrier.subresourceRange    = subresource_range;
            vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        }

        /// 辅助函数：录制全局内存屏障（常用于 Compute -> Compute / Host / Fragment 同步）
        static inline void cmd_memory_barrier(
            VkCommandBuffer cmd,
            VkPipelineStageFlags src_stage,
            VkAccessFlags src_access,
            VkPipelineStageFlags dst_stage,
            VkAccessFlags dst_access
        ) noexcept {
            VkMemoryBarrier barrier {};
            barrier.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            barrier.srcAccessMask = src_access;
            barrier.dstAccessMask = dst_access;
            vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        }

        /// 辅助函数：录制图像布局转换屏障
        static void cmd_transition_image_layout(
            VkCommandBuffer cmd,
            VkImage image,
            VkImageAspectFlags aspect,
            VkImageLayout old_layout,
            VkImageLayout new_layout,
            u32 mip_levels = 1,
            u32 array_layers = 1
        ) noexcept;

    private:
        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
        VkCommandPool m_pool { VK_NULL_HANDLE };
        VkFence m_fence { VK_NULL_HANDLE };
        VkQueue m_queue { VK_NULL_HANDLE };
    };

    /// 组合 Buffer + LinearBufferArena，简化几何与 UBO/SSBO 子分配与上传
    struct ArenaBuffer {
        Buffer buf;
        LinearBufferArena arena;

        bool create(
            const Device& dev,
            VkDeviceSize size,
            BufferUsageField usage,
            MemoryUsage mem_usage,
            bool persistent_map = false,
            Reporter rep = Reporter::silent()
        ) {
            BufferCreateInfo ci {};
            ci.size           = size;
            ci.usage          = usage;
            ci.memory_usage   = mem_usage;
            ci.persistent_map = persistent_map;
            if (!buf.create(dev, ci, rep)) return false;
            arena = LinearBufferArena(buf.handle(), size, 0);
            return true;
        }

        template<class T>
        bool upload(const T& value, VkDeviceSize offset = 0, Reporter rep = Reporter::silent()) {
            return buf.upload(value, offset, rep);
        }

        template<class T>
        BufferSlice alloc_and_upload(
            std::span<const T> items,
            const UploadContext& upload_ctx,
            VkDeviceSize alignment = 16,
            Reporter rep = Reporter::silent()
        ) {
            const VkDeviceSize bytes = static_cast<VkDeviceSize>(items.size_bytes());
            auto slice_opt = arena.allocate(bytes, alignment);
            if (!slice_opt) {
                alib0::panicf("ArenaBuffer out of space (need {} bytes, remaining {} bytes)",
                              bytes, arena.remaining());
            }
            if (!upload_ctx.upload_buffer(items.data(), bytes, buf, slice_opt->offset, rep)) {
                alib0::panicf("ArenaBuffer upload_buffer failed ({} bytes)", bytes);
            }
            return *slice_opt;
        }

        template<class T>
        BufferSlice alloc_and_upload(
            const std::vector<T>& items,
            const UploadContext& upload_ctx,
            VkDeviceSize alignment = 16,
            Reporter rep = Reporter::silent()
        ) {
            return alloc_and_upload(std::span<const T>(items), upload_ctx, alignment, rep);
        }
    };

    /// 支持 CPU 持久映射 + GPU BufferSlice 的线性帧缓冲分配器（配合 MappedSlice::as<T>() 零拷贝写入）
    class MappedLinearArena {
    public:
        MappedLinearArena() noexcept = default;

        bool create(
            const Device& dev,
            VkDeviceSize capacity,
            BufferUsageField usage = BufferUsage::Vertex,
            Reporter rep = Reporter::silent()
        ) {
            destroy();
            BufferCreateInfo bci {};
            bci.size           = capacity;
            bci.usage          = usage;
            bci.memory_usage   = MemoryUsage::CpuToGpu;
            bci.persistent_map = true;
            if (!m_buffer.create(dev, bci, rep)) return false;
            m_arena = LinearBufferArena(m_buffer.handle(), capacity, 0);
            m_base_ptr = static_cast<std::byte*>(m_buffer.mapped_data());
            return m_base_ptr != nullptr;
        }

        void destroy() noexcept {
            m_buffer.destroy();
            m_arena = {};
            m_base_ptr = nullptr;
        }

        inline void reset() noexcept { m_arena.reset(); }

        [[nodiscard]] inline MappedSlice allocate(VkDeviceSize size, VkDeviceSize alignment = 16) noexcept {
            auto slice = m_arena.allocate(size, alignment);
            if (!slice.has_value() || !m_base_ptr) return {};
            return MappedSlice {
                .gpu = *slice,
                .cpu = m_base_ptr + slice->offset
            };
        }

        template<class T>
        [[nodiscard]] inline MappedSlice allocate_n(std::size_t count, VkDeviceSize alignment = alignof(T)) noexcept {
            return allocate(static_cast<VkDeviceSize>(count * sizeof(T)), alignment);
        }

        [[nodiscard]] inline bool valid() const noexcept { return m_buffer.valid() && m_base_ptr != nullptr; }
        [[nodiscard]] inline VkDeviceSize capacity() const noexcept { return m_arena.capacity(); }
        [[nodiscard]] inline VkDeviceSize used() const noexcept { return m_arena.used(); }
        [[nodiscard]] inline VkDeviceSize remaining() const noexcept { return m_arena.remaining(); }
        [[nodiscard]] inline const Buffer& buffer() const noexcept { return m_buffer; }

    private:
        Buffer            m_buffer {};
        LinearBufferArena m_arena {};
        std::byte*        m_base_ptr { nullptr };
    };

} // namespace ave0

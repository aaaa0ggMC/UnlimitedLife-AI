#pragma once

#include <ave0/error.h>
#include <ave0/render/buffer.h>
#include <ave0/render/device.h>
#include <ave0/render/image.h>

#include <vulkan/vulkan.h>

#include <functional>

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
        VkCommandPool m_pool { VK_NULL_HANDLE };
        VkFence m_fence { VK_NULL_HANDLE };
        VkQueue m_queue { VK_NULL_HANDLE };
    };

} // namespace ave0

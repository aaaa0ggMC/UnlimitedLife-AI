#pragma once

#include <ave0/error.h>
#include <ave0/render/device.h>

#include <vulkan/vulkan.h>

#include <vector>

namespace ave0 {

    /// 默认最大同时在飞帧数
    inline constexpr u32 ave0_default_frames_in_flight = 2;
    /// 默认 acquire / fence 等待超时（1 秒，避免对不支持无限前向进度的 Surface 永久阻塞）
    inline constexpr u64 ave0_default_acquire_timeout_ns = 1'000'000'000ULL;

    struct FrameSync {
        VkSemaphore image_available { VK_NULL_HANDLE };
        VkSemaphore render_finished { VK_NULL_HANDLE };
        VkFence     in_flight       { VK_NULL_HANDLE };
    };

    /// 多帧在飞同步原语集合 RAII 封装
    class SyncObjects {
    public:
        SyncObjects() noexcept = default;
        ~SyncObjects() { destroy(); }

        SyncObjects(const SyncObjects&) = delete;
        SyncObjects& operator=(const SyncObjects&) = delete;

        SyncObjects(SyncObjects&& other) noexcept;
        SyncObjects& operator=(SyncObjects&& other) noexcept;

        bool create(
            const Device& device,
            u32 frames_in_flight = ave0_default_frames_in_flight,
            u32 swapchain_image_count = 0,
            Reporter rep = Reporter::silent()
        );
        /// Swapchain 重建后刷新按 image_index 索引的 render_finished 信号量与在飞图像表
        bool resize_swapchain_images(u32 swapchain_image_count, Reporter rep = Reporter::silent());
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return !m_frames.empty(); }
        [[nodiscard]] inline u32 frame_count() const noexcept { return static_cast<u32>(m_frames.size()); }
        [[nodiscard]] inline u32 image_semaphore_count() const noexcept { return static_cast<u32>(m_render_finished.size()); }
        [[nodiscard]] inline const FrameSync& frame(u32 idx) const noexcept { return m_frames[idx]; }
        /// 按交换链 image_index 获取独立 render_finished 信号量（避免 VUID-vkQueueSubmit-pSignalSemaphores-00067）
        [[nodiscard]] inline VkSemaphore render_finished(u32 image_index) const noexcept {
            return m_render_finished[image_index];
        }

        bool wait_frame(u32 idx, u64 timeout_ns = UINT64_MAX, Reporter rep = Reporter::silent()) const;
        bool reset_frame(u32 idx, Reporter rep = Reporter::silent()) const;
        /// 若同一 swapchain image 仍被其他在飞帧占用，等待其 fence 完成后再绑定当前帧的 fence
        bool wait_image_in_flight(u32 image_index, u32 frame_idx, u64 timeout_ns = UINT64_MAX, Reporter rep = Reporter::silent());

    private:
        void destroy_image_semaphores() noexcept;

        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
        std::vector<FrameSync> m_frames {};
        std::vector<VkSemaphore> m_render_finished {};
        std::vector<VkFence> m_images_in_flight {};
    };

} // namespace ave0

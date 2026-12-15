#pragma once

#include <ave0/error.h>
#include <ave0/render/device.h>

#include <vulkan/vulkan.h>

#include <vector>

namespace ave0 {

    /// 默认最大同时在飞帧数
    inline constexpr u32 ave0_default_frames_in_flight = 2;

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
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return !m_frames.empty(); }
        [[nodiscard]] inline u32 frame_count() const noexcept { return static_cast<u32>(m_frames.size()); }
        [[nodiscard]] inline const FrameSync& frame(u32 idx) const noexcept { return m_frames[idx]; }

        bool wait_frame(u32 idx, u64 timeout_ns = UINT64_MAX, Reporter rep = Reporter::silent()) const;
        bool reset_frame(u32 idx, Reporter rep = Reporter::silent()) const;

    private:
        const Device* m_device { nullptr };
        std::vector<FrameSync> m_frames {};
    };

} // namespace ave0

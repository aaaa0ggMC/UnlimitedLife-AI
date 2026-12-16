#pragma once

#include <ave0/error.h>
#include <ave0/render/instance.h>
#include <ave0/window/window_base.h>

#include <vulkan/vulkan.h>

namespace ave0 {

    /// 跨平台 VkSurfaceKHR RAII 封装（委托 WindowBase::create_surface 屏蔽 GLFW/Android 差异）
    class Surface {
    public:
        Surface() noexcept = default;
        ~Surface() { destroy(); }

        Surface(const Surface&) = delete;
        Surface& operator=(const Surface&) = delete;

        Surface(Surface&& other) noexcept;
        Surface& operator=(Surface&& other) noexcept;

        bool create(
            const Instance& instance,
            const WindowBase& window,
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkSurfaceKHR handle() const noexcept { return m_handle; }

    private:
        std::shared_ptr<InstanceState> m_instance_state {};
        VkSurfaceKHR m_handle { VK_NULL_HANDLE };
    };

} // namespace ave0

#pragma once

#include <ave0/window/window_base.h>

#if defined(__ANDROID__)
#include <android/native_window.h>
#include <vulkan/vulkan_android.h>

namespace ave0 {

    /// Android 原生 ANativeWindow 后端（与桌面 GlfwWindow 共享 WindowBase 契约）
    class AndroidWindow final : public WindowBase {
    public:
        AndroidWindow() noexcept : WindowBase(WindowBackend::Android) {}
        ~AndroidWindow() override = default;

        bool attach(ANativeWindow* native_window, Reporter rep = Reporter::silent()) {
            if (!native_window) {
                rep.report(ErrorAve::WindowInitFailed, "AndroidWindow::attach received null ANativeWindow*");
                return false;
            }
            m_native = native_window;
            m_closed = false;
            return true;
        }

        void detach() noexcept {
            m_native = nullptr;
            m_closed = true;
        }

        [[nodiscard]] bool valid() const noexcept override { return m_native != nullptr; }
        [[nodiscard]] bool should_close() const noexcept override { return m_closed || m_native == nullptr; }
        void request_close() noexcept override { m_closed = true; }
        void poll_events() override {}

        [[nodiscard]] WindowExtent framebuffer_size() const noexcept override {
            if (!m_native) return {};
            const int32_t w = ANativeWindow_getWidth(m_native);
            const int32_t h = ANativeWindow_getHeight(m_native);
            return WindowExtent {
                .width = w > 0 ? static_cast<u32>(w) : 0u,
                .height = h > 0 ? static_cast<u32>(h) : 0u
            };
        }

        [[nodiscard]] std::vector<std::string> required_instance_extensions() const override {
            return { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME };
        }

        [[nodiscard]] VkSurfaceKHR create_surface(
            VkInstance instance,
            const VkAllocationCallbacks* allocator,
            Reporter rep
        ) const override {
            if (!m_native || instance == VK_NULL_HANDLE) {
                rep.report(ErrorAve::VkCreateSurface, "AndroidWindow::create_surface called with null handle");
                return VK_NULL_HANDLE;
            }
            VkAndroidSurfaceCreateInfoKHR ci {
                .sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR,
                .pNext = nullptr,
                .flags = 0,
                .window = m_native
            };
            VkSurfaceKHR surface = VK_NULL_HANDLE;
            const VkResult res = vkCreateAndroidSurfaceKHR(instance, &ci, allocator, &surface);
            if (res != VK_SUCCESS) {
                rep.report(ErrorAve::VkCreateSurface, "vkCreateAndroidSurfaceKHR failed (VkResult={})", static_cast<int>(res));
                return VK_NULL_HANDLE;
            }
            return surface;
        }

        [[nodiscard]] inline void* native_handle() const noexcept override { return m_native; }
        [[nodiscard]] inline ANativeWindow* android_window() const noexcept { return m_native; }

    private:
        ANativeWindow* m_native { nullptr };
        bool m_closed { false };
    };

} // namespace ave0
#endif // defined(__ANDROID__)

#pragma once

#include <ave0/context.h>
#include <ave0/error.h>
#include <ave0/window/input.h>

#include <vulkan/vulkan.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ave0 {

    /// 跨平台窗口后端标识（运行期可查，避免业务层散落 #ifdef __ANDROID__）
    enum class WindowBackend : u8 {
        GLFW = 0,
        Android = 1,
        Headless = 2
    };

    [[nodiscard]] inline constexpr std::string_view to_string(WindowBackend b) noexcept {
        switch (b) {
        case WindowBackend::GLFW:     return "GLFW";
        case WindowBackend::Android:  return "Android";
        case WindowBackend::Headless: return "Headless";
        }
        return "Unknown";
    }

    enum class CursorMode : u8 {
        Normal = 0,
        Hidden = 1,
        Disabled = 2
    };

    enum class WindowStyle : u8 {
        Default = 0,
        Borderless = 1,
        Resizable = 2,
        Fullscreen = 3
    };

    struct WindowExtent {
        u32 width { 0 };
        u32 height { 0 };

        [[nodiscard]] constexpr bool empty() const noexcept { return width == 0 || height == 0; }
        [[nodiscard]] constexpr VkExtent2D to_vk() const noexcept { return VkExtent2D { width, height }; }
        [[nodiscard]] constexpr bool operator==(const WindowExtent&) const noexcept = default;
    };

    struct CreateWindowInfo {
        Context* ctx { nullptr };
        std::string title { "AVE0 Window" };
        u32 width { 1280 };
        u32 height { 720 };
        WindowStyle style { WindowStyle::Resizable };
        CursorMode cursor_mode { CursorMode::Normal };
        void* native_handle { nullptr }; ///< Android 传入 ANativeWindow*；桌面 GLFW 传 nullptr
    };

    /// 跨平台窗口抽象基类（Desktop GLFW / Android ANativeWindow / Headless 共用同一契约）
    class WindowBase {
    public:
        using ResizeCallback = std::function<void(u32, u32)>;

        explicit WindowBase(WindowBackend backend) noexcept : m_backend(backend) {}
        virtual ~WindowBase() = default;

        WindowBase(const WindowBase&) = delete;
        WindowBase& operator=(const WindowBase&) = delete;

        [[nodiscard]] inline WindowBackend backend() const noexcept { return m_backend; }

        [[nodiscard]] virtual bool valid() const noexcept = 0;
        [[nodiscard]] virtual bool should_close() const noexcept = 0;
        virtual void request_close() noexcept = 0;
        virtual void poll_events() = 0;
        [[nodiscard]] virtual WindowExtent framebuffer_size() const noexcept = 0;
        [[nodiscard]] virtual std::vector<std::string> required_instance_extensions() const = 0;

        /// 为指定 VkInstance 创建平台对应的 VkSurfaceKHR
        [[nodiscard]] virtual VkSurfaceKHR create_surface(
            VkInstance instance,
            const VkAllocationCallbacks* allocator,
            Reporter rep
        ) const = 0;

        virtual void set_cursor_mode(CursorMode mode) noexcept { m_cursor_mode = mode; }
        [[nodiscard]] virtual CursorMode cursor_mode() const noexcept { return m_cursor_mode; }

        inline void bind_input(Input* input) noexcept { m_input = input; }
        [[nodiscard]] inline Input* bound_input() const noexcept { return m_input; }

        inline void on_resize(ResizeCallback cb) {
            m_resize_callbacks.push_back(std::move(cb));
        }

    protected:
        inline void notify_resize(u32 w, u32 h) {
            for (const auto& cb : m_resize_callbacks) {
                if (cb) cb(w, h);
            }
        }

        WindowBackend m_backend { WindowBackend::Headless };
        CursorMode m_cursor_mode { CursorMode::Normal };
        Input* m_input { nullptr };
        std::vector<ResizeCallback> m_resize_callbacks;
    };

    /// 无头虚拟窗口（用于 CI / Docker / 离屏渲染管线测试）
    class HeadlessWindow final : public WindowBase {
    public:
        explicit HeadlessWindow(u32 width = 1280, u32 height = 720) noexcept
            : WindowBase(WindowBackend::Headless)
            , m_extent { width, height } {}

        [[nodiscard]] bool valid() const noexcept override { return true; }
        [[nodiscard]] bool should_close() const noexcept override { return m_closed; }
        void request_close() noexcept override { m_closed = true; }
        void poll_events() override {}
        [[nodiscard]] WindowExtent framebuffer_size() const noexcept override { return m_extent; }
        [[nodiscard]] std::vector<std::string> required_instance_extensions() const override { return {}; }

        [[nodiscard]] VkSurfaceKHR create_surface(
            VkInstance,
            const VkAllocationCallbacks*,
            Reporter rep
        ) const override {
            rep.report(ErrorAve::NotSupported, "HeadlessWindow does not create a VkSurfaceKHR");
            return VK_NULL_HANDLE;
        }

        void resize(u32 w, u32 h) {
            m_extent = { w, h };
            notify_resize(w, h);
        }

    private:
        WindowExtent m_extent {};
        bool m_closed { false };
    };

} // namespace ave0

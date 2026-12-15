#pragma once

#include <ave0/context.h>
#include <ave0/error.h>
#include <ave0/window/event.h>
#include <ave0/window/input.h>

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ave0 {

    /// 默认帧缓冲 Resize 防抖延迟（毫秒；登记于 REGISTRY.md）
    inline constexpr u32 ave0_default_resize_debounce_ms = 80;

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
        u32 resize_debounce_ms { ave0_default_resize_debounce_ms };
        void* native_handle { nullptr }; ///< Android 传入 ANativeWindow*；桌面 GLFW 传 nullptr
    };

    /// 跨平台窗口抽象基类（Desktop GLFW / Android ANativeWindow / Headless 共用同一契约与类型安全事件系统）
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
        virtual void reapply_cursor_mode() noexcept { set_cursor_mode(m_cursor_mode); }

        [[nodiscard]] virtual void* native_handle() const noexcept { return nullptr; }

        inline void bind_input(Input* input) noexcept { m_input = input; }
        inline void bind_input(Input& input) noexcept { m_input = &input; }
        [[nodiscard]] inline Input* bound_input() const noexcept { return m_input; }

        inline void set_resize_debounce_ms(u32 ms) noexcept { m_resize_debounce_ms = ms; }

        // ==================== 类型安全事件监听系统 ====================

        template<WindowEvent EventT, class Fn>
        ListenerId on(Fn&& cb) {
            const ListenerId id = ++m_next_listener_id;
            const auto idx = static_cast<usize>(EventT::type);
            m_listeners[idx].push_back(ListenerEntry {
                .id = id,
                .fn = [f = std::forward<Fn>(cb)](void* ev_ptr) {
                    f(*static_cast<EventT*>(ev_ptr));
                }
            });
            return id;
        }

        inline bool delete_listener(ListenerId id) noexcept {
            for (auto& bucket : m_listeners) {
                const auto it = std::find_if(bucket.begin(), bucket.end(),
                    [id](const ListenerEntry& e) { return e.id == id; });
                if (it != bucket.end()) {
                    bucket.erase(it);
                    return true;
                }
            }
            return false;
        }

        template<WindowEvent EventT>
        [[nodiscard]] inline bool has_listener() const noexcept {
            return !m_listeners[static_cast<usize>(EventT::type)].empty();
        }

        template<WindowEvent EventT>
        [[nodiscard]] inline usize listener_count() const noexcept {
            return m_listeners[static_cast<usize>(EventT::type)].size();
        }

        template<WindowEvent EventT>
        inline void dispatch_event(EventT& ev) {
            const auto& bucket = m_listeners[static_cast<usize>(EventT::type)];
            // 拷贝快照避免回调中增删监听器导致迭代器失效
            if (bucket.empty()) return;
            const auto snapshot = bucket;
            for (const auto& entry : snapshot) {
                if (entry.fn) entry.fn(&ev);
                if (ev.handled) break;
            }
        }

        /// 冲刷防抖事件（如 AfterWindowFramebufferResizeEvent），在每帧主循环中调用
        inline void process_events() {
            if (!m_pending_fb_resize) return;
            const auto now = std::chrono::steady_clock::now();
            const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - m_last_fb_resize_time
            ).count();
            if (elapsed_ms >= static_cast<i64>(m_resize_debounce_ms)) {
                const WindowExtent ext = *m_pending_fb_resize;
                m_pending_fb_resize.reset();
                AfterWindowFramebufferResizeEvent ev { .width = ext.width, .height = ext.height };
                dispatch_event(ev);
            }
        }

        /// 兼容旧版单回调注册（同时转发 WindowFramebufferResizeEvent）
        inline ListenerId on_resize(ResizeCallback cb) {
            return on<WindowFramebufferResizeEvent>([f = std::move(cb)](const WindowFramebufferResizeEvent& ev) {
                if (f) f(ev.width, ev.height);
            });
        }

    protected:
        struct ListenerEntry {
            ListenerId id { 0 };
            std::function<void(void*)> fn {};
        };

        inline void notify_resize(u32 w, u32 h) {
            WindowFramebufferResizeEvent ev { .width = w, .height = h };
            dispatch_event(ev);
            m_pending_fb_resize = WindowExtent { w, h };
            m_last_fb_resize_time = std::chrono::steady_clock::now();
        }

        WindowBackend m_backend { WindowBackend::Headless };
        CursorMode m_cursor_mode { CursorMode::Normal };
        Input* m_input { nullptr };
        u32 m_resize_debounce_ms { ave0_default_resize_debounce_ms };
        ListenerId m_next_listener_id { 0 };
        std::array<std::vector<ListenerEntry>, ave0_event_type_count> m_listeners {};
        std::optional<WindowExtent> m_pending_fb_resize {};
        std::chrono::steady_clock::time_point m_last_fb_resize_time {};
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

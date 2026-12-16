#pragma once

#include <age0/context.h>
#include <age0/error.h>
#include <age0/event.h>
#include <age0/input.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace age0 {

    namespace internal {
        struct RenderSurfaceState;
    }

    /// 默认帧缓冲 Resize 防抖延迟（毫秒；登记于 REGISTRY.md）
    inline constexpr u32 age0_default_resize_debounce_ms = 80;
    /// 默认最大同时在飞帧数（登记于 REGISTRY.md）
    inline constexpr u32 age0_default_frames_in_flight = 2;

    /// 窗口样式
    enum class WindowStyle : u8 {
        Default    = 0,
        Borderless = 1,
        Resizable  = 2,
        Fullscreen = 3
    };

    /// 光标模式
    enum class CursorMode : u8 {
        Normal   = 0,
        Hidden   = 1,
        Disabled = 2
    };

    /// 垂直同步 / 呈现模式（不暴露 Vulkan PresentMode）
    enum class PresentMode : u8 {
        VSync     = 0, ///< 垂直同步（低功耗、无撕裂）
        Mailbox   = 1, ///< 三缓冲低延迟无撕裂（若硬件不支持自动回退至 VSync）
        Immediate = 2  ///< 无锁帧率（若硬件不支持自动回退至 VSync）
    };

    /// 跨平台自适应 RenderSurface 创建规格（桌面端自动创建窗口，Android 自动绑定 ANativeWindow*，无头模式自动虚拟化）
    struct RenderSurfaceCreateInfo {
        std::string title { "AGE0 Window" };
        u32 width { 1280 };
        u32 height { 720 };
        WindowStyle style { WindowStyle::Resizable };
        CursorMode cursor_mode { CursorMode::Normal };
        PresentMode present_mode { PresentMode::VSync };
        bool enable_depth { false };
        bool headless { false }; ///< 显式强制无头虚拟表面（Context 为 headless 时也会自动启用）
        u32 resize_debounce_ms { age0_default_resize_debounce_ms };
        void* native_window { nullptr }; ///< Android 可选显式传入 ANativeWindow*（为空时自动回退至 Context 或全局约定）
    };

    /// 窗口 + 呈现表面 + 交换链 + 事件与输入总成（类 SFML Window/Surface 抽象）
    class RenderSurface {
    public:
        RenderSurface() noexcept = default;
        ~RenderSurface();

        RenderSurface(const RenderSurface&) = delete;
        RenderSurface& operator=(const RenderSurface&) = delete;

        RenderSurface(RenderSurface&& other) noexcept;
        RenderSurface& operator=(RenderSurface&& other) noexcept;

        /// 依赖 Context 创建跨平台自适应 RenderSurface
        bool create(
            Context& ctx,
            const RenderSurfaceCreateInfo& info = {},
            Reporter rep = Reporter::silent()
        );

        void destroy() noexcept;

        [[nodiscard]] bool valid() const noexcept;
        [[nodiscard]] explicit operator bool() const noexcept { return valid(); }

        /// 窗口是否仍处于打开状态（未收到关闭请求）
        [[nodiscard]] bool is_open() const noexcept;

        /// 请求关闭窗口（下一轮 is_open() 返回 false）
        void close() noexcept;

        /// 查询是否为无头虚拟表面
        [[nodiscard]] bool is_headless() const noexcept;

        /// 逻辑窗口尺寸与实际帧缓冲像素尺寸
        [[nodiscard]] Extent2D size() const noexcept;
        [[nodiscard]] Extent2D framebuffer_size() const noexcept;

        /// 动态修改窗口标题（桌面端生效）
        void set_title(std::string_view title);

        /// 设置/查询光标模式
        void set_cursor_mode(CursorMode mode) noexcept;
        [[nodiscard]] CursorMode cursor_mode() const noexcept;

        /// 设置呈现模式（触发交换链按需重建）
        void set_present_mode(PresentMode mode) noexcept;
        [[nodiscard]] PresentMode present_mode() const noexcept;

        /// Android 生命周期切换（APP_CMD_INIT_WINDOW / APP_CMD_TERM_WINDOW）时重新绑定或解绑原生窗口
        bool rebind_native_window(void* native_window, Reporter rep = Reporter::silent());

        /// Android 输入约定：在 android_app::onInputEvent 中转发原生 AInputEvent*（自动解码多点触控为 EventTouch；桌面端返回 false）
        bool handle_android_input_event(const void* a_input_event);

        // ==================== 事件系统与输入状态 ====================

        /// 推进一帧平台事件轮询（自动重置 Input 边沿、更新 Input、触发 on<E> 监听器并入队未拦截事件）
        void poll_events();

        /// SFML 风格逐个弹出事件队列中的事件
        [[nodiscard]] std::optional<Event> poll_event();

        /// 清空当前尚未消费的事件队列
        void clear_events() noexcept;

        /// 注入一个合成事件（用于自动化测试、脚本或自定义平台桥接）
        void push_event(Event ev);

        /// 注册类型安全事件监听器（按注册顺序调用，回调中置 ev.handled = true 可拦截后续监听与入队；
        /// 对于 EventFramebufferResizing，回调可直接返回 bool：返回 true 允许 resize，返回 false 拒绝本次 resize）
        template<SurfaceEvent E, class Fn>
        ListenerId on(Fn&& cb) {
            return add_listener_raw(E::type, [f = std::forward<Fn>(cb)](void* ev_ptr) {
                auto& ev = *static_cast<E*>(ev_ptr);
                if constexpr (std::is_same_v<E, EventFramebufferResizing> &&
                              std::is_convertible_v<std::invoke_result_t<Fn&, E&>, bool>) {
                    if (!static_cast<bool>(f(ev))) {
                        ev.allow_resize = false;
                    }
                } else {
                    f(ev);
                }
            });
        }

        /// 按句柄注销监听器
        bool off(ListenerId id) noexcept;

        /// 访问该表面绑定的帧边沿输入状态机
        [[nodiscard]] Input& input() noexcept;
        [[nodiscard]] const Input& input() const noexcept;

        /// 内部状态访问（仅供 RenderTarget 等 age0 内部组件使用）
        [[nodiscard]] const std::shared_ptr<internal::RenderSurfaceState>& internal_state() const noexcept {
            return m_state;
        }

    private:
        ListenerId add_listener_raw(EventType type, std::function<void(void*)> fn);

        std::shared_ptr<internal::RenderSurfaceState> m_state {};
    };

} // namespace age0

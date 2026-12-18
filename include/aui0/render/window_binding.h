#pragma once

#include <aui0/ui/context.h>
#include <aui0/ui/input.h>
#include <ave0/window/event.h>
#include <ave0/window/event_dispatcher.h>
#include <ave0/window/input.h>
#include <ave0/window/window_base.h>

#include <functional>
#include <memory>
#include <utility>

namespace aui0::render {

    /// `WindowBinding` 绑定选项（跨平台，统一适配 `ave0::WindowBase`：GLFW / Android / Headless）。
    struct WindowBindingOptions {
        bool mark_handled { true };      ///< UI 消费或拦截事件时将 `ev.handled = true`，阻断 `WindowBase` 上同级后续监听器
        bool input_enabled { true };     ///< 是否将事件分发给 `aui0::ui::Context`
        bool passthrough { true };       ///< 未被 UI 消费的事件是否继续下发给 `on<EventT>` 与 `bind_input`（模态遮罩时可设为 false）
        bool dispatch_pointer { true };  ///< 转发 `MouseMoveEvent` 与左键 `MouseButtonEvent`
        bool dispatch_scroll { true };   ///< 转发 `MouseScrollEvent`
        bool dispatch_keyboard { true }; ///< 转发 `KeyEvent`（按下/重复）与 `CharEvent`
        bool clear_on_blur { true };     ///< 窗口失焦时自动 `clear_capture()` + `clear_hover()` 并清空下游 `ave0::Input`
        ave0::WindowExtent initial_window_size {}; ///< 首个 `WindowResizeEvent` 前的逻辑窗口尺寸（用于 HiDPI 坐标换算；空则回退 `framebuffer_size()`）
        std::function<void()> on_consumed {};      ///< 可选：UI 消费任意输入事件后的回调
        std::function<void(layout::Point)> on_pointer_move {}; ///< 可选：指针移动转发给 UI 后的附加回调（帧缓冲像素坐标）
        std::function<void(ave0::WindowExtent)> on_resize_end {}; ///< 可选：订阅防抖后的 `AfterWindowFramebufferResizeEvent`（需宿主调用 `window.process_events()`）
    };

    /// **跨平台输入总闸 / 事件路由器**（RAII，复用 `ave0::EventDispatcher`，保持 `aui0` 核心纯 `alib0`）。
    /// 统一接管 `ave0::WindowBase`（GLFW / Android / Headless）的全部窗口与输入事件：
    /// 1. 优先分发给 `aui0::ui::Context`；
    /// 2. 未被 UI 消费且 `passthrough == true` 时，转发给内部 `ave0::EventDispatcher`（`on<EventT>`）与下游 `ave0::Input`。
    /// @note 仅借用 `window`、`ui` 与下游 `Input` 引用；请确保 `WindowBinding` 在它们之前析构（或提前调用 `unbind()`）。
    class WindowBinding {
    public:
        WindowBinding() noexcept;
        ~WindowBinding() noexcept;

        WindowBinding(WindowBinding&& other) noexcept;
        WindowBinding& operator=(WindowBinding&& other) noexcept;

        WindowBinding(const WindowBinding&) = delete;
        WindowBinding& operator=(const WindowBinding&) = delete;

        /// 绑定窗口与 UI 上下文（若此前已绑定则先解绑旧窗口；已注册的下游 `on<EventT>` / `bind_input` 保持不变）。
        void bind(ave0::WindowBase& window, ui::Context& ui, WindowBindingOptions opts = {});

        /// 仅解绑窗口并清理进行中的捕获/悬停与下游 `ave0::Input` 按键状态（保留已注册的下游 `on<EventT>` 监听器）。
        void detach_window() noexcept;

        /// 解绑窗口并清空全部下游监听器与 `ave0::Input` 绑定（幂等）。
        void unbind() noexcept;

        /// 清空所有通过 `on<EventT>` 注册的下游监听器（不影响窗口绑定）。
        void clear_listeners() noexcept;

        /// 订阅未被 UI 消费的下游事件（支持在 `bind()` 之前调用，与窗口注册顺序无关）。
        template<ave0::WindowEvent EventT, class Fn>
        inline ave0::ListenerId on(Fn&& cb) {
            return ensure_dispatcher().on<EventT>(std::forward<Fn>(cb));
        }

        /// 注销通过 `on<EventT>` 注册的下游监听器。
        inline bool off(ave0::ListenerId id) noexcept {
            auto* d = dispatcher_ptr();
            return d != nullptr && d->delete_listener(id);
        }

        /// 绑定下游 `ave0::Input` 状态机：仅接收未被 UI 消费（且 `passthrough == true`）的键鼠/滚轮输入。
        void bind_input(ave0::Input* input);
        inline void bind_input(ave0::Input& input) { bind_input(&input); }

        void set_input_enabled(bool enabled);
        void set_passthrough(bool enabled);

        [[nodiscard]] bool bound() const noexcept;
        [[nodiscard]] inline explicit operator bool() const noexcept { return bound(); }
        [[nodiscard]] bool input_enabled() const noexcept;
        [[nodiscard]] bool passthrough() const noexcept;
        [[nodiscard]] layout::Point pointer_px() const noexcept;
        [[nodiscard]] ave0::WindowExtent window_size() const noexcept;

    private:
        struct State;
        ave0::EventDispatcher& ensure_dispatcher();
        ave0::EventDispatcher* dispatcher_ptr() noexcept;

        std::shared_ptr<State> m_state {};
    };

} // namespace aui0::render

#pragma once

#include <aui0/ui/context.h>
#include <aui0/ui/input.h>
#include <ave0/window/event.h>
#include <ave0/window/window_base.h>

#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <utility>

namespace aui0::render {

    /// `WindowBinding` 绑定选项（跨平台，统一适配 `ave0::WindowBase`：GLFW / Android / Headless）。
    struct WindowBindingOptions {
        bool mark_handled { true };      ///< UI 返回 `EventResult::Consume` 时将 `ev.handled = true`，阻断后续下层监听器（如 3D 场景）
        bool dispatch_pointer { true };  ///< 转发 `MouseMoveEvent` 与左键 `MouseButtonEvent`
        bool dispatch_scroll { true };   ///< 转发 `MouseScrollEvent`
        bool dispatch_keyboard { true }; ///< 转发 `KeyEvent`（按下/重复）与 `CharEvent`
        bool clear_on_blur { true };     ///< 窗口失焦时自动 `clear_capture()` + `clear_hover()`
        ave0::WindowExtent initial_window_size {}; ///< 首个 `WindowResizeEvent` 前的逻辑窗口尺寸（用于 HiDPI 坐标换算；空则回退 `framebuffer_size()`）
        std::function<void()> on_consumed {};      ///< 可选：UI 消费任意输入事件后的回调
        std::function<void(layout::Point)> on_pointer_move {}; ///< 可选：指针移动转发给 UI 后的附加回调（帧缓冲像素坐标）
        std::function<void(ave0::WindowExtent)> on_resize_end {}; ///< 可选：订阅防抖后的 `AfterWindowFramebufferResizeEvent`（需宿主调用 `window.process_events()`）
    };

    /// 将 `ave0::WindowBase` 的跨平台事件自动桥接到 `aui0::ui::Context` 的 RAII 绑定器。
    /// 放在 `aui0_render` 层以保持 `aui0` 核心纯 `alib0`（零窗口/图形/平台依赖）。
    /// @note 仅借用 `window` 与 `ui` 引用；请确保 `WindowBinding` 在二者之前析构（或提前调用 `unbind()`）。
    class WindowBinding {
    public:
        WindowBinding() noexcept = default;
        ~WindowBinding() noexcept { unbind(); }

        WindowBinding(WindowBinding&& other) noexcept = default;
        WindowBinding& operator=(WindowBinding&& other) noexcept {
            if (this != &other) {
                unbind();
                m_state = std::move(other.m_state);
            }
            return *this;
        }

        WindowBinding(const WindowBinding&) = delete;
        WindowBinding& operator=(const WindowBinding&) = delete;

        /// 绑定窗口与 UI 上下文（若此前已绑定则先解绑）。
        /// 若希望 UI 优先拦截事件，请在注册业务/游戏层监听器之前调用。
        inline void bind(ave0::WindowBase& window, ui::Context& ui, WindowBindingOptions opts = {}) {
            unbind();
            auto s = std::make_shared<State>();
            s->window = &window;
            s->ui = &ui;
            s->opts = std::move(opts);
            s->window_size = s->opts.initial_window_size.empty()
                ? window.framebuffer_size()
                : s->opts.initial_window_size;

            auto add = [&](ave0::ListenerId id) {
                if (s->count < s->listeners.size()) s->listeners[s->count++] = id;
            };
            auto finish = [](State& st, auto& ev, ui::EventResult res) {
                if (res == ui::EventResult::Consume) {
                    if (st.opts.mark_handled) ev.handled = true;
                    if (st.opts.on_consumed) st.opts.on_consumed();
                }
            };

            add(window.on<ave0::WindowResizeEvent>([s](const ave0::WindowResizeEvent& ev) {
                s->window_size = {ev.width, ev.height};
            }));

            if (s->opts.dispatch_pointer) {
                add(window.on<ave0::MouseMoveEvent>([s](ave0::MouseMoveEvent& ev) {
                    const auto p = s->to_pixels(ev.x, ev.y);
                    s->pointer_px = p;
                    const auto hovered = s->ui->dispatch_pointer_move(p);
                    if (s->opts.on_pointer_move) s->opts.on_pointer_move(p);
                    if (hovered.is_valid() && s->opts.mark_handled && s->ui->captured().is_valid()) ev.handled = true;
                }));
                add(window.on<ave0::MouseButtonEvent>([s, finish](ave0::MouseButtonEvent& ev) {
                    if (ev.button != ave0::MouseButton::Left) return;
                    const auto res = ev.pressed
                        ? s->ui->dispatch_pointer_down(s->pointer_px)
                        : s->ui->dispatch_pointer_up(s->pointer_px);
                    finish(*s, ev, res);
                }));
            }

            if (s->opts.dispatch_scroll) {
                add(window.on<ave0::MouseScrollEvent>([s, finish](ave0::MouseScrollEvent& ev) {
                    const auto res = s->ui->dispatch_scroll(
                        s->pointer_px, static_cast<float>(ev.dx), static_cast<float>(ev.dy));
                    finish(*s, ev, res);
                }));
            }

            if (s->opts.dispatch_keyboard) {
                add(window.on<ave0::KeyEvent>([s, finish](ave0::KeyEvent& ev) {
                    if (!ev.pressed && !ev.repeat) return;
                    // Key / Modifiers 低 4 位均与 ave0::KeyCode / KeyModifier 对齐。
                    const auto mods = static_cast<ui::Modifiers>(static_cast<unsigned>(ev.mods) & 0xfu);
                    const auto res = s->ui->dispatch_key(static_cast<ui::Key>(ev.key), mods);
                    finish(*s, ev, res);
                }));
                add(window.on<ave0::CharEvent>([s, finish](ave0::CharEvent& ev) {
                    const auto res = s->ui->dispatch_char(ev.codepoint);
                    finish(*s, ev, res);
                }));
            }

            if (s->opts.clear_on_blur) {
                add(window.on<ave0::WindowFocusEvent>([s](const ave0::WindowFocusEvent& ev) {
                    if (!ev.focused) {
                        s->ui->clear_capture();
                        s->ui->clear_hover();
                    }
                }));
            }

            if (s->opts.on_resize_end) {
                add(window.on<ave0::AfterWindowFramebufferResizeEvent>([s](const ave0::AfterWindowFramebufferResizeEvent& ev) {
                    if (s->opts.on_resize_end) s->opts.on_resize_end({ev.width, ev.height});
                }));
            }

            m_state = std::move(s);
        }

        /// 立即注销所有已挂载的窗口事件监听器（幂等）。
        inline void unbind() noexcept {
            if (!m_state) return;
            if (m_state->window) {
                for (std::size_t i = 0; i < m_state->count; ++i) {
                    (void)m_state->window->delete_listener(m_state->listeners[i]);
                }
            }
            m_state->window = nullptr;
            m_state->ui = nullptr;
            m_state->count = 0;
            m_state.reset();
        }

        [[nodiscard]] inline bool bound() const noexcept { return m_state != nullptr && m_state->window != nullptr; }
        [[nodiscard]] inline explicit operator bool() const noexcept { return bound(); }
        [[nodiscard]] inline layout::Point pointer_px() const noexcept { return m_state ? m_state->pointer_px : layout::Point{}; }
        [[nodiscard]] inline ave0::WindowExtent window_size() const noexcept { return m_state ? m_state->window_size : ave0::WindowExtent{}; }

    private:
        struct State {
            ave0::WindowBase* window { nullptr };
            ui::Context* ui { nullptr };
            WindowBindingOptions opts {};
            ave0::WindowExtent window_size {};
            layout::Point pointer_px {};
            std::array<ave0::ListenerId, 8> listeners {};
            std::size_t count { 0 };

            [[nodiscard]] inline layout::Point to_pixels(double x, double y) const noexcept {
                const auto fb = window ? window->framebuffer_size() : ave0::WindowExtent{};
                if (window_size.empty() || fb.empty()) return {static_cast<float>(x), static_cast<float>(y)};
                return {
                    static_cast<float>(x * fb.width / window_size.width),
                    static_cast<float>(y * fb.height / window_size.height),
                };
            }
        };

        std::shared_ptr<State> m_state {};
    };

} // namespace aui0::render

#pragma once

#include <aui0/ui/context.h>
#include <aui0/ui/input.h>
#include <ave0/window/event.h>
#include <ave0/window/input.h>
#include <ave0/window/window_base.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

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

    /// **跨平台输入总闸 / 事件路由器**（RAII，位于 `aui0_render` 层，保持 `aui0` 核心纯 `alib0`）。
    /// 统一接管 `ave0::WindowBase`（GLFW / Android / Headless）的原始事件：
    /// 1. 优先分发给 `aui0::ui::Context`；
    /// 2. 仅当未被 UI 消费且 `passthrough == true` 时，才分发给自身维护的下游监听器（`on<EventT>`）
    ///    与下游状态机（`bind_input(ave0::Input&)`），确保下层业务/游戏层完全透明且不依赖窗口注册顺序。
    /// @note 仅借用 `window`、`ui` 与下游 `Input` 引用；请确保 `WindowBinding` 在它们之前析构（或提前调用 `unbind()`）。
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

        /// 绑定窗口与 UI 上下文（若此前已绑定则先解绑；已通过 `on<EventT>` / `bind_input` 注册的下游渠道会保留）。
        inline void bind(ave0::WindowBase& window, ui::Context& ui, WindowBindingOptions opts = {}) {
            detach_window();
            auto s = ensure_state();
            s->window = &window;
            s->ui = &ui;
            s->opts = std::move(opts);
            s->window_size = s->opts.initial_window_size.empty()
                ? window.framebuffer_size()
                : s->opts.initial_window_size;

            auto add = [&](ave0::ListenerId id) {
                if (s->count < s->listeners.size()) s->listeners[s->count++] = id;
            };

            add(window.on<ave0::WindowResizeEvent>([s](ave0::WindowResizeEvent& ev) {
                s->window_size = {ev.width, ev.height};
                s->forward(ev);
            }));

            add(window.on<ave0::AfterWindowFramebufferResizeEvent>([s](ave0::AfterWindowFramebufferResizeEvent& ev) {
                if (s->opts.on_resize_end) s->opts.on_resize_end({ev.width, ev.height});
                s->forward(ev);
            }));

            add(window.on<ave0::MouseMoveEvent>([s](ave0::MouseMoveEvent& ev) {
                const auto p = s->to_pixels(ev.x, ev.y);
                s->pointer_px = p;
                bool consumed = false;
                if (s->opts.input_enabled && s->opts.dispatch_pointer) {
                    const auto hovered = s->ui->dispatch_pointer_move(p);
                    if (s->opts.on_pointer_move) s->opts.on_pointer_move(p);
                    consumed = hovered.is_valid() && s->ui->captured().is_valid();
                }
                s->finish_event(ev, consumed, false);
            }));

            add(window.on<ave0::MouseButtonEvent>([s](ave0::MouseButtonEvent& ev) {
                bool consumed = false;
                if (s->opts.input_enabled && s->opts.dispatch_pointer && ev.button == ave0::MouseButton::Left) {
                    const auto res = ev.pressed
                        ? s->ui->dispatch_pointer_down(s->pointer_px)
                        : s->ui->dispatch_pointer_up(s->pointer_px);
                    consumed = res == ui::EventResult::Consume;
                }
                s->finish_event(ev, consumed, !ev.pressed);
            }));

            add(window.on<ave0::MouseScrollEvent>([s](ave0::MouseScrollEvent& ev) {
                bool consumed = false;
                if (s->opts.input_enabled && s->opts.dispatch_scroll) {
                    consumed = s->ui->dispatch_scroll(
                        s->pointer_px, static_cast<float>(ev.dx), static_cast<float>(ev.dy)) == ui::EventResult::Consume;
                }
                s->finish_event(ev, consumed, false);
            }));

            add(window.on<ave0::KeyEvent>([s](ave0::KeyEvent& ev) {
                bool consumed = false;
                if (s->opts.input_enabled && s->opts.dispatch_keyboard && (ev.pressed || ev.repeat)) {
                    // Key / Modifiers 低 4 位均与 ave0::KeyCode / KeyModifier 对齐。
                    const auto mods = static_cast<ui::Modifiers>(static_cast<unsigned>(ev.mods) & 0xfu);
                    consumed = s->ui->dispatch_key(static_cast<ui::Key>(ev.key), mods) == ui::EventResult::Consume;
                }
                s->finish_event(ev, consumed, !ev.pressed);
            }));

            add(window.on<ave0::CharEvent>([s](ave0::CharEvent& ev) {
                bool consumed = false;
                if (s->opts.input_enabled && s->opts.dispatch_keyboard) {
                    consumed = s->ui->dispatch_char(ev.codepoint) == ui::EventResult::Consume;
                }
                s->finish_event(ev, consumed, false);
            }));

            add(window.on<ave0::WindowFocusEvent>([s](ave0::WindowFocusEvent& ev) {
                if (!ev.focused && s->opts.clear_on_blur) {
                    if (s->ui) {
                        s->ui->clear_capture();
                        s->ui->clear_hover();
                    }
                    if (s->downstream_input) s->downstream_input->clear_all();
                }
                s->forward(ev);
            }));
        }

        /// 立即注销窗口监听并释放全部状态（幂等）。
        inline void unbind() noexcept {
            detach_window();
            m_state.reset();
        }

        /// 订阅未被 UI 消费的下游事件（支持在 `bind()` 之前调用，与窗口监听器顺序无关）。
        template<ave0::WindowEvent EventT, class Fn>
        inline ave0::ListenerId on(Fn&& cb) {
            auto s = ensure_state();
            const ave0::ListenerId id = ++s->next_id;
            const auto idx = static_cast<std::size_t>(EventT::type);
            s->downstream[idx].push_back(DownstreamEntry {
                .id = id,
                .fn = [f = std::forward<Fn>(cb)](void* ev_ptr) {
                    f(*static_cast<EventT*>(ev_ptr));
                },
            });
            return id;
        }

        /// 注销通过 `on<EventT>` 注册的下游监听器。
        inline bool off(ave0::ListenerId id) noexcept {
            if (!m_state || id == 0) return false;
            for (auto& bucket : m_state->downstream) {
                const auto it = std::find_if(bucket.begin(), bucket.end(),
                    [id](const DownstreamEntry& e) { return e.id == id; });
                if (it != bucket.end()) {
                    bucket.erase(it);
                    return true;
                }
            }
            return false;
        }

        /// 绑定下游 `ave0::Input` 状态机：仅接收未被 UI 消费（且 `passthrough == true`）的键鼠/滚轮输入。
        /// 传 `nullptr` 解绑。
        inline void bind_input(ave0::Input* input) {
            ensure_state()->downstream_input = input;
        }
        inline void bind_input(ave0::Input& input) { bind_input(&input); }

        /// 开关 UI 自身是否接收输入。
        inline void set_input_enabled(bool enabled) {
            auto s = ensure_state();
            s->opts.input_enabled = enabled;
            if (!enabled && s->ui) {
                s->ui->clear_capture();
                s->ui->clear_hover();
            }
        }

        /// 开关未消费事件是否继续透传给下游（关闭时如模态弹窗，自动清空下游 `ave0::Input` 防止按键卡死）。
        inline void set_passthrough(bool enabled) {
            auto s = ensure_state();
            s->opts.passthrough = enabled;
            if (!enabled && s->downstream_input) s->downstream_input->clear_all();
        }

        [[nodiscard]] inline bool bound() const noexcept { return m_state != nullptr && m_state->window != nullptr; }
        [[nodiscard]] inline explicit operator bool() const noexcept { return bound(); }
        [[nodiscard]] inline bool input_enabled() const noexcept { return m_state ? m_state->opts.input_enabled : true; }
        [[nodiscard]] inline bool passthrough() const noexcept { return m_state ? m_state->opts.passthrough : true; }
        [[nodiscard]] inline layout::Point pointer_px() const noexcept { return m_state ? m_state->pointer_px : layout::Point{}; }
        [[nodiscard]] inline ave0::WindowExtent window_size() const noexcept { return m_state ? m_state->window_size : ave0::WindowExtent{}; }

    private:
        struct DownstreamEntry {
            ave0::ListenerId id { 0 };
            std::function<void(void*)> fn {};
        };

        struct State {
            ave0::WindowBase* window { nullptr };
            ui::Context* ui { nullptr };
            ave0::Input* downstream_input { nullptr };
            WindowBindingOptions opts {};
            ave0::WindowExtent window_size {};
            layout::Point pointer_px {};
            std::array<ave0::ListenerId, 8> listeners {};
            std::size_t count { 0 };
            ave0::ListenerId next_id { 0 };
            std::array<std::vector<DownstreamEntry>, ave0::ave0_event_type_count> downstream {};

            [[nodiscard]] inline layout::Point to_pixels(double x, double y) const noexcept {
                const auto fb = window ? window->framebuffer_size() : ave0::WindowExtent{};
                if (window_size.empty() || fb.empty()) return {static_cast<float>(x), static_cast<float>(y)};
                return {
                    static_cast<float>(x * fb.width / window_size.width),
                    static_cast<float>(y * fb.height / window_size.height),
                };
            }

            template<ave0::WindowEvent EventT>
            inline void forward(EventT& ev) const {
                const auto& bucket = downstream[static_cast<std::size_t>(EventT::type)];
                if (bucket.empty()) return;
                const auto snapshot = bucket;
                for (const auto& entry : snapshot) {
                    if (entry.fn) entry.fn(&ev);
                    if (ev.handled) break;
                }
            }

            template<ave0::WindowEvent EventT>
            inline void finish_event(EventT& ev, bool consumed, bool is_release) const {
                if (consumed) {
                    if (opts.on_consumed) opts.on_consumed();
                }
                if (consumed || !opts.passthrough) {
                    if (opts.mark_handled) ev.handled = true;
                    // 释放事件仍通知下游 Input 状态机，防止按下在游戏内、抬起在 UI 上导致按键卡死。
                    if (is_release && downstream_input) {
                        if constexpr (requires { downstream_input->on_event(ev); }) {
                            downstream_input->on_event(ev);
                        }
                    }
                    return;
                }
                if (downstream_input) {
                    if constexpr (requires { downstream_input->on_event(ev); }) {
                        downstream_input->on_event(ev);
                    }
                }
                forward(ev);
            }
        };

        inline std::shared_ptr<State> ensure_state() {
            if (!m_state) m_state = std::make_shared<State>();
            return m_state;
        }

        inline void detach_window() noexcept {
            if (!m_state || !m_state->window) return;
            for (std::size_t i = 0; i < m_state->count; ++i) {
                (void)m_state->window->delete_listener(m_state->listeners[i]);
            }
            m_state->window = nullptr;
            m_state->ui = nullptr;
            m_state->count = 0;
        }

        std::shared_ptr<State> m_state {};
    };

} // namespace aui0::render

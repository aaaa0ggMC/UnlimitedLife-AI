#include <aui0/render/window_binding.h>

#include <array>
#include <type_traits>

namespace aui0::render {

struct WindowBinding::State {
    ave0::WindowBase* window { nullptr };
    ui::Context* ui { nullptr };
    ave0::Input* downstream_input { nullptr };
    WindowBindingOptions opts {};
    ave0::WindowExtent window_size {};
    layout::Point pointer_px {};
    std::array<ave0::ListenerId, ave0::ave0_event_type_count> listeners {};
    std::size_t count { 0 };
    ave0::EventDispatcher dispatcher {};
    std::array<bool, ave0::ave0_max_key_code + 1> swallowed_keys {};
    std::array<bool, ave0::ave0_max_mouse_buttons> swallowed_buttons {};

    [[nodiscard]] layout::Point to_pixels(double x, double y) const noexcept {
        const auto fb = window ? window->framebuffer_size() : ave0::WindowExtent{};
        if (window_size.empty() || fb.empty()) return {static_cast<float>(x), static_cast<float>(y)};
        return {
            static_cast<float>(x * fb.width / window_size.width),
            static_cast<float>(y * fb.height / window_size.height),
        };
    }

    template<ave0::WindowEvent EventT>
    void finish_event(EventT& ev, bool consumed, bool is_release) {
        consumed |= opts.input_enabled && ui && ui->modal_active();
        auto pair = [&](auto& held, auto code, bool repeat) {
            const auto i = static_cast<std::size_t>(code);
            if (i >= held.size()) return;
            if (is_release) consumed |= std::exchange(held[i], false);
            else if (repeat) consumed |= held[i];
            else held[i] = consumed || !opts.passthrough;
        };
        if constexpr (std::is_same_v<EventT, ave0::KeyEvent>)
            pair(swallowed_keys, ev.key == ave0::KeyCode::Unknown ? ave0::ave0_max_key_code : static_cast<std::size_t>(ev.key), ev.repeat);
        if constexpr (std::is_same_v<EventT, ave0::MouseButtonEvent>) pair(swallowed_buttons, ev.button, false);
        if (consumed && opts.on_consumed) opts.on_consumed();
        if (consumed || !opts.passthrough) {
            if (opts.mark_handled) ev.handled = true;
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
        dispatcher.dispatch(ev);
    }
};

WindowBinding::WindowBinding() noexcept = default;
WindowBinding::~WindowBinding() noexcept { unbind(); }
WindowBinding::WindowBinding(WindowBinding&& other) noexcept = default;

WindowBinding& WindowBinding::operator=(WindowBinding&& other) noexcept {
    if (this != &other) {
        unbind();
        m_state = std::move(other.m_state);
    }
    return *this;
}

ave0::EventDispatcher& WindowBinding::ensure_dispatcher() {
    if (!m_state) m_state = std::make_shared<State>();
    return m_state->dispatcher;
}

ave0::EventDispatcher* WindowBinding::dispatcher_ptr() noexcept {
    return m_state ? &m_state->dispatcher : nullptr;
}

void WindowBinding::bind(ave0::WindowBase& window, ui::Context& ui, WindowBindingOptions opts) {
    detach_window();
    if (!m_state) m_state = std::make_shared<State>();
    auto s = m_state;
    s->window = &window;
    s->ui = &ui;
    s->opts = std::move(opts);
    s->window_size = s->opts.initial_window_size.empty()
        ? window.window_size()
        : s->opts.initial_window_size;

    auto add = [&](ave0::ListenerId id) {
        if (s->count < s->listeners.size()) s->listeners[s->count++] = id;
    };

    add(window.on<ave0::WindowResizeEvent>([s](ave0::WindowResizeEvent& ev) {
        s->window_size = {ev.width, ev.height};
        s->dispatcher.dispatch(ev);
    }));
    add(window.on<ave0::WindowFramebufferResizeEvent>([s](ave0::WindowFramebufferResizeEvent& ev) {
        s->dispatcher.dispatch(ev);
    }));
    add(window.on<ave0::AfterWindowFramebufferResizeEvent>([s](ave0::AfterWindowFramebufferResizeEvent& ev) {
        if (s->opts.on_resize_end) s->opts.on_resize_end({ev.width, ev.height});
        s->dispatcher.dispatch(ev);
    }));
    add(window.on<ave0::WindowCloseEvent>([s](ave0::WindowCloseEvent& ev) {
        s->dispatcher.dispatch(ev);
    }));
    add(window.on<ave0::MouseMoveEvent>([s](ave0::MouseMoveEvent& ev) {
        const auto p = s->to_pixels(ev.x, ev.y);
        s->pointer_px = p;
        bool consumed = false;
        if (s->opts.input_enabled && s->opts.dispatch_pointer) {
            (void)s->ui->dispatch_pointer_move(p);
            if (s->opts.on_pointer_move) s->opts.on_pointer_move(p);
            consumed = s->ui->captured().is_valid();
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
            const auto mods = static_cast<ui::Modifiers>(static_cast<unsigned>(ev.mods) & 0xfu);
            consumed = s->ui->dispatch_key(static_cast<ui::Key>(ev.key), mods) == ui::EventResult::Consume;
        }
        s->finish_event(ev, consumed, !ev.pressed && !ev.repeat);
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
            s->swallowed_keys.fill(false);
            s->swallowed_buttons.fill(false);
            if (s->ui) {
                s->ui->clear_capture();
                s->ui->clear_hover();
            }
            if (s->downstream_input) s->downstream_input->clear_all();
        }
        s->dispatcher.dispatch(ev);
    }));
}

void WindowBinding::detach_window() noexcept {
    if (!m_state) return;
    m_state->swallowed_keys.fill(false);
    m_state->swallowed_buttons.fill(false);
    if (m_state->window) {
        for (std::size_t i = 0; i < m_state->count; ++i) {
            (void)m_state->window->delete_listener(m_state->listeners[i]);
        }
        m_state->window = nullptr;
        m_state->count = 0;
    }
    if (m_state->ui) {
        m_state->ui->clear_capture();
        m_state->ui->clear_hover();
        m_state->ui = nullptr;
    }
    if (m_state->downstream_input) {
        m_state->downstream_input->clear_all();
    }
}

void WindowBinding::unbind() noexcept {
    detach_window();
    if (m_state) {
        m_state->downstream_input = nullptr;
        m_state->dispatcher.clear();
    }
    m_state.reset();
}

void WindowBinding::clear_listeners() noexcept {
    if (m_state) m_state->dispatcher.clear();
}

void WindowBinding::bind_input(ave0::Input* input) {
    if (!m_state) m_state = std::make_shared<State>();
    if (m_state->downstream_input && m_state->downstream_input != input) {
        m_state->downstream_input->clear_all();
    }
    m_state->downstream_input = input;
}

void WindowBinding::set_input_enabled(bool enabled) {
    if (!m_state) m_state = std::make_shared<State>();
    m_state->opts.input_enabled = enabled;
    if (!enabled && m_state->ui) {
        m_state->ui->clear_capture();
        m_state->ui->clear_hover();
    }
}

void WindowBinding::set_passthrough(bool enabled) {
    if (!m_state) m_state = std::make_shared<State>();
    m_state->opts.passthrough = enabled;
    if (!enabled && m_state->downstream_input) m_state->downstream_input->clear_all();
}

bool WindowBinding::bound() const noexcept { return m_state != nullptr && m_state->window != nullptr; }
bool WindowBinding::input_enabled() const noexcept { return m_state ? m_state->opts.input_enabled : true; }
bool WindowBinding::passthrough() const noexcept { return m_state ? m_state->opts.passthrough : true; }
layout::Point WindowBinding::pointer_px() const noexcept { return m_state ? m_state->pointer_px : layout::Point{}; }
ave0::WindowExtent WindowBinding::window_size() const noexcept {
    return m_state ? m_state->window_size : ave0::WindowExtent{};
}

} // namespace aui0::render

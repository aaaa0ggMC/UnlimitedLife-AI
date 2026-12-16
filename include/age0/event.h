#pragma once

#include <age0/error.h>

#include <concepts>
#include <cstdint>
#include <utility>
#include <variant>

namespace age0 {

    /// 跨平台按键枚举（与桌面/移动端键码保持一致，不暴露底层窗口库）
    enum class Key : u16 {
        Unknown      = 0,
        Space        = 32,
        Apostrophe   = 39,
        Comma        = 44,
        Minus        = 45,
        Period       = 46,
        Slash        = 47,
        Num0         = 48, Num1 = 49, Num2 = 50, Num3 = 51, Num4 = 52,
        Num5         = 53, Num6 = 54, Num7 = 55, Num8 = 56, Num9 = 57,
        Semicolon    = 59,
        Equal        = 61,
        A = 65, B = 66, C = 67, D = 68, E = 69, F = 70, G = 71,
        H = 72, I = 73, J = 74, K = 75, L = 76, M = 77, N = 78,
        O = 79, P = 80, Q = 81, R = 82, S = 83, T = 84, U = 85,
        V = 86, W = 87, X = 88, Y = 89, Z = 90,
        LeftBracket  = 91,
        Backslash    = 92,
        RightBracket = 93,
        GraveAccent  = 96,
        Escape       = 256,
        Enter        = 257,
        Tab          = 258,
        Backspace    = 259,
        Insert       = 260,
        Delete       = 261,
        Right        = 262,
        Left         = 263,
        Down         = 264,
        Up           = 265,
        PageUp       = 266,
        PageDown     = 267,
        Home         = 268,
        End          = 269,
        CapsLock     = 280,
        ScrollLock   = 281,
        NumLock      = 282,
        PrintScreen  = 283,
        Pause        = 284,
        F1  = 290, F2  = 291, F3  = 292, F4  = 293, F5  = 294, F6  = 295,
        F7  = 296, F8  = 297, F9  = 298, F10 = 299, F11 = 300, F12 = 301,
        LeftShift    = 340,
        LeftControl  = 341,
        LeftAlt      = 342,
        LeftSuper    = 343,
        RightShift   = 344,
        RightControl = 345,
        RightAlt     = 346,
        RightSuper   = 347,
        Menu         = 348
    };

    /// 鼠标按键枚举
    enum class MouseButton : u8 {
        Left    = 0,
        Right   = 1,
        Middle  = 2,
        Button4 = 3,
        Button5 = 4,
        Button6 = 5,
        Button7 = 6,
        Button8 = 7
    };

    /// 修饰键位掩码
    enum class KeyMod : u8 {
        None     = 0,
        Shift    = 1u << 0,
        Control  = 1u << 1,
        Alt      = 1u << 2,
        Super    = 1u << 3,
        CapsLock = 1u << 4,
        NumLock  = 1u << 5
    };

    [[nodiscard]] constexpr KeyMod operator|(KeyMod a, KeyMod b) noexcept {
        return static_cast<KeyMod>(static_cast<u8>(a) | static_cast<u8>(b));
    }

    [[nodiscard]] constexpr KeyMod operator&(KeyMod a, KeyMod b) noexcept {
        return static_cast<KeyMod>(static_cast<u8>(a) & static_cast<u8>(b));
    }

    [[nodiscard]] constexpr bool has_mod(KeyMod mask, KeyMod bit) noexcept {
        return (static_cast<u8>(mask) & static_cast<u8>(bit)) != 0;
    }

    /// 窗口与输入事件类型枚举
    enum class EventType : u8 {
        Closed              = 0,
        Resized             = 1,
        FramebufferResizing = 2,
        FocusChanged        = 3,
        Key                 = 4,
        TextEntered         = 5,
        MouseButton         = 6,
        MouseMoved          = 7,
        MouseScrolled       = 8,
        Touch               = 9,
        Count               = 10
    };

    /// AGE0 窗口事件种类数量（登记于 REGISTRY.md）
    inline constexpr usize age0_event_type_count = static_cast<usize>(EventType::Count);

    struct EventClosed {
        static constexpr EventType type = EventType::Closed;
        bool handled { false };
    };

    struct EventResized {
        static constexpr EventType type = EventType::Resized;
        u32 width { 0 };
        u32 height { 0 };
        bool handled { false };
    };

    struct EventFramebufferResizing {
        static constexpr EventType type = EventType::FramebufferResizing;
        u32 width { 0 };
        u32 height { 0 };
        bool allow_resize { true }; ///< 监听器可返回 false 或置为 false 以拒绝本次 Swapchain Resize
        bool handled { false };
    };

    struct EventFocusChanged {
        static constexpr EventType type = EventType::FocusChanged;
        bool focused { true };
        bool handled { false };
    };

    struct EventKey {
        static constexpr EventType type = EventType::Key;
        Key key { Key::Unknown };
        i32 scancode { 0 };
        bool pressed { false };
        bool repeat { false };
        KeyMod mods { KeyMod::None };
        bool handled { false };
    };

    struct EventTextEntered {
        static constexpr EventType type = EventType::TextEntered;
        char32_t codepoint { 0 };
        bool handled { false };
    };

    struct EventMouseButton {
        static constexpr EventType type = EventType::MouseButton;
        MouseButton button { MouseButton::Left };
        bool pressed { false };
        KeyMod mods { KeyMod::None };
        bool handled { false };
    };

    struct EventMouseMoved {
        static constexpr EventType type = EventType::MouseMoved;
        f64 x { 0.0 };
        f64 y { 0.0 };
        bool handled { false };
    };

    struct EventMouseScrolled {
        static constexpr EventType type = EventType::MouseScrolled;
        f64 dx { 0.0 };
        f64 dy { 0.0 };
        bool handled { false };
    };

    /// 触控事件阶段（适配 Android 触屏 / 触摸板多点触控）
    enum class TouchPhase : u8 {
        Began     = 0,
        Moved     = 1,
        Ended     = 2,
        Cancelled = 3
    };

    struct EventTouch {
        static constexpr EventType type = EventType::Touch;
        i64 pointer_id { 0 };
        TouchPhase phase { TouchPhase::Began };
        f64 x { 0.0 };
        f64 y { 0.0 };
        f32 pressure { 1.0f };
        bool handled { false };
    };

    /// AGE0 窗口事件概念（供 RenderSurface::on<E> 与 Event::is<E> 约束；登记于 REGISTRY.md）
    template<class E>
    concept SurfaceEvent = requires(E e) {
        { E::type } -> std::convertible_to<EventType>;
        { e.handled } -> std::convertible_to<bool&>;
    };

    /// 事件监听器唯一句柄（用于 off() 解绑）
    using ListenerId = u64;

    /// SFML 3 风格类型安全事件联合体（支持 is<T>() / get_if<T>() / visit()）
    class Event {
    public:
        using Variant = std::variant<
            EventClosed,
            EventResized,
            EventFramebufferResizing,
            EventFocusChanged,
            EventKey,
            EventTextEntered,
            EventMouseButton,
            EventMouseMoved,
            EventMouseScrolled,
            EventTouch
        >;

        template<SurfaceEvent E>
        explicit(false) constexpr Event(E ev) noexcept : m_data(std::move(ev)) {}

        [[nodiscard]] constexpr EventType type() const noexcept {
            return std::visit([](const auto& ev) noexcept { return ev.type; }, m_data);
        }

        template<SurfaceEvent E>
        [[nodiscard]] constexpr bool is() const noexcept {
            return std::holds_alternative<E>(m_data);
        }

        template<SurfaceEvent E>
        [[nodiscard]] constexpr const E* get_if() const noexcept {
            return std::get_if<E>(&m_data);
        }

        template<SurfaceEvent E>
        [[nodiscard]] constexpr E* get_if() noexcept {
            return std::get_if<E>(&m_data);
        }

        template<class Visitor>
        constexpr decltype(auto) visit(Visitor&& vis) const {
            return std::visit(std::forward<Visitor>(vis), m_data);
        }

        template<class Visitor>
        constexpr decltype(auto) visit(Visitor&& vis) {
            return std::visit(std::forward<Visitor>(vis), m_data);
        }

        [[nodiscard]] constexpr const Variant& variant() const noexcept { return m_data; }

    private:
        Variant m_data;
    };

} // namespace age0

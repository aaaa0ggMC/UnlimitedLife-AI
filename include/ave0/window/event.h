#pragma once

#include <ave0/error.h>

#include <cstdint>

namespace ave0 {

    /// 跨平台按键枚举（值对齐 GLFW 键码）
    enum class KeyCode : u16 {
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

    /// 鼠标按键枚举（对齐 GLFW 编号）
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
    enum class KeyModifier : u8 {
        None     = 0,
        Shift    = 1u << 0,
        Control  = 1u << 1,
        Alt      = 1u << 2,
        Super    = 1u << 3,
        CapsLock = 1u << 4,
        NumLock  = 1u << 5
    };

    [[nodiscard]] constexpr KeyModifier operator|(KeyModifier a, KeyModifier b) noexcept {
        return static_cast<KeyModifier>(static_cast<u8>(a) | static_cast<u8>(b));
    }

    [[nodiscard]] constexpr bool has_modifier(KeyModifier mask, KeyModifier bit) noexcept {
        return (static_cast<u8>(mask) & static_cast<u8>(bit)) != 0;
    }

    /// 窗口与输入事件类型枚举
    enum class EventType : u8 {
        WindowResize                 = 0,
        WindowFramebufferResize      = 1,
        AfterWindowFramebufferResize = 2,
        WindowClose                  = 3,
        WindowFocus                  = 4,
        Key                          = 5,
        Char                         = 6,
        MouseButton                  = 7,
        MouseMove                    = 8,
        MouseScroll                  = 9,
        Count                        = 10
    };

    inline constexpr usize ave0_event_type_count = static_cast<usize>(EventType::Count);

    struct WindowResizeEvent {
        static constexpr EventType type = EventType::WindowResize;
        u32 width { 0 };
        u32 height { 0 };
        bool handled { false };
    };

    struct WindowFramebufferResizeEvent {
        static constexpr EventType type = EventType::WindowFramebufferResize;
        u32 width { 0 };
        u32 height { 0 };
        bool handled { false };
    };

    /// 防抖后的帧缓冲尺寸变化事件（用于安全触发 Swapchain 重建）
    struct AfterWindowFramebufferResizeEvent {
        static constexpr EventType type = EventType::AfterWindowFramebufferResize;
        u32 width { 0 };
        u32 height { 0 };
        bool handled { false };
    };

    struct WindowCloseEvent {
        static constexpr EventType type = EventType::WindowClose;
        bool handled { false };
    };

    struct WindowFocusEvent {
        static constexpr EventType type = EventType::WindowFocus;
        bool focused { true };
        bool handled { false };
    };

    struct KeyEvent {
        static constexpr EventType type = EventType::Key;
        KeyCode key { KeyCode::Unknown };
        i32 scancode { 0 };
        bool pressed { false };
        bool repeat { false };
        KeyModifier mods { KeyModifier::None };
        bool handled { false };
    };

    struct CharEvent {
        static constexpr EventType type = EventType::Char;
        u32 codepoint { 0 };
        bool handled { false };
    };

    struct MouseButtonEvent {
        static constexpr EventType type = EventType::MouseButton;
        MouseButton button { MouseButton::Left };
        bool pressed { false };
        KeyModifier mods { KeyModifier::None };
        bool handled { false };
    };

    struct MouseMoveEvent {
        static constexpr EventType type = EventType::MouseMove;
        f64 x { 0.0 };
        f64 y { 0.0 };
        bool handled { false };
    };

    struct MouseScrollEvent {
        static constexpr EventType type = EventType::MouseScroll;
        f64 dx { 0.0 };
        f64 dy { 0.0 };
        bool handled { false };
    };

    /// 窗口事件概念（供 WindowBase::on<EventT> 约束；登记于 REGISTRY.md）
    template<class E>
    concept WindowEvent = requires(E e) {
        { E::type } -> std::convertible_to<EventType>;
        { e.handled } -> std::convertible_to<bool&>;
    };

    /// 事件监听器唯一句柄（用于 delete_listener 解绑）
    using ListenerId = u64;

} // namespace ave0

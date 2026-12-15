#pragma once

#include <ave0/error.h>

#include <array>

namespace ave0 {

    /// 跨平台按键枚举（值对齐 GLFW 键码，Android 亦可映射到同一枚举）
    enum class KeyCode : u16 {
        Unknown    = 0,
        Space      = 32,
        A          = 65,
        B          = 66,
        D          = 68,
        E          = 69,
        F          = 70,
        G          = 71,
        M          = 77,
        Q          = 81,
        S          = 83,
        W          = 87,
        Escape     = 256,
        Right      = 262,
        Left       = 263,
        Down       = 264,
        Up         = 265,
        F1         = 290,
        LeftShift  = 340,
        RightShift = 344
    };

    inline constexpr usize ave0_max_key_code = 512;

    /// 轻量帧边沿输入状态机（支持按住 / 刚按下 / 鼠标增量）
    class Input {
    public:
        inline void on_key(u16 code, bool pressed) noexcept {
            if (code >= ave0_max_key_code) return;
            if (pressed && !m_down[code]) {
                m_just_pressed[code] = true;
            }
            m_down[code] = pressed;
        }

        inline void on_mouse_move(f64 x, f64 y) noexcept {
            if (m_has_mouse) {
                m_mouse_dx += static_cast<f32>(x - m_mouse_x);
                m_mouse_dy += static_cast<f32>(y - m_mouse_y);
            }
            m_mouse_x = x;
            m_mouse_y = y;
            m_has_mouse = true;
        }

        inline void end_frame() noexcept {
            m_just_pressed.fill(false);
            m_mouse_dx = 0.0f;
            m_mouse_dy = 0.0f;
        }

        [[nodiscard]] inline bool is_key_down(KeyCode k) const noexcept {
            const auto c = static_cast<u16>(k);
            return c < ave0_max_key_code && m_down[c];
        }

        [[nodiscard]] inline bool is_key_just_pressed(KeyCode k) const noexcept {
            const auto c = static_cast<u16>(k);
            return c < ave0_max_key_code && m_just_pressed[c];
        }

        [[nodiscard]] inline vec2 mouse_delta() const noexcept { return { m_mouse_dx, m_mouse_dy }; }

    private:
        std::array<bool, ave0_max_key_code> m_down {};
        std::array<bool, ave0_max_key_code> m_just_pressed {};
        f64 m_mouse_x { 0.0 };
        f64 m_mouse_y { 0.0 };
        f32 m_mouse_dx { 0.0f };
        f32 m_mouse_dy { 0.0f };
        bool m_has_mouse { false };
    };

} // namespace ave0

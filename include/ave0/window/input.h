#pragma once

#include <ave0/error.h>
#include <ave0/window/event.h>
#include <alib0/internal/string_hash.h>
#include <alib0/storage/hash_map.h>

#include <array>
#include <string>
#include <string_view>

namespace ave0 {

    inline constexpr usize ave0_max_key_code = 512;
    inline constexpr usize ave0_max_mouse_buttons = 8;

    /// 帧边沿输入状态机（支持完整键鼠状态、滚轮、修饰键、事件接入与命名动作/轴映射）
    class Input {
    public:
        struct AxisBinding {
            KeyCode negative { KeyCode::Unknown };
            KeyCode positive { KeyCode::Unknown };
        };

        inline void on_key(u16 code, bool pressed, KeyModifier mods = KeyModifier::None) noexcept {
            m_mods = mods;
            if (code >= ave0_max_key_code) return;
            if (pressed && !m_down[code]) {
                m_just_pressed[code] = true;
            } else if (!pressed && m_down[code]) {
                m_just_released[code] = true;
            }
            m_down[code] = pressed;
        }

        inline void on_mouse_button(u8 button, bool pressed, KeyModifier mods = KeyModifier::None) noexcept {
            m_mods = mods;
            if (button >= ave0_max_mouse_buttons) return;
            if (pressed && !m_mouse_down[button]) {
                m_mouse_just_pressed[button] = true;
            } else if (!pressed && m_mouse_down[button]) {
                m_mouse_just_released[button] = true;
            }
            m_mouse_down[button] = pressed;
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

        inline void on_scroll(f64 dx, f64 dy) noexcept {
            m_scroll_dx += static_cast<f32>(dx);
            m_scroll_dy += static_cast<f32>(dy);
        }

        inline void on_event(const KeyEvent& ev) noexcept {
            on_key(static_cast<u16>(ev.key), ev.pressed, ev.mods);
        }
        inline void on_event(const MouseButtonEvent& ev) noexcept {
            on_mouse_button(static_cast<u8>(ev.button), ev.pressed, ev.mods);
        }
        inline void on_event(const MouseMoveEvent& ev) noexcept {
            on_mouse_move(ev.x, ev.y);
        }
        inline void on_event(const MouseScrollEvent& ev) noexcept {
            on_scroll(ev.dx, ev.dy);
        }

        inline void end_frame() noexcept {
            m_just_pressed.fill(false);
            m_just_released.fill(false);
            m_mouse_just_pressed.fill(false);
            m_mouse_just_released.fill(false);
            m_mouse_dx = 0.0f;
            m_mouse_dy = 0.0f;
            m_scroll_dx = 0.0f;
            m_scroll_dy = 0.0f;
        }

        /// 窗口失焦时重置全部输入状态，防止按键卡死
        inline void clear_all() noexcept {
            m_down.fill(false);
            m_just_pressed.fill(false);
            m_just_released.fill(false);
            m_mouse_down.fill(false);
            m_mouse_just_pressed.fill(false);
            m_mouse_just_released.fill(false);
            m_mods = KeyModifier::None;
            m_mouse_dx = 0.0f;
            m_mouse_dy = 0.0f;
            m_scroll_dx = 0.0f;
            m_scroll_dy = 0.0f;
            m_has_mouse = false;
        }

        /// 光标模式切换时重置鼠标追踪基准，防止坐标跳变导致视角突转
        inline void reset_mouse_tracking() noexcept {
            m_has_mouse = false;
            m_mouse_dx = 0.0f;
            m_mouse_dy = 0.0f;
        }

        // ==================== 键盘查询 ====================

        [[nodiscard]] inline bool is_key_down(KeyCode k) const noexcept {
            const auto c = static_cast<u16>(k);
            return c < ave0_max_key_code && m_down[c];
        }

        [[nodiscard]] inline bool is_key_just_pressed(KeyCode k) const noexcept {
            const auto c = static_cast<u16>(k);
            return c < ave0_max_key_code && m_just_pressed[c];
        }

        [[nodiscard]] inline bool is_key_just_released(KeyCode k) const noexcept {
            const auto c = static_cast<u16>(k);
            return c < ave0_max_key_code && m_just_released[c];
        }

        // ==================== 鼠标与修饰键查询 ====================

        [[nodiscard]] inline bool is_mouse_down(MouseButton b) const noexcept {
            const auto c = static_cast<u8>(b);
            return c < ave0_max_mouse_buttons && m_mouse_down[c];
        }

        [[nodiscard]] inline bool is_mouse_just_pressed(MouseButton b) const noexcept {
            const auto c = static_cast<u8>(b);
            return c < ave0_max_mouse_buttons && m_mouse_just_pressed[c];
        }

        [[nodiscard]] inline bool is_mouse_just_released(MouseButton b) const noexcept {
            const auto c = static_cast<u8>(b);
            return c < ave0_max_mouse_buttons && m_mouse_just_released[c];
        }

        [[nodiscard]] inline vec2 mouse_pos() const noexcept {
            return { static_cast<f32>(m_mouse_x), static_cast<f32>(m_mouse_y) };
        }
        [[nodiscard]] inline vec2 mouse_delta() const noexcept { return { m_mouse_dx, m_mouse_dy }; }
        [[nodiscard]] inline vec2 scroll_delta() const noexcept { return { m_scroll_dx, m_scroll_dy }; }
        [[nodiscard]] inline KeyModifier modifiers() const noexcept { return m_mods; }

        // ==================== 动作与轴映射 ====================

        inline void bind_action(std::string_view name, KeyCode key) {
            m_actions[std::string(name)] = key;
        }

        inline void bind_axis(std::string_view name, KeyCode neg_key, KeyCode pos_key) {
            m_axes[std::string(name)] = AxisBinding { neg_key, pos_key };
        }

        [[nodiscard]] inline bool is_action_down(std::string_view name) const noexcept {
            const auto it = m_actions.find(name);
            return it != m_actions.end() && is_key_down(it->second);
        }

        [[nodiscard]] inline bool is_action_just_pressed(std::string_view name) const noexcept {
            const auto it = m_actions.find(name);
            return it != m_actions.end() && is_key_just_pressed(it->second);
        }

        [[nodiscard]] inline f32 axis_value(std::string_view name) const noexcept {
            const auto it = m_axes.find(name);
            if (it == m_axes.end()) return 0.0f;
            return static_cast<f32>(is_key_down(it->second.positive))
                 - static_cast<f32>(is_key_down(it->second.negative));
        }

    private:
        std::array<bool, ave0_max_key_code> m_down {};
        std::array<bool, ave0_max_key_code> m_just_pressed {};
        std::array<bool, ave0_max_key_code> m_just_released {};
        std::array<bool, ave0_max_mouse_buttons> m_mouse_down {};
        std::array<bool, ave0_max_mouse_buttons> m_mouse_just_pressed {};
        std::array<bool, ave0_max_mouse_buttons> m_mouse_just_released {};
        KeyModifier m_mods { KeyModifier::None };
        f64 m_mouse_x { 0.0 };
        f64 m_mouse_y { 0.0 };
        f32 m_mouse_dx { 0.0f };
        f32 m_mouse_dy { 0.0f };
        f32 m_scroll_dx { 0.0f };
        f32 m_scroll_dy { 0.0f };
        bool m_has_mouse { false };
        alib0::HashMap<
            std::string,
            KeyCode,
            alib0::internal::TransparentStringHash,
            alib0::internal::TransparentStringEqual
        > m_actions;
        alib0::HashMap<
            std::string,
            AxisBinding,
            alib0::internal::TransparentStringHash,
            alib0::internal::TransparentStringEqual
        > m_axes;
    };

} // namespace ave0

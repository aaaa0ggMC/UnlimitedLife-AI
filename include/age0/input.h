#pragma once

#include <age0/error.h>
#include <age0/event.h>
#include <alib0/internal/string_hash.h>
#include <alib0/storage/hash_map.h>

#include <array>
#include <string>
#include <string_view>

namespace age0 {

    /// AGE0 键盘状态机支持的最大键码上限（登记于 REGISTRY.md）
    inline constexpr usize age0_max_key_code = 512;
    /// AGE0 鼠标按键状态机支持的最大按键数（登记于 REGISTRY.md）
    inline constexpr usize age0_max_mouse_buttons = 8;

    /// 帧边沿输入状态机（支持实时键鼠查询、边沿触发、滚轮、修饰键与命名动作/轴映射）
    class Input {
    public:
        struct AxisBinding {
            Key negative { Key::Unknown };
            Key positive { Key::Unknown };
        };

        /// 新帧开始前清除上一帧的边沿触发与增量（由 RenderSurface::poll_events 自动调用）
        inline void begin_frame() noexcept {
            m_just_pressed.fill(false);
            m_just_released.fill(false);
            m_mouse_just_pressed.fill(false);
            m_mouse_just_released.fill(false);
            m_mouse_dx = 0.0f;
            m_mouse_dy = 0.0f;
            m_scroll_dx = 0.0f;
            m_scroll_dy = 0.0f;
        }

        inline void on_key(Key key, bool pressed, KeyMod mods = KeyMod::None) noexcept {
            m_mods = mods;
            const auto code = static_cast<u16>(key);
            if (code >= age0_max_key_code) return;
            if (pressed && !m_down[code]) {
                m_just_pressed[code] = true;
            } else if (!pressed && m_down[code]) {
                m_just_released[code] = true;
            }
            m_down[code] = pressed;
        }

        inline void on_mouse_button(MouseButton button, bool pressed, KeyMod mods = KeyMod::None) noexcept {
            m_mods = mods;
            const auto code = static_cast<u8>(button);
            if (code >= age0_max_mouse_buttons) return;
            if (pressed && !m_mouse_down[code]) {
                m_mouse_just_pressed[code] = true;
            } else if (!pressed && m_mouse_down[code]) {
                m_mouse_just_released[code] = true;
            }
            m_mouse_down[code] = pressed;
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

        inline void on_event(const EventKey& ev) noexcept {
            on_key(ev.key, ev.pressed, ev.mods);
        }
        inline void on_event(const EventMouseButton& ev) noexcept {
            on_mouse_button(ev.button, ev.pressed, ev.mods);
        }
        inline void on_event(const EventMouseMoved& ev) noexcept {
            on_mouse_move(ev.x, ev.y);
        }
        inline void on_event(const EventMouseScrolled& ev) noexcept {
            on_scroll(ev.dx, ev.dy);
        }

        /// 窗口失焦时重置全部输入状态，防止按键卡死
        inline void clear_all() noexcept {
            m_down.fill(false);
            m_just_pressed.fill(false);
            m_just_released.fill(false);
            m_mouse_down.fill(false);
            m_mouse_just_pressed.fill(false);
            m_mouse_just_released.fill(false);
            m_mods = KeyMod::None;
            m_mouse_dx = 0.0f;
            m_mouse_dy = 0.0f;
            m_scroll_dx = 0.0f;
            m_scroll_dy = 0.0f;
            m_has_mouse = false;
        }

        /// 光标模式切换时重置鼠标追踪基准，防止坐标跳变
        inline void reset_mouse_tracking() noexcept {
            m_has_mouse = false;
            m_mouse_dx = 0.0f;
            m_mouse_dy = 0.0f;
        }

        // ==================== 键盘查询 ====================

        [[nodiscard]] inline bool is_key_down(Key k) const noexcept {
            const auto c = static_cast<u16>(k);
            return c < age0_max_key_code && m_down[c];
        }

        [[nodiscard]] inline bool is_key_just_pressed(Key k) const noexcept {
            const auto c = static_cast<u16>(k);
            return c < age0_max_key_code && m_just_pressed[c];
        }

        [[nodiscard]] inline bool is_key_just_released(Key k) const noexcept {
            const auto c = static_cast<u16>(k);
            return c < age0_max_key_code && m_just_released[c];
        }

        // ==================== 鼠标与修饰键查询 ====================

        [[nodiscard]] inline bool is_mouse_down(MouseButton b) const noexcept {
            const auto c = static_cast<u8>(b);
            return c < age0_max_mouse_buttons && m_mouse_down[c];
        }

        [[nodiscard]] inline bool is_mouse_just_pressed(MouseButton b) const noexcept {
            const auto c = static_cast<u8>(b);
            return c < age0_max_mouse_buttons && m_mouse_just_pressed[c];
        }

        [[nodiscard]] inline bool is_mouse_just_released(MouseButton b) const noexcept {
            const auto c = static_cast<u8>(b);
            return c < age0_max_mouse_buttons && m_mouse_just_released[c];
        }

        [[nodiscard]] inline vec2 mouse_pos() const noexcept {
            return { static_cast<f32>(m_mouse_x), static_cast<f32>(m_mouse_y) };
        }
        [[nodiscard]] inline vec2 mouse_delta() const noexcept { return { m_mouse_dx, m_mouse_dy }; }
        [[nodiscard]] inline vec2 scroll_delta() const noexcept { return { m_scroll_dx, m_scroll_dy }; }
        [[nodiscard]] inline KeyMod modifiers() const noexcept { return m_mods; }

        // ==================== 命名动作与轴映射 ====================

        inline void bind_action(std::string_view name, Key key) {
            m_actions[std::string(name)] = key;
        }

        inline void bind_axis(std::string_view name, Key neg_key, Key pos_key) {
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
        std::array<bool, age0_max_key_code> m_down {};
        std::array<bool, age0_max_key_code> m_just_pressed {};
        std::array<bool, age0_max_key_code> m_just_released {};
        std::array<bool, age0_max_mouse_buttons> m_mouse_down {};
        std::array<bool, age0_max_mouse_buttons> m_mouse_just_pressed {};
        std::array<bool, age0_max_mouse_buttons> m_mouse_just_released {};
        KeyMod m_mods { KeyMod::None };
        f64 m_mouse_x { 0.0 };
        f64 m_mouse_y { 0.0 };
        f32 m_mouse_dx { 0.0f };
        f32 m_mouse_dy { 0.0f };
        f32 m_scroll_dx { 0.0f };
        f32 m_scroll_dy { 0.0f };
        bool m_has_mouse { false };
        alib0::HashMap<
            std::string,
            Key,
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

} // namespace age0

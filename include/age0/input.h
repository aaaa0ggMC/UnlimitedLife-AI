#pragma once

#include <age0/error.h>
#include <age0/event.h>
#include <alib0/internal/string_hash.h>
#include <alib0/storage/hash_map.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace age0 {

    /// AGE0 键盘状态机支持的最大键码上限（登记于 REGISTRY.md）
    inline constexpr usize age0_max_key_code = 512;
    /// AGE0 鼠标按键状态机支持的最大按键数（登记于 REGISTRY.md）
    inline constexpr usize age0_max_mouse_buttons = 8;
    /// AGE0 同步追踪的最大多点触控数量（登记于 REGISTRY.md）
    inline constexpr usize age0_max_touch_points = 10;

    /// 活动触控点快照
    struct TouchPoint {
        i64 pointer_id { 0 };
        vec2 pos { 0.0f, 0.0f };
        vec2 delta { 0.0f, 0.0f };
        f32 pressure { 1.0f };
        bool just_began { false };
    };

    /// 命名轴输入源种类（统一兼容键盘、鼠标位移/滚轮与触摸拖拽/双指缩放）
    enum class AxisSourceKind : u8 {
        KeyPair = 0,
        MouseDeltaX,
        MouseDeltaY,
        MouseScrollX,
        MouseScrollY,
        TouchDeltaX,
        TouchDeltaY,
        TouchPinch
    };

    /// 帧边沿输入状态机（支持键鼠/多点触控状态查询与跨设备多源命名动作/轴映射）
    class Input {
    public:
        struct AxisSource {
            AxisSourceKind kind { AxisSourceKind::KeyPair };
            Key negative { Key::Unknown };
            Key positive { Key::Unknown };
            f32 scale { 1.0f };
            std::optional<MouseButton> require_mouse_button { std::nullopt };

            [[nodiscard]] static constexpr AxisSource key_pair(Key neg, Key pos, f32 s = 1.0f) noexcept {
                return AxisSource { AxisSourceKind::KeyPair, neg, pos, s, std::nullopt };
            }
            [[nodiscard]] static constexpr AxisSource mouse_x(
                f32 s = 1.0f,
                std::optional<MouseButton> hold_btn = std::nullopt
            ) noexcept {
                return AxisSource { AxisSourceKind::MouseDeltaX, Key::Unknown, Key::Unknown, s, hold_btn };
            }
            [[nodiscard]] static constexpr AxisSource mouse_y(
                f32 s = 1.0f,
                std::optional<MouseButton> hold_btn = std::nullopt
            ) noexcept {
                return AxisSource { AxisSourceKind::MouseDeltaY, Key::Unknown, Key::Unknown, s, hold_btn };
            }
            [[nodiscard]] static constexpr AxisSource scroll_x(f32 s = 1.0f) noexcept {
                return AxisSource { AxisSourceKind::MouseScrollX, Key::Unknown, Key::Unknown, s, std::nullopt };
            }
            [[nodiscard]] static constexpr AxisSource scroll_y(f32 s = 1.0f) noexcept {
                return AxisSource { AxisSourceKind::MouseScrollY, Key::Unknown, Key::Unknown, s, std::nullopt };
            }
            [[nodiscard]] static constexpr AxisSource touch_x(f32 s = 1.0f) noexcept {
                return AxisSource { AxisSourceKind::TouchDeltaX, Key::Unknown, Key::Unknown, s, std::nullopt };
            }
            [[nodiscard]] static constexpr AxisSource touch_y(f32 s = 1.0f) noexcept {
                return AxisSource { AxisSourceKind::TouchDeltaY, Key::Unknown, Key::Unknown, s, std::nullopt };
            }
            [[nodiscard]] static constexpr AxisSource touch_pinch(f32 s = 1.0f) noexcept {
                return AxisSource { AxisSourceKind::TouchPinch, Key::Unknown, Key::Unknown, s, std::nullopt };
            }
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
            m_touch_dx = 0.0f;
            m_touch_dy = 0.0f;
            m_pinch_delta = 0.0f;
            for (usize i = 0; i < m_touch_count; ++i) {
                m_touches[i].delta = { 0.0f, 0.0f };
                m_touches[i].just_began = false;
            }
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

        inline void on_touch(i64 pointer_id, TouchPhase phase, f64 x, f64 y, f32 pressure = 1.0f) noexcept {
            const vec2 new_pos { static_cast<f32>(x), static_cast<f32>(y) };

            if (phase == TouchPhase::Began) {
                if (auto* existing = find_touch_mut(pointer_id)) {
                    existing->pos = new_pos;
                    existing->delta = { 0.0f, 0.0f };
                    existing->pressure = pressure;
                    existing->just_began = true;
                } else if (m_touch_count < age0_max_touch_points) {
                    m_touches[m_touch_count++] = TouchPoint {
                        .pointer_id = pointer_id,
                        .pos = new_pos,
                        .delta = { 0.0f, 0.0f },
                        .pressure = pressure,
                        .just_began = true
                    };
                }
                refresh_pinch_baseline();
                return;
            }

            if (phase == TouchPhase::Moved) {
                if (auto* pt = find_touch_mut(pointer_id)) {
                    const vec2 d = new_pos - pt->pos;
                    pt->pos = new_pos;
                    pt->delta += d;
                    pt->pressure = pressure;
                    // 主触点（槽位 0）驱动单指拖拽增量
                    if (m_touch_count > 0 && m_touches[0].pointer_id == pointer_id) {
                        m_touch_dx += d.x;
                        m_touch_dy += d.y;
                    }
                    if (m_touch_count >= 2) {
                        const f32 dist = current_pinch_distance();
                        if (m_has_pinch_baseline) {
                            m_pinch_delta += (dist - m_last_pinch_dist);
                        }
                        m_last_pinch_dist = dist;
                        m_has_pinch_baseline = true;
                    }
                }
                return;
            }

            // Ended / Cancelled
            for (usize i = 0; i < m_touch_count; ++i) {
                if (m_touches[i].pointer_id == pointer_id) {
                    for (usize j = i + 1; j < m_touch_count; ++j) {
                        m_touches[j - 1] = m_touches[j];
                    }
                    --m_touch_count;
                    break;
                }
            }
            refresh_pinch_baseline();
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
        inline void on_event(const EventTouch& ev) noexcept {
            on_touch(ev.pointer_id, ev.phase, ev.x, ev.y, ev.pressure);
        }

        /// 窗口失焦时重置全部输入状态，防止按键或触点卡死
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
            m_touch_dx = 0.0f;
            m_touch_dy = 0.0f;
            m_pinch_delta = 0.0f;
            m_touch_count = 0;
            m_has_pinch_baseline = false;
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

        // ==================== 鼠标、触摸与修饰键查询 ====================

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

        [[nodiscard]] inline usize touch_count() const noexcept { return m_touch_count; }
        [[nodiscard]] inline const TouchPoint* touch_point(usize idx) const noexcept {
            return idx < m_touch_count ? &m_touches[idx] : nullptr;
        }
        [[nodiscard]] inline const TouchPoint* find_touch(i64 pointer_id) const noexcept {
            for (usize i = 0; i < m_touch_count; ++i) {
                if (m_touches[i].pointer_id == pointer_id) return &m_touches[i];
            }
            return nullptr;
        }
        [[nodiscard]] inline vec2 touch_delta() const noexcept { return { m_touch_dx, m_touch_dy }; }
        [[nodiscard]] inline f32 pinch_delta() const noexcept { return m_pinch_delta; }

        // ==================== 命名动作与多源轴映射 ====================

        inline void bind_action(std::string_view name, Key key) {
            m_actions[std::string(name)] = key;
        }

        /// 将命名轴重置为一对键盘按键（兼容单源写法）
        inline void bind_axis(std::string_view name, Key neg_key, Key pos_key, f32 scale = 1.0f) {
            auto& sources = m_axes[std::string(name)];
            sources.clear();
            sources.push_back(AxisSource::key_pair(neg_key, pos_key, scale));
        }

        /// 将命名轴重置为单个通用输入源（键盘 / 鼠标 / 触摸）
        inline void bind_axis(std::string_view name, AxisSource source) {
            auto& sources = m_axes[std::string(name)];
            sources.clear();
            sources.push_back(source);
        }

        /// 向命名轴追加额外输入源（支持同一轴同时响应键盘 + 鼠标 + 触摸）
        inline void add_axis_source(std::string_view name, AxisSource source) {
            m_axes[std::string(name)].push_back(source);
        }

        inline void clear_axis(std::string_view name) {
            const auto it = m_axes.find(name);
            if (it != m_axes.end()) {
                it->second.clear();
            }
        }

        [[nodiscard]] inline bool is_action_down(std::string_view name) const noexcept {
            const auto it = m_actions.find(name);
            return it != m_actions.end() && is_key_down(it->second);
        }

        [[nodiscard]] inline bool is_action_just_pressed(std::string_view name) const noexcept {
            const auto it = m_actions.find(name);
            return it != m_actions.end() && is_key_just_pressed(it->second);
        }

        /// 汇总该命名轴下所有绑定输入源（键盘、鼠标、触摸）的加权值
        [[nodiscard]] inline f32 axis_value(std::string_view name) const noexcept {
            const auto it = m_axes.find(name);
            if (it == m_axes.end()) return 0.0f;
            f32 total = 0.0f;
            for (const auto& src : it->second) {
                total += eval_axis_source(src);
            }
            return total;
        }

        [[nodiscard]] inline f32 axis_value_clamped(
            std::string_view name,
            f32 min_val = -1.0f,
            f32 max_val = 1.0f
        ) const noexcept {
            return std::clamp(axis_value(name), min_val, max_val);
        }

    private:
        [[nodiscard]] inline TouchPoint* find_touch_mut(i64 pointer_id) noexcept {
            for (usize i = 0; i < m_touch_count; ++i) {
                if (m_touches[i].pointer_id == pointer_id) return &m_touches[i];
            }
            return nullptr;
        }

        [[nodiscard]] inline f32 current_pinch_distance() const noexcept {
            if (m_touch_count < 2) return 0.0f;
            const vec2 diff = m_touches[1].pos - m_touches[0].pos;
            return std::sqrt(diff.x * diff.x + diff.y * diff.y);
        }

        inline void refresh_pinch_baseline() noexcept {
            if (m_touch_count >= 2) {
                m_last_pinch_dist = current_pinch_distance();
                m_has_pinch_baseline = true;
            } else {
                m_last_pinch_dist = 0.0f;
                m_has_pinch_baseline = false;
            }
        }

        [[nodiscard]] inline f32 eval_axis_source(const AxisSource& src) const noexcept {
            switch (src.kind) {
            case AxisSourceKind::KeyPair: {
                const f32 v = static_cast<f32>(is_key_down(src.positive))
                            - static_cast<f32>(is_key_down(src.negative));
                return v * src.scale;
            }
            case AxisSourceKind::MouseDeltaX:
                if (src.require_mouse_button && !is_mouse_down(*src.require_mouse_button)) return 0.0f;
                return m_mouse_dx * src.scale;
            case AxisSourceKind::MouseDeltaY:
                if (src.require_mouse_button && !is_mouse_down(*src.require_mouse_button)) return 0.0f;
                return m_mouse_dy * src.scale;
            case AxisSourceKind::MouseScrollX:
                return m_scroll_dx * src.scale;
            case AxisSourceKind::MouseScrollY:
                return m_scroll_dy * src.scale;
            case AxisSourceKind::TouchDeltaX:
                return m_touch_dx * src.scale;
            case AxisSourceKind::TouchDeltaY:
                return m_touch_dy * src.scale;
            case AxisSourceKind::TouchPinch:
                return m_pinch_delta * src.scale;
            }
            return 0.0f;
        }

        std::array<bool, age0_max_key_code> m_down {};
        std::array<bool, age0_max_key_code> m_just_pressed {};
        std::array<bool, age0_max_key_code> m_just_released {};
        std::array<bool, age0_max_mouse_buttons> m_mouse_down {};
        std::array<bool, age0_max_mouse_buttons> m_mouse_just_pressed {};
        std::array<bool, age0_max_mouse_buttons> m_mouse_just_released {};
        std::array<TouchPoint, age0_max_touch_points> m_touches {};
        usize m_touch_count { 0 };
        KeyMod m_mods { KeyMod::None };
        f64 m_mouse_x { 0.0 };
        f64 m_mouse_y { 0.0 };
        f32 m_mouse_dx { 0.0f };
        f32 m_mouse_dy { 0.0f };
        f32 m_scroll_dx { 0.0f };
        f32 m_scroll_dy { 0.0f };
        f32 m_touch_dx { 0.0f };
        f32 m_touch_dy { 0.0f };
        f32 m_pinch_delta { 0.0f };
        f32 m_last_pinch_dist { 0.0f };
        bool m_has_pinch_baseline { false };
        bool m_has_mouse { false };
        alib0::HashMap<
            std::string,
            Key,
            alib0::internal::TransparentStringHash,
            alib0::internal::TransparentStringEqual
        > m_actions;
        alib0::HashMap<
            std::string,
            std::vector<AxisSource>,
            alib0::internal::TransparentStringHash,
            alib0::internal::TransparentStringEqual
        > m_axes;
    };

} // namespace age0

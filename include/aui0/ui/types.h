#pragma once

#include <aui0/layout/kernel.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>

namespace aui0::ui {

    struct Color {
        std::uint8_t r {}, g {}, b {}, a { 255 };
        bool operator==(const Color&) const = default;

        static constexpr Color rgba(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255) noexcept {
            return {r, g, b, a};
        }
        static constexpr Color rgb(std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept {
            return {r, g, b, 255};
        }
        /// 0xRRGGBB 或 0xRRGGBBAA（传 alpha 参数时使用 0xRRGGBB）
        static constexpr Color hex(std::uint32_t rgb_hex, std::uint8_t alpha = 255) noexcept {
            return {
                static_cast<std::uint8_t>((rgb_hex >> 16) & 0xFFu),
                static_cast<std::uint8_t>((rgb_hex >> 8) & 0xFFu),
                static_cast<std::uint8_t>(rgb_hex & 0xFFu),
                alpha,
            };
        }
        static constexpr Color transparent() noexcept { return {0, 0, 0, 0}; }
        static constexpr Color white() noexcept { return {255, 255, 255, 255}; }
        static constexpr Color black() noexcept { return {0, 0, 0, 255}; }

        [[nodiscard]] constexpr Color with_alpha(std::uint8_t alpha) const noexcept {
            return {r, g, b, alpha};
        }
        [[nodiscard]] constexpr bool empty() const noexcept { return a == 0; }
    };

    /// layout::Engine 单向同步的只读最终位置快照（16 字节外接 AABB，不含 Transform）。
    struct UIRect {
        layout::Rect rect {};
        bool operator==(const UIRect&) const = default;
    };

    /// 通用视觉外观组件（背景、边框、圆角）。
    struct Visual {
        Color background { Color::transparent() };
        Color border { Color::transparent() };
        float border_width { 0.0f };
        float radius { 0.0f };
        bool operator==(const Visual&) const = default;
    };

    enum class TextAlign : std::uint8_t { Start, Center, End };

    /// 文本组件（支持显式换行 '\n'、按宽自动换行与对齐）。
    struct Text {
        std::string content {};
        Color color { Color::white() };
        float scale { 2.0f };       ///< 内置 8x8 点阵字体的缩放倍率（1.0 = 8px，2.0 = 16px）
        TextAlign align { TextAlign::Start };
        bool wrap { true };         ///< 超出内容宽度时自动换行
        float line_height { 1.25f };///< 行高倍率（相对 8 * scale）
        bool operator==(const Text&) const = default;
    };

    /// 标记实体可参与 Tab 焦点导航（order 优先，其次按 (y, x) 从上到下、从左到右）。
    struct CanTab {
        int order { 0 };
        bool enabled { true };
        bool operator==(const CanTab&) const = default;
    };

    /// 标记实体可接收点击事件（可挂载在 Text、Panel 或任意控件上）。
    struct CanClick {
        std::move_only_function<void(alib0::ecs::Entity, layout::Point)> on_click {};
        bool enabled { true };
        bool blocks_pointer { true }; ///< 为 true 时即使未触发/已消费也阻断继续向父节点冒泡
    };

    /// 标记实体可接收悬停事件（可挂载在 Text、Panel 或任意控件上）。
    struct CanHover {
        std::move_only_function<void(alib0::ecs::Entity, bool hovered)> on_hover {};
        bool enabled { true };
        bool hovered { false };
    };

    /// 布局调试覆盖层选项（供渲染器绘制边框、内边距与脏区）。
    struct DebugOptions {
        bool show_borders { false }; ///< 绘制每个节点的局部布局边框（支持旋转）
        bool show_padding { false }; ///< 当 padding > 0 时绘制内容区内边距框
        bool show_damage { false };  ///< 绘制本次 update 的 damage 脏区外框
        Color container_color { Color::rgba(0, 220, 130, 190) };
        Color leaf_color { Color::rgba(255, 190, 60, 210) };
        Color rotated_color { Color::rgba(255, 90, 140, 220) };
        Color padding_color { Color::rgba(80, 160, 255, 130) };
        Color damage_color { Color::rgba(255, 60, 60, 220) };
        float border_width { 1.0f };
        bool operator==(const DebugOptions&) const = default;
    };

} // namespace aui0::ui

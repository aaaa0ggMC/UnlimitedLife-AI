#pragma once

#include <alib0/ecs/entity.h>
#include <aui0/layout/kernel.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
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

    /// SDF 软阴影参数（超出自身边界时请配合 Style::outset 或父节点 clip_children = false）。
    struct Shadow {
        Color color { Color::transparent() };
        float offset_x {}, offset_y {};
        float blur {}, spread {};
        bool operator==(const Shadow&) const = default;
        explicit constexpr operator bool() const noexcept { return color.a > 0 && (blur > 0.f || spread > 0.f); }
    };

    /// 通用视觉外观组件（背景/线性渐变、四边边框、圆角、SDF 软阴影）。
    struct Visual {
        Color background { Color::transparent() };
        Color border { Color::transparent() };
        layout::Edges border_width {};     ///< 四边边框宽度（支持 float 隐式构造，兼容旧写法）
        float radius { 0.0f };             ///< 圆角半径（px）
        Color background_to { Color::transparent() }; ///< 可选线性渐变终点色（a == 0 表示纯色）
        float gradient_angle_deg { 0.0f }; ///< 线性渐变角度（CSS 惯例：0=向上，90=向右，120=右下斜）
        Shadow shadow {};                  ///< 可选外投影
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
        bool underline { false };   ///< 下划线装饰
        bool strikethrough { false }; ///< 删除线装饰
        float line_height { 1.25f };///< 行高倍率
        bool operator==(const Text&) const = default;
    };

    /// 可选的文本选区高亮组件（挂在 Text 节点上，按 UTF-8 字节区间渲染选区底色，支持自动换行与旋转）。
    struct TextSelection {
        std::size_t start { 0 }; ///< UTF-8 字节起始偏移
        std::size_t end { 0 };   ///< UTF-8 字节结束偏移（start >= end 表示无选区）
        Color color { Color::rgba(66, 133, 244, 115) };
        bool operator==(const TextSelection&) const = default;
    };

    /// 可选的外部文本度量回调（默认 nullptr，回退内置 8x8 字体测量）。
    /// 供 ave0::Text / FreeType 等后端注入，确保布局测量与实际渲染一致且 ui 零后端依赖。
    struct TextMeasurer {
        void* userdata { nullptr };
        layout::Size (*measure)(void* userdata, const Text& text, float max_width) noexcept { nullptr };
    };

    /// 可选的外部剪贴板回调（默认 nullptr，由 UIHost / 宿主按平台注入，保持 aui0 零平台依赖）。
    struct Clipboard {
        void* userdata { nullptr };
        std::string (*get_text)(void* userdata) { nullptr };
        void (*set_text)(void* userdata, std::string_view text) { nullptr };
    };

    /// 可选的持续/定时更新组件（仅正在动画、闪烁或轮询的实体挂载；绝大多数静止控件 0 挂载）。
    /// 返回值仅表示是否保持注册（true 保留，false 结束并移除），是否重绘由回调内的实际修改决定。
    struct CanTick {
        double interval_sec { 0.0 };  ///< 0 = 每帧请求；> 0 = 定时周期（秒）
        double next_due_sec { 0.0 };  ///< 下次计划触发时间（单调秒，<= 0 时首次 tick 自动初始化）
        double last_tick_sec { 0.0 }; ///< 上次实际触发时间（用于计算真实 dt）
        std::move_only_function<bool(alib0::ecs::Entity, double dt)> on_tick {};
    };

    /// Context::tick() 返回的调度建议，供 Hosted 模式区分休眠与每帧 vsync（避免忙等）。
    struct TickSchedule {
        std::optional<double> next_deadline {}; ///< 最早的定时任务截止时间（单调秒）
        bool wants_frame { false };             ///< 是否存在 interval_sec == 0 的每帧任务
        bool operator==(const TickSchedule&) const = default;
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

    /// 复合控件对外暴露的逻辑内容容器槽位（`clear_children` / `load` / `replace_children` / Lua `mount` 统一走此目标）。
    struct ContentSlot {
        alib0::ecs::Entity content {};
    };

    /// 复合控件对外暴露的逻辑文本节点槽位（`set_text` / `set_text_props` / Lua `set_text` 统一走此目标）。
    struct TextSlot {
        alib0::ecs::Entity label {};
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

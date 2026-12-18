#pragma once

#include <aui0/ui/context.h>
#include <aui0/ui/handle.h>

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace aui0::ui {

    // ==================== Button ====================
    enum class ButtonVariant : std::uint8_t { Secondary, Primary, Ghost, Danger };

    struct ButtonOptions {
        ButtonVariant variant { ButtonVariant::Secondary };
        layout::Style style {};
        bool disabled { false };
        std::move_only_function<void()> on_click {};
    };

    struct ButtonState {
        ButtonVariant variant { ButtonVariant::Secondary };
        bool disabled { false };
        bool pressed { false };
        layout::UINode* label { nullptr };
    };

    [[nodiscard]] layout::UINode* make_button(Context& ctx, layout::UINode* parent,
                                              std::string label, ButtonOptions opts = {});
    bool set_button_label(Context& ctx, layout::UINode* button, std::string label);
    bool set_button_disabled(Context& ctx, layout::UINode* button, bool disabled);

    // ==================== Card / Separator / Badge ====================
    [[nodiscard]] layout::UINode* make_card(Context& ctx, layout::UINode* parent, layout::Style style = {});
    [[nodiscard]] layout::UINode* make_separator(Context& ctx, layout::UINode* parent,
                                                 bool vertical = false, float thickness = 1.0f);
    [[nodiscard]] layout::UINode* make_badge(Context& ctx, layout::UINode* parent,
                                             std::string text, Color accent);

    // ==================== Checkbox ====================
    struct CheckboxOptions {
        bool checked { false };
        bool disabled { false };
        layout::Style style {};
        std::move_only_function<void(bool)> on_change {};
    };

    struct CheckboxState {
        bool checked { false };
        bool disabled { false };
        layout::UINode* box { nullptr };
        layout::UINode* mark { nullptr };
        layout::UINode* label { nullptr };
        std::move_only_function<void(bool)> on_change {};
    };

    [[nodiscard]] layout::UINode* make_checkbox(Context& ctx, layout::UINode* parent,
                                                std::string label, CheckboxOptions opts = {});
    bool set_checked(Context& ctx, layout::UINode* checkbox, bool checked, bool notify = false);
    [[nodiscard]] bool is_checked(Context& ctx, const layout::UINode* checkbox) noexcept;

    // ==================== Switch / Toggle ====================
    struct SwitchOptions {
        bool on { false };
        bool disabled { false };
        layout::Style style {};
        std::move_only_function<void(bool)> on_change {};
    };

    struct SwitchState {
        bool on { false };
        bool disabled { false };
        float anim { 0.0f }; ///< 0..1 平滑滑块插值（通过 CanTick 驱动）
        layout::UINode* track { nullptr };
        layout::UINode* thumb { nullptr };
        layout::UINode* label { nullptr };
        std::move_only_function<void(bool)> on_change {};
    };

    [[nodiscard]] layout::UINode* make_switch(Context& ctx, layout::UINode* parent,
                                              std::string label, SwitchOptions opts = {});
    bool set_switched(Context& ctx, layout::UINode* sw, bool on, bool notify = false, bool animate = true);
    [[nodiscard]] bool is_switched(Context& ctx, const layout::UINode* sw) noexcept;

    // ==================== Slider ====================
    struct SliderOptions {
        float min { 0.0f };
        float max { 1.0f };
        float value { 0.0f };
        float step { 0.0f }; ///< > 0 时按步长吸附
        bool disabled { false };
        Color accent { Color::transparent() }; ///< 透明时使用 Theme::primary
        layout::Style style {};
        std::move_only_function<void(float)> on_change {};
    };

    struct SliderState {
        float min { 0.0f }, max { 1.0f }, value { 0.0f }, step { 0.0f };
        bool disabled { false };
        Color accent { Color::transparent() };
        layout::UINode* track { nullptr };
        layout::UINode* fill { nullptr };
        layout::UINode* thumb { nullptr };
        std::move_only_function<void(float)> on_change {};
    };

    [[nodiscard]] layout::UINode* make_slider(Context& ctx, layout::UINode* parent, SliderOptions opts = {});
    bool set_slider_value(Context& ctx, layout::UINode* slider, float value, bool notify = false);
    [[nodiscard]] float slider_value(Context& ctx, const layout::UINode* slider) noexcept;

    // ==================== ProgressBar ====================
    struct ProgressOptions {
        float value { 0.0f }; ///< 0..1
        float height { 10.0f };
        Color accent { Color::transparent() }; ///< 透明时使用 Theme::accent
        layout::Style style {};
    };

    struct ProgressState {
        float value { 0.0f };
        Color accent { Color::transparent() };
        layout::UINode* fill { nullptr };
    };

    [[nodiscard]] layout::UINode* make_progress_bar(Context& ctx, layout::UINode* parent, ProgressOptions opts = {});
    bool set_progress(Context& ctx, layout::UINode* bar, float value);
    [[nodiscard]] float progress_value(Context& ctx, const layout::UINode* bar) noexcept;

    // ==================== TextInput ====================
    struct TextInputOptions {
        std::string value {};
        std::string placeholder {};
        bool disabled { false };
        layout::Style style {};
        std::move_only_function<void(std::string_view)> on_change {};
        std::move_only_function<void(std::string_view)> on_submit {};
    };

    struct TextInputState {
        std::string value {};
        std::string placeholder {};
        std::size_t caret { 0 };  ///< UTF-8 字节偏移（始终落在码点边界）
        std::size_t anchor { 0 }; ///< 选区锚点 UTF-8 字节偏移（anchor == caret 表示无选区）
        bool disabled { false };
        bool caret_visible { false };
        bool dragging { false };
        layout::UINode* text_node { nullptr };
        layout::UINode* caret_node { nullptr };
        std::move_only_function<void(std::string_view)> on_change {};
        std::move_only_function<void(std::string_view)> on_submit {};
    };

    [[nodiscard]] layout::UINode* make_text_input(Context& ctx, layout::UINode* parent, TextInputOptions opts = {});
    bool set_input_text(Context& ctx, layout::UINode* input, std::string value, bool notify = false);
    [[nodiscard]] std::string_view input_text(Context& ctx, const layout::UINode* input) noexcept;
    bool set_input_selection(Context& ctx, layout::UINode* input, std::size_t anchor, std::size_t caret);
    [[nodiscard]] std::pair<std::size_t, std::size_t> input_selection(Context& ctx, const layout::UINode* input) noexcept;

    // ==================== TextArea ====================
    /// 多行文本框右下角拖拽调整尺寸模式（对应 CSS `resize`）。
    enum class ResizeMode : std::uint8_t {
        None = 0,
        Horizontal = 1,
        Vertical = 2,
        Both = 3,
    };

    struct TextAreaOptions {
        std::string value {};
        std::string placeholder {};
        bool disabled { false };
        bool wrap { true };
        ResizeMode resize { ResizeMode::Both };
        float min_width { 180.0f };
        float min_height { 88.0f };
        float max_width { 0.0f };  ///< > 0 时限制最大宽度
        float max_height { 0.0f }; ///< > 0 时限制最大高度，超出自动滚轮滚动
        layout::Style style {};
        std::move_only_function<void(std::string_view)> on_change {};
    };

    struct TextAreaState {
        std::string value {};
        std::string placeholder {};
        std::size_t caret { 0 };
        std::size_t anchor { 0 };
        bool disabled { false };
        bool wrap { true };
        bool caret_visible { false };
        bool dragging_sel { false };
        bool dragging_resize { false };
        ResizeMode resize { ResizeMode::Both };
        float min_width { 180.0f };
        float min_height { 88.0f };
        float max_width { 0.0f };
        float max_height { 0.0f };
        float drag_start_w { 0.0f };
        float drag_start_h { 0.0f };
        layout::Point drag_start_pos {};
        alib0::ecs::Entity scroll_root {};
        alib0::ecs::Entity text_entity {};
        alib0::ecs::Entity caret_entity {};
        alib0::ecs::Entity grip_entity {};
        std::move_only_function<void(std::string_view)> on_change {};
    };

    [[nodiscard]] layout::UINode* make_text_area(Context& ctx, layout::UINode* parent, TextAreaOptions opts = {});
    bool set_text_area_value(Context& ctx, layout::UINode* area, std::string value, bool notify = false);
    [[nodiscard]] std::string_view text_area_value(Context& ctx, const layout::UINode* area) noexcept;
    bool set_text_area_selection(Context& ctx, layout::UINode* area, std::size_t anchor, std::size_t caret);
    [[nodiscard]] std::pair<std::size_t, std::size_t> text_area_selection(Context& ctx, const layout::UINode* area) noexcept;
    bool set_text_area_resize(Context& ctx, layout::UINode* area, ResizeMode mode);

    /// 零开销多行文本框句柄包装（24 字节，与 UIHandle 等价）。
    class TextArea : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr TextArea(UIHandle h) noexcept : UIHandle(h) {}
        [[nodiscard]] inline bool valid() const noexcept { return get<TextAreaState>() != nullptr; }
        [[nodiscard]] inline explicit operator bool() const noexcept { return valid(); }
        [[nodiscard]] inline std::string_view value() const noexcept {
            return valid() ? text_area_value(*context(), raw()) : std::string_view{};
        }
        inline TextArea set_value(std::string v, bool notify = false) const {
            if (auto* n = raw()) (void)set_text_area_value(*context(), n, std::move(v), notify);
            return *this;
        }
        inline TextArea set_selection(std::size_t anchor, std::size_t caret) const {
            if (auto* n = raw()) (void)set_text_area_selection(*context(), n, anchor, caret);
            return *this;
        }
        [[nodiscard]] inline std::pair<std::size_t, std::size_t> selection() const noexcept {
            return valid() ? text_area_selection(*context(), raw()) : std::pair<std::size_t, std::size_t>{0, 0};
        }
        inline TextArea set_resize(ResizeMode mode) const {
            if (auto* n = raw()) (void)set_text_area_resize(*context(), n, mode);
            return *this;
        }
    };

    // ==================== Tabs ====================
    struct TabsOptions {
        std::size_t initial { 0 };
        layout::Style style {};
        std::move_only_function<void(std::size_t)> on_change {};
    };

    struct TabsState {
        std::size_t active { 0 };
        std::vector<layout::UINode*> buttons;
        std::vector<layout::UINode*> labels;
        std::vector<layout::UINode*> pages;
        std::move_only_function<void(std::size_t)> on_change {};
    };

    struct TabsHandle {
        layout::UINode* root { nullptr };
        layout::UINode* bar { nullptr };
        layout::UINode* content { nullptr };
        std::vector<layout::UINode*> pages;
    };

    [[nodiscard]] TabsHandle make_tabs(Context& ctx, layout::UINode* parent,
                                       std::span<const std::string_view> labels, TabsOptions opts = {});
    bool set_active_tab(Context& ctx, layout::UINode* tabs_root, std::size_t index, bool notify = false);
    [[nodiscard]] std::size_t active_tab(Context& ctx, const layout::UINode* tabs_root) noexcept;

    // ==================== ScrollView ====================
    /// 滚动条三态样式覆盖（未设置的字段自动回退 `Context::theme()`，确保悬停/拖拽后恢复一致样式）。
    struct ScrollbarStyle {
        std::optional<Color> track {};
        std::optional<Color> track_hover {};
        std::optional<Color> thumb {};
        std::optional<Color> thumb_hover {};
        std::optional<Color> thumb_drag {};
        float radius { 2.0f };
        float radius_hover { 4.0f };
        float track_radius { 6.0f };
        float width { 4.0f };
        float width_hover { 8.0f };
    };

    struct ScrollOptions {
        float wheel_step { 36.0f };
        float content_padding { 0.0f };
        float content_gap { 8.0f };
        bool show_scrollbar { true }; ///< 内容超出视口时默认自动显示滚动条（类似 CSS overflow: auto）；false 时关闭
        ScrollbarStyle scrollbar_style {};
        std::move_only_function<void(float)> on_scroll {}; ///< 滚动偏移变化回调（用户交互或 notify=true 时触发）
    };

    struct ScrollViewState {
        float offset_y { 0.0f };
        float wheel_step { 36.0f };
        alib0::ecs::Entity viewport {};
        alib0::ecs::Entity content {};
        alib0::ecs::Entity scrollbar {};
        alib0::ecs::Entity thumb {};
        bool bar_hovered { false };
        bool bar_dragging { false };
        float drag_grab_y { 0.0f };
        bool show_scrollbar { true };
        ScrollbarStyle scrollbar_style {};
        std::move_only_function<void(float)> on_scroll {};
    };

    struct ScrollViewHandle {
        layout::UINode* root { nullptr };
        layout::UINode* content { nullptr };
    };

    [[nodiscard]] ScrollViewHandle make_scroll_view(Context& ctx, layout::UINode* parent,
                                                    layout::Style style = {}, ScrollOptions opts = {});
    bool set_scroll_y(Context& ctx, layout::UINode* scroll_root, float y, bool notify = false);
    [[nodiscard]] float scroll_y(Context& ctx, const layout::UINode* scroll_root) noexcept;
    bool sync_scroll_view(Context& ctx, layout::UINode* scroll_root);
    bool set_show_scrollbar(Context& ctx, layout::UINode* scroll_root, bool show);
    bool set_scrollbar_style(Context& ctx, layout::UINode* scroll_root, ScrollbarStyle style);

    /// 零开销 ScrollView 句柄包装（24 字节，可平凡拷贝，与 UIHandle 等价）。
    /// 开箱内置滚轮（`CanScroll`）、键盘 `PageUp/PageDown/Home/End`（`CanKey`）、
    /// 滚动条悬停/点击/拖拽（`scrollbar()` 上的 `CanHover`/`CanDrag`）以及 `Context::update()` 自动同步；
    /// 如需覆盖默认交互，直接对根节点或 `scrollbar()` 调用 `set<CanScroll>(...)` 等即可。
    class ScrollView : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr ScrollView(UIHandle h) noexcept : UIHandle(h) {}
        [[nodiscard]] inline bool valid() const noexcept { return get<ScrollViewState>() != nullptr; }
        [[nodiscard]] inline explicit operator bool() const noexcept { return valid(); }

        [[nodiscard]] inline UIHandle content() const noexcept {
            auto* s = get<ScrollViewState>();
            return s ? UIHandle(context(), s->content) : UIHandle{};
        }
        [[nodiscard]] inline UIHandle viewport() const noexcept {
            auto* s = get<ScrollViewState>();
            return s ? UIHandle(context(), s->viewport) : UIHandle{};
        }
        [[nodiscard]] inline UIHandle scrollbar() const noexcept {
            auto* s = get<ScrollViewState>();
            return s ? UIHandle(context(), s->scrollbar) : UIHandle{};
        }
        [[nodiscard]] inline UIHandle thumb() const noexcept {
            auto* s = get<ScrollViewState>();
            return s ? UIHandle(context(), s->thumb) : UIHandle{};
        }
        [[nodiscard]] inline float y() const noexcept {
            auto* s = get<ScrollViewState>();
            return s ? s->offset_y : 0.0f;
        }
        [[nodiscard]] inline float max_y() const noexcept {
            auto* s = get<ScrollViewState>();
            auto* ctx = context();
            auto* vp = s && ctx ? ctx->resolve(s->viewport) : nullptr;
            auto* ct = s && ctx ? ctx->resolve(s->content) : nullptr;
            if (!vp || !ct) return 0.0f;
            const float diff = ct->box.height - vp->box.height;
            return diff > 0.0f ? diff : 0.0f;
        }
        inline ScrollView set_y(float value, bool notify = false) const {
            if (auto* n = raw()) (void)set_scroll_y(*context(), n, value, notify);
            return *this;
        }
        inline ScrollView scroll_by(float dy, bool notify = false) const {
            return set_y(y() + dy, notify);
        }
        inline ScrollView sync() const {
            if (auto* n = raw()) (void)sync_scroll_view(*context(), n);
            return *this;
        }
        inline ScrollView set_show_scrollbar(bool show) const {
            if (auto* n = raw()) (void)ui::set_show_scrollbar(*context(), n, show);
            return *this;
        }
        [[nodiscard]] inline bool show_scrollbar() const noexcept {
            auto* s = get<ScrollViewState>();
            return s && s->show_scrollbar;
        }
        inline ScrollView set_wheel_step(float step) const noexcept {
            if (auto* s = get<ScrollViewState>()) s->wheel_step = step;
            return *this;
        }
        [[nodiscard]] inline float wheel_step() const noexcept {
            auto* s = get<ScrollViewState>();
            return s ? s->wheel_step : 0.0f;
        }
        inline ScrollView on_scroll(std::move_only_function<void(float)> fn) const {
            if (auto* s = get<ScrollViewState>()) s->on_scroll = std::move(fn);
            return *this;
        }
        inline ScrollView set_scrollbar_style(ScrollbarStyle style) const {
            if (auto* n = raw()) (void)ui::set_scrollbar_style(*context(), n, style);
            return *this;
        }
    };

    static_assert(sizeof(ScrollView) == sizeof(UIHandle));
    static_assert(std::is_trivially_copyable_v<ScrollView>);

} // namespace aui0::ui

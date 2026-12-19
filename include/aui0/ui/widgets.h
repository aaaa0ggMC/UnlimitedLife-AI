#pragma once

#include <aui0/ui/context.h>
#include <aui0/ui/handle.h>

#include <cstddef>
#include <functional>
#include <optional>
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
        bool pending_ensure_caret { false };
        ResizeMode resize { ResizeMode::Both };
        float min_width { 180.0f };
        float min_height { 88.0f };
        float max_width { 0.0f };
        float max_height { 0.0f };
        float drag_start_w { 0.0f };
        float drag_start_h { 0.0f };
        float last_text_width { 0.0f };
        float last_vp_height { 0.0f };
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
    static_assert(sizeof(TextArea) == sizeof(UIHandle));
    static_assert(std::is_trivially_copyable_v<TextArea>);

    // ==================== RadioGroup (<input type="radio">) ====================
    struct RadioGroupOptions {
        std::size_t selected { 0 };
        bool horizontal { false };
        bool disabled { false };
        layout::Style style {};
        std::move_only_function<void(std::size_t)> on_change {};
    };

    struct RadioGroupState {
        std::size_t selected { 0 };
        bool disabled { false };
        std::vector<alib0::ecs::Entity> items {};
        std::vector<alib0::ecs::Entity> rings {};
        std::vector<alib0::ecs::Entity> dots {};
        std::move_only_function<void(std::size_t)> on_change {};
    };

    [[nodiscard]] layout::UINode* make_radio_group(Context& ctx, layout::UINode* parent,
                                                   std::span<const std::string_view> labels,
                                                   RadioGroupOptions opts = {});
    bool set_radio_index(Context& ctx, layout::UINode* group, std::size_t index, bool notify = false);
    [[nodiscard]] std::size_t radio_index(Context& ctx, const layout::UINode* group) noexcept;

    class RadioGroup : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr RadioGroup(UIHandle h) noexcept : UIHandle(h) {}
        [[nodiscard]] inline bool valid() const noexcept { return get<RadioGroupState>() != nullptr; }
        [[nodiscard]] inline explicit operator bool() const noexcept { return valid(); }
        [[nodiscard]] inline std::size_t index() const noexcept {
            return valid() ? radio_index(*context(), raw()) : 0u;
        }
        inline RadioGroup set_index(std::size_t idx, bool notify = false) const {
            if (auto* n = raw()) (void)set_radio_index(*context(), n, idx, notify);
            return *this;
        }
    };

    // ==================== Details (<details>/<summary>) ====================
    struct DetailsOptions {
        bool open { false };
        bool disabled { false };
        layout::Style style {};
        std::move_only_function<void(bool)> on_toggle {};
    };

    struct DetailsState {
        bool open { false };
        bool disabled { false };
        alib0::ecs::Entity header {};
        alib0::ecs::Entity chevron {};
        alib0::ecs::Entity label {};
        alib0::ecs::Entity body {};
        std::move_only_function<void(bool)> on_toggle {};
    };

    [[nodiscard]] layout::UINode* make_details(Context& ctx, layout::UINode* parent,
                                               std::string summary, DetailsOptions opts = {});
    bool set_details_open(Context& ctx, layout::UINode* details, bool open, bool notify = false);
    [[nodiscard]] bool is_details_open(Context& ctx, const layout::UINode* details) noexcept;
    [[nodiscard]] layout::UINode* details_content(Context& ctx, layout::UINode* details) noexcept;

    class Details : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr Details(UIHandle h) noexcept : UIHandle(h) {}
        [[nodiscard]] inline bool valid() const noexcept { return get<DetailsState>() != nullptr; }
        [[nodiscard]] inline explicit operator bool() const noexcept { return valid(); }
        [[nodiscard]] inline bool is_open() const noexcept { return valid() && is_details_open(*context(), raw()); }
        inline Details set_open(bool open, bool notify = false) const {
            if (auto* n = raw()) (void)set_details_open(*context(), n, open, notify);
            return *this;
        }
        inline Details toggle(bool notify = true) const { return set_open(!is_open(), notify); }
        [[nodiscard]] inline UIHandle content() const noexcept {
            auto* s = get<DetailsState>();
            return s ? UIHandle(context(), s->body) : UIHandle{};
        }
    };

    // ==================== NumberInput (<input type="number">) ====================
    struct NumberInputOptions {
        double value { 0.0 };
        double min { -1e9 };
        double max { 1e9 };
        double step { 1.0 };
        int precision { 0 };
        bool disabled { false };
        layout::Style style {};
        std::move_only_function<void(double)> on_change {};
    };

    struct NumberInputState {
        double value { 0.0 };
        double min { -1e9 };
        double max { 1e9 };
        double step { 1.0 };
        int precision { 0 };
        bool disabled { false };
        alib0::ecs::Entity value_text {};
        alib0::ecs::Entity dec_btn {};
        alib0::ecs::Entity inc_btn {};
        std::move_only_function<void(double)> on_change {};
    };

    [[nodiscard]] layout::UINode* make_number_input(Context& ctx, layout::UINode* parent,
                                                    NumberInputOptions opts = {});
    bool set_number_value(Context& ctx, layout::UINode* input, double value, bool notify = false);
    [[nodiscard]] double number_value(Context& ctx, const layout::UINode* input) noexcept;

    class NumberInput : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr NumberInput(UIHandle h) noexcept : UIHandle(h) {}
        [[nodiscard]] inline bool valid() const noexcept { return get<NumberInputState>() != nullptr; }
        [[nodiscard]] inline explicit operator bool() const noexcept { return valid(); }
        [[nodiscard]] inline double value() const noexcept {
            return valid() ? number_value(*context(), raw()) : 0.0;
        }
        inline NumberInput set_value(double v, bool notify = false) const {
            if (auto* n = raw()) (void)set_number_value(*context(), n, v, notify);
            return *this;
        }
    };

    // ==================== Select (<select>) ====================
    struct SelectOptions {
        std::size_t selected { 0 };
        std::string placeholder { "Select..." };
        std::size_t max_display_items { 6 }; ///< 最多同时展示条目数（超出自动启用 ScrollView 滚轮与滚动条；0 表示不限）
        bool disabled { false };
        layout::Style style {};
        std::move_only_function<void(std::size_t, std::string_view)> on_change {};
    };

    struct SelectState {
        std::vector<std::string> options {};
        std::size_t selected { 0 };
        std::string placeholder {};
        std::size_t max_display_items { 6 };
        bool open { false };
        bool disabled { false };
        bool pending_scroll_selected { false };
        alib0::ecs::Entity trigger {};
        alib0::ecs::Entity label {};
        alib0::ecs::Entity chevron {};
        alib0::ecs::Entity popup {};
        alib0::ecs::Entity scroll_root {};
        std::vector<alib0::ecs::Entity> option_nodes {};
        std::move_only_function<void(std::size_t, std::string_view)> on_change {};
    };

    [[nodiscard]] layout::UINode* make_select(Context& ctx, layout::UINode* parent,
                                              std::span<const std::string_view> options,
                                              SelectOptions opts = {});
    bool set_select_index(Context& ctx, layout::UINode* select, std::size_t index, bool notify = false);
    [[nodiscard]] std::size_t select_index(Context& ctx, const layout::UINode* select) noexcept;
    [[nodiscard]] std::string_view select_value(Context& ctx, const layout::UINode* select) noexcept;
    bool set_select_open(Context& ctx, layout::UINode* select, bool open);
    bool set_select_max_display_items(Context& ctx, layout::UINode* select, std::size_t count);

    class Select : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr Select(UIHandle h) noexcept : UIHandle(h) {}
        [[nodiscard]] inline bool valid() const noexcept { return get<SelectState>() != nullptr; }
        [[nodiscard]] inline explicit operator bool() const noexcept { return valid(); }
        [[nodiscard]] inline std::size_t index() const noexcept {
            return valid() ? select_index(*context(), raw()) : 0u;
        }
        [[nodiscard]] inline std::string_view value() const noexcept {
            return valid() ? select_value(*context(), raw()) : std::string_view{};
        }
        inline Select set_index(std::size_t idx, bool notify = false) const {
            if (auto* n = raw()) (void)set_select_index(*context(), n, idx, notify);
            return *this;
        }
        inline Select set_max_display_items(std::size_t count) const {
            if (auto* n = raw()) (void)set_select_max_display_items(*context(), n, count);
            return *this;
        }
        inline Select set_open(bool open) const {
            if (auto* n = raw()) (void)set_select_open(*context(), n, open);
            return *this;
        }
    };

    // ==================== Dialog (<dialog>) ====================
    struct DialogOptions {
        std::string title {};
        bool open { false };
        bool close_on_backdrop { true };
        float width { 420.0f };
        layout::Style style {};
        std::move_only_function<void()> on_close {};
    };

    struct DialogState {
        bool open { false };
        bool close_on_backdrop { true };
        alib0::ecs::Entity surface {};
        alib0::ecs::Entity card {};
        alib0::ecs::Entity title_node {};
        alib0::ecs::Entity body {};
        std::move_only_function<void()> on_close {};
    };

    [[nodiscard]] layout::UINode* make_dialog(Context& ctx, layout::UINode* parent, DialogOptions opts = {});
    bool set_dialog_open(Context& ctx, layout::UINode* dialog, bool open, bool notify = false);
    [[nodiscard]] bool is_dialog_open(Context& ctx, const layout::UINode* dialog) noexcept;
    [[nodiscard]] layout::UINode* dialog_content(Context& ctx, layout::UINode* dialog) noexcept;
    [[nodiscard]] layout::UINode* dialog_surface(Context& ctx, layout::UINode* dialog) noexcept;

    class Dialog : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr Dialog(UIHandle h) noexcept : UIHandle(h) {}
        [[nodiscard]] inline bool valid() const noexcept { return get<DialogState>() != nullptr; }
        [[nodiscard]] inline explicit operator bool() const noexcept { return valid(); }
        [[nodiscard]] inline bool is_open() const noexcept { return valid() && is_dialog_open(*context(), raw()); }
        inline Dialog set_open(bool open, bool notify = false) const {
            if (auto* n = raw()) (void)set_dialog_open(*context(), n, open, notify);
            return *this;
        }
        [[nodiscard]] inline UIHandle content() const noexcept {
            auto* s = get<DialogState>();
            return s ? UIHandle(context(), s->body) : UIHandle{};
        }
    };

    // ==================== Tooltip ====================
    struct TooltipOptions {
        Color background { Color::transparent() };
        Color text_color { Color::transparent() };
        float offset_y { -32.0f };
        double delay_sec { 0.45 }; ///< 悬停延迟显示时长（秒，类似 HTML title；<= 0 表示立即显示）
    };

    struct TooltipState {
        alib0::ecs::Entity bubble {};
        alib0::ecs::Entity label {};
        double delay_sec { 0.45 };
        std::optional<double> deadline_sec {};
    };

    /// 为任意节点附加悬停提示气泡（非悬停时隐藏、零重绘开销）。
    bool attach_tooltip(Context& ctx, layout::UINode* target, std::string text, TooltipOptions opts = {});

    static_assert(sizeof(RadioGroup) == sizeof(UIHandle) && std::is_trivially_copyable_v<RadioGroup>);
    static_assert(sizeof(Details) == sizeof(UIHandle) && std::is_trivially_copyable_v<Details>);
    static_assert(sizeof(NumberInput) == sizeof(UIHandle) && std::is_trivially_copyable_v<NumberInput>);
    static_assert(sizeof(Select) == sizeof(UIHandle) && std::is_trivially_copyable_v<Select>);
    static_assert(sizeof(Dialog) == sizeof(UIHandle) && std::is_trivially_copyable_v<Dialog>);

} // namespace aui0::ui

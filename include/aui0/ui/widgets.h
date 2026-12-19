#pragma once

#include <aui0/ui/context.h>
#include <aui0/ui/handle.h>

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace aui0::ui {
    template<class T>
    concept Numeric =
        (std::integral<std::remove_cvref_t<T>> || std::floating_point<std::remove_cvref_t<T>>) &&
        !std::same_as<std::remove_cvref_t<T>, bool>;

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
                                                 bool vertical, float thickness = 1.0f);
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

    struct DragBehaviorOptions {
        double value {};
        std::optional<double> min {}, max {};
        double speed {0.1};
        bool is_integral {}, disabled {};
        std::move_only_function<void(const alib0::Data&)> on_change {};
        std::move_only_function<void(UIHandle, const alib0::Data&, bool hovered, bool dragging)> on_visual_sync {};
    };
    struct SliderBehaviorOptions {
        double min {}, max {1}, value {}, step {};
        bool is_integral {}, disabled {};
        std::move_only_function<void(const alib0::Data&)> on_change {};
        std::move_only_function<void(UIHandle, const alib0::Data&, float ratio)> on_visual_sync {};
    };
    struct ToggleBehaviorOptions {
        bool value {}, disabled {};
        std::move_only_function<void(bool)> on_change {};
        std::move_only_function<void(UIHandle, bool checked, bool hovered)> on_visual_sync {};
    };
    bool attach_drag_behavior(Context&, layout::UINode*, DragBehaviorOptions = {});
    bool attach_slider_behavior(Context&, layout::UINode*, SliderBehaviorOptions = {});
    bool attach_toggle_behavior(Context&, layout::UINode*, ToggleBehaviorOptions = {});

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
        bool is_integral { false };
    };

    struct SliderState {
        float min { 0.0f }, max { 1.0f }, value { 0.0f }, step { 0.0f };
        bool disabled { false };
        Color accent { Color::transparent() };
        layout::UINode* track { nullptr };
        layout::UINode* fill { nullptr };
        layout::UINode* thumb { nullptr };
        std::move_only_function<void(float)> on_change {};
        bool is_integral { false };
    };

    [[nodiscard]] layout::UINode* make_slider(Context& ctx, layout::UINode* parent, SliderOptions opts = {});
    bool set_slider_value(Context& ctx, layout::UINode* slider, float value, bool notify = false);
    [[nodiscard]] float slider_value(Context& ctx, const layout::UINode* slider) noexcept;

    namespace detail {
        inline char ascii_lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }
        inline bool matches(std::string_view text, std::string_view query, bool prefix) {
            if (query.size() > text.size()) return false;
            auto equal = [](char a, char b) { return ascii_lower(a) == ascii_lower(b); };
            if (prefix) return std::equal(query.begin(), query.end(), text.begin(), equal);
            return query.empty() || std::search(text.begin(), text.end(), query.begin(), query.end(), equal) != text.end();
        }
    }

    template<Numeric T = float> struct SliderOptionsT {
        T min {}, max {1}, value {}, step {};
        bool disabled {};
        Color accent {Color::transparent()};
        layout::Style style {};
        std::move_only_function<void(T)> on_change {};
    };
    template<Numeric T = float> class Slider : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr Slider(UIHandle h) noexcept : UIHandle(h) {}
        UIHandle track() const noexcept { auto* s = get<SliderState>(); return s ? context()->handle(s->track) : UIHandle{}; }
        UIHandle fill() const noexcept { auto* s = get<SliderState>(); return s ? context()->handle(s->fill) : UIHandle{}; }
        UIHandle thumb() const noexcept { auto* s = get<SliderState>(); return s ? context()->handle(s->thumb) : UIHandle{}; }
        [[nodiscard]] T value() const noexcept {
            if (auto v = try_value<T>()) return *v;
            return raw() ? T(slider_value(*context(), raw())) : T{};
        }
        Slider set_value(T v, bool notify = false) const {
            if (auto* n = raw()) set_slider_value(*context(), n, float(v), notify);
            return *this;
        }
    };
    template<Numeric T> [[nodiscard]] Slider<T> make_slider(Context& c, layout::UINode* p, SliderOptionsT<T> o = {}) {
        SliderOptions opts{float(o.min), float(o.max), float(o.value), float(o.step), o.disabled, o.accent, o.style};
        opts.is_integral = std::integral<T>;
        if (o.on_change) opts.on_change = [fn = std::move(o.on_change)](float v) mutable { fn(T(v)); };
        return {&c, make_slider(c, p, std::move(opts))};
    }

    struct DragOptions {
        double value {}, speed {1};
        std::optional<double> min {}, max {};
        bool is_integral {}, disabled {};
        std::string format {}, prefix {};
        std::optional<Color> axis_color {};
        layout::Style style {};
        std::move_only_function<void(double)> on_change {}, on_submit {};
    };
    struct DragState : DragOptions {
        bool editing {}, pressed {}, moved {}, was_focused {};
        float start_x {};
        double initial {}, last_click {-1};
        UIHandle input {}, label {}, accent_bar {}, badge {}, fill {};
    };
    [[nodiscard]] layout::UINode* make_drag_raw(Context&, layout::UINode*, DragOptions = {});
    bool set_drag_value(Context&, layout::UINode*, double, bool notify = false);
    [[nodiscard]] double drag_value_double(Context&, const layout::UINode*) noexcept;
    [[nodiscard]] std::int64_t drag_value_int(Context&, const layout::UINode*) noexcept;

    template<Numeric T = float> struct DragOptionsT {
        T value {};
        double speed {1};
        std::optional<T> min {}, max {};
        bool disabled {};
        std::string format {}, prefix {};
        std::optional<Color> axis_color {};
        layout::Style style {};
        std::move_only_function<void(T)> on_change {}, on_submit {};
    };
    template<Numeric T = float> class Drag : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr Drag(UIHandle h) noexcept : UIHandle(h) {}
        UIHandle accent_bar() const noexcept { auto* s = get<DragState>(); return s ? s->accent_bar : UIHandle{}; }
        UIHandle badge() const noexcept { auto* s = get<DragState>(); return s ? s->badge : UIHandle{}; }
        UIHandle fill() const noexcept { auto* s = get<DragState>(); return s ? s->fill : UIHandle{}; }
        UIHandle label() const noexcept { auto* s = get<DragState>(); return s ? s->label : UIHandle{}; }
        UIHandle input() const noexcept { auto* s = get<DragState>(); return s ? s->input : UIHandle{}; }
        [[nodiscard]] T value() const noexcept { return value_or<T>(T{}); }
        Drag set_value(T v, bool notify = false) const {
            if (auto* n = raw()) set_drag_value(*context(), n, double(v), notify);
            return *this;
        }
    };
    template<Numeric T = float> [[nodiscard]] Drag<T> make_drag(Context& c, layout::UINode* p, DragOptionsT<T> o = {}) {
        DragOptions opts{double(o.value), o.speed, o.min, o.max, std::integral<T>, o.disabled,
                         std::move(o.format), std::move(o.prefix), o.axis_color, o.style};
        if (o.on_change) opts.on_change = [fn = std::move(o.on_change)](double v) mutable { fn(T(v)); };
        if (o.on_submit) opts.on_submit = [fn = std::move(o.on_submit)](double v) mutable { fn(T(v)); };
        return {&c, make_drag_raw(c, p, std::move(opts))};
    }

    template<Numeric T, std::size_t N> struct SliderNOptionsT {
        T min {}, max {1};
        std::array<T, N> value {};
        T step {};
        bool disabled {};
        Color accent {Color::transparent()};
        layout::Style style {};
        std::move_only_function<void(std::array<T, N>)> on_change {};
    };
    template<Numeric T, std::size_t N> struct DragNOptionsT {
        std::array<T, N> value {};
        double speed {1};
        std::optional<T> min {}, max {};
        bool disabled {};
        std::string format {};
        layout::Style style {};
        std::move_only_function<void(std::array<T, N>)> on_change {};
    };
    struct NumericChannels {
        std::array<UIHandle, 4> channels {};
        std::size_t count {};
        bool updating {};
        std::move_only_function<void()> on_change {};
    };
    struct SliderNState : NumericChannels {};
    struct DragNState : NumericChannels {};
    namespace detail {
        void sync_channels(UIHandle root, bool notify);
        template<Numeric T, std::size_t N, class State, class Child>
        class Channels : public UIHandle {
        public:
            using UIHandle::UIHandle;
            constexpr Channels(UIHandle h) noexcept : UIHandle(h) {}
            Child lane(std::size_t i) const noexcept {
                auto* s = get<State>();
                return Child(s && i < N && i < s->count ? s->channels[i] : UIHandle{});
            }
            [[nodiscard]] std::array<T, N> value() const noexcept {
                std::array<T, N> out{};
                auto* a = data() ? data()->try_array() : nullptr;
                if (a && a->size() == N)
                    for (std::size_t i = 0; i < N; ++i) out[i] = (*a)[i].try_to<T>().value_or(T{});
                return out;
            }
            Channels set_value(std::array<T, N> v, bool notify = false) const {
                auto* s = get<State>();
                if (!s || s->count != N) return *this;
                s->updating = true;
                try {
                    for (std::size_t i = 0; i < N; ++i) Child(s->channels[i]).set_value(v[i]);
                } catch (...) { s->updating = false; throw; }
                s->updating = false;
                sync_channels(*this, notify);
                return *this;
            }
        };
        template<class State, class Wrapper, class Options, class Factory>
        Wrapper make_channels(Context& c, layout::UINode* p, Options& o, Factory factory) {
            o.style.mode = layout::Mode::Row;
            o.style.gap = 4;
            o.style.align = layout::Align::Center;
            if (o.style.height == layout::Length{}) o.style.height = layout::Length::px(30);
            if (o.style.width == layout::Length{}) o.style.width = layout::Length::fill();
            Wrapper root{&c, c.create(p, o.style)};
            if (!root) return {};
            State s;
            s.count = o.value.size();
            for (std::size_t i = 0; i < s.count; ++i) {
                s.channels[i] = factory(root, i, std::string(1, "XYZW"[i]));
                if (!s.channels[i]) { root.remove(); return {}; }
            }
            if (o.on_change) s.on_change = [root, fn = std::move(o.on_change)]() mutable { fn(root.value()); };
            root.template attach<State>(std::move(s));
            root.set_class(std::same_as<State, DragNState> ? "aui-drag-group" : "aui-slider-group", true);
            sync_channels(root, false);
            return root;
        }
    }
    template<Numeric T, std::size_t N> requires (N >= 2 && N <= 4)
    class SliderN : public detail::Channels<T, N, SliderNState, Slider<T>> {
    public: using detail::Channels<T, N, SliderNState, Slider<T>>::Channels;
    };
    template<Numeric T, std::size_t N> requires (N >= 2 && N <= 4)
    class DragN : public detail::Channels<T, N, DragNState, Drag<T>> {
    public: using detail::Channels<T, N, DragNState, Drag<T>>::Channels;
    };
    template<Numeric T, std::size_t N>
    [[nodiscard]] SliderN<T,N> make_slider_n(Context& c, layout::UINode* p, SliderNOptionsT<T,N> o = {}) {
        return detail::make_channels<SliderNState, SliderN<T,N>>(c, p, o, [&](UIHandle h, std::size_t i, std::string axis) {
            (void)h.create_text(std::move(axis));
            return make_slider<T>(c, h, {o.min, o.max, o.value[i], o.step, o.disabled, o.accent});
        });
    }
    template<Numeric T, std::size_t N>
    [[nodiscard]] DragN<T,N> make_drag_n(Context& c, layout::UINode* p, DragNOptionsT<T,N> o = {}) {
        return detail::make_channels<DragNState, DragN<T,N>>(c, p, o, [&](UIHandle h, std::size_t i, std::string axis) {
            const auto& t = c.theme();
            const Color colors[]{t.axis_x, t.axis_y, t.axis_z, t.axis_w};
            return make_drag<T>(c, h, {o.value[i], o.speed, o.min, o.max, o.disabled, o.format, std::move(axis), colors[i]});
        });
    }
    static_assert(sizeof(Drag<float>) == sizeof(UIHandle) && std::is_trivially_copyable_v<Drag<float>>);
    static_assert(sizeof(Slider<float>) == sizeof(UIHandle) && std::is_trivially_copyable_v<Slider<float>>);
    static_assert(sizeof(DragN<float, 4>) == sizeof(UIHandle) && std::is_trivially_copyable_v<DragN<float, 4>>);
    static_assert(sizeof(SliderN<float, 4>) == sizeof(UIHandle) && std::is_trivially_copyable_v<SliderN<float, 4>>);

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

    enum class ComboBoxFilterMode : std::uint8_t { Contains = 0, Prefix = 1, None = 2 };
    struct ComboBoxOptions {
        std::string value {}, placeholder {};
        std::vector<std::string> options {};
        std::size_t max_display_items {6};
        ComboBoxFilterMode filter {ComboBoxFilterMode::Contains};
        bool disabled {};
        layout::Style style {};
        std::move_only_function<void(std::string_view)> on_change {}, on_submit {};
    };
    struct ComboBoxState : ComboBoxOptions {
        UIHandle input {}, content {}, button {};
        alib0::ecs::Entity popup {}, scroll_root {};
        std::vector<alib0::ecs::Entity> option_nodes {};
        std::vector<std::size_t> filtered {};
        std::size_t highlighted {std::string::npos};
        bool open {}, pending_scroll_selected {};
    };
    bool set_combo_box_value(Context&, layout::UINode*, std::string, bool notify = false);
    [[nodiscard]] std::string_view combo_box_value(Context&, const layout::UINode*) noexcept;
    bool set_combo_box_options(Context&, layout::UINode*, std::span<const std::string_view>);
    bool set_combo_box_open(Context&, layout::UINode*, bool);
    class ComboBox : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr ComboBox(UIHandle h) noexcept : UIHandle(h) {}
        UIHandle input() const noexcept { auto* s = get<ComboBoxState>(); return s ? s->input : UIHandle{}; }
        UIHandle button() const noexcept { auto* s = get<ComboBoxState>(); return s ? s->button : UIHandle{}; }
        UIHandle popup() const noexcept { auto* s = get<ComboBoxState>(); return s ? context()->handle(s->popup) : UIHandle{}; }
        [[nodiscard]] std::string_view value() const noexcept { return value_or<std::string_view>({}); }
        ComboBox set_value(std::string v, bool notify = false) const {
            if (auto* n = raw()) set_combo_box_value(*context(), n, std::move(v), notify);
            return *this;
        }
        ComboBox set_options(std::span<const std::string_view> options) const {
            if (auto* n = raw()) set_combo_box_options(*context(), n, options);
            return *this;
        }
        ComboBox set_open(bool open) const {
            if (auto* n = raw()) set_combo_box_open(*context(), n, open);
            return *this;
        }
    };
    [[nodiscard]] ComboBox make_combo_box(Context&, layout::UINode*, ComboBoxOptions = {});
    [[nodiscard]] ComboBox make_combo_box(Context&, layout::UINode*, std::span<const std::string_view>, ComboBoxOptions = {});
    static_assert(sizeof(ComboBox) == sizeof(UIHandle) && std::is_trivially_copyable_v<ComboBox>);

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
        std::string typeahead_query {};
        double typeahead_deadline { 0.0 };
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

#include <aui0/ui/widgets_imgui.h>

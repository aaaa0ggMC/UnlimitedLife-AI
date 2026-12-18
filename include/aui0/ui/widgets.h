#pragma once

#include <aui0/ui/context.h>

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
        std::size_t caret { 0 }; ///< UTF-8 字节偏移（始终落在码点边界）
        bool disabled { false };
        bool caret_visible { false };
        layout::UINode* text_node { nullptr };
        layout::UINode* caret_node { nullptr };
        std::move_only_function<void(std::string_view)> on_change {};
        std::move_only_function<void(std::string_view)> on_submit {};
    };

    [[nodiscard]] layout::UINode* make_text_input(Context& ctx, layout::UINode* parent, TextInputOptions opts = {});
    bool set_input_text(Context& ctx, layout::UINode* input, std::string value, bool notify = false);
    [[nodiscard]] std::string_view input_text(Context& ctx, const layout::UINode* input) noexcept;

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
    struct ScrollOptions {
        float wheel_step { 36.0f };
        float content_padding { 0.0f };
        float content_gap { 8.0f };
    };

    struct ScrollViewState {
        float offset_y { 0.0f };
        float wheel_step { 36.0f };
        layout::UINode* viewport { nullptr };
        layout::UINode* content { nullptr };
        layout::UINode* scrollbar { nullptr };
        layout::UINode* thumb { nullptr };
        bool bar_hovered { false };
        bool bar_dragging { false };
        float drag_grab_y { 0.0f };
    };

    struct ScrollViewHandle {
        layout::UINode* root { nullptr };
        layout::UINode* content { nullptr };
    };

    [[nodiscard]] ScrollViewHandle make_scroll_view(Context& ctx, layout::UINode* parent,
                                                    layout::Style style = {}, ScrollOptions opts = {});
    bool set_scroll_y(Context& ctx, layout::UINode* scroll_root, float y);
    [[nodiscard]] float scroll_y(Context& ctx, const layout::UINode* scroll_root) noexcept;

} // namespace aui0::ui

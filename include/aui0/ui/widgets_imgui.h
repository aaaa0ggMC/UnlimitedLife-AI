#pragma once

#include <aui0/ui/handle.h>
#include <array>
#include <span>
#include <vector>

namespace aui0::ui {
    enum class SeparatorOrientation : std::uint8_t { Horizontal = 0, Vertical = 1 };
    struct SeparatorOptions {
        std::string label {};
        SeparatorOrientation orientation {SeparatorOrientation::Horizontal};
        float thickness {1};
        Color color {Color::transparent()};
        layout::Style style {};
    };
    [[nodiscard]] layout::UINode* make_separator(Context&, layout::UINode*, SeparatorOptions = {});

    struct ListBoxOptions {
        std::size_t selected {std::string::npos};
        bool multi_select {};
        float height {160};
        bool disabled {};
        layout::Style style {};
        std::move_only_function<void(std::size_t, std::string_view)> on_change {};
        std::move_only_function<void(std::span<const std::size_t>)> on_multi_change {};
    };
    struct ListBoxState : ListBoxOptions {
        std::vector<std::string> items {};
        std::vector<UIHandle> rows {};
        std::vector<std::size_t> indices {};
        std::size_t cursor {std::string::npos};
    };
    bool set_list_box_selected(Context&, layout::UINode*, std::size_t, bool notify = false);
    std::size_t list_box_selected(Context&, const layout::UINode*) noexcept;
    bool set_list_box_items(Context&, layout::UINode*, std::span<const std::string_view>);
    std::span<const std::size_t> list_box_selected_indices(Context&, const layout::UINode*) noexcept;
    class ListBox : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr ListBox(UIHandle h) noexcept : UIHandle(h) {}
        UIHandle scroll() const noexcept { return get<ListBoxState>() ? UIHandle(*this) : UIHandle{}; }
        UIHandle row(std::size_t i) const noexcept {
            auto* s = get<ListBoxState>();
            return s && i < s->rows.size() ? s->rows[i] : UIHandle{};
        }
        std::size_t selected() const noexcept { return valid() ? list_box_selected(*context(), raw()) : std::string::npos; }
        std::span<const std::size_t> selected_indices() const noexcept {
            if (valid()) return list_box_selected_indices(*context(), raw());
            return {};
        }
        ListBox set_selected(std::size_t i, bool notify = false) const {
            if (valid()) set_list_box_selected(*context(), raw(), i, notify);
            return *this;
        }
        ListBox set_items(std::span<const std::string_view> items) const {
            if (valid()) set_list_box_items(*context(), raw(), items);
            return *this;
        }
    };
    [[nodiscard]] ListBox make_list_box(Context&, layout::UINode*, std::span<const std::string_view>, ListBoxOptions = {});

    struct TreeNodeOptions {
        bool open {}, leaf {}, selected {};
        float indent {16};
        bool disabled {};
        layout::Style style {};
        std::move_only_function<void(bool)> on_toggle {};
        std::move_only_function<void()> on_select {};
    };
    struct TreeNodeState : TreeNodeOptions {
        UIHandle header {}, arrow {}, body {}, label {};
    };
    bool set_tree_node_open(Context&, layout::UINode*, bool, bool notify = false);
    bool is_tree_node_open(Context&, const layout::UINode*) noexcept;
    bool set_tree_node_selected(Context&, layout::UINode*, bool, bool notify = false);
    layout::UINode* tree_node_content(Context&, const layout::UINode*) noexcept;
    class TreeNode : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr TreeNode(UIHandle h) noexcept : UIHandle(h) {}
        UIHandle header() const noexcept { auto* s = get<TreeNodeState>(); return s ? s->header : UIHandle{}; }
        UIHandle arrow() const noexcept { auto* s = get<TreeNodeState>(); return s ? s->arrow : UIHandle{}; }
        UIHandle label() const noexcept { auto* s = get<TreeNodeState>(); return s ? s->label : UIHandle{}; }
        bool open() const noexcept { return valid() && is_tree_node_open(*context(), raw()); }
        bool is_open() const noexcept { return open(); }
        TreeNode toggle(bool notify = true) const { return set_open(!open(), notify); }
        bool selected() const noexcept { auto* s = get<TreeNodeState>(); return s && s->selected; }
        UIHandle content() const noexcept { auto* s = get<TreeNodeState>(); return s ? s->body : UIHandle{}; }
        UIHandle create(layout::Style style = {}) const { return content().create(style); }
        UIHandle create_panel(layout::Style style = {}, Visual visual = {}) const {
            return content().create_panel(style, visual);
        }
        UIHandle create_text(std::string text, layout::Style style = {}, Text props = {}) const {
            return content().create_text(std::move(text), style, std::move(props));
        }
        TreeNode set_open(bool v, bool notify = false) const {
            if (valid()) set_tree_node_open(*context(), raw(), v, notify);
            return *this;
        }
        TreeNode set_selected(bool v, bool notify = false) const {
            if (valid()) set_tree_node_selected(*context(), raw(), v, notify);
            return *this;
        }
    };
    [[nodiscard]] TreeNode make_tree_node(Context&, layout::UINode*, std::string, TreeNodeOptions = {});

    struct ColorEditOptions {
        Color value {Color::rgba(64, 140, 242, 255)};
        bool alpha {true}, disabled {};
        layout::Style style {};
        std::move_only_function<void(Color)> on_change {};
    };
    struct ColorEditState : ColorEditOptions {
        UIHandle preview {}, input {};
        alib0::ecs::Entity popup {};
        std::array<UIHandle, 4> sliders {}, drags {};
        std::array<float, 4> hsva {};
    };
    bool set_color_edit_value(Context&, layout::UINode*, Color, bool notify = false);
    Color color_edit_value(Context&, const layout::UINode*) noexcept;
    bool set_color_edit_open(Context&, layout::UINode*, bool);
    class ColorEdit : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr ColorEdit(UIHandle h) noexcept : UIHandle(h) {}
        UIHandle swatch() const noexcept { auto* s = get<ColorEditState>(); return s ? s->preview : UIHandle{}; }
        UIHandle hex_input() const noexcept { auto* s = get<ColorEditState>(); return s ? s->input : UIHandle{}; }
        UIHandle popup() const noexcept { auto* s = get<ColorEditState>(); return s ? context()->handle(s->popup) : UIHandle{}; }
        Color value() const noexcept { return valid() ? color_edit_value(*context(), raw()) : Color{}; }
        ColorEdit set_value(Color v, bool notify = false) const {
            if (valid()) set_color_edit_value(*context(), raw(), v, notify);
            return *this;
        }
        ColorEdit set_open(bool v) const {
            if (valid()) set_color_edit_open(*context(), raw(), v);
            return *this;
        }
        bool open() const noexcept { auto* s = get<ColorEditState>(); return s && context()->overlay_open(s->popup); }
        bool is_open() const noexcept { return open(); }
    };
    [[nodiscard]] ColorEdit make_color_edit(Context&, layout::UINode*, ColorEditOptions = {});

    struct MenuItemSpec {
        std::string label {}, shortcut {};
        bool separator {}, checkable {}, checked {}, disabled {};
        std::move_only_function<void()> on_click {};
        std::move_only_function<void(bool)> on_toggle {};
    };
    struct MenuSpec {
        std::string title {};
        std::vector<MenuItemSpec> items {};
    };
    struct MenuBarOptions { layout::Style style {}; };
    struct MenuBarState { std::vector<UIHandle> popups {}; };
    class MenuBar : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr MenuBar(UIHandle h) noexcept : UIHandle(h) {}
        MenuBar close() const;
    };
    [[nodiscard]] MenuBar make_menu_bar(Context&, layout::UINode*, std::vector<MenuSpec>, MenuBarOptions = {});
    bool attach_context_menu(Context&, layout::UINode*, std::vector<MenuItemSpec>);

    struct TableColumn {
        std::string title {};
        float width {};
        bool sortable {true};
        layout::Align align {layout::Align::Start};
    };
    struct TableOptions {
        float max_height {240};
        bool striped {true}, bordered {true};
        layout::Style style {};
        std::move_only_function<void(std::size_t, bool)> on_sort {};
    };
    struct TableState : TableOptions {
        std::vector<TableColumn> columns {};
        std::vector<UIHandle> headers {};
        UIHandle scroll {}, body {};
        std::vector<std::vector<std::string>> rows {};
        std::size_t sort_column {std::string::npos};
        bool ascending {true};
    };
    bool table_add_row(Context&, layout::UINode*, std::span<const std::string_view>);
    bool table_clear_rows(Context&, layout::UINode*);
    bool table_sort_by(Context&, layout::UINode*, std::size_t, bool ascending = true);
    class Table : public UIHandle {
    public:
        using UIHandle::UIHandle;
        constexpr Table(UIHandle h) noexcept : UIHandle(h) {}
        UIHandle header(std::size_t col) const noexcept {
            auto* s = get<TableState>();
            return s && col < s->headers.size() ? s->headers[col] : UIHandle{};
        }
        UIHandle scroll() const noexcept { auto* s = get<TableState>(); return s ? s->scroll : UIHandle{}; }
        Table add_row(std::span<const std::string_view> cells) const {
            if (valid()) table_add_row(*context(), raw(), cells);
            return *this;
        }
        Table clear_rows() const { if (valid()) table_clear_rows(*context(), raw()); return *this; }
        Table sort_by(std::size_t col, bool asc = true) const {
            if (valid()) table_sort_by(*context(), raw(), col, asc);
            return *this;
        }
    };
    [[nodiscard]] Table make_table(Context&, layout::UINode*, std::vector<TableColumn>, TableOptions = {});

    static_assert(sizeof(ListBox) == sizeof(UIHandle) && std::is_trivially_copyable_v<ListBox>);
    static_assert(sizeof(TreeNode) == sizeof(UIHandle) && std::is_trivially_copyable_v<TreeNode>);
    static_assert(sizeof(ColorEdit) == sizeof(UIHandle) && std::is_trivially_copyable_v<ColorEdit>);
    static_assert(sizeof(MenuBar) == sizeof(UIHandle) && std::is_trivially_copyable_v<MenuBar>);
    static_assert(sizeof(Table) == sizeof(UIHandle) && std::is_trivially_copyable_v<Table>);
} // namespace aui0::ui

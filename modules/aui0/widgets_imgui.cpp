#include <aui0/ui/widgets.h>
#include <aui0/ui/svg.h>

#include <charconv>
#include <cmath>
#include <format>

namespace aui0::ui {
    using namespace layout;
    using alib0::ecs::Entity;
    using L = Length;

    namespace {
        constexpr auto none = std::string::npos;
        constexpr float row_height = 30;

        // User callbacks may replace themselves, relocate the pool or remove the whole subtree.
        template<class State, class Base, class F, class... Args>
        void notify(UIHandle h, F Base::*slot, Args... args) {
            auto* s = h.get<State>();
            if (!s || !(s->*slot)) return;
            auto fn = std::move(s->*slot);
            auto restore = [&] {
                if (auto* current = h.get<State>(); current && !(current->*slot)) current->*slot = std::move(fn);
            };
            try { fn(args...); }
            catch (...) { restore(); throw; }
            restore();
        }

        Style row(Style style = {}) {
            style.mode = Mode::Row;
            style.align = Align::Center;
            if (style.width == L{}) style.width = L::fill();
            if (style.height == L{}) style.height = L::px(row_height);
            return style;
        }

        UIHandle label(Context& c, UINode* p, std::string text, Style style = {}, Color color = Color::transparent(),
                       TextAlign align = TextAlign::Start) {
            return c.handle(c.create_text(p, std::move(text), style,
                {.color = color.empty() ? c.theme().text : color, .scale = c.theme().scale_body,
                 .align = align, .wrap = false}));
        }

        void highlight(UIHandle h, bool selected) {
            auto* hover = h.get<CanHover>();
            const auto& t = h.context()->theme();
            h.set_visual({.background = selected ? t.primary_active :
                          hover && hover->hovered ? t.control_hover : Color::transparent(), .radius = 3});
        }

        void select_list(ListBox h, std::size_t i, bool toggle, bool emit, bool retain = false) {
            auto& c = *h.context();
            auto& s = *h.get<ListBoxState>();
            auto& indices = s.indices;
            const bool changed = toggle || indices.size() != (i == none ? 0u : 1u) || s.selected != i;
            if (retain && !indices.empty()) {
                indices.erase(std::ranges::lower_bound(indices, s.items.size()), indices.end());
            } else if (toggle) {
                auto it = std::ranges::lower_bound(indices, i);
                if (it != indices.end() && *it == i) indices.erase(it);
                else indices.insert(it, i);
            } else {
                indices.clear();
                if (i != none) indices.push_back(i);
            }
            s.cursor = i;
            s.selected = indices.empty() ? none : indices.front();
            auto* data = h.ensure_data();
            if (s.multi_select) {
                auto& values = data->set_array();
                values.clear();
                for (auto index : indices) values.emplace_back(std::int64_t(index));
            } else *data = i == none ? std::int64_t(-1) : std::int64_t(i);
            auto it = indices.begin();
            for (std::size_t j = 0; j < s.rows.size(); ++j) {
                const bool selected = it != indices.end() && *it == j;
                highlight(s.rows[j], selected);
                if (selected) ++it;
            }
            if (i != none) {
                const float top = float(i) * row_height, y = scroll_y(c, h), height = h.raw()->box.height;
                if (top < y) set_scroll_y(c, h, top);
                else if (top + row_height > y + height) set_scroll_y(c, h, top + row_height - height);
            }
            if (!emit || !changed) return;
            if (s.multi_select) notify<ListBoxState>(h, &ListBoxState::on_multi_change, indices);
            else notify<ListBoxState>(h, &ListBoxState::on_change, i, i == none ? std::string{} : s.items[i]);
        }
    }

    UINode* make_separator(Context& c, UINode* p, SeparatorOptions o) {
        auto& style = o.style;
        const auto thickness = L::px(std::max(1.f, o.thickness));
        const Visual line{.background = o.color.empty() ? c.theme().separator : o.color};
        const bool vertical = o.orientation == SeparatorOrientation::Vertical;
        if (vertical || o.label.empty()) {
            if (style.width == L{}) style.width = vertical ? thickness : L::fill();
            if (style.height == L{}) style.height = vertical ? L::fill() : thickness;
            return c.create_panel(p, style, line);
        }
        if (!style.gap) style.gap = 8;
        auto* n = c.create(p, row(style));
        if (!n) return nullptr;
        (void)c.create_panel(n, {.width = L::px(16), .height = thickness}, line);
        label(c, n, std::move(o.label));
        (void)c.create_panel(n, {.width = L::fill(), .height = thickness}, line);
        return n;
    }

    ListBox make_list_box(Context& c, UINode* p, std::span<const std::string_view> items, ListBoxOptions o) {
        if (o.style.width == L{}) o.style.width = L::fill();
        if (o.style.height == L{}) o.style.height = L::px(o.height);
        auto [n, content] = make_scroll_view(c, p, o.style, {.content_gap = 0});
        if (!content) return {};
        ListBox h = c.handle(n);
        c.set_visual(n, {c.theme().surface, c.theme().control_border, 1, 4});
        c.attach<CanTab>(n, CanTab{.enabled = !o.disabled});
        h.get<CanFocus>()->enabled = !o.disabled;
        auto* key = h.get<CanKey>();
        key->enabled = !o.disabled;
        key->on_key = [h, fallback = std::move(key->on_key)](Entity e, Key k, Modifiers m) mutable {
            auto* s = h.get<ListBoxState>();
            if (!s || s->items.empty()) return false;
            auto i = s->cursor, last = s->items.size() - 1;
            switch (k) {
            case Key::Home: i = 0; break;
            case Key::End: i = last; break;
            case Key::Up: i = i == none ? last : i ? i - 1 : 0; break;
            case Key::Down: i = i == none ? 0 : std::min(last, i + 1); break;
            default: return fallback && fallback(e, k, m);
            }
            select_list(h, i, false, true);
            return true;
        };
        c.attach<ListBoxState>(n, ListBoxState{std::move(o)});
        c.set_class(n, "aui-listbox", true);
        set_list_box_items(c, n, items);
        return h;
    }

    bool set_list_box_items(Context& c, UINode* n, std::span<const std::string_view> items) {
        ListBox h = c.handle(n);
        if (!h.get<ListBoxState>()) return false;
        std::vector<std::string> copy(items.begin(), items.end());
        c.clear_children(n);
        auto* s = h.get<ListBoxState>();
        if (!s) return false;
        s->items = std::move(copy);
        s->rows.clear();
        for (std::size_t i = 0; i < s->items.size(); ++i) {
            auto* r = c.create(c.content_node(n), row({.padding = {0, 8}}));
            s->rows.push_back(c.handle(r));
            label(c, r, s->items[i], {}, s->disabled ? c.theme().text_disabled : c.theme().text);
            c.attach<CanClick>(r, CanClick{[h, i](Entity, Point) {
                select_list(h, i, h.get<ListBoxState>()->multi_select && has_mod(h.context()->modifiers(), Modifiers::Control), true);
            }, !s->disabled});
            c.attach<CanHover>(r, CanHover{[h, i](Entity, bool) {
                auto* state = h.get<ListBoxState>();
                if (state && i < state->rows.size()) highlight(state->rows[i], std::ranges::binary_search(state->indices, i));
            }, !s->disabled});
        }
        select_list(h, s->selected < items.size() ? s->selected : none, false, false, s->multi_select);
        for (auto item : s->rows) item.set_class("aui-listbox-item", true);
        return true;
    }

    bool set_list_box_selected(Context& c, UINode* n, std::size_t i, bool emit) {
        auto* s = c.get<ListBoxState>(n);
        if (!s || (i != none && i >= s->items.size())) return false;
        select_list(c.handle(n), i, false, emit);
        return true;
    }

    std::size_t list_box_selected(Context& c, const UINode* n) noexcept {
        auto* s = c.get<ListBoxState>(n);
        return s ? s->selected : none;
    }

    std::span<const std::size_t> list_box_selected_indices(Context& c, const UINode* n) noexcept {
        if (auto* s = c.get<ListBoxState>(n)) return s->indices;
        return {};
    }

    TreeNode make_tree_node(Context& c, UINode* p, std::string text, TreeNodeOptions o) {
        o.style.mode = Mode::Column;
        if (o.style.width == L{}) o.style.width = L::fill();
        if (o.leaf) o.open = false;
        TreeNode h = c.handle(c.create(c.content_node(p), o.style));
        if (!h) return {};
        auto header = c.handle(c.create(h, row({.padding = {0, 5}, .gap = 4})));
        auto arrow = c.handle(c.create(header, {.width = L::px(14), .height = L::px(14),
            .rotation = o.open ? 90.f : 0.f, .hidden = o.leaf}));
        c.attach<VectorCanvas>(arrow, svg::from_path("M9 6l6 6-6 6", {
            .color = c.theme().text_muted, .stroke_width = 2.0f, .target_size = 14.f}));
        auto title = label(c, header, std::move(text), {}, o.disabled ? c.theme().text_disabled : c.theme().text);
        auto body = h.UIHandle::create({.mode = Mode::Column, .width = L::fill(), .padding = {0, 0, 0, o.indent}, .hidden = !o.open});
        c.attach<TextSlot>(h, TextSlot{title.entity()});
        c.attach<ContentSlot>(h, ContentSlot{body.entity()});
        const bool enabled = !o.disabled;
        highlight(header, o.selected);
        c.attach<TreeNodeState>(h, TreeNodeState{std::move(o), header, arrow, body, title});
        c.attach<CanTab>(h, CanTab{.enabled = enabled});
        c.attach<CanFocus>(h, CanFocus{.enabled = enabled});
        auto activate = [h] {
            h.set_selected(true);
            notify<TreeNodeState>(h, &TreeNodeState::on_select);
            h.set_open(!h.open(), true);
        };
        c.attach<CanClick>(header, CanClick{[activate](Entity, Point) { activate(); }, enabled});
        c.attach<CanHover>(header, CanHover{[h, header](Entity, bool) { highlight(header, h.selected()); }, enabled});
        h.set_class("aui-tree-node", true);
        header.set_class("aui-tree-header", true);
        arrow.set_class("aui-tree-arrow", true);
        title.set_class("aui-tree-label", true);
        body.set_class("aui-tree-body", true);
        c.attach<CanKey>(h, CanKey{.on_key = [h, activate](Entity, Key key, Modifiers) {
            if (key == Key::Left || key == Key::Right) h.set_open(key == Key::Right, true);
            else if (key == Key::Enter || key == Key::Space) activate();
            else return false;
            return true;
        }, .enabled = enabled});
        return h;
    }

    bool set_tree_node_open(Context& c, UINode* n, bool open, bool emit) {
        auto* s = c.get<TreeNodeState>(n);
        if (!s || s->leaf) return false;
        if (std::exchange(s->open, open) == open) return true;
        auto h = c.handle(n);
        if (auto* arrow_node = s->arrow.raw()) anim::to(c, arrow_node, AnimProp::Rotation, open ? 90.f : 0.f, .14);
        s->body.set_visible(open);
        if (emit) notify<TreeNodeState>(h, &TreeNodeState::on_toggle, open);
        return true;
    }

    bool is_tree_node_open(Context& c, const UINode* n) noexcept {
        auto* s = c.get<TreeNodeState>(n);
        return s && s->open;
    }

    bool set_tree_node_selected(Context& c, UINode* n, bool selected, bool emit) {
        auto* s = c.get<TreeNodeState>(n);
        if (!s) return false;
        if (selected) {
            UINode* top = n;
            while (top->parent) {
                UINode* p = top->parent;
                if (c.get<TreeNodeState>(p)) { top = p; continue; }
                if (p->parent && c.get<TreeNodeState>(p->parent)) { top = p->parent; continue; }
                break;
            }
            if (UINode* scope = top->parent) {
                std::vector<UINode*> stack{scope};
                while (!stack.empty()) {
                    UINode* cur = stack.back();
                    stack.pop_back();
                    if (cur != n) {
                        if (auto* other = c.get<TreeNodeState>(cur); other && other->selected) {
                            other->selected = false;
                            highlight(other->header, false);
                        }
                    }
                    for (UINode* child : cur->next_layer) stack.push_back(child);
                }
            }
        }
        const bool changed = std::exchange(s->selected, selected) != selected;
        highlight(s->header, selected);
        if (emit && changed && selected) notify<TreeNodeState>(c.handle(n), &TreeNodeState::on_select);
        return true;
    }

    UINode* tree_node_content(Context& c, const UINode* n) noexcept {
        auto* s = c.get<TreeNodeState>(n);
        return s ? s->body.raw() : nullptr;
    }

    namespace {
        UIHandle popup(Context& c, UINode* owner, Entity anchor, float width, float padding) {
            auto* surface = c.create_overlay(owner, {.kind = OverlayKind::Popup, .anchor = anchor,
                .side = OverlaySide::BelowStart, .gap = 0, .light_dismiss = true, .escape = true},
                {.mode = Mode::Column, .width = L::px(width), .padding = padding, .gap = 3});
            c.set_visual(surface, {c.theme().card, c.theme().control_border, 1, c.theme().radius_sm});
            return c.handle(surface);
        }

        // Keep hue when desaturating, and hue/saturation at black. Slider edits retain
        // their full precision instead of round-tripping through quantized RGB.
        void to_hsv(Color v, std::array<float, 4>& hsv) {
            const float r = v.r, g = v.g, b = v.b;
            const float mx = std::max({r,g,b}), d = mx - std::min({r,g,b});
            if (d > 0) {
                float h = mx == r ? (g-b)/d : mx == g ? 2+(b-r)/d : 4+(r-g)/d;
                hsv[0] = (h < 0 ? h+6 : h) / 6;
            }
            if (mx > 0) hsv[1] = d / mx;
            hsv[2] = mx / 255;
            hsv[3] = v.a / 255.f;
        }

        Color from_hsv(const std::array<float, 4>& hsv) {
            auto [h, s, v, a] = hsv;
            auto channel = [=](float n) {
                const float k = std::fmod(n + 6*h, 6.f);
                return std::uint8_t(std::lround(255*v*(1-s*std::clamp(std::min(k, 4-k), 0.f, 1.f))));
            };
            return Color::rgba(channel(5), channel(3), channel(1), std::lround(255*a));
        }

        void update_color(ColorEdit h, Color v, bool emit, bool from_slider = false, bool typing = false) {
            auto& s = *h.get<ColorEditState>();
            const bool changed = std::exchange(s.value, v) != v;
            if (!from_slider) to_hsv(v, s.hsva);
            auto& values = h.ensure_data()->set_array();
            values.clear();
            const std::array bytes{v.r, v.g, v.b, v.a};
            for (std::size_t i = 0; i < 4; ++i) {
                values.emplace_back(bytes[i] / 255.0);
                s.sliders[i].as<Slider<float>>().set_value(s.hsva[i]);
                s.drags[i].as<Drag<int>>().set_value(bytes[i]);
            }
            s.preview.set_visual({v, h.context()->theme().control_border, 1, 4});
            if (!typing) {
                auto hex = std::format("#{:02X}{:02X}{:02X}", v.r, v.g, v.b);
                if (s.alpha) hex += std::format("{:02X}", v.a);
                set_input_text(*h.context(), s.input, std::move(hex));
            }
            if (emit && changed) notify<ColorEditState>(h, &ColorEditState::on_change, v);
        }

        void edit_hex(ColorEdit h, std::string_view text, bool submit) {
            auto* s = h.get<ColorEditState>();
            if (!s) return;
            Color v;
            const bool rgb = text.size() == 7;
            if (text.starts_with('#') && (rgb || (text.size() == 9 && s->alpha)) && dsl::parse_color(text, v)) {
                if (rgb) v.a = s->value.a;
                update_color(h, v, true, false, !submit);
            } else if (submit) update_color(h, s->value, false);
        }
    }

    ColorEdit make_color_edit(Context& c, UINode* p, ColorEditOptions o) {
        if (!o.style.gap) o.style.gap = 4;
        if (o.style.height == L{}) o.style.height = L::px(row_height);
        ColorEdit h = c.handle(c.create(p, row(o.style)));
        if (!h) return {};
        auto preview = h.create_panel({.width = L::px(row_height), .height = L::fill()});
        auto input = c.handle(make_text_input(c, h, {.disabled = o.disabled, .style = {.width = L::fill(), .height = L::fill()},
            .on_change = [h](std::string_view v) { edit_hex(h, v, false); },
            .on_submit = [h](std::string_view v) { edit_hex(h, v, true); }}));
        auto panel = popup(c, h, h.entity(), 320, 10);
        c.attach<CanClick>(preview, CanClick{[h](Entity, Point) { h.set_open(!h.open()); }, !o.disabled});
        ColorEditState s{std::move(o), preview, input, panel.entity()};
        input.edit_style([](Style& style) { style.min = {0, row_height}; style.padding = {0, 8}; });
        auto channels = panel.create(row({.gap = 4}));
        constexpr std::array names{"Hue", "Saturation", "Value", "Alpha"};
        for (std::size_t i = 0; i < (s.alpha ? 4u : 3u); ++i) {
            auto r = panel.create(row());
            label(c, r, names[i], {.width = L::px(95)});
            s.sliders[i] = make_slider<float>(c, r, {.disabled = s.disabled, .on_change = [h, i](float value) {
                if (auto* state = h.get<ColorEditState>()) {
                    state->hsva[i] = value;
                    update_color(h, from_hsv(state->hsva), true, true);
                }
            }});
            s.drags[i] = make_drag<int>(c, channels, {.min = 0, .max = 255, .disabled = s.disabled,
                .prefix = std::string(1, "RGBA"[i]), .style = {.width = L::fill()}, .on_change = [h, i](int value) {
                    constexpr std::array fields{&Color::r, &Color::g, &Color::b, &Color::a};
                    Color v = h.value();
                    v.*fields[i] = std::uint8_t(value);
                    h.set_value(v, true);
                }});
        }
        c.attach<ColorEditState>(h, std::move(s));
        update_color(h, h.value(), false);
        h.set_class("aui-coloredit", true);
        preview.set_class("aui-coloredit-swatch", true);
        input.set_class("aui-coloredit-hex", true);
        panel.set_class("aui-coloredit-popup", true);
        return h;
    }

    bool set_color_edit_value(Context& c, UINode* n, Color v, bool emit) {
        if (!c.get<ColorEditState>(n)) return false;
        update_color(c.handle(n), v, emit);
        return true;
    }

    Color color_edit_value(Context& c, const UINode* n) noexcept {
        auto* s = c.get<ColorEditState>(n);
        return s ? s->value : Color{};
    }

    bool set_color_edit_open(Context& c, UINode* n, bool open) {
        auto* s = c.get<ColorEditState>(n);
        return s && (!open || !s->disabled) && c.set_overlay_open(s->popup, open);
    }

    namespace {
        struct ContextMenuSurface { UIHandle popup; };

        UIHandle menu_popup(Context& c, UINode* owner, Entity anchor, std::vector<MenuItemSpec> items) {
            auto panel = popup(c, owner, anchor, 248, 5);
            if (!panel) return {};
            for (auto& item : items) {
                if (item.separator) {
                    (void)make_separator(c, panel);
                    continue;
                }
                auto line = panel.create(row({.padding = {0, 6}, .gap = 6}));
                const auto color = item.disabled ? c.theme().text_disabled : c.theme().text;
                auto mark = label(c, line, item.checkable && item.checked ? "*" : "", {.width = L::px(16)}, color);
                label(c, line, std::move(item.label), {.width = L::fill()}, color);
                label(c, line, std::move(item.shortcut), {}, c.theme().text_muted);
                if (item.disabled) continue;
                c.attach<CanHover>(line, CanHover{[line](Entity, bool) { highlight(line, false); }});
                c.attach<CanClick>(line, CanClick{[panel, mark, spec = std::move(item)](Entity, Point) mutable {
                    if (spec.checkable) {
                        spec.checked = !spec.checked;
                        mark.set_text(spec.checked ? "*" : "");
                    }
                    panel.context()->set_overlay_open(panel.entity(), false, CloseReason::Selection);
                    if (spec.checkable && spec.on_toggle) spec.on_toggle(spec.checked);
                    if (spec.on_click) spec.on_click();
                }});
            }
            return panel;
        }

        void show_menu(MenuBar bar, UIHandle panel, bool hover) {
            auto* s = bar.get<MenuBarState>();
            if (!s) return;
            auto& c = *bar.context();
            const bool active = c.overlay_open(panel.entity());
            if (hover && (active || std::ranges::none_of(s->popups, [&c](UIHandle h) {
                return c.overlay_open(h.entity());
            }))) return;
            bar.close();
            if (!active && panel) c.set_overlay_open(panel.entity(), true);
        }
    }

    MenuBar MenuBar::close() const {
        if (auto* s = get<MenuBarState>()) {
            const auto panels = s->popups;
            for (auto h : panels) context()->set_overlay_open(h.entity(), false);
        }
        return *this;
    }

    MenuBar make_menu_bar(Context& c, UINode* p, std::vector<MenuSpec> menus, MenuBarOptions o) {
        MenuBar bar = c.handle(c.create_panel(p, row(o.style), {.background = c.theme().card}));
        if (!bar) return {};
        MenuBarState state;
        bar.set_class("aui-menubar", true);
        for (auto& menu : menus) {
            auto title = bar.create({.mode = Mode::Row, .height = L::fill(), .padding = {0, 10}, .align = Align::Center});
            label(c, title, std::move(menu.title));
            auto panel = menu_popup(c, bar, title.entity(), std::move(menu.items));
            state.popups.push_back(panel);
            panel.set_class("aui-menu-popup", true);
            c.attach<CanClick>(title, CanClick{[bar, panel](Entity, Point) { show_menu(bar, panel, false); }});
            c.attach<CanHover>(title, CanHover{[bar, title, panel](Entity, bool entered) {
                highlight(title, false);
                if (entered) show_menu(bar, panel, true);
            }});
            title.set_class("aui-menubar-item", true);
        }
        c.attach<MenuBarState>(bar, std::move(state));
        return bar;
    }

    bool attach_context_menu(Context& c, UINode* target, std::vector<MenuItemSpec> items) {
        if (!target) return false;
        auto panel = menu_popup(c, target, {}, std::move(items));
        if (!panel) return false;
        UIHandle old;
        if (auto* state = c.get<ContextMenuSurface>(target)) old = std::exchange(state->popup, panel);
        else c.attach<ContextMenuSurface>(target, ContextMenuSurface{panel});
        CanContextMenu menu{[panel](Point point) { panel.context()->open_popup_at(panel.entity(), point); }};
        if (auto* handler = c.get<CanContextMenu>(target)) *handler = std::move(menu);
        else c.attach<CanContextMenu>(target, std::move(menu));
        if (old) c.remove(old);
        return true;
    }

    namespace {
        UIHandle table_cell(Context& c, UIHandle r, const TableColumn& col, const std::string& text) {
            const auto align = col.align == Align::End ? TextAlign::End :
                               col.align == Align::Center ? TextAlign::Center : TextAlign::Start;
            return label(c, r, text, {.width = col.width > 0 ? L::px(col.width) : L::fill(),
                                     .height = L::fill(), .padding = {4, 6}}, c.theme().text, align);
        }

        void draw_row(Context& c, const TableState& s, std::size_t i) {
            auto r = s.body.create_panel(row(), {.background = s.striped && i % 2 ? c.theme().card : c.theme().surface});
            r.set_class("aui-table-row", true);
            for (std::size_t j = 0; j < s.columns.size(); ++j) table_cell(c, r, s.columns[j], s.rows[i][j]);
        }

        void resize_body(const TableState& s) {
            if (!s.scroll) return;
            auto style = s.scroll.raw()->style;
            style.height = L::px(std::min(s.max_height, row_height * float(s.rows.size())));
            s.scroll.context()->set_style(s.scroll, style);
        }

        std::optional<double> numeric_key(const std::string& text) {
            double value;
            auto end = text.data() + text.size();
            auto [ptr, ec] = std::from_chars(text.data(), end, value);
            if (ec == std::errc{} && ptr == end && std::isfinite(value)) return value;
            return {};
        }

        // Bottom-up stable merge. A separate numeric group keeps mixed columns transitive.
        void sort_rows(TableState& s, std::size_t col, bool ascending) {
            auto before = [=](const auto& a, const auto& b) {
                const auto& left = ascending ? a[col] : b[col];
                const auto& right = ascending ? b[col] : a[col];
                const auto x = numeric_key(left), y = numeric_key(right);
                if (x && y) return *x < *y;
                if (x || y) return x.has_value();
                return left < right;
            };
            const auto count = s.rows.size();
            decltype(s.rows) buffer(count);
            for (std::size_t width = 1; width < count; width *= 2) {
                for (std::size_t start = 0; start < count; start += 2 * width) {
                    auto first = s.rows.begin() + start;
                    auto mid = s.rows.begin() + std::min(start + width, count);
                    auto last = s.rows.begin() + std::min(start + 2 * width, count);
                    std::merge(std::make_move_iterator(first), std::make_move_iterator(mid),
                               std::make_move_iterator(mid), std::make_move_iterator(last), buffer.begin() + start, before);
                }
                s.rows.swap(buffer);
            }
        }
    }

    Table make_table(Context& c, UINode* p, std::vector<TableColumn> columns, TableOptions o) {
        o.style.mode = Mode::Column;
        if (o.style.width == L{}) o.style.width = L::fill();
        o.max_height = std::max(0.f, o.max_height);
        Table h = c.handle(c.create_panel(p, o.style, {c.theme().surface, c.theme().control_border, o.bordered ? 1.f : 0.f}));
        if (!h) return {};
        TableState s{std::move(o), std::move(columns)};
        // ScrollView reserves a 12px rail plus a 2px gap.
        auto header = h.create_panel(row({.padding = {0, 14, 0, 0}}), {.background = c.theme().control});
        h.set_class("aui-table", true);
        header.set_class("aui-table-header", true);
        for (std::size_t i = 0; i < s.columns.size(); ++i) {
            const auto& col = s.columns[i];
            auto cell = table_cell(c, header, col, col.title);
            s.headers.push_back(cell);
            cell.set_class("aui-table-header", true);
            if (col.sortable) c.attach<CanClick>(cell, CanClick{[h, i](Entity, Point) {
                if (auto* state = h.get<TableState>()) h.sort_by(i, state->sort_column != i || !state->ascending);
            }});
        }
        auto [scroll, content] = make_scroll_view(c, h, {.width = L::fill(), .height = L::px(0)}, {.content_gap = 0});
        s.scroll = c.handle(scroll);
        s.body = c.handle(content);
        c.attach<TableState>(h, std::move(s));
        return h;
    }

    bool table_add_row(Context& c, UINode* n, std::span<const std::string_view> cells) {
        auto* s = c.get<TableState>(n);
        if (!s || !s->body) return false;
        auto& values = s->rows.emplace_back(cells.begin(), cells.end());
        values.resize(s->columns.size());
        draw_row(c, *s, s->rows.size() - 1);
        resize_body(*s);
        return true;
    }

    bool table_clear_rows(Context& c, UINode* n) {
        auto* s = c.get<TableState>(n);
        if (!s || !s->body) return false;
        s->rows.clear();
        s->body.clear();
        resize_body(*s);
        set_scroll_y(c, s->scroll, 0);
        return true;
    }

    bool table_sort_by(Context& c, UINode* n, std::size_t col, bool ascending) {
        auto* s = c.get<TableState>(n);
        if (!s || !s->body || col >= s->columns.size() || !s->columns[col].sortable) return false;
        sort_rows(*s, col, ascending);
        s->sort_column = col;
        s->ascending = ascending;
        for (std::size_t i = 0; i < s->headers.size(); ++i)
            s->headers[i].set_text(s->columns[i].title + (i == col ? ascending ? " ^" : " v" : ""));
        s->body.clear();
        for (std::size_t i = 0; i < s->rows.size(); ++i) draw_row(c, *s, i);
        notify<TableState>(c.handle(n), &TableState::on_sort, col, ascending);
        return true;
    }
} // namespace aui0::ui

#include <aui0/ui/widgets.h>

#include <charconv>
#include <cmath>
#include <format>

namespace aui0::ui {
    using alib0::ecs::Entity;
    using namespace layout;
    using L = Length;

    namespace {
        // 用户代码可能移动组件池或销毁控件。调用期间移出回调，按版本恢复。
        template<class State, class Owner, class Fn, class... Args>
        void notify_user(UIHandle h, Fn Owner::*slot, Args... args) {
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

        template<class State> void collect(UIHandle root, State& s, bool notify) {
            alib0::Data values;
            auto& arr = values.set_array();
            for (std::size_t i = 0; i < s.count; ++i) {
                auto* v = s.channels[i].data();
                if (!v) return;
                arr.push_back(*v);
            }
            auto* d = root.ensure_data();
            const bool changed = *d != values;
            *d = std::move(values);
            if (notify && changed) notify_user<State>(root, &State::on_change);
        }

        template<class T> std::string display_number(T v, std::string_view fmt) {
            if (!fmt.empty()) {
                try { return std::vformat(fmt, std::make_format_args(v)); }
                catch (const std::format_error&) {}
            }
            return std::format("{}", v);
        }

        void begin_edit(UIHandle h) {
            auto* s = h.get<DragState>();
            if (!s || s->editing) return;
            auto& c = *h.context();
            const auto input = s->input;
            const auto text = s->is_integral ? std::format("{}", h.value_or<std::int64_t>(0))
                                             : std::format("{}", h.value_or<double>(0));
            s->editing = true;
            s->label.set_visible(false);
            input.set_visible(true);
            set_input_text(c, input, text);
            c.set_focus(input.entity());
            set_input_selection(c, input, 0, text.size());
        }

        void finish_edit(UIHandle h, bool submit, bool refocus) {
            auto* s = h.get<DragState>();
            if (!s || !std::exchange(s->editing, false)) return;
            auto& c = *h.context();
            const auto input = s->input;
            const auto text = input_text(c, input);
            double v {};
            const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
            const bool valid = ec == std::errc{} && ptr == text.data() + text.size() && std::isfinite(v);
            s->label.set_visible(true);
            if (refocus) c.set_focus(h.entity());
            input.set_visible(false);
            if (submit && valid) {
                set_drag_value(c, h, v, true);
                notify_user<DragState>(h, &DragState::on_submit, h.value_or<double>(0));
            }
        }

        void drag_pointer(UIHandle h, Point p, bool ended) {
            auto* s = h.get<DragState>();
            if (!s || s->editing) return;
            auto& c = *h.context();
            if (!s->pressed) {
                if (ended) return;
                s->pressed = true;
                s->moved = false;
                s->was_focused = c.focus_before_press() == h.entity();
                s->start_x = p.x;
                s->initial = h.value_or<double>(0);
            }
            const double dx = p.x - s->start_x;
            s->moved |= std::abs(dx) > 3;
            s->pressed = !ended;
            if (s->moved) {
                s->last_click = -1;
                const auto mods = c.modifiers();
                const double mod = has_mod(mods, Modifiers::Shift) ? .1 : has_mod(mods, Modifiers::Control) ? 10 : 1;
                set_drag_value(c, h, s->initial + dx * s->speed * mod, true);
            } else if (ended) {
                const bool edit = s->was_focused || (s->last_click >= 0 && c.time() - s->last_click <= .35);
                s->last_click = edit ? -1 : c.time();
                if (edit) begin_edit(h);
            }
        }
    }

    void detail::sync_channels(UIHandle root, bool notify) {
        if (auto* s = root.get<SliderNState>()) collect(root, *s, notify);
        else if (auto* d = root.get<DragNState>()) collect(root, *d, notify);
    }

    double drag_value_double(Context& c, const UINode* n) noexcept { return c.handle(n).value_or<double>(0); }
    std::int64_t drag_value_int(Context& c, const UINode* n) noexcept { return c.handle(n).value_or<std::int64_t>(0); }

    bool set_drag_value(Context& c, UINode* n, double v, bool notify) {
        auto h = c.handle(n);
        auto* s = h.get<DragState>();
        if (!s || !std::isfinite(v)) return false;
        if (s->min) v = std::max(v, *s->min);
        if (s->max) v = std::min(v, *s->max);
        if (s->is_integral) v = std::round(v);
        const bool changed = h.try_value<double>() != v;
        auto* data = h.ensure_data();
        if (s->is_integral) {
            const std::int64_t i = v >= 0x1p63 ? INT64_MAX : v <= -0x1p63 ? INT64_MIN : std::int64_t(v);
            *data = i;
            s->label.set_text(display_number(i, s->format));
        } else {
            *data = v;
            s->label.set_text(display_number(v, s->format));
        }
        if (auto* group = c.get<DragNState>(n->parent); group && !group->updating)
            detail::sync_channels(c.handle(n->parent), notify);
        if (notify && changed) notify_user<DragState>(h, &DragState::on_change, v);
        return true;
    }

    UINode* make_drag_raw(Context& c, UINode* p, DragOptions o) {
        if (o.min && o.max && *o.min > *o.max) std::swap(o.min, o.max);
        o.style.mode = Mode::Row;
        o.style.align = Align::Center;
        o.style.gap = 4;
        if (o.style.width == L{}) o.style.width = L::fill();
        o.style.min.height = std::max(38.f, o.style.min.height);
        const auto& t = c.theme();
        auto* n = c.create_panel(p, o.style, {t.track, t.control_border, 1, t.radius_md});
        if (!n) return nullptr;
        auto h = c.handle(n);
        if (!o.prefix.empty()) {
            auto badge = h.create_panel({.padding = 5}, {.background = o.axis_color.value_or(Color::transparent()), .radius = t.radius_sm});
            (void)badge.create_text(o.prefix, {}, {.color = o.axis_color ? Color::white() : t.text, .scale = t.scale_body});
        }
        const bool enabled = !o.disabled;
        const double value = std::isfinite(o.value) ? o.value : 0;
        DragState s{std::move(o)};
        s.label = h.create_text({}, {.width = L::fill()}, {.color = enabled ? t.text : t.text_disabled,
            .scale = t.scale_body, .align = TextAlign::Center, .wrap = false});
        s.input = c.handle(make_text_input(c, n, {.disabled = !enabled, .style = {.width = L::fill(), .hidden = true},
            .on_submit = [h](std::string_view) { finish_edit(h, true, true); }}));
        if (!s.input || !s.label) { h.remove(); return nullptr; }
        s.input.edit_style([](Style& style) { style.min.width = 0; });
        s.input.get<CanTab>()->enabled = false;
        auto& focus = s.input.get<CanFocus>()->on_focus;
        focus = [h, base = std::move(focus)](Entity e, bool active) mutable {
            base(e, active);
            if (auto* st = h.get<DragState>(); !active && st && st->editing) finish_edit(h, true, false);
        };
        h.attach<DragState>(std::move(s));
        set_drag_value(c, n, value);
        if (!enabled) return n;
        h.attach<CanTab>().attach<CanFocus>(CanFocus{[h](Entity, bool focused) {
            auto visual = *h.get<Visual>();
            const auto& theme = h.context()->theme();
            visual.border = focused ? theme.focus_ring : theme.control_border;
            h.set_visual(visual);
        }});
        h.attach<CanDrag>(CanDrag{[h](Entity, Point p, bool, bool ended) { drag_pointer(h, p, ended); }});
        h.attach<CanClick>(CanClick{[h](Entity e, Point) {
            if (h.context()->focused() == e) begin_edit(h);
            else h.context()->set_focus(e);
        }});
        auto adjust = [h](double units) {
            auto* st = h.get<DragState>();
            return st && !st->editing && units != 0 &&
                set_drag_value(*h.context(), h, h.value_or<double>(0) + units * st->speed, true);
        };
        h.attach<CanScroll>(CanScroll{[adjust](Entity, float, float y) { return adjust(y); }});
        h.attach<CanKey>(CanKey{.on_key = [h, adjust](Entity, Key k, Modifiers) {
            if (h.get<DragState>()->editing) {
                if (k != Key::Escape) return false;
                finish_edit(h, false, true);
                return true;
            }
            if (k == Key::Enter) { begin_edit(h); return true; }
            if (k == Key::Left || k == Key::Right) return adjust(k == Key::Left ? -1 : 1);
            return false;
        }});
        return n;
    }
    namespace {
        void paint_combo(ComboBox h) {
            auto* s = h.get<ComboBoxState>();
            auto& c = *h.context();
            const auto& t = c.theme();
            for (std::size_t i = 0; i < s->filtered.size(); ++i) {
                auto row = c.handle(s->option_nodes[s->filtered[i]]);
                auto* hover = row.get<CanHover>();
                const auto bg = i == s->highlighted ? t.primary.with_alpha(90) :
                    hover && hover->hovered ? t.control_hover : Color::transparent();
                row.set_visual({.background = bg, .radius = t.radius_sm});
            }
        }

        void filter_combo(ComboBox h) {
            auto* s = h.get<ComboBoxState>();
            auto& c = *h.context();
            s->filtered.clear();
            s->highlighted = std::string::npos;
            for (std::size_t i = 0; i < s->options.size(); ++i) {
                const bool show = s->filter == ComboBoxFilterMode::None ||
                    detail::matches(s->options[i], s->value, s->filter == ComboBoxFilterMode::Prefix);
                if (show) s->filtered.push_back(i);
                c.handle(s->option_nodes[i]).set_visible(show);
            }
            auto scroll = c.handle(s->scroll_root);
            const auto limit = s->max_display_items;
            const bool limited = limit && limit < s->filtered.size();
            set_show_scrollbar(c, scroll, limited);
            set_scroll_y(c, scroll, 0);
            c.handle(s->popup).edit_style([&](Style& style) {
                const float row = std::round(std::clamp(c.theme().scale_body * 8.f, 6.f, 256.f) * 1.25f) + 12.f;
                style.height = limited ? L::px((row + 2) * float(limit) - 2 + style.padding.vertical()) : L{};
            });
            paint_combo(h);
            if (s->filtered.empty() && s->open) h.set_open(false);
        }

        void choose(ComboBox h, std::size_t index) {
            auto* s = h.get<ComboBoxState>();
            if (!s || index >= s->options.size()) return;
            auto value = s->options[index];
            const auto input = s->input;
            h.set_open(false);
            h.context()->set_focus(input.entity());
            h.set_value(std::move(value), true);
        }

        void build_rows(ComboBox h) {
            auto* s = h.get<ComboBoxState>();
            const auto& t = h.context()->theme();
            s->content.clear();
            s->option_nodes.clear();
            for (std::size_t i = 0; i < s->options.size(); ++i) {
                auto row = s->content.create_panel({.mode = Mode::Row, .width = L::fill(),
                    .padding = Edges{6, 10, 6, 10}, .align = Align::Center});
                (void)row.create_text(s->options[i], {.width = L::fill()}, {.color = t.text, .scale = t.scale_body, .wrap = false});
                s->option_nodes.push_back(row.entity());
                row.attach<CanHover>(CanHover{[h](Entity, bool) { if (h) paint_combo(h); }});
                row.attach<CanClick>(CanClick{[h, i](Entity, Point) { choose(h, i); }});
            }
            filter_combo(h);
        }
    }

    bool set_combo_box_open(Context& c, UINode* n, bool open) {
        auto* s = c.get<ComboBoxState>(n);
        if (!s || (open && (s->disabled || s->filtered.empty()))) return false;
        if (!c.set_overlay_open(s->popup, open)) return false;
        if (open) {
            s->open = true;
            c.set_focus(s->input.entity());
        }
        return true;
    }

    bool set_combo_box_value(Context& c, UINode* n, std::string v, bool notify) {
        ComboBox h = c.handle(n);
        auto* s = h.get<ComboBoxState>();
        if (!s) return false;
        const bool changed = s->value != v;
        s->value = v;
        *h.ensure_data() = v;
        if (input_text(c, s->input) != v) set_input_text(c, s->input, v);
        filter_combo(h);
        if (changed && notify) notify_user<ComboBoxState>(h, &ComboBoxState::on_change, std::move(v));
        return true;
    }

    std::string_view combo_box_value(Context& c, const UINode* n) noexcept { return ComboBox(c.handle(n)).value(); }

    bool set_combo_box_options(Context& c, UINode* n, std::span<const std::string_view> options) {
        auto* s = c.get<ComboBoxState>(n);
        if (!s) return false;
        s->options = std::vector<std::string>(options.begin(), options.end());
        build_rows(c.handle(n));
        return true;
    }

    ComboBox make_combo_box(Context& c, UINode* p, std::span<const std::string_view> options, ComboBoxOptions o) {
        o.options = std::vector<std::string>(options.begin(), options.end());
        return make_combo_box(c, p, std::move(o));
    }

    ComboBox make_combo_box(Context& c, UINode* p, ComboBoxOptions o) {
        o.style.mode = Mode::Row;
        if (o.style.width == L{}) o.style.width = L::px(220);
        ComboBox h{&c, c.create(p, o.style)};
        if (!h) return {};
        ComboBoxState s{std::move(o)};
        s.input = c.handle(make_text_input(c, h, {.value = s.value, .placeholder = s.placeholder, .disabled = s.disabled,
            .style = {.width = L::fill()}, .on_change = [h](std::string_view text) {
                h.set_value(std::string(text), true);
                if (h) h.set_open(true);
            }, .on_submit = [h](std::string_view text) {
                auto* st = h.get<ComboBoxState>();
                if (!st) return;
                if (st->open && st->highlighted < st->filtered.size()) choose(h, st->filtered[st->highlighted]);
                else {
                    h.set_open(false);
                    notify_user<ComboBoxState>(h, &ComboBoxState::on_submit, std::string(text));
                }
            }}));
        auto* arrow = make_button(c, h, "▾", {.style = {.width = L::px(38)}, .disabled = s.disabled,
            .on_click = [h] { if (auto* st = h.get<ComboBoxState>()) h.set_open(!st->open); }});
        auto* popup = c.create_overlay(h, {.kind = OverlayKind::Popup, .anchor = h.entity(), .side = OverlaySide::BelowStart,
            .match_anchor_width = true, .light_dismiss = true, .escape = true}, {.mode = Mode::Stack, .padding = 4});
        if (!s.input || !arrow || !popup) { h.remove(); return {}; }
        const auto& t = c.theme();
        c.set_visual(popup, {t.surface, t.control_border, 1, t.radius_md});
        auto sv = make_scroll_view(c, popup, {.width = L::fill()}, {.content_padding = 0, .content_gap = 2, .show_scrollbar = false});
        if (!sv.content) { h.remove(); return {}; }
        if (auto* f = c.get<CanFocus>(sv.root)) f->enabled = false;
        c.handle(c.get<ScrollViewState>(sv.root)->viewport).edit_style([](Style& style) { style.height = L{}; });
        s.scroll_root = sv.root->data.get_entity();
        s.content = c.handle(sv.content);
        s.popup = popup->data.get_entity();
        c.attach<CanScroll>(popup, CanScroll{[](Entity, float, float) { return true; }});
        c.set_overlay_on_close(s.popup, [](Context& ctx, Entity owner, Entity, CloseReason) {
            ComboBox h = ctx.handle(owner);
            if (auto* st = h.get<ComboBoxState>()) {
                st->open = false;
                st->highlighted = std::string::npos;
                paint_combo(h);
            }
        });
        auto& key = s.input.get<CanKey>()->on_key;
        key = [h, base = std::move(key)](Entity e, Key k, Modifiers mods) mutable {
            if (k != Key::Up && k != Key::Down) return base(e, k, mods);
            auto* st = h.get<ComboBoxState>();
            if (!st || st->filtered.empty()) return false;
            h.set_open(true);
            const auto count = st->filtered.size();
            auto& i = st->highlighted;
            if (i >= count) i = k == Key::Down ? 0 : count - 1;
            else i = k == Key::Down ? std::min(count - 1, i + 1) : i ? i - 1 : 0;
            st->pending_scroll_selected = true;
            paint_combo(h);
            return true;
        };
        *h.ensure_data() = s.value;
        h.attach<ComboBoxState>(std::move(s));
        build_rows(h);
        return h;
    }
} // namespace aui0::ui

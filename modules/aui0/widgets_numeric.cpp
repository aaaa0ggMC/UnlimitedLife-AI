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

        float ratio(double v, double lo, double hi) {
            return hi > lo ? float(std::clamp((v - lo) / (hi - lo), 0., 1.)) : 0.f;
        }

        void paint_drag(UIHandle h) {
            auto* s = h.get<DragState>();
            if (!s) return;
            const auto& t = h.context()->theme();
            const auto* hover = h.get<CanHover>();
            const bool hot = hover && hover->hovered;
            const bool active = s->pressed || s->editing || h.context()->focused() == h.entity();
            auto v = *h.get<Visual>();
            v.background = hot ? t.control_active : t.track;
            v.border = active ? t.primary : hot ? t.control_border_hover : t.control_border;
            h.set_visual(v);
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
            paint_drag(h);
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
            paint_drag(h);
            if (s->moved) {
                s->last_click = -1;
                const auto mods = c.modifiers();
                const bool has_fine_or_coarse = has_mod(mods, Modifiers::Shift) || has_mod(mods, Modifiers::Control);
                if (s->min && s->max && *s->max > *s->min && !has_fine_or_coarse && h.raw()->box.width > 0) {
                    const double t = std::clamp<double>(h.raw()->world.unmap(p).x / h.raw()->box.width, 0.0, 1.0);
                    set_drag_value(c, h, *s->min + t * (*s->max - *s->min), true);
                } else {
                    const double mod = has_mod(mods, Modifiers::Shift) ? .1 : has_mod(mods, Modifiers::Control) ? 10 : 1;
                    set_drag_value(c, h, s->initial + dx * s->speed * mod, true);
                }
            } else if (ended) {
                const bool edit = s->was_focused || (s->last_click >= 0 && c.time() - s->last_click <= .35);
                s->last_click = edit ? -1 : c.time();
                if (edit) begin_edit(h);
            }
        }
    }

    namespace {
        struct DragBehavior : DragBehaviorOptions {
            double initial {}, start_x {};
            bool dragging {};
        };
        using SliderBehavior = SliderBehaviorOptions;
        using ToggleBehavior = ToggleBehaviorOptions;

        bool available(UIHandle h, UINode* target) {
            return target && h.raw() == target && !h.get<DragBehavior>() &&
                !h.get<SliderBehavior>() && !h.get<ToggleBehavior>();
        }

        void keyboard(UIHandle h) {
            h.attach<CanFocus>().attach<CanTab>().attach<CanKey>();
        }

        template<class State> void sync_behavior(UIHandle h) {
            auto* s = h.get<State>();
            if (!s || !s->on_visual_sync || !h.data()) return;
            const auto* hover = h.get<CanHover>();
            const bool hot = hover && hover->hovered;
            if constexpr (std::same_as<State, ToggleBehavior>)
                notify_user<State>(h, &State::on_visual_sync, h, h.value_or<bool>(false), hot);
            else if constexpr (std::same_as<State, DragBehavior>)
                notify_user<State>(h, &State::on_visual_sync, h, *h.data(), hot, s->dragging);
            else
                notify_user<State>(h, &State::on_visual_sync, h, *h.data(), ratio(h.value_or<double>(0), s->min, s->max));
        }

        template<class State> void watch_hover(UIHandle h) {
            auto& fn = h.attach<CanHover>().get<CanHover>()->on_hover;
            fn = [h, base = std::move(fn)](Entity e, bool hot) mutable {
                if (base) base(e, hot);
                sync_behavior<State>(h);
            };
        }

        template<class State> void update_number(UIHandle h, double v, bool emit = true) {
            auto* s = h.get<State>();
            if (!s || !std::isfinite(v)) return;
            if constexpr (std::same_as<State, SliderBehavior>) {
                if (s->step > 0 && v > s->min && v < s->max)
                    v = s->min + std::round((v - s->min) / s->step) * s->step;
                v = std::clamp(v, s->min, s->max);
            } else {
                if (s->min) v = std::max(v, *s->min);
                if (s->max) v = std::min(v, *s->max);
            }
            alib0::Data value;
            if (s->is_integral) {
                v = std::round(v);
                value = v >= 0x1p63 ? INT64_MAX : v <= -0x1p63 ? INT64_MIN : std::int64_t(v);
            } else value = v;
            auto* data = h.ensure_data();
            const bool changed = *data != value;
            *data = value;
            sync_behavior<State>(h);
            if (emit && changed) notify_user<State>(h, &State::on_change, value);
        }

        double drag_rate(Modifiers mods) {
            return has_mod(mods, Modifiers::Shift) ? .1 : has_mod(mods, Modifiers::Control) ? 10 : 1;
        }
    }

    bool attach_drag_behavior(Context& c, UINode* target, DragBehaviorOptions opts) {
        auto h = c.handle(target);
        if (!available(h, target) || !std::isfinite(opts.value) || !std::isfinite(opts.speed) ||
            (opts.min && !std::isfinite(*opts.min)) || (opts.max && !std::isfinite(*opts.max))) return false;
        if (opts.min && opts.max && *opts.min > *opts.max) std::swap(opts.min, opts.max);
        const double initial = opts.value;
        const bool enabled = !opts.disabled;
        h.attach<DragBehavior>(DragBehavior{std::move(opts)});
        if (enabled) {
            keyboard(h);
            watch_hover<DragBehavior>(h);
            h.attach<CanDrag>().get<CanDrag>()->on_drag = [h](Entity, Point p, bool active, bool ended) {
                auto* s = h.get<DragBehavior>();
                if (!s) return;
                if (!s->dragging) {
                    if (!active) return;
                    s->start_x = p.x;
                    s->initial = h.value_or<double>(0);
                }
                s->dragging = active && !ended;
                update_number<DragBehavior>(h, s->initial + (p.x - s->start_x) * s->speed * drag_rate(h.context()->modifiers()));
            };
            auto adjust = [h](double units, Modifiers mods) {
                auto* s = h.get<DragBehavior>();
                if (!s || !units) return false;
                double step = s->speed * drag_rate(mods);
                if (s->is_integral && step && std::abs(step) < 1) step = std::copysign(1., step);
                update_number<DragBehavior>(h, h.value_or<double>(0) + units * step);
                return true;
            };
            h.attach<CanScroll>().get<CanScroll>()->on_scroll = [h, adjust](Entity, float, float dy) {
                return adjust(dy, h.context()->modifiers());
            };
            h.get<CanKey>()->on_key = [adjust](Entity, Key key, Modifiers mods) {
                return (key == Key::Left || key == Key::Right) && adjust(key == Key::Left ? -1 : 1, mods);
            };
        }
        update_number<DragBehavior>(h, initial, false);
        return true;
    }

    bool attach_slider_behavior(Context& c, UINode* target, SliderBehaviorOptions opts) {
        auto h = c.handle(target);
        if (!available(h, target) || !std::isfinite(opts.value) || !std::isfinite(opts.step) ||
            !std::isfinite(opts.max - opts.min)) return false;
        if (opts.min > opts.max) std::swap(opts.min, opts.max);
        const double initial = opts.value;
        const bool enabled = !opts.disabled;
        h.attach<SliderBehavior>(std::move(opts));
        if (enabled) {
            keyboard(h);
            auto seek = [h](Entity, Point p) {
                auto* n = h.raw();
                auto* s = h.get<SliderBehavior>();
                if (!n || !s || n->box.width <= 0) return;
                const double x = std::clamp(n->world.unmap(p).x / n->box.width, 0.f, 1.f);
                update_number<SliderBehavior>(h, std::lerp(s->min, s->max, x));
            };
            h.attach<CanClick>().get<CanClick>()->on_click = seek;
            h.attach<CanDrag>().get<CanDrag>()->on_drag = [seek](Entity e, Point p, bool active, bool) {
                if (active) seek(e, p);
            };
            h.get<CanKey>()->on_key = [h](Entity, Key key, Modifiers) {
                auto* s = h.get<SliderBehavior>();
                if (!s || (key != Key::Left && key != Key::Right)) return false;
                double step = s->step > 0 ? s->step : (s->max - s->min) / 100;
                if (s->is_integral) step = std::max(1., step);
                update_number<SliderBehavior>(h, h.value_or<double>(0) + (key == Key::Left ? -step : step));
                return true;
            };
        }
        update_number<SliderBehavior>(h, initial, false);
        return true;
    }

    bool attach_toggle_behavior(Context& c, UINode* target, ToggleBehaviorOptions opts) {
        auto h = c.handle(target);
        if (!available(h, target)) return false;
        const bool enabled = !opts.disabled;
        *h.ensure_data() = opts.value;
        h.attach<ToggleBehavior>(std::move(opts));
        if (enabled) {
            keyboard(h);
            watch_hover<ToggleBehavior>(h);
            auto toggle = [h] {
                const bool value = !h.value_or<bool>(false);
                *h.ensure_data() = value;
                sync_behavior<ToggleBehavior>(h);
                notify_user<ToggleBehavior>(h, &ToggleBehavior::on_change, value);
            };
            h.attach<CanClick>().get<CanClick>()->on_click = [toggle](Entity, Point) { toggle(); };
            h.get<CanKey>()->on_key = [toggle](Entity, Key key, Modifiers) {
                if (key != Key::Enter && key != Key::Space) return false;
                toggle();
                return true;
            };
        }
        sync_behavior<ToggleBehavior>(h);
        return true;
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
        if (s->fill && s->min && s->max) {
            const auto width = L::percent(100 * ratio(v, *s->min, *s->max));
            s->fill.edit_style([width](Style& st) { st.width = width; });
        }
        if (auto* group = c.get<DragNState>(n->parent); group && !group->updating)
            detail::sync_channels(c.handle(n->parent), notify);
        if (notify && changed) notify_user<DragState>(h, &DragState::on_change, v);
        return true;
    }

    UINode* make_drag_raw(Context& c, UINode* p, DragOptions o) {
        if (o.min && o.max && *o.min > *o.max) std::swap(o.min, o.max);
        // Stack keeps the progress layer out of the foreground row's flow.
        o.style.mode = Mode::Stack;
        o.style.align = Align::Start;
        o.style.clip_children = true;
        o.style.padding = {0, 8, 0, o.prefix.empty() ? 8.f : 0.f};
        if (o.style.width == L{}) o.style.width = L::fill();
        if (o.style.height == L{}) o.style.height = L::px(30);
        o.style.min.height = std::max(30.f, o.style.min.height);
        const auto& t = c.theme();
        auto* n = c.create_panel(p, o.style, {t.track, t.control_border, 1, t.radius_sm});
        if (!n) return nullptr;
        auto h = c.handle(n);
        const bool enabled = !o.disabled;
        const double value = std::isfinite(o.value) ? o.value : 0;
        DragState s{std::move(o)};
        if (s.min && s.max) {
            s.fill = h.create_panel({.width = L::percent(0), .height = L::fill(), .margin = 1, .z_order = -1},
                                    {.background = t.drag_fill, .radius = t.radius_sm});
        }
        auto row = h.create({.mode = Mode::Row, .width = L::fill(), .height = L::fill(), .align = Align::Center});
        if (!s.prefix.empty()) {
            // The layout clip is rectangular: inset the square ends inside the corner arcs.
            if (s.axis_color) {
                s.accent_bar = row.create_panel({.width = L::px(3), .height = L::fill(),
                    .margin = {t.radius_sm, 0, t.radius_sm, 1}}, {.background = *s.axis_color});
            }
            s.badge = row.create_panel({.mode = Mode::Row, .width = s.axis_color ? L::px(22) : L{}, .height = L::fill(),
                .padding = s.axis_color ? Edges{} : Edges{0, 6}, .margin = {2, 0},
                .align = Align::Center, .justify = Justify::Center},
                {.background = s.axis_color ? s.axis_color->with_alpha(36) : Color::transparent()});
            (void)s.badge.create_text(s.prefix, {}, {.color = s.axis_color ? *s.axis_color : t.text,
                .scale = t.scale_small, .align = TextAlign::Center, .wrap = false});
        }
        s.label = row.create_text({}, {.width = L::fill()}, {.color = enabled ? t.text : t.text_disabled,
            .scale = t.scale_body, .align = TextAlign::Center, .wrap = false});
        s.input = c.handle(make_text_input(c, row, {.disabled = !enabled, .style = {.width = L::fill(), .hidden = true},
            .on_submit = [h](std::string_view) { finish_edit(h, true, true); }}));
        if (!s.input || !s.label) { h.remove(); return nullptr; }
        s.input.edit_style([](Style& style) { style.min = {}; style.height = L::px(26); style.padding = {0, 4}; });
        s.input.get<CanTab>()->enabled = false;
        auto& focus = s.input.get<CanFocus>()->on_focus;
        focus = [h, base = std::move(focus)](Entity e, bool active) mutable {
            base(e, active);
            if (auto* st = h.get<DragState>(); !active && st && st->editing) finish_edit(h, true, false);
        };
        h.attach<DragState>(std::move(s));
        set_drag_value(c, n, value);
        Drag<double> drag{h};
        drag.accent_bar().set_class("aui-drag-accent", true);
        drag.badge().set_class("aui-drag-badge", true);
        drag.fill().set_class("aui-drag-fill", true);
        drag.label().set_class("aui-drag-label", true);
        drag.input().set_class("aui-drag-input", true);
        h.attach<CanHover>(CanHover{[h](Entity, bool) { paint_drag(h); }, enabled});
        h.set_class("aui-drag", true);
        if (!enabled) return n;
        h.attach<CanTab>().attach<CanFocus>(CanFocus{[h](Entity, bool) { paint_drag(h); }});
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
                constexpr float row = 30;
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
                    .height = L::px(30), .padding = Edges{0, 8}, .align = Align::Center});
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
        if (o.style.height == L{}) o.style.height = L::px(30);
        if (!o.style.gap) o.style.gap = 4;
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
        auto* arrow = make_button(c, h, "v", {.style = {.width = L::px(30), .height = L::fill(), .padding = 4}, .disabled = s.disabled,
            .on_click = [h] { if (auto* st = h.get<ComboBoxState>()) h.set_open(!st->open); }});
        auto* popup = c.create_overlay(h, {.kind = OverlayKind::Popup, .anchor = h.entity(), .side = OverlaySide::BelowStart,
            .match_anchor_width = true, .light_dismiss = true, .escape = true}, {.mode = Mode::Stack, .padding = 4});
        if (!s.input || !arrow || !popup) { h.remove(); return {}; }
        s.button = c.handle(arrow);
        s.input.edit_style([](Style& st) { st.min = {0, 30}; st.padding = {0, 8}; });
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
        h.set_class("aui-combobox", true);
        h.input().set_class("aui-combobox-input", true);
        h.button().set_class("aui-combobox-button", true);
        h.popup().set_class("aui-combobox-popup", true);
        return h;
    }
} // namespace aui0::ui

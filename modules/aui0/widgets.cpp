#include <aui0/ui/widgets.h>
#include <aui0/ui/anim.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace aui0::ui {
    using alib0::ecs::Entity;
    using namespace layout;
    using L = Length;

    namespace {
        // 用户回调可能销毁节点或触发组件池搬迁，返回时按实体重新定位。
        template<class C, class F, class... Args>
        void emit(Context& ctx, UINode* n, F C::*slot, Args... args) {
            const auto e = n->data.get_entity();
            auto* state = ctx.get<C>(n);
            if (!state || !(state->*slot)) return;
            auto fn = std::move(state->*slot);
            auto restore = [&] {
                if (!ctx.ecs().is_valid(e)) return;
                auto* s = ctx.ecs().get_component_raw<C>(e);
                if (s && !(s->*slot)) s->*slot = std::move(fn);
            };
            try { fn(args...); }
            catch (...) { restore(); throw; }
            restore();
        }

        UINode* label(Context& ctx, UINode* parent, std::string text, bool disabled) {
            const auto& t = ctx.theme();
            return ctx.create_text(parent, std::move(text), {},
                {.color = disabled ? t.text_disabled : t.text, .scale = t.scale_body,
                 .align = TextAlign::Center, .wrap = false});
        }

        using Refresh = void (*)(Context&, UINode*);

        void interactive(Context& ctx, UINode* n, bool disabled, Refresh refresh) {
            auto update = [&ctx, n, refresh](Entity, bool) { refresh(ctx, n); };
            ctx.attach<CanTab>(n, CanTab{.enabled = !disabled});
            ctx.attach<CanFocus>(n, CanFocus{update, !disabled});
            ctx.attach<CanHover>(n, CanHover{update, !disabled});
        }

        void clickable(Context& ctx, UINode* n, bool disabled, Refresh refresh,
                       std::move_only_function<void()> action) {
            interactive(ctx, n, disabled, refresh);
            ctx.attach<CanClick>(n, CanClick{[fn = std::move(action)](Entity, Point) mutable {
                if (fn) fn();
            }, !disabled});
            ctx.attach<CanKey>(n, CanKey{.on_key = [&ctx, n](Entity e, Key key, Modifiers) {
                if (key != Key::Enter && key != Key::Space) return false;
                auto* click = ctx.get<CanClick>(n);
                if (!click || !click->enabled) return false;
                emit(ctx, n, &CanClick::on_click, e, Point{});
                return true;
            }, .enabled = !disabled});
            refresh(ctx, n);
        }

        void paint_control(Context& ctx, UINode* n, UINode* panel, Color bg, Color border, float radius) {
            const bool focus = ctx.get<CanFocus>(n)->focused;
            ctx.set_visual(panel, {bg, focus ? ctx.theme().focus_ring : border,
                                   focus ? 2.f : border.empty() ? 0.f : 1.f, radius});
        }

        void scale_to(Context& ctx, UINode* node, float scale) {
            for (auto prop : {AnimProp::ScaleX, AnimProp::ScaleY})
                anim::to(ctx, node, prop, scale, .12);
        }

        enum class ButtonPaint { Direct, Hover, Focus };

        void paint_button(Context& ctx, UINode* n, ButtonPaint reason = ButtonPaint::Direct) {
            const auto& t = ctx.theme();
            const auto& b = *ctx.get<ButtonState>(n);
            const bool hover = ctx.get<CanHover>(n)->hovered;
            Color bg = t.track, border = t.control_border;
            if (!b.disabled) {
                switch (b.variant) {
                case ButtonVariant::Primary:
                    bg = hover ? t.primary_hover : t.primary;
                    border = t.primary_active;
                    break;
                case ButtonVariant::Danger:
                    bg = hover ? t.danger_hover : t.danger;
                    border = t.danger_active;
                    break;
                case ButtonVariant::Ghost:
                    bg = hover ? t.control : Color::transparent();
                    border = Color::transparent();
                    break;
                case ButtonVariant::Secondary:
                    bg = hover ? t.control_hover : t.control;
                    break;
                }
            }
            if (reason == ButtonPaint::Direct || b.disabled) {
                anim::stop_prop(ctx, n, AnimProp::Background);
            } else {
                if (reason == ButtonPaint::Hover) anim::color_to(ctx, n, AnimProp::Background, bg, .14);
                bg = ctx.get<Visual>(n)->background;
            }
            paint_control(ctx, n, n, bg, border, t.radius_md);
            auto text = *ctx.get<Text>(b.label);
            text.color = b.disabled ? t.text_disabled : t.text;
            ctx.set_text_props(b.label, std::move(text));
        }

        UINode* toggle_row(Context& ctx, UINode* parent, Style s) {
            s.mode = Mode::Row;
            s.gap = 10;
            s.align = Align::Center;
            return ctx.create(parent, s);
        }

        void paint_checkbox(Context& ctx, UINode* n) {
            const auto& t = ctx.theme();
            const auto& s = *ctx.get<CheckboxState>(n);
            const bool hover = ctx.get<CanHover>(n)->hovered;
            const Color bg = s.disabled ? t.track : s.checked ? (hover ? t.primary_hover : t.primary)
                                                              : (hover ? t.control_hover : t.control);
            paint_control(ctx, n, s.box, bg, t.control_border, 5);
        }

        void paint_switch(Context& ctx, UINode* n) {
            const auto& t = ctx.theme();
            const auto& s = *ctx.get<SwitchState>(n);
            const bool hover = ctx.get<CanHover>(n)->hovered;
            const float e = s.anim * s.anim * (3.f - 2.f * s.anim);
            const auto off = hover ? t.control_hover : t.track;
            const auto on = hover ? t.primary_hover : t.primary;
            auto mix = [e](int a, int b) { return std::uint8_t(std::round(a + (b - a) * e)); };
            const Color bg{mix(off.r, on.r), mix(off.g, on.g), mix(off.b, on.b), mix(off.a, on.a)};
            paint_control(ctx, n, s.track, s.disabled ? t.track : bg,
                          hover ? t.primary_hover : t.control_border, 12);
            auto style = s.thumb->style;
            style.x = e * 18;
            ctx.set_style(s.thumb, style);
        }
    }

    UINode* make_card(Context& ctx, UINode* parent, Style s) {
        const auto& t = ctx.theme();
        return ctx.create_panel(parent, s, {t.card, t.card_border, 1, t.radius_lg});
    }

    UINode* make_separator(Context& ctx, UINode* parent, bool vertical, float thickness) {
        return ctx.create_panel(parent, {.width = vertical ? L::px(thickness) : L::fill(),
                                         .height = vertical ? L::fill() : L::px(thickness)}, {ctx.theme().separator});
    }

    UINode* make_badge(Context& ctx, UINode* parent, std::string text, Color accent) {
        auto* n = ctx.create_panel(parent, {.padding = 4, .align = Align::Center}, {accent.with_alpha(45), accent, 1, 10});
        auto* lbl = ctx.create_text(n, std::move(text), {}, {.color = accent, .scale = ctx.theme().scale_small, .wrap = false});
        if (lbl) ctx.attach<TextSlot>(n, TextSlot{lbl->data.get_entity()});
        return n;
    }

    UINode* make_button(Context& ctx, UINode* parent, std::string text, ButtonOptions o) {
        o.style.mode = Mode::Column;
        o.style.align = Align::Center;
        o.style.justify = Justify::Center;
        if (!o.style.padding) o.style.padding = 10;
        auto* n = ctx.create_panel(parent, o.style);
        if (!n) return nullptr;
        auto* lbl = label(ctx, n, std::move(text), o.disabled);
        ctx.attach<ButtonState>(n, ButtonState{o.variant, o.disabled, false, lbl});
        if (lbl) ctx.attach<TextSlot>(n, TextSlot{lbl->data.get_entity()});
        clickable(ctx, n, o.disabled, [](Context& c, UINode* node) { paint_button(c, node); }, std::move(o.on_click));
        ctx.get<CanHover>(n)->on_hover = [&ctx, n](Entity, bool) { paint_button(ctx, n, ButtonPaint::Hover); };
        ctx.get<CanFocus>(n)->on_focus = [&ctx, n](Entity, bool) { paint_button(ctx, n, ButtonPaint::Focus); };
        return n;
    }

    bool set_button_label(Context& ctx, UINode* n, std::string text) {
        auto* b = ctx.get<ButtonState>(n);
        return b && ctx.set_text(b->label, std::move(text));
    }

    bool set_button_disabled(Context& ctx, UINode* n, bool disabled) {
        auto* b = ctx.get<ButtonState>(n);
        if (!b) return false;
        b->disabled = disabled;
        ctx.get<CanFocus>(n)->enabled = ctx.get<CanTab>(n)->enabled = !disabled;
        ctx.get<CanHover>(n)->enabled = ctx.get<CanClick>(n)->enabled = ctx.get<CanKey>(n)->enabled = !disabled;
        paint_button(ctx, n);
        const auto e = n->data.get_entity();
        if (disabled && ctx.hovered() == e) ctx.clear_hover();
        if (disabled && ctx.focused() == e) ctx.clear_focus();
        return true;
    }

    UINode* make_checkbox(Context& ctx, UINode* parent, std::string text, CheckboxOptions o) {
        auto* n = toggle_row(ctx, parent, o.style);
        if (!n) return nullptr;
        auto* box = ctx.create_panel(n, {.width = L::px(20), .height = L::px(20), .align = Align::Center});
        const float scale = o.checked ? 1.f : .4f;
        auto* mark = ctx.create_panel(box, {.width = L::px(10), .height = L::px(10),
                                           .scale = {scale, scale}, .opacity = float(o.checked)},
                                      {.background = o.disabled ? ctx.theme().text_disabled : ctx.theme().text, .radius = 2});
        auto* lbl = label(ctx, n, std::move(text), o.disabled);
        ctx.attach<CheckboxState>(n, CheckboxState{o.checked, o.disabled, box, mark,
            lbl, std::move(o.on_change)});
        if (lbl) ctx.attach<TextSlot>(n, TextSlot{lbl->data.get_entity()});
        clickable(ctx, n, o.disabled, paint_checkbox, [&ctx, n] { set_checked(ctx, n, !is_checked(ctx, n), true); });
        return n;
    }

    bool set_checked(Context& ctx, UINode* n, bool checked, bool notify) {
        auto* s = ctx.get<CheckboxState>(n);
        if (!s) return false;
        if (s->checked == checked) return true;
        s->checked = checked;
        anim::to(ctx, s->mark, AnimProp::Opacity, float(checked), .12);
        scale_to(ctx, s->mark, checked ? 1.f : .4f);
        paint_checkbox(ctx, n);
        if (notify) emit(ctx, n, &CheckboxState::on_change, checked);
        return true;
    }

    bool is_checked(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<CheckboxState>(n);
        return s && s->checked;
    }

    UINode* make_switch(Context& ctx, UINode* parent, std::string text, SwitchOptions o) {
        auto* n = toggle_row(ctx, parent, o.style);
        if (!n) return nullptr;
        auto* track = ctx.create_panel(n, {.width = L::px(42), .height = L::px(24), .padding = 3, .align = Align::Center});
        auto* rail = ctx.create(track, {.width = L::fill(), .height = L::fill(), .align = Align::Start});
        auto* thumb = ctx.create_panel(rail, {.width = L::px(18), .height = L::px(18), .align = Align::Start},
                                       {.background = o.disabled ? ctx.theme().text_disabled : ctx.theme().text, .radius = 9});
        auto* lbl = label(ctx, n, std::move(text), o.disabled);
        ctx.attach<SwitchState>(n, SwitchState{o.on, o.disabled, float(o.on), track, thumb,
            lbl, std::move(o.on_change)});
        if (lbl) ctx.attach<TextSlot>(n, TextSlot{lbl->data.get_entity()});
        clickable(ctx, n, o.disabled, paint_switch, [&ctx, n] { set_switched(ctx, n, !is_switched(ctx, n), true); });
        return n;
    }

    bool set_switched(Context& ctx, UINode* n, bool on, bool notify, bool animate) {
        auto* s = ctx.get<SwitchState>(n);
        if (!s) return false;
        const bool changed = std::exchange(s->on, on) != on;
        if (!animate || s->anim == float(on)) {
            s->anim = float(on);
            if (ctx.get<CanTick>(n)) ctx.ecs().remove_component<CanTick>(n->data.get_entity());
        } else if (!ctx.get<CanTick>(n)) {
            ctx.attach<CanTick>(n, CanTick{.on_tick = [&ctx, n](Entity, double dt) {
                auto* sw = ctx.get<SwitchState>(n);
                const float delta = float(10 * dt);
                sw->anim = sw->on ? std::min(1.f, sw->anim + delta) : std::max(0.f, sw->anim - delta);
                paint_switch(ctx, n);
                return sw->anim != float(sw->on);
            }});
        }
        paint_switch(ctx, n);
        if (notify && changed) emit(ctx, n, &SwitchState::on_change, on);
        return true;
    }

    bool is_switched(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<SwitchState>(n);
        return s && s->on;
    }

    namespace {
        void fraction(Context& ctx, UINode* n, float ratio) {
            auto style = n->style;
            style.width = L::percent(ratio * 100);
            ctx.set_style(n, style);
        }

        void paint_slider(Context& ctx, UINode* n) {
            const auto& s = *ctx.get<SliderState>(n);
            const auto& t = ctx.theme();
            const bool active = ctx.get<CanHover>(n)->hovered || ctx.get<CanDrag>(n)->dragging;
            if (active || anim::is_running(ctx, s.thumb) || s.thumb->style.scale.x != 1.f)
                scale_to(ctx, s.thumb, active ? 1.18f : 1.f);
            paint_control(ctx, n, s.thumb, s.disabled ? t.text_disabled : t.text,
                          active ? t.primary_hover : s.accent, 8);
        }

        struct SliderSpacer { UINode* node; };
    }

    UINode* make_slider(Context& ctx, UINode* parent, SliderOptions o) {
        const auto& t = ctx.theme();
        o.style.clip_children = false;
        o.style.mode = Mode::Stack;
        o.style.align = Align::Center;
        if (o.style.width == L{}) o.style.width = L::fill();
        if (o.style.height == L{}) o.style.height = L::px(24);
        auto* n = ctx.create(parent, o.style);
        if (!n) return nullptr;
        const auto accent = o.accent.empty() ? t.primary : o.accent;
        // 轨道 margin 和独立滑钮行的 padding 相同，滑钮中心可走完整条轨道。
        auto* track = ctx.create_panel(n, {.width = L::fill(), .height = L::px(6), .margin = 8, .align = Align::Start},
                                       {.background = t.track, .radius = 3});
        auto* fill = ctx.create_panel(track, {.height = L::fill()},
                                      {.background = o.disabled ? t.text_disabled : accent, .radius = 3});
        auto* row = ctx.create(n, {.mode = Mode::Row, .width = L::fill(), .height = L::fill(),
                                   .padding = 8, .align = Align::Center, .clip_children = false});
        ctx.attach<SliderSpacer>(n, SliderSpacer{ctx.create(row)});
        auto* thumb = ctx.create_panel(row, {.width = L::px(16), .height = L::px(16), .x = -8});
        if (o.min > o.max) std::swap(o.min, o.max);
        ctx.attach<SliderState>(n, SliderState{o.min, o.max, o.min, o.step, o.disabled, accent,
                                               track, fill, thumb, std::move(o.on_change)});
        interactive(ctx, n, o.disabled, paint_slider);
        ctx.attach<CanDrag>(n, CanDrag{[&ctx, n, was_active = false](Entity, Point p, bool active, bool) mutable {
            if (std::exchange(was_active, active) != active) paint_slider(ctx, n);
            auto* s = ctx.get<SliderState>(n);
            if (!active || s->track->box.width <= 0) return;
            const float ratio = s->track->world.unmap(p).x / s->track->box.width;
            set_slider_value(ctx, n, s->min + ratio * (s->max - s->min), true);
        }, !o.disabled});
        ctx.attach<CanKey>(n, CanKey{.on_key = [&ctx, n](Entity, Key key, Modifiers) {
            if (key != Key::Left && key != Key::Right) return false;
            auto* s = ctx.get<SliderState>(n);
            const float step = s->step > 0 ? s->step : (s->max - s->min) / 20;
            return set_slider_value(ctx, n, s->value + (key == Key::Left ? -step : step), true);
        }, .enabled = !o.disabled});
        set_slider_value(ctx, n, o.value);
        paint_slider(ctx, n);
        return n;
    }

    bool set_slider_value(Context& ctx, UINode* n, float value, bool notify) {
        auto* s = ctx.get<SliderState>(n);
        if (!s) return false;
        if (std::isnan(value)) value = s->min;
        if (s->step > 0 && value > s->min && value < s->max)
            value = s->min + std::round((value - s->min) / s->step) * s->step;
        value = std::clamp(value, s->min, s->max);
        const bool changed = std::exchange(s->value, value) != value;
        const float ratio = s->max > s->min ? (value - s->min) / (s->max - s->min) : 0;
        fraction(ctx, s->fill, ratio);
        fraction(ctx, ctx.get<SliderSpacer>(n)->node, ratio);
        if (notify && changed) emit(ctx, n, &SliderState::on_change, value);
        return true;
    }

    float slider_value(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<SliderState>(n);
        return s ? s->value : 0;
    }

    UINode* make_progress_bar(Context& ctx, UINode* parent, ProgressOptions o) {
        o.style.mode = Mode::Stack;
        o.style.align = Align::Start;
        if (o.style.width == L{}) o.style.width = L::fill();
        o.style.height = L::px(o.height);
        const auto color = o.accent.empty() ? ctx.theme().accent : o.accent;
        auto* n = ctx.create_panel(parent, o.style, {.background = ctx.theme().track, .radius = o.height / 2});
        if (!n) return nullptr;
        auto* fill = ctx.create_panel(n, {.height = L::fill()}, {.background = color, .radius = o.height / 2});
        ctx.attach<ProgressState>(n, ProgressState{0, color, fill});
        set_progress(ctx, n, o.value);
        return n;
    }

    bool set_progress(Context& ctx, UINode* n, float value) {
        auto* s = ctx.get<ProgressState>(n);
        if (!s) return false;
        s->value = std::isnan(value) ? 0 : std::clamp(value, 0.f, 1.f);
        fraction(ctx, s->fill, s->value);
        return true;
    }

    float progress_value(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<ProgressState>(n);
        return s ? s->value : 0;
    }

    namespace {
        bool continuation(unsigned char c) { return (c & 0xc0) == 0x80; }

        std::size_t adjacent(std::string_view text, std::size_t at, bool forward) {
            if (forward) {
                if (at < text.size()) ++at;
                while (at < text.size() && continuation(text[at])) ++at;
            } else {
                if (at) --at;
                while (at && continuation(text[at])) --at;
            }
            return at;
        }

        std::string encode(char32_t cp) {
            if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return {};
            if (cp < 0x80) return std::string(1, char(cp));
            const int bytes = cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
            std::string out(bytes, '\0');
            for (int i = bytes - 1; i > 0; --i) {
                out[i] = char(0x80 | (cp & 63));
                cp >>= 6;
            }
            out[0] = char((bytes == 2 ? 0xc0 : bytes == 3 ? 0xe0 : 0xf0) | cp);
            return out;
        }

        void refresh_input(Context& ctx, UINode* n, bool notify) {
            auto& s = *ctx.get<TextInputState>(n);
            const auto& t = ctx.theme();
            Text text{.content = s.value.empty() ? s.placeholder : s.value,
                      .color = s.value.empty() ? t.text_disabled : t.text, .scale = t.scale_body, .wrap = false};
            ctx.set_text_props(s.text_node, text);
            text.content = s.value.substr(0, s.caret);
            const auto& m = ctx.text_measurer();
            auto style = s.caret_node->style;
            style.x = m.measure ? m.measure(m.userdata, text, 0).width :
                8.f * text.scale * std::count_if(text.content.begin(), text.content.end(), [](char c) { return !continuation(c); });
            style.height = L::px(std::round(8.f * t.scale_body * 1.1f));
            s.caret_visible = ctx.get<CanFocus>(n)->focused;
            style.opacity = s.caret_visible ? 1.f : 0.f;
            ctx.set_style(s.caret_node, style);
            if (notify) emit(ctx, n, &TextInputState::on_change, s.value);
        }

        bool edit(Context& ctx, UINode* n, Key key) {
            auto& s = *ctx.get<TextInputState>(n);
            const auto old_size = s.value.size();
            switch (key) {
            case Key::Home: s.caret = 0; break;
            case Key::End: s.caret = old_size; break;
            case Key::Left: case Key::Right:
                s.caret = adjacent(s.value, s.caret, key == Key::Right);
                break;
            case Key::Delete: case Key::Backspace: {
                const auto other = adjacent(s.value, s.caret, key == Key::Delete);
                const auto start = std::min(other, s.caret);
                s.value.erase(start, std::max(other, s.caret) - start);
                s.caret = start;
                break;
            }
            case Key::Enter:
                emit(ctx, n, &TextInputState::on_submit, s.value);
                return true;
            default: return false;
            }
            refresh_input(ctx, n, old_size != s.value.size());
            return true;
        }
    }

    UINode* make_text_input(Context& ctx, UINode* parent, TextInputOptions o) {
        o.style.mode = Mode::Stack;
        o.style.align = Align::Center;
        o.style.padding = 10;
        o.style.min.width = std::max(120.f, o.style.min.width);
        o.style.min.height = std::max(38.f, o.style.min.height);
        const auto& t = ctx.theme();
        auto* n = ctx.create_panel(parent, o.style, {t.track, t.control_border, 1, t.radius_md});
        if (!n) return nullptr;
        auto* text = ctx.create_text(n, {}, {.width = L::fill()});
        auto* caret_row = ctx.create(n, {.mode = Mode::Row, .width = L::fill(), .align = Align::Center});
        const float caret_h = std::round(8.f * ctx.theme().scale_body * 1.1f);
        auto* caret = ctx.create_panel(caret_row, {.width = L::px(2), .height = L::px(caret_h), .opacity = 0.f}, {t.text});
        const auto end = o.value.size();
        ctx.attach<TextInputState>(n, TextInputState{std::move(o.value), std::move(o.placeholder), end, o.disabled,
            false, text, caret, std::move(o.on_change), std::move(o.on_submit)});
        ctx.attach<CanTab>(n, CanTab{.enabled = !o.disabled});
        ctx.attach<CanFocus>(n, CanFocus{[&ctx, n](Entity e, bool focus) {
            auto visual = *ctx.get<Visual>(n);
            visual.border_width = focus ? 2.f : 1.f;
            ctx.set_visual(n, visual);
            anim::color_to(ctx, n, AnimProp::BorderColor, focus ? ctx.theme().focus_ring : ctx.theme().control_border, .14);
            if (focus) {
                ctx.attach<CanTick>(n, CanTick{.interval_sec = .5, .on_tick = [&ctx, n](Entity, double) {
                    auto& s = *ctx.get<TextInputState>(n);
                    s.caret_visible = !s.caret_visible;
                    auto cs = s.caret_node->style;
                    cs.opacity = s.caret_visible ? 1.f : 0.f;
                    ctx.set_style(s.caret_node, cs);
                    return true;
                }});
            } else ctx.ecs().remove_component<CanTick>(e);
            refresh_input(ctx, n, false);
        }, !o.disabled});
        ctx.attach<CanClick>(n, CanClick{[&ctx, n](Entity e, Point p) {
            ctx.set_focus(e);
            if (!ctx.ecs().is_valid(e)) return;
            auto& s = *ctx.get<TextInputState>(n);
            const float x = std::max(0.f, n->world.unmap(p).x - n->style.padding.left);
            const auto& m = ctx.text_measurer();
            Text prefix{.scale = ctx.theme().scale_body, .wrap = false};
            float best = x, width = 0.f;
            s.caret = 0;
            for (std::size_t i = 0; i < s.value.size();) {
                const auto next = adjacent(s.value, i, true);
                if (m.measure) {
                    prefix.content.append(s.value, i, next - i);
                    width = m.measure(m.userdata, prefix, 0).width;
                } else width += 8.f * prefix.scale;
                const float distance = std::abs(x - width);
                if (distance < best) {
                    best = distance;
                    s.caret = next;
                }
                if (width >= x) break;
                i = next;
            }
            refresh_input(ctx, n, false);
        }, !o.disabled});
        ctx.attach<CanKey>(n, CanKey{
            .on_key = [&ctx, n](Entity, Key k, Modifiers) { return edit(ctx, n, k); },
            .on_char = [&ctx, n](Entity, char32_t cp) {
                const auto bytes = encode(cp);
                if (bytes.empty()) return false;
                auto& s = *ctx.get<TextInputState>(n);
                s.value.insert(s.caret, bytes);
                s.caret += bytes.size();
                refresh_input(ctx, n, true);
                return true;
            }, .enabled = !o.disabled});
        refresh_input(ctx, n, false);
        return n;
    }

    bool set_input_text(Context& ctx, UINode* n, std::string value, bool notify) {
        auto* s = ctx.get<TextInputState>(n);
        if (!s) return false;
        const bool changed = s->value != value;
        s->value = std::move(value);
        s->caret = s->value.size();
        refresh_input(ctx, n, notify && changed);
        return true;
    }

    std::string_view input_text(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<TextInputState>(n);
        return s ? std::string_view(s->value) : std::string_view{};
    }

    TabsHandle make_tabs(Context& ctx, UINode* parent, std::span<const std::string_view> labels, TabsOptions o) {
        o.style.mode = Mode::Column;
        o.style.gap = 12;
        TabsHandle h;
        h.root = ctx.create(parent, o.style);
        if (!h.root) return {};
        h.bar = ctx.create(h.root, {.mode = Mode::Row, .gap = 6});
        const auto height = o.style.height == L{} ? L{} : L::fill();
        h.content = ctx.create(h.root, {.height = height});
        TabsState s;
        s.on_change = std::move(o.on_change);
        for (std::size_t i = 0; i < labels.size(); ++i) {
            auto* button = make_button(ctx, h.bar, std::string(labels[i]), {
                .variant = ButtonVariant::Ghost,
                .on_click = [&ctx, root = h.root, i] { set_active_tab(ctx, root, i, true); }});
            s.buttons.push_back(button);
            s.labels.push_back(ctx.get<ButtonState>(button)->label);
            s.pages.push_back(ctx.create(h.content, {.mode = Mode::Column}));
        }
        h.pages = s.pages;
        ctx.attach<TabsState>(h.root, std::move(s));
        if (!labels.empty()) set_active_tab(ctx, h.root, std::min(o.initial, labels.size() - 1));
        return h;
    }

    bool set_active_tab(Context& ctx, UINode* n, std::size_t index, bool notify) {
        auto* s = ctx.get<TabsState>(n);
        if (!s || index >= s->pages.size()) return false;
        const auto e = n->data.get_entity();
        const bool changed = std::exchange(s->active, index) != index;
        for (std::size_t i = 0; i < s->pages.size(); ++i) {
            auto* button = s->buttons[i];
            ctx.get<ButtonState>(button)->variant = i == index ? ButtonVariant::Primary : ButtonVariant::Ghost;
            paint_button(ctx, button);
            ctx.set_visible(s->pages[i], i == index);
            // 隐藏旧页可能触发焦点回调，重新获取组件并尊重回调的新选择。
            if (!ctx.ecs().is_valid(e)) return false;
            s = ctx.get<TabsState>(n);
            if (!s || s->active != index) return false;
        }
        if (notify && changed) emit(ctx, n, &TabsState::on_change, index);
        return true;
    }

    std::size_t active_tab(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<TabsState>(n);
        return s ? s->active : 0;
    }

    namespace {
        void paint_scrollbar(Context& ctx, UINode* n, bool animate) {
            const auto* sp = ctx.get<ScrollViewState>(n);
            if (!sp) return;
            const auto& s = *sp;
            auto* bar = ctx.resolve(s.scrollbar);
            auto* thumb = ctx.resolve(s.thumb);
            if (!bar || !thumb) return;
            const auto& t = ctx.theme();
            const auto& st = s.scrollbar_style;
            const bool expanded = s.bar_hovered || s.bar_dragging;
            const auto track_idle = st.track.value_or(Color::transparent());
            const auto track_exp = st.track_hover.value_or(st.track.value_or(t.track.with_alpha(120)));
            const auto track = expanded ? track_exp : track_idle;
            const auto thumb_idle = st.thumb.value_or(t.control_border.with_alpha(150));
            const auto thumb_exp = st.thumb_hover.value_or(st.thumb.value_or(t.text_muted));
            const auto thumb_drg = st.thumb_drag.value_or(t.primary);
            const auto color = s.bar_dragging ? thumb_drg : expanded ? thumb_exp : thumb_idle;
            auto visual = animate && ctx.get<Visual>(thumb) ? *ctx.get<Visual>(thumb) : Visual{};
            visual.radius = expanded ? st.radius_hover : st.radius;
            if (animate) {
                anim::to(ctx, thumb, AnimProp::Width, expanded ? st.width_hover : st.width, .14);
                anim::color_to(ctx, thumb, AnimProp::Background, color, .14);
                anim::color_to(ctx, bar, AnimProp::Background, track, .14);
            } else {
                visual.background = color;
                ctx.set_visual(bar, {.background = track, .radius = st.track_radius});
                ctx.handle(thumb).edit_style([w = expanded ? st.width_hover : st.width](Style& ts) {
                    ts.width = L::px(w);
                });
            }
            ctx.set_visual(thumb, visual);
        }

        float thumb_height(float bar_h, float vh, float ch) {
            return std::clamp(bar_h * (vh / ch), std::min(28.f, bar_h), bar_h);
        }

        void drag_scrollbar(Context& ctx, UINode* n, Point p, bool active) {
            auto* sp = ctx.get<ScrollViewState>(n);
            if (!sp) return;
            auto& s = *sp;
            if (!active) {
                if (std::exchange(s.bar_dragging, false)) paint_scrollbar(ctx, n, true);
                return;
            }
            auto* vp = ctx.resolve(s.viewport);
            auto* ct = ctx.resolve(s.content);
            auto* bar_n = ctx.resolve(s.scrollbar);
            auto* thumb_n = ctx.resolve(s.thumb);
            if (!vp || !ct || !bar_n || !thumb_n) return;
            const float vh = vp->box.height, ch = ct->box.height;
            const float max_scroll = std::max(0.f, ch - vh);
            if (!s.bar_dragging) set_scroll_y(ctx, n, s.offset_y);
            if (max_scroll <= 0.f) return;
            const auto& bar = *bar_n;
            const float local_y = bar.world.unmap(p).y - bar.style.padding.top;
            const float bar_h = std::max(1.f, bar.box.height - bar.style.padding.vertical());
            const float thumb_h = thumb_n->box.height > 0.f ? thumb_n->box.height : thumb_height(bar_h, vh, ch);
            const float travel = std::max(0.f, bar_h - thumb_h);
            if (!s.bar_dragging) {
                s.bar_dragging = true;
                const float grab = local_y - thumb_n->style.y;
                s.drag_grab_y = grab >= 0.f && grab <= thumb_h ? grab : thumb_h * .5f;
                paint_scrollbar(ctx, n, true);
            }
            if (travel > 0.f) {
                const float ratio = std::clamp((local_y - s.drag_grab_y) / travel, 0.f, 1.f);
                set_scroll_y(ctx, n, ratio * max_scroll, true);
            }
        }
    }

    ScrollViewHandle make_scroll_view(Context& ctx, UINode* parent, Style style, ScrollOptions o) {
        style.mode = Mode::Row;
        style.gap = 2;
        auto* n = ctx.create(parent, style);
        if (!n) return {};
        auto* viewport = ctx.create(n, {.width = L::fill(), .height = L::fill(), .align = Align::Start});
        auto* content = ctx.create(viewport, {.mode = Mode::Column, .width = L::fill(),
                                             .padding = o.content_padding, .gap = o.content_gap});
        auto* bar = ctx.create_panel(n, {.mode = Mode::Stack, .width = L::px(12), .height = L::fill(),
                                        .padding = 2, .align = Align::End, .hidden = !o.show_scrollbar});
        // Stack 的 End 同时对齐两轴；用满高列保证滑块只靠右，纵向从顶部起算。
        auto* rail = ctx.create(bar, {.mode = Mode::Column, .width = L::fill(), .height = L::fill(), .align = Align::End});
        auto* thumb = ctx.create_panel(rail, {.width = L::px(4), .height = L::px(0), .opacity = 0.f});
        const Entity root_e = n->data.get_entity();
        const Entity content_e = content->data.get_entity();
        ctx.attach<ScrollViewState>(n, ScrollViewState{
            0, o.wheel_step, viewport->data.get_entity(), content_e, bar->data.get_entity(),
            thumb->data.get_entity(), false, false, 0.f, o.show_scrollbar, o.scrollbar_style, std::move(o.on_scroll)});
        ctx.attach<ContentSlot>(n, ContentSlot{content_e});
        paint_scrollbar(ctx, n, false);
        ctx.attach<CanHover>(bar, CanHover{[&ctx, root_e](Entity, bool hovered) {
            auto* rn = ctx.resolve(root_e);
            auto* s = ctx.get<ScrollViewState>(rn);
            if (!s) return;
            s->bar_hovered = hovered;
            if (hovered) set_scroll_y(ctx, rn, s->offset_y);
            paint_scrollbar(ctx, rn, true);
        }});
        ctx.attach<CanDrag>(bar, CanDrag{[&ctx, root_e](Entity, Point p, bool active, bool) {
            if (auto* rn = ctx.resolve(root_e)) drag_scrollbar(ctx, rn, p, active);
        }});
        ctx.attach<CanFocus>(n, CanFocus{});
        ctx.attach<CanKey>(n, CanKey{.on_key = [&ctx, root_e](Entity, Key key, Modifiers) {
            auto* rn = ctx.resolve(root_e);
            const auto* s = ctx.get<ScrollViewState>(rn);
            auto* vp = s ? ctx.resolve(s->viewport) : nullptr;
            auto* ct = s ? ctx.resolve(s->content) : nullptr;
            if (!s || !vp || !ct) return false;
            const float page = .85f * vp->box.height;
            float y = s->offset_y;
            switch (key) {
            case Key::PageUp: y -= page; break;
            case Key::PageDown: y += page; break;
            case Key::Home: y = 0.f; break;
            case Key::End: y = ct->box.height; break;
            default: return false;
            }
            const float before = s->offset_y;
            set_scroll_y(ctx, rn, y, true);
            return scroll_y(ctx, rn) != before;
        }});
        ctx.attach<CanScroll>(n, CanScroll{[&ctx, root_e](Entity, float, float dy) {
            auto* rn = ctx.resolve(root_e);
            const auto* s = ctx.get<ScrollViewState>(rn);
            if (!s) return false;
            const float before = s->offset_y;
            set_scroll_y(ctx, rn, before - s->wheel_step * dy, true);
            return scroll_y(ctx, rn) != before;
        }});
        return {n, content};
    }

    namespace {
        bool apply_scroll(Context& ctx, UINode* n, ScrollViewState& s, float y, bool notify) {
            bool changed = false;
            auto* bar_n = ctx.resolve(s.scrollbar);
            const bool hide_bar = !s.show_scrollbar;
            if (bar_n && bar_n->style.hidden != hide_bar) {
                auto bar_style = bar_n->style;
                bar_style.hidden = hide_bar;
                ctx.set_style(bar_n, bar_style);
                changed = true;
            }
            auto* vp = ctx.resolve(s.viewport);
            auto* ct = ctx.resolve(s.content);
            if (!vp || !ct || !vp->placed) {
                s.offset_y = std::isfinite(y) && y > 0.f ? y : 0.f;
                return changed;
            }
            const float before = s.offset_y;
            const float vh = vp->box.height, ch = ct->box.height;
            const float max_scroll = std::max(0.f, ch - vh);
            s.offset_y = std::clamp(std::isfinite(y) ? y : 0.f, 0.f, max_scroll);
            const float target_cy = -s.offset_y;
            if (ct->style.y != target_cy) {
                auto content = ct->style;
                content.y = target_cy;
                ctx.set_style(ct, content);
                changed = true;
            }
            auto* thumb_n = ctx.resolve(s.thumb);
            if (bar_n && thumb_n) {
                const auto& bar = *bar_n;
                const float bar_h = std::max(0.f, (bar.box.height > 0.f ? bar.box.height : vh) - bar.style.padding.vertical());
                const bool visible = s.show_scrollbar && max_scroll > 0.f && bar_h > 0.f;
                const float thumb_h = visible ? thumb_height(bar_h, vh, ch) : 0.f;
                const float travel = std::max(0.f, bar_h - thumb_h);
                const float thumb_y = visible && travel > 0.f ? (s.offset_y / max_scroll) * travel : 0.f;
                const float thumb_opacity = float(visible);
                const auto next_h = L::px(thumb_h);
                auto thumb = thumb_n->style;
                if (thumb.height.unit != next_h.unit || thumb.height.value != next_h.value ||
                    thumb.y != thumb_y || thumb.opacity != thumb_opacity) {
                    thumb.height = next_h;
                    thumb.y = thumb_y;
                    thumb.opacity = thumb_opacity;
                    ctx.set_style(thumb_n, thumb);
                    changed = true;
                }
            }
            if (notify && s.offset_y != before) emit(ctx, n, &ScrollViewState::on_scroll, s.offset_y);
            return changed;
        }
    }

    bool set_scroll_y(Context& ctx, UINode* n, float y, bool notify) {
        auto* s = ctx.get<ScrollViewState>(n);
        if (!s) return false;
        (void)apply_scroll(ctx, n, *s, y, notify);
        return true;
    }

    float scroll_y(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<ScrollViewState>(n);
        return s ? s->offset_y : 0;
    }

    bool sync_scroll_view(Context& ctx, UINode* n) {
        auto* s = ctx.get<ScrollViewState>(n);
        return s && apply_scroll(ctx, n, *s, s->offset_y, false);
    }

    bool set_show_scrollbar(Context& ctx, UINode* n, bool show) {
        auto* s = ctx.get<ScrollViewState>(n);
        if (!s) return false;
        if (s->show_scrollbar != show) {
            s->show_scrollbar = show;
            (void)apply_scroll(ctx, n, *s, s->offset_y, false);
        }
        return true;
    }

    bool set_scrollbar_style(Context& ctx, UINode* n, ScrollbarStyle style) {
        auto* s = ctx.get<ScrollViewState>(n);
        if (!s) return false;
        s->scrollbar_style = style;
        paint_scrollbar(ctx, n, false);
        return true;
    }

    namespace internal {
        bool sync_scroll_views(Context& ctx) {
            bool any = false;
            auto& ecs = ctx.ecs();
            for (auto [e, s] : ecs.view<ScrollViewState>()) {
                auto* b = ecs.get_component_raw<BaseComponent>(e);
                if (b && b->node && apply_scroll(ctx, b->node, s, s.offset_y, false)) any = true;
            }
            return any;
        }
    }
} // namespace aui0::ui

#include <aui0/ui/widgets.h>
#include <aui0/ui/anim.h>
#include <aui0/ui/canvas.h>
#include <aui0/ui/svg.h>

#include <algorithm>
#include <cmath>
#include <format>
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
        if (o.style.height == L{}) o.style.height = L::px(30);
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
                                               track, fill, thumb, std::move(o.on_change), o.is_integral});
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
            const float step = s->step > 0 ? s->step : s->is_integral ? 1.f : (s->max - s->min) / 20;
            return set_slider_value(ctx, n, s->value + (key == Key::Left ? -step : step), true);
        }, .enabled = !o.disabled});
        set_slider_value(ctx, n, o.value);
        paint_slider(ctx, n);
        ctx.set_class(n, "aui-slider", true);
        ctx.set_class(track, "aui-slider-track", true);
        ctx.set_class(fill, "aui-slider-fill", true);
        ctx.set_class(thumb, "aui-slider-thumb", true);
        return n;
    }

    bool set_slider_value(Context& ctx, UINode* n, float value, bool notify) {
        auto* s = ctx.get<SliderState>(n);
        if (!s) return false;
        if (std::isnan(value)) value = s->min;
        if (s->step > 0 && value > s->min && value < s->max)
            value = s->min + std::round((value - s->min) / s->step) * s->step;
        value = std::clamp(value, s->min, s->max);
        auto* data = ctx.handle(n).ensure_data();
        if (s->is_integral) {
            value = std::round(value);
            *data = value >= 0x1p63f ? INT64_MAX : value <= -0x1p63f ? INT64_MIN : std::int64_t(value);
        } else *data = double(value);
        const bool changed = std::exchange(s->value, value) != value;
        const float ratio = s->max > s->min ? (value - s->min) / (s->max - s->min) : 0;
        fraction(ctx, s->fill, ratio);
        fraction(ctx, ctx.get<SliderSpacer>(n)->node, ratio);
        if (auto* group = ctx.get<SliderNState>(n->parent); group && !group->updating) {
            const auto h = ctx.handle(n);
            detail::sync_channels(ctx.handle(n->parent), notify);
            if (!h) return true;
        }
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

        std::size_t clamp_utf8(std::string_view text, std::size_t pos) noexcept {
            if (pos >= text.size()) return text.size();
            while (pos > 0 && continuation(text[pos])) --pos;
            return pos;
        }

        bool is_word_byte(unsigned char c) noexcept {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80;
        }

        std::size_t word_jump(std::string_view text, std::size_t at, bool forward) {
            if (forward) {
                while (at < text.size() && !is_word_byte(static_cast<unsigned char>(text[at])))
                    at = adjacent(text, at, true);
                while (at < text.size() && is_word_byte(static_cast<unsigned char>(text[at])))
                    at = adjacent(text, at, true);
            } else {
                while (at > 0) {
                    const auto prev = adjacent(text, at, false);
                    if (is_word_byte(static_cast<unsigned char>(text[prev]))) break;
                    at = prev;
                }
                while (at > 0) {
                    const auto prev = adjacent(text, at, false);
                    if (!is_word_byte(static_cast<unsigned char>(text[prev]))) break;
                    at = prev;
                }
            }
            return at;
        }

        std::size_t line_start_of(std::string_view text, std::size_t pos) noexcept {
            pos = std::min(pos, text.size());
            while (pos > 0 && text[pos - 1] != '\n') --pos;
            return pos;
        }

        std::size_t line_end_of(std::string_view text, std::size_t pos) noexcept {
            pos = std::min(pos, text.size());
            while (pos < text.size() && text[pos] != '\n') ++pos;
            return pos;
        }

        float measure_span_width(Context& ctx, std::string_view span, float scale) {
            if (span.empty()) return 0.f;
            const auto& m = ctx.text_measurer();
            if (m.measure) {
                Text t{.content = std::string(span), .scale = scale, .wrap = false};
                return m.measure(m.userdata, t, 0).width;
            }
            return 8.f * scale * float(std::count_if(span.begin(), span.end(), [](char c) { return !continuation(c); }));
        }

        // 先倍增探测，再在 UTF-8 边界索引上二分；窄行无需测量整段剩余文本。
        std::size_t fit_prefix(Context& ctx, std::string_view line, float x, float scale, bool nearest) {
            std::vector<std::size_t> offsets{0};
            std::size_t lo = 0, hi = 1;
            float left = 0.f, right = 0.f;
            for (;;) {
                while (offsets.size() <= hi && offsets.back() < line.size())
                    offsets.push_back(adjacent(line, offsets.back(), true));
                hi = offsets.size() - 1;
                right = measure_span_width(ctx, line.substr(0, offsets[hi]), scale);
                if (right > x || (nearest && right == x)) break;
                if (offsets[hi] == line.size()) return line.size();
                left = right;
                lo = hi;
                hi *= 2;
            }
            while (hi - lo > 1) {
                const auto mid = lo + (hi - lo) / 2;
                const float w = measure_span_width(ctx, line.substr(0, offsets[mid]), scale);
                if (w > x || (nearest && w == x)) { hi = mid; right = w; }
                else { lo = mid; left = w; }
            }
            return offsets[nearest && right - x < x - left ? hi : lo];
        }

        std::size_t hit_test_line(Context& ctx, std::string_view line, float target_x, float scale) {
            if (target_x <= 0.f || line.empty()) return 0;
            return fit_prefix(ctx, line, target_x, scale, true);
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

        void sync_text_selection(Context& ctx, UINode* text_node, std::size_t anchor, std::size_t caret, bool focused) {
            if (!text_node) return;
            const std::size_t s0 = focused ? std::min(anchor, caret) : 0;
            const std::size_t s1 = focused ? std::max(anchor, caret) : 0;
            const TextSelection desired{s0, s1, ctx.theme().primary.with_alpha(115)};
            if (auto* cur = ctx.get<TextSelection>(text_node)) {
                if (*cur == desired) return;
                *cur = desired;
            } else if (s0 < s1) {
                ctx.attach<TextSelection>(text_node, desired);
            } else {
                return;
            }
            ctx.invalidate_paint(text_node);
        }

        struct EditOutcome {
            bool handled { false };
            bool text_changed { false };
            bool submitted { false };
        };

        struct VisualLine {
            std::size_t start { 0 };
            std::size_t end { 0 };
        };

        /// 统一文本编辑核心（供 TextInput 与 TextArea 共用）。
        EditOutcome edit_text_buffer(Context& ctx, std::string& value, std::size_t& anchor, std::size_t& caret,
                                     Key key, Modifiers mods, bool multiline, float scale,
                                     const std::vector<VisualLine>* visual_lines = nullptr) {
            const bool shift = has_mod(mods, Modifiers::Shift);
            const bool ctrl = has_mod(mods, Modifiers::Control) || has_mod(mods, Modifiers::Super);
            const std::size_t sel0 = std::min(anchor, caret);
            const std::size_t sel1 = std::max(anchor, caret);
            const bool has_sel = sel0 < sel1;

            auto move_to = [&](std::size_t target) {
                caret = clamp_utf8(value, target);
                if (!shift) anchor = caret;
            };
            auto erase_selection = [&]() -> bool {
                if (!has_sel) return false;
                value.erase(sel0, sel1 - sel0);
                caret = anchor = sel0;
                return true;
            };
            auto find_vline = [&](std::size_t pos) -> std::size_t {
                if (!visual_lines || visual_lines->empty()) return 0;
                std::size_t best = 0;
                for (std::size_t i = 0; i < visual_lines->size(); ++i) {
                    if (pos >= (*visual_lines)[i].start) best = i;
                }
                return best;
            };

            if (ctrl) {
                switch (key) {
                case Key::A:
                    anchor = 0;
                    caret = value.size();
                    return {true, false, false};
                case Key::C:
                    if (has_sel && ctx.clipboard().set_text)
                        ctx.clipboard().set_text(ctx.clipboard().userdata, std::string_view(value).substr(sel0, sel1 - sel0));
                    return {true, false, false};
                case Key::X:
                    if (has_sel && ctx.clipboard().set_text) {
                        ctx.clipboard().set_text(ctx.clipboard().userdata, std::string_view(value).substr(sel0, sel1 - sel0));
                        erase_selection();
                        return {true, true, false};
                    }
                    return {true, false, false};
                case Key::V:
                    if (ctx.clipboard().get_text) {
                        std::string clip = ctx.clipboard().get_text(ctx.clipboard().userdata);
                        std::string clean;
                        clean.reserve(clip.size());
                        for (std::size_t i = 0; i < clip.size(); ++i) {
                            if (clip[i] == '\r') {
                                if (i + 1 < clip.size() && clip[i + 1] == '\n') ++i;
                                clean.push_back(multiline ? '\n' : ' ');
                            } else if (clip[i] == '\n') {
                                clean.push_back(multiline ? '\n' : ' ');
                            } else {
                                clean.push_back(clip[i]);
                            }
                        }
                        if (clean.empty()) return {true, false, false};
                        const std::size_t dst = has_sel ? sel0 : caret;
                        const std::size_t len = has_sel ? (sel1 - sel0) : 0;
                        value.replace(dst, len, clean);
                        caret = anchor = dst + clean.size();
                        return {true, true, false};
                    }
                    return {true, false, false};
                case Key::Left:
                    move_to(word_jump(value, caret, false));
                    return {true, false, false};
                case Key::Right:
                    move_to(word_jump(value, caret, true));
                    return {true, false, false};
                case Key::Home:
                    move_to(0);
                    return {true, false, false};
                case Key::End:
                    move_to(value.size());
                    return {true, false, false};
                default:
                    break;
                }
            }

            switch (key) {
            case Key::Home:
                if (multiline && visual_lines && !visual_lines->empty())
                    move_to((*visual_lines)[find_vline(caret)].start);
                else
                    move_to(multiline ? line_start_of(value, caret) : 0);
                return {true, false, false};
            case Key::End:
                if (multiline && visual_lines && !visual_lines->empty())
                    move_to((*visual_lines)[find_vline(caret)].end);
                else
                    move_to(multiline ? line_end_of(value, caret) : value.size());
                return {true, false, false};
            case Key::Left:
                if (!shift && has_sel) move_to(sel0);
                else move_to(adjacent(value, caret, false));
                return {true, false, false};
            case Key::Right:
                if (!shift && has_sel) move_to(sel1);
                else move_to(adjacent(value, caret, true));
                return {true, false, false};
            case Key::Up:
            case Key::Down: {
                if (!multiline) return {false, false, false};
                if (visual_lines && !visual_lines->empty()) {
                    const std::size_t vi = find_vline(caret);
                    const auto& cur = (*visual_lines)[vi];
                    const std::size_t col_b = std::min(caret, cur.end) - std::min(caret, cur.start);
                    const float col_x = measure_span_width(ctx, std::string_view(value).substr(cur.start, col_b), scale);
                    if (key == Key::Up) {
                        if (vi == 0) {
                            move_to(0);
                        } else {
                            const auto& prev = (*visual_lines)[vi - 1];
                            const std::size_t off = hit_test_line(ctx, std::string_view(value).substr(prev.start, prev.end - prev.start), col_x, scale);
                            move_to(prev.start + off);
                        }
                    } else {
                        if (vi + 1 >= visual_lines->size()) {
                            move_to(value.size());
                        } else {
                            const auto& nxt = (*visual_lines)[vi + 1];
                            const std::size_t off = hit_test_line(ctx, std::string_view(value).substr(nxt.start, nxt.end - nxt.start), col_x, scale);
                            move_to(nxt.start + off);
                        }
                    }
                    return {true, false, false};
                }
                const std::size_t cur_start = line_start_of(value, caret);
                const std::size_t cur_end = line_end_of(value, caret);
                const float col_x = measure_span_width(ctx, std::string_view(value).substr(cur_start, caret - cur_start), scale);
                if (key == Key::Up) {
                    if (cur_start == 0) {
                        move_to(0);
                    } else {
                        const std::size_t prev_end = cur_start - 1;
                        const std::size_t prev_start = line_start_of(value, prev_end);
                        const std::size_t off = hit_test_line(ctx, std::string_view(value).substr(prev_start, prev_end - prev_start), col_x, scale);
                        move_to(prev_start + off);
                    }
                } else {
                    if (cur_end >= value.size()) {
                        move_to(value.size());
                    } else {
                        const std::size_t next_start = cur_end + 1;
                        const std::size_t next_end = line_end_of(value, next_start);
                        const std::size_t off = hit_test_line(ctx, std::string_view(value).substr(next_start, next_end - next_start), col_x, scale);
                        move_to(next_start + off);
                    }
                }
                return {true, false, false};
            }
            case Key::Backspace:
            case Key::Delete: {
                if (erase_selection()) return {true, true, false};
                const auto other = adjacent(value, caret, key == Key::Delete);
                const auto start = std::min(other, caret);
                const auto len = std::max(other, caret) - start;
                if (len > 0) {
                    value.erase(start, len);
                    caret = anchor = start;
                    return {true, true, false};
                }
                return {true, false, false};
            }
            case Key::Enter:
                if (multiline) {
                    (void)erase_selection();
                    value.insert(caret, 1, '\n');
                    ++caret;
                    anchor = caret;
                    return {true, true, false};
                }
                return {true, false, true};
            default:
                return {false, false, false};
            }
        }

        void insert_text_char(std::string& value, std::size_t& anchor, std::size_t& caret, std::string_view bytes) {
            const std::size_t sel0 = std::min(anchor, caret);
            const std::size_t sel1 = std::max(anchor, caret);
            if (sel0 < sel1) {
                value.erase(sel0, sel1 - sel0);
                caret = sel0;
            }
            value.insert(caret, bytes);
            caret += bytes.size();
            anchor = caret;
        }

        void refresh_input(Context& ctx, UINode* n, bool notify) {
            auto& s = *ctx.get<TextInputState>(n);
            const auto& t = ctx.theme();
            const bool focused = ctx.get<CanFocus>(n)->focused;
            Text text{.content = s.value.empty() ? s.placeholder : s.value,
                      .color = s.value.empty() ? t.text_disabled : t.text, .scale = t.scale_body, .wrap = false};
            ctx.set_text_props(s.text_node, text);
            sync_text_selection(ctx, s.text_node, s.anchor, s.caret, focused && !s.value.empty());
            auto style = s.caret_node->style;
            style.x = measure_span_width(ctx, std::string_view(s.value).substr(0, s.caret), t.scale_body);
            style.height = L::px(std::round(8.f * t.scale_body * 1.1f));
            s.caret_visible = focused;
            style.opacity = s.caret_visible ? 1.f : 0.f;
            ctx.set_style(s.caret_node, style);
            if (notify) emit(ctx, n, &TextInputState::on_change, s.value);
        }

        bool edit(Context& ctx, UINode* n, Key key, Modifiers mods) {
            auto& s = *ctx.get<TextInputState>(n);
            const auto out = edit_text_buffer(ctx, s.value, s.anchor, s.caret, key, mods, false, ctx.theme().scale_body);
            if (!out.handled) return false;
            if (out.submitted) {
                emit(ctx, n, &TextInputState::on_submit, s.value);
                return true;
            }
            refresh_input(ctx, n, out.text_changed);
            return true;
        }

        // ==================== TextArea 内部辅助 ====================
        char32_t decode_utf8_at(std::string_view sv, std::size_t i) noexcept {
            if (i >= sv.size()) return 0;
            const auto b0 = static_cast<unsigned char>(sv[i]);
            if (b0 < 0x80) return b0;
            if ((b0 & 0xE0) == 0xC0 && i + 1 < sv.size())
                return ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(sv[i + 1]) & 0x3Fu);
            if ((b0 & 0xF0) == 0xE0 && i + 2 < sv.size())
                return ((b0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(sv[i + 1]) & 0x3Fu) << 6)
                     | (static_cast<unsigned char>(sv[i + 2]) & 0x3Fu);
            if ((b0 & 0xF8) == 0xF0 && i + 3 < sv.size())
                return ((b0 & 0x07u) << 18) | ((static_cast<unsigned char>(sv[i + 1]) & 0x3Fu) << 12)
                     | ((static_cast<unsigned char>(sv[i + 2]) & 0x3Fu) << 6)
                     | (static_cast<unsigned char>(sv[i + 3]) & 0x3Fu);
            return 0xFFFD;
        }

        /// 按与渲染器一致的自动换行规则将文本拆分为视觉行（字节区间）。
        std::vector<VisualLine> build_visual_lines(Context& ctx, std::string_view sv, float scale, bool wrap, float max_w) {
            std::vector<VisualLine> lines;
            const bool bounded = wrap && max_w > 0.f && max_w < 1e20f;
            std::size_t start = 0;
            for (;;) {
                const auto end = line_end_of(sv, start);
                while (bounded && start < end) {
                    const auto rest = sv.substr(start, end - start);
                    auto fit = fit_prefix(ctx, rest, max_w, scale, false);
                    if (!fit) fit = adjacent(rest, 0, true);
                    if (fit == rest.size()) break;
                    const auto space = rest.rfind(' ', fit);
                    const bool split = space != std::string_view::npos && space > 0 && decode_utf8_at(rest, fit) < 0x2E80;
                    lines.push_back({start, start + (split ? space : fit)});
                    start += split ? space + 1 : fit;
                }
                lines.push_back({start, end});
                if (end == sv.size()) break;
                start = end + 1;
            }
            return lines;
        }

        void refresh_text_area(Context& ctx, UINode* n, bool notify) {
            auto* s = ctx.get<TextAreaState>(n);
            if (!s) return;
            auto* text_node = ctx.resolve(s->text_entity);
            auto* caret_node = ctx.resolve(s->caret_entity);
            auto* scroll_root = ctx.resolve(s->scroll_root);
            const auto& t = ctx.theme();
            const bool focused = ctx.get<CanFocus>(n) && ctx.get<CanFocus>(n)->focused;

            if (text_node) {
                Text text{.content = s->value.empty() ? s->placeholder : s->value,
                          .color = s->value.empty() ? t.text_disabled : t.text,
                          .scale = t.scale_body,
                          .wrap = s->wrap,
                          .line_height = 1.35f};
                ctx.set_text_props(text_node, text);
                sync_text_selection(ctx, text_node, s->anchor, s->caret, focused && !s->value.empty());
            }

            if (caret_node) {
                const float px = std::clamp(t.scale_body * 8.f, 6.f, 256.f);
                const float line_step = px * 1.35f;
                const float max_w = (text_node && text_node->box.width > 0.f)
                    ? std::max(0.f, text_node->box.width - text_node->style.padding.horizontal())
                    : 0.f;
                s->last_text_width = max_w;
                const auto lines = build_visual_lines(ctx, s->value, t.scale_body, s->wrap, max_w);
                std::size_t line_idx = 0;
                for (std::size_t idx = 0; idx < lines.size(); ++idx) {
                    if (s->caret >= lines[idx].start && s->caret <= lines[idx].end) {
                        line_idx = idx;
                    } else if (s->caret > lines[idx].end) {
                        line_idx = idx;
                    }
                }
                const auto& cur = lines[line_idx];
                const std::size_t col_bytes = std::min(s->caret, cur.end) - std::min(s->caret, cur.start);
                const float cx = measure_span_width(ctx, std::string_view(s->value).substr(cur.start, col_bytes), t.scale_body);
                const float cy = float(line_idx) * line_step;
                auto cs = caret_node->style;
                cs.x = cx;
                cs.y = cy;
                cs.height = L::px(std::round(px * 1.15f));
                s->caret_visible = focused;
                cs.opacity = s->caret_visible ? 1.f : 0.f;
                ctx.set_style(caret_node, cs);

                if (scroll_root) {
                    if (auto* sv = ctx.get<ScrollViewState>(scroll_root)) {
                        if (auto* vp = ctx.resolve(sv->viewport); vp && vp->box.height > line_step) {
                            s->last_vp_height = vp->box.height;
                            const float cur_y = sv->offset_y;
                            const float pad_v = 10.f;
                            if (cy < cur_y) {
                                (void)set_scroll_y(ctx, scroll_root, cy, false);
                            } else if (cy + line_step + pad_v * 2.f > cur_y + vp->box.height) {
                                (void)set_scroll_y(ctx, scroll_root, cy + line_step + pad_v * 2.f - vp->box.height, false);
                            }
                        }
                    }
                }
            }
            if (notify) {
                s->pending_ensure_caret = true;
                emit(ctx, n, &TextAreaState::on_change, s->value);
            }
        }

        std::size_t hit_test_text_area(Context& ctx, UINode* n, Point p) {
            auto* s = ctx.get<TextAreaState>(n);
            if (!s) return 0;
            const auto& t = ctx.theme();
            const float px = std::clamp(t.scale_body * 8.f, 6.f, 256.f);
            const float line_step = px * 1.35f;
            auto* text_node = ctx.resolve(s->text_entity);
            Point local{};
            if (text_node) {
                local = text_node->world.unmap(p);
                local.x -= text_node->style.padding.left;
                local.y -= text_node->style.padding.top;
            } else {
                float sy = 0.f;
                if (auto* sr = ctx.resolve(s->scroll_root)) sy = scroll_y(ctx, sr);
                local = n->world.unmap(p);
                local.x -= 10.f;
                local.y = local.y - 10.f + sy;
            }
            const float lx = std::max(0.f, local.x);
            const float ly = std::max(0.f, local.y);
            const float max_w = (text_node && text_node->box.width > 0.f)
                ? std::max(0.f, text_node->box.width - text_node->style.padding.horizontal())
                : 0.f;
            const auto lines = build_visual_lines(ctx, s->value, t.scale_body, s->wrap, max_w);
            const std::size_t target_line = std::min(lines.size() - 1, static_cast<std::size_t>(ly / line_step));
            const auto& line = lines[target_line];
            return line.start + hit_test_line(ctx, std::string_view(s->value).substr(line.start, line.end - line.start), lx, t.scale_body);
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
        ctx.attach<TextInputState>(n, TextInputState{std::move(o.value), std::move(o.placeholder), end, end, o.disabled,
            false, false, text, caret, std::move(o.on_change), std::move(o.on_submit)});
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
        auto place_caret = [&ctx, n](Entity e, Point p, bool extend) {
            if (!extend) ctx.set_focus(e);
            if (!ctx.ecs().is_valid(e)) return;
            auto& s = *ctx.get<TextInputState>(n);
            const float x = std::max(0.f, n->world.unmap(p).x - n->style.padding.left);
            const std::size_t hit = hit_test_line(ctx, s.value, x, ctx.theme().scale_body);
            s.caret = hit;
            if (!extend) s.anchor = hit;
            refresh_input(ctx, n, false);
        };
        ctx.attach<CanClick>(n, CanClick{[place_caret](Entity e, Point p) {
            place_caret(e, p, false);
        }, !o.disabled});
        ctx.attach<CanDrag>(n, CanDrag{[&ctx, n, place_caret](Entity e, Point p, bool, bool ended) {
            auto* s = ctx.get<TextInputState>(n);
            if (!s) return;
            if (ended) {
                s->dragging = false;
                return;
            }
            const bool extend = s->dragging;
            s->dragging = true;
            place_caret(e, p, extend);
        }, !o.disabled});
        ctx.attach<CanKey>(n, CanKey{
            .on_key = [&ctx, n](Entity, Key k, Modifiers mods) { return edit(ctx, n, k, mods); },
            .on_char = [&ctx, n](Entity, char32_t cp) {
                const auto bytes = encode(cp);
                if (bytes.empty()) return false;
                auto& s = *ctx.get<TextInputState>(n);
                insert_text_char(s.value, s.anchor, s.caret, bytes);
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
        s->caret = s->anchor = s->value.size();
        refresh_input(ctx, n, notify && changed);
        return true;
    }

    std::string_view input_text(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<TextInputState>(n);
        return s ? std::string_view(s->value) : std::string_view{};
    }

    bool set_input_selection(Context& ctx, UINode* n, std::size_t anchor, std::size_t caret) {
        auto* s = ctx.get<TextInputState>(n);
        if (!s) return false;
        s->anchor = clamp_utf8(s->value, anchor);
        s->caret = clamp_utf8(s->value, caret);
        refresh_input(ctx, n, false);
        return true;
    }

    std::pair<std::size_t, std::size_t> input_selection(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<TextInputState>(n);
        if (!s) return {0, 0};
        return {std::min(s->anchor, s->caret), std::max(s->anchor, s->caret)};
    }

    // ==================== TextArea ====================
    UINode* make_text_area(Context& ctx, UINode* parent, TextAreaOptions o) {
        const auto& t = ctx.theme();
        o.style.mode = Mode::Stack;
        o.style.align = Align::End;
        o.style.min.width = std::max(o.min_width, o.style.min.width);
        o.style.min.height = std::max(o.min_height, o.style.min.height);
        if (o.max_width > 0.f) o.style.max.width = o.max_width;
        if (o.max_height > 0.f) o.style.max.height = o.max_height;
        if (o.style.width == L{}) o.style.width = L::fill();
        if (o.style.height == L{}) {
            const float init_h = o.max_height > 0.f ? std::min(std::max(o.min_height, 120.f), o.max_height)
                                                    : std::max(o.min_height, 120.f);
            o.style.height = L::px(init_h);
        }
        auto* n = ctx.create_panel(parent, o.style, {t.track, t.control_border, 1, t.radius_md});
        if (!n) return nullptr;

        auto sv = make_scroll_view(ctx, n, {.width = L::fill(), .height = L::fill()},
                                   {.content_padding = 10.f, .content_gap = 0.f, .show_scrollbar = true});
        auto* host = ctx.create(sv.content, {.mode = Mode::Stack, .width = L::fill()});
        auto* text = ctx.create_text(host, {}, {.width = L::fill()}, {.wrap = o.wrap, .line_height = 1.35f});
        const float px = std::clamp(t.scale_body * 8.f, 6.f, 256.f);
        auto* caret = ctx.create_panel(host, {.width = L::px(2), .height = L::px(std::round(px * 1.15f)),
                                              .align = Align::Start, .opacity = 0.f}, {t.text});

        // 右下角 Resize 手柄（直接利用 Stack + Align::End 贴合右下角 16x16，不遮挡 ScrollView 命中）
        auto* grip = ctx.create(n, {.width = L::px(16), .height = L::px(16),
                                    .hidden = (o.resize == ResizeMode::None || o.disabled)});
        VectorCanvas grip_vc;
        grip_vc.commands.push_back(CanvasCmd{
            .kind = CanvasCmdKind::Line,
            .points = {{0.30f, 0.90f}, {0.90f, 0.30f}, {0.58f, 0.90f}, {0.90f, 0.58f}},
            .color = t.text_muted.with_alpha(180),
            .width = 1.4f,
        });
        ctx.attach<VectorCanvas>(grip, std::move(grip_vc));

        const auto end = o.value.size();
        ctx.attach<TextAreaState>(n, TextAreaState{
            .value = std::move(o.value),
            .placeholder = std::move(o.placeholder),
            .caret = end,
            .anchor = end,
            .disabled = o.disabled,
            .wrap = o.wrap,
            .caret_visible = false,
            .resize = o.resize,
            .min_width = o.min_width,
            .min_height = o.min_height,
            .max_width = o.max_width,
            .max_height = o.max_height,
            .scroll_root = sv.root->data.get_entity(),
            .text_entity = text->data.get_entity(),
            .caret_entity = caret->data.get_entity(),
            .grip_entity = grip->data.get_entity(),
            .on_change = std::move(o.on_change),
        });

        ctx.attach<CanDrag>(grip, CanDrag{[&ctx, n](Entity, Point p, bool, bool ended) {
            auto* s = ctx.get<TextAreaState>(n);
            if (!s) return;
            if (ended) {
                s->dragging_resize = false;
                return;
            }
            if (s->disabled || s->resize == ResizeMode::None) return;
            if (!s->dragging_resize) {
                s->dragging_resize = true;
                s->drag_start_w = n->box.width;
                s->drag_start_h = n->box.height;
                s->drag_start_pos = p;
                return;
            }
            const float dx = p.x - s->drag_start_pos.x;
            const float dy = p.y - s->drag_start_pos.y;
            auto st = n->style;
            if (s->resize == ResizeMode::Horizontal || s->resize == ResizeMode::Both) {
                float nw = std::max(s->min_width, s->drag_start_w + dx);
                if (s->max_width > 0.f) nw = std::min(nw, s->max_width);
                st.width = L::px(nw);
            }
            if (s->resize == ResizeMode::Vertical || s->resize == ResizeMode::Both) {
                float nh = std::max(s->min_height, s->drag_start_h + dy);
                if (s->max_height > 0.f) nh = std::min(nh, s->max_height);
                st.height = L::px(nh);
            }
            s->pending_ensure_caret = true;
            ctx.set_style(n, st);
        }, !o.disabled && o.resize != ResizeMode::None});
        set_text_area_resize(ctx, n, o.resize);

        ctx.attach<CanTab>(n, CanTab{.enabled = !o.disabled});
        ctx.attach<CanFocus>(n, CanFocus{[&ctx, n](Entity e, bool focus) {
            auto visual = *ctx.get<Visual>(n);
            visual.border_width = focus ? 2.f : 1.f;
            ctx.set_visual(n, visual);
            anim::color_to(ctx, n, AnimProp::BorderColor, focus ? ctx.theme().focus_ring : ctx.theme().control_border, .14);
            if (focus) {
                ctx.attach<CanTick>(n, CanTick{.interval_sec = .5, .on_tick = [&ctx, n](Entity, double) {
                    auto* s = ctx.get<TextAreaState>(n);
                    if (!s) return false;
                    s->caret_visible = !s->caret_visible;
                    if (auto* cn = ctx.resolve(s->caret_entity)) {
                        auto cs = cn->style;
                        cs.opacity = s->caret_visible ? 1.f : 0.f;
                        ctx.set_style(cn, cs);
                    }
                    return true;
                }});
            } else {
                ctx.ecs().remove_component<CanTick>(e);
            }
            refresh_text_area(ctx, n, false);
        }, !o.disabled});

        auto place_ta_caret = [&ctx, n](Entity e, Point p, bool extend) {
            if (!extend) ctx.set_focus(e);
            if (!ctx.ecs().is_valid(e)) return;
            auto* s = ctx.get<TextAreaState>(n);
            if (!s) return;
            const std::size_t hit = hit_test_text_area(ctx, n, p);
            s->caret = hit;
            if (!extend) s->anchor = hit;
            refresh_text_area(ctx, n, false);
        };
        ctx.attach<CanClick>(n, CanClick{[place_ta_caret](Entity e, Point p) {
            place_ta_caret(e, p, false);
        }, !o.disabled});
        ctx.attach<CanDrag>(n, CanDrag{[&ctx, n, place_ta_caret](Entity e, Point p, bool, bool ended) {
            auto* s = ctx.get<TextAreaState>(n);
            if (!s) return;
            if (ended) {
                s->dragging_sel = false;
                return;
            }
            const bool extend = s->dragging_sel;
            s->dragging_sel = true;
            place_ta_caret(e, p, extend);
        }, !o.disabled});

        ctx.attach<CanKey>(n, CanKey{
            .on_key = [&ctx, n](Entity, Key k, Modifiers mods) {
                auto* s = ctx.get<TextAreaState>(n);
                if (!s) return false;
                auto* tn = ctx.resolve(s->text_entity);
                const float max_w = (tn && tn->box.width > 0.f)
                    ? std::max(0.f, tn->box.width - tn->style.padding.horizontal()) : 0.f;
                const auto vlines = build_visual_lines(ctx, s->value, ctx.theme().scale_body, s->wrap, max_w);
                const auto out = edit_text_buffer(ctx, s->value, s->anchor, s->caret, k, mods, true,
                                                  ctx.theme().scale_body, &vlines);
                if (!out.handled) return false;
                s->pending_ensure_caret = true;
                refresh_text_area(ctx, n, out.text_changed);
                return true;
            },
            .on_char = [&ctx, n](Entity, char32_t cp) {
                const auto bytes = encode(cp);
                if (bytes.empty()) return false;
                auto* s = ctx.get<TextAreaState>(n);
                if (!s) return false;
                insert_text_char(s->value, s->anchor, s->caret, bytes);
                refresh_text_area(ctx, n, true);
                return true;
            },
            .enabled = !o.disabled});

        refresh_text_area(ctx, n, false);
        return n;
    }

    bool set_text_area_value(Context& ctx, UINode* n, std::string value, bool notify) {
        auto* s = ctx.get<TextAreaState>(n);
        if (!s) return false;
        const bool changed = s->value != value;
        s->value = std::move(value);
        s->caret = s->anchor = s->value.size();
        refresh_text_area(ctx, n, notify && changed);
        return true;
    }

    std::string_view text_area_value(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<TextAreaState>(n);
        return s ? std::string_view(s->value) : std::string_view{};
    }

    bool set_text_area_selection(Context& ctx, UINode* n, std::size_t anchor, std::size_t caret) {
        auto* s = ctx.get<TextAreaState>(n);
        if (!s) return false;
        s->anchor = clamp_utf8(s->value, anchor);
        s->caret = clamp_utf8(s->value, caret);
        refresh_text_area(ctx, n, false);
        return true;
    }

    std::pair<std::size_t, std::size_t> text_area_selection(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<TextAreaState>(n);
        if (!s) return {0, 0};
        return {std::min(s->anchor, s->caret), std::max(s->anchor, s->caret)};
    }

    bool set_text_area_resize(Context& ctx, UINode* n, ResizeMode mode) {
        auto* s = ctx.get<TextAreaState>(n);
        if (!s) return false;
        s->resize = mode;
        const bool enabled = !s->disabled && mode != ResizeMode::None;
        if (!enabled) s->dragging_resize = false;
        if (auto* sv = ctx.get<ScrollViewState>(ctx.resolve(s->scroll_root))) {
            if (auto* bar = ctx.resolve(sv->scrollbar)) {
                auto style = bar->style;
                style.margin.bottom = enabled ? 16.f : 0.f;
                ctx.set_style(bar, style);
            }
        }
        if (auto* g = ctx.resolve(s->grip_entity)) {
            ctx.set_visible(g, enabled);
            if (auto* drag = ctx.get<CanDrag>(g)) drag->enabled = enabled;
        }
        return true;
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
            if (bar_h < 10.f) return 0.f;
            if (bar_h <= 28.f)
                return std::clamp(bar_h * (vh / ch), std::max(6.f, bar_h * .35f), bar_h - 4.f);
            return std::clamp(bar_h * (vh / ch), 28.f, bar_h);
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
            if (bar_h < 10.f) return;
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
            auto* after_n = ctx.resolve(root_e);
            return !after_n || scroll_y(ctx, after_n) != before;
        }});
        ctx.attach<CanScroll>(n, CanScroll{[&ctx, root_e](Entity, float, float dy) {
            auto* rn = ctx.resolve(root_e);
            const auto* s = ctx.get<ScrollViewState>(rn);
            if (!s) return false;
            const float before = s->offset_y;
            set_scroll_y(ctx, rn, before - s->wheel_step * dy, true);
            auto* after_n = ctx.resolve(root_e);
            return !after_n || scroll_y(ctx, after_n) != before;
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
                const bool visible = s.show_scrollbar && max_scroll > 0.f && bar_h >= 10.f;
                if (auto* drag = ctx.get<CanDrag>(bar_n)) drag->enabled = bar_h >= 10.f;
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
            for (auto [e, s] : ecs.view<TextAreaState>()) {
                auto* b = ecs.get_component_raw<BaseComponent>(e);
                auto* tn = ctx.resolve(s.text_entity);
                if (!b || !b->node || !tn) continue;
                const float cur_w = std::max(0.f, tn->box.width - tn->style.padding.horizontal());
                float vp_h = s.last_vp_height;
                if (auto* sr = ctx.resolve(s.scroll_root)) {
                    if (auto* sv = ctx.get<ScrollViewState>(sr)) {
                        if (auto* vp = ctx.resolve(sv->viewport)) vp_h = vp->box.height;
                    }
                }
                if (s.pending_ensure_caret ||
                    (cur_w > 0.f && std::abs(cur_w - s.last_text_width) > 0.5f) ||
                    (vp_h > 0.f && std::abs(vp_h - s.last_vp_height) > 0.5f)) {
                    s.pending_ensure_caret = false;
                    refresh_text_area(ctx, b->node, false);
                    any = true;
                }
            }
            auto reveal = [&](auto& s, std::size_t selected) {
                if (!s.open || !s.pending_scroll_selected) return;
                auto* sr = ctx.resolve(s.scroll_root);
                auto* sv = ctx.get<ScrollViewState>(sr);
                if (!sv || selected >= s.option_nodes.size()) {
                    s.pending_scroll_selected = false;
                    return;
                }
                auto* vp = ctx.resolve(sv->viewport);
                auto* row = ctx.resolve(s.option_nodes[selected]);
                if (vp && row && vp->box.height > 0.f && row->box.height > 0.f) {
                    s.pending_scroll_selected = false;
                    const float top = row->local.y;
                    const float bot = top + row->box.height;
                    if (top < sv->offset_y) {
                        (void)set_scroll_y(ctx, sr, top, false);
                        any = true;
                    } else if (bot > sv->offset_y + vp->box.height) {
                        (void)set_scroll_y(ctx, sr, bot - vp->box.height, false);
                        any = true;
                    }
                }
            };
            for (auto [e, s] : ecs.view<SelectState>()) reveal(s, s.selected);
            for (auto [e, s] : ecs.view<ComboBoxState>())
                if (s.highlighted < s.filtered.size()) reveal(s, s.filtered[s.highlighted]);
            return any;
        }
    }

    // ==================== RadioGroup (<input type="radio">) ====================
    namespace {
        void paint_radio_group(Context& ctx, UINode* n) {
            auto* s = ctx.get<RadioGroupState>(n);
            if (!s) return;
            const auto& t = ctx.theme();
            for (std::size_t i = 0; i < s->rings.size(); ++i) {
                const bool sel = (i == s->selected);
                auto* item = ctx.resolve(s->items[i]);
                auto* ring = ctx.resolve(s->rings[i]);
                auto* dot = ctx.resolve(s->dots[i]);
                const bool hov = item && ctx.get<CanHover>(item) && ctx.get<CanHover>(item)->hovered;
                if (ring) {
                    const Color border = s->disabled ? t.control_border
                        : (sel ? t.primary : (hov ? t.primary_hover : t.control_border));
                    ctx.set_visual(ring, {.background = t.track, .border = border, .border_width = sel ? 2.f : 1.5f, .radius = 10.f});
                }
                if (dot) {
                    const float sc = sel ? 1.f : 0.25f;
                    anim::to(ctx, dot, AnimProp::Opacity, sel ? 1.f : 0.f, .12);
                    scale_to(ctx, dot, sc);
                }
            }
        }
    }

    UINode* make_radio_group(Context& ctx, UINode* parent, std::span<const std::string_view> labels, RadioGroupOptions o) {
        o.style.mode = o.horizontal ? Mode::Row : Mode::Column;
        if (!o.style.gap) o.style.gap = o.horizontal ? 14.f : 8.f;
        auto* n = ctx.create(parent, o.style);
        if (!n) return nullptr;
        const auto& t = ctx.theme();
        const Entity root_e = n->data.get_entity();
        RadioGroupState st;
        st.selected = labels.empty() ? 0 : std::min(o.selected, labels.size() - 1);
        st.disabled = o.disabled;
        st.on_change = std::move(o.on_change);
        for (std::size_t i = 0; i < labels.size(); ++i) {
            auto* item = ctx.create(n, {.mode = Mode::Row, .gap = 8, .align = Align::Center});
            auto* ring = ctx.create_panel(item, {.width = L::px(20), .height = L::px(20), .align = Align::Center},
                                          {.background = t.track, .border = t.control_border, .border_width = 1.5f, .radius = 10.f});
            const bool sel = (i == st.selected);
            auto* dot = ctx.create_panel(ring, {.width = L::px(10), .height = L::px(10),
                                                .scale = {sel ? 1.f : .25f, sel ? 1.f : .25f},
                                                .opacity = sel ? 1.f : 0.f},
                                         {.background = o.disabled ? t.text_disabled : t.primary, .radius = 5.f});
            (void)label(ctx, item, std::string(labels[i]), o.disabled);
            st.items.push_back(item->data.get_entity());
            st.rings.push_back(ring->data.get_entity());
            st.dots.push_back(dot->data.get_entity());
            if (!o.disabled) {
                ctx.attach<CanTab>(item, CanTab{});
                ctx.attach<CanHover>(item, CanHover{[&ctx, root_e](Entity, bool) {
                    if (auto* rn = ctx.resolve(root_e)) paint_radio_group(ctx, rn);
                }});
                ctx.attach<CanClick>(item, CanClick{[&ctx, root_e, i](Entity, Point) {
                    if (auto* rn = ctx.resolve(root_e)) (void)set_radio_index(ctx, rn, i, true);
                }});
            }
        }
        ctx.attach<RadioGroupState>(n, std::move(st));
        paint_radio_group(ctx, n);
        return n;
    }

    bool set_radio_index(Context& ctx, UINode* n, std::size_t index, bool notify) {
        auto* s = ctx.get<RadioGroupState>(n);
        if (!s || index >= s->items.size()) return false;
        const bool changed = (s->selected != index);
        s->selected = index;
        paint_radio_group(ctx, n);
        if (notify && changed) emit(ctx, n, &RadioGroupState::on_change, index);
        return true;
    }

    std::size_t radio_index(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<RadioGroupState>(n);
        return s ? s->selected : 0u;
    }

    // ==================== Details (<details>/<summary>) ====================
    UINode* make_details(Context& ctx, UINode* parent, std::string summary, DetailsOptions o) {
        const auto& t = ctx.theme();
        o.style.mode = Mode::Column;
        if (o.style.width == L{}) o.style.width = L::fill();
        auto* n = ctx.create_panel(parent, o.style, {t.surface, t.control_border, 1, t.radius_md});
        if (!n) return nullptr;
        auto* hdr = ctx.create_panel(n, {.mode = Mode::Row, .width = L::fill(), .padding = Edges{10, 12, 10, 12},
                                         .gap = 8, .align = Align::Center},
                                     {.background = t.control, .radius = t.radius_md});
        auto* chev = ctx.create(hdr, {.width = L::px(14), .height = L::px(14), .rotation = o.open ? 90.f : 0.f});
        ctx.attach<VectorCanvas>(chev, svg::from_path("M9 6l6 6-6 6", {
            .color = t.text_muted, .stroke_width = 2.0f, .target_size = 14.f
        }));
        auto* lbl = ctx.create_text(hdr, std::move(summary), {.width = L::fill()},
                                    {.color = o.disabled ? t.text_disabled : t.text, .scale = t.scale_body, .wrap = false});
        auto* body = ctx.create(n, {.mode = Mode::Column, .width = L::fill(), .padding = 12, .gap = 8, .hidden = !o.open});
        const Entity root_e = n->data.get_entity();
        ctx.attach<DetailsState>(n, DetailsState{
            .open = o.open, .disabled = o.disabled,
            .header = hdr->data.get_entity(), .chevron = chev->data.get_entity(),
            .label = lbl->data.get_entity(), .body = body->data.get_entity(),
            .on_toggle = std::move(o.on_toggle),
        });
        ctx.attach<ContentSlot>(n, ContentSlot{body->data.get_entity()});
        ctx.attach<TextSlot>(n, TextSlot{lbl->data.get_entity()});
        if (!o.disabled) {
            ctx.attach<CanTab>(hdr, CanTab{});
            ctx.attach<CanHover>(hdr, CanHover{[&ctx, hdr](Entity, bool hov) {
                const auto& th = ctx.theme();
                ctx.set_visual(hdr, {.background = hov ? th.control_hover : th.control, .radius = th.radius_md});
            }});
            ctx.attach<CanClick>(hdr, CanClick{[&ctx, root_e](Entity, Point) {
                if (auto* rn = ctx.resolve(root_e)) (void)set_details_open(ctx, rn, !is_details_open(ctx, rn), true);
            }});
        }
        return n;
    }

    bool set_details_open(Context& ctx, UINode* n, bool open, bool notify) {
        auto* s = ctx.get<DetailsState>(n);
        if (!s) return false;
        const bool changed = (s->open != open);
        s->open = open;
        if (auto* b = ctx.resolve(s->body)) ctx.set_visible(b, open);
        if (auto* c = ctx.resolve(s->chevron)) anim::to(ctx, c, AnimProp::Rotation, open ? 90.f : 0.f, .14);
        if (notify && changed) emit(ctx, n, &DetailsState::on_toggle, open);
        return true;
    }

    bool is_details_open(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<DetailsState>(n);
        return s && s->open;
    }

    UINode* details_content(Context& ctx, UINode* n) noexcept {
        auto* s = ctx.get<DetailsState>(n);
        return s ? ctx.resolve(s->body) : nullptr;
    }

    // ==================== NumberInput (<input type="number">) ====================
    namespace {
        std::string format_number(double v, int prec) {
            if (prec <= 0) return std::format("{:.0f}", std::round(v));
            return std::format("{:.{}f}", v, std::clamp(prec, 0, 6));
        }
    }

    UINode* make_number_input(Context& ctx, UINode* parent, NumberInputOptions o) {
        const auto& t = ctx.theme();
        if (o.min > o.max) std::swap(o.min, o.max);
        o.value = std::clamp(o.value, o.min, o.max);
        o.style.mode = Mode::Row;
        o.style.align = Align::Center;
        o.style.gap = 4;
        o.style.padding = 4;
        if (o.style.min.height == 0.f) o.style.min.height = 36.f;
        auto* n = ctx.create_panel(parent, o.style, {t.track, t.control_border, 1, t.radius_md});
        if (!n) return nullptr;
        const Entity root_e = n->data.get_entity();
        auto* dec = make_button(ctx, n, "-", {
            .variant = ButtonVariant::Ghost,
            .style = {.width = L::px(28), .height = L::px(28), .min = {28, 28}, .padding = 0},
            .disabled = o.disabled,
            .on_click = [&ctx, root_e] {
                if (auto* rn = ctx.resolve(root_e)) {
                    if (auto* st = ctx.get<NumberInputState>(rn))
                        (void)set_number_value(ctx, rn, st->value - st->step, true);
                }
            }});
        auto* val = ctx.create_text(n, format_number(o.value, o.precision),
                                    {.width = L::px(64)},
                                    {.color = o.disabled ? t.text_disabled : t.text, .scale = t.scale_body,
                                     .align = TextAlign::Center, .wrap = false});
        auto* inc = make_button(ctx, n, "+", {
            .variant = ButtonVariant::Ghost,
            .style = {.width = L::px(28), .height = L::px(28), .min = {28, 28}, .padding = 0},
            .disabled = o.disabled,
            .on_click = [&ctx, root_e] {
                if (auto* rn = ctx.resolve(root_e)) {
                    if (auto* st = ctx.get<NumberInputState>(rn))
                        (void)set_number_value(ctx, rn, st->value + st->step, true);
                }
            }});
        ctx.attach<NumberInputState>(n, NumberInputState{
            .value = o.value, .min = o.min, .max = o.max, .step = o.step, .precision = o.precision,
            .disabled = o.disabled,
            .value_text = val->data.get_entity(), .dec_btn = dec->data.get_entity(), .inc_btn = inc->data.get_entity(),
            .on_change = std::move(o.on_change),
        });
        ctx.attach<TextSlot>(n, TextSlot{val->data.get_entity()});
        if (!o.disabled) {
            ctx.attach<CanTab>(n, CanTab{});
            ctx.attach<CanFocus>(n, CanFocus{[&ctx, n](Entity, bool focus) {
                auto v = *ctx.get<Visual>(n);
                v.border_width = focus ? 2.f : 1.f;
                ctx.set_visual(n, v);
                anim::color_to(ctx, n, AnimProp::BorderColor, focus ? ctx.theme().focus_ring : ctx.theme().control_border, .14);
            }});
            ctx.attach<CanKey>(n, CanKey{.on_key = [&ctx, root_e](Entity, Key k, Modifiers) {
                auto* rn = ctx.resolve(root_e);
                auto* st = ctx.get<NumberInputState>(rn);
                if (!st) return false;
                if (k == Key::Up) return set_number_value(ctx, rn, st->value + st->step, true);
                if (k == Key::Down) return set_number_value(ctx, rn, st->value - st->step, true);
                return false;
            }});
            ctx.attach<CanScroll>(n, CanScroll{[&ctx, root_e](Entity, float, float dy) {
                auto* rn = ctx.resolve(root_e);
                auto* st = ctx.get<NumberInputState>(rn);
                if (!st || dy == 0.f) return false;
                return set_number_value(ctx, rn, st->value + (dy > 0.f ? st->step : -st->step), true);
            }});
        }
        return n;
    }

    bool set_number_value(Context& ctx, UINode* n, double value, bool notify) {
        auto* s = ctx.get<NumberInputState>(n);
        if (!s) return false;
        const double clamped = std::clamp(value, s->min, s->max);
        const bool changed = (clamped != s->value);
        s->value = clamped;
        if (auto* vt = ctx.resolve(s->value_text)) ctx.set_text(vt, format_number(clamped, s->precision));
        if (notify && changed) emit(ctx, n, &NumberInputState::on_change, clamped);
        return true;
    }

    double number_value(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<NumberInputState>(n);
        return s ? s->value : 0.0;
    }

    // ==================== Select (<select>) ====================
    namespace {
        void paint_select_options(Context& ctx, UINode* n) {
            auto* s = ctx.get<SelectState>(n);
            if (!s) return;
            const auto& t = ctx.theme();
            for (std::size_t i = 0; i < s->option_nodes.size(); ++i) {
                auto* opt = ctx.resolve(s->option_nodes[i]);
                if (!opt) continue;
                const bool sel = (i == s->selected);
                const bool hov = ctx.get<CanHover>(opt) && ctx.get<CanHover>(opt)->hovered;
                ctx.set_visual(opt, {
                    .background = sel ? t.primary.with_alpha(90) : (hov ? t.control_hover : Color::transparent()),
                    .radius = t.radius_sm,
                });
            }
        }
    }

    UINode* make_select(Context& ctx, UINode* parent, std::span<const std::string_view> options, SelectOptions o) {
        const auto& t = ctx.theme();
        o.style.mode = Mode::Column;
        o.style.gap = 4;
        if (o.style.width == L{}) o.style.width = L::px(200);
        auto* n = ctx.create(parent, o.style);
        if (!n) return nullptr;
        const Entity root_e = n->data.get_entity();
        const std::size_t sel = options.empty() ? 0 : std::min(o.selected, options.size() - 1);
        const std::string initial_text = options.empty() ? o.placeholder : std::string(options[sel]);

        auto* trigger = ctx.create_panel(n, {.mode = Mode::Row, .width = L::fill(), .padding = Edges{8, 12, 8, 12},
                                             .gap = 8, .align = Align::Center, .justify = Justify::SpaceBetween},
                                         {t.control, t.control_border, 1, t.radius_md});
        auto* lbl = ctx.create_text(trigger, initial_text, {.width = L::fill()},
                                    {.color = o.disabled ? t.text_disabled : t.text, .scale = t.scale_body, .wrap = false});
        auto* chev = ctx.create(trigger, {.width = L::px(14), .height = L::px(14)});
        ctx.attach<VectorCanvas>(chev, svg::from_path("M6 9l6 6 6-6", {
            .color = t.text_muted, .stroke_width = 2.0f, .target_size = 14.f
        }));

        auto* popup = ctx.create_overlay(n, {.kind = OverlayKind::Popup, .anchor = trigger->data.get_entity(),
            .side = OverlaySide::BelowStart, .match_anchor_width = true, .light_dismiss = true, .escape = true},
            {.mode = Mode::Stack, .padding = 4});
        if (!popup) { ctx.remove(n); return nullptr; }
        ctx.set_visual(popup,
                                       {.background = t.surface, .border = t.control_border, .border_width = 1,
                                        .radius = t.radius_md, .shadow = {Color::rgba(0, 0, 0, 90), 0, 4, 12, 0}});

        auto sv = make_scroll_view(ctx, popup, {.width = L::fill()},
                                   {.content_padding = 0.f, .content_gap = 2.f, .show_scrollbar = false});
        if (!sv.content) { ctx.remove(n); return nullptr; }
        if (auto* f = ctx.get<CanFocus>(sv.root)) f->enabled = false;
        // Auto 向上传递内容自然高度，Stack / Row 的 Stretch 在限高时收缩视口。
        auto* viewport = ctx.resolve(ctx.get<ScrollViewState>(sv.root)->viewport);
        auto viewport_style = viewport->style;
        viewport_style.height = L{};
        ctx.set_style(viewport, viewport_style);
        ctx.attach<CanScroll>(popup, CanScroll{[](Entity, float, float) { return true; }});

        SelectState st;
        st.selected = sel;
        st.placeholder = std::move(o.placeholder);
        st.disabled = o.disabled;
        st.trigger = trigger->data.get_entity();
        st.label = lbl->data.get_entity();
        st.chevron = chev->data.get_entity();
        st.popup = popup->data.get_entity();
        st.scroll_root = sv.root->data.get_entity();
        st.on_change = std::move(o.on_change);
        for (std::size_t i = 0; i < options.size(); ++i) {
            st.options.emplace_back(options[i]);
            auto* row_node = ctx.create_panel(sv.content, {.mode = Mode::Row, .width = L::fill(),
                                                            .padding = Edges{6, 10, 6, 10}, .align = Align::Center});
            (void)ctx.create_text(row_node, std::string(options[i]), {.width = L::fill()},
                                  {.color = t.text, .scale = t.scale_body, .wrap = false});
            st.option_nodes.push_back(row_node->data.get_entity());
            ctx.attach<CanHover>(row_node, CanHover{[&ctx, root_e](Entity, bool) {
                if (auto* rn = ctx.resolve(root_e)) paint_select_options(ctx, rn);
            }});
            ctx.attach<CanClick>(row_node, CanClick{[&ctx, root_e, i](Entity, Point) {
                if (auto* rn = ctx.resolve(root_e)) {
                    (void)set_select_index(ctx, rn, i, true);
                    if (auto* s = ctx.get<SelectState>(ctx.resolve(root_e)))
                        ctx.set_overlay_open(s->popup, false, CloseReason::Selection);
                }
            }});
        }

        ctx.attach<SelectState>(n, std::move(st));
        set_select_max_display_items(ctx, n, o.max_display_items);
        ctx.set_overlay_on_close(popup->data.get_entity(), [](Context& c, Entity owner, Entity, CloseReason) {
            if (auto* s = c.get<SelectState>(c.resolve(owner))) {
                s->open = false;
                s->typeahead_query.clear();
                if (auto* arrow = c.resolve(s->chevron)) anim::to(c, arrow, AnimProp::Rotation, 0.f, .14);
            }
        });
        ctx.attach<TextSlot>(n, TextSlot{lbl->data.get_entity()});
        paint_select_options(ctx, n);

        if (!o.disabled) {
            ctx.attach<CanTab>(trigger, CanTab{});
            ctx.attach<CanFocus>(trigger, CanFocus{[&ctx, trigger](Entity, bool focus) {
                const auto& th = ctx.theme();
                anim::color_to(ctx, trigger, AnimProp::BorderColor, focus ? th.focus_ring : th.control_border, .14);
            }});
            ctx.attach<CanHover>(trigger, CanHover{[&ctx, trigger](Entity, bool hov) {
                const auto& th = ctx.theme();
                auto v = *ctx.get<Visual>(trigger);
                v.background = hov ? th.control_hover : th.control;
                ctx.set_visual(trigger, v);
            }});
            ctx.attach<CanClick>(trigger, CanClick{[&ctx, root_e](Entity e, Point) {
                ctx.set_focus(e);
                if (auto* rn = ctx.resolve(root_e)) {
                    if (auto* s = ctx.get<SelectState>(rn)) (void)set_select_open(ctx, rn, !s->open);
                }
            }});
            ctx.attach<CanKey>(trigger, CanKey{.on_key = [&ctx, root_e](Entity, Key k, Modifiers) {
                auto* rn = ctx.resolve(root_e);
                auto* s = ctx.get<SelectState>(rn);
                if (!s || s->options.empty()) return false;
                auto& query = s->typeahead_query;
                if (ctx.time() > s->typeahead_deadline) query.clear();
                if (k == Key::Escape) {
                    const bool handled = !query.empty();
                    query.clear();
                    return s->open ? set_select_open(ctx, rn, false) : handled;
                }
                if (k == Key::Backspace && !query.empty()) {
                    query.resize(adjacent(query, query.size(), false));
                    s->typeahead_deadline = ctx.time() + .7;
                    return true;
                }
                if (k == Key::Space && !query.empty()) return false;
                if (k == Key::Space || k == Key::Enter) return set_select_open(ctx, rn, !s->open);
                if (k == Key::Down) return set_select_index(ctx, rn, std::min(s->selected + 1, s->options.size() - 1), true);
                if (k == Key::Up) return set_select_index(ctx, rn, s->selected > 0 ? s->selected - 1 : 0, true);
                return false;
            }, .on_char = [&ctx, root_e](Entity, char32_t cp) {
                auto h = ctx.handle(root_e);
                auto* s = h.get<SelectState>();
                if (!s || s->options.empty() || cp < 32 || cp == 127) return false;
                auto& query = s->typeahead_query;
                if (ctx.time() > s->typeahead_deadline) query.clear();
                if (query.empty() && cp == ' ') return false;
                const auto bytes = encode(cp);
                if (bytes.empty()) return false;
                const bool cycle = query.size() == 1 && cp < 128 &&
                    detail::ascii_lower(bytes[0]) >= 'a' && detail::ascii_lower(bytes[0]) <= 'z' &&
                    detail::ascii_lower(bytes[0]) == detail::ascii_lower(query[0]);
                if (!cycle) query += bytes;
                s->typeahead_deadline = ctx.time() + .7;
                const auto count = s->options.size();
                for (bool prefix : {true, false}) {
                    for (std::size_t i = 0; i < count; ++i) {
                        const auto idx = cycle ? (s->selected + 1 + i) % count : i;
                        if (!detail::matches(s->options[idx], query, prefix)) continue;
                        set_select_index(ctx, h.raw(), idx, true);
                        if (auto* st = h.get<SelectState>(); st && st->open) st->pending_scroll_selected = true;
                        return true;
                    }
                }
                return true;
            }});
        }
        return n;
    }

    bool set_select_index(Context& ctx, UINode* n, std::size_t index, bool notify) {
        auto* s = ctx.get<SelectState>(n);
        if (!s || index >= s->options.size()) return false;
        const bool changed = (s->selected != index);
        s->selected = index;
        if (auto* lbl = ctx.resolve(s->label)) ctx.set_text(lbl, s->options[index]);
        paint_select_options(ctx, n);
        s->pending_scroll_selected = true;
        if (auto* sr = ctx.resolve(s->scroll_root)) {
            if (auto* sv = ctx.get<ScrollViewState>(sr); sv && index < s->option_nodes.size()) {
                auto* vp = ctx.resolve(sv->viewport);
                auto* row = ctx.resolve(s->option_nodes[index]);
                if (vp && row && vp->box.height > 0.f && row->box.height > 0.f) {
                    s->pending_scroll_selected = false;
                    const float top = row->local.y;
                    const float bot = top + row->box.height;
                    if (top < sv->offset_y) (void)set_scroll_y(ctx, sr, top, false);
                    else if (bot > sv->offset_y + vp->box.height) (void)set_scroll_y(ctx, sr, bot - vp->box.height, false);
                }
            }
        }
        if (notify && changed && s->on_change) {
            const std::string copy = s->options[index];
            auto fn = std::move(s->on_change);
            const Entity e = n->data.get_entity();
            struct Restore {
                Context& ctx;
                Entity e;
                std::move_only_function<void(std::size_t, std::string_view)>& fn;
                ~Restore() noexcept {
                    if (auto* again = ctx.get<SelectState>(ctx.resolve(e)); again && !again->on_change)
                        again->on_change = std::move(fn);
                }
            } restore{ctx, e, fn};
            fn(index, copy);
        }
        return true;
    }

    std::size_t select_index(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<SelectState>(n);
        return s ? s->selected : 0u;
    }

    std::string_view select_value(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<SelectState>(n);
        return (s && s->selected < s->options.size()) ? std::string_view(s->options[s->selected]) : std::string_view{};
    }

    bool set_select_max_display_items(Context& ctx, UINode* n, std::size_t count) {
        auto* s = ctx.get<SelectState>(n);
        if (!s) return false;
        auto* popup = ctx.resolve(s->popup);
        auto* scroll = ctx.resolve(s->scroll_root);
        const bool limited = count > 0 && count < s->options.size();
        if (!popup || !set_show_scrollbar(ctx, scroll, limited)) return false;
        auto style = popup->style;
        style.height = L{};
        if (limited) {
            const float px = std::clamp(ctx.theme().scale_body * 8.f, 6.f, 256.f);
            const float row_h = std::round(px * 1.25f) + 12.f;
            style.height = L::px(float(count) * row_h + float(count - 1) * 2.f + style.padding.vertical());
        } else {
            set_scroll_y(ctx, scroll, 0.f, false);
        }
        ctx.set_style(popup, style);
        s->max_display_items = count;
        s->pending_scroll_selected = s->open;
        return true;
    }

    bool set_select_open(Context& ctx, UINode* n, bool open) {
        auto* s = ctx.get<SelectState>(n);
        if (!s || (open && s->options.empty()) || !ctx.set_overlay_open(s->popup, open)) return false;
        if (open) {
            s->open = true;
            s->pending_scroll_selected = true;
            if (auto* c = ctx.resolve(s->chevron)) anim::to(ctx, c, AnimProp::Rotation, 180.f, .14);
        }
        return true;
    }

    // ==================== Dialog (<dialog>) ====================
    UINode* make_dialog(Context& ctx, UINode* parent, DialogOptions o) {
        const auto& t = ctx.theme();
        o.style.mode = Mode::Stack;
        o.style.width = L::percent(100);
        o.style.height = L::percent(100);
        o.style.align = Align::Center;
        auto* host = ctx.create(parent, {.hidden = true});
        if (!host) return nullptr;
        auto* backdrop = ctx.create_overlay(host, {.kind = OverlayKind::Modal, .side = OverlaySide::Viewport,
                                                   .escape = true}, o.style);
        if (!backdrop) { ctx.remove(host); return nullptr; }
        ctx.set_visual(backdrop, {.background = Color::rgba(4, 8, 16, 170)});
        const Entity root_e = host->data.get_entity();

        auto* card = ctx.create_panel(backdrop, {.mode = Mode::Column, .width = L::px(o.width), .padding = 18, .gap = 12},
                                      {.background = t.card, .border = t.card_border, .border_width = 1,
                                       .radius = t.radius_lg, .shadow = {Color::rgba(0, 0, 0, 120), 0, 8, 24, 0}});
        auto* hdr = ctx.create(card, {.mode = Mode::Row, .width = L::fill(), .align = Align::Center, .justify = Justify::SpaceBetween});
        auto* title = ctx.create_text(hdr, std::move(o.title), {}, {.color = t.text, .scale = t.scale_heading, .wrap = false});
        (void)make_button(ctx, hdr, "×", {
            .variant = ButtonVariant::Ghost,
            .style = {.width = L::px(28), .height = L::px(28), .min = {28, 28}, .padding = 0},
            .on_click = [&ctx, root_e] {
                if (auto* rn = ctx.resolve(root_e)) (void)set_dialog_open(ctx, rn, false, true);
            }});
        auto* body = ctx.create(card, {.mode = Mode::Column, .width = L::fill(), .gap = 10});

        // 卡片阻断点击冒泡到遮罩层，避免点击内容区误关闭。
        ctx.attach<CanClick>(card, CanClick{.on_click = {}, .enabled = true, .blocks_pointer = true});
        ctx.attach<CanClick>(backdrop, CanClick{.on_click = [&ctx, root_e](Entity, Point) {
            auto* rn = ctx.resolve(root_e);
            auto* s = ctx.get<DialogState>(rn);
            if (s && s->close_on_backdrop) (void)set_dialog_open(ctx, rn, false, true);
        }, .enabled = true, .blocks_pointer = true});
        ctx.attach<CanFocus>(backdrop, CanFocus{});
        ctx.attach<DialogState>(host, DialogState{
            .close_on_backdrop = o.close_on_backdrop, .surface = backdrop->data.get_entity(),
            .card = card->data.get_entity(), .title_node = title->data.get_entity(),
            .body = body->data.get_entity(), .on_close = std::move(o.on_close),
        });
        ctx.attach<ContentSlot>(host, ContentSlot{body->data.get_entity()});
        ctx.attach<TextSlot>(host, TextSlot{title->data.get_entity()});
        ctx.set_overlay_on_close(backdrop->data.get_entity(), [](Context& c, Entity owner, Entity, CloseReason reason) {
            auto* n = c.resolve(owner);
            if (auto* state = c.get<DialogState>(n)) {
                state->open = false;
                if (reason == CloseReason::Escape) emit(c, n, &DialogState::on_close);
            }
        });
        if (o.open) set_dialog_open(ctx, host, true);
        return ctx.resolve(root_e);
    }

    bool set_dialog_open(Context& ctx, UINode* n, bool open, bool notify) {
        auto* s = ctx.get<DialogState>(n);
        if (!s) return false;
        const bool was_open = s->open;
        const auto owner = n->data.get_entity(), surface = s->surface;
        if (!ctx.set_overlay_open(surface, open)) return false;
        n = ctx.resolve(owner);
        s = ctx.get<DialogState>(n);
        if (!s) return false;
        s->open = ctx.overlay_open(surface);
        if (open) {
            if (!s->open) return false;
            if (auto* c = ctx.resolve(s->card)) {
                // 首帧也必须可命中，且内部 Select 的锚点不可被判为隐藏。
                anim::from_to(ctx, c, AnimProp::Opacity, .05f, 1.f, .14);
                anim::from_to(ctx, c, AnimProp::ScaleX, .94f, 1.f, .16);
                anim::from_to(ctx, c, AnimProp::ScaleY, .94f, 1.f, .16);
            }
        } else if (notify && was_open) {
            emit(ctx, n, &DialogState::on_close);
        }
        return true;
    }

    bool is_dialog_open(Context& ctx, const UINode* n) noexcept {
        auto* s = ctx.get<DialogState>(n);
        return s && s->open;
    }

    UINode* dialog_content(Context& ctx, UINode* n) noexcept {
        auto* s = ctx.get<DialogState>(n);
        return s ? ctx.resolve(s->body) : nullptr;
    }

    UINode* dialog_surface(Context& ctx, UINode* n) noexcept {
        auto* s = ctx.get<DialogState>(n);
        return s ? ctx.resolve(s->surface) : nullptr;
    }

    // ==================== Tooltip ====================
    namespace {
        void sync_tooltip_state(Context& ctx, Entity target_e, bool hovered) {
            auto* tn = ctx.resolve(target_e);
            auto* st = ctx.get<TooltipState>(tn);
            if (!st) return;
            const Entity bubble_e = st->bubble;
            const Entity label_e = st->label;
            auto* hv = ctx.get<CanHover>(tn);
            auto* txt = ctx.get<Text>(ctx.resolve(label_e));
            const bool can_show = hovered && hv && hv->enabled && txt && !txt->content.empty();
            if (!can_show) {
                ctx.ecs().remove_component<CanTick>(bubble_e);
                st->deadline_sec.reset();
                ctx.set_overlay_open(bubble_e, false);
                return;
            }
            if (st->delay_sec <= 0.0) {
                ctx.ecs().remove_component<CanTick>(bubble_e);
                ctx.set_overlay_open(bubble_e, true);
                return;
            }
            if (ctx.overlay_open(bubble_e)) return;
            st->deadline_sec.reset();
            if (auto* bn = ctx.resolve(bubble_e)) {
                ctx.ecs().remove_component<CanTick>(bubble_e);
                ctx.attach<CanTick>(bn, CanTick{.interval_sec = 0.0, .on_tick = [&ctx, target_e, bubble_e, label_e](Entity, double) {
                    auto* cur_t = ctx.resolve(target_e);
                    auto* cur_s = ctx.get<TooltipState>(cur_t);
                    auto* cur_h = ctx.get<CanHover>(cur_t);
                    auto* cur_txt = ctx.get<Text>(ctx.resolve(label_e));
                    if (!cur_s || !cur_h || !cur_h->enabled || !cur_h->hovered || !cur_txt || cur_txt->content.empty()) return false;
                    const double now = ctx.get<CanTick>(ctx.resolve(bubble_e))->last_tick_sec;
                    if (!cur_s->deadline_sec) cur_s->deadline_sec = now + cur_s->delay_sec;
                    if (now >= *cur_s->deadline_sec) {
                        ctx.set_overlay_open(bubble_e, true);
                        return false;
                    }
                    return true;
                }});
            }
        }
    }

    bool attach_tooltip(Context& ctx, UINode* target, std::string text, TooltipOptions o) {
        if (!target) return false;
        const auto& t = ctx.theme();
        const Entity target_e = target->data.get_entity();
        if (auto* existing = ctx.get<TooltipState>(target)) {
            existing->delay_sec = o.delay_sec;
            const bool ok = ctx.set_text(ctx.resolve(existing->label), std::move(text));
            const auto* hv = ctx.get<CanHover>(target);
            sync_tooltip_state(ctx, target_e, hv && hv->hovered);
            return ok;
        }

        const Color bg = o.background.empty() ? t.surface : o.background;
        const Color fg = o.text_color.empty() ? t.text : o.text_color;
        // 旧 offset_y 相对默认值的偏移，转换为气泡边缘与锚点之间的间距。
        const float gap = std::max(0.f, OverlaySpec{}.gap + TooltipOptions{}.offset_y - o.offset_y);
        auto* bubble = ctx.create_overlay(target, {.kind = OverlayKind::Tooltip, .anchor = target_e,
            .side = OverlaySide::AboveCenter, .gap = gap},
            {.padding = Edges{4, 8, 4, 8}, .align = Align::Center});
        if (!bubble) return false;
        ctx.set_visual(bubble,
                                        {.background = bg, .border = t.control_border, .border_width = 1,
                                         .radius = t.radius_sm, .shadow = {Color::rgba(0, 0, 0, 100), 0, 3, 8, 0}});
        auto* lbl = ctx.create_text(bubble, std::move(text), {}, {.color = fg, .scale = t.scale_small, .wrap = false});
        const Entity bubble_e = bubble->data.get_entity();
        const Entity label_e = lbl->data.get_entity();
        ctx.attach<TooltipState>(target, TooltipState{bubble_e, label_e, o.delay_sec});

        auto* hover = ctx.get<CanHover>(target);
        if (!hover) {
            ctx.attach<CanHover>(target, CanHover{});
            hover = ctx.get<CanHover>(target);
        }
        hover->on_hover = [&ctx, target_e, prev = std::move(hover->on_hover)](Entity e, bool hov) mutable {
            if (prev) prev(e, hov);
            sync_tooltip_state(ctx, target_e, hov);
        };
        return true;
    }
} // namespace aui0::ui

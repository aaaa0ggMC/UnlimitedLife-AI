#include <aui0/ui/context.h>
namespace aui0::ui { using layout::UINode; }
#include <aui0/ui/anim.h>

#include <algorithm>
#include <cmath>

namespace aui0::ui {
    using alib0::ecs::Entity;
    using Completion = std::move_only_function<void(Entity)>;

    float Easing::eval(float t) const noexcept {
        if (t <= 0) return 0;
        if (t >= 1) return 1;
        const float r = 1 - t;
        switch (kind) {
            case Ease::Linear: return t;
            case Ease::EaseIn: return t*t;
            case Ease::EaseOut: return 1-r*r;
            case Ease::EaseInOut: return t < .5f ? 2*t*t : 1-2*r*r;
            case Ease::CubicBezier: break;
        }
        auto curve = [](double u, double a, double b) {
            const double v = 1-u;
            return u*(3*v*v*a + 3*v*u*b + u*u);
        };
        double lo = 0, hi = 1, u = t;
        for (int i = 0; i < 32; ++i) {
            const double delta = curve(u,x1,x2)-t;
            if (std::abs(delta) < 1e-12) break;
            if (delta < 0) lo = u; else hi = u;
            const double v = 1-u;
            const double slope = 3*(v*v*x1 + 2*v*u*(x2-x1) + u*u*(1-x2));
            const double next = i < 8 && slope > 1e-9 ? u-delta/slope : lo;
            u = next > lo && next < hi ? next : (lo+hi)*.5;
        }
        return static_cast<float>(curve(u,y1,y2));
    }

    namespace {
        Entity entity_of(const Context& ctx, UINode* node) {
            if (!node) return Entity::null();
            const auto e = node->data.get_entity();
            auto* b = ctx.ecs().get_component_raw<BaseComponent>(e);
            return b && b->node == node ? e : Entity::null();
        }

        void channels(float* dst, Color c) {
            dst[0] = c.r; dst[1] = c.g; dst[2] = c.b; dst[3] = c.a;
        }

        void sample(Context& ctx, UINode* n, Tween& t) {
            using enum AnimProp;
            const auto& s = n->style;
            switch (t.prop) {
                case Custom: break;
                case Opacity: t.from[0] = s.opacity; break;
                case OffsetX: t.from[0] = s.x; break;
                case OffsetY: t.from[0] = s.y; break;
                case ScaleX: t.from[0] = s.scale.x; break;
                case ScaleY: t.from[0] = s.scale.y; break;
                case Rotation: t.from[0] = s.rotation; break;
                case Width: t.from[0] = s.width.unit == layout::Length::Unit::Pixel ? s.width.value : n->box.width; break;
                case Height: t.from[0] = s.height.unit == layout::Length::Unit::Pixel ? s.height.value : n->box.height; break;
                case Background: case BorderColor:
                    if (auto* v = ctx.get<Visual>(n)) channels(t.from, t.prop == Background ? v->background : v->border);
                    break;
                case TextColor:
                    if (auto* text = ctx.get<Text>(n)) channels(t.from, text->color);
                    break;
            }
        }

        void apply(Context& ctx, UINode* n, const Tween& t, float u) {
            using enum AnimProp;
            auto value = [&](int i) { return std::lerp(t.from[i], t.to[i], u); };
            if (t.prop == Background || t.prop == BorderColor || t.prop == TextColor) {
                auto byte = [&](int i) { return static_cast<std::uint8_t>(std::round(std::clamp(value(i), 0.f, 255.f))); };
                Color c{byte(0), byte(1), byte(2), byte(3)};
                if (t.prop == TextColor) {
                    if (auto* text = ctx.get<Text>(n); text && text->color != c) {
                        auto props = *text;
                        props.color = c;
                        ctx.set_text_props(n, std::move(props));
                    }
                } else {
                    auto* old = ctx.get<Visual>(n);
                    auto visual = old ? *old : Visual{};
                    (t.prop == Background ? visual.background : visual.border) = c;
                    ctx.set_visual(n, visual);
                }
                return;
            }
            auto s = n->style;
            const float v = value(0);
            switch (t.prop) {
                case Opacity: s.opacity = std::clamp(v, 0.f, 1.f); break;
                case OffsetX: s.x = v; break;
                case OffsetY: s.y = v; break;
                case ScaleX: s.scale.x = std::max(0.f, v); break;
                case ScaleY: s.scale.y = std::max(0.f, v); break;
                case Rotation: s.rotation = v; break;
                case Width: s.width = layout::Length::px(std::max(0.f, v)); break;
                case Height: s.height = layout::Length::px(std::max(0.f, v)); break;
                default: return;
            }
            ctx.set_style(n, s);
        }

        void enqueue(Context& ctx, UINode* n, Tween t) {
            const auto e = entity_of(ctx, n);
            const bool custom = t.prop == AnimProp::Custom;
            if (e.is_valid() && !custom) anim::stop_prop(ctx, n, t.prop);
            if (!e.is_valid() || (t.duration <= 0 && t.delay <= 0)) {
                if (e.is_valid() && custom && t.on_update) t.on_update(e, 1);
                if (e.is_valid() && !custom) apply(ctx, n, t, 1);
                if (t.on_complete) t.on_complete(e);
                return;
            }
            if (!custom && !t.use_current_as_from) apply(ctx, n, t, 0);
            if (!ctx.get<Animator>(n)) ctx.attach<Animator>(n);
            if (auto* a = ctx.get<Animator>(n)) a->tweens.push_back(std::move(t));
        }
    }

    namespace anim {
        void custom(Context& ctx, UINode* n, double duration, Easing easing,
                    std::move_only_function<void(Entity, float)> on_update, double delay,
                    bool loop, bool ping_pong, Completion on_complete) {
            enqueue(ctx, n, {.prop=AnimProp::Custom, .duration=duration, .delay=delay, .easing=easing,
                             .loop=loop, .ping_pong=ping_pong, .on_update=std::move(on_update),
                             .on_complete=std::move(on_complete)});
        }
        void to(Context& ctx, UINode* n, AnimProp p, float end, double duration, Easing ease, double delay, Completion cb) {
            enqueue(ctx, n, {.prop=p, .to={end}, .duration=duration, .delay=delay, .easing=ease,
                             .use_current_as_from=true, .on_complete=std::move(cb)});
        }
        void from_to(Context& ctx, UINode* n, AnimProp p, float start, float end, double duration,
                     Easing ease, double delay, bool loop, bool ping, Completion cb) {
            enqueue(ctx, n, {.prop=p, .from={start}, .to={end}, .duration=duration, .delay=delay, .easing=ease,
                             .loop=loop, .ping_pong=ping, .on_complete=std::move(cb)});
        }
        void color_to(Context& ctx, UINode* n, AnimProp p, Color end, double duration, Easing ease, double delay, Completion cb) {
            Tween t{.prop=p, .duration=duration, .delay=delay, .easing=ease, .use_current_as_from=true, .on_complete=std::move(cb)};
            channels(t.to, end);
            enqueue(ctx, n, std::move(t));
        }
        void color_from_to(Context& ctx, UINode* n, AnimProp p, Color start, Color end, double duration,
                           Easing ease, double delay, bool loop, bool ping, Completion cb) {
            Tween t{.prop=p, .duration=duration, .delay=delay, .easing=ease, .loop=loop, .ping_pong=ping, .on_complete=std::move(cb)};
            channels(t.from, start);
            channels(t.to, end);
            enqueue(ctx, n, std::move(t));
        }
        void stop(Context& ctx, UINode* n) {
            const auto e = entity_of(ctx, n);
            if (e.is_valid()) ctx.ecs().remove_component<Animator>(e);
        }
        void stop_prop(Context& ctx, UINode* n, AnimProp p) {
            const auto e = entity_of(ctx, n);
            if (auto* a = ctx.ecs().get_component_raw<Animator>(e)) {
                std::erase_if(a->tweens, [p](const Tween& t) { return t.prop == p; });
                if (a->tweens.empty()) ctx.ecs().remove_component<Animator>(e);
            }
        }
        bool is_running(const Context& ctx, UINode* n) noexcept {
            auto* a = ctx.ecs().get_component_raw<Animator>(entity_of(ctx, n));
            return a && !a->tweens.empty();
        }
    }

    namespace internal {
        void dsl_apply_enter(Context&) noexcept;
        void dsl_apply_leave(Context&) noexcept;

        bool tick_animators(Context& ctx, double now) {
            struct Guard {
                Context& c;
                explicit Guard(Context& ctx_) noexcept : c(ctx_) { dsl_apply_enter(c); }
                ~Guard() noexcept { dsl_apply_leave(c); }
            } dsl_guard{ctx};
            auto& ecs = ctx.ecs();
            std::vector<Entity> pending;
            std::vector<std::pair<Entity, Completion>> completed;
            struct Update {
                std::size_t ordinal;
                float progress;
                bool done;
                decltype(Tween::on_update) callback;
            };
            std::vector<Update> updates;
            for (auto [e, a] : ecs.view<Animator>()) pending.push_back(e);
            for (auto e : pending) {
                auto* a = ecs.get_component_raw<Animator>(e);
                auto* b = ecs.get_component_raw<BaseComponent>(e);
                if (!a) continue;
                if (!b || !b->node) {
                    ecs.remove_component<Animator>(e);
                    continue;
                }
                const double dt = a->last_tick_sec > 0 && now > a->last_tick_sec ? std::min(now-a->last_tick_sec, .1) : 0;
                a->last_tick_sec = now;
                updates.clear();
                std::size_t ordinal = 0;
                std::erase_if(a->tweens, [&](Tween& t) {
                    const bool custom = t.prop == AnimProp::Custom;
                    t.elapsed += dt;
                    if (t.elapsed < t.delay && t.delay - t.elapsed > 1e-12) {
                        if (custom) ++ordinal;
                        return false;
                    }
                    if (!t.started && t.use_current_as_from) sample(ctx, b->node, t);
                    t.started = true;
                    const double active = std::max(0., t.elapsed-t.delay);
                    double u = t.duration > 0 ? active/t.duration : 1;
                    if (std::abs(u-std::round(u)) < 1e-10) u = std::round(u);
                    bool done = u >= 1;
                    if (done && t.duration > 0 && (t.loop || (t.ping_pong && !t.reverse && u < 2))) {
                        if (t.ping_pong && std::fmod(std::floor(u), 2.) != 0) t.reverse = !t.reverse;
                        u -= std::floor(u);
                        t.elapsed = t.delay + u*t.duration;
                        done = false;
                    } else if (done && t.ping_pong && t.duration > 0) t.reverse = true;
                    const float eased = t.easing.eval(static_cast<float>(t.reverse ? 1-u : u));
                    if (custom) {
                        if (t.on_update) updates.push_back({ordinal, eased, done, std::move(t.on_update)});
                        if (!done) ++ordinal;
                    } else apply(ctx, b->node, t, eased);
                    if (done && t.on_complete) completed.emplace_back(e, std::move(t.on_complete));
                    return done;
                });
                if (a->tweens.empty()) ecs.remove_component<Animator>(e);
                // Call outside erase_if. Fixed-property edits can shift indices; custom
                // tweens are append-only until stopped together, so count only those.
                for (auto& update : updates) {
                    if (!ecs.is_valid(e)) break;
                    update.callback(e, update.progress);
                    if (update.done) continue;
                    a = ecs.get_component_raw<Animator>(e);
                    if (!a) break;
                    std::size_t index = 0;
                    for (auto& t : a->tweens) {
                        if (t.prop != AnimProp::Custom || index++ != update.ordinal) continue;
                        if (!t.on_update) t.on_update = std::move(update.callback);
                        break;
                    }
                }
            }
            for (auto& [e, cb] : completed) cb(e);
            for (auto [e, a] : ecs.view<Animator>()) if (!a.tweens.empty()) return true;
            return false;
        }
    }
}

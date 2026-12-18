#include <aui0/ui/context.h>
#include <aui0/layout/kernel_impl.h>

#include <algorithm>
#include <cmath>
#include <tuple>
#include <type_traits>
#include <vector>

namespace aui0::ui {
    namespace internal {
        bool tick_animators(Context&, double);
        bool sync_scroll_views(Context&);
        void mark_dsl_override(Context&, const layout::UINode*, std::uint16_t) noexcept;
    }
    using alib0::ecs::Entity;
    using alib0::ecs::EntityManager;
    using alib0::ecs::EntityWrapper;
    using layout::UINode;

    namespace {
        struct MeasurerRef { const TextMeasurer* ptr { nullptr }; };

        layout::Size measure_fallback(const Text& t, float max_width) noexcept {
            const float cell_w = 8.f * t.scale;
            if (t.content.empty() || !std::isfinite(cell_w) || cell_w <= 0) return {};
            const float lh = std::isfinite(t.line_height) && t.line_height > 0 ? t.line_height : 1.f;
            const float line_h = cell_w * lh;
            std::size_t columns = 0, widest = 0, lines = 1, space = 0;
            for (unsigned char c : t.content) {
                if ((c & 0xc0) == 0x80) continue;
                if (c == '\n') {
                    widest = std::max(widest, columns);
                    columns = space = 0;
                    ++lines;
                    continue;
                }
                if (t.wrap && max_width > 0 && columns && (columns + 1) * cell_w > max_width) {
                    const auto split = c == ' ' ? columns : space;
                    widest = std::max(widest, split ? split : columns);
                    columns = split && split < columns ? columns - split - 1 : 0;
                    space = 0;
                    ++lines;
                    if (c == ' ') continue;
                }
                if (c == ' ') space = columns;
                ++columns;
            }
            return {std::max(widest, columns) * cell_w, lines * line_h};
        }

        double tick_interval(double seconds) noexcept {
            return std::isfinite(seconds) && seconds > 0.0 ? seconds : 0.0;
        }
    }

    Context::Context(std::pmr::memory_resource* mr)
        : m_ecs(0, 0, mr ? mr : std::pmr::get_default_resource())
        , m_layout(UIWrapper(m_ecs), mr ? mr : std::pmr::get_default_resource()) {
        if (root()) {
            attach<UIRect>(root());
            bind_node_callbacks(root());
        }
    }

    void Context::bind_node_callbacks(UINode* node) noexcept {
        auto* b = node->data.base();
        b->on_layout_fn = [](EntityWrapper w, const layout::UIChange& c) noexcept {
            if (auto* r = w.get_raw<UIRect>()) {
                r->rect = layout::internal::enclosing(c.after_transform, {c.after.width, c.after.height});
            }
        };
        b->on_destroy_fn = [](EntityWrapper w) noexcept { w.destroy(); };
    }

    UINode* Context::create(UINode* parent, layout::Style style) {
        if (!parent) return nullptr;
        UIWrapper w(m_ecs);
        UINode* n = nullptr;
        try {
            n = m_layout.add(parent, style, w);
            if (!n) {
                w.destroy();
                return nullptr;
            }
            attach<UIRect>(n);
            bind_node_callbacks(n);
            return n;
        } catch (...) {
            if (n) m_layout.remove(n);
            w.destroy();
            throw;
        }
    }

    UINode* Context::create_text(UINode* parent, std::string content, layout::Style style, Text props) {
        auto* n = create(parent, style);
        if (!n) return nullptr;
        props.content = std::move(content);
        try {
            attach<Text>(n, std::move(props));
            attach<MeasurerRef>(n, MeasurerRef{&m_text_measurer});
        } catch (...) {
            remove(n);
            throw;
        }
        n->data.base()->measure_fn = [](EntityWrapper w, float width) noexcept {
            auto* t = w.get_raw<Text>();
            if (!t) return layout::Size{};
            auto* ref = w.get_raw<MeasurerRef>();
            if (ref && ref->ptr && ref->ptr->measure)
                return ref->ptr->measure(ref->ptr->userdata, *t, width);
            return measure_fallback(*t, width);
        };
        return n;
    }

    UINode* Context::create_panel(UINode* parent, layout::Style style, Visual visual) {
        auto* n = create(parent, style);
        if (n && visual != Visual{}) {
            try {
                attach<Visual>(n, visual);
            } catch (...) {
                remove(n);
                throw;
            }
        }
        return n;
    }

    UINode* Context::resolve(Entity entity) noexcept {
        if (!entity.is_valid() || !m_ecs.is_valid(entity)) return nullptr;
        auto* b = m_ecs.get_component_raw<BaseComponent>(entity);
        return b ? b->node : nullptr;
    }

    UINode* Context::content_node(UINode* n) noexcept {
        if (!n) return nullptr;
        if (auto* slot = get<ContentSlot>(n)) return resolve(slot->content);
        return n;
    }

    UINode* Context::text_node(UINode* n) noexcept {
        if (!n) return nullptr;
        if (auto* slot = get<TextSlot>(n)) return resolve(slot->label);
        return n;
    }

    bool Context::set_text(UINode* n, std::string content) {
        UINode* owner = n;
        n = text_node(n);
        auto* t = get<Text>(n);
        if (!t) return false;
        internal::mark_dsl_override(*this, owner, 1u << 0);
        if (n != owner) internal::mark_dsl_override(*this, n, 1u << 0);
        if (t->content == content) return true;
        t->content = std::move(content);
        return invalidate_measure(n);
    }

    bool Context::set_text_props(UINode* n, Text props) {
        n = text_node(n);
        auto* t = get<Text>(n);
        if (!t) return false;
        if (*t == props) return true;
        const bool measure = t->content != props.content || t->scale != props.scale ||
                             t->wrap != props.wrap || t->line_height != props.line_height;
        *t = std::move(props);
        return measure ? invalidate_measure(n) : invalidate_paint(n);
    }

    bool Context::set_visual(UINode* n, Visual visual) {
        if (!n) return false;
        if (auto* v = get<Visual>(n)) {
            if (*v == visual) return true;
            *v = visual;
        } else {
            attach<Visual>(n, visual);
        }
        return invalidate_paint(n);
    }

    bool Context::remove(UINode* n) { return n && m_layout.remove(n); }
    bool Context::clear_physical_children(UINode* n) {
        if (!n) return false;
        while (!n->next_layer.empty()) {
            if (!m_layout.remove(n->next_layer.back())) return false;
        }
        return true;
    }
    bool Context::clear_children(UINode* n) {
        return clear_physical_children(content_node(n));
    }
    bool Context::reparent(UINode* n, UINode* parent, std::size_t index) {
        return n && parent && m_layout.reparent(n, parent, index);
    }
    bool Context::set_style(UINode* n, layout::Style s) {
        if (!n) return false;
        if (m_dsl) {
            const auto& old = n->style;
            std::uint16_t mask = 0;
            if (old.hidden != s.hidden) mask |= 1u << 1;
            if (old.width.unit != s.width.unit || old.width.value != s.width.value) mask |= 1u << 2;
            if (old.height.unit != s.height.unit || old.height.value != s.height.value) mask |= 1u << 3;
            if (old.opacity != s.opacity) mask |= 1u << 4;
            if (old.x != s.x) mask |= 1u << 5;
            if (old.y != s.y) mask |= 1u << 6;
            if (old.scale.x != s.scale.x || old.scale.y != s.scale.y) mask |= 1u << 7;
            if (old.rotation != s.rotation) mask |= 1u << 8;
            if (mask) internal::mark_dsl_override(*this, n, mask);
        }
        return m_layout.set_style(n, s);
    }
    bool Context::invalidate_paint(UINode* n) { return n && m_layout.invalidate_paint(n); }
    bool Context::invalidate_rect(UINode* n, layout::Rect local_rect) {
        return m_layout.invalidate_rect(n, local_rect);
    }

    void Context::set_text_measurer(TextMeasurer measurer) {
        m_text_measurer = measurer;
        for (auto [e, text] : m_ecs.view<Text>()) {
            if (!m_ecs.is_valid(e)) continue;
            if (auto* b = m_ecs.get_component_raw<BaseComponent>(e); b && b->node)
                m_layout.invalidate_measure(b->node);
        }
    }

    bool Context::invalidate_measure(UINode* n) { return n && m_layout.invalidate_measure(n); }
    bool Context::update(layout::Size viewport, bool discard) {
        if (!m_layout.update(viewport, discard)) return false;
        std::size_t committed = m_layout.stats().committed;
        if (internal::sync_scroll_views(*this)) {
            const auto prev = m_layout.damage();
            std::vector<layout::Rect> saved(prev.begin(), prev.end());
            for (const auto& r : saved) m_layout.invalidate_screen_rect(r);
            if (!m_layout.update(viewport, discard)) return false;
            committed += m_layout.stats().committed;
        }
        // 滚动或布局位移后，若指针位置已知且未处于拖拽捕获，重新命中悬停链以触发 on-leave / on-enter。
        if (committed > 0 && !m_captured.is_valid() && m_last_pointer.has_value()) {
            (void)dispatch_pointer_move(*m_last_pointer);
        }
        return true;
    }
    UINode* Context::hit_test(layout::Point p, bool (*accept)(const UINode&) noexcept) const {
        return m_layout.hit_test(p, accept);
    }

    namespace {
        // 回调可删除实体、移动组件或替换自身，调用后必须重新查找槽位。
        template<class C, class F, class... Args>
        bool invoke_handler(EntityManager& em, Entity e, C& component, F C::*slot, Args... args) {
            auto fn = std::move(component.*slot);
            if (!fn) return false;
            auto restore = [&] {
                if (!em.is_valid(e)) return;
                if (auto* c = em.get_component_raw<C>(e); c && !(c->*slot)) c->*slot = std::move(fn);
            };
            bool keep = true;
            try {
                if constexpr (std::is_void_v<std::invoke_result_t<F&, Entity, Args...>>) fn(e, args...);
                else keep = fn(e, args...);
            } catch (...) {
                restore();
                throw;
            }
            restore();
            return keep;
        }

        UINode* node_of(EntityManager& em, Entity e) {
            auto* b = em.is_valid(e) ? em.get_component_raw<BaseComponent>(e) : nullptr;
            return b ? b->node : nullptr;
        }

        std::vector<Entity> route(UINode* n) {
            std::vector<Entity> path;
            for (; n; n = n->parent) path.push_back(n->data.get_entity());
            return path;
        }

        template<class C, class F, class... Args>
        bool bubble(EntityManager& em, UINode* n, F C::*slot, Args... args) {
            for (auto e : route(n)) {
                if (!em.is_valid(e)) continue;
                auto* c = em.get_component_raw<C>(e);
                if (c && c->enabled && invoke_handler(em, e, *c, slot, args...)) return true;
            }
            return false;
        }

        void notify_focus(EntityManager& em, Entity e, bool value) {
            if (!em.is_valid(e)) return;
            if (auto* f = em.get_component_raw<CanFocus>(e)) {
                f->focused = value;
                invoke_handler(em, e, *f, &CanFocus::on_focus, value);
            }
        }

        void end_drag(EntityManager& em, Entity e, layout::Point p) {
            if (!em.is_valid(e)) return;
            if (auto* d = em.get_component_raw<CanDrag>(e)) {
                d->dragging = false;
                invoke_handler(em, e, *d, &CanDrag::on_drag, p, false, true);
            }
        }

        void notify_hover(EntityManager& em, Entity e, bool value) {
            if (!em.is_valid(e)) return;
            if (auto* h = em.get_component_raw<CanHover>(e)) {
                h->hovered = value;
                invoke_handler(em, e, *h, &CanHover::on_hover, value);
            }
        }
    }

    TickSchedule Context::tick(double now_sec) {
        std::vector<Entity> pending;
        for (auto [e, ct] : m_ecs.view<CanTick>()) pending.push_back(e);
        for (Entity e : pending) {
            if (!m_ecs.is_valid(e)) continue;
            auto* ct = m_ecs.get_component_raw<CanTick>(e);
            if (!ct) continue;
            const double interval = tick_interval(ct->interval_sec);
            if (interval > 0.0) {
                if (ct->next_due_sec <= 0.0) {
                    ct->last_tick_sec = now_sec;
                    ct->next_due_sec = now_sec + interval;
                }
                if (!(now_sec >= ct->next_due_sec)) continue;
                const double missed = std::floor((now_sec - ct->next_due_sec) / interval);
                ct->next_due_sec += (missed + 1.0) * interval;
            }
            const double dt = ct->last_tick_sec > 0.0 && now_sec >= ct->last_tick_sec
                ? now_sec - ct->last_tick_sec : interval;
            ct->last_tick_sec = now_sec;
            if (!invoke_handler(m_ecs, e, *ct, &CanTick::on_tick, dt) && m_ecs.is_valid(e))
                m_ecs.remove_component<CanTick>(e);
        }

        TickSchedule schedule;
        schedule.wants_frame |= internal::tick_animators(*this, now_sec);
        for (auto [e, ct] : m_ecs.view<CanTick>()) {
            const double interval = tick_interval(ct.interval_sec);
            if (interval == 0.0) {
                schedule.wants_frame = true;
                continue;
            }
            const double due = ct.next_due_sec > 0.0 ? ct.next_due_sec : now_sec + interval;
            if (!schedule.next_deadline || due < *schedule.next_deadline) schedule.next_deadline = due;
        }
        return schedule;
    }

    bool Context::is_visible(const UINode* n) const noexcept {
        if (!n) return false;
        for (; n; n = n->parent) if (n->style.hidden) return false;
        return true;
    }

    bool Context::set_visible(UINode* n, bool visible) {
        if (!n) return false;
        auto s = n->style;
        if (s.hidden == !visible) return true;
        s.hidden = !visible;
        if (!set_style(n, s)) return false;
        if (!visible) {
            auto hidden = [&](Entity e) { return e.is_valid() && !is_visible(node_of(m_ecs, e)); };
            if (hidden(m_pressed)) m_pressed = Entity::null();
            if (hidden(m_captured)) clear_capture();
            if (!m_hover_chain.empty()) {
                std::size_t keep = 0;
                while (keep < m_hover_chain.size() && !hidden(m_hover_chain[keep])) ++keep;
                if (keep < m_hover_chain.size()) {
                    std::vector<Entity> leaving(m_hover_chain.begin() + static_cast<std::ptrdiff_t>(keep),
                                                m_hover_chain.end());
                    m_hover_chain.resize(keep);
                    m_hovered = m_hover_chain.empty() ? Entity::null() : m_hover_chain.back();
                    for (auto it = leaving.rbegin(); it != leaving.rend(); ++it) {
                        notify_hover(m_ecs, *it, false);
                    }
                }
            }
            if (hidden(m_focused)) clear_focus();
        }
        return true;
    }

    void Context::set_focus(Entity e) {
        if (!m_ecs.is_valid(e)) e = Entity::null();
        if (e == m_focused) return;
        if (e.is_valid()) {
            if (auto* f = m_ecs.get_component_raw<CanFocus>(e); f && !f->enabled) return;
            if (auto* n = node_of(m_ecs, e); n && !is_visible(n)) return;
        }
        const auto prev = std::exchange(m_focused, e);
        notify_focus(m_ecs, prev, false);
        if (m_focused == e) notify_focus(m_ecs, e, true);
        if (!m_ecs.is_valid(m_focused)) m_focused = Entity::null();
    }

    void Context::clear_focus() { set_focus(Entity::null()); }

    Entity Context::focus_next(bool reverse) {
        set_focus(next_tab(m_focused, reverse));
        return m_focused;
    }

    void Context::clear_capture() {
        m_pressed = Entity::null();
        end_drag(m_ecs, std::exchange(m_captured, Entity::null()), {});
    }

    EventResult Context::dispatch_pointer_down(layout::Point p) {
        clear_capture();
        const auto path = route(m_layout.hit_test(p));
        Entity target = Entity::null();
        for (auto e : path) {
            if (!m_ecs.is_valid(e)) continue;
            auto* f = m_ecs.get_component_raw<CanFocus>(e);
            auto* tab = m_ecs.get_component_raw<CanTab>(e);
            if (f ? f->enabled : tab && tab->enabled) {
                target = e;
                break;
            }
        }
        set_focus(target);
        for (auto e : path) {
            auto* d = get<CanDrag>(node_of(m_ecs, e));
            if (!d || !d->enabled || !is_visible(node_of(m_ecs, e))) continue;
            m_captured = e;
            d->dragging = true;
            invoke_handler(m_ecs, e, *d, &CanDrag::on_drag, p, true, false);
            if (!m_ecs.is_valid(m_captured)) m_captured = Entity::null();
            return EventResult::Consume;
        }
        for (auto e : path) {
            auto* n = node_of(m_ecs, e);
            auto* c = get<CanClick>(n);
            if (!c || !c->enabled || !is_visible(n)) continue;
            m_pressed = e;
            return EventResult::Consume;
        }
        return target.is_valid() ? EventResult::Consume : EventResult::Pass;
    }

    EventResult Context::dispatch_pointer_up(layout::Point p) {
        if (m_captured.is_valid()) {
            m_pressed = Entity::null();
            end_drag(m_ecs, std::exchange(m_captured, Entity::null()), p);
            return EventResult::Consume;
        }
        const auto pressed = std::exchange(m_pressed, Entity::null());
        if (!m_ecs.is_valid(pressed)) return EventResult::Pass;
        for (auto* n = m_layout.hit_test(p); n; n = n->parent) {
            if (n->data.get_entity() != pressed) continue;
            auto* c = get<CanClick>(n);
            if (!c || !c->enabled) break;
            invoke_handler(m_ecs, pressed, *c, &CanClick::on_click, p);
            return EventResult::Consume;
        }
        return EventResult::Pass;
    }

    EventResult Context::dispatch_scroll(layout::Point p, float dx, float dy) {
        m_last_pointer = p;
        return bubble(m_ecs, hit_test(p), &CanScroll::on_scroll, dx, dy) ? EventResult::Consume : EventResult::Pass;
    }

    EventResult Context::dispatch_key(Key key, Modifiers mods) {
        if (bubble(m_ecs, node_of(m_ecs, m_focused), &CanKey::on_key, key, mods)) return EventResult::Consume;
        if (key != Key::Tab) return EventResult::Pass;
        focus_next(has_mod(mods, Modifiers::Shift));
        return EventResult::Consume;
    }

    EventResult Context::dispatch_char(char32_t cp) {
        if (cp < 32) return EventResult::Pass;
        return bubble(m_ecs, node_of(m_ecs, m_focused), &CanKey::on_char, cp) ? EventResult::Consume : EventResult::Pass;
    }

    bool Context::dispatch_click(layout::Point p) {
        for (Entity e : route(hit_test(p))) {
            if (!m_ecs.is_valid(e)) continue;
            auto* c = m_ecs.get_component_raw<CanClick>(e);
            if (!c || !c->enabled) continue;
            const bool blocks = c->blocks_pointer;
            invoke_handler(m_ecs, e, *c, &CanClick::on_click, p);
            if (blocks) return true;
        }
        return false;
    }

    Entity Context::dispatch_pointer_move(layout::Point p) {
        m_last_pointer = p;
        if (m_captured.is_valid()) {
            auto* d = get<CanDrag>(node_of(m_ecs, m_captured));
            if (d && d->enabled) {
                invoke_handler(m_ecs, m_captured, *d, &CanDrag::on_drag, p, true, false);
                if (!m_ecs.is_valid(m_captured)) m_captured = Entity::null();
                return m_hovered;
            }
            if (d) d->dragging = false;
            m_captured = Entity::null();
        }
        std::vector<Entity> next_chain;
        for (auto* n = m_layout.hit_test(p); n; n = n->parent) {
            if (auto* h = get<CanHover>(n); h && h->enabled) {
                next_chain.push_back(n->data.get_entity());
            }
        }
        std::reverse(next_chain.begin(), next_chain.end()); // root-to-leaf
        std::size_t common = 0;
        const std::size_t limit = std::min(m_hover_chain.size(), next_chain.size());
        while (common < limit && m_hover_chain[common] == next_chain[common]) ++common;
        if (common == m_hover_chain.size() && common == next_chain.size()) return m_hovered;

        std::vector<Entity> leaving(m_hover_chain.begin() + static_cast<std::ptrdiff_t>(common),
                                    m_hover_chain.end());
        std::vector<Entity> entering(next_chain.begin() + static_cast<std::ptrdiff_t>(common),
                                     next_chain.end());
        m_hover_chain = std::move(next_chain);
        m_hovered = m_hover_chain.empty() ? Entity::null() : m_hover_chain.back();

        // 标准 DOM/CSS mouseleave(叶->根) / mouseenter(根->叶) 语义。
        for (auto it = leaving.rbegin(); it != leaving.rend(); ++it) {
            notify_hover(m_ecs, *it, false);
        }
        for (Entity e : entering) {
            if (std::ranges::contains(m_hover_chain, e)) {
                notify_hover(m_ecs, e, true);
            }
        }
        if (!m_ecs.is_valid(m_hovered)) m_hovered = Entity::null();
        return m_hovered;
    }

    void Context::clear_hover() {
        m_last_pointer.reset();
        if (m_hover_chain.empty()) {
            m_hovered = Entity::null();
            return;
        }
        auto leaving = std::exchange(m_hover_chain, {});
        m_hovered = Entity::null();
        for (auto it = leaving.rbegin(); it != leaving.rend(); ++it) {
            notify_hover(m_ecs, *it, false);
        }
    }

    Entity Context::next_tab(Entity current, bool reverse, float row_tolerance) {
        const double tol = std::max(0.f, row_tolerance);
        struct Candidate {
            Entity entity = Entity::null();
            int order {};
            double row {};
            float x {};
            bool operator<(const Candidate& b) const {
                return std::tie(order, row, x, entity.id) < std::tie(b.order, b.row, b.x, b.entity.id);
            }
        };
        auto candidate = [&](Entity e, const CanTab& tab, const UIRect& bounds) -> Candidate {
            if (!tab.enabled || bounds.rect.empty()) return {};
            auto* b = m_ecs.get_component_raw<BaseComponent>(e);
            if (b && b->node && (!b->node->placed || !is_visible(b->node))) return {};
            if (auto* f = m_ecs.get_component_raw<CanFocus>(e); f && !f->enabled) return {};
            const auto [x, y, width, height] = bounds.rect;
            if (!std::isfinite(x) || !std::isfinite(y)) return {};
            return {e, tab.order, tol > 0 ? std::floor(y / tol) : y, x};
        };
        Candidate cur, first, last, next, prev;
        if (m_ecs.is_valid(current)) {
            auto* tab = m_ecs.get_component_raw<CanTab>(current);
            auto* bounds = m_ecs.get_component_raw<UIRect>(current);
            if (tab && bounds) cur = candidate(current, *tab, *bounds);
        }
        for (auto [e, tab, bounds] : m_ecs.view<CanTab, UIRect>()) {
            const auto c = candidate(e, tab, bounds);
            if (!c.entity.is_valid()) continue;
            if (!first.entity.is_valid() || c < first) first = c;
            if (!last.entity.is_valid() || last < c) last = c;
            if (!cur.entity.is_valid()) continue;
            if (cur < c && (!next.entity.is_valid() || c < next)) next = c;
            if (c < cur && (!prev.entity.is_valid() || prev < c)) prev = c;
        }
        if (reverse) return prev.entity.is_valid() ? prev.entity : last.entity;
        return next.entity.is_valid() ? next.entity : first.entity;
    }
} // namespace aui0::ui

#include <aui0/ui/context.h>
#include <aui0/ui/font.h>
#include <aui0/layout/kernel_impl.h>

#include <cmath>
#include <tuple>
#include <vector>

namespace aui0::ui {
    using alib0::ecs::Entity;
    using alib0::ecs::EntityManager;
    using alib0::ecs::EntityWrapper;
    using layout::UINode;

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
        } catch (...) {
            remove(n);
            throw;
        }
        n->data.base()->measure_fn = [](EntityWrapper w, float width) noexcept {
            auto* t = w.get_raw<Text>();
            return t ? measure_text(t->content, t->scale, t->line_height, t->wrap, width) : layout::Size{};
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

    bool Context::set_text(UINode* n, std::string content) {
        auto* t = get<Text>(n);
        if (!t) return false;
        if (t->content == content) return true;
        t->content = std::move(content);
        return invalidate_measure(n);
    }

    bool Context::set_text_props(UINode* n, Text props) {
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
    bool Context::reparent(UINode* n, UINode* parent, std::size_t index) {
        return n && parent && m_layout.reparent(n, parent, index);
    }
    bool Context::set_style(UINode* n, layout::Style s) { return n && m_layout.set_style(n, s); }
    bool Context::invalidate_paint(UINode* n) { return n && m_layout.invalidate_paint(n); }
    bool Context::invalidate_measure(UINode* n) { return n && m_layout.invalidate_measure(n); }
    bool Context::update(layout::Size viewport, bool discard) { return m_layout.update(viewport, discard); }
    UINode* Context::hit_test(layout::Point p, bool (*accept)(const UINode&) noexcept) const {
        return m_layout.hit_test(p, accept);
    }

    namespace {
        // 回调可删除实体、移动组件或替换自身，调用后必须重新查找槽位。
        template<class C, class F, class Arg>
        void invoke_handler(EntityManager& em, Entity e, C& component, F C::*slot, Arg arg) {
            auto fn = std::move(component.*slot);
            if (!fn) return;
            auto restore = [&] {
                if (!em.is_valid(e)) return;
                if (auto* c = em.get_component_raw<C>(e); c && !(c->*slot)) c->*slot = std::move(fn);
            };
            try {
                fn(e, arg);
            } catch (...) {
                restore();
                throw;
            }
            restore();
        }

        void notify_hover(EntityManager& em, Entity e, bool value) {
            if (!em.is_valid(e)) return;
            if (auto* h = em.get_component_raw<CanHover>(e)) {
                h->hovered = value;
                invoke_handler(em, e, *h, &CanHover::on_hover, value);
            }
        }
    }

    bool Context::dispatch_click(layout::Point p) {
        auto* hit = m_layout.hit_test(p);
        if (!hit) return false;
        std::vector<Entity> path;
        for (auto* n = hit; n; n = n->parent) path.push_back(n->data.get_entity());
        for (Entity e : path) {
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
        Entity next = Entity::null();
        for (auto* n = m_layout.hit_test(p); n; n = n->parent) {
            if (auto* h = get<CanHover>(n); h && h->enabled) {
                next = n->data.get_entity();
                break;
            }
        }
        if (next == m_hovered) return m_hovered;
        const Entity prev = std::exchange(m_hovered, next);
        notify_hover(m_ecs, prev, false);
        if (m_hovered == next) notify_hover(m_ecs, next, true);
        if (!m_ecs.is_valid(m_hovered)) m_hovered = Entity::null();
        return m_hovered;
    }

    void Context::clear_hover() {
        if (m_hovered.is_valid()) notify_hover(m_ecs, std::exchange(m_hovered, Entity::null()), false);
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
            if (b && b->node && !b->node->placed) return {};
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

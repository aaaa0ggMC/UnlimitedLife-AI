#pragma once

#include <aui0/layout/kernel.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <ranges>

namespace aui0::layout {
namespace internal {
    using Unit = Length::Unit;
    inline constexpr std::size_t max_regions = 16;

    inline bool nonnegative(float n) { return std::isfinite(n) && n >= 0; }
    inline bool nonnegative(Edges e) {
        return nonnegative(e.top) && nonnegative(e.right) && nonnegative(e.bottom) && nonnegative(e.left);
    }
    inline float sum(Edges e, bool horizontal) { return horizontal ? e.horizontal() : e.vertical(); }
    inline float start(Edges e, bool horizontal) { return horizontal ? e.left : e.top; }

    inline Transform scaled_origin(Transform t, Size size, Point pivot, Point scale) {
        auto p = t.map({size.width * pivot.x * (1 - scale.x), size.height * pivot.y * (1 - scale.y)});
        return {t.c, t.s, p.x, p.y};
    }

    inline bool valid_style(const Style& s) {
        return nonnegative(s.width.value) && nonnegative(s.height.value) &&
               nonnegative(s.scale.x) && nonnegative(s.scale.y) && nonnegative(s.opacity) && s.opacity <= 1 &&
               nonnegative(s.min.width) && nonnegative(s.min.height) &&
               std::isfinite(s.max.width) && std::isfinite(s.max.height) &&
               s.max.width >= s.min.width && s.max.height >= s.min.height &&
               nonnegative(s.padding) && nonnegative(s.margin) && nonnegative(s.gap) &&
               nonnegative(s.grow) && nonnegative(s.shrink) && nonnegative(s.outset) &&
               std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.rotation) &&
               std::isfinite(s.pivot.x) && std::isfinite(s.pivot.y);
    }

    inline Rect intersect(Rect a, Rect b) {
        const float x = std::max(a.x, b.x), y = std::max(a.y, b.y);
        const float w = std::min(a.x + a.width, b.x + b.width) - x;
        const float h = std::min(a.y + a.height, b.y + b.height) - y;
        return w > 0 && h > 0 ? Rect{x, y, w, h} : Rect{};
    }

    inline bool main_axis(Mode mode, bool horizontal) {
        return mode == (horizontal ? Mode::Row : Mode::Column);
    }

    inline float limit(float value, const Style& s, bool horizontal) {
        return horizontal ? std::clamp(value, s.min.width, s.max.width)
                          : std::clamp(value, s.min.height, s.max.height);
    }

    inline Transform rotation(float degrees) {
        if (degrees == 0) return {};
        if (degrees == 90) return {0, 1};
        if (degrees == -90) return {0, -1};
        if (std::abs(degrees) == 180) return {-1, 0};
        const float radians = degrees * (std::numbers::pi_v<float> / 180);
        return {std::cos(radians), std::sin(radians)};
    }

    inline Rect enclosing(Transform t, Size size, float d = 0) {
        if (t.c == 1 && !t.s) return {t.tx - d, t.ty - d, size.width + 2*d, size.height + 2*d};
        const auto center = t.map({size.width / 2, size.height / 2});
        const float w = size.width + 2*d, h = size.height + 2*d;
        const float width = std::abs(t.c) * w + std::abs(t.s) * h;
        const float height = std::abs(t.s) * w + std::abs(t.c) * h;
        return {center.x - width / 2, center.y - height / 2, width, height};
    }

    template<class Phase>
    struct PhaseGuard {
        Phase& phase;
        Phase previous;
        PhaseGuard(Phase& current, Phase next) : phase(current), previous(std::exchange(current, next)) {}
        ~PhaseGuard() { phase = previous; }
    };

    inline constexpr auto layout_bits = dirty_bits(DirtyFlag::MeasureX) | dirty_bits(DirtyFlag::MeasureY) |
                                        dirty_bits(DirtyFlag::ArrangeX) | dirty_bits(DirtyFlag::ArrangeY);
} // namespace internal

    template<LayoutPayload T>
    Engine<T>::Engine(T data, std::pmr::memory_resource* mr)
        : m_mr(mr ? mr : std::pmr::get_default_resource()), m_nodes(m_mr), m_stack(m_mr), m_z_scratch(m_mr),
          m_changes(m_mr), m_pending(m_mr), m_damage(m_mr), m_repaint(m_mr) {
        init_root(std::move(data));
    }

    template<LayoutPayload T>
    Engine<T>::Engine(std::pmr::memory_resource* mr) requires std::default_initializable<T>
        : Engine(T{}, mr) {}

    template<LayoutPayload T>
    void Engine<T>::refresh_z_flag(Node<T>* parent) noexcept {
        if (!parent) return;
        bool any = false;
        for (const auto* c : parent->next_layer) {
            if (c->style.z_order != 0) {
                any = true;
                break;
            }
        }
        parent->has_z_children = any;
    }

    template<LayoutPayload T>
    auto Engine<T>::iter_of(Node<T>* n) noexcept -> HiveIter {
        return {static_cast<typename HiveIter::BlockPtr>(n->slot_block), n->slot_index};
    }

    template<LayoutPayload T>
    bool Engine<T>::node_has_measure(const Node<T>* n) noexcept {
        if constexpr (HasMeasure<T>) return n->data.has_measure();
        return false;
    }

    template<LayoutPayload T>
    void Engine<T>::init_root(T&& data) {
        internal::PhaseGuard guard(m_phase, Phase::Mutating);
        auto it = m_nodes.emplace(m_mr, nullptr, Style{}, std::move(data));
        m_root = &*it;
        m_root->slot_block = it.block;
        m_root->slot_index = it.index;
        if constexpr (HasOnAttach<T>) {
            try {
                if (m_root->data.on_attach(m_root)) return;
            } catch (...) {
                m_nodes.erase_discard(it);
                m_root = nullptr;
                throw;
            }
            m_nodes.erase_discard(it);
            m_root = nullptr;
        }
    }

    template<LayoutPayload T>
    Engine<T>::~Engine() noexcept {
        m_phase = Phase::Destroying;
        if (m_root) destroy_subtree_noalloc(m_root);
        m_root = nullptr;
    }

    template<LayoutPayload T>
    void Engine<T>::destroy_subtree_noalloc(Node<T>* root_node) noexcept {
        auto* cur = root_node;
        while (cur) {
            while (!cur->next_layer.empty()) {
                auto* child = cur->next_layer.back();
                cur->next_layer.pop_back();
                cur = child;
            }
            if constexpr (HasOnDestroy<T>) cur->data.on_destroy(cur);
            auto* up = cur == root_node ? nullptr : cur->parent;
            m_nodes.erase_discard(iter_of(cur));
            cur = up;
        }
    }

    template<LayoutPayload T>
    void Engine<T>::mark_dirty(Node<T>* n, std::uint8_t flags) noexcept {
        using enum DirtyFlag;
        n->dirty |= flags;
        std::uint8_t sub = 0;
        if (flags & (dirty_bits(MeasureX) | dirty_bits(ArrangeX))) sub |= dirty_bits(SubtreeX);
        if (flags & (dirty_bits(MeasureY) | dirty_bits(ArrangeY))) sub |= dirty_bits(SubtreeY);
        if (flags & dirty_bits(Commit)) sub |= dirty_bits(SubtreeCommit);
        for (auto* p = n->parent; p && (p->dirty & sub) != sub; p = p->parent) p->dirty |= sub;
    }

    template<LayoutPayload T>
    Node<T>* Engine<T>::add(Node<T>* parent, Style style) requires std::default_initializable<T> {
        if (m_phase != Phase::Idle || !m_root || !parent) return nullptr;
        return add(parent, style, T{});
    }

    template<LayoutPayload T>
    Node<T>* Engine<T>::add(Node<T>* parent, Style style, T data) {
        if (m_phase != Phase::Idle || !m_root || !parent || !internal::valid_style(style)) return nullptr;
        internal::PhaseGuard guard(m_phase, Phase::Mutating);
        if (node_has_measure(parent)) return nullptr;
        auto& list = parent->next_layer;
        list.reserve(list.size() + 1);
        auto it = m_nodes.emplace(m_mr, parent, style, std::move(data));
        auto* n = &*it;
        n->slot_block = it.block;
        n->slot_index = it.index;
        if constexpr (HasOnAttach<T>) {
            try {
                if (!n->data.on_attach(n)) {
                    m_nodes.erase_discard(it);
                    return nullptr;
                }
            } catch (...) {
                m_nodes.erase_discard(it);
                throw;
            }
        }
        list.push_back(n);
        if (style.z_order != 0) parent->has_z_children = true;
        mark_dirty(parent, internal::layout_bits);
        mark_dirty(n, internal::layout_bits | dirty_bits(DirtyFlag::Commit));
        m_structure_dirty = true;
        return n;
    }

    template<LayoutPayload T>
    bool Engine<T>::remove(Node<T>* n) {
        if (m_phase != Phase::Idle || !m_root || !n || n == m_root || !n->parent) return false;
        internal::PhaseGuard guard(m_phase, Phase::Destroying);
        if (!n->style.clip_children) m_full_paint = true;
        if (!n->ink.empty()) m_pending.push_back(n->ink);
        m_changes.clear();
        m_repaint.clear();
        auto* parent = n->parent;
        std::erase(parent->next_layer, n);
        if (parent->has_z_children) refresh_z_flag(parent);
        mark_dirty(parent, internal::layout_bits);
        m_structure_dirty = true;
        destroy_subtree_noalloc(n);
        return true;
    }

    template<LayoutPayload T>
    bool Engine<T>::reparent(Node<T>* n, Node<T>* parent, std::size_t index) {
        if (m_phase != Phase::Idle || !m_root || !n || !parent || n == m_root || !n->parent) return false;
        internal::PhaseGuard guard(m_phase, Phase::Mutating);
        if (node_has_measure(parent)) return false;
        for (auto* p = parent; p; p = p->parent) if (p == n) return false;
        auto* old = n->parent;
        auto& from = old->next_layer;
        auto& to = parent->next_layer;
        auto it = std::find(from.begin(), from.end(), n);
        if (it == from.end()) return false;
        auto dst = std::min(index, to.size());
        if (parent == old) {
            const auto src = static_cast<std::size_t>(it - from.begin());
            if (dst > src) --dst;
            if (dst == src) return true;
            if (!n->style.clip_children) m_full_paint = true;
            if (!n->ink.empty()) m_pending.push_back(n->ink);
            if (dst < src) std::rotate(from.begin() + dst, it, it + 1);
            else std::rotate(it, it + 1, from.begin() + dst + 1);
        } else {
            to.reserve(to.size() + 1);
            if (!n->style.clip_children) m_full_paint = true;
            if (!n->ink.empty()) m_pending.push_back(n->ink);
            from.erase(it);
            to.insert(to.begin() + dst, n);
            n->parent = parent;
            if (old->has_z_children) refresh_z_flag(old);
            if (n->style.z_order != 0) parent->has_z_children = true;
            mark_dirty(old, internal::layout_bits);
        }
        mark_dirty(parent, internal::layout_bits);
        mark_dirty(n, dirty_bits(DirtyFlag::Commit));
        m_structure_dirty = true;
        return true;
    }

    template<LayoutPayload T>
    bool Engine<T>::set_style(Node<T>* n, Style s) {
        if (m_phase != Phase::Idle || !m_root || !n || !internal::valid_style(s)) return false;
        internal::PhaseGuard guard(m_phase, Phase::Mutating);
        const auto& old = n->style;
        if (old == s) return true;
        if (old.padding != s.padding && !n->ink.empty()) m_pending.push_back(n->ink);
        const bool hidden = old.hidden != s.hidden;
        if (hidden && !old.clip_children) m_full_paint = true;
        if (old.clip_children != s.clip_children) {
            // The inherited AABB can remain identical when toggling a full-size container.
            for (auto* child : n->next_layer) mark_dirty(child, dirty_bits(DirtyFlag::Commit));
        }
        if (old.scale != s.scale || old.opacity != s.opacity || old.clip_children != s.clip_children)
            mark_dirty(n, dirty_bits(DirtyFlag::Commit));
        if (hidden || old.x != s.x || old.y != s.y || old.rotation != s.rotation || old.pivot != s.pivot || old.outset != s.outset)
            mark_dirty(n, dirty_bits(DirtyFlag::Commit));
        if (hidden) {
            mark_dirty(n, internal::layout_bits);
            if (n->parent) mark_dirty(n->parent, internal::layout_bits);
        }
        const bool content = old.mode != s.mode || old.padding != s.padding || old.gap != s.gap;
        const bool align = old.align != s.align || old.justify != s.justify;
        const bool flex = old.grow != s.grow || old.shrink != s.shrink;
        const bool margin = old.margin != s.margin;
        auto mark = [&](DirtyFlag measure, DirtyFlag arrange, bool dimension) {
            if (dimension || content) mark_dirty(n, dirty_bits(measure));
            if ((content || align) && !n->next_layer.empty()) mark_dirty(n, dirty_bits(arrange));
            if (!n->parent) return;
            if (margin) mark_dirty(n->parent, dirty_bits(measure));
            if (dimension || margin || flex) mark_dirty(n->parent, dirty_bits(arrange));
        };
        mark(DirtyFlag::MeasureX, DirtyFlag::ArrangeX,
             old.width != s.width || old.min.width != s.min.width || old.max.width != s.max.width);
        mark(DirtyFlag::MeasureY, DirtyFlag::ArrangeY,
             old.height != s.height || old.min.height != s.min.height || old.max.height != s.max.height);
        const bool z_changed = old.z_order != s.z_order;
        if (z_changed) {
            if (!old.clip_children || !s.clip_children) m_full_paint = true;
            else if (!n->ink.empty()) m_pending.push_back(n->ink);
        }
        n->style = s;
        if (z_changed && n->parent) refresh_z_flag(n->parent);
        return true;
    }

    template<LayoutPayload T>
    bool Engine<T>::invalidate_paint(Node<T>* n) {
        if (m_phase != Phase::Idle || !m_root || !n) return false;
        for (const auto* cur = n; cur; cur = cur->parent) {
            if (cur->style.hidden) return true;
        }
        internal::PhaseGuard guard(m_phase, Phase::Mutating);
        if (!n->ink.empty()) m_pending.push_back(n->ink);
        return true;
    }

    template<LayoutPayload T>
    bool Engine<T>::invalidate_rect(Node<T>* n, Rect local_rect) {
        if (m_phase != Phase::Idle || !m_root || !n || !n->placed || local_rect.empty()) return false;
        if (!std::isfinite(local_rect.x) || !std::isfinite(local_rect.y) ||
            !internal::nonnegative(local_rect.width) || !internal::nonnegative(local_rect.height)) return false;
        for (const auto* cur = n; cur; cur = cur->parent) {
            if (cur->style.hidden) return true;
        }
        internal::PhaseGuard guard(m_phase, Phase::Mutating);
        const auto scale = n->world_scale;
        const auto base = internal::scaled_origin(n->world, {n->box.width, n->box.height}, n->style.pivot, scale);
        const auto origin = base.map({local_rect.x * scale.x, local_rect.y * scale.y});
        const Transform t {n->world.c, n->world.s, origin.x, origin.y};
        const Rect mapped = internal::enclosing(t, {local_rect.width * scale.x, local_rect.height * scale.y});
        const Rect clipped = internal::intersect(mapped, n->ink);
        if (!clipped.empty()) m_pending.push_back(clipped);
        return true;
    }

    template<LayoutPayload T>
    bool Engine<T>::invalidate_measure(Node<T>* n) {
        if (!invalidate_paint(n)) return false;
        n->natural_width = n->measured_width = -1;
        mark_dirty(n, dirty_bits(DirtyFlag::MeasureX) | dirty_bits(DirtyFlag::MeasureY));
        return true;
    }

    template<LayoutPayload T>
    std::optional<Rect> Engine<T>::rect(const Node<T>* n) const noexcept {
        if (!n || !n->placed) return std::nullopt;
        return n->box;
    }

    template<LayoutPayload T>
    std::optional<Transform> Engine<T>::transform(const Node<T>* n) const noexcept {
        if (!n || !n->placed) return std::nullopt;
        return n->world;
    }

    template<LayoutPayload T>
    std::optional<Rect> Engine<T>::bounds(const Node<T>* n) const noexcept {
        if (!n || !n->placed) return std::nullopt;
        const Size size{n->box.width, n->box.height};
        return internal::enclosing(internal::scaled_origin(n->world, size, n->style.pivot, n->world_scale),
                                   {size.width * n->world_scale.x, size.height * n->world_scale.y});
    }

    template<LayoutPayload T>
    void Engine<T>::solve_axis(bool horizontal, bool full) {
        const auto measure = dirty_bits(horizontal ? DirtyFlag::MeasureX : DirtyFlag::MeasureY);
        const auto arrange = dirty_bits(horizontal ? DirtyFlag::ArrangeX : DirtyFlag::ArrangeY);
        const auto sub = dirty_bits(horizontal ? DirtyFlag::SubtreeX : DirtyFlag::SubtreeY);
        m_stack.clear();
        if (full || (m_root->dirty & (measure | sub))) m_stack.push_back({m_root});
        while (!m_stack.empty()) {
            auto* n = m_stack.back().node;
            if (m_stack.back().index < n->next_layer.size()) {
                auto* c = n->next_layer[m_stack.back().index++];
                if (full || (c->dirty & (measure | sub))) m_stack.push_back({c});
                continue;
            }
            m_stack.pop_back();
            if (full || (n->dirty & measure)) measure_node(*n, horizontal, full);
            n->dirty &= ~measure;
        }
        if (full || (m_root->dirty & (arrange | sub))) m_stack.push_back({m_root});
        while (!m_stack.empty()) {
            auto* n = m_stack.back().node;
            m_stack.pop_back();
            if ((full || (n->dirty & arrange)) && !n->next_layer.empty()) distribute_node(*n, horizontal, full);
            n->dirty &= ~(arrange | sub);
            for (auto* c : n->next_layer | std::views::reverse)
                if (full || (c->dirty & (arrange | sub))) m_stack.push_back({c});
        }
    }

    template<LayoutPayload T>
    void Engine<T>::measure_node(Node<T>& n, bool horizontal, bool full) {
        using namespace internal;
        ++m_stats.measured;
        const auto& s = n.style;
        const auto length = horizontal ? s.width : s.height;
        const auto dim = horizontal ? &Size::width : &Size::height;
        float value = 0;
        if (s.hidden) {
            if (n.basis.*dim != 0) {
                n.basis.*dim = 0;
                if (!full && n.parent) {
                    auto* p = n.parent;
                    mark_dirty(p, dirty_bits(horizontal ? DirtyFlag::ArrangeX : DirtyFlag::ArrangeY));
                    if (p->parent && (horizontal ? p->style.width : p->style.height).unit == Unit::Auto)
                        mark_dirty(p, dirty_bits(horizontal ? DirtyFlag::MeasureX : DirtyFlag::MeasureY));
                }
            }
            return;
        }
        if (length.unit == Unit::Pixel) value = length.value;
        else if (length.unit == Unit::Auto) {
            if (node_has_measure(&n)) {
                if constexpr (HasMeasure<T>) {
                    if (horizontal) {
                        if (n.natural_width < 0) {
                            const float w = n.data.measure(std::numeric_limits<float>::infinity()).width;
                            n.natural_width = nonnegative(w) ? w : 0;
                        }
                        value = n.natural_width;
                    } else {
                        const float w = std::max(0.f, n.local.width - s.padding.horizontal());
                        if (w != n.measured_width) {
                            const float h = n.data.measure(w).height;
                            n.measured_height = nonnegative(h) ? h : 0;
                            n.measured_width = w;
                        }
                        value = n.measured_height;
                    }
                }
            } else {
                bool first_vis = true;
                for (const auto* ptr : n.next_layer) {
                    const auto& child = *ptr;
                    if (child.style.hidden) continue;
                    const float extent = child.basis.*dim + sum(child.style.margin, horizontal);
                    if (main_axis(s.mode, horizontal)) value += extent + (first_vis ? 0 : s.gap);
                    else value = std::max(value, extent);
                    first_vis = false;
                }
            }
            value += sum(s.padding, horizontal);
        }
        // 百分比和 Fill 不反向撑开 auto 父节点，避免循环依赖。
        const float next = limit(value, s, horizontal);
        if (n.basis.*dim == next) return;
        n.basis.*dim = next;
        if (full || !n.parent) return;
        auto* p = n.parent;
        mark_dirty(p, dirty_bits(horizontal ? DirtyFlag::ArrangeX : DirtyFlag::ArrangeY));
        if (p->parent && (horizontal ? p->style.width : p->style.height).unit == Unit::Auto)
            mark_dirty(p, dirty_bits(horizontal ? DirtyFlag::MeasureX : DirtyFlag::MeasureY));
    }

    template<LayoutPayload T>
    void Engine<T>::distribute_node(Node<T>& parent, bool horizontal, bool full) {
        using namespace internal;
        ++m_stats.arranged;
        const auto& p = parent.style;
        const bool main = main_axis(p.mode, horizontal);
        const auto extent = horizontal ? &Rect::width : &Rect::height;
        const auto position = horizontal ? &Rect::x : &Rect::y;
        const float available = std::max(0.f, parent.local.*extent - sum(p.padding, horizontal));
        auto assign = [&](Node<T>& n, float pos, float size) {
            const bool resized = n.local.*extent != size;
            if (!full && (resized || n.local.*position != pos)) {
                mark_dirty(&n, dirty_bits(DirtyFlag::Commit));
                // 本轴正在先序分配，父节点随后直接检查子节点，不能重新标记已访问的祖先。
                if (resized && !n.next_layer.empty())
                    n.dirty |= dirty_bits(horizontal ? DirtyFlag::ArrangeX : DirtyFlag::ArrangeY);
                if (resized && horizontal && node_has_measure(&n) && n.style.height.unit == Unit::Auto)
                    mark_dirty(&n, dirty_bits(DirtyFlag::MeasureY));
            }
            n.local.*extent = size;
            n.local.*position = pos;
        };
        double remaining = available;
        std::size_t count = 0;
        for (auto* child : parent.next_layer) {
            auto& n = *child;
            if (n.style.hidden) continue;
            const auto& s = n.style;
            const auto length = horizontal ? s.width : s.height;
            float size = horizontal ? n.basis.width : n.basis.height;
            if (length.unit == Unit::Percent) size = available * (length.value / 100);
            else if (!main && (length.unit == Unit::Fill ||
                               (length.unit == Unit::Auto && p.align == Align::Stretch))) {
                size = available - sum(s.margin, horizontal);
            }
            size = limit(size, s, horizontal);
            if (!main) {
                float pos = start(p.padding, horizontal) + start(s.margin, horizontal);
                const float slack = available - size - sum(s.margin, horizontal);
                if (p.align == Align::Center) pos += slack / 2;
                if (p.align == Align::End) pos += slack;
                assign(n, pos, size);
            } else {
                n.allocation = size;
                remaining -= size + sum(s.margin, horizontal) + (count++ ? p.gap : 0);
                n.weight = length.unit == Unit::Fill && !s.grow ? 1.f : s.grow;
            }
        }
        if (!main) return;

        // 每轮冻结触及 min/max 的项，剩余空间交给仍可伸缩的兄弟。
        double weights = 0;
        for (auto* child : parent.next_layer) {
            auto& n = *child;
            if (n.style.hidden) continue;
            if (remaining < 0) n.weight = double(n.style.shrink) * n.allocation;
            weights += n.weight;
        }
        while (remaining != 0 && weights > 0 && std::isfinite(remaining) && std::isfinite(weights)) {
            double next_weights = 0;
            double applied = 0;
            bool frozen = false;
            for (auto* child : parent.next_layer) {
                auto& n = *child;
                if (n.style.hidden || !n.weight) continue;
                auto& size = n.allocation;
                const double raw = size + remaining * (n.weight / weights);
                const float lo = horizontal ? n.style.min.width : n.style.min.height;
                const float hi = horizontal ? n.style.max.width : n.style.max.height;
                const float target = static_cast<float>(std::clamp(raw, -double(hi), double(hi)));
                const float actual = limit(target, n.style, horizontal);
                applied += double(actual) - size;
                size = actual;
                if (target != actual || raw < lo || raw > hi) {
                    frozen = true;
                    n.weight = 0;
                } else next_weights += n.weight;
            }
            remaining -= applied;
            if (!frozen) break;
            weights = next_weights;
        }
        float cursor = 0, gap = p.gap;
        if (remaining > 0) {
            if (p.justify == Justify::Center) cursor = remaining / 2;
            if (p.justify == Justify::End) cursor = remaining;
            if (p.justify == Justify::SpaceBetween && count > 1) gap += remaining / (count - 1);
        }
        for (auto* child : parent.next_layer) {
            auto& n = *child;
            if (n.style.hidden) continue;
            assign(n, start(p.padding, horizontal) + start(n.style.margin, horizontal) + cursor, n.allocation);
            cursor += n.allocation + sum(n.style.margin, horizontal) + gap;
        }
    }

    template<LayoutPayload T>
    void Engine<T>::damage_rect(Rect r) {
        using namespace internal;
        if (r.empty()) return;
        // 先向外对齐到像素，再合并。避免两个浮点区域落在同一像素上重复混合。
        const float left = std::floor(r.x), top = std::floor(r.y);
        r = {left, top, std::ceil(r.x + r.width) - left, std::ceil(r.y + r.height) - top};
        const Rect viewport {0, 0, m_viewport.width, m_viewport.height};
        r = intersect(r, viewport);
        if (r.empty()) return;
        for (std::size_t i = 0; i < m_damage.size();) {
            const Rect other = m_damage[i];
            if (intersect(other, r).empty()) {
                ++i;
                continue;
            }
            const float x = std::min(other.x, r.x), y = std::min(other.y, r.y);
            r = {x, y, std::max(other.x + other.width, r.x + r.width) - x,
                       std::max(other.y + other.height, r.y + r.height) - y};
            if (r == other) return;
            m_damage[i] = m_damage.back();
            m_damage.pop_back();
            i = 0;
        }
        if (m_damage.size() == max_regions) m_damage.assign(1, viewport);
        else m_damage.push_back(r);
    }

    template<LayoutPayload T>
    bool Engine<T>::commit_node(Node<T>& n) {
        using namespace internal;
        ++m_stats.committed;
        if (n.style.hidden) {
            if (!n.ink.empty()) damage_rect(n.ink);
            const bool changed = n.placed && (!n.box.empty() || !n.clip.empty() || !n.ink.empty());
            if (changed) m_changes.push_back({&n, n.box, Rect{}, false, n.world, n.world});
            n.box = n.clip = n.ink = {};
            n.placed = true;
            return false;
        }
        Rect box = n.local, clip = box;
        Transform inherited;
        float angle = 0;
        const Clip* mask = nullptr;
        Point offset {};
        Point scale = n.style.scale;
        float opacity = n.style.opacity;
        if (n.parent) {
            const auto& parent = *n.parent;
            offset = {box.x + n.style.x, box.y + n.style.y};
            box.x = parent.box.x + offset.x;
            box.y = parent.box.y + offset.y;
            inherited = parent.world;
            const auto ps = parent.world_scale;
            const auto pp = parent.style.pivot;
            offset.x += (ps.x - 1) * (offset.x + box.width * n.style.pivot.x - parent.box.width * pp.x);
            offset.y += (ps.y - 1) * (offset.y + box.height * n.style.pivot.y - parent.box.height * pp.y);
            scale = {ps.x * scale.x, ps.y * scale.y};
            opacity = std::clamp(parent.world_opacity * opacity, 0.f, 1.f);
            angle = parent.angle;
            mask = parent.child_mask;
            clip = parent.clip;
        }
        const Size size {box.width, box.height};
        const auto origin = inherited.map(offset);
        Transform world {inherited.c, inherited.s, origin.x, origin.y};
        if (n.style.rotation != 0) {
            const Point pivot {size.width * n.style.pivot.x, size.height * n.style.pivot.y};
            const auto anchor = world.map(pivot);
            angle = std::remainder(angle + std::remainder(n.style.rotation, 360.f), 360.f);
            world = rotation(angle);
            const auto rotated = world.map(pivot);
            world.tx = anchor.x - rotated.x;
            world.ty = anchor.y - rotated.y;
        }
        const float d = n.style.outset;
        const auto base = scaled_origin(world, size, n.style.pivot, scale);
        const Size scaled{size.width * scale.x, size.height * scale.y};
        const auto bounds = enclosing(base, scaled);
        const bool invisible = !opacity || !scale.x || !scale.y;
        const Rect ink = box.empty() || invisible ? Rect{} : intersect(clip, d ? enclosing(base, scaled, d) : bounds);
        const bool visual_changed = n.world_scale != scale || n.world_opacity != opacity;
        n.world_scale = scale;
        n.world_opacity = opacity;
        const bool changed = !n.placed || n.box != box || n.world != world;
        if (changed) m_changes.push_back({&n, n.box, box, !n.placed, n.world, world});
        if (changed || visual_changed || n.ink != ink) {
            damage_rect(n.ink);
            damage_rect(ink);
        }
        n.box = box;
        n.ink = ink;
        n.world = world;
        n.angle = angle;
        const Rect next_clip = !n.style.clip_children ? clip : box.empty() ? Rect{} : intersect(bounds, clip);
        const auto old_own_mask = n.own_mask;
        const Clip* next_mask = mask;
        // 叶节点也保留旋转链，首次添加子节点时无需重新提交父节点。
        if (n.style.clip_children && world.c && world.s) {
            n.own_mask = {base, scaled, mask};
            next_mask = &n.own_mask;
        }
        const bool mask_changed = n.child_mask != next_mask ||
                                  (next_mask == &n.own_mask && old_own_mask != n.own_mask);
        const bool propagate = changed || visual_changed || n.clip != next_clip || mask_changed;
        n.clip = next_clip;
        n.child_mask = next_mask;
        n.placed = true;
        return propagate;
    }

    template<LayoutPayload T>
    void Engine<T>::commit_tree(bool full) {
        constexpr auto commit = dirty_bits(DirtyFlag::Commit);
        constexpr auto sub = dirty_bits(DirtyFlag::SubtreeCommit);
        m_stack.clear();
        if (full || (m_root->dirty & (commit | sub))) m_stack.push_back({m_root, 0, full});
        while (!m_stack.empty()) {
            const Frame f = m_stack.back();
            m_stack.pop_back();
            auto* n = f.node;
            const bool had_sub = n->dirty & sub;
            bool force = false;
            if (f.forced || (n->dirty & commit)) force = commit_node(*n) || (f.forced && !n->style.hidden);
            n->dirty &= ~(commit | sub);
            if (n->style.hidden || (!force && !had_sub)) continue;
            for (auto* c : n->next_layer | std::views::reverse)
                if (force || (c->dirty & (commit | sub))) m_stack.push_back({c, 0, force});
        }
    }

    template<LayoutPayload T>
    void Engine<T>::collect_paint() {
        using internal::intersect;
        if (m_damage.empty()) return;
        Rect damage_bounds = m_damage.front();
        for (Rect r : m_damage) {
            const float x = std::min(damage_bounds.x, r.x), y = std::min(damage_bounds.y, r.y);
            damage_bounds = {x, y, std::max(damage_bounds.x + damage_bounds.width, r.x + r.width) - x,
                                   std::max(damage_bounds.y + damage_bounds.height, r.y + r.height) - y};
        }
        m_stack.clear();
        m_stack.push_back({m_root});
        while (!m_stack.empty()) {
            auto* n = m_stack.back().node;
            m_stack.pop_back();
            if (n->style.hidden || !n->world_opacity || !n->world_scale.x || !n->world_scale.y) continue;
            bool descend = !n->style.clip_children && !intersect(n->clip, damage_bounds).empty();
            if (!descend && (n->ink.empty() || (m_damage.size() > 1 && intersect(n->ink, damage_bounds).empty()))) continue;
            for (Rect region : m_damage) {
                const auto clip = intersect(n->ink, region);
                if (clip.empty()) continue;
                const auto* mask = n->parent ? n->parent->child_mask : nullptr;
                m_repaint.push_back({n, n->box, clip, n->world, mask, n->style.outset});
                if (!n->style.outset || !intersect(n->clip, region).empty()) descend = true;
            }
            if (descend) {
                if (!n->has_z_children) {
                    for (auto* c : n->next_layer | std::views::reverse) m_stack.push_back({c});
                } else {
                    m_z_scratch.assign(n->next_layer.begin(), n->next_layer.end());
                    std::stable_sort(m_z_scratch.begin(), m_z_scratch.end(), [](const Node<T>* a, const Node<T>* b) noexcept {
                        return a->style.z_order < b->style.z_order;
                    });
                    for (auto* c : m_z_scratch | std::views::reverse) m_stack.push_back({c});
                }
            }
        }
    }

    template<LayoutPayload T>
    template<class Visit, class Accept>
    Node<T>* Engine<T>::hit_test_if(Point p, Visit&& descend, Accept&& accept) const {
        if ((m_phase != Phase::Idle && m_phase != Phase::Notifying) || m_structure_dirty ||
            !m_root || !m_root->placed) return nullptr;
        internal::PhaseGuard guard(m_phase, Phase::HitTesting);
        m_stack.clear();
        m_z_scratch.clear();
        m_stack.push_back({m_root});
        while (!m_stack.empty()) {
            auto* n = m_stack.back().node;
            if (!m_stack.back().index) {
                if (n->style.hidden || !n->world_opacity || !n->world_scale.x || !n->world_scale.y) {
                    m_stack.pop_back();
                    continue;
                }
                if (!descend(*n)) {
                    m_stack.pop_back();
                    continue;
                }
                const auto& r = n->clip;
                if (!(p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height)) {
                    m_stack.pop_back();
                    continue;
                }
                if (n->angle != 0 || !n->style.clip_children) {
                    const auto scale = n->world_scale;
                    const auto q = internal::scaled_origin(n->world, {n->box.width, n->box.height}, n->style.pivot, scale).unmap(p);
                    const bool outside = q.x < 0 || q.y < 0 || q.x >= n->box.width * scale.x || q.y >= n->box.height * scale.y;
                    m_stack.back().forced = outside;
                    if (outside && n->style.clip_children) {
                        m_stack.pop_back();
                        continue;
                    }
                }
                if (n->has_z_children && !n->next_layer.empty()) {
                    const std::size_t off = m_z_scratch.size();
                    m_z_scratch.insert(m_z_scratch.end(), n->next_layer.begin(), n->next_layer.end());
                    std::stable_sort(m_z_scratch.begin() + static_cast<std::ptrdiff_t>(off), m_z_scratch.end(),
                                     [](const Node<T>* a, const Node<T>* b) noexcept {
                                         return a->style.z_order < b->style.z_order;
                                     });
                    m_stack.back().z_offset = off;
                    m_stack.back().z_count = n->next_layer.size();
                }
            }
            const std::size_t child_count = n->next_layer.size();
            if (m_stack.back().index < child_count) {
                const std::size_t rev_idx = child_count - ++m_stack.back().index;
                auto* child = m_stack.back().z_count
                    ? m_z_scratch[m_stack.back().z_offset + rev_idx]
                    : n->next_layer[rev_idx];
                m_stack.push_back({child});
                continue;
            }
            const bool outside = m_stack.back().forced;
            if (m_stack.back().z_count) m_z_scratch.resize(m_stack.back().z_offset);
            m_stack.pop_back();
            if (!outside && accept(*n)) {
                m_stack.clear();
                m_z_scratch.clear();
                return n;
            }
        }
        return nullptr;
    }

    template<LayoutPayload T>
    Node<T>* Engine<T>::hit_test(Point p, bool (*accept)(const Node<T>&) noexcept) const {
        return hit_test_if(p,
            [](const Node<T>&) noexcept { return true; },
            [accept](const Node<T>& n) noexcept { return !accept || accept(n); });
    }

    template<LayoutPayload T>
    bool Engine<T>::update(Size viewport, bool discard_pixels) {
        if (m_phase != Phase::Idle || !m_root || !internal::nonnegative(viewport.width) ||
            !internal::nonnegative(viewport.height)) return false;
        struct Guard {
            Engine& e;
            bool ok = false;
            ~Guard() {
                if (!ok) {
                    e.m_full_layout = e.m_full_paint = e.m_structure_dirty = true;
                    e.m_changes.clear();
                    e.m_damage.clear();
                    e.m_repaint.clear();
                }
                e.m_phase = Phase::Idle;
            }
        } guard{*this};
        m_phase = Phase::Updating;
        m_changes.clear();
        m_damage.clear();
        m_repaint.clear();
        m_stats = {};
        const bool resized = viewport != m_viewport;
        const bool full = m_full_layout || resized;
        const bool full_paint = m_full_paint || discard_pixels || resized;
        m_viewport = viewport;
        if (full_paint) damage_rect({0, 0, viewport.width, viewport.height});
        else for (Rect r : m_pending) damage_rect(r);
        if (full) m_root->local = {0, 0, viewport.width, viewport.height};
        solve_axis(true, full);
        solve_axis(false, full);
        commit_tree(full);
        collect_paint();
        m_pending.clear();
        m_full_layout = m_full_paint = m_structure_dirty = false;
        guard.ok = true;
        if constexpr (HasOnLayout<T>) {
            m_phase = Phase::Notifying;
            for (const auto& c : m_changes) c.node->data.on_layout(c);
        }
        return true;
    }

} // namespace aui0::layout

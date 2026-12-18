#include <aui0/layout.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <ranges>

namespace aui0::layout {
namespace {
    using Unit = Length::Unit;
    constexpr std::size_t max_regions = 16;

    bool nonnegative(float n) { return std::isfinite(n) && n >= 0; }

    bool valid_style(const Style& s) {
        return nonnegative(s.width.value) && nonnegative(s.height.value) &&
               nonnegative(s.min.width) && nonnegative(s.min.height) &&
               std::isfinite(s.max.width) && std::isfinite(s.max.height) &&
               s.max.width >= s.min.width && s.max.height >= s.min.height &&
               nonnegative(s.padding) && nonnegative(s.margin) && nonnegative(s.gap) &&
               nonnegative(s.grow) && nonnegative(s.shrink) && nonnegative(s.outset) &&
               std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.rotation) &&
               std::isfinite(s.pivot.x) && std::isfinite(s.pivot.y);
    }

    Rect intersect(Rect a, Rect b) {
        const float x = std::max(a.x, b.x), y = std::max(a.y, b.y);
        const float w = std::min(a.x + a.width, b.x + b.width) - x;
        const float h = std::min(a.y + a.height, b.y + b.height) - y;
        return w > 0 && h > 0 ? Rect{x, y, w, h} : Rect{};
    }

    bool main_axis(Mode mode, bool horizontal) {
        return mode == (horizontal ? Mode::Row : Mode::Column);
    }

    float limit(float value, const Style& s, bool horizontal) {
        return horizontal ? std::clamp(value, s.min.width, s.max.width)
                          : std::clamp(value, s.min.height, s.max.height);
    }

    Transform rotation(float degrees) {
        if (degrees == 0) return {};
        if (degrees == 90) return {0, 1};
        if (degrees == -90) return {0, -1};
        if (std::abs(degrees) == 180) return {-1, 0};
        const float radians = degrees * (std::numbers::pi_v<float> / 180);
        return {std::cos(radians), std::sin(radians)};
    }

    Rect enclosing(Transform t, Size size, float d = 0) {
        if (t.c == 1 && !t.s) return {t.tx - d, t.ty - d, size.width + 2*d, size.height + 2*d};
        const auto center = t.map({size.width / 2, size.height / 2});
        const float w = size.width + 2*d, h = size.height + 2*d;
        const float width = std::abs(t.c) * w + std::abs(t.s) * h;
        const float height = std::abs(t.s) * w + std::abs(t.c) * h;
        return {center.x - width / 2, center.y - height / 2, width, height};
    }
} // namespace

    bool PaintItem::covers(Point p) const noexcept {
        if (p.x < clip.x || p.y < clip.y || p.x >= clip.x + clip.width || p.y >= clip.y + clip.height) return false;
        auto inside = [p](Transform t, Size size, float d) {
            const auto q = t.unmap(p);
            return q.x >= -d && q.y >= -d && q.x < size.width + d && q.y < size.height + d;
        };
        if (!inside(transform, {rect.width, rect.height}, outset)) return false;
        for (auto* m = mask; m; m = m->parent) {
            if (!inside(m->transform, m->size, 0)) return false;
        }
        return true;
    }

    void Engine::Dirty::mark(std::size_t pos) {
        bits.set(pos);
        const auto word = pos / bits.bits_per_word;
        first = std::min(first, word);
        last = std::max(last, word);
    }

    std::optional<std::size_t> Engine::Dirty::pop(bool reverse) {
        while (first <= last) {
            const auto index = reverse ? last : first;
            const auto word = bits.words[index];
            if (word) {
                const auto bit = reverse ? bits.bits_per_word - 1 - std::countl_zero(word) : std::countr_zero(word);
                const auto pos = index * bits.bits_per_word + bit;
                bits.reset_unchecked(pos);
                return pos;
            }
            if (first == last) break;
            if (reverse) --last;
            else ++first;
        }
        first = SIZE_MAX;
        last = 0;
        return std::nullopt;
    }

    void Engine::Dirty::clear() {
        bits.clear();
        first = SIZE_MAX;
        last = 0;
    }

    Engine::Engine(std::pmr::memory_resource* mr)
        : m_nodes(0, mr, mr), m_order(mr), m_x(mr), m_y(mr), m_commit(mr), m_masks(mr),
          m_changes(mr), m_pending(mr), m_damage(mr), m_repaint(mr) {
        m_nodes.acquire().second.generation = m_generation;
    }

    bool Engine::valid(NodeId id) const noexcept {
        return m_nodes.is_occupied(id.index) && m_nodes[id.index].generation == id.generation;
    }

    NodeId Engine::add(NodeId parent, Style style, Binding binding) {
        if (m_updating || !valid(parent) || !valid_style(style) || m_nodes[parent.index].binding.measure ||
            m_generation == none) return {};
        auto [slot, n] = m_nodes.acquire();
        const auto i = static_cast<Index>(slot);
        n.generation = ++m_generation;
        n.style = style;
        n.binding = binding;
        n.parent = parent.index;
        auto& p = m_nodes[parent.index];
        if (p.last == none) p.first = i;
        else m_nodes[p.last].next = i;
        p.last = i;
        m_structure = true;
        return {i, n.generation};
    }

    bool Engine::remove(NodeId id) {
        if (m_updating || !valid(id) || id == root()) return false;
        // 子树被裁剪在根的 ink 内，删除时只需保留这个旧范围。
        m_nodes.reserve(m_nodes.size());
        auto& n = m_nodes[id.index];
        if (!n.ink.empty()) m_pending.push_back(n.ink);
        auto& parent = m_nodes[n.parent];
        Index prev = none;
        for (Index i = parent.first; i != id.index; i = m_nodes[i].next) prev = i;
        if (prev == none) parent.first = n.next;
        else m_nodes[prev].next = n.next;
        if (parent.last == id.index) parent.last = prev;
        n.next = none;
        // 从最左叶开始，释放后转到兄弟节点或回退到父节点。
        Index i = id.index;
        while (true) {
            auto& node = m_nodes[i];
            if (node.first != none) {
                i = node.first;
                node.first = none;
                continue;
            }
            const Index next = node.next != none ? node.next : node.parent;
            m_nodes.release(i);
            if (i == id.index) break;
            i = next;
        }
        m_structure = true;
        return true;
    }

    bool Engine::set_style(NodeId id, Style style) {
        if (m_updating || !valid(id) || !valid_style(style)) return false;
        auto& n = m_nodes[id.index];
        if (n.style == style) return true;
        if (!m_structure) {
            const auto& old = n.style;
            if (old.x != style.x || old.y != style.y || old.rotation != style.rotation ||
                old.pivot != style.pivot || old.outset != style.outset) m_commit.mark(n.begin);
            const bool content = old.mode != style.mode || old.padding != style.padding || old.gap != style.gap;
            const bool align = old.align != style.align || old.justify != style.justify;
            const bool flex = old.grow != style.grow || old.shrink != style.shrink;
            const bool margin = old.margin != style.margin;
            auto mark = [&](Axis& axis, bool dimension) {
                if (dimension || content) axis.measure.mark(n.begin);
                if ((content || align) && n.first != none) axis.arrange.mark(n.begin);
                if (n.parent == none) return;
                const auto parent = m_nodes[n.parent].begin;
                if (margin) axis.measure.mark(parent);
                // Percent/Fill 的自然尺寸可能不变，仍要重算实际分配。
                if (dimension || margin || flex) axis.arrange.mark(parent);
            };
            mark(m_x, old.width != style.width || old.min.width != style.min.width || old.max.width != style.max.width);
            mark(m_y, old.height != style.height || old.min.height != style.min.height || old.max.height != style.max.height);
        }
        if (n.style.padding != style.padding) invalidate_paint(id);
        n.style = style;
        return true;
    }

    bool Engine::invalidate_paint(NodeId id) {
        if (m_updating || !valid(id)) return false;
        const auto ink = m_nodes[id.index].ink;
        if (!ink.empty()) m_pending.push_back(ink);
        return true;
    }

    bool Engine::invalidate_measure(NodeId id) {
        if (!invalidate_paint(id)) return false;
        auto& n = m_nodes[id.index];
        n.natural_width = n.measured_width = -1;
        if (!m_structure) {
            m_x.measure.mark(n.begin);
            m_y.measure.mark(n.begin);
        }
        return true;
    }

    std::optional<Rect> Engine::rect(NodeId id) const noexcept {
        if (!valid(id) || !m_nodes[id.index].placed) return std::nullopt;
        return m_nodes[id.index].box;
    }

    std::optional<Transform> Engine::transform(NodeId id) const noexcept {
        if (!valid(id) || !m_nodes[id.index].placed) return std::nullopt;
        return m_nodes[id.index].world;
    }

    std::optional<Rect> Engine::bounds(NodeId id) const noexcept {
        const auto box = rect(id);
        if (!box) return std::nullopt;
        return enclosing(m_nodes[id.index].world, {box->width, box->height});
    }

    void Engine::rebuild_order() {
        m_order.clear();
        m_order.reserve(m_nodes.occupied_count());
        Index i = root().index;
        while (i != none) {
            m_nodes[i].begin = m_order.size();
            m_order.push_back(i);
            if (m_nodes[i].first != none) {
                i = m_nodes[i].first;
                continue;
            }
            while (i != none) {
                auto& n = m_nodes[i];
                n.end = m_order.size();
                if (n.next != none) {
                    i = n.next;
                    break;
                }
                i = n.parent;
            }
        }
        // 掩码按先序下标存放，仅在整树重建时调整容量，随后在 commit 中重建所有引用。
        m_masks.resize(m_order.size());
        m_commit.clear();
        m_structure = false;
    }

    // 每个轴先逆序汇总自然尺寸，再先序分配。宽度完全确定后才测量换行高度。
    void Engine::solve_axis(bool horizontal, bool full) {
        auto& axis = horizontal ? m_x : m_y;
        if (full) {
            axis.measure.clear();
            axis.arrange.clear();
            for (auto i : m_order | std::views::reverse) measure(m_nodes[i], horizontal, true);
            for (auto i : m_order) {
                auto& n = m_nodes[i];
                if (n.first != none) distribute(n, horizontal, true);
            }
            return;
        }
        while (auto pos = axis.measure.pop(true)) measure(m_nodes[m_order[*pos]], horizontal, false);
        while (auto pos = axis.arrange.pop()) distribute(m_nodes[m_order[*pos]], horizontal, false);
    }

    void Engine::measure(Node& n, bool horizontal, bool full) {
        ++m_stats.measured;
        const auto& s = n.style;
        const auto length = horizontal ? s.width : s.height;
        const auto dim = horizontal ? &Size::width : &Size::height;
        float value = 0;
        if (length.unit == Unit::Pixel) value = length.value;
        else if (length.unit == Unit::Auto) {
            if (auto fn = n.binding.measure) {
                if (horizontal) {
                    if (n.natural_width < 0) {
                        const float w = fn(n.binding.userdata, std::numeric_limits<float>::infinity()).width;
                        n.natural_width = nonnegative(w) ? w : 0;
                    }
                    value = n.natural_width;
                } else {
                    const float w = std::max(0.f, n.local.width - 2 * s.padding);
                    if (w != n.measured_width) {
                        const float h = fn(n.binding.userdata, w).height;
                        n.measured_height = nonnegative(h) ? h : 0;
                        n.measured_width = w;
                    }
                    value = n.measured_height;
                }
            } else {
                for (Index j = n.first; j != none; j = m_nodes[j].next) {
                    const auto& child = m_nodes[j];
                    const float extent = child.basis.*dim + 2 * child.style.margin;
                    if (main_axis(s.mode, horizontal)) value += extent + (j == n.first ? 0 : s.gap);
                    else value = std::max(value, extent);
                }
            }
            value += 2 * s.padding;
        }
        // 百分比和 Fill 不反向撑开 auto 父节点，避免循环依赖。
        const float next = limit(value, s, horizontal);
        if (n.basis.*dim == next) return;
        n.basis.*dim = next;
        if (full || n.parent == none) return;
        auto& axis = horizontal ? m_x : m_y;
        const auto& p = m_nodes[n.parent];
        axis.arrange.mark(p.begin);
        const auto parent_length = horizontal ? p.style.width : p.style.height;
        if (p.parent != none && parent_length.unit == Unit::Auto) axis.measure.mark(p.begin);
    }

    void Engine::distribute(Node& parent, bool horizontal, bool full) {
        ++m_stats.arranged;
        const auto& p = parent.style;
        const bool main = main_axis(p.mode, horizontal);
        const auto extent = horizontal ? &Rect::width : &Rect::height;
        const auto position = horizontal ? &Rect::x : &Rect::y;
        const float available = std::max(0.f, parent.local.*extent - 2 * p.padding);
        auto assign = [&](Node& n, float pos, float size) {
            const bool resized = n.local.*extent != size;
            if (!full && (resized || n.local.*position != pos)) {
                m_commit.mark(n.begin);
                if (resized && n.first != none) (horizontal ? m_x : m_y).arrange.mark(n.begin);
                if (resized && horizontal && n.binding.measure && n.style.height.unit == Unit::Auto)
                    m_y.measure.mark(n.begin);
            }
            n.local.*extent = size;
            n.local.*position = pos;
        };
        float remaining = available;
        std::size_t count = 0;
        for (Index i = parent.first; i != none; i = m_nodes[i].next) {
            auto& n = m_nodes[i];
            const auto& s = n.style;
            const auto length = horizontal ? s.width : s.height;
            float size = horizontal ? n.basis.width : n.basis.height;
            if (length.unit == Unit::Percent) size = available * (length.value / 100);
            else if (!main && (length.unit == Unit::Fill ||
                               (length.unit == Unit::Auto && p.align == Align::Stretch))) {
                size = available - 2 * s.margin;
            }
            size = limit(size, s, horizontal);
            if (!main) {
                float pos = p.padding + s.margin;
                const float slack = available - size - 2 * s.margin;
                if (p.align == Align::Center) pos += slack / 2;
                if (p.align == Align::End) pos += slack;
                assign(n, pos, size);
            } else {
                n.allocation = size;
                remaining -= size + 2 * s.margin + (count++ ? p.gap : 0);
                n.weight = length.unit == Unit::Fill && !s.grow ? 1.f : s.grow;
            }
        }
        if (!main) return;

        // 每轮冻结触及 min/max 的项，剩余空间交给仍可伸缩的兄弟。
        double weights = 0;
        for (Index i = parent.first; i != none; i = m_nodes[i].next) {
            auto& n = m_nodes[i];
            if (remaining < 0) n.weight = n.style.shrink * n.allocation;
            weights += n.weight;
        }
        while (remaining != 0 && weights > 0) {
            double next_weights = 0;
            float applied = 0;
            bool frozen = false;
            for (Index i = parent.first; i != none; i = m_nodes[i].next) {
                auto& n = m_nodes[i];
                if (!n.weight) continue;
                auto& size = n.allocation;
                const float target = size + remaining * (n.weight / weights);
                const float actual = limit(target, n.style, horizontal);
                applied += actual - size;
                size = actual;
                if (target != actual) {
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
        for (Index i = parent.first; i != none; i = m_nodes[i].next) {
            auto& n = m_nodes[i];
            assign(n, p.padding + n.style.margin + cursor, n.allocation);
            cursor += n.allocation + 2 * n.style.margin + gap;
        }
    }

    void Engine::damage_rect(Rect r) {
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

    void Engine::commit(std::size_t begin, std::size_t end) {
        m_stats.committed += end - begin;
        for (auto i : std::span(m_order).subspan(begin, end - begin)) {
            auto& n = m_nodes[i];
            Rect box = n.local, clip = box;
            Transform inherited;
            float angle = 0;
            const Clip* mask = nullptr;
            Point offset {};
            if (n.parent != none) {
                const auto& parent = m_nodes[n.parent];
                offset = {box.x + n.style.x, box.y + n.style.y};
                box.x = parent.box.x + offset.x;
                box.y = parent.box.y + offset.y;
                inherited = parent.world;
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
            const auto bounds = enclosing(world, size);
            const Rect ink = box.empty() ? Rect{} : intersect(clip, d ? enclosing(world, size, d) : bounds);
            const bool changed = !n.placed || n.box != box || n.world != world;
            if (changed) m_changes.push_back({{i, n.generation}, n.box, box, !n.placed, n.world, world});
            if (changed || n.ink != ink) {
                damage_rect(n.ink);
                damage_rect(ink);
            }
            n.box = box;
            n.ink = ink;
            n.world = world;
            n.angle = angle;
            n.clip = box.empty() ? Rect{} : intersect(bounds, clip);
            n.child_mask = mask;
            if (world.c && world.s && n.first != none) {
                m_masks[n.begin] = {world, size, mask};
                n.child_mask = &m_masks[n.begin];
            }
            n.placed = true;
        }
    }

    void Engine::collect_paint() {
        if (m_damage.empty()) return;
        for (std::size_t pos = 0; pos < m_order.size();) {
            const Index i = m_order[pos];
            const auto& n = m_nodes[i];
            const auto start = m_repaint.size();
            for (Rect region : m_damage) {
                const auto clip = intersect(n.ink, region);
                if (!clip.empty()) {
                    const auto* mask = n.parent == none ? nullptr : m_nodes[n.parent].child_mask;
                    m_repaint.push_back({{i, n.generation}, n.box, clip, n.world, mask, n.style.outset});
                }
            }
            // 子节点不会画到父节点的裁剪区之外。
            pos = start == m_repaint.size() ? n.end : pos + 1;
        }
    }

    bool Engine::update(Size viewport, bool discard_pixels) {
        if (m_updating || !nonnegative(viewport.width) || !nonnegative(viewport.height)) return false;
        m_updating = true;
        struct Guard { bool& active; ~Guard() { active = false; } } guard {m_updating};
        m_changes.clear();
        m_damage.clear();
        m_repaint.clear();
        m_stats = {};
        const bool resized = viewport != m_viewport;
        const bool full = m_structure || resized;
        if (m_structure) rebuild_order();
        m_viewport = viewport;
        if (discard_pixels || resized) damage_rect({0, 0, viewport.width, viewport.height});
        else for (Rect r : m_pending) damage_rect(r);
        if (full) m_nodes[0].local = {0, 0, viewport.width, viewport.height};
        solve_axis(true, full);
        solve_axis(false, full);
        if (full) {
            m_commit.clear();
            commit(0, m_order.size());
        } else {
            // 同一子树内的位移、尺寸和旋转只提交一次。
            std::size_t end = 0;
            while (auto begin = m_commit.pop()) {
                if (*begin < end) continue;
                end = m_nodes[m_order[*begin]].end;
                commit(*begin, end);
            }
        }
        collect_paint();
        m_pending.clear();
        for (const auto& change : m_changes) {
            const auto& b = m_nodes[change.id.index].binding;
            if (b.on_layout) b.on_layout(b.userdata, change);
        }
        return true;
    }

} // namespace aui0::layout

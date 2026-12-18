#include <aui0/layout.h>

#include <algorithm>
#include <cmath>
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
               std::isfinite(s.x) && std::isfinite(s.y);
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
} // namespace

    Engine::Engine(std::pmr::memory_resource* mr)
        : m_nodes(0, mr, mr), m_order(mr), m_offsets(mr), m_changes(mr), m_pending(mr), m_damage(mr), m_repaint(mr) {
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
        m_structure = m_layout = true;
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
        m_structure = m_layout = true;
        return true;
    }

    bool Engine::set_style(NodeId id, Style style) {
        if (m_updating || !valid(id) || !valid_style(style)) return false;
        auto& n = m_nodes[id.index];
        if (n.style == style) return true;
        if (!m_layout) {
            // 偏移不参与自然尺寸和剩余空间分配，只会改变本子树的绝对坐标及裁剪。
            auto translated = n.style;
            translated.x = style.x;
            translated.y = style.y;
            if (translated == style) m_offsets.push_back(n.begin);
            else m_layout = true;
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
        m_layout = true;
        return true;
    }

    std::optional<Rect> Engine::rect(NodeId id) const noexcept {
        if (!valid(id) || !m_nodes[id.index].placed) return std::nullopt;
        return m_nodes[id.index].box;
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
        m_structure = false;
    }

    // 每个轴先逆序汇总自然尺寸，再先序分配。宽度完全确定后才测量换行高度。
    void Engine::solve_axis(bool horizontal) {
        for (auto i : m_order | std::views::reverse) {
            auto& n = m_nodes[i];
            const auto& s = n.style;
            const auto length = horizontal ? s.width : s.height;
            float value = 0;
            if (length.unit == Unit::Pixel) value = length.value;
            else if (length.unit == Unit::Auto) {
                if (auto measure = n.binding.measure) {
                    if (horizontal) {
                        if (n.natural_width < 0) {
                            const float w = measure(n.binding.userdata, std::numeric_limits<float>::infinity()).width;
                            n.natural_width = nonnegative(w) ? w : 0;
                        }
                        value = n.natural_width;
                    } else {
                        const float w = std::max(0.f, n.local.width - 2 * s.padding);
                        if (w != n.measured_width) {
                            const float h = measure(n.binding.userdata, w).height;
                            n.measured_height = nonnegative(h) ? h : 0;
                            n.measured_width = w;
                        }
                        value = n.measured_height;
                    }
                } else {
                    for (Index j = n.first; j != none; j = m_nodes[j].next) {
                        const auto& child = m_nodes[j];
                        const float extent = child.basis + 2 * child.style.margin;
                        if (main_axis(s.mode, horizontal)) value += extent + (j == n.first ? 0 : s.gap);
                        else value = std::max(value, extent);
                    }
                }
                value += 2 * s.padding;
            }
            // 百分比和 Fill 不反向撑开 auto 父节点，避免循环依赖。
            n.basis = limit(value, s, horizontal);
        }
        m_nodes[0].local = {0, 0, m_viewport.width, m_viewport.height};
        for (auto i : m_order) {
            auto& n = m_nodes[i];
            if (n.first != none) distribute(n, horizontal);
        }
    }

    void Engine::distribute(Node& parent, bool horizontal) {
        const auto& p = parent.style;
        const bool main = main_axis(p.mode, horizontal);
        const auto extent = horizontal ? &Rect::width : &Rect::height;
        const auto position = horizontal ? &Rect::x : &Rect::y;
        const float available = std::max(0.f, parent.local.*extent - 2 * p.padding);
        float remaining = available;
        std::size_t count = 0;
        for (Index i = parent.first; i != none; i = m_nodes[i].next) {
            auto& n = m_nodes[i];
            const auto& s = n.style;
            const auto length = horizontal ? s.width : s.height;
            float size = n.basis;
            if (length.unit == Unit::Percent) size = available * (length.value / 100);
            else if (!main && (length.unit == Unit::Fill ||
                               (length.unit == Unit::Auto && p.align == Align::Stretch))) {
                size = available - 2 * s.margin;
            }
            size = limit(size, s, horizontal);
            n.local.*extent = size;
            n.local.*position = p.padding + s.margin;
            if (!main) {
                const float slack = available - size - 2 * s.margin;
                if (p.align == Align::Center) n.local.*position += slack / 2;
                if (p.align == Align::End) n.local.*position += slack;
            } else {
                remaining -= size + 2 * s.margin + (count++ ? p.gap : 0);
                n.weight = length.unit == Unit::Fill && !s.grow ? 1.f : s.grow;
            }
        }
        if (!main) return;

        // 每轮冻结触及 min/max 的项，剩余空间交给仍可伸缩的兄弟。
        double weights = 0;
        for (Index i = parent.first; i != none; i = m_nodes[i].next) {
            auto& n = m_nodes[i];
            if (remaining < 0) n.weight = n.style.shrink * (n.local.*extent);
            weights += n.weight;
        }
        while (remaining != 0 && weights > 0) {
            double next_weights = 0;
            float applied = 0;
            bool frozen = false;
            for (Index i = parent.first; i != none; i = m_nodes[i].next) {
                auto& n = m_nodes[i];
                if (!n.weight) continue;
                auto& size = n.local.*extent;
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
            n.local.*position += cursor;
            cursor += n.local.*extent + 2 * n.style.margin + gap;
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
        for (auto i : std::span(m_order).subspan(begin, end - begin)) {
            auto& n = m_nodes[i];
            Rect box = n.local, clip = box;
            if (n.parent != none) {
                const auto& parent = m_nodes[n.parent];
                box.x += parent.box.x + n.style.x;
                box.y += parent.box.y + n.style.y;
                clip = parent.clip;
            }
            const float d = n.style.outset;
            const Rect ink = box.empty() ? Rect{} : intersect(clip, {box.x - d, box.y - d,
                                                                    box.width + 2 * d, box.height + 2 * d});
            const bool changed = !n.placed || n.box != box;
            if (changed) m_changes.push_back({{i, n.generation}, n.box, box, !n.placed});
            if (changed || n.ink != ink) {
                damage_rect(n.ink);
                damage_rect(ink);
            }
            n.box = box;
            n.ink = ink;
            n.clip = intersect(box, clip);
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
                if (!clip.empty()) m_repaint.push_back({{i, n.generation}, n.box, clip});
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
        const bool resized = viewport != m_viewport;
        if (!m_layout && !resized && !discard_pixels && m_pending.empty() && m_offsets.empty()) return true;
        if (m_structure) rebuild_order();
        m_viewport = viewport;
        if (discard_pixels || resized) damage_rect({0, 0, viewport.width, viewport.height});
        else for (Rect r : m_pending) damage_rect(r);
        if (m_layout || resized) {
            solve_axis(true);
            solve_axis(false);
            commit(0, m_order.size());
        } else if (!m_offsets.empty()) {
            // 先序排序后，后代请求和重复请求都落在已处理的半开区间内。
            std::ranges::sort(m_offsets);
            std::size_t end = 0;
            for (auto begin : m_offsets) {
                if (begin < end) continue;
                end = m_nodes[m_order[begin]].end;
                commit(begin, end);
            }
        }
        collect_paint();
        m_offsets.clear();
        m_pending.clear();
        m_layout = false;
        for (const auto& change : m_changes) {
            const auto& b = m_nodes[change.id.index].binding;
            if (b.on_layout) b.on_layout(b.userdata, change);
        }
        return true;
    }

} // namespace aui0::layout

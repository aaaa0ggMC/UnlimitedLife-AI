#include <aui0/ui/software_renderer.h>
#include <aui0/ui/font.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace aui0::ui {
    namespace {
        using layout::Point;
        using Pixel = std::uint8_t*;

        void store(Pixel dst, Color c) {
            dst[0] = c.r;
            dst[1] = c.g;
            dst[2] = c.b;
            dst[3] = c.a;
        }

        void blend(Pixel dst, Color src, float coverage = 1.f) {
            if (src.empty() || coverage <= 0) return;
            if (src.a == 255 && coverage == 1) return store(dst, src);
            const float a = src.a * coverage;
            const float b = dst[3] * (1.f - a / 255.f);
            const float out = a + b;
            auto channel = [=](float s, float d) { return std::lround((s * a + d * b) / out); };
            dst[0] = channel(src.r, dst[0]);
            dst[1] = channel(src.g, dst[1]);
            dst[2] = channel(src.b, dst[2]);
            dst[3] = std::lround(out);
        }

        bool masked(Point p, const layout::Clip* mask) {
            for (auto* m = mask; m; m = m->parent) {
                const Point q = m->transform.unmap(p);
                if (q.x < 0 || q.y < 0 || q.x >= m->size.width || q.y >= m->size.height) return true;
            }
            return false;
        }

        float sd_round_box(Point q, Point half, float radius) {
            const float x = std::abs(q.x - half.x) - half.x + radius;
            const float y = std::abs(q.y - half.y) - half.y + radius;
            const float dx = std::max(0.f, x), dy = std::max(0.f, y);
            return std::sqrt(dx * dx + dy * dy) + std::min(std::max(x, y), 0.f) - radius;
        }

        struct TextRun {
            struct Row { TextLine line; float x; };
            std::vector<Row> rows;
            float step {};

            void prepare(const Text& t, float width) {
                const float lh = std::isfinite(t.line_height) && t.line_height > 0 ? t.line_height : 1.f;
                const float cell = 8.f * t.scale;
                step = cell * lh;
                if (!(step > 0)) return;
                const float align = t.align == TextAlign::End ? 1.f : t.align == TextAlign::Center ? .5f : 0.f;
                // 切行器为 noexcept，先计数，在回调外完成分配。
                std::size_t count = 0;
                for_each_text_line(t.content, t.scale, t.wrap, width, [&](TextLine) { ++count; });
                rows.reserve(count);
                for_each_text_line(t.content, t.scale, t.wrap, width, [&](TextLine line) {
                    rows.push_back({line, align * (width - line.length * cell)});
                });
            }

            bool contains(const Text& t, float x, float y) const {
                const float index = y / step;
                if (!(index < rows.size())) return false;
                const auto i = static_cast<std::size_t>(index);
                const auto& row = rows[i];
                const float gy = (y - i * step) / t.scale;
                const float col = (x - row.x) / (8.f * t.scale);
                if (!(gy >= 0 && gy < 8 && col >= 0 && col < row.line.length)) return false;
                const auto j = static_cast<std::size_t>(col);
                const int gx = static_cast<int>((col - j) * 8);
                return builtin_glyph_row(t.content[row.line.offset + j], static_cast<int>(gy)) & (0x80 >> gx);
            }
        };

        struct Area { std::uint32_t x0, y0, x1, y1; };

        struct Surface {
            Pixel data;
            std::uint32_t width, height;

            Pixel at(std::uint32_t x, std::uint32_t y) const {
                return data + (std::size_t(y) * width + x) * 4;
            }

            Area area(layout::Rect r) const {
                auto limit = [](float v, std::uint32_t max) {
                    return static_cast<std::uint32_t>(std::clamp<double>(v, 0, max));
                };
                return {limit(std::floor(r.x), width), limit(std::floor(r.y), height),
                        limit(std::ceil(r.x + r.width), width), limit(std::ceil(r.y + r.height), height)};
            }

            void paint(const layout::UIPaintItem& item, const DebugOptions& debug) const {
                auto* n = item.node;
                const float w = item.rect.width, h = item.rect.height, pad = n->style.padding;
                const auto* vis = n->data.get_raw<Visual>();
                const auto* txt = n->data.get_raw<Text>();
                const bool border = vis && vis->border_width > 0 && !vis->border.empty();
                const bool visual = border || (vis && !vis->background.empty());
                const bool content = w > 2 * pad && h > 2 * pad;
                const bool padding = debug.show_padding && pad > 0 && content;
                TextRun run;
                if (content && txt && !txt->content.empty() && !txt->color.empty() &&
                    txt->scale > 0 && std::isfinite(txt->scale)) {
                    run.prepare(*txt, w - 2 * pad);
                }
                if (!visual && run.rows.empty() && !debug.show_borders && !padding) return;

                const Point half{w / 2, h / 2};
                const float radius = visual && vis->radius > 0 ? std::min({vis->radius, half.x, half.y}) : 0;
                const Color outline = n->angle != 0 ? debug.rotated_color :
                                      n->next_layer.empty() ? debug.leaf_color : debug.container_color;
                const float bw = std::max(1.f, debug.border_width);
                const auto [x0, y0, x1, y1] = area(item.clip);
                for (auto y = y0; y < y1; ++y) {
                    for (auto x = x0; x < x1; ++x) {
                        const Point p{x + .5f, y + .5f};
                        if (masked(p, item.mask)) continue;
                        const Point q = item.transform.unmap(p);
                        if (q.x < -1 || q.y < -1 || q.x > w + 1 || q.y > h + 1) continue;
                        auto dst = at(x, y);
                        if (visual) {
                            const float d = sd_round_box(q, half, radius);
                            const float cov = std::clamp(.5f - d, 0.f, 1.f);
                            blend(dst, vis->background, cov);
                            if (border) {
                                const float inner = std::clamp(.5f - (d + vis->border_width), 0.f, 1.f);
                                blend(dst, vis->border, cov - inner);
                            }
                        }
                        const bool inside = q.x >= pad && q.y >= pad && q.x < w - pad && q.y < h - pad;
                        if (inside && !run.rows.empty() && run.contains(*txt, q.x - pad, q.y - pad)) {
                            blend(dst, txt->color);
                        }
                        const float edge = std::min({q.x, q.y, w - q.x, h - q.y});
                        if (debug.show_borders && edge >= 0 && q.x < w && q.y < h && edge <= bw) {
                            blend(dst, outline);
                        }
                        if (padding && inside && edge - pad <= 1.f) blend(dst, debug.padding_color);
                    }
                }
            }
        };
    }

    SoftwareRenderer::SoftwareRenderer(std::pmr::memory_resource* mr)
        : m_pixels(mr ? mr : std::pmr::get_default_resource()) {}

    bool SoftwareRenderer::render(Context& ctx, layout::Size viewport, Color clear_color,
                                  DebugOptions debug, bool force_full) {
        auto extent = [](float v) -> std::uint32_t {
            return v > 0 && std::isfinite(v) && double(v) <= UINT32_MAX ? std::ceil(v) : 0;
        };
        const auto w = extent(viewport.width), h = extent(viewport.height);
        if (!w || !h) {
            if (!ctx.update(viewport, force_full)) return false;
            m_pixels.clear();
            m_width = m_height = 0;
            m_last_damage = m_last_items = 0;
            m_has_frame = false;
            return true;
        }
        if (w > UINT32_MAX / 4 || h > m_pixels.max_size() / 4 / w) return false;
        const bool resize = w != m_width || h != m_height;
        const bool full = !m_has_frame || force_full || resize || clear_color != m_last_clear ||
                          debug != m_last_debug || m_last_debug.show_damage;
        if (!ctx.update(viewport, full)) return false;
        m_has_frame = false;
        if (resize) {
            m_pixels.resize(std::size_t(w) * h * 4);
            m_width = w;
            m_height = h;
        }
        const Surface surface{m_pixels.data(), w, h};
        const auto damage = ctx.layout().damage();
        for (auto rect : damage) {
            const auto [x0, y0, x1, y1] = surface.area(rect);
            for (auto y = y0; y < y1; ++y) {
                for (auto x = x0; x < x1; ++x) store(surface.at(x, y), clear_color);
            }
        }
        for (const auto& item : ctx.layout().repaint()) surface.paint(item, debug);
        if (debug.show_damage) {
            for (auto rect : damage) {
                const auto [x0, y0, x1, y1] = surface.area(rect);
                if (x0 >= x1 || y0 >= y1) continue;
                for (auto x = x0; x < x1; ++x) {
                    blend(surface.at(x, y0), debug.damage_color);
                    if (y1 - y0 > 1) blend(surface.at(x, y1 - 1), debug.damage_color);
                }
                for (auto y = y0 + 1; y < y1 - 1; ++y) {
                    blend(surface.at(x0, y), debug.damage_color);
                    if (x1 - x0 > 1) blend(surface.at(x1 - 1, y), debug.damage_color);
                }
            }
        }
        m_last_clear = clear_color;
        m_last_debug = debug;
        m_last_damage = damage.size();
        m_last_items = ctx.layout().repaint().size();
        m_has_frame = true;
        return true;
    }
} // namespace aui0::ui

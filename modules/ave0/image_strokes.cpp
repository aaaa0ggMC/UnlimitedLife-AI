#include <ave0/image/strokes.h>

#include <alib0/storage/bitset.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <vector>

namespace ave0::strokes {

    namespace {

        [[nodiscard]] inline constexpr u64 pack_xy(i32 x, i32 y) noexcept {
            return alib0::SparseGrid2D<u8, i32>::pack_coord(x, y);
        }

        [[nodiscard]] inline constexpr u8 abs_diff(u8 a, u8 b) noexcept {
            return a >= b ? static_cast<u8>(a - b) : static_cast<u8>(b - a);
        }

        [[nodiscard]] inline constexpr bool color_matches(Color a, Color b, u8 tol) noexcept {
            if (tol == 0) return a == b;
            return abs_diff(a.r, b.r) <= tol &&
                   abs_diff(a.g, b.g) <= tol &&
                   abs_diff(a.b, b.b) <= tol &&
                   abs_diff(a.a, b.a) <= tol;
        }

        [[nodiscard]] inline u8 clamp_u8(int v) noexcept {
            return static_cast<u8>(std::clamp(v, 0, 255));
        }

    } // namespace

    // ==================== Painter 生命周期与 Observer ====================

    Painter::Painter(Canvas& canvas, Brush brush)
        : m_canvas(&canvas)
        , m_brush(brush)
        , m_cache_gen(canvas.generation()) {
        m_canvas->add_observer(this);
    }

    Painter::~Painter() noexcept {
        if (m_canvas) {
            m_canvas->remove_observer(this);
            m_canvas = nullptr;
        }
    }

    void Painter::invalidate_cache() noexcept {
        m_unclosed_cache.clear();
        if (m_canvas) {
            m_cache_gen = m_canvas->generation();
        }
    }

    void Painter::on_canvas_dirty(const CanvasDirtyRect& /*rect*/, u64 generation) noexcept {
        ++m_dirty_events;
        if (!m_unclosed_cache.empty()) {
            m_unclosed_cache.clear();
        }
        m_cache_gen = generation;
    }

    void Painter::on_canvas_clear(u64 generation) noexcept {
        ++m_dirty_events;
        m_unclosed_cache.clear();
        m_cache_gen = generation;
    }

    void Painter::on_canvas_destroyed() noexcept {
        m_canvas = nullptr;
        m_unclosed_cache.clear();
    }

    // ==================== 像素读写与混合 ====================

    Color Painter::read_pixel(i32 x, i32 y) const noexcept {
        if (!m_canvas) return Color::Transparent();
        return Color {
            m_canvas->get_channel(x, y, 0),
            m_canvas->get_channel(x, y, 1),
            m_canvas->get_channel(x, y, 2),
            m_canvas->get_channel(x, y, 3)
        };
    }

    void Painter::blend_pixel(i32 x, i32 y, Color src, BlendMode mode) {
        if (!m_canvas) return;
        if (mode == BlendMode::Replace) {
            (void)m_canvas->set_pixel(x, y, src.r, src.g, src.b, src.a);
            return;
        }
        const Color dst = read_pixel(x, y);
        Color out = dst;
        if (mode == BlendMode::AlphaOver) {
            if (src.a == 0) return;
            if (src.a == 255) {
                out = src;
            } else {
                const int sa = src.a;
                const int inv_sa = 255 - sa;
                const int da = dst.a;
                const int out_a = sa + (da * inv_sa + 127) / 255;
                if (out_a <= 0) {
                    out = Color::Transparent();
                } else {
                    const auto mix_ch = [&](int sc, int dc) -> u8 {
                        const int num = sc * sa * 255 + dc * da * inv_sa;
                        return clamp_u8((num + (out_a * 255) / 2) / (out_a * 255));
                    };
                    out.r = mix_ch(src.r, dst.r);
                    out.g = mix_ch(src.g, dst.g);
                    out.b = mix_ch(src.b, dst.b);
                    out.a = clamp_u8(out_a);
                }
            }
        } else if (mode == BlendMode::Additive) {
            const int sa = src.a;
            out.r = clamp_u8(int(dst.r) + (int(src.r) * sa + 127) / 255);
            out.g = clamp_u8(int(dst.g) + (int(src.g) * sa + 127) / 255);
            out.b = clamp_u8(int(dst.b) + (int(src.b) * sa + 127) / 255);
            out.a = clamp_u8(std::max(int(dst.a), sa));
        } else if (mode == BlendMode::Multiply) {
            out.r = static_cast<u8>((int(dst.r) * int(src.r) + 127) / 255);
            out.g = static_cast<u8>((int(dst.g) * int(src.g) + 127) / 255);
            out.b = static_cast<u8>((int(dst.b) * int(src.b) + 127) / 255);
            out.a = static_cast<u8>((int(dst.a) * int(src.a) + 127) / 255);
        }
        (void)m_canvas->set_pixel(x, y, out.r, out.g, out.b, out.a);
    }

    // ==================== 笔刷与基础几何图元 ====================

    void Painter::stamp(i32 cx, i32 cy) {
        if (!m_canvas) return;
        const u32 r = m_brush.radius;
        if (r == 0) {
            blend_pixel(cx, cy, m_brush.color, m_brush.blend);
            return;
        }
        const i32 ri = static_cast<i32>(r);
        const i64 r2 = static_cast<i64>(r) * static_cast<i64>(r);
        if (m_brush.shape == BrushShape::Square) {
            if (m_brush.blend == BlendMode::Replace) {
                (void)m_canvas->fill_rect(
                    cx - ri, cy - ri, r * 2 + 1, r * 2 + 1,
                    m_brush.color.r, m_brush.color.g, m_brush.color.b, m_brush.color.a
                );
            } else {
                for (i32 dy = -ri; dy <= ri; ++dy) {
                    for (i32 dx = -ri; dx <= ri; ++dx) {
                        blend_pixel(cx + dx, cy + dy, m_brush.color, m_brush.blend);
                    }
                }
            }
            return;
        }

        if (m_brush.shape == BrushShape::SoftCircle) {
            const f32 rf = static_cast<f32>(r);
            const f32 hard = std::clamp(m_brush.hardness, 0.0f, 0.999f);
            const BlendMode mode = (m_brush.blend == BlendMode::Replace) ? BlendMode::AlphaOver : m_brush.blend;
            for (i32 dy = -ri; dy <= ri; ++dy) {
                for (i32 dx = -ri; dx <= ri; ++dx) {
                    const i64 d2 = static_cast<i64>(dx) * dx + static_cast<i64>(dy) * dy;
                    if (d2 > r2) continue;
                    const f32 norm = std::sqrt(static_cast<f32>(d2)) / rf;
                    f32 weight = 1.0f;
                    if (norm > hard) {
                        const f32 t = (norm - hard) / (1.0f - hard);
                        weight = std::max(0.0f, 1.0f - t * t * (3.0f - 2.0f * t));
                    }
                    Color c = m_brush.color;
                    c.a = static_cast<u8>(std::clamp(static_cast<int>(std::lround(c.a * weight)), 0, 255));
                    if (c.a > 0) {
                        blend_pixel(cx + dx, cy + dy, c, mode);
                    }
                }
            }
            return;
        }

        for (i32 dy = -ri; dy <= ri; ++dy) {
            for (i32 dx = -ri; dx <= ri; ++dx) {
                if (m_brush.shape == BrushShape::Circle) {
                    if (static_cast<i64>(dx) * dx + static_cast<i64>(dy) * dy > r2) continue;
                } else { // Diamond
                    if (std::abs(dx) + std::abs(dy) > ri) continue;
                }
                blend_pixel(cx + dx, cy + dy, m_brush.color, m_brush.blend);
            }
        }
    }

    void Painter::line(i32 x0, i32 y0, i32 x1, i32 y1) {
        if (!m_canvas) return;
        i64 x = x0;
        i64 y = y0;
        const i64 dx = std::llabs(static_cast<i64>(x1) - static_cast<i64>(x0));
        const i64 dy = -std::llabs(static_cast<i64>(y1) - static_cast<i64>(y0));
        const i64 sx = x0 < x1 ? 1 : -1;
        const i64 sy = y0 < y1 ? 1 : -1;
        i64 err = dx + dy;

        const f32 spacing = std::max(1.0f, m_brush.spacing);
        f32 accum = spacing; // 确保起点落笔

        while (true) {
            if (accum >= spacing) {
                stamp(static_cast<i32>(x), static_cast<i32>(y));
                accum -= spacing;
            }
            if (x == x1 && y == y1) break;
            const i64 e2 = 2 * err;
            bool moved_x = false;
            bool moved_y = false;
            if (e2 >= dy) {
                err += dy;
                x += sx;
                moved_x = true;
            }
            if (e2 <= dx) {
                err += dx;
                y += sy;
                moved_y = true;
            }
            accum += (moved_x && moved_y) ? 1.41421356f : 1.0f;
        }
    }

    void Painter::polyline(std::span<const ivec2> points, bool closed) {
        if (!m_canvas || points.empty()) return;
        if (points.size() == 1) {
            stamp(points[0].x, points[0].y);
            return;
        }
        for (usize i = 0; i + 1 < points.size(); ++i) {
            line(points[i].x, points[i].y, points[i + 1].x, points[i + 1].y);
        }
        if (closed && points.size() >= 3) {
            line(points.back().x, points.back().y, points.front().x, points.front().y);
        }
    }

    void Painter::rect(i32 x, i32 y, u32 width, u32 height, bool filled) {
        if (!m_canvas || width == 0 || height == 0) return;
        if (filled) {
            if (m_brush.blend == BlendMode::Replace) {
                (void)m_canvas->fill_rect(
                    x, y, width, height,
                    m_brush.color.r, m_brush.color.g, m_brush.color.b, m_brush.color.a
                );
            } else {
                for (u32 dy = 0; dy < height; ++dy) {
                    for (u32 dx = 0; dx < width; ++dx) {
                        blend_pixel(x + static_cast<i32>(dx), y + static_cast<i32>(dy), m_brush.color, m_brush.blend);
                    }
                }
            }
            return;
        }
        const i32 x1 = x + static_cast<i32>(width) - 1;
        const i32 y1 = y + static_cast<i32>(height) - 1;
        line(x, y, x1, y);
        line(x1, y, x1, y1);
        line(x1, y1, x, y1);
        line(x, y1, x, y);
    }

    void Painter::circle(i32 cx, i32 cy, u32 radius, bool filled) {
        if (!m_canvas) return;
        if (radius == 0) {
            stamp(cx, cy);
            return;
        }
        const i32 r = static_cast<i32>(radius);
        if (filled) {
            const i64 r2 = static_cast<i64>(r) * r;
            for (i32 dy = -r; dy <= r; ++dy) {
                const i32 half_w = static_cast<i32>(std::floor(std::sqrt(static_cast<f64>(r2 - static_cast<i64>(dy) * dy))));
                const u32 span_w = static_cast<u32>(half_w * 2 + 1);
                if (m_brush.blend == BlendMode::Replace) {
                    (void)m_canvas->fill_rect(
                        cx - half_w, cy + dy, span_w, 1,
                        m_brush.color.r, m_brush.color.g, m_brush.color.b, m_brush.color.a
                    );
                } else {
                    for (i32 dx = -half_w; dx <= half_w; ++dx) {
                        blend_pixel(cx + dx, cy + dy, m_brush.color, m_brush.blend);
                    }
                }
            }
            return;
        }

        // 中点画圆（8 对称）
        i32 x = r;
        i32 y = 0;
        i32 err = 1 - r;
        while (x >= y) {
            stamp(cx + x, cy + y);
            stamp(cx + y, cy + x);
            stamp(cx - y, cy + x);
            stamp(cx - x, cy + y);
            stamp(cx - x, cy - y);
            stamp(cx - y, cy - x);
            stamp(cx + y, cy - x);
            stamp(cx + x, cy - y);
            ++y;
            if (err < 0) {
                err += 2 * y + 1;
            } else {
                --x;
                err += 2 * (y - x) + 1;
            }
        }
    }

    void Painter::ellipse(i32 cx, i32 cy, u32 rx, u32 ry, bool filled) {
        if (!m_canvas) return;
        if (rx == 0 && ry == 0) {
            stamp(cx, cy);
            return;
        }
        if (rx == 0) {
            line(cx, cy - static_cast<i32>(ry), cx, cy + static_cast<i32>(ry));
            return;
        }
        if (ry == 0) {
            line(cx - static_cast<i32>(rx), cy, cx + static_cast<i32>(rx), cy);
            return;
        }
        if (filled) {
            const f64 rx_f = static_cast<f64>(rx);
            const f64 ry_f = static_cast<f64>(ry);
            const i32 ryi = static_cast<i32>(ry);
            for (i32 dy = -ryi; dy <= ryi; ++dy) {
                const f64 ratio = static_cast<f64>(dy) / ry_f;
                const f64 rem = std::max(0.0, 1.0 - ratio * ratio);
                const i32 half_w = static_cast<i32>(std::floor(rx_f * std::sqrt(rem)));
                const u32 span_w = static_cast<u32>(half_w * 2 + 1);
                if (m_brush.blend == BlendMode::Replace) {
                    (void)m_canvas->fill_rect(
                        cx - half_w, cy + dy, span_w, 1,
                        m_brush.color.r, m_brush.color.g, m_brush.color.b, m_brush.color.a
                    );
                } else {
                    for (i32 dx = -half_w; dx <= half_w; ++dx) {
                        blend_pixel(cx + dx, cy + dy, m_brush.color, m_brush.blend);
                    }
                }
            }
            return;
        }

        // 中点椭圆（4 对称）
        const i64 rx2 = static_cast<i64>(rx) * rx;
        const i64 ry2 = static_cast<i64>(ry) * ry;
        const i64 two_rx2 = 2 * rx2;
        const i64 two_ry2 = 2 * ry2;
        i64 x = 0;
        i64 y = static_cast<i64>(ry);
        i64 px = 0;
        i64 py = two_rx2 * y;

        auto plot4 = [&](i64 dx, i64 dy) {
            stamp(cx + static_cast<i32>(dx), cy + static_cast<i32>(dy));
            stamp(cx - static_cast<i32>(dx), cy + static_cast<i32>(dy));
            stamp(cx + static_cast<i32>(dx), cy - static_cast<i32>(dy));
            stamp(cx - static_cast<i32>(dx), cy - static_cast<i32>(dy));
        };

        // Region 1
        i64 p1 = static_cast<i64>(std::llround(ry2 - rx2 * ry + 0.25 * rx2));
        while (px < py) {
            plot4(x, y);
            ++x;
            px += two_ry2;
            if (p1 < 0) {
                p1 += ry2 + px;
            } else {
                --y;
                py -= two_rx2;
                p1 += ry2 + px - py;
            }
        }
        // Region 2
        i64 p2 = static_cast<i64>(std::llround(
            ry2 * (x + 0.5) * (x + 0.5) + rx2 * (y - 1) * (y - 1) - rx2 * ry2
        ));
        while (y >= 0) {
            plot4(x, y);
            --y;
            py -= two_rx2;
            if (p2 > 0) {
                p2 += rx2 - py;
            } else {
                ++x;
                px += two_ry2;
                p2 += rx2 - py + px;
            }
        }
    }

    void Painter::quadratic_bezier(ivec2 p0, ivec2 p1, ivec2 p2, u32 segments) {
        if (!m_canvas) return;
        if (segments == 0) {
            const f64 len = std::hypot(f64(p1.x - p0.x), f64(p1.y - p0.y)) +
                            std::hypot(f64(p2.x - p1.x), f64(p2.y - p1.y));
            segments = static_cast<u32>(std::clamp(len / 2.0, 8.0, 2048.0));
        }
        ivec2 prev = p0;
        for (u32 i = 1; i <= segments; ++i) {
            const f64 t = static_cast<f64>(i) / static_cast<f64>(segments);
            const f64 u = 1.0 - t;
            const i32 x = static_cast<i32>(std::llround(u * u * p0.x + 2.0 * u * t * p1.x + t * t * p2.x));
            const i32 y = static_cast<i32>(std::llround(u * u * p0.y + 2.0 * u * t * p1.y + t * t * p2.y));
            const ivec2 cur { x, y };
            line(prev.x, prev.y, cur.x, cur.y);
            prev = cur;
        }
    }

    void Painter::cubic_bezier(ivec2 p0, ivec2 p1, ivec2 p2, ivec2 p3, u32 segments) {
        if (!m_canvas) return;
        if (segments == 0) {
            const f64 len = std::hypot(f64(p1.x - p0.x), f64(p1.y - p0.y)) +
                            std::hypot(f64(p2.x - p1.x), f64(p2.y - p1.y)) +
                            std::hypot(f64(p3.x - p2.x), f64(p3.y - p2.y));
            segments = static_cast<u32>(std::clamp(len / 2.0, 12.0, 4096.0));
        }
        ivec2 prev = p0;
        for (u32 i = 1; i <= segments; ++i) {
            const f64 t = static_cast<f64>(i) / static_cast<f64>(segments);
            const f64 u = 1.0 - t;
            const f64 u2 = u * u, t2 = t * t;
            const i32 x = static_cast<i32>(std::llround(
                u2 * u * p0.x + 3.0 * u2 * t * p1.x + 3.0 * u * t2 * p2.x + t2 * t * p3.x
            ));
            const i32 y = static_cast<i32>(std::llround(
                u2 * u * p0.y + 3.0 * u2 * t * p1.y + 3.0 * u * t2 * p2.y + t2 * t * p3.y
            ));
            const ivec2 cur { x, y };
            line(prev.x, prev.y, cur.x, cur.y);
            prev = cur;
        }
    }

    void Painter::polygon(std::span<const ivec2> vertices, bool filled) {
        if (!m_canvas || vertices.empty()) return;
        if (!filled || vertices.size() < 3) {
            polyline(vertices, true);
            return;
        }

        i32 min_y = vertices[0].y;
        i32 max_y = vertices[0].y;
        for (const auto& v : vertices) {
            if (v.y < min_y) min_y = v.y;
            if (v.y > max_y) max_y = v.y;
        }

        std::vector<i32> nodes;
        nodes.reserve(vertices.size());
        for (i32 y = min_y; y <= max_y; ++y) {
            nodes.clear();
            const usize n = vertices.size();
            for (usize i = 0, j = n - 1; i < n; j = i++) {
                const ivec2 vi = vertices[i];
                const ivec2 vj = vertices[j];
                if ((vi.y < y && vj.y >= y) || (vj.y < y && vi.y >= y)) {
                    const f64 x = static_cast<f64>(vi.x) +
                        (static_cast<f64>(y - vi.y) / static_cast<f64>(vj.y - vi.y)) *
                        static_cast<f64>(vj.x - vi.x);
                    nodes.push_back(static_cast<i32>(std::llround(x)));
                }
            }
            std::sort(nodes.begin(), nodes.end());
            for (usize i = 0; i + 1 < nodes.size(); i += 2) {
                const i32 x0 = nodes[i];
                const i32 x1 = nodes[i + 1];
                if (x0 > x1) continue;
                const u32 span_w = static_cast<u32>(static_cast<i64>(x1) - static_cast<i64>(x0) + 1);
                if (m_brush.blend == BlendMode::Replace) {
                    (void)m_canvas->fill_rect(
                        x0, y, span_w, 1,
                        m_brush.color.r, m_brush.color.g, m_brush.color.b, m_brush.color.a
                    );
                } else {
                    for (i32 x = x0; x <= x1; ++x) {
                        blend_pixel(x, y, m_brush.color, m_brush.blend);
                    }
                }
            }
        }
    }

    // ==================== 图像贴图与 UV 映射光栅化 ====================

    namespace {

        [[nodiscard]] inline f32 wrap_coord(f32 t, WrapMode mode) noexcept {
            if (mode == WrapMode::Clamp) {
                return std::clamp(t, 0.0f, 1.0f);
            }
            if (mode == WrapMode::Repeat) {
                f32 r = t - std::floor(t);
                return r >= 1.0f ? 0.0f : r;
            }
            // Mirror
            f32 p = t - 2.0f * std::floor(t * 0.5f);
            return p <= 1.0f ? p : (2.0f - p);
        }

        [[nodiscard]] inline u32 wrap_index(i32 idx, u32 dim, WrapMode mode) noexcept {
            const i32 d = static_cast<i32>(dim);
            if (mode == WrapMode::Clamp) {
                return static_cast<u32>(std::clamp(idx, 0, d - 1));
            }
            if (mode == WrapMode::Repeat) {
                i32 r = idx % d;
                if (r < 0) r += d;
                return static_cast<u32>(r);
            }
            // Mirror
            const i32 period = d * 2;
            i32 r = idx % period;
            if (r < 0) r += period;
            return static_cast<u32>(r < d ? r : (period - 1 - r));
        }

        [[nodiscard]] inline Color fetch_texel(const Pixels& tex, u32 x, u32 y) noexcept {
            const u32 ch = tex.channels();
            const u8* p = tex.data() + (static_cast<usize>(y) * tex.width() + x) * ch;
            return Color {
                ch >= 1 ? p[0] : u8{0},
                ch >= 2 ? p[1] : u8{0},
                ch >= 3 ? p[2] : u8{0},
                ch >= 4 ? p[3] : u8{255}
            };
        }

        [[nodiscard]] inline Color apply_tint(Color c, Color tint) noexcept {
            if (tint == Color::White()) return c;
            return Color {
                static_cast<u8>((int(c.r) * int(tint.r) + 127) / 255),
                static_cast<u8>((int(c.g) * int(tint.g) + 127) / 255),
                static_cast<u8>((int(c.b) * int(tint.b) + 127) / 255),
                static_cast<u8>((int(c.a) * int(tint.a) + 127) / 255)
            };
        }

    } // namespace

    Color Painter::sample_pixels(
        const Pixels& tex,
        f32 u,
        f32 v,
        const SampleOptions& opts
    ) noexcept {
        if (tex.empty()) return Color::Transparent();
        const u32 w = tex.width();
        const u32 h = tex.height();
        const f32 wu = wrap_coord(u, opts.wrap_u);
        const f32 wv = wrap_coord(v, opts.wrap_v);

        if (opts.filter == FilterMode::Nearest) {
            const u32 x = std::min(w - 1, static_cast<u32>(std::floor(wu * static_cast<f32>(w))));
            const u32 y = std::min(h - 1, static_cast<u32>(std::floor(wv * static_cast<f32>(h))));
            return apply_tint(fetch_texel(tex, x, y), opts.tint);
        }

        // Bilinear（以像素中心 0.5 对齐）
        const f32 fx = wu * static_cast<f32>(w) - 0.5f;
        const f32 fy = wv * static_cast<f32>(h) - 0.5f;
        const i32 x0 = static_cast<i32>(std::floor(fx));
        const i32 y0 = static_cast<i32>(std::floor(fy));
        const f32 tx = fx - static_cast<f32>(x0);
        const f32 ty = fy - static_cast<f32>(y0);

        const u32 ix0 = wrap_index(x0, w, opts.wrap_u);
        const u32 ix1 = wrap_index(x0 + 1, w, opts.wrap_u);
        const u32 iy0 = wrap_index(y0, h, opts.wrap_v);
        const u32 iy1 = wrap_index(y0 + 1, h, opts.wrap_v);

        const Color c00 = fetch_texel(tex, ix0, iy0);
        const Color c10 = fetch_texel(tex, ix1, iy0);
        const Color c01 = fetch_texel(tex, ix0, iy1);
        const Color c11 = fetch_texel(tex, ix1, iy1);

        const f32 w00 = (1.0f - tx) * (1.0f - ty);
        const f32 w10 = tx * (1.0f - ty);
        const f32 w01 = (1.0f - tx) * ty;
        const f32 w11 = tx * ty;

        auto bilerp = [&](u8 a, u8 b, u8 c, u8 d) -> u8 {
            return clamp_u8(static_cast<int>(std::lround(a * w00 + b * w10 + c * w01 + d * w11)));
        };

        const Color sampled {
            bilerp(c00.r, c10.r, c01.r, c11.r),
            bilerp(c00.g, c10.g, c01.g, c11.g),
            bilerp(c00.b, c10.b, c01.b, c11.b),
            bilerp(c00.a, c10.a, c01.a, c11.a)
        };
        return apply_tint(sampled, opts.tint);
    }

    void Painter::blit(
        i32 dst_x,
        i32 dst_y,
        const Pixels& src,
        BlendMode blend,
        Color tint
    ) {
        if (!m_canvas || src.empty()) return;
        if (blend == BlendMode::Replace && tint == Color::White()) {
            (void)m_canvas->blit(dst_x, dst_y, src, false);
            return;
        }
        const u32 w = src.width();
        const u32 h = src.height();
        for (u32 y = 0; y < h; ++y) {
            for (u32 x = 0; x < w; ++x) {
                const Color c = apply_tint(fetch_texel(src, x, y), tint);
                blend_pixel(dst_x + static_cast<i32>(x), dst_y + static_cast<i32>(y), c, blend);
            }
        }
    }

    void Painter::blit_rect(
        i32 dst_x,
        i32 dst_y,
        u32 dst_w,
        u32 dst_h,
        const Pixels& tex,
        vec2 uv_min,
        vec2 uv_max,
        const SampleOptions& opts
    ) {
        if (!m_canvas || tex.empty() || dst_w == 0 || dst_h == 0) return;
        const f32 inv_w = 1.0f / static_cast<f32>(dst_w);
        const f32 inv_h = 1.0f / static_cast<f32>(dst_h);
        const f32 du = uv_max.x - uv_min.x;
        const f32 dv = uv_max.y - uv_min.y;

        for (u32 y = 0; y < dst_h; ++y) {
            const f32 v = uv_min.y + (static_cast<f32>(y) + 0.5f) * inv_h * dv;
            const i32 gy = dst_y + static_cast<i32>(y);
            for (u32 x = 0; x < dst_w; ++x) {
                const f32 u = uv_min.x + (static_cast<f32>(x) + 0.5f) * inv_w * du;
                const Color sampled = sample_pixels(tex, u, v, opts);
                blend_pixel(dst_x + static_cast<i32>(x), gy, sampled, opts.blend);
            }
        }
    }

    void Painter::textured_triangle(
        UvVertex v0,
        UvVertex v1,
        UvVertex v2,
        const Pixels& tex,
        const SampleOptions& opts
    ) {
        if (!m_canvas || tex.empty()) return;

        auto edge = [](vec2 a, vec2 b, vec2 p) noexcept -> f32 {
            return (p.x - a.x) * (b.y - a.y) - (p.y - a.y) * (b.x - a.x);
        };

        f32 area = edge(v0.pos, v1.pos, v2.pos);
        if (std::fabs(area) < 1e-6f) return;
        if (area < 0.0f) {
            std::swap(v1, v2);
            area = -area;
        }
        const f32 inv_area = 1.0f / area;

        const i32 min_x = static_cast<i32>(std::floor(std::min({ v0.pos.x, v1.pos.x, v2.pos.x })));
        const i32 max_x = static_cast<i32>(std::ceil(std::max({ v0.pos.x, v1.pos.x, v2.pos.x })));
        const i32 min_y = static_cast<i32>(std::floor(std::min({ v0.pos.y, v1.pos.y, v2.pos.y })));
        const i32 max_y = static_cast<i32>(std::ceil(std::max({ v0.pos.y, v1.pos.y, v2.pos.y })));

        for (i32 y = min_y; y <= max_y; ++y) {
            const f32 py = static_cast<f32>(y) + 0.5f;
            for (i32 x = min_x; x <= max_x; ++x) {
                const vec2 p { static_cast<f32>(x) + 0.5f, py };
                const f32 w0 = edge(v1.pos, v2.pos, p);
                const f32 w1 = edge(v2.pos, v0.pos, p);
                const f32 w2 = edge(v0.pos, v1.pos, p);
                if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) {
                    const f32 b0 = w0 * inv_area;
                    const f32 b1 = w1 * inv_area;
                    const f32 b2 = w2 * inv_area;
                    const f32 u = b0 * v0.uv.x + b1 * v1.uv.x + b2 * v2.uv.x;
                    const f32 v = b0 * v0.uv.y + b1 * v1.uv.y + b2 * v2.uv.y;
                    const Color sampled = sample_pixels(tex, u, v, opts);
                    blend_pixel(x, y, sampled, opts.blend);
                }
            }
        }
    }

    void Painter::textured_quad(
        UvVertex v0,
        UvVertex v1,
        UvVertex v2,
        UvVertex v3,
        const Pixels& tex,
        const SampleOptions& opts
    ) {
        if (!m_canvas || tex.empty()) return;
        textured_triangle(v0, v1, v2, tex, opts);
        textured_triangle(v0, v2, v3, tex, opts);
    }

    // ==================== 闭区域扫描线填充（非递归显式栈 + Observer 缓存） ====================

    FillResult Painter::flood_fill(
        i32 seed_x,
        i32 seed_y,
        Color fill_color,
        const FillOptions& opts
    ) {
        FillResult res {};
        if (!m_canvas) {
            res.status = FillStatus::Detached;
            return res;
        }

        // 若 Canvas 代数变化（防止极端情况下绕过通知），同步清缓存
        const u64 cur_gen = m_canvas->generation();
        if (m_cache_gen != cur_gen) {
            m_unclosed_cache.clear();
            m_cache_gen = cur_gen;
        }

        const bool has_boundary = opts.boundary_color.has_value();
        const Color target_color = read_pixel(seed_x, seed_y);
        if (has_boundary) {
            if (color_matches(target_color, *opts.boundary_color, opts.tolerance)) {
                res.status = FillStatus::SameColor;
                return res;
            }
        } else if (opts.blend == BlendMode::Replace && target_color == fill_color) {
            res.status = FillStatus::SameColor;
            return res;
        }

        const bool has_clip = opts.clip_bounds.has_value();
        CanvasBounds env = has_clip ? *opts.clip_bounds : m_canvas->bounds();

        // 若画布默认空白背景色满足可填充条件，逃出 bounds 即说明连通到了无限外部
        const auto fc_arr = m_canvas->fill_color();
        const Color canvas_bg { fc_arr[0], fc_arr[1], fc_arr[2], fc_arr[3] };
        const bool target_matches_bg = has_boundary
            ? !color_matches(canvas_bg, *opts.boundary_color, opts.tolerance)
            : color_matches(target_color, canvas_bg, opts.tolerance);

        // O(1) 快速拒绝：无裁剪围栏 + 要求封闭 + 起点落在有效绘制包围盒之外且背景可填充
        const u64 seed_key = pack_xy(seed_x, seed_y);
        if (!has_clip && opts.require_closed && target_matches_bg) {
            if (!has_boundary && m_unclosed_cache.contains(seed_key)) {
                res.status = FillStatus::Unclosed;
                res.cache_hit = true;
                return res;
            }
            if (!env.valid ||
                seed_x < env.min_x || seed_x > env.max_x ||
                seed_y < env.min_y || seed_y > env.max_y) {
                if (!has_boundary) {
                    m_unclosed_cache.try_emplace(seed_key, u8{1});
                }
                res.status = FillStatus::Unclosed;
                return res;
            }
        }

        if (!env.valid ||
            seed_x < env.min_x || seed_x > env.max_x ||
            seed_y < env.min_y || seed_y > env.max_y) {
            res.status = FillStatus::Unclosed;
            return res;
        }

        const u64 env_w = env.width();
        const u64 env_h = env.height();
        constexpr u64 kDenseBitsetLimit = 16ULL * 1024ULL * 1024ULL; // <= 16M 像素用 2 MiB 紧凑 BitSet，否则退回 HashMap
        const bool use_dense = (env_w <= kDenseBitsetLimit / std::max<u64>(env_h, 1ULL));

        alib0::BitSet visited_bits(use_dense ? static_cast<usize>(env_w * env_h) : 0);
        alib0::HashMap<u64, u8, alib0::FlatHash<u64>, std::equal_to<u64>, std::pmr::vector> visited_sparse;

        const auto is_visited = [&](i32 x, i32 y) -> bool {
            if (use_dense) {
                const usize bit = static_cast<usize>(static_cast<u64>(y - env.min_y) * env_w + static_cast<u64>(x - env.min_x));
                return visited_bits.test(bit);
            }
            return visited_sparse.contains(pack_xy(x, y));
        };

        const auto mark_visited = [&](i32 x, i32 y) {
            if (use_dense) {
                const usize bit = static_cast<usize>(static_cast<u64>(y - env.min_y) * env_w + static_cast<u64>(x - env.min_x));
                visited_bits.set(bit);
            } else {
                visited_sparse.try_emplace(pack_xy(x, y), u8{1});
            }
        };

        const auto matches = [&](i32 x, i32 y) -> bool {
            const Color px = read_pixel(x, y);
            if (has_boundary) {
                return !color_matches(px, *opts.boundary_color, opts.tolerance);
            }
            return color_matches(px, target_color, opts.tolerance);
        };

        struct Span {
            i32 y;
            i32 lx;
            i32 rx;
        };
        struct Seed {
            i32 x;
            i32 y;
        };

        std::vector<Span> staged_spans;
        std::vector<Seed> stack;
        staged_spans.reserve(256);
        stack.reserve(256);
        stack.push_back(Seed { seed_x, seed_y });

        u64 total_pixels = 0;
        bool escaped = false;
        bool limit_exceeded = false;
        CanvasBounds filled_bounds {};

        while (!stack.empty()) {
            const Seed s = stack.back();
            stack.pop_back();

            if (s.x < env.min_x || s.x > env.max_x || s.y < env.min_y || s.y > env.max_y) {
                if (!has_clip && opts.require_closed && target_matches_bg) {
                    escaped = true;
                    break;
                }
                continue;
            }
            if (is_visited(s.x, s.y) || !matches(s.x, s.y)) {
                continue;
            }

            // 向左扩展扫描线
            i32 lx = s.x;
            while (lx > env.min_x && !is_visited(lx - 1, s.y) && matches(lx - 1, s.y)) {
                --lx;
            }
            // 向右扩展扫描线
            i32 rx = s.x;
            while (rx < env.max_x && !is_visited(rx + 1, s.y) && matches(rx + 1, s.y)) {
                ++rx;
            }

            // 闭包逃逸检测：若无硬裁剪围栏且目标色匹配画布背景，触及包围盒外缘即已连通至无限外部
            if (!has_clip && opts.require_closed && target_matches_bg) {
                if (lx == env.min_x || rx == env.max_x || s.y == env.min_y || s.y == env.max_y) {
                    escaped = true;
                    break;
                }
            }

            const u64 span_len = static_cast<u64>(static_cast<i64>(rx) - static_cast<i64>(lx) + 1);
            if (total_pixels + span_len > opts.max_pixels) {
                limit_exceeded = true;
                break;
            }

            for (i32 x = lx; x <= rx; ++x) {
                mark_visited(x, s.y);
            }
            staged_spans.push_back(Span { s.y, lx, rx });
            total_pixels += span_len;

            if (!filled_bounds.valid) {
                filled_bounds = CanvasBounds { lx, rx, s.y, s.y, true };
            } else {
                if (lx < filled_bounds.min_x) filled_bounds.min_x = lx;
                if (rx > filled_bounds.max_x) filled_bounds.max_x = rx;
                if (s.y < filled_bounds.min_y) filled_bounds.min_y = s.y;
                if (s.y > filled_bounds.max_y) filled_bounds.max_y = s.y;
            }

            // 将上下相邻行的未访问匹配段压入显式栈
            auto push_neighbor_row = [&](i32 ny) {
                if (ny < env.min_y || ny > env.max_y) return;
                bool in_span = false;
                for (i32 x = lx; x <= rx; ++x) {
                    const bool ok = !is_visited(x, ny) && matches(x, ny);
                    if (ok && !in_span) {
                        stack.push_back(Seed { x, ny });
                        in_span = true;
                    } else if (!ok) {
                        in_span = false;
                    }
                }
            };
            push_neighbor_row(s.y - 1);
            push_neighbor_row(s.y + 1);
        }

        if (escaped) {
            // 零污染中止，并把起点与少量采样点写入 Observer 缓存，后续同区域重复调用 O(1) 返回
            if (!has_boundary) {
                m_unclosed_cache.try_emplace(seed_key, u8{1});
                const usize sample_step = std::max<usize>(1, staged_spans.size() / 64);
                for (usize i = 0; i < staged_spans.size(); i += sample_step) {
                    const auto& sp = staged_spans[i];
                    m_unclosed_cache.try_emplace(pack_xy(sp.lx, sp.y), u8{1});
                }
            }
            res.status = FillStatus::Unclosed;
            return res;
        }

        if (limit_exceeded) {
            res.status = FillStatus::LimitExceeded;
            return res;
        }

        // 确认封闭：一次性提交全部扫描线到 Canvas
        for (const auto& sp : staged_spans) {
            const u32 span_w = static_cast<u32>(static_cast<i64>(sp.rx) - static_cast<i64>(sp.lx) + 1);
            if (opts.blend == BlendMode::Replace) {
                (void)m_canvas->fill_rect(
                    sp.lx, sp.y, span_w, 1,
                    fill_color.r, fill_color.g, fill_color.b, fill_color.a
                );
            } else {
                for (i32 x = sp.lx; x <= sp.rx; ++x) {
                    blend_pixel(x, sp.y, fill_color, opts.blend);
                }
            }
        }

        res.status = FillStatus::Filled;
        res.pixels_filled = total_pixels;
        res.filled_bounds = filled_bounds;
        return res;
    }

} // namespace ave0::strokes

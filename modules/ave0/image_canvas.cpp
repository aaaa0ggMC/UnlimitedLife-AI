#include <ave0/image/canvas.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>

namespace ave0 {

    namespace {

        [[nodiscard]] inline constexpr i32 clamp_i64_to_i32(i64 v) noexcept {
            if (v < std::numeric_limits<i32>::min()) return std::numeric_limits<i32>::min();
            if (v > std::numeric_limits<i32>::max()) return std::numeric_limits<i32>::max();
            return static_cast<i32>(v);
        }

        [[nodiscard]] inline constexpr i64 floor_div64(i64 a, i64 b) noexcept {
            i64 q = a / b;
            i64 r = a % b;
            if (r != 0 && ((r < 0) != (b < 0))) --q;
            return q;
        }

    } // namespace

    // ==================== Chunk ====================

    Canvas::Chunk::Chunk(u32 chunk_size, u32 channels, std::array<u8, 4> fill_color)
        : pixels(Pixels::create(chunk_size, chunk_size, channels))
        , occupied((static_cast<usize>(chunk_size) * chunk_size + 63u) / 64u, 0ULL)
        , occupied_count(0) {
        const bool all_zero = (fill_color[0] == 0) &&
                              (channels < 2 || fill_color[1] == 0) &&
                              (channels < 3 || fill_color[2] == 0) &&
                              (channels < 4 || fill_color[3] == 0);
        if (!all_zero) {
            pixels.fill(fill_color[0], fill_color[1], fill_color[2], fill_color[3]);
        }
    }

    // ==================== Proxies ====================

    Canvas::ChannelProxy& Canvas::ChannelProxy::operator=(u8 v) {
        if (owner) {
            (void)owner->set_channel(x, y, channel, v);
        }
        return *this;
    }

    Canvas::ChannelProxy::operator u8() const noexcept {
        return owner ? owner->get_channel(x, y, channel) : 0;
    }

    Canvas::ConstChannelProxy::operator u8() const noexcept {
        return owner ? owner->get_channel(x, y, channel) : 0;
    }

    void Canvas::PixelProxy::set(u8 rv, u8 gv, u8 bv, u8 av) {
        if (r.owner) {
            (void)r.owner->set_pixel(r.x, r.y, rv, gv, bv, av);
        }
    }

    void Canvas::PixelProxy::erase() noexcept {
        if (r.owner) {
            r.owner->erase_pixel(r.x, r.y);
        }
    }

    bool Canvas::PixelProxy::has_pixel() const noexcept {
        return r.owner ? r.owner->has_pixel(r.x, r.y) : false;
    }

    bool Canvas::ConstPixelProxy::has_pixel() const noexcept {
        return r.owner ? r.owner->has_pixel(r.x, r.y) : false;
    }

    // ==================== Canvas ====================

    Canvas::Canvas(CanvasConfig cfg)
        : m_cfg(cfg) {
        if (m_cfg.chunk_size == 0) m_cfg.chunk_size = 256;
        if (m_cfg.channels == 0) m_cfg.channels = 4;
        if (m_cfg.channels > 4) m_cfg.channels = 4;
    }

    Canvas::~Canvas() noexcept {
        // 拷贝列表后通知，允许观察者在回调中安全注销自己
        auto obs = std::move(m_observers);
        m_observers.clear();
        for (CanvasObserver* o : obs) {
            if (o) o->on_canvas_destroyed();
        }
    }

    void Canvas::add_observer(CanvasObserver* observer) {
        if (!observer) return;
        if (std::find(m_observers.begin(), m_observers.end(), observer) == m_observers.end()) {
            m_observers.push_back(observer);
        }
    }

    void Canvas::remove_observer(CanvasObserver* observer) noexcept {
        if (!observer) return;
        auto it = std::find(m_observers.begin(), m_observers.end(), observer);
        if (it != m_observers.end()) {
            m_observers.erase(it);
        }
    }

    void Canvas::notify_dirty(i32 min_x, i32 max_x, i32 min_y, i32 max_y) noexcept {
        ++m_generation;
        if (m_observers.empty()) return;
        const CanvasDirtyRect rect { min_x, max_x, min_y, max_y };
        for (CanvasObserver* o : m_observers) {
            if (o) o->on_canvas_dirty(rect, m_generation);
        }
    }

    void Canvas::notify_clear() noexcept {
        ++m_generation;
        if (m_observers.empty()) return;
        for (CanvasObserver* o : m_observers) {
            if (o) o->on_canvas_clear(m_generation);
        }
    }

    Canvas::Chunk* Canvas::get_or_create_chunk(i32 cx, i32 cy) {
        if (Chunk* existing = m_chunks.find(cx, cy)) {
            return existing;
        }
        if (m_chunks.size() >= m_cfg.max_chunks) {
            return nullptr;
        }
        auto [ptr, _] = m_chunks.try_emplace(cx, cy, m_cfg.chunk_size, m_cfg.channels, m_cfg.fill_color);
        return ptr;
    }

    const Canvas::Chunk* Canvas::find_chunk(i32 cx, i32 cy) const noexcept {
        return m_chunks.find(cx, cy);
    }

    void Canvas::mark_pixel_bounds(i32 x, i32 y) noexcept {
        if (m_bounds_dirty) return;
        if (!m_bounds.valid) {
            m_bounds = CanvasBounds { x, x, y, y, true };
        } else {
            if (x < m_bounds.min_x) m_bounds.min_x = x;
            if (x > m_bounds.max_x) m_bounds.max_x = x;
            if (y < m_bounds.min_y) m_bounds.min_y = y;
            if (y > m_bounds.max_y) m_bounds.max_y = y;
        }
    }

    void Canvas::recompute_bounds() const noexcept {
        CanvasBounds b {};
        const i64 cs = static_cast<i64>(m_cfg.chunk_size);
        m_chunks.for_each([&](const auto& entry) {
            const Chunk& chunk = entry.value;
            if (chunk.occupied_count == 0) return;
            const i64 base_x = static_cast<i64>(entry.x()) * cs;
            const i64 base_y = static_cast<i64>(entry.y()) * cs;
            for (usize w = 0; w < chunk.occupied.size(); ++w) {
                u64 word = chunk.occupied[w];
                const u32 bit_base = static_cast<u32>(w << 6);
                while (word != 0) {
                    const u32 bit = static_cast<u32>(std::countr_zero(word));
                    const u32 idx = bit_base + bit;
                    const u32 lx = idx % m_cfg.chunk_size;
                    const u32 ly = idx / m_cfg.chunk_size;
                    const i32 gx = clamp_i64_to_i32(base_x + static_cast<i64>(lx));
                    const i32 gy = clamp_i64_to_i32(base_y + static_cast<i64>(ly));
                    if (!b.valid) {
                        b = CanvasBounds { gx, gx, gy, gy, true };
                    } else {
                        if (gx < b.min_x) b.min_x = gx;
                        if (gx > b.max_x) b.max_x = gx;
                        if (gy < b.min_y) b.min_y = gy;
                        if (gy > b.max_y) b.max_y = gy;
                    }
                    word &= (word - 1);
                }
            }
        });
        m_bounds = b;
        m_bounds_dirty = false;
    }

    u8 Canvas::get_channel(i32 x, i32 y, u32 ch) const noexcept {
        if (ch >= 4) return 0;
        if (ch >= m_cfg.channels) {
            return ch == 3 ? 255 : 0;
        }
        const i32 cs = static_cast<i32>(m_cfg.chunk_size);
        const Chunk* chunk = find_chunk(floor_div(x, cs), floor_div(y, cs));
        if (!chunk) {
            return m_cfg.fill_color[ch];
        }
        const u32 lx = floor_mod(x, cs);
        const u32 ly = floor_mod(y, cs);
        const u32 idx = ly * m_cfg.chunk_size + lx;
        if (!chunk->is_occupied(idx)) {
            return m_cfg.fill_color[ch];
        }
        return chunk->pixels.data()[static_cast<usize>(idx) * m_cfg.channels + ch];
    }

    bool Canvas::set_channel(i32 x, i32 y, u32 ch, u8 value) {
        if (ch >= m_cfg.channels) {
            return true; // 超出通道数安全忽略（对齐 Pixels::ChannelRef）
        }
        const i32 cs = static_cast<i32>(m_cfg.chunk_size);
        Chunk* chunk = get_or_create_chunk(floor_div(x, cs), floor_div(y, cs));
        if (!chunk) {
            return false;
        }
        const u32 lx = floor_mod(x, cs);
        const u32 ly = floor_mod(y, cs);
        const u32 idx = ly * m_cfg.chunk_size + lx;
        const bool was_occ = chunk->is_occupied(idx);
        u8* dst = chunk->pixels.data() + static_cast<usize>(idx) * m_cfg.channels;
        if (!was_occ) {
            for (u32 c = 0; c < m_cfg.channels; ++c) {
                dst[c] = m_cfg.fill_color[c];
            }
            chunk->mark_occupied(idx);
            ++m_occupied_pixels;
            mark_pixel_bounds(x, y);
        }
        dst[ch] = value;
        ++chunk->version;
        notify_dirty(x, x, y, y);
        return true;
    }

    bool Canvas::set_pixel(i32 x, i32 y, u8 r, u8 g, u8 b, u8 a) {
        const i32 cs = static_cast<i32>(m_cfg.chunk_size);
        Chunk* chunk = get_or_create_chunk(floor_div(x, cs), floor_div(y, cs));
        if (!chunk) {
            return false;
        }
        const u32 lx = floor_mod(x, cs);
        const u32 ly = floor_mod(y, cs);
        const u32 idx = ly * m_cfg.chunk_size + lx;
        u8* dst = chunk->pixels.data() + static_cast<usize>(idx) * m_cfg.channels;
        if (m_cfg.channels >= 1) dst[0] = r;
        if (m_cfg.channels >= 2) dst[1] = g;
        if (m_cfg.channels >= 3) dst[2] = b;
        if (m_cfg.channels >= 4) dst[3] = a;
        if (!chunk->is_occupied(idx)) {
            chunk->mark_occupied(idx);
            ++m_occupied_pixels;
            mark_pixel_bounds(x, y);
        }
        ++chunk->version;
        notify_dirty(x, x, y, y);
        return true;
    }

    void Canvas::erase_pixel(i32 x, i32 y) noexcept {
        const i32 cs = static_cast<i32>(m_cfg.chunk_size);
        const i32 cx = floor_div(x, cs);
        const i32 cy = floor_div(y, cs);
        Chunk* chunk = m_chunks.find(cx, cy);
        if (!chunk) return;
        const u32 lx = floor_mod(x, cs);
        const u32 ly = floor_mod(y, cs);
        const u32 idx = ly * m_cfg.chunk_size + lx;
        if (!chunk->is_occupied(idx)) return;

        chunk->clear_occupied(idx);
        u8* dst = chunk->pixels.data() + static_cast<usize>(idx) * m_cfg.channels;
        for (u32 c = 0; c < m_cfg.channels; ++c) {
            dst[c] = m_cfg.fill_color[c];
        }
        --m_occupied_pixels;
        if (chunk->occupied_count == 0) {
            m_chunks.erase(cx, cy);
        }
        if (m_occupied_pixels == 0) {
            m_bounds = CanvasBounds {};
            m_bounds_dirty = false;
        } else if (!m_bounds_dirty && m_bounds.valid &&
                   (x == m_bounds.min_x || x == m_bounds.max_x ||
                    y == m_bounds.min_y || y == m_bounds.max_y)) {
            m_bounds_dirty = true;
        }
        notify_dirty(x, x, y, y);
    }

    bool Canvas::has_pixel(i32 x, i32 y) const noexcept {
        const i32 cs = static_cast<i32>(m_cfg.chunk_size);
        const Chunk* chunk = find_chunk(floor_div(x, cs), floor_div(y, cs));
        if (!chunk) return false;
        const u32 lx = floor_mod(x, cs);
        const u32 ly = floor_mod(y, cs);
        return chunk->is_occupied(ly * m_cfg.chunk_size + lx);
    }

    bool Canvas::fill_rect(i32 x, i32 y, u32 width, u32 height, u8 r, u8 g, u8 b, u8 a) {
        if (width == 0 || height == 0) return true;
        const i64 cs = static_cast<i64>(m_cfg.chunk_size);
        const i64 x0 = static_cast<i64>(x);
        const i64 y0 = static_cast<i64>(y);
        const i64 x1 = x0 + static_cast<i64>(width) - 1;
        const i64 y1 = y0 + static_cast<i64>(height) - 1;
        const i64 cx0 = floor_div64(x0, cs);
        const i64 cx1 = floor_div64(x1, cs);
        const i64 cy0 = floor_div64(y0, cs);
        const i64 cy1 = floor_div64(y1, cs);

        const std::array<u8, 4> col { r, g, b, a };
        bool all_ok = true;
        for (i64 cy = cy0; cy <= cy1; ++cy) {
            const i64 chunk_y0 = cy * cs;
            const u32 ly0 = static_cast<u32>(std::max<i64>(y0, chunk_y0) - chunk_y0);
            const u32 ly1 = static_cast<u32>(std::min<i64>(y1, chunk_y0 + cs - 1) - chunk_y0);
            for (i64 cx = cx0; cx <= cx1; ++cx) {
                Chunk* chunk = get_or_create_chunk(static_cast<i32>(cx), static_cast<i32>(cy));
                if (!chunk) {
                    all_ok = false;
                    continue;
                }
                const i64 chunk_x0 = cx * cs;
                const u32 lx0 = static_cast<u32>(std::max<i64>(x0, chunk_x0) - chunk_x0);
                const u32 lx1 = static_cast<u32>(std::min<i64>(x1, chunk_x0 + cs - 1) - chunk_x0);

                for (u32 ly = ly0; ly <= ly1; ++ly) {
                    const u32 row_base = ly * m_cfg.chunk_size;
                    for (u32 lx = lx0; lx <= lx1; ++lx) {
                        const u32 idx = row_base + lx;
                        u8* dst = chunk->pixels.data() + static_cast<usize>(idx) * m_cfg.channels;
                        for (u32 c = 0; c < m_cfg.channels; ++c) dst[c] = col[c];
                        if (!chunk->is_occupied(idx)) {
                            chunk->mark_occupied(idx);
                            ++m_occupied_pixels;
                        }
                    }
                }
                ++chunk->version;
                mark_pixel_bounds(clamp_i64_to_i32(chunk_x0 + lx0), clamp_i64_to_i32(chunk_y0 + ly0));
                mark_pixel_bounds(clamp_i64_to_i32(chunk_x0 + lx1), clamp_i64_to_i32(chunk_y0 + ly1));
            }
        }
        notify_dirty(clamp_i64_to_i32(x0), clamp_i64_to_i32(x1), clamp_i64_to_i32(y0), clamp_i64_to_i32(y1));
        return all_ok;
    }

    void Canvas::clear_rect(i32 x, i32 y, u32 width, u32 height) noexcept {
        if (width == 0 || height == 0 || m_occupied_pixels == 0) return;
        const i64 cs = static_cast<i64>(m_cfg.chunk_size);
        const i64 x0 = static_cast<i64>(x);
        const i64 y0 = static_cast<i64>(y);
        const i64 x1 = x0 + static_cast<i64>(width) - 1;
        const i64 y1 = y0 + static_cast<i64>(height) - 1;
        const i64 cx0 = floor_div64(x0, cs);
        const i64 cx1 = floor_div64(x1, cs);
        const i64 cy0 = floor_div64(y0, cs);
        const i64 cy1 = floor_div64(y1, cs);

        for (i64 cy = cy0; cy <= cy1; ++cy) {
            const i64 chunk_y0 = cy * cs;
            const u32 ly0 = static_cast<u32>(std::max<i64>(y0, chunk_y0) - chunk_y0);
            const u32 ly1 = static_cast<u32>(std::min<i64>(y1, chunk_y0 + cs - 1) - chunk_y0);
            for (i64 cx = cx0; cx <= cx1; ++cx) {
                Chunk* chunk = m_chunks.find(static_cast<i32>(cx), static_cast<i32>(cy));
                if (!chunk) continue;
                const i64 chunk_x0 = cx * cs;
                const u32 lx0 = static_cast<u32>(std::max<i64>(x0, chunk_x0) - chunk_x0);
                const u32 lx1 = static_cast<u32>(std::min<i64>(x1, chunk_x0 + cs - 1) - chunk_x0);

                for (u32 ly = ly0; ly <= ly1; ++ly) {
                    const u32 row_base = ly * m_cfg.chunk_size;
                    for (u32 lx = lx0; lx <= lx1; ++lx) {
                        const u32 idx = row_base + lx;
                        if (chunk->is_occupied(idx)) {
                            chunk->clear_occupied(idx);
                            u8* dst = chunk->pixels.data() + static_cast<usize>(idx) * m_cfg.channels;
                            for (u32 c = 0; c < m_cfg.channels; ++c) dst[c] = m_cfg.fill_color[c];
                            --m_occupied_pixels;
                        }
                    }
                }
                if (chunk->occupied_count == 0) {
                    m_chunks.erase(static_cast<i32>(cx), static_cast<i32>(cy));
                }
            }
        }
        if (m_occupied_pixels == 0) {
            m_bounds = CanvasBounds {};
            m_bounds_dirty = false;
        } else {
            m_bounds_dirty = true;
        }
        notify_dirty(clamp_i64_to_i32(x0), clamp_i64_to_i32(x1), clamp_i64_to_i32(y0), clamp_i64_to_i32(y1));
    }

    bool Canvas::blit(i32 dst_x, i32 dst_y, const Pixels& src, bool skip_transparent) {
        if (src.empty()) return true;
        const i64 cs = static_cast<i64>(m_cfg.chunk_size);
        const i64 x0 = static_cast<i64>(dst_x);
        const i64 y0 = static_cast<i64>(dst_y);
        const i64 x1 = x0 + static_cast<i64>(src.width()) - 1;
        const i64 y1 = y0 + static_cast<i64>(src.height()) - 1;
        const i64 cx0 = floor_div64(x0, cs);
        const i64 cx1 = floor_div64(x1, cs);
        const i64 cy0 = floor_div64(y0, cs);
        const i64 cy1 = floor_div64(y1, cs);

        const u32 src_ch = src.channels();
        const u32 dst_ch = m_cfg.channels;
        const u8* src_data = src.data();
        const bool same_ch = (src_ch == dst_ch);
        bool all_ok = true;

        for (i64 cy = cy0; cy <= cy1; ++cy) {
            const i64 chunk_y0 = cy * cs;
            const i64 gy_start = std::max<i64>(y0, chunk_y0);
            const i64 gy_end   = std::min<i64>(y1, chunk_y0 + cs - 1);
            for (i64 cx = cx0; cx <= cx1; ++cx) {
                Chunk* chunk = get_or_create_chunk(static_cast<i32>(cx), static_cast<i32>(cy));
                if (!chunk) {
                    all_ok = false;
                    continue;
                }
                const i64 chunk_x0 = cx * cs;
                const i64 gx_start = std::max<i64>(x0, chunk_x0);
                const i64 gx_end   = std::min<i64>(x1, chunk_x0 + cs - 1);
                const u32 span_w   = static_cast<u32>(gx_end - gx_start + 1);
                const u32 lx_start = static_cast<u32>(gx_start - chunk_x0);
                const u32 sx_start = static_cast<u32>(gx_start - x0);

                for (i64 gy = gy_start; gy <= gy_end; ++gy) {
                    const u32 ly = static_cast<u32>(gy - chunk_y0);
                    const u32 sy = static_cast<u32>(gy - y0);
                    const u32 row_base = ly * m_cfg.chunk_size;
                    const u8* src_row = src_data + (static_cast<usize>(sy) * src.width() + sx_start) * src_ch;
                    u8* dst_row = chunk->pixels.data() + static_cast<usize>(row_base + lx_start) * dst_ch;

                    if (same_ch && !skip_transparent) {
                        std::memcpy(dst_row, src_row, static_cast<usize>(span_w) * dst_ch);
                        for (u32 i = 0; i < span_w; ++i) {
                            const u32 idx = row_base + lx_start + i;
                            if (!chunk->is_occupied(idx)) {
                                chunk->mark_occupied(idx);
                                ++m_occupied_pixels;
                            }
                        }
                        mark_pixel_bounds(clamp_i64_to_i32(gx_start), clamp_i64_to_i32(gy));
                        mark_pixel_bounds(clamp_i64_to_i32(gx_end), clamp_i64_to_i32(gy));
                    } else {
                        for (u32 i = 0; i < span_w; ++i) {
                            const u8* sp = src_row + static_cast<usize>(i) * src_ch;
                            if (skip_transparent && src_ch == 4 && sp[3] == 0) {
                                continue;
                            }
                            u8* dp = dst_row + static_cast<usize>(i) * dst_ch;
                            if (dst_ch >= 1) dp[0] = sp[0];
                            if (dst_ch >= 2) dp[1] = (src_ch >= 2) ? sp[1] : 0;
                            if (dst_ch >= 3) dp[2] = (src_ch >= 3) ? sp[2] : 0;
                            if (dst_ch >= 4) dp[3] = (src_ch >= 4) ? sp[3] : 255;

                            const u32 idx = row_base + lx_start + i;
                            if (!chunk->is_occupied(idx)) {
                                chunk->mark_occupied(idx);
                                ++m_occupied_pixels;
                                mark_pixel_bounds(clamp_i64_to_i32(gx_start + i), clamp_i64_to_i32(gy));
                            }
                        }
                    }
                }
                ++chunk->version;
            }
        }
        notify_dirty(clamp_i64_to_i32(x0), clamp_i64_to_i32(x1), clamp_i64_to_i32(y0), clamp_i64_to_i32(y1));
        return all_ok;
    }

    void Canvas::clear() noexcept {
        m_chunks.clear();
        m_occupied_pixels = 0;
        m_bounds = CanvasBounds {};
        m_bounds_dirty = false;
        m_fill_changed = false;
        notify_clear();
    }

    CanvasBounds Canvas::bounds() const noexcept {
        if (m_bounds_dirty) {
            recompute_bounds();
        }
        return m_bounds;
    }

    Canvas::ClipPlan Canvas::compute_clip_plan() const {
        ClipPlan plan;
        if (m_occupied_pixels == 0) return plan;

        const i64 cs = static_cast<i64>(m_cfg.chunk_size);
        const i64 vx0 = m_view_fixed ? static_cast<i64>(m_view_x) : std::numeric_limits<i64>::min();
        const i64 vy0 = m_view_fixed ? static_cast<i64>(m_view_y) : std::numeric_limits<i64>::min();
        const i64 vx1 = m_view_fixed ? (vx0 + static_cast<i64>(m_view_w) - 1) : std::numeric_limits<i64>::max();
        const i64 vy1 = m_view_fixed ? (vy0 + static_cast<i64>(m_view_h) - 1) : std::numeric_limits<i64>::max();
        if (m_view_fixed && (m_view_w == 0 || m_view_h == 0)) return plan;

        // 仅收集实际分配且与 view 相交的 chunk 坐标（绝不遍历中间空白跨度）
        std::vector<i32> unique_cxs;
        std::vector<i32> unique_cys;
        unique_cxs.reserve(m_chunks.size());
        unique_cys.reserve(m_chunks.size());

        m_chunks.for_each([&](const auto& entry) {
            if (entry.value.occupied_count == 0) return;
            const i64 bx = static_cast<i64>(entry.x()) * cs;
            const i64 by = static_cast<i64>(entry.y()) * cs;
            if (bx + cs - 1 < vx0 || bx > vx1 || by + cs - 1 < vy0 || by > vy1) return;
            unique_cxs.push_back(entry.x());
            unique_cys.push_back(entry.y());
        });

        if (unique_cxs.empty()) return plan;
        std::sort(unique_cxs.begin(), unique_cxs.end());
        unique_cxs.erase(std::unique(unique_cxs.begin(), unique_cxs.end()), unique_cxs.end());
        std::sort(unique_cys.begin(), unique_cys.end());
        unique_cys.erase(std::unique(unique_cys.begin(), unique_cys.end()), unique_cys.end());

        std::vector<u8> x_flags(unique_cxs.size() * m_cfg.chunk_size, 0);
        std::vector<u8> y_flags(unique_cys.size() * m_cfg.chunk_size, 0);

        m_chunks.for_each([&](const auto& entry) {
            const Chunk& chunk = entry.value;
            if (chunk.occupied_count == 0) return;
            const i64 bx = static_cast<i64>(entry.x()) * cs;
            const i64 by = static_cast<i64>(entry.y()) * cs;
            if (bx + cs - 1 < vx0 || bx > vx1 || by + cs - 1 < vy0 || by > vy1) return;

            const auto x_it = std::lower_bound(unique_cxs.begin(), unique_cxs.end(), entry.x());
            const auto y_it = std::lower_bound(unique_cys.begin(), unique_cys.end(), entry.y());
            const usize cx_idx = static_cast<usize>(x_it - unique_cxs.begin());
            const usize cy_idx = static_cast<usize>(y_it - unique_cys.begin());
            u8* xf = x_flags.data() + cx_idx * m_cfg.chunk_size;
            u8* yf = y_flags.data() + cy_idx * m_cfg.chunk_size;

            for (usize w = 0; w < chunk.occupied.size(); ++w) {
                u64 word = chunk.occupied[w];
                const u32 bit_base = static_cast<u32>(w << 6);
                while (word != 0) {
                    const u32 bit = static_cast<u32>(std::countr_zero(word));
                    const u32 idx = bit_base + bit;
                    const u32 lx = idx % m_cfg.chunk_size;
                    const u32 ly = idx / m_cfg.chunk_size;
                    const i64 gx = bx + static_cast<i64>(lx);
                    const i64 gy = by + static_cast<i64>(ly);
                    if (gx >= vx0 && gx <= vx1 && gy >= vy0 && gy <= vy1) {
                        xf[lx] = 1;
                        yf[ly] = 1;
                    }
                    word &= (word - 1);
                }
            }
        });

        for (usize ci = 0; ci < unique_cxs.size(); ++ci) {
            const i64 bx = static_cast<i64>(unique_cxs[ci]) * cs;
            const u8* xf = x_flags.data() + ci * m_cfg.chunk_size;
            for (u32 lx = 0; lx < m_cfg.chunk_size; ++lx) {
                if (xf[lx]) plan.active_xs.push_back(clamp_i64_to_i32(bx + lx));
            }
        }
        for (usize ci = 0; ci < unique_cys.size(); ++ci) {
            const i64 by = static_cast<i64>(unique_cys[ci]) * cs;
            const u8* yf = y_flags.data() + ci * m_cfg.chunk_size;
            for (u32 ly = 0; ly < m_cfg.chunk_size; ++ly) {
                if (yf[ly]) plan.active_ys.push_back(clamp_i64_to_i32(by + ly));
            }
        }
        return plan;
    }

    CanvasExtent Canvas::estimate_extent(SaveOption opt) const {
        if (opt == SaveOption::Full) {
            if (m_view_fixed) {
                return CanvasExtent { m_view_w, m_view_h };
            }
            const CanvasBounds b = bounds();
            if (!b.valid) return {};
            const u64 w = b.width();
            const u64 h = b.height();
            if (w > std::numeric_limits<u32>::max() || h > std::numeric_limits<u32>::max()) {
                return CanvasExtent {
                    static_cast<u32>(std::min<u64>(w, std::numeric_limits<u32>::max())),
                    static_cast<u32>(std::min<u64>(h, std::numeric_limits<u32>::max()))
                };
            }
            return CanvasExtent { static_cast<u32>(w), static_cast<u32>(h) };
        }
        const ClipPlan plan = compute_clip_plan();
        return CanvasExtent {
            static_cast<u32>(plan.active_xs.size()),
            static_cast<u32>(plan.active_ys.size())
        };
    }

    u64 Canvas::estimate_size(SaveOption opt) const {
        if (opt == SaveOption::Full) {
            u64 w = 0, h = 0;
            if (m_view_fixed) {
                w = m_view_w;
                h = m_view_h;
            } else {
                const CanvasBounds b = bounds();
                if (!b.valid) return 0;
                w = b.width();
                h = b.height();
            }
            if (w == 0 || h == 0) return 0;
            if (w > std::numeric_limits<u64>::max() / h) return std::numeric_limits<u64>::max();
            const u64 px = w * h;
            if (px > std::numeric_limits<u64>::max() / m_cfg.channels) return std::numeric_limits<u64>::max();
            return px * m_cfg.channels;
        }
        const ClipPlan plan = compute_clip_plan();
        const u64 w = plan.active_xs.size();
        const u64 h = plan.active_ys.size();
        if (w == 0 || h == 0) return 0;
        return w * h * m_cfg.channels;
    }

    Pixels Canvas::to_pixels(SaveOption opt, alib0::Reporter rep) const {
        const u32 ch = m_cfg.channels;
        const i64 cs = static_cast<i64>(m_cfg.chunk_size);

        if (opt == SaveOption::Full) {
            i64 ox0 = 0, oy0 = 0;
            u64 w64 = 0, h64 = 0;
            if (m_view_fixed) {
                ox0 = m_view_x;
                oy0 = m_view_y;
                w64 = m_view_w;
                h64 = m_view_h;
            } else {
                const CanvasBounds b = bounds();
                if (!b.valid) return {};
                ox0 = b.min_x;
                oy0 = b.min_y;
                w64 = b.width();
                h64 = b.height();
            }
            if (w64 == 0 || h64 == 0) return {};

            const u64 est_bytes = (w64 <= std::numeric_limits<u64>::max() / h64 &&
                                   (w64 * h64) <= std::numeric_limits<u64>::max() / ch)
                ? (w64 * h64 * ch)
                : std::numeric_limits<u64>::max();
            if (w64 > std::numeric_limits<u32>::max() || h64 > std::numeric_limits<u32>::max() ||
                est_bytes > m_cfg.max_export_bytes) {
                rep.report(ErrorAve::InvalidArgument,
                    "Canvas::to_pixels(Full) size {} bytes ({}x{}) exceeds max_export_bytes ({})",
                    est_bytes, w64, h64, m_cfg.max_export_bytes);
                return {};
            }

            const u32 out_w = static_cast<u32>(w64);
            const u32 out_h = static_cast<u32>(h64);
            Pixels out = Pixels::create(out_w, out_h, ch);
            const bool fill_zero = (m_cfg.fill_color[0] == 0) &&
                                   (ch < 2 || m_cfg.fill_color[1] == 0) &&
                                   (ch < 3 || m_cfg.fill_color[2] == 0) &&
                                   (ch < 4 || m_cfg.fill_color[3] == 0);
            if (!fill_zero) {
                out.fill(m_cfg.fill_color[0], m_cfg.fill_color[1], m_cfg.fill_color[2], m_cfg.fill_color[3]);
            }

            const i64 ox1 = ox0 + static_cast<i64>(out_w) - 1;
            const i64 oy1 = oy0 + static_cast<i64>(out_h) - 1;
            u8* out_data = out.data();

            m_chunks.for_each([&](const auto& entry) {
                const Chunk& chunk = entry.value;
                if (chunk.occupied_count == 0) return;
                const i64 bx = static_cast<i64>(entry.x()) * cs;
                const i64 by = static_cast<i64>(entry.y()) * cs;
                const i64 gx0 = std::max<i64>(bx, ox0);
                const i64 gx1 = std::min<i64>(bx + cs - 1, ox1);
                const i64 gy0 = std::max<i64>(by, oy0);
                const i64 gy1 = std::min<i64>(by + cs - 1, oy1);
                if (gx0 > gx1 || gy0 > gy1) return;

                const u32 span_w = static_cast<u32>(gx1 - gx0 + 1);
                const u32 lx0 = static_cast<u32>(gx0 - bx);
                const u32 dx0 = static_cast<u32>(gx0 - ox0);
                const u8* src_data = chunk.pixels.data();

                const bool full_chunk_copy = !m_fill_changed ||
                    (chunk.occupied_count == m_cfg.chunk_size * m_cfg.chunk_size);
                for (i64 gy = gy0; gy <= gy1; ++gy) {
                    const u32 ly = static_cast<u32>(gy - by);
                    const u32 dy = static_cast<u32>(gy - oy0);
                    const u8* src_row = src_data + (static_cast<usize>(ly) * m_cfg.chunk_size + lx0) * ch;
                    u8* dst_row = out_data + (static_cast<usize>(dy) * out_w + dx0) * ch;
                    if (full_chunk_copy) {
                        std::memcpy(dst_row, src_row, static_cast<usize>(span_w) * ch);
                    } else {
                        const u32 row_base = ly * m_cfg.chunk_size + lx0;
                        for (u32 i = 0; i < span_w; ++i) {
                            if (chunk.is_occupied(row_base + i)) {
                                std::memcpy(dst_row + static_cast<usize>(i) * ch,
                                            src_row + static_cast<usize>(i) * ch, ch);
                            }
                        }
                    }
                }
            });
            return out;
        }

        // SaveOption::Clip：按 chunk 分组拷贝有效行×有效列，避免逐像素哈希查表
        const ClipPlan plan = compute_clip_plan();
        if (plan.active_xs.empty() || plan.active_ys.empty()) return {};

        const u64 w64 = plan.active_xs.size();
        const u64 h64 = plan.active_ys.size();
        const u64 est_bytes = w64 * h64 * ch;
        if (w64 > std::numeric_limits<u32>::max() || h64 > std::numeric_limits<u32>::max() ||
            est_bytes > m_cfg.max_export_bytes) {
            rep.report(ErrorAve::InvalidArgument,
                "Canvas::to_pixels(Clip) size {} bytes ({}x{}) exceeds max_export_bytes ({})",
                est_bytes, w64, h64, m_cfg.max_export_bytes);
            return {};
        }

        const u32 out_w = static_cast<u32>(w64);
        const u32 out_h = static_cast<u32>(h64);
        Pixels out = Pixels::create(out_w, out_h, ch);
        const bool fill_zero = (m_cfg.fill_color[0] == 0) &&
                               (ch < 2 || m_cfg.fill_color[1] == 0) &&
                               (ch < 3 || m_cfg.fill_color[2] == 0) &&
                               (ch < 4 || m_cfg.fill_color[3] == 0);
        if (!fill_zero) {
            out.fill(m_cfg.fill_color[0], m_cfg.fill_color[1], m_cfg.fill_color[2], m_cfg.fill_color[3]);
        }

        struct AxisRun {
            i32 chunk_coord;
            u32 out_start;
            u32 out_end; // exclusive
        };
        const auto build_runs = [&](const std::vector<i32>& coords) {
            std::vector<AxisRun> runs;
            const i32 cs32 = static_cast<i32>(m_cfg.chunk_size);
            for (u32 i = 0; i < static_cast<u32>(coords.size()); ) {
                const i32 c = floor_div(coords[i], cs32);
                u32 j = i + 1;
                while (j < static_cast<u32>(coords.size()) && floor_div(coords[j], cs32) == c) {
                    ++j;
                }
                runs.push_back(AxisRun { c, i, j });
                i = j;
            }
            return runs;
        };

        const auto x_runs = build_runs(plan.active_xs);
        const auto y_runs = build_runs(plan.active_ys);
        const i32 cs32 = static_cast<i32>(m_cfg.chunk_size);
        u8* out_data = out.data();

        for (const auto& yr : y_runs) {
            for (const auto& xr : x_runs) {
                const Chunk* chunk = find_chunk(xr.chunk_coord, yr.chunk_coord);
                if (!chunk || chunk->occupied_count == 0) continue;
                const u8* src_data = chunk->pixels.data();
                for (u32 oy = yr.out_start; oy < yr.out_end; ++oy) {
                    const u32 ly = floor_mod(plan.active_ys[oy], cs32);
                    const u32 row_base = ly * m_cfg.chunk_size;
                    u8* dst_row = out_data + static_cast<usize>(oy) * out_w * ch;
                    for (u32 ox = xr.out_start; ox < xr.out_end; ++ox) {
                        const u32 lx = floor_mod(plan.active_xs[ox], cs32);
                        const u32 idx = row_base + lx;
                        if (chunk->is_occupied(idx)) {
                            std::memcpy(
                                dst_row + static_cast<usize>(ox) * ch,
                                src_data + static_cast<usize>(idx) * ch,
                                ch
                            );
                        }
                    }
                }
            }
        }
        return out;
    }

    bool Canvas::save(
        alib0::IOContext& out_io,
        ImageFileFormat format,
        SaveOption opt,
        int jpg_quality,
        alib0::Reporter rep
    ) const {
        const Pixels img = to_pixels(opt, rep);
        if (img.empty()) {
            return false;
        }
        return img.save(out_io, format, jpg_quality, rep);
    }

} // namespace ave0

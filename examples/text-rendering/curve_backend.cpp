#include "curve_backend.h"

#include <alib0/io.h>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace text_playground {

    namespace {

        [[nodiscard]] auto decode_utf8_curve(std::string_view text) -> std::vector<ave0::u32> {
            std::vector<ave0::u32> out;
            out.reserve(text.size());
            std::size_t i = 0;
            while (i < text.size()) {
                const auto c0 = static_cast<ave0::u8>(text[i]);
                if (c0 < 0x80u) {
                    out.push_back(c0);
                    ++i;
                } else if ((c0 & 0xE0u) == 0xC0u && i + 1 < text.size()) {
                    const auto c1 = static_cast<ave0::u8>(text[i + 1]);
                    if ((c1 & 0xC0u) == 0x80u) {
                        out.push_back(((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu));
                        i += 2;
                    } else { out.push_back(0xFFFDu); ++i; }
                } else if ((c0 & 0xF0u) == 0xE0u && i + 2 < text.size()) {
                    const auto c1 = static_cast<ave0::u8>(text[i + 1]);
                    const auto c2 = static_cast<ave0::u8>(text[i + 2]);
                    if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u) {
                        out.push_back(((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu));
                        i += 3;
                    } else { out.push_back(0xFFFDu); ++i; }
                } else if ((c0 & 0xF8u) == 0xF0u && i + 3 < text.size()) {
                    const auto c1 = static_cast<ave0::u8>(text[i + 1]);
                    const auto c2 = static_cast<ave0::u8>(text[i + 2]);
                    const auto c3 = static_cast<ave0::u8>(text[i + 3]);
                    if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u && (c3 & 0xC0u) == 0x80u) {
                        out.push_back(((c0 & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu));
                        i += 4;
                    } else { out.push_back(0xFFFDu); ++i; }
                } else {
                    out.push_back(0xFFFDu);
                    ++i;
                }
            }
            return out;
        }

        struct OutlineBuilder {
            std::vector<GpuCurveData>* out_curves { nullptr };
            ave0::f32 inv_em { 1.0f / 1000.0f };
            glm::vec2 cur { 0.0f, 0.0f };

            [[nodiscard]] inline glm::vec2 to_em(const FT_Vector* v) const noexcept {
                // FreeType FT_LOAD_NO_SCALE 下坐标直接为 font units（Y 向上）
                return { static_cast<ave0::f32>(v->x) * inv_em, static_cast<ave0::f32>(v->y) * inv_em };
            }
        };

        int ft_move_to(const FT_Vector* to, void* user) {
            auto* b = static_cast<OutlineBuilder*>(user);
            b->cur = b->to_em(to);
            return 0;
        }

        int ft_line_to(const FT_Vector* to, void* user) {
            auto* b = static_cast<OutlineBuilder*>(user);
            const glm::vec2 p0 = b->cur;
            const glm::vec2 p2 = b->to_em(to);
            if (glm::dot(p2 - p0, p2 - p0) > 1e-10f) {
                const glm::vec2 p1 = (p0 + p2) * 0.5f;
                b->out_curves->push_back(GpuCurveData { { p0.x, p0.y, p1.x, p1.y }, { p2.x, p2.y, 0.0f, 0.0f } });
            }
            b->cur = p2;
            return 0;
        }

        int ft_conic_to(const FT_Vector* ctrl, const FT_Vector* to, void* user) {
            auto* b = static_cast<OutlineBuilder*>(user);
            const glm::vec2 p0 = b->cur;
            const glm::vec2 p1 = b->to_em(ctrl);
            const glm::vec2 p2 = b->to_em(to);
            b->out_curves->push_back(GpuCurveData { { p0.x, p0.y, p1.x, p1.y }, { p2.x, p2.y, 0.0f, 0.0f } });
            b->cur = p2;
            return 0;
        }

        int ft_cubic_to(const FT_Vector* c1, const FT_Vector* c2, const FT_Vector* to, void* user) {
            // 将 CFF 三次贝塞尔曲线中点拆分为 2 段二次贝塞尔曲线近似
            auto* b = static_cast<OutlineBuilder*>(user);
            const glm::vec2 p0 = b->cur;
            const glm::vec2 p1 = b->to_em(c1);
            const glm::vec2 p2 = b->to_em(c2);
            const glm::vec2 p3 = b->to_em(to);

            const glm::vec2 q0 = glm::mix(p0, p1, 0.75f);
            const glm::vec2 q1 = glm::mix(p3, p2, 0.75f);
            const glm::vec2 mid = (q0 + q1) * 0.5f;

            b->out_curves->push_back(GpuCurveData { { p0.x, p0.y, q0.x, q0.y }, { mid.x, mid.y, 0.0f, 0.0f } });
            b->out_curves->push_back(GpuCurveData { { mid.x, mid.y, q1.x, q1.y }, { p3.x, p3.y, 0.0f, 0.0f } });
            b->cur = p3;
            return 0;
        }

    } // namespace

    auto GpuCurveRenderer::setup(ave0::RenderProfile& profile, bool /*enable_imgui_preview*/, alib0::Reporter rep) -> bool {
        m_profile = &profile;
        if (!init_freetype(rep)) return false;
        if (!init_pipeline(rep)) return false;
        return true;
    }

    auto GpuCurveRenderer::init_freetype(alib0::Reporter rep) -> bool {
        if (FT_Init_FreeType(&m_ft_lib) != 0) {
            rep.report(ave0::ErrorAve::ProfileStageFailed, "GpuCurveRenderer: FT_Init_FreeType failed");
            return false;
        }
        if (FT_New_Face(m_ft_lib, m_font_path.c_str(), 0, &m_ft_face) != 0) {
            rep.report(ave0::ErrorAve::ProfileStageFailed,
                "GpuCurveRenderer: failed to load font '{}'", m_font_path);
            return false;
        }
        FT_Select_Charmap(m_ft_face, FT_ENCODING_UNICODE);
        m_inv_units_per_em = (m_ft_face->units_per_EM > 0)
            ? (1.0f / static_cast<ave0::f32>(m_ft_face->units_per_EM))
            : (1.0f / 1000.0f);
        return true;
    }

    auto GpuCurveRenderer::init_pipeline(alib0::Reporter rep) -> bool {
        auto& dev = m_profile->device();

        const auto vertex_input = ave0::vertex_layout<CurveVertex>().build();
        const auto push_layout = ave0::constant_layout<CurvePushConstants>().build();

        ave0::GraphicsPassDesc desc {};
        desc.vertex_input = vertex_input;
        desc.bindings = ave0::parse_descriptor_bindings(
            R"([["ssbo", 0, "fragment"], ["ssbo", 1, "fragment"], ["ssbo", 2, "fragment"]])",
            VK_SHADER_STAGE_FRAGMENT_BIT,
            rep
        );
        desc.push_constants = {
            VkPushConstantRange {
                .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                .offset = 0,
                .size = static_cast<ave0::u32>(push_layout.total_size)
            }
        };
        desc.cull_mode = VK_CULL_MODE_NONE;
        desc.depth_test = false;
        desc.depth_write = false;
        desc.blend_enable = true;

        if (m_profile->headless() && m_profile->has_offscreen_target()) {
            const auto& target = m_profile->offscreen_target();
            if (dev.using_dynamic_rendering()) {
                desc.color_format = target.color_format();
                if (target.has_depth()) desc.depth_format = target.depth_format();
            } else {
                desc.render_pass = target.render_pass();
            }
        } else {
            if (dev.using_dynamic_rendering()) {
                desc.color_format = m_profile->swapchain().format();
            } else {
                desc.render_pass = m_profile->render_pass().handle();
            }
        }

        auto vert_io = alib0::load_entry("assets/text-rendering/shaders/text-curve-vert.spv", rep).open();
        auto frag_io = alib0::load_entry("assets/text-rendering/shaders/text-curve-frag.spv", rep).open();
        if (!m_pass.create(dev, vert_io, frag_io, desc, rep)) {
            return false;
        }

        // 持久映射 SSBO（零 Staging 拷贝延迟，首次遇到生僻汉字微秒级追加即可绘制！）
        if (!m_curve_ssbo.create(dev, ave0::BufferCreateInfo {
                .size = kMaxCurves * sizeof(GpuCurveData),
                .usage = ave0::BufferUsage::Storage,
                .memory_usage = ave0::MemoryUsage::CpuToGpu,
                .persistent_map = true
            }, rep)) return false;

        if (!m_band_ssbo.create(dev, ave0::BufferCreateInfo {
                .size = kMaxBandIndices * sizeof(ave0::u32),
                .usage = ave0::BufferUsage::Storage,
                .memory_usage = ave0::MemoryUsage::CpuToGpu,
                .persistent_map = true
            }, rep)) return false;

        if (!m_header_ssbo.create(dev, ave0::BufferCreateInfo {
                .size = kMaxHeaders * sizeof(GpuGlyphHeader),
                .usage = ave0::BufferUsage::Storage,
                .memory_usage = ave0::MemoryUsage::CpuToGpu,
                .persistent_map = true
            }, rep)) return false;

        m_vertex_capacity = 16384u * 6u;
        if (!m_vertex_buffer.create(dev, ave0::BufferCreateInfo {
                .size = m_vertex_capacity * sizeof(CurveVertex),
                .usage = ave0::BufferUsage::Vertex,
                .memory_usage = ave0::MemoryUsage::CpuToGpu,
                .persistent_map = true
            }, rep)) return false;

        m_ssbo_ds = m_profile->descriptor_pool().allocate(m_pass.descriptor_set_layout(), rep);
        if (m_ssbo_ds == VK_NULL_HANDLE) return false;

        const VkDescriptorBufferInfo bi0 { m_curve_ssbo.handle(), 0, VK_WHOLE_SIZE };
        const VkDescriptorBufferInfo bi1 { m_band_ssbo.handle(), 0, VK_WHOLE_SIZE };
        const VkDescriptorBufferInfo bi2 { m_header_ssbo.handle(), 0, VK_WHOLE_SIZE };
        std::array<VkWriteDescriptorSet, 3> writes {};
        for (ave0::u32 i = 0; i < 3; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = m_ssbo_ds;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        writes[0].pBufferInfo = &bi0;
        writes[1].pBufferInfo = &bi1;
        writes[2].pBufferInfo = &bi2;
        vkUpdateDescriptorSets(dev.handle(), static_cast<ave0::u32>(writes.size()), writes.data(), 0, nullptr);
        return true;
    }

    auto GpuCurveRenderer::shutdown() -> void {
        if (m_profile && m_profile->device().valid()) {
            (void)m_profile->device().wait_idle();
        }
        m_vertex_buffer.destroy();
        m_header_ssbo.destroy();
        m_band_ssbo.destroy();
        m_curve_ssbo.destroy();
        m_pass.destroy();
        m_ssbo_ds = VK_NULL_HANDLE;

        if (m_ft_face != nullptr) { FT_Done_Face(m_ft_face); m_ft_face = nullptr; }
        if (m_ft_lib != nullptr) { FT_Done_FreeType(m_ft_lib); m_ft_lib = nullptr; }
        m_cache.clear();
        m_curves.clear();
        m_band_indices.clear();
        m_headers.clear();
        m_profile = nullptr;
    }

    auto GpuCurveRenderer::get_or_load_glyph(ave0::u32 codepoint) -> CachedCurveGlyph* {
        if (auto it = m_cache.find(codepoint); it != m_cache.end()) {
            ++m_stat_hits;
            return &it->second;
        }
        ++m_stat_misses;
        if (!m_ft_face || m_headers.size() >= kMaxHeaders) return nullptr;

        if (FT_Load_Char(m_ft_face, codepoint, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) != 0) {
            return nullptr;
        }
        FT_GlyphSlot slot = m_ft_face->glyph;
        const ave0::f32 adv_em = static_cast<ave0::f32>(slot->metrics.horiAdvance) * m_inv_units_per_em;

        std::vector<GpuCurveData> local_curves;
        if (slot->format == FT_GLYPH_FORMAT_OUTLINE && slot->outline.n_contours > 0) {
            OutlineBuilder builder { &local_curves, m_inv_units_per_em, { 0.0f, 0.0f } };
            FT_Outline_Funcs funcs {};
            funcs.move_to  = ft_move_to;
            funcs.line_to  = ft_line_to;
            funcs.conic_to = ft_conic_to;
            funcs.cubic_to = ft_cubic_to;
            (void)FT_Outline_Decompose(&slot->outline, &funcs, &builder);
        }

        if (local_curves.empty()) {
            auto [it, _] = m_cache.emplace(codepoint, CachedCurveGlyph {
                .advance_em = adv_em,
                .has_curves = false
            });
            return &it->second;
        }

        if (m_curves.size() + local_curves.size() > kMaxCurves) {
            return nullptr;
        }

        glm::vec2 bmin( 1e9f,  1e9f);
        glm::vec2 bmax(-1e9f, -1e9f);
        for (const auto& c : local_curves) {
            bmin.x = std::min({ bmin.x, c.p01.x, c.p01.z, c.p2.x });
            bmin.y = std::min({ bmin.y, c.p01.y, c.p01.w, c.p2.y });
            bmax.x = std::max({ bmax.x, c.p01.x, c.p01.z, c.p2.x });
            bmax.y = std::max({ bmax.y, c.p01.y, c.p01.w, c.p2.y });
        }
        // 外扩微量边距保证抗锯齿边缘不被 Quad 裁剪
        const glm::vec2 pad(0.03f, 0.03f);
        bmin -= pad;
        bmax += pad;

        const ave0::u32 base_curve_idx = static_cast<ave0::u32>(m_curves.size());
        m_curves.insert(m_curves.end(), local_curves.begin(), local_curves.end());

        // 构建 8x8 水平/垂直 Band 加速索引
        std::array<std::vector<ave0::u32>, 8> h_buckets {};
        std::array<std::vector<ave0::u32>, 8> v_buckets {};
        const glm::vec2 extent = glm::max(bmax - bmin, glm::vec2(1e-5f));

        for (ave0::u32 i = 0; i < local_curves.size(); ++i) {
            const auto& c = local_curves[i];
            const ave0::u32 global_idx = base_curve_idx + i;

            const ave0::f32 cy_min = std::min({ c.p01.y, c.p01.w, c.p2.y });
            const ave0::f32 cy_max = std::max({ c.p01.y, c.p01.w, c.p2.y });
            const int by0 = std::clamp(static_cast<int>(std::floor(((cy_min - bmin.y) / extent.y) * 8.0f)), 0, 7);
            const int by1 = std::clamp(static_cast<int>(std::floor(((cy_max - bmin.y) / extent.y) * 8.0f)), 0, 7);
            for (int b = by0; b <= by1; ++b) {
                h_buckets[static_cast<std::size_t>(b)].push_back(global_idx);
            }

            const ave0::f32 cx_min = std::min({ c.p01.x, c.p01.z, c.p2.x });
            const ave0::f32 cx_max = std::max({ c.p01.x, c.p01.z, c.p2.x });
            const int bx0 = std::clamp(static_cast<int>(std::floor(((cx_min - bmin.x) / extent.x) * 8.0f)), 0, 7);
            const int bx1 = std::clamp(static_cast<int>(std::floor(((cx_max - bmin.x) / extent.x) * 8.0f)), 0, 7);
            for (int b = bx0; b <= bx1; ++b) {
                v_buckets[static_cast<std::size_t>(b)].push_back(global_idx);
            }
        }

        GpuGlyphHeader hdr {};
        hdr.bbox = { bmin.x, bmin.y, bmax.x, bmax.y };
        for (std::size_t b = 0; b < 8; ++b) {
            const auto& hb = h_buckets[b];
            if (m_band_indices.size() + hb.size() <= kMaxBandIndices) {
                hdr.h_bands[b] = { static_cast<ave0::u32>(m_band_indices.size()), static_cast<ave0::u32>(hb.size()) };
                m_band_indices.insert(m_band_indices.end(), hb.begin(), hb.end());
            }
            const auto& vb = v_buckets[b];
            if (m_band_indices.size() + vb.size() <= kMaxBandIndices) {
                hdr.v_bands[b] = { static_cast<ave0::u32>(m_band_indices.size()), static_cast<ave0::u32>(vb.size()) };
                m_band_indices.insert(m_band_indices.end(), vb.begin(), vb.end());
            }
        }

        const ave0::u32 header_idx = static_cast<ave0::u32>(m_headers.size());
        m_headers.push_back(hdr);

        auto [it, _] = m_cache.emplace(codepoint, CachedCurveGlyph {
            .header_idx = header_idx,
            .bbox_min = bmin,
            .bbox_max = bmax,
            .advance_em = adv_em,
            .curve_count = static_cast<ave0::u32>(local_curves.size()),
            .has_curves = true
        });
        return &it->second;
    }

    auto GpuCurveRenderer::sync_ssbos() -> void {
        if (m_curves.size() > m_uploaded_curves) {
            const std::size_t n = m_curves.size() - m_uploaded_curves;
            (void)m_curve_ssbo.write(
                m_curves.data() + m_uploaded_curves,
                n * sizeof(GpuCurveData),
                m_uploaded_curves * sizeof(GpuCurveData)
            );
            m_uploaded_curves = m_curves.size();
        }
        if (m_band_indices.size() > m_uploaded_band_indices) {
            const std::size_t n = m_band_indices.size() - m_uploaded_band_indices;
            (void)m_band_ssbo.write(
                m_band_indices.data() + m_uploaded_band_indices,
                n * sizeof(ave0::u32),
                m_uploaded_band_indices * sizeof(ave0::u32)
            );
            m_uploaded_band_indices = m_band_indices.size();
        }
        if (m_headers.size() > m_uploaded_headers) {
            const std::size_t n = m_headers.size() - m_uploaded_headers;
            (void)m_header_ssbo.write(
                m_headers.data() + m_uploaded_headers,
                n * sizeof(GpuGlyphHeader),
                m_uploaded_headers * sizeof(GpuGlyphHeader)
            );
            m_uploaded_headers = m_headers.size();
        }
    }

    auto GpuCurveRenderer::reset_for_benchmark() -> void {
        m_stat_hits = m_stat_misses = 0;
        m_stat_last_layout_ms = m_stat_total_layout_ms = 0.0;
        m_stat_layout_frames = 0;
        m_stat_last_quads = 0;
        m_cache.clear();
        m_curves.clear();
        m_band_indices.clear();
        m_headers.clear();
        m_uploaded_curves = 0;
        m_uploaded_band_indices = 0;
        m_uploaded_headers = 0;
    }

    auto GpuCurveRenderer::collect_metrics() const -> BackendPerfMetrics {
        BackendPerfMetrics m {};
        m.cached_glyphs = m_cache.size();
        m.cache_hits = m_stat_hits;
        m.cache_misses = m_stat_misses;
        m.last_layout_ms = m_stat_last_layout_ms;
        m.avg_layout_ms = m_stat_layout_frames > 0
            ? (m_stat_total_layout_ms / static_cast<ave0::f64>(m_stat_layout_frames))
            : 0.0;
        m.last_quads = m_stat_last_quads;
        m.vram_bytes =
            m_curves.size() * sizeof(GpuCurveData) +
            m_band_indices.size() * sizeof(ave0::u32) +
            m_headers.size() * sizeof(GpuGlyphHeader);
        return m;
    }

    auto GpuCurveRenderer::pre_render(const TextRenderContext& ctx) -> bool {
        if (!m_profile || !m_pass.valid()) return false;

        const auto t0 = std::chrono::steady_clock::now();
        m_vertices.clear();
        ave0::u32 quad_count = 0;

        for (const auto& item : ctx.items) {
            if (item.text.empty()) continue;
            const ave0::f32 em_scale = item.font_size_px * ctx.zoom;
            const auto codepoints = decode_utf8_curve(item.text);

            const ave0::f32 anchor_x = item.pos.x + ctx.pan_x;
            const ave0::f32 anchor_y = item.pos.y + ctx.pan_y + em_scale;
            const ave0::f32 line_height = em_scale * 1.38f;
            ave0::f32 local_x = 0.0f;
            ave0::f32 local_y = 0.0f;

            const bool has_rot = std::abs(item.rotation_rad) > 1e-5f;
            const ave0::f32 cos_r = has_rot ? std::cos(item.rotation_rad) : 1.0f;
            const ave0::f32 sin_r = has_rot ? std::sin(item.rotation_rad) : 0.0f;
            const auto to_screen = [&](ave0::f32 lx, ave0::f32 ly) -> glm::vec2 {
                if (!has_rot) return { anchor_x + lx, anchor_y + ly };
                return { anchor_x + lx * cos_r - ly * sin_r, anchor_y + lx * sin_r + ly * cos_r };
            };

            const glm::vec4 color(item.color[0], item.color[1], item.color[2], item.color[3]);
            ave0::u32 char_idx = 0;

            for (ave0::u32 cp : codepoints) {
                if (cp == '\r') continue;
                if (cp == '\n') { local_x = 0.0f; local_y += line_height; ++char_idx; continue; }
                if (cp == '\t') { local_x += em_scale * 2.0f; ++char_idx; continue; }

                CachedCurveGlyph* g = get_or_load_glyph(cp);
                if (!g) { ++char_idx; continue; }

                if (g->has_curves && m_vertices.size() + 6u <= m_vertex_capacity) {
                    const ave0::f32 wave_dy = (item.wave_amp_px > 0.0f)
                        ? (std::sin(item.wave_phase + static_cast<ave0::f32>(char_idx) * 0.45f) * item.wave_amp_px * ctx.zoom)
                        : 0.0f;

                    // EM 空间 Y 向上，屏幕空间 Y 向下
                    const ave0::f32 x0 = local_x + g->bbox_min.x * em_scale;
                    const ave0::f32 x1 = local_x + g->bbox_max.x * em_scale;
                    const ave0::f32 y0 = local_y + wave_dy - g->bbox_max.y * em_scale; // top
                    const ave0::f32 y1 = local_y + wave_dy - g->bbox_min.y * em_scale; // bottom
                    const ave0::f32 shear_dx = m_italic_shear * (y1 - y0);

                    const glm::vec2 p00 = to_screen(x0 + shear_dx, y0);
                    const glm::vec2 p10 = to_screen(x1 + shear_dx, y0);
                    const glm::vec2 p11 = to_screen(x1, y1);
                    const glm::vec2 p01 = to_screen(x0, y1);

                    const glm::vec2 e00 { g->bbox_min.x, g->bbox_max.y };
                    const glm::vec2 e10 { g->bbox_max.x, g->bbox_max.y };
                    const glm::vec2 e11 { g->bbox_max.x, g->bbox_min.y };
                    const glm::vec2 e01 { g->bbox_min.x, g->bbox_min.y };

                    m_vertices.push_back(CurveVertex { p00, e00, g->header_idx, color });
                    m_vertices.push_back(CurveVertex { p10, e10, g->header_idx, color });
                    m_vertices.push_back(CurveVertex { p11, e11, g->header_idx, color });
                    m_vertices.push_back(CurveVertex { p00, e00, g->header_idx, color });
                    m_vertices.push_back(CurveVertex { p11, e11, g->header_idx, color });
                    m_vertices.push_back(CurveVertex { p01, e01, g->header_idx, color });
                    ++quad_count;
                }
                local_x += g->advance_em * em_scale;
                ++char_idx;
            }
        }

        sync_ssbos();
        if (!m_vertices.empty()) {
            (void)m_vertex_buffer.write_span(std::span<const CurveVertex>(m_vertices));
        }

        const auto t1 = std::chrono::steady_clock::now();
        m_stat_last_layout_ms = std::chrono::duration<ave0::f64, std::milli>(t1 - t0).count();
        m_stat_total_layout_ms += m_stat_last_layout_ms;
        ++m_stat_layout_frames;
        m_stat_last_quads = quad_count;
        return false;
    }

    auto GpuCurveRenderer::render(const TextRenderContext& ctx) -> void {
        if (!m_profile || !m_pass.valid()) return;
        if (m_vertices.empty() || ctx.viewport_width == 0 || ctx.viewport_height == 0) return;

        m_pass.bind(ctx.cmd);
        m_pass.bind_descriptor_set(ctx.cmd, m_ssbo_ds, 0);

        const CurvePushConstants pc {
            .inv_viewport = {
                1.0f / static_cast<ave0::f32>(ctx.viewport_width),
                1.0f / static_cast<ave0::f32>(ctx.viewport_height)
            },
            .dual_axis = m_dual_axis ? 1u : 0u,
            .alpha_gamma = m_alpha_gamma
        };
        m_pass.push_constant(ctx.cmd, pc);

        const VkBuffer vb = m_vertex_buffer.handle();
        const VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(ctx.cmd, 0, 1, &vb, &offset);
        vkCmdDraw(ctx.cmd, static_cast<ave0::u32>(m_vertices.size()), 1, 0, 0);
    }

    auto GpuCurveRenderer::on_ui() -> void {
        ImGui::SeparatorText("GPU Vector Curves (Slug-style)");
        ImGui::Checkbox("Dual-Axis AA (H+V Bands)", &m_dual_axis);
        ImGui::SliderFloat("Alpha Gamma", &m_alpha_gamma, 0.4f, 2.0f, "%.2f");
        ImGui::SliderFloat("GPU Italic Shear", &m_italic_shear, -0.35f, 0.45f, "%.2f");
        if (ImGui::Button("Clear Curve Cache")) {
            reset_for_benchmark();
        }

        ImGui::SeparatorText("Curve SSBO Stats");
        const auto m = collect_metrics();
        ImGui::Text("Cached Glyphs: %llu | Quads: %u",
                    static_cast<unsigned long long>(m.cached_glyphs), m.last_quads);
        ImGui::Text("Curves: %zu | Band Indices: %zu",
                    m_curves.size(), m_band_indices.size());
        ImGui::Text("Active SSBO Data: %.2f KiB | Hit: %.2f%%",
                    static_cast<ave0::f64>(m.vram_bytes) / 1024.0, m.hit_rate_pct());
        ImGui::Text("Layout + Sync: %.3f ms", m.last_layout_ms);
    }

} // namespace text_playground

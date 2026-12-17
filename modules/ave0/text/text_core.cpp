#include <ave0/profile.h>
#include <ave0/text.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ave0 {

    bool IGlyphStorage::init(RenderProfile& profile, Reporter rep) {
        return init(profile.device(), profile.upload_context(), rep);
    }

    bool GlyphPool::init(RenderProfile& profile, GlyphBackendKind kind, Reporter rep) {
        return init(profile.device(), profile.upload_context(), kind, rep);
    }

    namespace {
        constexpr f32 kDegToRad = std::numbers::pi_v<f32> / 180.0f;
    }

    // =========================================================================
    // CharProxy properties
    // =========================================================================
    CharProxy::DataProp& CharProxy::DataProp::operator=(char32_t cp) noexcept {
        if (idx < owner.m_chars.size() && owner.m_chars[idx].data != cp) {
            owner.m_chars[idx].data = cp;
            owner.mark_layout_dirty();
        }
        return *this;
    }

    CharProxy::DataProp& CharProxy::DataProp::operator=(std::string_view utf8_char) noexcept {
        return (*this = GlyphPool::decode_utf8_first(utf8_char));
    }

    CharProxy::DataProp::operator char32_t() const noexcept {
        return idx < owner.m_chars.size() ? owner.m_chars[idx].data : U'\0';
    }

    CharProxy::ColorProp& CharProxy::ColorProp::operator=(const glm::vec4& c) noexcept {
        if (idx < owner.m_chars.size() && owner.m_chars[idx].color != c) {
            owner.m_chars[idx].color = c;
            owner.mark_attr_dirty(idx);
        }
        return *this;
    }
    CharProxy::ColorProp::operator glm::vec4() const noexcept {
        return idx < owner.m_chars.size() ? owner.m_chars[idx].color : glm::vec4(1.0f);
    }

    CharProxy::ItalicProp& CharProxy::ItalicProp::operator=(f32 v) noexcept {
        if (idx < owner.m_chars.size() && owner.m_chars[idx].italic != v) {
            owner.m_chars[idx].italic = v;
            owner.mark_attr_dirty(idx);
        }
        return *this;
    }
    CharProxy::ItalicProp::operator f32() const noexcept {
        return idx < owner.m_chars.size() ? owner.m_chars[idx].italic : 0.0f;
    }

    CharProxy::SizeProp& CharProxy::SizeProp::operator=(f32 v) noexcept {
        if (idx < owner.m_chars.size() && owner.m_chars[idx].size != v) {
            owner.m_chars[idx].size = std::clamp(v, 6.0f, 512.0f);
            owner.mark_layout_dirty();
        }
        return *this;
    }
    CharProxy::SizeProp::operator f32() const noexcept {
        return idx < owner.m_chars.size() ? owner.m_chars[idx].size : 24.0f;
    }

    CharProxy::RotationProp& CharProxy::RotationProp::operator=(f32 deg) noexcept {
        if (idx < owner.m_chars.size() && owner.m_chars[idx].rotation != deg) {
            owner.m_chars[idx].rotation = deg;
            owner.mark_attr_dirty(idx);
        }
        return *this;
    }
    CharProxy::RotationProp::operator f32() const noexcept {
        return idx < owner.m_chars.size() ? owner.m_chars[idx].rotation : 0.0f;
    }

    CharProxy::PaddingProp& CharProxy::PaddingProp::operator=(f32 px) noexcept {
        if (idx < owner.m_chars.size() && owner.m_chars[idx].padding != px) {
            owner.m_chars[idx].padding = px;
            owner.mark_layout_dirty();
        }
        return *this;
    }
    CharProxy::PaddingProp::operator f32() const noexcept {
        return idx < owner.m_chars.size() ? owner.m_chars[idx].padding : 0.0f;
    }

    CharProxy::BoldProp& CharProxy::BoldProp::operator=(f32 w) noexcept {
        if (idx < owner.m_chars.size() && owner.m_chars[idx].bold != w) {
            owner.m_chars[idx].bold = w;
            owner.mark_attr_dirty(idx);
        }
        return *this;
    }
    CharProxy::BoldProp::operator f32() const noexcept {
        return idx < owner.m_chars.size() ? owner.m_chars[idx].bold : 0.0f;
    }

    CharProxy::FontProp& CharProxy::FontProp::operator=(FontId fid) noexcept {
        if (idx < owner.m_chars.size() && owner.m_chars[idx].font_id != fid) {
            owner.m_chars[idx].font_id = fid;
            owner.mark_layout_dirty();
        }
        return *this;
    }
    CharProxy::FontProp& CharProxy::FontProp::operator=(std::string_view font_name) noexcept {
        if (owner.m_pool) {
            const FontId fid = owner.m_pool->find_font(font_name);
            if (fid != kInvalidFontId) {
                return (*this = fid);
            }
        }
        return *this;
    }
    CharProxy::FontProp::operator FontId() const noexcept {
        return idx < owner.m_chars.size() ? owner.m_chars[idx].font_id : FontId { 0 };
    }

    // =========================================================================
    // Text
    // =========================================================================
    void Text::set_text(std::string_view utf8, const TextStyle& style) {
        const auto cps = GlyphPool::decode_utf8(utf8);
        const FontId fid = m_pool ? m_pool->find_font(style.font_name.view()) : FontId { 0 };
        const FontId safe_fid = (fid != kInvalidFontId) ? fid : FontId { 0 };

        m_chars.clear();
        m_chars.reserve(cps.size());
        for (char32_t cp : cps) {
            m_chars.push_back(TextChar {
                .color    = style.color,
                .data     = cp,
                .italic   = style.italic,
                .size     = style.font_size,
                .rotation = style.rotation,
                .padding  = style.padding,
                .bold     = style.bold,
                .font_id  = safe_fid
            });
        }
        m_line_height_scale = style.line_height_scale;
        m_layout_dirty = true;
    }

    void Text::set_position(glm::vec2 pos) noexcept {
        if (m_position != pos) {
            m_position = pos;
            m_transform_dirty = true;
        }
    }

    void Text::set_rotation(f32 deg) noexcept {
        if (m_rotation_deg != deg) {
            m_rotation_deg = deg;
            m_transform_dirty = true;
        }
    }

    void Text::set_scale(f32 s) noexcept {
        if (m_scale != s) {
            m_scale = s;
            m_transform_dirty = true;
        }
    }

    void Text::mark_attr_dirty(std::size_t char_idx) noexcept {
        if (m_layout_dirty || char_idx >= m_char_to_inst.size()) return;
        const i32 inst_idx = m_char_to_inst[char_idx];
        if (inst_idx < 0 || static_cast<std::size_t>(inst_idx) >= m_instances.size()) return;

        const auto& ch = m_chars[char_idx];
        auto& inst = m_instances[static_cast<std::size_t>(inst_idx)];
        inst.color = ch.color;
        inst.italic_shear = ch.italic;
        inst.rotation_rad = (ch.rotation + m_rotation_deg) * kDegToRad;
        inst.bold_weight = ch.bold;
    }

    void Text::sync() {
        if (!m_pool) return;
        const u64 cur_gen = m_pool->generation();
        if (m_layout_dirty || m_synced_generation != cur_gen) {
            rebuild_layout();
            m_synced_generation = cur_gen;
            m_layout_dirty = false;
            m_transform_dirty = false;
        } else if (m_transform_dirty) {
            apply_transform_to_instances();
            m_transform_dirty = false;
        }
    }

    void Text::rebuild_layout() {
        m_instances.clear();
        m_local_pos.clear();
        m_local_size.clear();
        m_char_to_inst.assign(m_chars.size(), -1);

        if (!m_pool || m_chars.empty()) return;

        m_instances.reserve(m_chars.size());
        m_local_pos.reserve(m_chars.size());
        m_local_size.reserve(m_chars.size());

        f32 pen_x = 0.0f;
        f32 pen_y = 0.0f;
        f32 line_max_size = m_chars.front().size;

        for (std::size_t i = 0; i < m_chars.size(); ++i) {
            const auto& ch = m_chars[i];
            if (ch.data == U'\r') continue;
            if (ch.data == U'\n') {
                pen_x = 0.0f;
                pen_y += line_max_size * m_line_height_scale;
                line_max_size = (i + 1 < m_chars.size()) ? m_chars[i + 1].size : ch.size;
                continue;
            }
            if (ch.data == U'\t') {
                pen_x += ch.size * 2.0f + ch.padding;
                continue;
            }

            line_max_size = std::max(line_max_size, ch.size);
            const ResolvedGlyph g = m_pool->resolve(ch.font_id, ch.data, ch.size);
            if (!g.valid) continue;

            if (g.drawable && g.width > 0.0f && g.height > 0.0f) {
                const glm::vec2 lpos { pen_x + g.bearing_x, pen_y - g.bearing_y };
                const glm::vec2 lsize { g.width, g.height };

                const auto inst_idx = static_cast<i32>(m_instances.size());
                m_char_to_inst[i] = inst_idx;
                m_local_pos.push_back(lpos);
                m_local_size.push_back(lsize);

                m_instances.push_back(DefaultGlyphInstance {
                    .pos          = lpos,
                    .size         = lsize,
                    .uv_or_em     = g.uv_or_em,
                    .color        = ch.color,
                    .rotation_rad = (ch.rotation + m_rotation_deg) * kDegToRad,
                    .italic_shear = ch.italic,
                    .resource_id  = g.resource_id,
                    .bold_weight  = ch.bold
                });
            }

            pen_x += g.advance + ch.padding;
        }

        apply_transform_to_instances();
    }

    void Text::apply_transform_to_instances() noexcept {
        const f32 rad = m_rotation_deg * kDegToRad;
        const bool has_rot = std::abs(rad) > 1e-5f;
        const f32 cos_r = has_rot ? std::cos(rad) : 1.0f;
        const f32 sin_r = has_rot ? std::sin(rad) : 0.0f;

        for (std::size_t i = 0; i < m_instances.size(); ++i) {
            const glm::vec2 lp = m_local_pos[i] * m_scale;
            const glm::vec2 ls = m_local_size[i] * m_scale;
            glm::vec2 wp = m_position;
            if (has_rot) {
                wp.x += lp.x * cos_r - lp.y * sin_r;
                wp.y += lp.x * sin_r + lp.y * cos_r;
            } else {
                wp += lp;
            }
            m_instances[i].pos = wp;
            m_instances[i].size = ls;
        }

        for (std::size_t ci = 0; ci < m_char_to_inst.size(); ++ci) {
            const i32 ii = m_char_to_inst[ci];
            if (ii >= 0 && static_cast<std::size_t>(ii) < m_instances.size()) {
                m_instances[static_cast<std::size_t>(ii)].rotation_rad =
                    (m_chars[ci].rotation + m_rotation_deg) * kDegToRad;
            }
        }
    }

    // =========================================================================
    // GlyphPool
    // =========================================================================
    bool GlyphPool::init(Device& device, UploadContext& upload_ctx, GlyphBackendKind kind, Reporter rep) {
        shutdown();
        m_device = &device;
        m_upload_ctx = &upload_ctx;
        m_storage = create_glyph_storage(kind);
        if (!m_storage) return false;
        if (!m_storage->init(device, upload_ctx, rep)) {
            m_storage.reset();
            return false;
        }
        ++m_pool_generation;
        return true;
    }

    void GlyphPool::shutdown() noexcept {
        if (m_storage) {
            m_storage->shutdown();
            m_storage.reset();
        }
        m_fonts.clear();
        m_font_map.clear();
        m_device = nullptr;
        m_upload_ctx = nullptr;
    }

    bool GlyphPool::switch_backend(GlyphBackendKind kind, Reporter rep) {
        if (!m_device || !m_upload_ctx) return false;
        if (m_storage && m_storage->kind() == kind) return true;

        auto next = create_glyph_storage(kind);
        if (!next || !next->init(*m_device, *m_upload_ctx, rep)) return false;

        for (const auto& f : m_fonts) {
            if (!next->register_font(f.id, f.bytes, rep)) {
                next->shutdown();
                return false;
            }
        }

        if (m_storage) {
            m_storage->shutdown();
        }
        m_storage = std::move(next);
        ++m_pool_generation;
        return true;
    }

    bool GlyphPool::add_font(alib0::stable_string_view name, alib0::IOContext& io, Reporter rep) {
        if (!m_storage) return false;
        if (m_font_map.contains(name.view())) return true;
        if (!io.is_open()) {
            rep.report(ErrorAve::InvalidArgument, "GlyphPool::add_font: IOContext is not open for font '{}'", name.view());
            return false;
        }
        auto raw_bytes = io.read_all_bytes(rep);
        if (!raw_bytes || raw_bytes->empty()) {
            rep.report(ErrorAve::InvalidArgument, "GlyphPool::add_font: empty font stream for '{}'", name.view());
            return false;
        }

        std::vector<u8> owned(raw_bytes->size());
        std::memcpy(owned.data(), raw_bytes->data(), raw_bytes->size());

        const auto fid = static_cast<FontId>(m_fonts.size());
        if (!m_storage->register_font(fid, owned, rep)) return false;

        m_font_map.emplace(name.view(), fid);
        m_fonts.push_back(RegisteredFont {
            .id    = fid,
            .name  = name,
            .bytes = std::move(owned)
        });
        return true;
    }

    FontId GlyphPool::find_font(std::string_view name) const noexcept {
        auto it = m_font_map.find(name);
        if (it != m_font_map.end()) return it->second;
        return m_fonts.empty() ? kInvalidFontId : FontId { 0 };
    }

    Text GlyphPool::load(std::string_view utf8, const TextStyle& style) {
        Text t(this, {}, style.line_height_scale);
        t.set_text(utf8, style);
        return t;
    }

    void GlyphPool::begin_frame() noexcept {
        if (m_storage) m_storage->begin_frame();
    }

    void GlyphPool::flush_uploads() {
        if (m_storage) m_storage->flush_uploads();
    }

    void GlyphPool::reset_cache() {
        if (m_storage) {
            m_storage->reset_cache();
            ++m_pool_generation;
        }
    }

    ResolvedGlyph GlyphPool::resolve(FontId font_id, char32_t codepoint, f32 font_size_px) {
        if (!m_storage) return {};
        return m_storage->resolve(font_id, codepoint, font_size_px);
    }

    char32_t GlyphPool::decode_utf8_first(std::string_view text) noexcept {
        if (text.empty()) return U'\0';
        const auto c = static_cast<u8>(text[0]);
        if (c < 0x80) {
            return c;
        }
        if ((c & 0xE0) == 0xC0 && text.size() >= 2) {
            return ((c & 0x1F) << 6) | (static_cast<u8>(text[1]) & 0x3F);
        }
        if ((c & 0xF0) == 0xE0 && text.size() >= 3) {
            return ((c & 0x0F) << 12)
                 | ((static_cast<u8>(text[1]) & 0x3F) << 6)
                 | (static_cast<u8>(text[2]) & 0x3F);
        }
        if ((c & 0xF8) == 0xF0 && text.size() >= 4) {
            return ((c & 0x07) << 18)
                 | ((static_cast<u8>(text[1]) & 0x3F) << 12)
                 | ((static_cast<u8>(text[2]) & 0x3F) << 6)
                 | (static_cast<u8>(text[3]) & 0x3F);
        }
        return U'?';
    }

    std::vector<char32_t> GlyphPool::decode_utf8(std::string_view text) {
        std::vector<char32_t> out;
        out.reserve(text.size());
        std::size_t i = 0;
        while (i < text.size()) {
            const auto c = static_cast<u8>(text[i]);
            if (c < 0x80) {
                out.push_back(c);
                ++i;
            } else if ((c & 0xE0) == 0xC0 && i + 1 < text.size()) {
                char32_t cp = ((c & 0x1F) << 6) | (static_cast<u8>(text[i + 1]) & 0x3F);
                out.push_back(cp);
                i += 2;
            } else if ((c & 0xF0) == 0xE0 && i + 2 < text.size()) {
                char32_t cp = ((c & 0x0F) << 12)
                            | ((static_cast<u8>(text[i + 1]) & 0x3F) << 6)
                            | (static_cast<u8>(text[i + 2]) & 0x3F);
                out.push_back(cp);
                i += 3;
            } else if ((c & 0xF8) == 0xF0 && i + 3 < text.size()) {
                char32_t cp = ((c & 0x07) << 18)
                            | ((static_cast<u8>(text[i + 1]) & 0x3F) << 12)
                            | ((static_cast<u8>(text[i + 2]) & 0x3F) << 6)
                            | (static_cast<u8>(text[i + 3]) & 0x3F);
                out.push_back(cp);
                i += 4;
            } else {
                out.push_back(U'?');
                ++i;
            }
        }
        return out;
    }

} // namespace ave0

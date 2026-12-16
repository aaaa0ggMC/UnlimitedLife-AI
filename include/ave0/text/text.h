#pragma once

#include <ave0/text/types.h>
#include <ave0/render/buffer_slice.h>
#include <ave0/render/upload_context.h>

#include <cstddef>
#include <cstring>
#include <span>
#include <string_view>
#include <vector>

namespace ave0 {

    class GlyphPool;
    class Text;

    /// 逐字编辑代理：写入排版字段自动标 LayoutDirty，仅改视觉字段 O(1) 原地更新实例
    class CharProxy {
    public:
        struct DataProp {
            Text& owner; std::size_t idx;
            DataProp& operator=(char32_t cp) noexcept;
            DataProp& operator=(char ascii) noexcept {
                return (*this = static_cast<char32_t>(static_cast<unsigned char>(ascii)));
            }
            DataProp& operator=(std::string_view utf8_char) noexcept;
            operator char32_t() const noexcept;
        };
        struct ColorProp {
            Text& owner; std::size_t idx;
            ColorProp& operator=(const glm::vec4& c) noexcept;
            operator glm::vec4() const noexcept;
        };
        struct ItalicProp {
            Text& owner; std::size_t idx;
            ItalicProp& operator=(f32 v) noexcept;
            ItalicProp& operator=(bool b) noexcept { return (*this = b ? 0.22f : 0.0f); }
            operator f32() const noexcept;
        };
        struct SizeProp {
            Text& owner; std::size_t idx;
            SizeProp& operator=(f32 v) noexcept;
            operator f32() const noexcept;
        };
        struct RotationProp {
            Text& owner; std::size_t idx;
            RotationProp& operator=(f32 deg) noexcept;
            operator f32() const noexcept;
        };
        struct PaddingProp {
            Text& owner; std::size_t idx;
            PaddingProp& operator=(f32 px) noexcept;
            operator f32() const noexcept;
        };
        struct BoldProp {
            Text& owner; std::size_t idx;
            BoldProp& operator=(f32 w) noexcept;
            operator f32() const noexcept;
        };
        struct FontProp {
            Text& owner; std::size_t idx;
            FontProp& operator=(FontId fid) noexcept;
            FontProp& operator=(std::string_view font_name) noexcept;
            operator FontId() const noexcept;
        };

        CharProxy(Text& owner, std::size_t index) noexcept
            : data { owner, index }
            , color { owner, index }
            , italic { owner, index }
            , size { owner, index }
            , rotation { owner, index }
            , padding { owner, index }
            , bold { owner, index }
            , font { owner, index } {}

        DataProp     data;
        ColorProp    color;
        ItalicProp   italic;
        SizeProp     size;
        RotationProp rotation;
        PaddingProp  padding;
        BoldProp     bold;
        FontProp     font;
    };

    /// 富功能可编辑文本对象：内部按 char32_t 持有字符与属性，支持三层脏标记与自定义/默认 Instance 写出
    class Text {
    public:
        Text() noexcept = default;
        Text(GlyphPool* pool, std::vector<TextChar> chars, f32 line_height_scale) noexcept
            : m_pool(pool)
            , m_chars(std::move(chars))
            , m_line_height_scale(line_height_scale)
            , m_layout_dirty(true) {}

        [[nodiscard]] inline std::size_t size() const noexcept { return m_chars.size(); }
        [[nodiscard]] inline bool empty() const noexcept { return m_chars.empty(); }

        [[nodiscard]] inline CharProxy operator[](std::size_t idx) noexcept { return CharProxy(*this, idx); }
        [[nodiscard]] inline const TextChar& at(std::size_t idx) const noexcept { return m_chars[idx]; }
        [[nodiscard]] inline TextChar& at_mut(std::size_t idx) noexcept { return m_chars[idx]; }

        void set_text(std::string_view utf8, const TextStyle& style);
        void set_position(glm::vec2 pos) noexcept;
        void set_position(f32 x, f32 y) noexcept { set_position({ x, y }); }
        void set_rotation(f32 deg) noexcept;
        void set_scale(f32 s) noexcept;

        [[nodiscard]] inline glm::vec2 position() const noexcept { return m_position; }
        [[nodiscard]] inline f32 rotation() const noexcept { return m_rotation_deg; }
        [[nodiscard]] inline f32 scale() const noexcept { return m_scale; }

        void sync();

        [[nodiscard]] inline std::span<const DefaultGlyphInstance> instances() const noexcept {
            return m_instances;
        }
        [[nodiscard]] inline u32 glyph_count() const noexcept {
            return static_cast<u32>(m_instances.size());
        }

        std::size_t write_to(const MappedSlice& slice) const noexcept {
            auto dst = slice.as<DefaultGlyphInstance>();
            const std::size_t n = std::min(dst.size(), m_instances.size());
            if (n > 0) std::memcpy(dst.data(), m_instances.data(), n * sizeof(DefaultGlyphInstance));
            return n;
        }

        template<class UserGlyph, class MapperFn>
        std::size_t write_custom(const MappedSlice& slice, MapperFn&& mapper) const {
            auto dst = slice.as<UserGlyph>();
            const std::size_t n = std::min(dst.size(), m_instances.size());
            for (std::size_t i = 0; i < n; ++i) {
                dst[i] = mapper(m_instances[i]);
            }
            return n;
        }

    private:
        friend class CharProxy;
        friend struct CharProxy::DataProp;
        friend struct CharProxy::ColorProp;
        friend struct CharProxy::ItalicProp;
        friend struct CharProxy::SizeProp;
        friend struct CharProxy::RotationProp;
        friend struct CharProxy::PaddingProp;
        friend struct CharProxy::BoldProp;
        friend struct CharProxy::FontProp;

        void mark_layout_dirty() noexcept { m_layout_dirty = true; }
        void mark_attr_dirty(std::size_t char_idx) noexcept;
        void rebuild_layout();
        void apply_transform_to_instances() noexcept;

        GlyphPool*                        m_pool { nullptr };
        std::vector<TextChar>             m_chars {};
        std::vector<i32>                  m_char_to_inst {};
        std::vector<glm::vec2>            m_local_pos {};
        std::vector<glm::vec2>            m_local_size {};
        std::vector<DefaultGlyphInstance> m_instances {};

        glm::vec2 m_position { 0.0f, 0.0f };
        f32       m_rotation_deg { 0.0f };
        f32       m_scale { 1.0f };
        f32       m_line_height_scale { 1.35f };

        u64  m_synced_generation { 0 };
        bool m_layout_dirty { true };
        bool m_transform_dirty { false };
    };

    /// 多 Text 合批提交器：把多个 Text 的 DefaultGlyphInstance 拼成一段连续 MappedSlice，1 次 Instanced Draw 绘制
    class TextBatch {
    public:
        void clear() noexcept { m_staged.clear(); }

        void push(Text& text) {
            text.sync();
            const auto insts = text.instances();
            m_staged.insert(m_staged.end(), insts.begin(), insts.end());
        }

        [[nodiscard]] inline u32 instance_count() const noexcept {
            return static_cast<u32>(m_staged.size());
        }

        [[nodiscard]] MappedSlice upload(MappedLinearArena& arena) const noexcept {
            if (m_staged.empty()) return {};
            auto slice = arena.allocate_n<DefaultGlyphInstance>(m_staged.size());
            if (!slice.valid()) return {};
            auto dst = slice.as<DefaultGlyphInstance>();
            std::memcpy(dst.data(), m_staged.data(), m_staged.size() * sizeof(DefaultGlyphInstance));
            return slice;
        }

    private:
        std::vector<DefaultGlyphInstance> m_staged {};
    };

} // namespace ave0

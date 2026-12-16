#pragma once

#include <alib0/storage/hash_map.h>
#include <alib0/storage/stable_string_view.h>
#include <ave0/error.h>
#include <ave0/profile.h>
#include <ave0/render/buffer_slice.h>
#include <ave0/render/upload_context.h>

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ave0 {

    // =========================================================================
    // 1. 四种可切换字形存储后端 & 默认 Instanced 顶点布局（64B，4 后端 100% 共享）
    // =========================================================================
    enum class GlyphBackendKind : u8 {
        BitmapAtlas     = 0, ///< FreeType 位图 + 多层 Texture2DArray + 热度重排
        FreeTypeSdf     = 1, ///< FreeType 原生 SDF + 多层 Texture2DArray
        FastEdtSdf      = 2, ///< FreeType 普通位图 + Felzenszwalb O(N) 精确 EDT SDF
        GpuVectorCurves = 3  ///< Slug 风格 GPU 解析二次贝塞尔曲线（零图集、零重排）
    };

    [[nodiscard]] inline constexpr alib0::stable_string_view glyph_backend_name(GlyphBackendKind k) noexcept {
        switch (k) {
            case GlyphBackendKind::BitmapAtlas:     return "Bitmap Atlas (Instanced)";
            case GlyphBackendKind::FreeTypeSdf:     return "FreeType SDF (Instanced)";
            case GlyphBackendKind::FastEdtSdf:      return "Fast EDT SDF (Instanced)";
            case GlyphBackendKind::GpuVectorCurves: return "GPU Vector Curves (Instanced)";
        }
        return "Unknown";
    }

    [[nodiscard]] inline constexpr alib0::stable_string_view glyph_backend_id(GlyphBackendKind k) noexcept {
        switch (k) {
            case GlyphBackendKind::BitmapAtlas:     return "ave0_bitmap_atlas";
            case GlyphBackendKind::FreeTypeSdf:     return "ave0_freetype_sdf";
            case GlyphBackendKind::FastEdtSdf:      return "ave0_fast_edt_sdf";
            case GlyphBackendKind::GpuVectorCurves: return "ave0_gpu_curves";
        }
        return "unknown";
    }

    /// 四种后端 100% 共享的 Per-Instance 顶点结构（64 bytes，直接适配 ave0::vertex_layout<DefaultGlyphInstance>().as_instance()）
    struct DefaultGlyphInstance {
        glm::vec2 pos { 0.0f, 0.0f };                  // loc 0: 字形左上角（屏幕/局部坐标）
        glm::vec2 size { 0.0f, 0.0f };                 // loc 1: 字形 Quad 宽高
        glm::vec4 uv_or_em { 0.0f, 0.0f, 1.0f, 1.0f }; // loc 2: Atlas/SDF=(u0,v0,u1,v1) | Curve=(em_min.xy, em_max.xy)
        glm::vec4 color { 1.0f, 1.0f, 1.0f, 1.0f };    // loc 3: 逐字 RGBA
        f32       rotation_rad { 0.0f };               // loc 4: 单字旋转角（弧度，绕字形中心旋转）
        f32       italic_shear { 0.0f };               // loc 5: 单字斜体错切系数
        u32       resource_id { 0 };                   // loc 6: Atlas/SDF=page_layer | Curve=header_idx
        f32       bold_weight { 0.0f };                // loc 7: 单字粗细调节（SDF 用，其余后端可用于自定义扩展）
    };
    static_assert(sizeof(DefaultGlyphInstance) == 64, "DefaultGlyphInstance must be 64 bytes");

    /// 默认着色器 PushConstants（用户可自带管线与 PushConstants，也可直接使用默认结构）
    struct DefaultTextPushConstants {
        glm::vec2 inv_viewport { 1.0f / 1600.0f, 1.0f / 1000.0f };
        glm::vec2 offset { 0.0f, 0.0f };
        f32       zoom { 1.0f };
        f32       param0 { 1.0f }; ///< Atlas: alpha_gamma | SDF: softness | Curve: alpha_gamma
        f32       param1 { 0.0f }; ///< SDF: outline_width | Curve: dual_axis (0/1)
        f32       param2 { 0.0f }; ///< SDF: outline_alpha
    };

    /// 默认着色器 SPIR-V 路径对（着色器与 GraphicsPass 由用户自行创建和绑定）
    struct DefaultTextShaderPaths {
        alib0::stable_string_view vert_spv;
        alib0::stable_string_view frag_spv;
    };

    [[nodiscard]] inline constexpr DefaultTextShaderPaths default_text_shaders_for(GlyphBackendKind k) noexcept {
        switch (k) {
            case GlyphBackendKind::BitmapAtlas:
                return { "assets/ave0/shaders/text/text-instanced-vert.spv",
                         "assets/ave0/shaders/text/text-instanced-atlas-frag.spv" };
            case GlyphBackendKind::FreeTypeSdf:
            case GlyphBackendKind::FastEdtSdf:
                return { "assets/ave0/shaders/text/text-instanced-vert.spv",
                         "assets/ave0/shaders/text/text-instanced-sdf-frag.spv" };
            case GlyphBackendKind::GpuVectorCurves:
                return { "assets/ave0/shaders/text/text-instanced-vert.spv",
                         "assets/ave0/shaders/text/text-instanced-curve-frag.spv" };
        }
        return {};
    }

    // =========================================================================
    // 2. 后端无关字形解析结果与存储统计
    // =========================================================================
    using FontId = u16;
    inline constexpr FontId kInvalidFontId = 0xFFFFu;

    struct ResolvedGlyph {
        bool      valid { false };
        bool      drawable { false };
        f32       bearing_x { 0.0f };
        f32       bearing_y { 0.0f };
        f32       width { 0.0f };
        f32       height { 0.0f };
        f32       advance { 0.0f };
        glm::vec4 uv_or_em { 0.0f, 0.0f, 1.0f, 1.0f };
        u32       resource_id { 0 };
    };

    struct GlyphStorageMetrics {
        u64 cached_glyphs { 0 };
        u64 cache_hits { 0 };
        u64 cache_misses { 0 };
        u64 repacks { 0 };
        u64 evicted_glyphs { 0 };
        u64 vram_bytes { 0 };
        f64 total_repack_ms { 0.0 };

        [[nodiscard]] inline f64 hit_rate_pct() const noexcept {
            const u64 total = cache_hits + cache_misses;
            return total > 0 ? (100.0 * static_cast<f64>(cache_hits) / static_cast<f64>(total)) : 100.0;
        }
    };

    /// 纯字形存储/上传后端接口（不持有 GraphicsPass、不录制渲染命令，持有 DeviceState shared_ptr）
    class IGlyphStorage {
    public:
        virtual ~IGlyphStorage() = default;

        [[nodiscard]] virtual GlyphBackendKind kind() const noexcept = 0;
        virtual bool init(RenderProfile& profile, Reporter rep) = 0;
        virtual void shutdown() noexcept = 0;

        virtual bool register_font(FontId id, std::string_view font_path, Reporter rep) = 0;
        virtual void begin_frame() noexcept = 0;
        [[nodiscard]] virtual ResolvedGlyph resolve(FontId font_id, char32_t codepoint, f32 font_size_px) = 0;
        virtual void flush_uploads() = 0;
        virtual void reset_cache() = 0;

        [[nodiscard]] virtual VkDescriptorSetLayout descriptor_set_layout() const noexcept = 0;
        [[nodiscard]] virtual VkDescriptorSet descriptor_set() const noexcept = 0;
        [[nodiscard]] virtual u64 generation() const noexcept = 0;
        [[nodiscard]] virtual GlyphStorageMetrics metrics() const noexcept = 0;
    };

    [[nodiscard]] std::unique_ptr<IGlyphStorage> create_glyph_storage(GlyphBackendKind kind);

    // =========================================================================
    // 3. TextStyle / TextChar / CharProxy / Text / GlyphPool / TextBatch
    // =========================================================================
    struct TextStyle {
        f32                       font_size { 24.0f };
        alib0::stable_string_view font_name { "default" };
        glm::vec4                 color { 0.95f, 0.96f, 0.98f, 1.0f };
        f32                       italic { 0.0f };     ///< 斜体错切（0.0=正常，0.20~0.28=常用斜体）
        f32                       rotation { 0.0f };   ///< 单字旋转角度（度）
        f32                       padding { 0.0f };    ///< 字间距增量（px，影响 CPU 排版）
        f32                       bold { 0.0f };       ///< 粗细增量（SDF 有效）
        f32                       line_height_scale { 1.35f };
    };

    struct TextChar {
        char32_t  data { U' ' };      ///< 定长 Unicode 码点（1 个中文 = 1 个 char32_t）
        glm::vec4 color { 1.0f, 1.0f, 1.0f, 1.0f };
        f32       italic { 0.0f };
        f32       size { 24.0f };
        f32       rotation { 0.0f };  ///< 旋转角度（度）
        f32       padding { 0.0f };
        f32       bold { 0.0f };
        FontId    font_id { 0 };
    };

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
            /// 支持直接赋单字 UTF-8 字符串，如 text[0].data = "中"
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

    /// 核心字形池：装配多字体 Font（stable_string_view 命名）、切换 4 种存储后端、构造 Text 对象
    class GlyphPool {
    public:
        GlyphPool() = default;
        ~GlyphPool() { shutdown(); }

        GlyphPool(const GlyphPool&) = delete;
        GlyphPool& operator=(const GlyphPool&) = delete;

        bool init(RenderProfile& profile, GlyphBackendKind kind = GlyphBackendKind::FastEdtSdf,
                  Reporter rep = Reporter::silent());
        void shutdown() noexcept;

        bool switch_backend(GlyphBackendKind kind, Reporter rep = Reporter::silent());

        /// 装配字体（字体名要求 stable_string_view，如字面量 "default" 或 Context::intern(...)）
        bool add_font(alib0::stable_string_view name, std::string_view ttf_path,
                      Reporter rep = Reporter::silent());

        [[nodiscard]] FontId find_font(std::string_view name) const noexcept;

        [[nodiscard]] Text load(std::string_view utf8, const TextStyle& style = {});

        void begin_frame() noexcept;
        void flush_uploads();
        void reset_cache();

        [[nodiscard]] ResolvedGlyph resolve(FontId font_id, char32_t codepoint, f32 font_size_px);

        [[nodiscard]] inline GlyphBackendKind backend_kind() const noexcept {
            return m_storage ? m_storage->kind() : GlyphBackendKind::FastEdtSdf;
        }
        [[nodiscard]] inline DefaultTextShaderPaths default_shaders() const noexcept {
            return default_text_shaders_for(backend_kind());
        }
        [[nodiscard]] inline VkDescriptorSetLayout descriptor_set_layout() const noexcept {
            return m_storage ? m_storage->descriptor_set_layout() : VK_NULL_HANDLE;
        }
        [[nodiscard]] inline VkDescriptorSet descriptor_set() const noexcept {
            return m_storage ? m_storage->descriptor_set() : VK_NULL_HANDLE;
        }
        [[nodiscard]] inline u64 generation() const noexcept {
            return m_pool_generation + (m_storage ? m_storage->generation() : 0);
        }
        [[nodiscard]] inline GlyphStorageMetrics metrics() const noexcept {
            return m_storage ? m_storage->metrics() : GlyphStorageMetrics {};
        }

        [[nodiscard]] static std::vector<char32_t> decode_utf8(std::string_view text);
        [[nodiscard]] static char32_t decode_utf8_first(std::string_view text) noexcept;

    private:
        struct RegisteredFont {
            FontId                    id { 0 };
            alib0::stable_string_view name {};
            std::string               path {};
        };

        RenderProfile*                                          m_profile { nullptr };
        std::unique_ptr<IGlyphStorage>                          m_storage {};
        std::vector<RegisteredFont>                             m_fonts {};
        alib0::HashMap<std::string_view, FontId>                m_font_map {};
        u64                                                     m_pool_generation { 1 };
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

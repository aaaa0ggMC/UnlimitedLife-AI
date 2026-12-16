#pragma once

#include <ave0/ave0.h>

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <alib0/storage/hash_map.h>
#include <vector>

namespace text_engine {

    // =========================================================================
    // 1. MappedSlice: 轻量包装 ave0::BufferSlice + CPU 映射指针，支持 .as<T>()
    // =========================================================================
    struct MappedSlice {
        ave0::BufferSlice gpu {};
        void*             cpu { nullptr };

        [[nodiscard]] inline constexpr bool valid() const noexcept {
            return gpu.valid() && cpu != nullptr;
        }

        template<class T>
        [[nodiscard]] inline std::span<T> as() const noexcept {
            if (!valid() || sizeof(T) == 0) return {};
            const std::size_t count = static_cast<std::size_t>(gpu.size) / sizeof(T);
            return std::span<T>(static_cast<T*>(cpu), count);
        }

        template<class T>
        [[nodiscard]] inline std::span<T> as(std::size_t count) const noexcept {
            auto full = as<T>();
            return full.first(std::min(count, full.size()));
        }
    };

    /// 支持 CPU 映射 + GPU BufferSlice 的线性帧缓冲分配器
    class MappedLinearArena {
    public:
        MappedLinearArena() noexcept = default;

        bool create(const ave0::Device& dev, VkDeviceSize capacity,
                    ave0::BufferUsageField usage = ave0::BufferUsage::Vertex,
                    alib0::Reporter rep = alib0::Reporter::silent()) {
            destroy();
            ave0::BufferCreateInfo bci {};
            bci.size = capacity;
            bci.usage = usage;
            bci.memory_usage = ave0::MemoryUsage::CpuToGpu;
            bci.persistent_map = true;
            if (!m_buffer.create(dev, bci, rep)) return false;
            m_arena = ave0::LinearBufferArena(m_buffer.handle(), capacity, 0);
            m_base_ptr = static_cast<std::byte*>(m_buffer.mapped_data());
            return m_base_ptr != nullptr;
        }

        void destroy() noexcept {
            m_buffer.destroy();
            m_arena = {};
            m_base_ptr = nullptr;
        }

        inline void reset() noexcept { m_arena.reset(); }

        [[nodiscard]] inline MappedSlice allocate(VkDeviceSize size, VkDeviceSize alignment = 16) noexcept {
            auto slice = m_arena.allocate(size, alignment);
            if (!slice.has_value() || !m_base_ptr) return {};
            return MappedSlice {
                .gpu = *slice,
                .cpu = m_base_ptr + slice->offset
            };
        }

        template<class T>
        [[nodiscard]] inline MappedSlice allocate_n(std::size_t count, VkDeviceSize alignment = alignof(T)) noexcept {
            return allocate(static_cast<VkDeviceSize>(count * sizeof(T)), alignment);
        }

        [[nodiscard]] inline bool valid() const noexcept { return m_buffer.valid() && m_base_ptr != nullptr; }
        [[nodiscard]] inline VkDeviceSize capacity() const noexcept { return m_arena.capacity(); }
        [[nodiscard]] inline VkDeviceSize used() const noexcept { return m_arena.used(); }

    private:
        ave0::Buffer            m_buffer {};
        ave0::LinearBufferArena m_arena {};
        std::byte*              m_base_ptr { nullptr };
    };

    // =========================================================================
    // 2. 四种统一后端枚举与 64B 对齐的默认 Instanced 顶点数据
    // =========================================================================
    enum class GlyphBackendKind : ave0::u8 {
        BitmapAtlas     = 0, ///< FreeType 位图 + 多层 Texture2DArray + 热度重排
        FreeTypeSdf     = 1, ///< FreeType 原生 SDF + 多层 Texture2DArray
        FastEdtSdf      = 2, ///< FreeType 普通位图 + Felzenszwalb O(N) 精确 EDT SDF
        GpuVectorCurves = 3  ///< Slug 风格 GPU 解析二次贝塞尔曲线（零图集、零重排）
    };

    [[nodiscard]] inline constexpr std::string_view backend_kind_name(GlyphBackendKind k) noexcept {
        switch (k) {
            case GlyphBackendKind::BitmapAtlas:     return "Bitmap Atlas (Instanced)";
            case GlyphBackendKind::FreeTypeSdf:     return "FreeType SDF (Instanced)";
            case GlyphBackendKind::FastEdtSdf:      return "Fast EDT SDF (Instanced)";
            case GlyphBackendKind::GpuVectorCurves: return "GPU Vector Curves (Instanced)";
        }
        return "Unknown";
    }

    [[nodiscard]] inline constexpr std::string_view backend_kind_id(GlyphBackendKind k) noexcept {
        switch (k) {
            case GlyphBackendKind::BitmapAtlas:     return "instanced_bitmap_atlas";
            case GlyphBackendKind::FreeTypeSdf:     return "instanced_freetype_sdf";
            case GlyphBackendKind::FastEdtSdf:      return "instanced_fast_edt_sdf";
            case GlyphBackendKind::GpuVectorCurves: return "instanced_gpu_curves";
        }
        return "unknown";
    }

    /// 四种后端 100% 共享的 Per-Instance 顶点结构（64 bytes，直接适配 ave0::vertex_layout<DefaultGlyphInstance>().as_instance()）
    struct DefaultGlyphInstance {
        glm::vec2 pos { 0.0f, 0.0f };               // loc 0: 字形左上角（屏幕/局部坐标）
        glm::vec2 size { 0.0f, 0.0f };              // loc 1: 字形 Quad 宽高
        glm::vec4 uv_or_em { 0.0f, 0.0f, 1.0f, 1.0f }; // loc 2: Atlas/SDF=(u0,v0,u1,v1) | Curve=(em_min.xy, em_max.xy)
        glm::vec4 color { 1.0f, 1.0f, 1.0f, 1.0f }; // loc 3: 逐字 RGBA
        ave0::f32 rotation_rad { 0.0f };            // loc 4: 单字旋转角（弧度，绕字形中心旋转）
        ave0::f32 italic_shear { 0.0f };            // loc 5: 单字斜体错切系数
        ave0::u32 resource_id { 0 };                // loc 6: Atlas/SDF=page_layer | Curve=header_idx
        ave0::f32 bold_weight { 0.0f };             // loc 7: 单字粗细调节（SDF 用，其余后端可用于自定义扩展）
    };
    static_assert(sizeof(DefaultGlyphInstance) == 64, "DefaultGlyphInstance must be 64 bytes");

    /// 默认着色器 PushConstants（用户可自带管线与 PushConstants，也可直接使用默认结构）
    struct DefaultTextPushConstants {
        glm::vec2 inv_viewport { 1.0f / 1600.0f, 1.0f / 1000.0f };
        glm::vec2 offset { 0.0f, 0.0f };   ///< 整体平移（pan 或 Text 偏移）
        ave0::f32 zoom { 1.0f };           ///< 整体缩放
        ave0::f32 param0 { 1.0f };         ///< Atlas: alpha_gamma | SDF: softness | Curve: alpha_gamma
        ave0::f32 param1 { 0.0f };         ///< SDF: outline_width | Curve: dual_axis (0/1)
        ave0::f32 param2 { 0.0f };         ///< 保留/扩展（如 SDF 描边透明度）
    };

    /// 默认着色器路径对（用户自行创建 GraphicsPass 并绑定，引擎不接管渲染管线）
    struct DefaultShaderPaths {
        std::string_view vert_spv;
        std::string_view frag_spv;
    };

    [[nodiscard]] inline constexpr DefaultShaderPaths default_shaders_for(GlyphBackendKind k) noexcept {
        switch (k) {
            case GlyphBackendKind::BitmapAtlas:
                return { "assets/text-rendering/shaders/text-instanced-vert.spv",
                         "assets/text-rendering/shaders/text-instanced-atlas-frag.spv" };
            case GlyphBackendKind::FreeTypeSdf:
            case GlyphBackendKind::FastEdtSdf:
                return { "assets/text-rendering/shaders/text-instanced-vert.spv",
                         "assets/text-rendering/shaders/text-instanced-sdf-frag.spv" };
            case GlyphBackendKind::GpuVectorCurves:
                return { "assets/text-rendering/shaders/text-instanced-vert.spv",
                         "assets/text-rendering/shaders/text-instanced-curve-frag.spv" };
        }
        return {};
    }

    // =========================================================================
    // 3. 后端无关的字形解析结果与存储统计
    // =========================================================================
    using FontId = ave0::u16;
    inline constexpr FontId kInvalidFontId = 0xFFFFu;

    struct ResolvedGlyph {
        bool      valid { false };
        bool      drawable { false }; ///< 空格/控制符为 false，仅贡献 advance
        ave0::f32 bearing_x { 0.0f }; ///< 相对基线左偏（已按请求字号缩放）
        ave0::f32 bearing_y { 0.0f }; ///< 相对基线上偏（已按请求字号缩放）
        ave0::f32 width { 0.0f };     ///< 渲染 Quad 宽（已按请求字号缩放）
        ave0::f32 height { 0.0f };    ///< 渲染 Quad 高（已按请求字号缩放）
        ave0::f32 advance { 0.0f };   ///< 水平步进（已按请求字号缩放）
        glm::vec4 uv_or_em { 0.0f, 0.0f, 1.0f, 1.0f };
        ave0::u32 resource_id { 0 };
    };

    struct StorageMetrics {
        ave0::u64 cached_glyphs { 0 };
        ave0::u64 cache_hits { 0 };
        ave0::u64 cache_misses { 0 };
        ave0::u64 repacks { 0 };
        ave0::u64 evicted_glyphs { 0 };
        ave0::u64 vram_bytes { 0 };
        ave0::f64 total_repack_ms { 0.0 };

        [[nodiscard]] inline ave0::f64 hit_rate_pct() const noexcept {
            const auto total = cache_hits + cache_misses;
            return total > 0 ? (100.0 * static_cast<ave0::f64>(cache_hits) / static_cast<ave0::f64>(total)) : 100.0;
        }
    };

    /// 纯字形存储/上传后端接口（不持有 GraphicsPass、不写渲染命令）
    class IGlyphStorage {
    public:
        virtual ~IGlyphStorage() = default;

        [[nodiscard]] virtual GlyphBackendKind kind() const noexcept = 0;
        virtual bool init(ave0::RenderProfile& profile, alib0::Reporter rep) = 0;
        virtual void shutdown() noexcept = 0;

        virtual bool register_font(FontId id, std::string_view font_path, alib0::Reporter rep) = 0;
        virtual void begin_frame() noexcept = 0;
        [[nodiscard]] virtual ResolvedGlyph resolve(FontId font_id, char32_t codepoint, ave0::f32 font_size_px) = 0;
        virtual void flush_uploads() = 0;
        virtual void reset_cache() = 0;

        [[nodiscard]] virtual VkDescriptorSetLayout descriptor_set_layout() const noexcept = 0;
        [[nodiscard]] virtual VkDescriptorSet descriptor_set() const noexcept = 0;
        [[nodiscard]] virtual ave0::u64 generation() const noexcept = 0;
        [[nodiscard]] virtual StorageMetrics metrics() const noexcept = 0;
    };

    [[nodiscard]] std::unique_ptr<IGlyphStorage> create_glyph_storage(GlyphBackendKind kind);

    // =========================================================================
    // 4. TextStyle / TextChar / CharProxy / Text / GlyphPool / TextBatch
    // =========================================================================
    struct TextStyle {
        ave0::f32        font_size { 24.0f };
        std::string_view font_name { "default" };
        glm::vec4        color { 0.95f, 0.96f, 0.98f, 1.0f };
        ave0::f32        italic { 0.0f };     ///< 斜体错切（0.0=正常，0.20~0.28=常用斜体）
        ave0::f32        rotation { 0.0f };   ///< 单字旋转角度（度，degrees）
        ave0::f32        padding { 0.0f };    ///< 字间距增量（px，影响 CPU 排版）
        ave0::f32        bold { 0.0f };       ///< 粗细增量（SDF 有效）
        ave0::f32        line_height_scale { 1.35f };
    };

    struct TextChar {
        char32_t  data { U' ' };
        glm::vec4 color { 1.0f, 1.0f, 1.0f, 1.0f };
        ave0::f32 italic { 0.0f };    ///< 错切系数
        ave0::f32 size { 24.0f };     ///< 字号（px）
        ave0::f32 rotation { 0.0f };  ///< 旋转角度（度）
        ave0::f32 padding { 0.0f };   ///< 额外字间距（px）
        ave0::f32 bold { 0.0f };      ///< 粗细权重
        FontId    font_id { 0 };
    };

    class GlyphPool;
    class Text;

    /// 逐字编辑代理：写入影响排版的字段自动标 LayoutDirty，仅改视觉字段只标 AttrDirty（O(1) 局部更新）
    class CharProxy {
    public:
        // 属性访问器（通过轻量子代理实现 text[i].color = ... / text[i].data = U'a' 语法）
        struct DataProp {
            Text& owner; std::size_t idx;
            DataProp& operator=(char32_t cp) noexcept;
            DataProp& operator=(char ascii) noexcept { return (*this = static_cast<char32_t>(static_cast<unsigned char>(ascii))); }
            operator char32_t() const noexcept;
        };
        struct ColorProp {
            Text& owner; std::size_t idx;
            ColorProp& operator=(const glm::vec4& c) noexcept;
            operator glm::vec4() const noexcept;
        };
        struct ItalicProp {
            Text& owner; std::size_t idx;
            ItalicProp& operator=(ave0::f32 v) noexcept;
            ItalicProp& operator=(bool b) noexcept { return (*this = b ? 0.22f : 0.0f); }
            operator ave0::f32() const noexcept;
        };
        struct SizeProp {
            Text& owner; std::size_t idx;
            SizeProp& operator=(ave0::f32 v) noexcept;
            operator ave0::f32() const noexcept;
        };
        struct RotationProp {
            Text& owner; std::size_t idx;
            RotationProp& operator=(ave0::f32 deg) noexcept;
            operator ave0::f32() const noexcept;
        };
        struct PaddingProp {
            Text& owner; std::size_t idx;
            PaddingProp& operator=(ave0::f32 px) noexcept;
            operator ave0::f32() const noexcept;
        };
        struct BoldProp {
            Text& owner; std::size_t idx;
            BoldProp& operator=(ave0::f32 w) noexcept;
            operator ave0::f32() const noexcept;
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

    /// 富功能可编辑文本对象：支持逐字修改 + 三层脏标记 + 自定义/默认 Instance 输出
    class Text {
    public:
        Text() noexcept = default;
        Text(GlyphPool* pool, std::vector<TextChar> chars, ave0::f32 line_height_scale) noexcept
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
        void set_position(ave0::f32 x, ave0::f32 y) noexcept { set_position({ x, y }); }
        void set_rotation(ave0::f32 deg) noexcept;
        void set_scale(ave0::f32 s) noexcept;

        [[nodiscard]] inline glm::vec2 position() const noexcept { return m_position; }
        [[nodiscard]] inline ave0::f32 rotation() const noexcept { return m_rotation_deg; }
        [[nodiscard]] inline ave0::f32 scale() const noexcept { return m_scale; }

        /// 同步内部 DefaultGlyphInstance（仅在脏或 Atlas 重排代次变化时执行工作）
        void sync();

        [[nodiscard]] inline std::span<const DefaultGlyphInstance> instances() const noexcept {
            return m_instances;
        }
        [[nodiscard]] inline ave0::u32 glyph_count() const noexcept {
            return static_cast<ave0::u32>(m_instances.size());
        }

        /// 将默认实例写入 MappedSlice（底层直接通过 slice.as<DefaultGlyphInstance>() 写入）
        std::size_t write_to(const MappedSlice& slice) const noexcept {
            auto dst = slice.as<DefaultGlyphInstance>();
            const std::size_t n = std::min(dst.size(), m_instances.size());
            if (n > 0) std::memcpy(dst.data(), m_instances.data(), n * sizeof(DefaultGlyphInstance));
            return n;
        }

        /// 允许用户自带精简顶点结构：通过 slice.as<UserGlyph>() + mapper 写出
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
        std::vector<ave0::i32>            m_char_to_inst {}; ///< char 索引 -> m_instances 索引（不可绘制字符为 -1）
        std::vector<glm::vec2>            m_local_pos {};    ///< 未经整体 position/rotation/scale 的局部字形位置
        std::vector<glm::vec2>            m_local_size {};
        std::vector<DefaultGlyphInstance> m_instances {};

        glm::vec2 m_position { 0.0f, 0.0f };
        ave0::f32 m_rotation_deg { 0.0f };
        ave0::f32 m_scale { 1.0f };
        ave0::f32 m_line_height_scale { 1.35f };

        ave0::u64 m_synced_generation { 0 };
        bool      m_layout_dirty { true };
        bool      m_transform_dirty { false };
    };

    /// 核心字形池：管理多字体 Font、后端切换、上传同步与 Text 构造
    class GlyphPool {
    public:
        GlyphPool() = default;
        ~GlyphPool() { shutdown(); }

        GlyphPool(const GlyphPool&) = delete;
        GlyphPool& operator=(const GlyphPool&) = delete;

        bool init(ave0::RenderProfile& profile, GlyphBackendKind kind,
                  alib0::Reporter rep = alib0::Reporter::silent());
        void shutdown() noexcept;

        /// 切换底层 4 种后端（自动重新注册已装配的全部字体，并递增 generation 使现存 Text 自动刷新）
        bool switch_backend(GlyphBackendKind kind, alib0::Reporter rep = alib0::Reporter::silent());

        /// 装配字体（支持多字体并存，如 "default" / "bold" / "mono"）
        bool add_font(std::string name, std::string ttf_path,
                      alib0::Reporter rep = alib0::Reporter::silent());

        [[nodiscard]] FontId find_font(std::string_view name) const noexcept;

        /// 构造富功能 Text 对象
        [[nodiscard]] Text load(std::string_view utf8, const TextStyle& style = {});

        void begin_frame() noexcept;
        void flush_uploads();
        void reset_cache();

        [[nodiscard]] ResolvedGlyph resolve(FontId font_id, char32_t codepoint, ave0::f32 font_size_px);

        [[nodiscard]] inline GlyphBackendKind backend_kind() const noexcept {
            return m_storage ? m_storage->kind() : GlyphBackendKind::FastEdtSdf;
        }
        [[nodiscard]] inline DefaultShaderPaths default_shaders() const noexcept {
            return default_shaders_for(backend_kind());
        }
        [[nodiscard]] inline VkDescriptorSetLayout descriptor_set_layout() const noexcept {
            return m_storage ? m_storage->descriptor_set_layout() : VK_NULL_HANDLE;
        }
        [[nodiscard]] inline VkDescriptorSet descriptor_set() const noexcept {
            return m_storage ? m_storage->descriptor_set() : VK_NULL_HANDLE;
        }
        [[nodiscard]] inline ave0::u64 generation() const noexcept {
            return m_pool_generation + (m_storage ? m_storage->generation() : 0);
        }
        [[nodiscard]] inline StorageMetrics metrics() const noexcept {
            return m_storage ? m_storage->metrics() : StorageMetrics {};
        }

        /// UTF-8 解码工具
        [[nodiscard]] static std::vector<char32_t> decode_utf8(std::string_view text);

    private:
        struct RegisteredFont {
            FontId      id { 0 };
            std::string name {};
            std::string path {};
        };

        ave0::RenderProfile*                      m_profile { nullptr };
        std::unique_ptr<IGlyphStorage>            m_storage {};
        std::vector<RegisteredFont>               m_fonts {};
        alib0::HashMap<std::string, FontId>       m_font_map {};
        ave0::u64                                 m_pool_generation { 1 };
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

        [[nodiscard]] inline ave0::u32 instance_count() const noexcept {
            return static_cast<ave0::u32>(m_staged.size());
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

} // namespace text_engine

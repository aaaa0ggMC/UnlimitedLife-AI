#pragma once

#include <alib0/storage/stable_string_view.h>
#include <ave0/error.h>
#include <ave0/profile.h>

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace ave0 {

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

    /// 四种后端 100% 共享的 Per-Instance 顶点结构（64 bytes，32B 对齐，直接适配 ave0::vertex_layout<DefaultGlyphInstance>().as_instance()）
    struct alignas(32) DefaultGlyphInstance {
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
        virtual bool init(Device& device, UploadContext& upload_ctx, Reporter rep) = 0;
        inline bool init(RenderProfile& profile, Reporter rep) {
            return init(profile.device(), profile.upload_context(), rep);
        }
        virtual void shutdown() noexcept = 0;

        virtual bool register_font(FontId id, std::span<const u8> font_bytes, Reporter rep) = 0;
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

    struct TextStyle {
        f32                       font_size { 24.0f };
        alib0::stable_string_view font_name { "default" };
        glm::vec4                 color { 0.95f, 0.96f, 0.98f, 1.0f };
        f32                       italic { 0.0f };
        f32                       rotation { 0.0f };
        f32                       padding { 0.0f };
        f32                       bold { 0.0f };
        f32                       line_height_scale { 1.35f };
    };

    struct alignas(32) TextChar {
        glm::vec4 color     { 1.0f, 1.0f, 1.0f, 1.0f }; // 16B
        glm::vec4 user_data { 0.0f, 0.0f, 0.0f, 0.0f }; // 16B: 预留给霓虹/描边/自定义特效
        char32_t  data      { U' ' };                   // 4B
        f32       italic    { 0.0f };                   // 4B
        f32       size      { 24.0f };                  // 4B
        f32       rotation  { 0.0f };                   // 4B
        f32       padding   { 0.0f };                   // 4B
        f32       bold      { 0.0f };                   // 4B
        u32       user_flags { 0 };                     // 4B: 预留自定义标志位
        FontId    font_id   { 0 };                      // 2B (+2B tail pad -> 64B = 2x32B)
    };
    static_assert(sizeof(TextChar) == 64 && alignof(TextChar) == 32, "TextChar must be 64 bytes and 32-byte aligned");

} // namespace ave0

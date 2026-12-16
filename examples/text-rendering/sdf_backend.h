#pragma once

#include "atlas_backend.h"

#include <array>
#include <cstdint>
#include <string>
#include <alib0/storage/hash_map.h>
#include <vector>

namespace text_playground {

    struct SdfPushConstants {
        glm::vec2 inv_viewport;
        ave0::f32 edge_threshold;
        ave0::f32 outline_width;
        glm::vec4 outline_color;
        ave0::f32 softness;
        ave0::f32 pad0;
        ave0::f32 pad1;
        ave0::f32 pad2;
    };

    /// 2 号后端：FreeType2 原生 SDF 多页 Texture2DArray（字号无关缓存 + GPU 零重排粗体/描边/斜体）
    class FreeTypeSdfRenderer final : public ITextRenderer {
    public:
        FreeTypeSdfRenderer() = default;
        ~FreeTypeSdfRenderer() override { shutdown(); }

        [[nodiscard]] auto id() const noexcept -> std::string_view override {
            return "freetype_multipage_sdf";
        }

        [[nodiscard]] auto name() const noexcept -> std::string_view override {
            return "FreeType2 Multi-Page SDF (Size-Independent + GPU Style)";
        }

        [[nodiscard]] auto description() const noexcept -> std::string_view override {
            return "Single-channel SDF packed into multi-layer R8 Texture2DArray; "
                   "size-independent cache key (codepoint only) + zero-repack GPU Bold / Outline / Italic.";
        }

        [[nodiscard]] auto setup(ave0::RenderProfile& profile, bool enable_imgui_preview, alib0::Reporter rep) -> bool override;
        auto shutdown() -> void override;
        auto on_ui() -> void override;
        auto pre_render(const TextRenderContext& ctx) -> bool override;
        auto render(const TextRenderContext& ctx) -> void override;
        auto reset_for_benchmark() -> void override;
        [[nodiscard]] auto collect_metrics() const -> BackendPerfMetrics override;

    private:
        struct DirtyRect {
            ave0::u32 layer;
            ave0::u16 x;
            ave0::u16 y;
            ave0::u16 w;
            ave0::u16 h;
        };

        [[nodiscard]] auto init_freetype(alib0::Reporter rep) -> bool;
        [[nodiscard]] auto init_pipeline(alib0::Reporter rep) -> bool;
        [[nodiscard]] auto rebuild_atlas_resources(alib0::Reporter rep) -> bool;
        auto destroy_atlas_resources() noexcept -> void;

        [[nodiscard]] auto rasterize_sdf_glyph(
            ave0::u32 codepoint,
            std::vector<ave0::u8>& out_bitmap,
            ave0::u16& out_w,
            ave0::u16& out_h,
            ave0::f32& out_bx,
            ave0::f32& out_by,
            ave0::f32& out_adv
        ) -> bool;

        [[nodiscard]] auto get_or_load_glyph(ave0::u32 codepoint, bool allow_repack = true) -> GlyphEntry*;
        auto repack_by_heat() -> void;
        auto upload_dirty_regions() -> void;
        auto upload_all_pages() -> void;

        ave0::RenderProfile* m_profile { nullptr };
        bool m_enable_imgui_preview { true };

        FT_Library m_ft_lib { nullptr };
        FT_Face m_ft_face { nullptr };
        std::string m_font_path { "assets/test_data/wqy-microhei.ttf" };

        // SDF 烘焙基准字号与图集配置（改变字号渲染时无需重烘焙；1024x1024x4 = 4 MiB 可容纳约 1400 个独立汉字）
        ave0::u16 m_bake_size_px { 36 };
        ave0::u32 m_page_size { 1024 };
        ave0::u32 m_max_pages { 4 };
        ave0::u32 m_padding { 2 };
        ave0::f32 m_keep_ratio { 0.65f };

        // GPU 实时样式参数（全部零重排、零重新光栅化！）
        ave0::f32 m_bold_weight { 0.0f };    // 0.0 = 正常；0.08 = 粗体；-0.06 = 细体
        ave0::f32 m_italic_shear { 0.0f };   // 0.0 = 正常；0.22 = 斜体（顶点错切）
        ave0::f32 m_outline_width { 0.0f };  // > 0 时开启 GPU 描边
        std::array<ave0::f32, 4> m_outline_color { 0.05f, 0.07f, 0.12f, 1.0f };
        ave0::f32 m_softness { 0.0f };

        bool m_pending_atlas_rebuild { false };
        bool m_pending_heat_repack { false };
        int m_preview_page { 0 };

        // 字号无关缓存：Key 仅为 Unicode codepoint！
        std::vector<AtlasPage> m_pages {};
        alib0::HashMap<ave0::u32, GlyphEntry> m_cache {};
        std::vector<DirtyRect> m_dirty_rects {};
        bool m_full_upload_pending { false };
        ave0::u64 m_frame_counter { 0 };

        // Vulkan 渲染资源
        ave0::GraphicsPass m_pass {};
        ave0::Sampler m_sampler {};
        ave0::Image m_atlas_image {};
        ave0::ImageView m_atlas_array_view {};
        VkDescriptorSet m_atlas_ds { VK_NULL_HANDLE };

        std::vector<VkImageView> m_preview_views {};
        std::vector<VkDescriptorSet> m_preview_ds {};

        ave0::Buffer m_vertex_buffer {};
        ave0::usize m_vertex_capacity { 0 };
        std::vector<TextVertex> m_vertices {};

        // 统计信息
        ave0::u64 m_stat_hits { 0 };
        ave0::u64 m_stat_misses { 0 };
        ave0::u64 m_stat_repacks { 0 };
        ave0::u64 m_stat_evicted { 0 };
        ave0::f64 m_stat_last_repack_ms { 0.0 };
        ave0::f64 m_stat_total_repack_ms { 0.0 };
        ave0::f64 m_stat_last_layout_ms { 0.0 };
        ave0::f64 m_stat_total_layout_ms { 0.0 };
        ave0::u64 m_stat_layout_frames { 0 };
        ave0::u32 m_stat_last_quads { 0 };
    };

} // namespace text_playground

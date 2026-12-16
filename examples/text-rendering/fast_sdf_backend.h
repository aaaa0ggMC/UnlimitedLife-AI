#pragma once

#include "sdf_backend.h"

namespace text_playground {

    /// 3 号后端（3A）：FreeType 普通快速位图 + Felzenszwalb O(N) 精确欧氏距离变换（EDT）生成 SDF
    /// 保留 SDF 的字号无关与 GPU 零重排粗体/描边/斜体，同时将首次生僻字烘焙提速数十倍
    class FastEdtSdfRenderer final : public ITextRenderer {
    public:
        FastEdtSdfRenderer() = default;
        ~FastEdtSdfRenderer() override { shutdown(); }

        [[nodiscard]] auto id() const noexcept -> std::string_view override {
            return "fast_edt_sdf";
        }

        [[nodiscard]] auto name() const noexcept -> std::string_view override {
            return "Fast EDT SDF (Bitmap -> O(N) Exact EDT + GPU Style)";
        }

        [[nodiscard]] auto description() const noexcept -> std::string_view override {
            return "Rasterizes normal bitmap via FreeType then runs linear-time Felzenszwalb exact EDT on CPU; "
                   "size-independent + GPU Bold/Outline/Italic with ~50x faster cold glyph baking than FT_RENDER_MODE_SDF.";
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

        [[nodiscard]] auto rasterize_edt_sdf_glyph(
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

        ave0::u16 m_bake_size_px { 36 };
        ave0::u16 m_sdf_spread { 6 };
        ave0::u32 m_page_size { 1024 };
        ave0::u32 m_max_pages { 4 };
        ave0::u32 m_padding { 2 };
        ave0::f32 m_keep_ratio { 0.65f };

        // GPU 实时样式参数
        ave0::f32 m_bold_weight { 0.0f };
        ave0::f32 m_italic_shear { 0.0f };
        ave0::f32 m_outline_width { 0.0f };
        std::array<ave0::f32, 4> m_outline_color { 0.05f, 0.07f, 0.12f, 1.0f };
        ave0::f32 m_softness { 0.0f };

        bool m_pending_atlas_rebuild { false };
        bool m_pending_heat_repack { false };
        int m_preview_page { 0 };

        // 复用的 EDT 临时工作缓冲（避免每字重复堆分配）
        std::vector<ave0::f32> m_edt_grid_out {};
        std::vector<ave0::f32> m_edt_grid_in {};
        std::vector<ave0::f32> m_edt_f {};
        std::vector<ave0::f32> m_edt_d {};
        std::vector<ave0::f32> m_edt_z {};
        std::vector<int> m_edt_v {};

        std::vector<AtlasPage> m_pages {};
        std::unordered_map<ave0::u32, GlyphEntry> m_cache {};
        std::vector<DirtyRect> m_dirty_rects {};
        bool m_full_upload_pending { false };
        ave0::u64 m_frame_counter { 0 };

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

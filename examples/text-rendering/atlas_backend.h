#pragma once

#include "renderer_backend.h"

#include <ave0/ave0.h>
#include <ave0/extra/imgui.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

#include <stb/stb_rect_pack.h>

#include <cstdint>
#include <string>
#include <alib0/storage/hash_map.h>
#include <vector>

namespace text_playground {

    struct GlyphKey {
        ave0::u32 codepoint { 0 };
        ave0::u16 pixel_size { 0 };
        ave0::u8  flags { 0 }; // bit 0: bold, bit 1: italic, bit 2: hinting

        [[nodiscard]] constexpr bool operator==(const GlyphKey&) const noexcept = default;
    };

    struct GlyphKeyHash {
        [[nodiscard]] std::size_t operator()(const GlyphKey& k) const noexcept {
            const std::uint64_t packed =
                (static_cast<std::uint64_t>(k.codepoint) << 24) |
                (static_cast<std::uint64_t>(k.pixel_size) << 8) |
                static_cast<std::uint64_t>(k.flags);
            return std::hash<std::uint64_t>{}(packed);
        }
    };

    struct GlyphEntry {
        ave0::u32 page_layer { 0 };
        ave0::u16 x { 0 };
        ave0::u16 y { 0 };
        ave0::u16 w { 0 };
        ave0::u16 h { 0 };
        ave0::f32 bearing_x { 0.0f };
        ave0::f32 bearing_y { 0.0f };
        ave0::f32 advance { 0.0f };
        ave0::u64 use_count { 0 };
        ave0::u64 last_used_frame { 0 };
        bool has_bitmap { false };
    };

    struct AtlasPage {
        stbrp_context rp_ctx {};
        std::vector<stbrp_node> rp_nodes {};
        std::vector<ave0::u8> cpu_pixels {};
        ave0::u64 used_pixels { 0 };
        bool dirty { false };
    };

    struct TextVertex {
        glm::vec2 pos;
        glm::vec2 uv;
        ave0::f32 layer;
        glm::vec4 color;
    };

    struct TextPushConstants {
        glm::vec2 inv_viewport;
        ave0::f32 alpha_gamma;
        ave0::f32 pad;
    };

    /// 1 号后端：FreeType2 + stb_rect_pack 多页 Texture2DArray + 热度置顶重排
    class FreeTypeAtlasRenderer final : public ITextRenderer {
    public:
        FreeTypeAtlasRenderer() = default;
        ~FreeTypeAtlasRenderer() override { shutdown(); }

        [[nodiscard]] auto id() const noexcept -> std::string_view override {
            return "freetype_multipage_atlas";
        }

        [[nodiscard]] auto name() const noexcept -> std::string_view override {
            return "FreeType2 Multi-Page Atlas (Skyline + Heat Repack)";
        }

        [[nodiscard]] auto description() const noexcept -> std::string_view override {
            return "Dynamic multi-layer R8 Texture2DArray packed by stb_rect_pack; "
                   "stacks pages before eviction, then repacks hot glyphs into front pages.";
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

        [[nodiscard]] auto rasterize_glyph(
            const GlyphKey& key,
            std::vector<ave0::u8>& out_bitmap,
            ave0::u16& out_w,
            ave0::u16& out_h,
            ave0::f32& out_bx,
            ave0::f32& out_by,
            ave0::f32& out_adv
        ) -> bool;

        [[nodiscard]] auto get_or_load_glyph(const GlyphKey& key, bool allow_repack = true) -> GlyphEntry*;
        auto repack_by_heat(const GlyphKey* must_keep = nullptr) -> void;
        auto upload_dirty_regions() -> void;
        auto upload_all_pages() -> void;
        auto inject_cjk_stress_batch(ave0::u32 count, ave0::u16 pixel_size) -> void;

        ave0::RenderProfile* m_profile { nullptr };
        bool m_enable_imgui_preview { true };

        // FreeType2
        FT_Library m_ft_lib { nullptr };
        FT_Face m_ft_face { nullptr };
        std::string m_font_path { "assets/test_data/wqy-microhei.ttf" };

        // 可调实验参数
        ave0::u32 m_page_size { 512 };
        ave0::u32 m_max_pages { 4 };
        ave0::u32 m_padding { 2 };
        ave0::f32 m_alpha_gamma { 1.0f };
        ave0::f32 m_keep_ratio { 0.65f };
        bool m_bold { false };
        bool m_italic { false };
        bool m_hinting { true };
        bool m_linear_filter { true };
        bool m_pending_atlas_rebuild { false };
        bool m_pending_heat_repack { false };
        ave0::u32 m_pending_stress_count { 0 };
        int m_preview_page { 0 };

        // 图集与缓存状态
        std::vector<AtlasPage> m_pages {};
        alib0::HashMap<GlyphKey, GlyphEntry, GlyphKeyHash> m_cache {};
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

        // 实时性能与淘汰统计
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

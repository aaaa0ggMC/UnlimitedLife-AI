#pragma once

#include "renderer_backend.h"

#include <ave0/ave0.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

#include <array>
#include <cstdint>
#include <string>
#include <alib0/storage/hash_map.h>
#include <vector>

namespace text_playground {

    struct CurveVertex {
        glm::vec2 pos;
        glm::vec2 em_coord;
        ave0::u32 glyph_idx;
        glm::vec4 color;
    };

    struct CurvePushConstants {
        glm::vec2 inv_viewport;
        ave0::u32 dual_axis;
        ave0::f32 alpha_gamma;
    };

    struct alignas(16) GpuCurveData {
        glm::vec4 p01; // xy = p0, zw = p1
        glm::vec4 p2;  // xy = p2, zw = 0
    };

    struct alignas(16) GpuGlyphHeader {
        glm::vec4 bbox; // xy = min_em, zw = max_em
        std::array<glm::uvec2, 8> h_bands {};
        std::array<glm::uvec2, 8> v_bands {};
    };

    /// 4 号后端（3B）：GPU 二次贝塞尔曲线解析求值（Slug 路线，零纹理图集、零距离场烘焙、任意放大绝对锐利）
    class GpuCurveRenderer final : public ITextRenderer {
    public:
        GpuCurveRenderer() = default;
        ~GpuCurveRenderer() override { shutdown(); }

        [[nodiscard]] auto id() const noexcept -> std::string_view override {
            return "gpu_vector_curves";
        }

        [[nodiscard]] auto name() const noexcept -> std::string_view override {
            return "GPU Vector Curves (Slug-style 8-Band Bezier)";
        }

        [[nodiscard]] auto description() const noexcept -> std::string_view override {
            return "Zero-atlas analytic quadratic Bezier evaluation in Fragment Shader with 8x8 H/V banding; "
                   "infinite resolution sharpness, zero SDF baking, size-independent cache.";
        }

        [[nodiscard]] auto setup(ave0::RenderProfile& profile, bool enable_imgui_preview, alib0::Reporter rep) -> bool override;
        auto shutdown() -> void override;
        auto on_ui() -> void override;
        auto pre_render(const TextRenderContext& ctx) -> bool override;
        auto render(const TextRenderContext& ctx) -> void override;
        auto reset_for_benchmark() -> void override;
        [[nodiscard]] auto collect_metrics() const -> BackendPerfMetrics override;

    private:
        struct CachedCurveGlyph {
            ave0::u32 header_idx { 0 };
            glm::vec2 bbox_min { 0.0f, 0.0f };
            glm::vec2 bbox_max { 0.0f, 0.0f };
            ave0::f32 advance_em { 0.0f };
            ave0::u32 curve_count { 0 };
            bool has_curves { false };
        };

        [[nodiscard]] auto init_freetype(alib0::Reporter rep) -> bool;
        [[nodiscard]] auto init_pipeline(alib0::Reporter rep) -> bool;
        [[nodiscard]] auto get_or_load_glyph(ave0::u32 codepoint) -> CachedCurveGlyph*;
        auto sync_ssbos() -> void;

        ave0::RenderProfile* m_profile { nullptr };

        FT_Library m_ft_lib { nullptr };
        FT_Face m_ft_face { nullptr };
        std::string m_font_path { "assets/test_data/wqy-microhei.ttf" };
        ave0::f32 m_inv_units_per_em { 1.0f / 1000.0f };

        // 可调参数
        bool m_dual_axis { true };
        ave0::f32 m_alpha_gamma { 1.0f };
        ave0::f32 m_italic_shear { 0.0f };

        // CPU 侧曲线与索引缓存（增量追加上传至持久映射 SSBO）
        alib0::HashMap<ave0::u32, CachedCurveGlyph> m_cache {};
        std::vector<GpuCurveData> m_curves {};
        std::vector<ave0::u32> m_band_indices {};
        std::vector<GpuGlyphHeader> m_headers {};

        std::size_t m_uploaded_curves { 0 };
        std::size_t m_uploaded_band_indices { 0 };
        std::size_t m_uploaded_headers { 0 };

        static constexpr std::size_t kMaxCurves      = 262144;
        static constexpr std::size_t kMaxBandIndices = 1048576;
        static constexpr std::size_t kMaxHeaders     = 8192;

        // Vulkan 资源
        ave0::GraphicsPass m_pass {};
        VkDescriptorSet m_ssbo_ds { VK_NULL_HANDLE };
        ave0::Buffer m_curve_ssbo {};
        ave0::Buffer m_band_ssbo {};
        ave0::Buffer m_header_ssbo {};
        ave0::Buffer m_vertex_buffer {};
        ave0::usize m_vertex_capacity { 0 };
        std::vector<CurveVertex> m_vertices {};

        // 统计
        ave0::u64 m_stat_hits { 0 };
        ave0::u64 m_stat_misses { 0 };
        ave0::f64 m_stat_last_layout_ms { 0.0 };
        ave0::f64 m_stat_total_layout_ms { 0.0 };
        ave0::u64 m_stat_layout_frames { 0 };
        ave0::u32 m_stat_last_quads { 0 };
    };

} // namespace text_playground

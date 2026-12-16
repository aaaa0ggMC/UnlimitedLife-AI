#pragma once

#include "renderer_backend.h"
#include "text_core.h"

#include <string>
#include <vector>

namespace text_playground {

    /// 基于 GlyphPool + Text + TextBatch + InstancedDraw 的新版统一架构后端
    /// 支持 4 种底层存储（BitmapAtlas / FreeTypeSdf / FastEdtSdf / GpuVectorCurves），着色器由调用方自行绑定
    class InstancedTextBackend final : public ITextRenderer {
    public:
        explicit InstancedTextBackend(text_engine::GlyphBackendKind kind) noexcept
            : m_kind(kind) {}

        [[nodiscard]] auto id() const noexcept -> std::string_view override {
            return text_engine::backend_kind_id(m_kind);
        }

        [[nodiscard]] auto name() const noexcept -> std::string_view override {
            return text_engine::backend_kind_name(m_kind);
        }

        [[nodiscard]] auto description() const noexcept -> std::string_view override {
            return "Decoupled GlyphPool + per-char editable Text + TextBatch + InstancedDraw (64B/glyph).";
        }

        [[nodiscard]] auto setup(ave0::RenderProfile& profile, bool enable_imgui_preview, alib0::Reporter rep) -> bool override;
        auto shutdown() -> void override;
        auto on_ui() -> void override;
        auto pre_render(const TextRenderContext& ctx) -> bool override;
        auto render(const TextRenderContext& ctx) -> void override;
        auto reset_for_benchmark() -> void override;
        [[nodiscard]] auto collect_metrics() const -> BackendPerfMetrics override;

    private:
        struct CachedTextSlot {
            std::string           last_utf8 {};
            ave0::f32             last_font_size { 0.0f };
            glm::vec4             last_color { 0.0f };
            text_engine::Text     text {};
        };

        bool rebuild_pass(alib0::Reporter rep);
        void rebuild_rich_demo();

        text_engine::GlyphBackendKind  m_kind;
        ave0::RenderProfile*           m_profile { nullptr };
        text_engine::GlyphPool         m_pool {};
        ave0::GraphicsPass             m_pass {};
        text_engine::MappedLinearArena m_instance_arena {};
        text_engine::TextBatch         m_batch {};

        std::vector<CachedTextSlot>    m_slots {};
        text_engine::MappedSlice       m_frame_slice {};
        ave0::u32                      m_frame_instances { 0 };

        // 交互模式下可实时预览逐字编辑效果（color/italic/size/rotation/padding/data）
        bool              m_show_rich_demo { false };
        bool              m_rich_demo_initialized { false };
        text_engine::Text m_rich_demo {};
        ave0::f32         m_demo_char_rot { 18.0f };
        ave0::f32         m_demo_char_italic { 0.28f };
        ave0::f32         m_demo_char_size { 56.0f };
        ave0::f32         m_demo_char_pad { 12.0f };
        ave0::f32         m_demo_char_bold { 0.06f };

        // 默认着色器参数
        ave0::f32 m_alpha_gamma { 1.0f };
        ave0::f32 m_sdf_softness { 0.9f };
        ave0::f32 m_sdf_outline { 0.0f };
        bool      m_curve_dual_axis { true };

        // 统计
        ave0::f64 m_last_layout_ms { 0.0 };
        ave0::f64 m_total_layout_ms { 0.0 };
        ave0::u64 m_layout_frames { 0 };
        ave0::u32 m_last_quads { 0 };
    };

} // namespace text_playground

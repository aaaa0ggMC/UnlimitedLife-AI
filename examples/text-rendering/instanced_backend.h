#pragma once

#include "renderer_backend.h"

#include <ave0/text.h>

#include <string>
#include <vector>

namespace text_playground {

    /// 基于 ave0::GlyphPool + ave0::Text + ave0::TextBatch + InstancedDraw 的正式引擎文字后端适配
    class InstancedTextBackend final : public ITextRenderer {
    public:
        explicit InstancedTextBackend(ave0::GlyphBackendKind kind) noexcept
            : m_kind(kind) {}

        [[nodiscard]] auto id() const noexcept -> std::string_view override {
            return ave0::glyph_backend_id(m_kind).view();
        }

        [[nodiscard]] auto name() const noexcept -> std::string_view override {
            return ave0::glyph_backend_name(m_kind).view();
        }

        [[nodiscard]] auto description() const noexcept -> std::string_view override {
            return "Official ave0::GlyphPool + per-char editable ave0::Text + TextBatch + InstancedDraw (64B/glyph).";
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
            std::string last_utf8 {};
            ave0::f32   last_font_size { 0.0f };
            glm::vec4   last_color { 0.0f };
            ave0::Text  text {};
        };

        bool rebuild_pass(alib0::Reporter rep);
        void rebuild_rich_demo();

        ave0::GlyphBackendKind  m_kind;
        ave0::RenderProfile*    m_profile { nullptr };
        ave0::GlyphPool         m_pool {};
        ave0::GraphicsPass      m_pass {};
        ave0::MappedLinearArena m_instance_arena {};
        ave0::TextBatch         m_batch {};

        std::vector<CachedTextSlot> m_slots {};
        ave0::MappedSlice           m_frame_slice {};
        ave0::u32                   m_frame_instances { 0 };

        bool       m_show_rich_demo { false };
        bool       m_rich_demo_initialized { false };
        ave0::Text m_rich_demo {};
        ave0::f32  m_demo_char_rot { 18.0f };
        ave0::f32  m_demo_char_italic { 0.28f };
        ave0::f32  m_demo_char_size { 56.0f };
        ave0::f32  m_demo_char_pad { 12.0f };
        ave0::f32  m_demo_char_bold { 0.06f };

        ave0::f32 m_alpha_gamma { 1.0f };
        ave0::f32 m_sdf_softness { 0.9f };
        ave0::f32 m_sdf_outline { 0.0f };
        bool      m_curve_dual_axis { true };

        ave0::f64 m_last_layout_ms { 0.0 };
        ave0::f64 m_total_layout_ms { 0.0 };
        ave0::u64 m_layout_frames { 0 };
        ave0::u32 m_last_quads { 0 };
    };

} // namespace text_playground

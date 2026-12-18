#pragma once

#include <aui0/ui.h>
#include <ave0/profile/renderer.h>
#include <ave0/render/descriptor_pool.h>
#include <ave0/render/offscreen_target.h>
#include <ave0/text.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace aui0::render {

    struct UIRendererConfig {
        ave0::GlyphBackendKind text_backend { ave0::GlyphBackendKind::GpuVectorCurves };
        std::string font_path {}; ///< 为空时自动探测系统字体（优先 NotoSansCJK）
        ave0::GlyphPool* external_glyph_pool { nullptr }; ///< 可选借用外部 GlyphPool（须比 UIRenderer 长寿）
        ave0::FontId external_font_id { 0 };
        std::size_t max_rects { 4096 };
        std::size_t max_poly_vertices { 65536 };
        std::size_t max_glyphs { 32768 };
    };

    /// 基于 AVE0 的纯 GPU UI 渲染器（单向依赖 aui0 + ave0，所有 SPIR-V 均经 C++26 #embed 内嵌）。
    /// - 整层离屏缓存（OffscreenTarget）：无 damage 时直接复用缓存纹理（redrawn() == false）。
    /// - 矩形/边框/调试框/下划线/删除线走 64B Instanced SDF；文字走 ave0::GlyphPool 全部 4 种后端（含旋转斜边裁剪）。
    class UIRenderer {
    public:
        UIRenderer() = default;
        ~UIRenderer() { shutdown(); }

        UIRenderer(const UIRenderer&) = delete;
        UIRenderer& operator=(const UIRenderer&) = delete;

        bool init(ave0::RenderProfile& profile, ui::Context& ctx, UIRendererConfig cfg = {},
                  alib0::Reporter rep = alib0::Reporter::silent());
        void shutdown() noexcept;

        /// 切换 4 种文字后端（BitmapAtlas / FreeTypeSdf / FastEdtSdf / GpuVectorCurves），并重建文字管线。
        bool switch_text_backend(ave0::GlyphBackendKind kind, alib0::Reporter rep = alib0::Reporter::silent());

        /// 交换链格式变化时重建合成管线（窗口 resize 后调用）。
        bool rebuild_composite_pass(alib0::Reporter rep = alib0::Reporter::silent());

        /// 推进布局并按需重绘离屏 UI 缓存层。
        /// wait_before_redraw 为 true 且确实需要重绘时，会先等待设备空闲避免覆盖在飞帧。
        bool update(VkExtent2D extent, const ui::DebugOptions& debug = {}, bool wait_before_redraw = false,
                    alib0::Reporter rep = alib0::Reporter::silent());

        /// 将缓存好的 UI 离屏纹理合成到当前渲染通道（须在已 begin 的 FrameRecorder/OffscreenRecorder 内调用）。
        void draw(VkCommandBuffer cmd) const noexcept;

        void mark_dirty() noexcept { m_dirty = true; }
        [[nodiscard]] bool valid() const noexcept { return m_profile != nullptr && m_ctx != nullptr && m_composite_pass.valid(); }
        [[nodiscard]] bool redrawn() const noexcept { return m_redrawn; }
        [[nodiscard]] bool partial_redrawn() const noexcept { return m_partial_redrawn; }
        [[nodiscard]] bool has_cjk_font() const noexcept { return m_has_cjk; }
        [[nodiscard]] ave0::GlyphBackendKind text_backend() const noexcept;
        [[nodiscard]] std::string_view text_backend_id() const noexcept;
        [[nodiscard]] ave0::GlyphPool& glyph_pool() noexcept { return *m_pool; }
        [[nodiscard]] const ave0::GlyphPool& glyph_pool() const noexcept { return *m_pool; }
        [[nodiscard]] const ave0::OffscreenTarget& layer_target() const noexcept { return m_target; }
        [[nodiscard]] std::size_t last_rect_count() const noexcept { return m_last_rects; }
        [[nodiscard]] std::size_t last_glyph_count() const noexcept { return m_last_glyphs; }
        [[nodiscard]] std::size_t last_draw_calls() const noexcept { return m_last_draws; }

    private:
        bool create_layer_passes(alib0::Reporter rep);
        bool create_text_pass(alib0::Reporter rep);
        bool redraw_layer(VkExtent2D extent, const ui::DebugOptions& debug, alib0::Reporter rep);
        void bind_measurer();

        ave0::RenderProfile* m_profile { nullptr };
        ui::Context* m_ctx { nullptr };
        ave0::GlyphPool m_owned_pool {};
        ave0::GlyphPool* m_pool { nullptr };
        ave0::FontId m_font_id { 0 };
        bool m_owns_pool { false };
        bool m_has_cjk { false };

        ave0::Sampler m_sampler {};
        ave0::DescriptorPool m_descriptors {};
        ave0::DescriptorSet m_composite_set {};
        ave0::OffscreenTarget m_target {};
        ave0::MappedLinearArena m_rect_arena {};
        ave0::MappedLinearArena m_poly_arena {};
        ave0::MappedLinearArena m_text_arena {};
        ave0::GraphicsPass m_rect_pass {};
        ave0::GraphicsPass m_poly_pass {};
        ave0::GraphicsPass m_text_pass {};
        ave0::GraphicsPass m_composite_pass {};

        ui::DebugOptions m_last_debug {};
        bool m_dirty { true };
        bool m_redrawn { false };
        bool m_partial_redrawn { false };
        std::uint64_t m_repaint_gen { 0 };
        std::vector<layout::Rect> m_prev_flash_rects {};
        std::size_t m_last_rects { 0 };
        std::size_t m_last_glyphs { 0 };
        std::size_t m_last_draws { 0 };
    };

} // namespace aui0::render

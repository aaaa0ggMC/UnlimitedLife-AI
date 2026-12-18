#pragma once

#include <aui0/ui.h>
#include <ave0/profile/renderer.h>
#include <ave0/render/descriptor_pool.h>
#include <ave0/render/offscreen_target.h>
#include <ave0/text.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace aui0::render {

    /// 自定义节点绘制上下文（在绘制序中 flush 内置批次后回调，自动继承局部脏区 scissor 与旋转裁剪链）。
    struct DrawContext {
        VkCommandBuffer cmd { VK_NULL_HANDLE };
        const layout::UINode* node { nullptr };
        VkRect2D scissor {};
        VkExtent2D viewport {};
        const layout::Clip* mask { nullptr };
        float opacity { 1.0f };
        layout::Point scale { 1.0f, 1.0f };
    };

    /// 可挂载在任意 UI 节点上的自定义 GPU 绘制组件（零虚函数，仅位于 aui0_render，不污染 aui0 核心）。
    struct CustomDraw {
        std::move_only_function<void(const DrawContext&)> draw {};
    };

    /// 视图级转场类型（使用懒分配的旧帧快照纹理 m_prev_target 与新帧 m_target 混合）。
    enum class TransitionKind : std::uint8_t {
        Fade = 0,
        CircleRipple = 1, ///< 墨水/波纹从归一化 (origin_x, origin_y) 扩散揭示新画面
        SlideLeft = 2,
        SlideRight = 3,
    };

    struct TransitionDesc {
        TransitionKind kind { TransitionKind::CircleRipple };
        double duration { 0.45 };
        ui::Easing easing { ui::Easing::cubic_bezier(0.22f, 1.0f, 0.36f, 1.0f) };
        float origin_x { 0.5f }, origin_y { 0.5f }; ///< 归一化视口坐标 [0, 1]
        float softness { 0.02f };                   ///< 波纹边缘柔化宽度
        const ave0::GraphicsPass* custom_pass { nullptr }; ///< 可选自定义转场管线（set=0 binding=0 old, binding=1 new）
    };

    struct UIRendererConfig {
        ave0::GlyphBackendKind text_backend { ave0::GlyphBackendKind::GpuVectorCurves };
        std::string font_path {}; ///< 为空时自动探测系统字体（优先 NotoSansCJK）
        ave0::GlyphPool* external_glyph_pool { nullptr }; ///< 可选借用外部 GlyphPool（须比 UIRenderer 长寿）
        ave0::FontId external_font_id { 0 };
        std::size_t max_rects { 4096 };
        std::size_t max_poly_vertices { 65536 };
        std::size_t max_glyphs { 32768 };
        std::array<float, 4> clear_color { 0.f, 0.f, 0.f, 0.f }; ///< 离屏 UI 层清屏色（默认全透明 Overlay，不覆盖宿主画面）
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

        /// 推进布局并按需重绘离屏 UI 缓存层（内部通过 submit_immediate 提交并同步等待）。
        /// wait_before_redraw 为 true 且确实需要重绘时，会先等待设备空闲避免覆盖在飞帧。
        bool update(VkExtent2D extent, const ui::DebugOptions& debug = {}, bool wait_before_redraw = false,
                    alib0::Reporter rep = alib0::Reporter::silent());

        /// 借用宿主命令缓冲推进布局并按需录制离屏 UI 重绘（零 submit_immediate / 零 fence 阻塞）。
        /// 须在 `cmd` 已 begin 且**未开启**任何 RenderPass 时调用；随后可在宿主 RenderPass 内调用 `draw(cmd)`。
        bool record_update(VkCommandBuffer cmd, VkExtent2D extent, const ui::DebugOptions& debug = {},
                           alib0::Reporter rep = alib0::Reporter::silent());

        /// 将缓存好的 UI 离屏纹理合成到当前渲染通道（须在已 begin 的 FrameRecorder/OffscreenRecorder 内调用）。
        void draw(VkCommandBuffer cmd) const noexcept;

        /// 捕获当前离屏 UI 纹理到懒分配快照并开启视图级转场（在修改新画面前调用）。
        bool start_transition(TransitionDesc desc = {}, alib0::Reporter rep = alib0::Reporter::silent());
        /// 推进转场时间，返回是否仍在转场中（结束后自动切回普通合成）。
        bool advance_transition(double dt_sec) noexcept;
        [[nodiscard]] bool transitioning() const noexcept { return m_transition_active; }
        void cancel_transition() noexcept { m_transition_active = false; }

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
        bool update_impl(VkCommandBuffer external_cmd, VkExtent2D extent, const ui::DebugOptions& debug,
                         bool wait_before_redraw, alib0::Reporter rep);
        bool redraw_layer(VkCommandBuffer external_cmd, VkExtent2D extent, const ui::DebugOptions& debug,
                          alib0::Reporter rep);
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
        ave0::DescriptorSet m_transition_set {};
        ave0::OffscreenTarget m_target {};
        ave0::OffscreenTarget m_prev_target {};
        ave0::MappedLinearArena m_rect_arena {};
        ave0::MappedLinearArena m_poly_arena {};
        ave0::MappedLinearArena m_text_arena {};
        ave0::GraphicsPass m_rect_pass {};
        ave0::GraphicsPass m_poly_pass {};
        ave0::GraphicsPass m_text_pass {};
        ave0::GraphicsPass m_composite_pass {};
        ave0::GraphicsPass m_transition_pass {};
        VkFormat m_composite_color_format { VK_FORMAT_UNDEFINED };
        VkFormat m_composite_depth_format { VK_FORMAT_UNDEFINED };
        VkRenderPass m_composite_render_pass { VK_NULL_HANDLE };

        TransitionDesc m_transition {};
        double m_transition_elapsed { 0.0 };
        bool m_transition_active { false };

        std::array<float, 4> m_clear_color { 0.f, 0.f, 0.f, 0.f };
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

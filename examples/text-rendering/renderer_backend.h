#pragma once

#include <alib0/error.h>
#include <ave0/profile.h>
#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace text_playground {

    /// 单条待渲染文本提交项（由 ECS 场景收集后批量传给后端，支持旋转、缩放与逐字波浪形态）
    struct TextDrawItem {
        std::string_view text {};
        glm::vec2 pos { 0.0f, 0.0f };
        ave0::f32 font_size_px { 32.0f };
        ave0::f32 rotation_rad { 0.0f };
        ave0::f32 wave_amp_px { 0.0f };
        ave0::f32 wave_phase { 0.0f };
        std::array<ave0::f32, 4> color { 0.94f, 0.96f, 0.98f, 1.0f };
        bool rich_per_char { false }; ///< 逐字差异化演示（逐字不同颜色/旋转/斜体/字号/间距）
    };

    /// 后端标准性能与缓存统计指标（用于 UI 展示与 perf-test JSON 输出）
    struct BackendPerfMetrics {
        ave0::u64 cached_glyphs { 0 };
        ave0::u64 cache_hits { 0 };
        ave0::u64 cache_misses { 0 };
        ave0::u64 repacks { 0 };
        ave0::u64 evicted_glyphs { 0 };
        ave0::f64 last_repack_ms { 0.0 };
        ave0::f64 total_repack_ms { 0.0 };
        ave0::f64 last_layout_ms { 0.0 };
        ave0::f64 avg_layout_ms { 0.0 };
        ave0::u32 last_quads { 0 };
        ave0::u64 vram_bytes { 0 };

        [[nodiscard]] constexpr ave0::f64 hit_rate_pct() const noexcept {
            const ave0::u64 total = cache_hits + cache_misses;
            return total > 0 ? (100.0 * static_cast<ave0::f64>(cache_hits) / static_cast<ave0::f64>(total)) : 100.0;
        }
    };

    /// 渲染帧期间传递给文本渲染后端的共享上下文
    struct TextRenderContext {
        VkCommandBuffer cmd { VK_NULL_HANDLE };
        ave0::u32 viewport_width { 0 };
        ave0::u32 viewport_height { 0 };
        double time_sec { 0.0 };
        double dt_sec { 0.0 };

        std::span<const TextDrawItem> items {};
        float zoom { 1.0f };
        float pan_x { 0.0f };
        float pan_y { 0.0f };
        std::array<float, 3> bg_color { 0.09f, 0.10f, 0.13f };
        bool show_guides { true };
        bool headless_bench { false }; ///< perf-test 无 ImGui 模式标志（跳过 ImGui 预览纹理注册）
    };

    /// 文本渲染后端抽象接口（无 RTTI 依赖，供横向对比 Atlas / MSDF / Slug 等方案）
    class ITextRenderer {
    public:
        virtual ~ITextRenderer() = default;

        [[nodiscard]] virtual auto id() const noexcept -> std::string_view = 0;
        [[nodiscard]] virtual auto name() const noexcept -> std::string_view = 0;
        [[nodiscard]] virtual auto description() const noexcept -> std::string_view = 0;

        [[nodiscard]] virtual auto setup(ave0::RenderProfile& profile, bool enable_imgui_preview, alib0::Reporter rep) -> bool = 0;
        virtual auto shutdown() -> void = 0;

        /// 渲染该后端专属的 ImGui 调试/参数控件
        virtual auto on_ui() -> void = 0;

        /// 在 UI 重建与主渲染 Pass 之前执行的准备/上传钩子；返回 true 表示预览纹理已重建
        virtual auto pre_render(const TextRenderContext& /*ctx*/) -> bool { return false; }

        /// 在主渲染 pass 中录制本后端的 Vulkan 绘制命令
        virtual auto render(const TextRenderContext& ctx) -> void = 0;

        /// 清空缓存与统计计数（供 perf-test 切换 Case 时保证独立公平测量）
        virtual auto reset_for_benchmark() -> void {}

        /// 导出结构化后端性能指标
        [[nodiscard]] virtual auto collect_metrics() const -> BackendPerfMetrics { return {}; }
    };

    /// 占位空后端：用于验证 Playground 框架、ImGui 交互与纯空渲染帧时基准
    class NullTextRenderer final : public ITextRenderer {
    public:
        [[nodiscard]] auto id() const noexcept -> std::string_view override { return "null_baseline"; }

        [[nodiscard]] auto name() const noexcept -> std::string_view override {
            return "Null (Baseline)";
        }

        [[nodiscard]] auto description() const noexcept -> std::string_view override {
            return "Empty baseline backend for measuring bare render pass overhead.";
        }

        [[nodiscard]] auto setup(ave0::RenderProfile& /*profile*/, bool /*enable_imgui_preview*/, alib0::Reporter /*rep*/) -> bool override {
            return true;
        }

        auto shutdown() -> void override {}
        auto on_ui() -> void override;
        auto render(const TextRenderContext& /*ctx*/) -> void override {}
    };

    /// 统一构造全部已注册后端（交互 Playground 与 perf-test 共用）
    [[nodiscard]] auto create_all_backends() -> std::vector<std::unique_ptr<ITextRenderer>>;

} // namespace text_playground

#pragma once

#include <alib0/error.h>
#include <ave0/profile.h>
#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <string_view>

namespace text_playground {

    /// 渲染帧期间传递给文本渲染后端的共享上下文
    struct TextRenderContext {
        VkCommandBuffer cmd { VK_NULL_HANDLE };
        ave0::u32 viewport_width { 0 };
        ave0::u32 viewport_height { 0 };
        double time_sec { 0.0 };
        double dt_sec { 0.0 };

        // 公共测试参数（由 Playground UI 统一控制，便于横向对比各后端）
        std::string_view sample_text {};
        float font_size_px { 32.0f };
        float zoom { 1.0f };
        float pan_x { 0.0f };
        float pan_y { 0.0f };
        std::array<float, 3> text_color { 0.94f, 0.96f, 0.98f };
        std::array<float, 3> bg_color { 0.09f, 0.10f, 0.13f };
        bool show_guides { true };
    };

    /// 文本渲染后端抽象接口（无 RTTI 依赖，供后续接入 Atlas / MSDF / Slug 等方案）
    class ITextRenderer {
    public:
        virtual ~ITextRenderer() = default;

        [[nodiscard]] virtual auto name() const noexcept -> std::string_view = 0;
        [[nodiscard]] virtual auto description() const noexcept -> std::string_view = 0;

        [[nodiscard]] virtual auto setup(ave0::RenderProfile& profile, alib0::Reporter rep) -> bool = 0;
        virtual auto shutdown() -> void = 0;

        /// 渲染该后端专属的 ImGui 调试/参数控件
        virtual auto on_ui() -> void = 0;

        /// 在 UI 重建与主渲染 Pass 之前执行的准备/上传钩子；返回 true 表示后端预览纹理已重建，需要强制刷新 UI
        virtual auto pre_render(const TextRenderContext& /*ctx*/) -> bool { return false; }

        /// 在主渲染 pass 中录制本后端的 Vulkan 绘制命令
        virtual auto render(const TextRenderContext& ctx) -> void = 0;
    };

    /// 占位空后端：用于验证 Playground 框架、ImGui 交互与帧时基准
    class NullTextRenderer final : public ITextRenderer {
    public:
        [[nodiscard]] auto name() const noexcept -> std::string_view override {
            return "Null (Baseline)";
        }

        [[nodiscard]] auto description() const noexcept -> std::string_view override {
            return "Empty baseline backend for verifying frame pacing and UI controls.";
        }

        [[nodiscard]] auto setup(ave0::RenderProfile& /*profile*/, alib0::Reporter /*rep*/) -> bool override {
            return true;
        }

        auto shutdown() -> void override {}

        auto on_ui() -> void override;
        auto render(const TextRenderContext& /*ctx*/) -> void override {}
    };

} // namespace text_playground

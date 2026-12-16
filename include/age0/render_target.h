#pragma once

#include <age0/error.h>
#include <age0/render_image.h>
#include <age0/render_surface.h>

#include <memory>

namespace age0 {

    namespace internal {
        struct RenderTargetState;
    }

    /// RenderTarget 当前绑定的目标种类
    enum class RenderTargetKind : u8 {
        None    = 0,
        Surface = 1,
        Image   = 2
    };

    /// 类 SFML 统一渲染目标：可绑定至 RenderSurface（窗口交换链）或 RenderImage（离屏图像）
    class RenderTarget {
    public:
        RenderTarget() noexcept = default;
        explicit RenderTarget(RenderSurface& surface) noexcept;
        explicit RenderTarget(RenderImage& image) noexcept;
        ~RenderTarget();

        RenderTarget(const RenderTarget&) = delete;
        RenderTarget& operator=(const RenderTarget&) = delete;

        RenderTarget(RenderTarget&& other) noexcept;
        RenderTarget& operator=(RenderTarget&& other) noexcept;

        /// 绑定至窗口呈现表面（RenderSurface）
        bool bind(RenderSurface& surface, Reporter rep = Reporter::silent());

        /// 绑定至离屏渲染图像（RenderImage）
        bool bind(RenderImage& image, Reporter rep = Reporter::silent());

        /// 解除绑定（若存在正在录制的帧会自动安全中止）
        void unbind() noexcept;

        [[nodiscard]] bool is_bound() const noexcept;
        [[nodiscard]] RenderTargetKind kind() const noexcept;
        [[nodiscard]] Extent2D size() const noexcept;

        /// 开始新帧并清屏：窗口最小化/暂停时返回 false（静默跳过本帧），正常进入录制返回 true
        [[nodiscard]] bool begin_frame(
            Color clear_color = Color::cornflower(),
            Reporter rep = Reporter::silent()
        );

        /// 结束当前帧并提交呈现（Surface 执行 Present，Image 执行离屏提交）
        bool end_frame(Reporter rep = Reporter::silent());

        [[nodiscard]] bool is_recording() const noexcept;

        /// 内部状态访问（仅供后续 age0 绘制原语/批处理器使用）
        [[nodiscard]] const std::shared_ptr<internal::RenderTargetState>& internal_state() const noexcept {
            return m_state;
        }

    private:
        std::shared_ptr<internal::RenderTargetState> m_state {};
    };

} // namespace age0

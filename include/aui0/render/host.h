#pragma once

#include <aui0/render/renderer.h>
#include <aui0/render/window_binding.h>
#include <ave0/profile.h>
#include <ave0/window.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace aui0::render {

    /// Host 模式配置：由 `UIHost` 统一掌控窗口、事件、Swapchain 重建、`ave0::Renderer` 与帧循环。
    struct UIHostConfig {
        std::string title { "AUI0" };
        std::string app_name {}; ///< 为空时复用 `title`
        ave0::u32 width { 1280 };
        ave0::u32 height { 720 };
        bool headless { false };
        bool validation { false };
        ave0::Format offscreen_format { ave0::Format::R8G8B8A8Srgb };
        std::array<float, 4> clear_color { 0.f, 0.f, 0.f, 1.f }; ///< 宿主帧缓冲清屏色
        UIRendererConfig renderer {};
        WindowBindingOptions binding {};
        void* native_window_handle { nullptr }; ///< Android 平台传入 `ANativeWindow*`；桌面忽略
    };

    /// **Host 模式**宿主封装（对应 Popup/Overlay 模式的 `UIRenderer` + `WindowBinding`）：
    /// - `init(...)`：自动创建并拥有跨平台窗口（`ave0::PlatformWindow`）、`ave0::Context`、`RenderProfile`、`Renderer` 与 `UIRenderer`。
    /// - `from_window(...)` / `transfer_control(...)`：接管外部已创建的 `ave0::WindowBase` 与 `ave0::Context`，由 AUI 全权负责事件、Swapchain 重建与呈现。
    /// @note 仅借用 `ui`（以及 `from_window` 传入的 `ctx` / `window`），须保证它们比 `UIHost` 长寿。
    class UIHost {
    public:
        UIHost() noexcept = default;
        ~UIHost() noexcept { shutdown(); }

        UIHost(const UIHost&) = delete;
        UIHost& operator=(const UIHost&) = delete;

        /// 创建并拥有完整渲染环境（支持窗口化与 `headless = true` 离屏模式）。
        bool init(ui::Context& ui, UIHostConfig cfg = {}, alib0::Reporter rep = alib0::Reporter::silent());

        /// 接管外部已创建的跨平台窗口（GLFW / Android / Headless），构建 `RenderProfile` / `Renderer` 并绑定输入。
        bool from_window(ave0::Context& ctx, ave0::WindowBase& window, ui::Context& ui,
                         UIHostConfig cfg = {}, alib0::Reporter rep = alib0::Reporter::silent());

        /// `from_window` 的语义别名：显式将窗口控制权移交给 AUI Host。
        inline bool transfer_control(ave0::Context& ctx, ave0::WindowBase& window, ui::Context& ui,
                                     UIHostConfig cfg = {}, alib0::Reporter rep = alib0::Reporter::silent()) {
            return from_window(ctx, window, ui, std::move(cfg), rep);
        }

        void shutdown() noexcept;

        /// 推进一帧窗口化循环（推进转场、轮询事件、跳过最小化、按需重建 Swapchain、`ui.tick`、更新并呈现）。
        /// 返回 `false` 表示窗口请求关闭或发生错误（可用 `failed()` 区分）。
        bool step(const ui::DebugOptions& debug = {}, alib0::Reporter rep = alib0::Reporter::silent());

        /// 接管主循环直到窗口关闭、`request_close()`、`on_frame` 返回 `false` 或发生错误；退出前自动 `wait_idle()`。
        /// 正常退出返回 `true`，发生错误返回 `false`。
        bool run(const ui::DebugOptions& debug = {}, std::function<bool()> on_frame = {},
                 alib0::Reporter rep = alib0::Reporter::silent());

        /// 离屏模式下更新并渲染一帧到 `profile().offscreen_target()`。
        bool render_offscreen(const ui::DebugOptions& debug = {}, alib0::Reporter rep = alib0::Reporter::silent());

        void request_close() noexcept {
            m_quit = true;
            if (m_window) m_window->request_close();
        }
        [[nodiscard]] bool should_close() const noexcept {
            return m_quit || (m_window && m_window->should_close());
        }
        [[nodiscard]] bool valid() const noexcept { return m_ui != nullptr && m_ui_renderer.valid(); }
        [[nodiscard]] bool headless() const noexcept { return m_headless; }
        [[nodiscard]] bool failed() const noexcept { return m_failed; }

        /// 订阅未被 UI 消费的下游事件（由内部 `WindowBinding` 路由，支持在 `init()` 之前调用，与窗口注册顺序无关）。
        template<ave0::WindowEvent EventT, class Fn>
        inline ave0::ListenerId on(Fn&& cb) {
            return m_binding.on<EventT>(std::forward<Fn>(cb));
        }

        /// 注销通过 `on<EventT>` 注册的下游事件监听器。
        inline bool off(ave0::ListenerId id) noexcept {
            return m_binding.off(id);
        }

        /// 清空所有通过 `on<EventT>` 注册的下游监听器。
        inline void clear_listeners() noexcept { m_binding.clear_listeners(); }

        /// 绑定下游 `ave0::Input` 状态机：仅接收未被 UI 消费的输入（下层游戏/业务无须感知 UI 存在）。
        inline void bind_input(ave0::Input* input) { m_binding.bind_input(input); }
        inline void bind_input(ave0::Input& input) { m_binding.bind_input(input); }

        /// 开关 UI 自身输入响应 / 开关未消费事件透传（如模态弹窗时 `set_passthrough(false)`）。
        inline void set_input_enabled(bool enabled) { m_binding.set_input_enabled(enabled); }
        inline void set_passthrough(bool enabled) { m_binding.set_passthrough(enabled); }

        [[nodiscard]] ave0::Context* context() noexcept { return m_ctx; }
        [[nodiscard]] ave0::WindowBase* window() noexcept { return m_window; }
        [[nodiscard]] ave0::RenderProfile& profile() noexcept { return m_profile; }
        [[nodiscard]] const ave0::RenderProfile& profile() const noexcept { return m_profile; }
        [[nodiscard]] ave0::Renderer& renderer() noexcept { return m_renderer; }
        [[nodiscard]] UIRenderer& ui_renderer() noexcept { return m_ui_renderer; }
        [[nodiscard]] const UIRenderer& ui_renderer() const noexcept { return m_ui_renderer; }
        [[nodiscard]] WindowBinding& binding() noexcept { return m_binding; }

    private:
        bool finish_init(ui::Context& ui, UIHostConfig cfg, alib0::Reporter rep);

        using Clock = std::chrono::steady_clock;

        std::unique_ptr<ave0::Context> m_owned_ctx {};
        std::unique_ptr<ave0::PlatformWindow> m_owned_window {};
        ave0::Context* m_ctx { nullptr };
        ave0::WindowBase* m_window { nullptr };
        ui::Context* m_ui { nullptr };

        ave0::RenderProfile m_profile {};
        ave0::Renderer m_renderer {};
        UIRenderer m_ui_renderer {};
        WindowBinding m_binding {};

        std::array<float, 4> m_clear_color { 0.f, 0.f, 0.f, 1.f };
        Clock::time_point m_last_frame {};
        bool m_headless { false };
        bool m_quit { false };
        bool m_failed { false };
        bool m_resize_settled { false };
    };

} // namespace aui0::render

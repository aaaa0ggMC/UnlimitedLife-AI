#pragma once

#include <aui0/render/window_binding.h>
#include <aui0/ui/handle.h>

namespace aui0::render {

    /// UI 节点内的独立输入视口，不创建原生窗口。Context 和 Input 由调用方持有，
    /// 应分别在 detach() 和 bind_input(nullptr) 或本对象析构后再销毁。
    class SubWindow {
    public:
        SubWindow();
        ~SubWindow();
        SubWindow(const SubWindow&) = delete;
        SubWindow& operator=(const SubWindow&) = delete;

        bool attach(WindowBinding& binding, ui::Context& ctx, ui::UIHandle host);
        void detach() noexcept;
        void set_enabled(bool enabled) noexcept;
        void bind_input(ave0::Input* input) noexcept;
        void bind_input(ave0::Input& input) noexcept { bind_input(&input); }

        template<ave0::WindowEvent EventT, class Fn>
        ave0::ListenerId on(Fn&& cb) {
            return dispatcher().on<EventT>(std::forward<Fn>(cb));
        }
        bool off(ave0::ListenerId id) noexcept { return dispatcher().off(id); }
        [[nodiscard]] bool focused() const noexcept;
        [[nodiscard]] bool hovered() const noexcept;
        /// 帧缓冲像素空间外接框，不含裁剪；宿主失效时为空。
        [[nodiscard]] layout::Rect viewport_rect() const noexcept;

    private:
        friend class WindowBinding;
        struct State;
        std::shared_ptr<State> m_state;
        ave0::EventDispatcher& dispatcher() noexcept;
    };

    using VulkanSubWindow = SubWindow;

} // namespace aui0::render

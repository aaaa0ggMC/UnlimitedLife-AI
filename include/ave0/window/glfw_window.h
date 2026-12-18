#pragma once

#include <ave0/window/window_base.h>

#if !defined(__ANDROID__)

struct GLFWwindow;

namespace ave0 {

    /// 桌面端 GLFW 窗口后端（Linux X11/Wayland 与 Windows 共用，接入完整事件系统）
    class GlfwWindow final : public WindowBase {
    public:
        GlfwWindow() noexcept : WindowBase(WindowBackend::GLFW) {}
        ~GlfwWindow() override;

        GlfwWindow(const GlfwWindow&) = delete;
        GlfwWindow& operator=(const GlfwWindow&) = delete;

        bool create(const CreateWindowInfo& info, Reporter rep = Reporter::silent());
        void destroy() noexcept;

        [[nodiscard]] bool valid() const noexcept override { return m_handle != nullptr; }
        [[nodiscard]] bool should_close() const noexcept override;
        void request_close() noexcept override;
        void poll_events() override;
        [[nodiscard]] WindowExtent framebuffer_size() const noexcept override;
        [[nodiscard]] WindowExtent window_size() const noexcept override;
        [[nodiscard]] std::vector<std::string> required_instance_extensions() const override;
        void set_cursor_mode(CursorMode mode) noexcept override;
        [[nodiscard]] void* native_handle() const noexcept override { return m_handle; }
        [[nodiscard]] std::string clipboard_text() const override;
        void set_clipboard_text(std::string_view text) override;

        [[nodiscard]] VkSurfaceKHR create_surface(
            VkInstance instance,
            const VkAllocationCallbacks* allocator,
            Reporter rep
        ) const override;

        [[nodiscard]] inline GLFWwindow* glfw_handle() const noexcept { return m_handle; }

    private:
        static void framebuffer_size_callback(GLFWwindow* win, int w, int h);
        static void window_size_callback(GLFWwindow* win, int w, int h);
        static void window_close_callback(GLFWwindow* win);
        static void window_focus_callback(GLFWwindow* win, int focused);
        static void key_callback(GLFWwindow* win, int key, int scancode, int action, int mods);
        static void char_callback(GLFWwindow* win, unsigned int codepoint);
        static void mouse_button_callback(GLFWwindow* win, int button, int action, int mods);
        static void cursor_pos_callback(GLFWwindow* win, double xpos, double ypos);
        static void scroll_callback(GLFWwindow* win, double xoffset, double yoffset);

        GLFWwindow* m_handle { nullptr };
    };

} // namespace ave0

#endif // !defined(__ANDROID__)

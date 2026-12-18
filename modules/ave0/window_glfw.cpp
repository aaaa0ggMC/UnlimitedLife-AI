#include <ave0/window/glfw_window.h>

#if !defined(__ANDROID__)

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <atomic>
#include <mutex>

namespace ave0 {

namespace internal {

    inline std::mutex g_glfw_mutex;
    inline u32 g_glfw_refcount = 0;

    inline bool glfw_acquire(Reporter rep) {
        std::lock_guard lock(g_glfw_mutex);
        if (g_glfw_refcount == 0) {
            if (glfwInit() != GLFW_TRUE) {
                rep.report(ErrorAve::WindowInitFailed, "glfwInit() failed");
                return false;
            }
        }
        ++g_glfw_refcount;
        return true;
    }

    inline void glfw_release() noexcept {
        std::lock_guard lock(g_glfw_mutex);
        if (g_glfw_refcount > 0) {
            --g_glfw_refcount;
            if (g_glfw_refcount == 0) {
                glfwTerminate();
            }
        }
    }

} // namespace internal

GlfwWindow::~GlfwWindow() {
    destroy();
}

bool GlfwWindow::create(const CreateWindowInfo& info, Reporter rep) {
    destroy();

    if (!internal::glfw_acquire(rep)) {
        return false;
    }

    glfwDefaultWindowHints();
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(
        GLFW_RESIZABLE,
        (info.style == WindowStyle::Resizable) ? GLFW_TRUE : GLFW_FALSE
    );
    glfwWindowHint(
        GLFW_DECORATED,
        (info.style == WindowStyle::Borderless) ? GLFW_FALSE : GLFW_TRUE
    );

    GLFWmonitor* monitor = (info.style == WindowStyle::Fullscreen) ? glfwGetPrimaryMonitor() : nullptr;
    m_handle = glfwCreateWindow(
        static_cast<int>(info.width),
        static_cast<int>(info.height),
        info.title.c_str(),
        monitor,
        nullptr
    );

    if (!m_handle) {
        internal::glfw_release();
        rep.report(ErrorAve::WindowInitFailed, "glfwCreateWindow() failed for '{}'", info.title);
        return false;
    }

    m_resize_debounce_ms = info.resize_debounce_ms;

    glfwSetWindowUserPointer(m_handle, this);
    glfwSetFramebufferSizeCallback(m_handle, &GlfwWindow::framebuffer_size_callback);
    glfwSetWindowSizeCallback(m_handle, &GlfwWindow::window_size_callback);
    glfwSetWindowCloseCallback(m_handle, &GlfwWindow::window_close_callback);
    glfwSetWindowFocusCallback(m_handle, &GlfwWindow::window_focus_callback);
    glfwSetKeyCallback(m_handle, &GlfwWindow::key_callback);
    glfwSetCharCallback(m_handle, &GlfwWindow::char_callback);
    glfwSetMouseButtonCallback(m_handle, &GlfwWindow::mouse_button_callback);
    glfwSetCursorPosCallback(m_handle, &GlfwWindow::cursor_pos_callback);
    glfwSetScrollCallback(m_handle, &GlfwWindow::scroll_callback);

    set_cursor_mode(info.cursor_mode);
    return true;
}

void GlfwWindow::set_cursor_mode(CursorMode mode) noexcept {
    const bool changed = (m_cursor_mode != mode);
    m_cursor_mode = mode;
    if (changed && m_input) {
        m_input->reset_mouse_tracking();
    }
    if (!m_handle) return;
    int cursor_val = GLFW_CURSOR_NORMAL;
    switch (mode) {
    case CursorMode::Normal:   cursor_val = GLFW_CURSOR_NORMAL;   break;
    case CursorMode::Hidden:   cursor_val = GLFW_CURSOR_HIDDEN;   break;
    case CursorMode::Disabled: cursor_val = GLFW_CURSOR_DISABLED; break;
    }
    glfwSetInputMode(m_handle, GLFW_CURSOR, cursor_val);
}

void GlfwWindow::destroy() noexcept {
    if (m_handle) {
        glfwSetFramebufferSizeCallback(m_handle, nullptr);
        glfwSetWindowSizeCallback(m_handle, nullptr);
        glfwSetWindowCloseCallback(m_handle, nullptr);
        glfwSetWindowFocusCallback(m_handle, nullptr);
        glfwSetKeyCallback(m_handle, nullptr);
        glfwSetCharCallback(m_handle, nullptr);
        glfwSetMouseButtonCallback(m_handle, nullptr);
        glfwSetCursorPosCallback(m_handle, nullptr);
        glfwSetScrollCallback(m_handle, nullptr);
        glfwSetWindowUserPointer(m_handle, nullptr);
        glfwDestroyWindow(m_handle);
        m_handle = nullptr;
        internal::glfw_release();
    }
}

bool GlfwWindow::should_close() const noexcept {
    return !m_handle || glfwWindowShouldClose(m_handle) == GLFW_TRUE;
}

void GlfwWindow::request_close() noexcept {
    if (m_handle) {
        glfwSetWindowShouldClose(m_handle, GLFW_TRUE);
    }
}

void GlfwWindow::poll_events() {
    if (m_handle) {
        glfwPollEvents();
    }
}

WindowExtent GlfwWindow::framebuffer_size() const noexcept {
    if (!m_handle) return {};
    int w = 0;
    int h = 0;
    glfwGetFramebufferSize(m_handle, &w, &h);
    return WindowExtent {
        .width  = (w > 0) ? static_cast<u32>(w) : 0u,
        .height = (h > 0) ? static_cast<u32>(h) : 0u
    };
}

WindowExtent GlfwWindow::window_size() const noexcept {
    if (!m_handle) return {};
    int w = 0;
    int h = 0;
    glfwGetWindowSize(m_handle, &w, &h);
    return WindowExtent {
        .width  = (w > 0) ? static_cast<u32>(w) : 0u,
        .height = (h > 0) ? static_cast<u32>(h) : 0u
    };
}

std::string GlfwWindow::clipboard_text() const {
    if (!m_handle) return {};
    const char* s = glfwGetClipboardString(m_handle);
    return s ? std::string(s) : std::string{};
}

void GlfwWindow::set_clipboard_text(std::string_view text) {
    if (!m_handle) return;
    std::string copy(text);
    glfwSetClipboardString(m_handle, copy.c_str());
}

std::vector<std::string> GlfwWindow::required_instance_extensions() const {
    std::vector<std::string> out;
    if (!internal::glfw_acquire(Reporter::silent())) {
        return out;
    }
    u32 count = 0;
    const char** exts = glfwGetRequiredInstanceExtensions(&count);
    if (exts && count > 0) {
        out.reserve(count);
        for (u32 i = 0; i < count; ++i) {
            if (exts[i]) out.emplace_back(exts[i]);
        }
    }
    internal::glfw_release();
    return out;
}

VkSurfaceKHR GlfwWindow::create_surface(
    VkInstance instance,
    const VkAllocationCallbacks* allocator,
    Reporter rep
) const {
    if (!m_handle) {
        rep.report(ErrorAve::VkCreateSurface, "GlfwWindow::create_surface: window not created");
        return VK_NULL_HANDLE;
    }
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    const VkResult res = glfwCreateWindowSurface(instance, m_handle, allocator, &surface);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateSurface,
            "glfwCreateWindowSurface failed (VkResult={})", static_cast<i32>(res));
        return VK_NULL_HANDLE;
    }
    return surface;
}

namespace {
    [[nodiscard]] inline KeyModifier map_glfw_mods(int mods) noexcept {
        u8 out = 0;
        if (mods & GLFW_MOD_SHIFT)     out |= static_cast<u8>(KeyModifier::Shift);
        if (mods & GLFW_MOD_CONTROL)   out |= static_cast<u8>(KeyModifier::Control);
        if (mods & GLFW_MOD_ALT)       out |= static_cast<u8>(KeyModifier::Alt);
        if (mods & GLFW_MOD_SUPER)     out |= static_cast<u8>(KeyModifier::Super);
        if (mods & GLFW_MOD_CAPS_LOCK) out |= static_cast<u8>(KeyModifier::CapsLock);
        if (mods & GLFW_MOD_NUM_LOCK)  out |= static_cast<u8>(KeyModifier::NumLock);
        return static_cast<KeyModifier>(out);
    }
}

void GlfwWindow::framebuffer_size_callback(GLFWwindow* win, int w, int h) {
    auto* self = static_cast<GlfwWindow*>(glfwGetWindowUserPointer(win));
    if (!self) return;
    self->notify_resize(w > 0 ? static_cast<u32>(w) : 0u, h > 0 ? static_cast<u32>(h) : 0u);
}

void GlfwWindow::window_size_callback(GLFWwindow* win, int w, int h) {
    auto* self = static_cast<GlfwWindow*>(glfwGetWindowUserPointer(win));
    if (!self) return;
    WindowResizeEvent ev {
        .width  = w > 0 ? static_cast<u32>(w) : 0u,
        .height = h > 0 ? static_cast<u32>(h) : 0u
    };
    self->dispatch_event(ev);
}

void GlfwWindow::window_close_callback(GLFWwindow* win) {
    auto* self = static_cast<GlfwWindow*>(glfwGetWindowUserPointer(win));
    if (!self) return;
    WindowCloseEvent ev {};
    self->dispatch_event(ev);
}

void GlfwWindow::window_focus_callback(GLFWwindow* win, int focused) {
    auto* self = static_cast<GlfwWindow*>(glfwGetWindowUserPointer(win));
    if (!self) return;
    if (focused == GLFW_FALSE) {
        if (self->m_input) self->m_input->clear_all();
        if (self->m_cursor_mode != CursorMode::Normal) {
            self->set_cursor_mode(CursorMode::Normal);
        }
    }
    WindowFocusEvent ev { .focused = (focused == GLFW_TRUE) };
    self->dispatch_event(ev);
}

void GlfwWindow::key_callback(GLFWwindow* win, int key, int scancode, int action, int mods) {
    auto* self = static_cast<GlfwWindow*>(glfwGetWindowUserPointer(win));
    if (!self || key < 0) return;
    KeyEvent ev {
        .key      = static_cast<KeyCode>(key),
        .scancode = scancode,
        .pressed  = (action == GLFW_PRESS || action == GLFW_REPEAT),
        .repeat   = (action == GLFW_REPEAT),
        .mods     = map_glfw_mods(mods)
    };
    if (self->m_input) {
        self->m_input->on_event(ev);
    }
    self->dispatch_event(ev);
}

void GlfwWindow::char_callback(GLFWwindow* win, unsigned int codepoint) {
    auto* self = static_cast<GlfwWindow*>(glfwGetWindowUserPointer(win));
    if (!self) return;
    CharEvent ev { .codepoint = static_cast<u32>(codepoint) };
    self->dispatch_event(ev);
}

void GlfwWindow::mouse_button_callback(GLFWwindow* win, int button, int action, int mods) {
    auto* self = static_cast<GlfwWindow*>(glfwGetWindowUserPointer(win));
    if (!self || button < 0 || button >= static_cast<int>(ave0_max_mouse_buttons)) return;
    MouseButtonEvent ev {
        .button  = static_cast<MouseButton>(button),
        .pressed = (action == GLFW_PRESS),
        .mods    = map_glfw_mods(mods)
    };
    if (self->m_input) {
        self->m_input->on_event(ev);
    }
    self->dispatch_event(ev);
}

void GlfwWindow::cursor_pos_callback(GLFWwindow* win, double xpos, double ypos) {
    auto* self = static_cast<GlfwWindow*>(glfwGetWindowUserPointer(win));
    if (!self) return;
    MouseMoveEvent ev { .x = xpos, .y = ypos };
    if (self->m_input) {
        self->m_input->on_event(ev);
    }
    self->dispatch_event(ev);
}

void GlfwWindow::scroll_callback(GLFWwindow* win, double xoffset, double yoffset) {
    auto* self = static_cast<GlfwWindow*>(glfwGetWindowUserPointer(win));
    if (!self) return;
    MouseScrollEvent ev { .dx = xoffset, .dy = yoffset };
    if (self->m_input) {
        self->m_input->on_event(ev);
    }
    self->dispatch_event(ev);
}

} // namespace ave0

#endif // !defined(__ANDROID__)

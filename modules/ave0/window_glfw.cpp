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

    glfwSetWindowUserPointer(m_handle, this);
    glfwSetFramebufferSizeCallback(m_handle, &GlfwWindow::framebuffer_size_callback);
    glfwSetKeyCallback(m_handle, &GlfwWindow::key_callback);
    glfwSetCursorPosCallback(m_handle, &GlfwWindow::cursor_pos_callback);

    set_cursor_mode(info.cursor_mode);
    return true;
}

void GlfwWindow::set_cursor_mode(CursorMode mode) noexcept {
    m_cursor_mode = mode;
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
        glfwSetKeyCallback(m_handle, nullptr);
        glfwSetCursorPosCallback(m_handle, nullptr);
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

std::vector<std::string> GlfwWindow::required_instance_extensions() const {
    std::vector<std::string> out;
    u32 count = 0;
    const char** exts = glfwGetRequiredInstanceExtensions(&count);
    if (exts && count > 0) {
        out.reserve(count);
        for (u32 i = 0; i < count; ++i) {
            if (exts[i]) out.emplace_back(exts[i]);
        }
    }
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

void GlfwWindow::framebuffer_size_callback(GLFWwindow* win, int w, int h) {
    auto* self = static_cast<GlfwWindow*>(glfwGetWindowUserPointer(win));
    if (self && w >= 0 && h >= 0) {
        self->notify_resize(static_cast<u32>(w), static_cast<u32>(h));
    }
}

void GlfwWindow::key_callback(GLFWwindow* win, int key, int, int action, int) {
    auto* self = static_cast<GlfwWindow*>(glfwGetWindowUserPointer(win));
    if (self && self->m_input && key >= 0) {
        if (action == GLFW_PRESS)   self->m_input->on_key(static_cast<u16>(key), true);
        if (action == GLFW_RELEASE) self->m_input->on_key(static_cast<u16>(key), false);
    }
}

void GlfwWindow::cursor_pos_callback(GLFWwindow* win, double xpos, double ypos) {
    auto* self = static_cast<GlfwWindow*>(glfwGetWindowUserPointer(win));
    if (self && self->m_input) {
        self->m_input->on_mouse_move(xpos, ypos);
    }
}

} // namespace ave0

#endif // !defined(__ANDROID__)

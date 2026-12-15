#pragma once

#include <ave0/window/event.h>
#include <ave0/window/input.h>
#include <ave0/window/window_base.h>

#if defined(__ANDROID__)
#include <ave0/window/android_window.h>
namespace ave0 {
    using PlatformWindow = AndroidWindow;
}
#else
#include <ave0/window/glfw_window.h>
namespace ave0 {
    using PlatformWindow = GlfwWindow;
}
#endif

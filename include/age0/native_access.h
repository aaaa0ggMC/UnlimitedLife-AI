#pragma once

namespace age0 {

    /// 底层对象逃生舱模板：公开头文件不依赖 ave0 / Vulkan / GLFW。
    /// 所有具体特化集中实现于 modules/age0/native_access.cpp（需要访问 ave0 对象时可选 #include <age0/ave0_interop.h>）。
    template<class NativeT, class AgeObj>
    [[nodiscard]] NativeT* native_handle(AgeObj& obj) noexcept;

    template<class NativeT, class AgeObj>
    [[nodiscard]] const NativeT* native_handle(const AgeObj& obj) noexcept;

} // namespace age0

#pragma once

namespace age0 {

    /// 底层对象逃生舱模板：公开头文件不依赖 ave0 / Vulkan / GLFW。
    /// 所有具体特化集中声明于 <age0/ave0_interop.h> 并实现于 modules/age0/native_access.cpp。
    /// 若忘记包含 <age0/ave0_interop.h> 或传入不支持的类型组合，主模板在编译期直接报错。
    template<class NativeT, class AgeObj>
    [[nodiscard]] NativeT* native_handle(AgeObj&) noexcept {
        static_assert(false, "age0::native_handle<NativeT>(obj): include <age0/ave0_interop.h> or use a supported (NativeT, AgeObj) pair");
        return nullptr;
    }

    template<class NativeT, class AgeObj>
    [[nodiscard]] const NativeT* native_handle(const AgeObj&) noexcept {
        static_assert(false, "age0::native_handle<NativeT>(obj): include <age0/ave0_interop.h> or use a supported (NativeT, AgeObj) pair");
        return nullptr;
    }

} // namespace age0

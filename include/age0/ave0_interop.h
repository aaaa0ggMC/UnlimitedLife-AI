#pragma once

/// 可选高级互操作头文件（不被 age0.h 自动包含）。
/// 仅在业务代码明确希望绕过 age0 抽象、直接访问底层 ave0 对象时按需引入。

#include <age0/age0.h>
#include <ave0/ave0.h>

namespace age0 {

    // Context 底层特化
    template<> [[nodiscard]] ave0::Context*        native_handle<ave0::Context, Context>(Context& obj) noexcept;
    template<> [[nodiscard]] const ave0::Context*  native_handle<ave0::Context, Context>(const Context& obj) noexcept;
    template<> [[nodiscard]] ave0::Instance*       native_handle<ave0::Instance, Context>(Context& obj) noexcept;
    template<> [[nodiscard]] const ave0::Instance* native_handle<ave0::Instance, Context>(const Context& obj) noexcept;
    template<> [[nodiscard]] ave0::PhysicalDevice* native_handle<ave0::PhysicalDevice, Context>(Context& obj) noexcept;
    template<> [[nodiscard]] const ave0::PhysicalDevice* native_handle<ave0::PhysicalDevice, Context>(const Context& obj) noexcept;
    template<> [[nodiscard]] ave0::Device*         native_handle<ave0::Device, Context>(Context& obj) noexcept;
    template<> [[nodiscard]] const ave0::Device*   native_handle<ave0::Device, Context>(const Context& obj) noexcept;
    template<> [[nodiscard]] ave0::CommandPool*    native_handle<ave0::CommandPool, Context>(Context& obj) noexcept;
    template<> [[nodiscard]] const ave0::CommandPool* native_handle<ave0::CommandPool, Context>(const Context& obj) noexcept;
    template<> [[nodiscard]] ave0::UploadContext*  native_handle<ave0::UploadContext, Context>(Context& obj) noexcept;
    template<> [[nodiscard]] const ave0::UploadContext* native_handle<ave0::UploadContext, Context>(const Context& obj) noexcept;

    // RenderSurface 底层特化
    template<> [[nodiscard]] ave0::WindowBase*     native_handle<ave0::WindowBase, RenderSurface>(RenderSurface& obj) noexcept;
    template<> [[nodiscard]] const ave0::WindowBase* native_handle<ave0::WindowBase, RenderSurface>(const RenderSurface& obj) noexcept;
    template<> [[nodiscard]] ave0::Surface*        native_handle<ave0::Surface, RenderSurface>(RenderSurface& obj) noexcept;
    template<> [[nodiscard]] const ave0::Surface*  native_handle<ave0::Surface, RenderSurface>(const RenderSurface& obj) noexcept;
    template<> [[nodiscard]] ave0::Swapchain*      native_handle<ave0::Swapchain, RenderSurface>(RenderSurface& obj) noexcept;
    template<> [[nodiscard]] const ave0::Swapchain* native_handle<ave0::Swapchain, RenderSurface>(const RenderSurface& obj) noexcept;
    template<> [[nodiscard]] ave0::SyncObjects*    native_handle<ave0::SyncObjects, RenderSurface>(RenderSurface& obj) noexcept;
    template<> [[nodiscard]] const ave0::SyncObjects* native_handle<ave0::SyncObjects, RenderSurface>(const RenderSurface& obj) noexcept;

    // RenderImage 底层特化
    template<> [[nodiscard]] ave0::OffscreenTarget*   native_handle<ave0::OffscreenTarget, RenderImage>(RenderImage& obj) noexcept;
    template<> [[nodiscard]] const ave0::OffscreenTarget* native_handle<ave0::OffscreenTarget, RenderImage>(const RenderImage& obj) noexcept;
    template<> [[nodiscard]] ave0::Image*          native_handle<ave0::Image, RenderImage>(RenderImage& obj) noexcept;
    template<> [[nodiscard]] const ave0::Image*    native_handle<ave0::Image, RenderImage>(const RenderImage& obj) noexcept;

    // RenderTarget 底层特化
    template<> [[nodiscard]] ave0::Swapchain*      native_handle<ave0::Swapchain, RenderTarget>(RenderTarget& obj) noexcept;
    template<> [[nodiscard]] const ave0::Swapchain* native_handle<ave0::Swapchain, RenderTarget>(const RenderTarget& obj) noexcept;
    template<> [[nodiscard]] ave0::OffscreenTarget*   native_handle<ave0::OffscreenTarget, RenderTarget>(RenderTarget& obj) noexcept;
    template<> [[nodiscard]] const ave0::OffscreenTarget* native_handle<ave0::OffscreenTarget, RenderTarget>(const RenderTarget& obj) noexcept;

} // namespace age0

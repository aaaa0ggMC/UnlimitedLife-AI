#include <age0/ave0_interop.h>
#include "internal/state_access.h"
#include "internal/target_state.h"

namespace age0 {

// ==================== Context ====================

template<>
ave0::Context* native_handle<ave0::Context, Context>(Context& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    return st ? &st->ave_ctx : nullptr;
}

template<>
const ave0::Context* native_handle<ave0::Context, Context>(const Context& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    return st ? &st->ave_ctx : nullptr;
}

template<>
ave0::Instance* native_handle<ave0::Instance, Context>(Context& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    return (st && st->instance.valid()) ? &st->instance : nullptr;
}

template<>
const ave0::Instance* native_handle<ave0::Instance, Context>(const Context& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    return (st && st->instance.valid()) ? &st->instance : nullptr;
}

template<>
ave0::PhysicalDevice* native_handle<ave0::PhysicalDevice, Context>(Context& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    return (st && st->physical_device.valid()) ? &st->physical_device : nullptr;
}

template<>
const ave0::PhysicalDevice* native_handle<ave0::PhysicalDevice, Context>(const Context& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    return (st && st->physical_device.valid()) ? &st->physical_device : nullptr;
}

template<>
ave0::Device* native_handle<ave0::Device, Context>(Context& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    return (st && st->device.valid()) ? &st->device : nullptr;
}

template<>
const ave0::Device* native_handle<ave0::Device, Context>(const Context& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    return (st && st->device.valid()) ? &st->device : nullptr;
}

template<>
ave0::CommandPool* native_handle<ave0::CommandPool, Context>(Context& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    return (st && st->command_pool.valid()) ? &st->command_pool : nullptr;
}

template<>
const ave0::CommandPool* native_handle<ave0::CommandPool, Context>(const Context& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    return (st && st->command_pool.valid()) ? &st->command_pool : nullptr;
}

template<>
ave0::UploadContext* native_handle<ave0::UploadContext, Context>(Context& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    return (st && st->upload_ctx.valid()) ? &st->upload_ctx : nullptr;
}

template<>
const ave0::UploadContext* native_handle<ave0::UploadContext, Context>(const Context& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    return (st && st->upload_ctx.valid()) ? &st->upload_ctx : nullptr;
}

// ==================== RenderSurface ====================

template<>
ave0::WindowBase* native_handle<ave0::WindowBase, RenderSurface>(RenderSurface& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    return st ? st->window.get() : nullptr;
}

template<>
const ave0::WindowBase* native_handle<ave0::WindowBase, RenderSurface>(const RenderSurface& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    return st ? st->window.get() : nullptr;
}

template<>
ave0::Surface* native_handle<ave0::Surface, RenderSurface>(RenderSurface& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    return (st && st->surface.valid()) ? &st->surface : nullptr;
}

template<>
const ave0::Surface* native_handle<ave0::Surface, RenderSurface>(const RenderSurface& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    return (st && st->surface.valid()) ? &st->surface : nullptr;
}

template<>
ave0::Swapchain* native_handle<ave0::Swapchain, RenderSurface>(RenderSurface& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    return (st && st->swapchain.valid()) ? &st->swapchain : nullptr;
}

template<>
const ave0::Swapchain* native_handle<ave0::Swapchain, RenderSurface>(const RenderSurface& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    return (st && st->swapchain.valid()) ? &st->swapchain : nullptr;
}

template<>
ave0::SyncObjects* native_handle<ave0::SyncObjects, RenderSurface>(RenderSurface& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    return (st && st->sync.valid()) ? &st->sync : nullptr;
}

template<>
const ave0::SyncObjects* native_handle<ave0::SyncObjects, RenderSurface>(const RenderSurface& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    return (st && st->sync.valid()) ? &st->sync : nullptr;
}

// ==================== RenderImage ====================

template<>
ave0::OffscreenTarget* native_handle<ave0::OffscreenTarget, RenderImage>(RenderImage& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    return (st && st->target.valid()) ? &st->target : nullptr;
}

template<>
const ave0::OffscreenTarget* native_handle<ave0::OffscreenTarget, RenderImage>(const RenderImage& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    return (st && st->target.valid()) ? &st->target : nullptr;
}

template<>
ave0::Image* native_handle<ave0::Image, RenderImage>(RenderImage& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    return (st && st->target.valid()) ? &st->target.color_image() : nullptr;
}

template<>
const ave0::Image* native_handle<ave0::Image, RenderImage>(const RenderImage& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    return (st && st->target.valid()) ? &st->target.color_image() : nullptr;
}

// ==================== RenderTarget ====================

template<>
ave0::Swapchain* native_handle<ave0::Swapchain, RenderTarget>(RenderTarget& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    if (!st || st->kind != RenderTargetKind::Surface || !st->surface) return nullptr;
    return st->surface->swapchain.valid() ? &st->surface->swapchain : nullptr;
}

template<>
const ave0::Swapchain* native_handle<ave0::Swapchain, RenderTarget>(const RenderTarget& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    if (!st || st->kind != RenderTargetKind::Surface || !st->surface) return nullptr;
    return st->surface->swapchain.valid() ? &st->surface->swapchain : nullptr;
}

template<>
ave0::OffscreenTarget* native_handle<ave0::OffscreenTarget, RenderTarget>(RenderTarget& obj) noexcept {
    auto& st = internal::StateAccess::get(obj);
    if (!st || st->kind != RenderTargetKind::Image || !st->image) return nullptr;
    return st->image->target.valid() ? &st->image->target : nullptr;
}

template<>
const ave0::OffscreenTarget* native_handle<ave0::OffscreenTarget, RenderTarget>(const RenderTarget& obj) noexcept {
    const auto& st = internal::StateAccess::get(obj);
    if (!st || st->kind != RenderTargetKind::Image || !st->image) return nullptr;
    return st->image->target.valid() ? &st->image->target : nullptr;
}

} // namespace age0

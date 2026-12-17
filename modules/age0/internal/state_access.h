#pragma once

#include <age0/context.h>
#include <age0/render_image.h>
#include <age0/render_surface.h>
#include <age0/render_target.h>
#include <age0/scene.h>
#include <age0/text.h>

#include <memory>

namespace age0::internal {

    /// 内部状态唯一受控访问器（对外仅保留 <age0/ave0_interop.h> 逃生舱）
    struct StateAccess {
        static const std::shared_ptr<ContextState>& get(const Context& o) noexcept { return o.m_state; }
        static const std::shared_ptr<RenderSurfaceState>& get(const RenderSurface& o) noexcept { return o.m_state; }
        static const std::shared_ptr<RenderImageState>& get(const RenderImage& o) noexcept { return o.m_state; }
        static const std::shared_ptr<RenderTargetState>& get(const RenderTarget& o) noexcept { return o.m_state; }
        static const std::shared_ptr<TextState>& get(const Text& o) noexcept { return o.m_state; }
        static const std::shared_ptr<ContextState>& context_of(const Scene& s) noexcept { return s.m_ctx; }
    };

} // namespace age0::internal

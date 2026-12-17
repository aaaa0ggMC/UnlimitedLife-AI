#include "internal/state_access.h"
#include "internal/target_state.h"

#include <age0/camera.h>
#include <age0/render_target.h>
#include <age0/scene.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace age0 {

namespace internal {

std::shared_ptr<ContextState> RenderTargetState::context() const noexcept {
    if (kind == RenderTargetKind::Surface && surface) return surface->ctx;
    if (kind == RenderTargetKind::Image && image)     return image->ctx;
    return {};
}

bool RenderTargetState::has_depth_attachment() const noexcept {
    if (kind == RenderTargetKind::Surface && surface) {
        if (surface->headless) return false;
        return !surface->depth_images.empty() && surface->depth_images[0].valid();
    }
    if (kind == RenderTargetKind::Image && image) {
        return image->target.has_depth();
    }
    return false;
}

bool RenderTargetState::validate_features(const RenderTargetFeatures& f, Reporter rep) const {
    if (f.lighting == FeaturePolicy::RequiredOn && f.preferred_light == LightingMode::Unlit) {
        rep.report(ErrorAge::NotSupported, "RenderTargetFeatures: lighting=RequiredOn is incompatible with preferred_light=Unlit");
        return false;
    }
    if (f.depth_test == FeaturePolicy::RequiredOn && kind != RenderTargetKind::None && !has_depth_attachment()) {
        rep.report(ErrorAge::NotSupported, "RenderTargetFeatures: depth_test=RequiredOn requires a depth attachment on the bound target");
        return false;
    }
    if (f.shadows == FeaturePolicy::RequiredOn) {
        if (f.lighting == FeaturePolicy::RequiredOff ||
            (f.lighting == FeaturePolicy::Optional && f.preferred_light == LightingMode::Unlit)) {
            rep.report(ErrorAge::NotSupported, "RenderTargetFeatures: shadows=RequiredOn is incompatible with Unlit lighting");
            return false;
        }
        if (auto ctx = context(); ctx && ctx->device.valid() && !ctx->device.using_dynamic_rendering()) {
            rep.report(ErrorAge::NotSupported, "RenderTargetFeatures: shadows=RequiredOn requires dynamic rendering");
            return false;
        }
    }
    return true;
}

LightingMode RenderTargetState::resolve_lighting_mode() const noexcept {
    if (features.lighting == FeaturePolicy::RequiredOff) {
        return LightingMode::Unlit;
    }
    if (features.lighting == FeaturePolicy::Optional) {
        return features.preferred_light;
    }
    // RequiredOn
    return (features.preferred_light == LightingMode::Unlit)
        ? LightingMode::Pbr
        : features.preferred_light;
}

bool RenderTargetState::resolve_depth_test() const noexcept {
    if (features.depth_test == FeaturePolicy::RequiredOff) {
        return false;
    }
    if (features.depth_test == FeaturePolicy::RequiredOn) {
        return has_depth_attachment();
    }
    return has_depth_attachment();
}

bool RenderTargetState::resolve_shadows_enabled() const noexcept {
    if (resolve_lighting_mode() == LightingMode::Unlit) {
        return false;
    }
    if (features.shadows == FeaturePolicy::RequiredOff) {
        return false;
    }
    if (auto ctx = context(); ctx && ctx->device.valid() && !ctx->device.using_dynamic_rendering()) {
        return false;
    }
    return true;
}


bool RenderTargetState::ensure_render_pass_began(Reporter rep) {
    if (render_pass_active) return true;
    if (!recording || active_cmd == VK_NULL_HANDLE) return false;

    if (kind == RenderTargetKind::Surface && surface) {
        auto& sf = *surface;
        if (sf.headless) {
            render_pass_active = true;
            return true;
        }
        const auto& dev = sf.ctx->device;
        const VkCommandBuffer cmd = active_cmd;
        const u32 image_index = active_image_index;
        const VkExtent2D ext = sf.swapchain.extent();
        const bool has_depth = !sf.depth_images.empty() && sf.depth_images[image_index].valid();

        if (dev.using_dynamic_rendering()) {
            ave0::UploadContext::cmd_image_barrier(
                cmd,
                sf.swapchain.images()[image_index],
                VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                0,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
            );

            VkRenderingAttachmentInfo color_att {};
            color_att.sType            = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            color_att.imageView        = sf.swapchain.views()[image_index].handle();
            color_att.imageLayout      = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color_att.loadOp           = VK_ATTACHMENT_LOAD_OP_CLEAR;
            color_att.storeOp          = VK_ATTACHMENT_STORE_OP_STORE;
            color_att.clearValue.color = { { pending_clear_color.r, pending_clear_color.g, pending_clear_color.b, pending_clear_color.a } };

            VkRenderingAttachmentInfo depth_att {};
            bool has_stencil = false;
            if (has_depth) {
                const auto& dimg = sf.depth_images[image_index];
                has_stencil = ave0::format_has_stencil(dimg.format());
                ave0::UploadContext::cmd_image_barrier(
                    cmd,
                    dimg.handle(),
                    VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                    { dimg.aspect(), 0, 1, 0, 1 }
                );
                depth_att.sType                   = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                depth_att.imageView               = dimg.view();
                depth_att.imageLayout             = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                depth_att.loadOp                  = VK_ATTACHMENT_LOAD_OP_CLEAR;
                depth_att.storeOp                 = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                depth_att.clearValue.depthStencil = { 1.0f, 0 };
            }

            VkRenderingInfo ri {};
            ri.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
            ri.renderArea           = { { 0, 0 }, ext };
            ri.layerCount           = 1;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments    = &color_att;
            ri.pDepthAttachment     = has_depth ? &depth_att : nullptr;
            ri.pStencilAttachment   = has_stencil ? &depth_att : nullptr;
            dev.cmd_begin_rendering(cmd, ri);
        } else {
            std::array<VkClearValue, 2> clears {};
            clears[0].color        = { { pending_clear_color.r, pending_clear_color.g, pending_clear_color.b, pending_clear_color.a } };
            clears[1].depthStencil = { 1.0f, 0 };
            VkRenderPassBeginInfo rpbi {};
            rpbi.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            rpbi.renderPass      = sf.legacy_render_pass.handle();
            rpbi.framebuffer     = sf.legacy_framebuffers[image_index].handle();
            rpbi.renderArea      = { { 0, 0 }, ext };
            rpbi.clearValueCount = has_depth ? 2u : 1u;
            rpbi.pClearValues    = clears.data();
            vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        }

        VkViewport vp { 0.0f, 0.0f, static_cast<f32>(ext.width), static_cast<f32>(ext.height), 0.0f, 1.0f };
        VkRect2D sc { { 0, 0 }, ext };
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &sc);
        render_pass_active = true;
        return true;
    }

    if (kind == RenderTargetKind::Image && image) {
        if (!has_saved_image_layouts) {
            saved_image_color_layout = image->target.color_image().layout();
            if (image->target.has_depth()) {
                saved_image_depth_layout = image->target.depth_image().layout();
            }
            has_saved_image_layouts = true;
        }
        image->target.begin(
            active_cmd,
            pending_clear_color.r,
            pending_clear_color.g,
            pending_clear_color.b,
            pending_clear_color.a
        );
        render_pass_active = true;
        return true;
    }

    (void)rep;
    return false;
}


bool RenderTargetState::flush_pending_gpu_writes(Reporter rep) {
    if (frame_material_count > 0 && !light_ubo_slots.empty()) {
        const usize slot_idx = static_cast<usize>(active_frame_slot) % light_ubo_slots.size();
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(frame_material_count) * sizeof(GpuMaterialData);
        if (!light_ubo_slots[slot_idx].materials_ssbo.flush(0, bytes, rep)) {
            return false;
        }
    }
    if (frame_unlit_material_count > 0 && !unlit_material_slots.empty()) {
        const usize slot_idx = static_cast<usize>(active_frame_slot) % unlit_material_slots.size();
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(frame_unlit_material_count) * sizeof(GpuMaterialData);
        if (!unlit_material_slots[slot_idx].materials_ssbo.flush(0, bytes, rep)) {
            return false;
        }
    }
    if (!text_instance_arenas.empty()) {
        const usize slot_idx = static_cast<usize>(active_frame_slot) % text_instance_arenas.size();
        const auto& arena = text_instance_arenas[slot_idx];
        if (arena.valid() && arena.used() > 0) {
            if (!arena.buffer().flush(0, arena.used(), rep)) {
                return false;
            }
        }
    }
    return true;
}

void RenderTargetState::commit_pending_frame_state() noexcept {
    if (has_pending_shadow_state) {
        shadow_atlas_layout      = pending_shadow_atlas_layout;
        shadow_atlas_initialized = pending_shadow_atlas_initialized;
        shadow_frame_counter     = pending_shadow_frame_counter;
        shadow_rr_cursor         = pending_shadow_rr_cursor;
        shadow_tile_cache        = pending_shadow_tile_cache;
        has_pending_shadow_state = false;
    }
    has_saved_image_layouts = false;
}

void RenderTargetState::discard_pending_frame_state() noexcept {
    has_pending_shadow_state = false;
    if (has_saved_image_layouts && kind == RenderTargetKind::Image && image && image->target.valid()) {
        image->target.color_image().set_layout(saved_image_color_layout);
        if (image->target.has_depth()) {
            image->target.depth_image().set_layout(saved_image_depth_layout);
        }
        has_saved_image_layouts = false;
    }
}

void RenderTargetState::release_recording_ownership() noexcept {
    if (counted_active_recorder) {
        if (auto ctx = context()) {
            (void)ctx->active_recording_targets.fetch_sub(1u, std::memory_order_acq_rel);
        }
        counted_active_recorder = false;
    }
    if (kind == RenderTargetKind::Surface && surface) {
        surface->release_recorder(this);
    } else if (kind == RenderTargetKind::Image && image) {
        image->release_recorder(this);
    }
}


void RenderTargetState::abort_if_recording() noexcept {
    pending_text_instances.clear();
    if (!recording) return;
    discard_pending_frame_state();
    if (kind == RenderTargetKind::Surface && surface && !surface->headless) {
        surface->sync_needs_recovery = true;
        surface->swapchain_dirty = true;
    }
    recording                  = false;
    render_pass_active         = false;
    active_cmd                 = VK_NULL_HANDLE;
    last_bound_object_pipeline = VK_NULL_HANDLE;
    last_bound_light_ds        = VK_NULL_HANDLE;
    release_recording_ownership();
}

void RenderTargetState::sync_bound_camera(Extent2D ext) noexcept {
    if (custom_vp_override || !camera_entity.is_valid()) {
        return;
    }
    const auto life = camera_scene_lifetime.lock();
    Scene* const sc = (life && life->alive) ? life->scene : nullptr;
    if (!sc || !sc->valid() || !sc->is_valid(camera_entity)) {
        camera_scene_lifetime.reset();
        camera_entity = alib0::ecs::Entity::null();
        has_custom_vp = false;
        return;
    }
    auto* tf     = sc->get_raw<Transform>(camera_entity);
    auto* viewer = sc->get_raw<Viewer>(camera_entity);
    auto* proj   = sc->get_raw<Projector>(camera_entity);
    if (!tf || !viewer || !proj) {
        return;
    }
    if (camera_auto_viewport && !ext.empty()) {
        proj->set_viewport(static_cast<f32>(ext.width), static_cast<f32>(ext.height));
    }
    custom_vp       = viewer->build_vp_matrix(*tf, *proj);
    cached_view     = viewer->view_matrix;
    cached_proj     = proj->proj_matrix;
    cached_is_ortho = (proj->kind == ProjectionKind::Orthographic);
    cached_near     = cached_is_ortho ? proj->ortho_near : proj->near_plane;
    cached_far      = cached_is_ortho ? proj->ortho_far  : proj->far_plane;
    has_custom_vp   = true;
}


} // namespace internal

RenderTarget::RenderTarget(RenderSurface& surface) noexcept {
    try {
        (void)bind(surface, Reporter::silent());
    } catch (...) {
    }
}

RenderTarget::RenderTarget(RenderSurface& surface, const RenderTargetFeatures& features, Reporter rep) noexcept {
    try {
        if (bind(surface, rep)) {
            (void)set_features(features, rep);
        }
    } catch (...) {
    }
}

RenderTarget::RenderTarget(RenderImage& image) noexcept {
    try {
        (void)bind(image, Reporter::silent());
    } catch (...) {
    }
}

RenderTarget::RenderTarget(RenderImage& image, const RenderTargetFeatures& features, Reporter rep) noexcept {
    try {
        if (bind(image, rep)) {
            (void)set_features(features, rep);
        }
    } catch (...) {
    }
}

RenderTarget::~RenderTarget() {
    unbind();
}

RenderTarget::RenderTarget(RenderTarget&& other) noexcept = default;
RenderTarget& RenderTarget::operator=(RenderTarget&& other) noexcept = default;

bool RenderTarget::bind(RenderSurface& surface, Reporter rep) {
    if (!surface.valid()) {
        rep.report(ErrorAge::InvalidArgument, "RenderTarget::bind(RenderSurface&) requires a valid RenderSurface");
        return false;
    }
    unbind();
    auto st = std::make_shared<internal::RenderTargetState>();
    st->kind    = RenderTargetKind::Surface;
    st->surface = internal::StateAccess::get(surface);
    m_state = std::move(st);
    return true;
}

bool RenderTarget::bind(RenderImage& image, Reporter rep) {
    if (!image.valid()) {
        rep.report(ErrorAge::InvalidArgument, "RenderTarget::bind(RenderImage&) requires a valid RenderImage");
        return false;
    }
    unbind();
    auto st = std::make_shared<internal::RenderTargetState>();
    st->kind  = RenderTargetKind::Image;
    st->image = internal::StateAccess::get(image);
    m_state = std::move(st);
    return true;
}

void RenderTarget::unbind() noexcept {
    if (m_state) {
        m_state->abort_if_recording();
        m_state.reset();
    }
}

bool RenderTarget::is_bound() const noexcept {
    return m_state && m_state->kind != RenderTargetKind::None;
}

RenderTargetKind RenderTarget::kind() const noexcept {
    return m_state ? m_state->kind : RenderTargetKind::None;
}

Extent2D RenderTarget::size() const noexcept {
    if (!m_state) return {};
    if (m_state->kind == RenderTargetKind::Surface && m_state->surface) {
        if (m_state->surface->headless) {
            const auto ext = m_state->surface->window->framebuffer_size();
            return Extent2D { ext.width, ext.height };
        }
        if (m_state->surface->swapchain.valid()) {
            const auto ext = m_state->surface->swapchain.extent();
            return Extent2D { ext.width, ext.height };
        }
        return m_state->surface->logical_size;
    }
    if (m_state->kind == RenderTargetKind::Image && m_state->image) {
        const auto ext = m_state->image->target.extent();
        return Extent2D { ext.width, ext.height };
    }
    return {};
}

void RenderTarget::set_view_projection(const mat4& vp) noexcept {
    if (m_state) {
        m_state->custom_vp          = vp;
        m_state->has_custom_vp      = true;
        m_state->custom_vp_override = true;
        m_state->cached_view        = mat4(1.0f);
        m_state->cached_proj        = vp;
    }
}

void RenderTarget::reset_view_projection() noexcept {
    if (m_state) {
        m_state->custom_vp          = mat4(1.0f);
        m_state->has_custom_vp      = false;
        m_state->custom_vp_override = false;
    }
}

mat4 RenderTarget::view_projection() const noexcept {
    if (m_state) {
        m_state->sync_bound_camera(size());
        if (m_state->has_custom_vp) {
            return m_state->custom_vp;
        }
    }
    const auto ext = size();
    if (ext.empty()) return mat4(1.0f);
    // Vulkan 正高度视口下 NDC Y=-1 为屏幕顶部，(0,0) 映射至左上角 (-1,-1)
    return glm::ortho(0.0f, static_cast<f32>(ext.width), 0.0f, static_cast<f32>(ext.height), -1.0f, 1.0f);
}

bool RenderTarget::bind_camera(Camera& camera, bool auto_viewport, Reporter rep) {
    if (!camera.valid() || camera.scene() == nullptr) {
        rep.report(ErrorAge::InvalidArgument, "RenderTarget::bind_camera(Camera&) received invalid Camera");
        return false;
    }
    return bind_camera(*camera.scene(), camera.entity(), auto_viewport, rep);
}

bool RenderTarget::bind_camera(
    Scene& scene,
    alib0::ecs::Entity camera_entity,
    bool auto_viewport,
    Reporter rep
) {
    if (!is_bound()) {
        rep.report(ErrorAge::NotInitialized, "RenderTarget::bind_camera requires a bound RenderTarget");
        return false;
    }
    if (!scene.valid() || !scene.is_valid(camera_entity)) {
        rep.report(ErrorAge::InvalidArgument, "RenderTarget::bind_camera received invalid Scene or Entity");
        return false;
    }
    if (!scene.has<Transform>(camera_entity) || !scene.has<Viewer>(camera_entity) || !scene.has<Projector>(camera_entity)) {
        rep.report(ErrorAge::InvalidArgument, "RenderTarget::bind_camera requires entity to have Transform, Viewer, and Projector components");
        return false;
    }
    m_state->camera_scene_lifetime = scene.lifetime_token();
    m_state->camera_entity         = camera_entity;
    m_state->camera_auto_viewport  = auto_viewport;
    m_state->custom_vp_override    = false;
    m_state->sync_bound_camera(size());
    return true;
}

void RenderTarget::unbind_camera() noexcept {
    if (m_state) {
        m_state->camera_scene_lifetime.reset();
        m_state->camera_entity = alib0::ecs::Entity::null();
        m_state->has_custom_vp = false;
    }
}

bool RenderTarget::has_camera() const noexcept {
    if (!m_state || !m_state->camera_entity.is_valid()) {
        return false;
    }
    const auto life = m_state->camera_scene_lifetime.lock();
    return life
        && life->alive
        && life->scene != nullptr
        && life->scene->valid()
        && life->scene->is_valid(m_state->camera_entity);
}

alib0::ecs::Entity RenderTarget::camera_entity() const noexcept {
    return has_camera() ? m_state->camera_entity : alib0::ecs::Entity::null();
}

void RenderTarget::sync_camera() noexcept {
    if (m_state) {
        m_state->custom_vp_override = false;
        m_state->sync_bound_camera(size());
    }
}

bool RenderTarget::set_features(const RenderTargetFeatures& features, Reporter rep) {
    if (!m_state) {
        rep.report(ErrorAge::NotInitialized, "RenderTarget::set_features requires a bound RenderTarget");
        return false;
    }
    if (!m_state->validate_features(features, rep)) {
        return false;
    }
    m_state->features = features;
    m_state->last_bound_object_pipeline = VK_NULL_HANDLE;
    m_state->last_bound_light_ds        = VK_NULL_HANDLE;
    return true;
}

const RenderTargetFeatures& RenderTarget::features() const noexcept {
    static constexpr RenderTargetFeatures kDefaultFeatures {};
    return m_state ? m_state->features : kDefaultFeatures;
}

void RenderTarget::set_lighting_mode(LightingMode mode) noexcept {
    if (!m_state) return;
    if (mode == LightingMode::Unlit) {
        m_state->features.lighting        = FeaturePolicy::RequiredOff;
        m_state->features.preferred_light = LightingMode::Unlit;
    } else {
        if (m_state->features.lighting == FeaturePolicy::RequiredOff) {
            m_state->features.lighting = FeaturePolicy::Optional;
        }
        m_state->features.preferred_light = mode;
    }
    m_state->last_bound_object_pipeline = VK_NULL_HANDLE;
    m_state->last_bound_light_ds        = VK_NULL_HANDLE;
}

LightingMode RenderTarget::lighting_mode() const noexcept {
    return resolved_lighting_mode();
}

LightingMode RenderTarget::resolved_lighting_mode() const noexcept {
    return m_state ? m_state->resolve_lighting_mode() : LightingMode::Pbr;
}

void RenderTarget::set_shader(ShaderId id) noexcept {
    if (!m_state) return;
    m_state->active_shader_id = (id == kInvalidShaderId) ? kBuiltinObjectShaderId : id;
    m_state->last_bound_object_pipeline = VK_NULL_HANDLE;
    m_state->last_bound_light_ds        = VK_NULL_HANDLE;
}

ShaderId RenderTarget::shader() const noexcept {
    return m_state ? m_state->active_shader_id : kBuiltinObjectShaderId;
}

bool RenderTarget::has_light_ubo_allocated() const noexcept {
    return m_state && !m_state->light_ubo_slots.empty();
}

bool RenderTarget::shadows_enabled() const noexcept {
    return m_state && m_state->resolve_shadows_enabled();
}

bool RenderTarget::has_shadow_atlas_allocated() const noexcept {
    return m_state && m_state->shadow_atlas_image.valid();
}

u32 RenderTarget::frame_shadow_tiles_rendered() const noexcept {
    return m_state ? m_state->frame_shadow_tiles_rendered : 0;
}

u32 RenderTarget::frame_shadow_tiles_active() const noexcept {
    return m_state ? m_state->frame_shadow_tiles_active : 0;
}

void RenderTarget::set_frustum_culling(bool enabled) noexcept {
    if (m_state) m_state->frustum_culling_enabled = enabled;
}

bool RenderTarget::frustum_culling() const noexcept {
    return m_state ? m_state->frustum_culling_enabled : true;
}

u32 RenderTarget::frame_culled_count() const noexcept {
    return m_state ? m_state->frame_culled : 0;
}

u32 RenderTarget::frame_drawn_count() const noexcept {
    return m_state ? m_state->frame_drawn : 0;
}

bool RenderTarget::is_recording() const noexcept {
    return m_state && m_state->recording;
}

bool RenderTarget::begin_frame(Color clear_color, Reporter rep) {
    if (!is_bound()) {
        rep.report(ErrorAge::NotInitialized, "RenderTarget::begin_frame called on unbound target");
        return false;
    }
    if (m_state->recording) {
        rep.report(ErrorAge::FrameFailed, "RenderTarget::begin_frame called while a frame is already recording");
        return false;
    }

    if (m_state->kind == RenderTargetKind::Surface) {
        auto& sf = *m_state->surface;
        if (!sf.try_acquire_recorder(m_state.get())) {
            rep.report(ErrorAge::FrameFailed, "RenderTarget::begin_frame: target RenderSurface is already being recorded by another RenderTarget");
            return false;
        }
        bool committed = false;
        struct Guard {
            internal::RenderSurfaceState& sf;
            internal::RenderTargetState* owner;
            bool& committed;
            ~Guard() noexcept {
                if (!committed) sf.release_recorder(owner);
            }
        } guard { sf, m_state.get(), committed };

        if (sf.headless) {
            if (!sf.window || sf.window->framebuffer_size().empty()) return false;
            m_state->sync_bound_camera(size());
            m_state->recording = true;
            committed = true;
            return true;
        }

        if (sf.suspended || sf.swapchain_dirty || sf.sync_needs_recovery || !sf.swapchain.valid()) {
            if (!sf.recreate_swapchain(rep, m_state.get())) {
                return false;
            }
            if (sf.suspended) {
                return false;
            }
        }

        const auto& dev = sf.ctx->device;
        const u32 slot  = sf.current_frame;
        if (!sf.sync.wait_frame(slot, ave0::ave0_default_acquire_timeout_ns, rep)) {
            rep.report(ErrorAge::FrameFailed, "Timed out waiting for in-flight frame fence");
            return false;
        }

        u32 image_index = 0;
        const VkResult acq = vkAcquireNextImageKHR(
            dev.handle(),
            sf.swapchain.handle(),
            ave0::ave0_default_acquire_timeout_ns,
            sf.sync.frame(slot).image_available,
            VK_NULL_HANDLE,
            &image_index
        );

        if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
            sf.swapchain_dirty = true;
            (void)sf.recreate_swapchain(rep, m_state.get());
            return false;
        }
        if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
            rep.report(ErrorAge::FrameFailed, "vkAcquireNextImageKHR failed (VkResult={})", static_cast<int>(acq));
            sf.sync_needs_recovery = true;
            return false;
        }

        if (!sf.sync.wait_image_in_flight(image_index, slot, ave0::ave0_default_acquire_timeout_ns, rep)) {
            rep.report(ErrorAge::FrameFailed, "Failed waiting for swapchain image in flight");
            sf.sync_needs_recovery = true;
            return false;
        }

        VkCommandBuffer cmd = sf.frame_cmds[slot];
        if (vkResetCommandBuffer(cmd, 0) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "vkResetCommandBuffer failed");
            sf.sync_needs_recovery = true;
            return false;
        }

        VkCommandBufferBeginInfo bi {};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(cmd, &bi) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "vkBeginCommandBuffer failed");
            sf.sync_needs_recovery = true;
            return false;
        }

        const VkExtent2D ext = sf.swapchain.extent();

        m_state->active_frame_slot                = slot;
        m_state->active_image_index               = image_index;
        m_state->active_cmd                       = cmd;
        m_state->last_acquire_result              = acq;
        m_state->pending_clear_color              = clear_color;
        m_state->render_pass_active               = false;
        m_state->recording                        = true;
        m_state->frame_culled                     = 0;
        m_state->frame_drawn                      = 0;
        m_state->frame_material_count             = 0;
        m_state->frame_unlit_material_count       = 0;
        m_state->frame_material_overflow_reported = false;
        m_state->frame_lights_uploaded            = false;
        m_state->frame_shadows_rendered           = false;
        m_state->has_pending_shadow_state         = false;
        m_state->has_saved_image_layouts          = false;
        m_state->frame_shadow_tiles_rendered      = 0;
        m_state->frame_shadow_tiles_active        = 0;
        m_state->last_bound_object_pipeline       = VK_NULL_HANDLE;
        m_state->last_bound_light_ds              = VK_NULL_HANDLE;
        m_state->pending_text_instances.clear();
        m_state->sync_bound_camera(Extent2D { ext.width, ext.height });
        if (m_state->shadow_atlas_image.valid()) {
            m_state->sync_active_slot_shadow_descriptor(*sf.ctx);
        }
        if (sf.ctx->text_system_ready) {
            sf.ctx->glyph_pool.begin_frame();
        }
        if (!m_state->text_instance_arenas.empty()) {
            m_state->text_instance_arenas[static_cast<usize>(slot) % m_state->text_instance_arenas.size()].reset();
        }
        (void)sf.ctx->active_recording_targets.fetch_add(1u, std::memory_order_acq_rel);
        m_state->counted_active_recorder = true;
        committed = true;
        return true;
    }

    // RenderTargetKind::Image
    auto& img = *m_state->image;
    if (img.device_lost) {
        rep.report(ErrorAge::FrameFailed, "RenderTarget::begin_frame: RenderImage is in device-lost state");
        return false;
    }
    if (!img.try_acquire_recorder(m_state.get())) {
        rep.report(ErrorAge::FrameFailed, "RenderTarget::begin_frame: target RenderImage is already being recorded by another RenderTarget");
        return false;
    }
    bool committed = false;
    struct ImgGuard {
        internal::RenderImageState& img;
        internal::RenderTargetState* owner;
        bool& committed;
        ~ImgGuard() noexcept {
            if (!committed) img.release_recorder(owner);
        }
    } img_guard { img, m_state.get(), committed };

    const auto& dev = img.ctx->device;

    if (img.fence_needs_recreate) {
        if (img.fence != VK_NULL_HANDLE) {
            vkDestroyFence(dev.handle(), img.fence, nullptr);
            img.fence = VK_NULL_HANDLE;
        }
        VkFenceCreateInfo fci {};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (vkCreateFence(dev.handle(), &fci, nullptr, &img.fence) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "Failed to recreate RenderImage fence after submit failure");
            return false;
        }
        img.fence_needs_recreate = false;
        img.fence_pending = false;
    } else if (img.fence_pending) {
        if (vkWaitForFences(dev.handle(), 1, &img.fence, VK_TRUE, ave0::ave0_default_acquire_timeout_ns) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "Timed out waiting for RenderImage fence");
            return false;
        }
        img.fence_pending = false;
    }

    if (vkResetCommandBuffer(img.cmd, 0) != VK_SUCCESS) {
        rep.report(ErrorAge::FrameFailed, "vkResetCommandBuffer failed for RenderImage");
        return false;
    }

    VkCommandBufferBeginInfo bi {};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(img.cmd, &bi) != VK_SUCCESS) {
        rep.report(ErrorAge::FrameFailed, "vkBeginCommandBuffer failed for RenderImage");
        return false;
    }

    m_state->active_frame_slot                = 0;
    m_state->active_cmd                       = img.cmd;
    m_state->pending_clear_color              = clear_color;
    m_state->render_pass_active               = false;
    m_state->recording                        = true;
    m_state->frame_culled                     = 0;
    m_state->frame_drawn                      = 0;
    m_state->frame_material_count             = 0;
    m_state->frame_unlit_material_count       = 0;
    m_state->frame_material_overflow_reported = false;
    m_state->frame_lights_uploaded            = false;
    m_state->frame_shadows_rendered           = false;
    m_state->has_pending_shadow_state         = false;
    m_state->has_saved_image_layouts          = false;
    m_state->frame_shadow_tiles_rendered      = 0;
    m_state->frame_shadow_tiles_active        = 0;
    m_state->last_bound_object_pipeline       = VK_NULL_HANDLE;
    m_state->last_bound_light_ds              = VK_NULL_HANDLE;
    m_state->pending_text_instances.clear();
    m_state->sync_bound_camera(size());
    if (m_state->shadow_atlas_image.valid()) {
        m_state->sync_active_slot_shadow_descriptor(*img.ctx);
    }
    if (img.ctx->text_system_ready) {
        img.ctx->glyph_pool.begin_frame();
    }
    if (!m_state->text_instance_arenas.empty()) {
        m_state->text_instance_arenas[0].reset();
    }
    (void)img.ctx->active_recording_targets.fetch_add(1u, std::memory_order_acq_rel);
    m_state->counted_active_recorder = true;
    committed = true;
    return true;
}


bool RenderTarget::end_frame(Reporter rep) {
    if (!is_recording()) {
        rep.report(ErrorAge::FrameFailed, "RenderTarget::end_frame called without an active frame");
        return false;
    }

    if (m_state->kind == RenderTargetKind::Surface) {
        auto& sf = *m_state->surface;
        if (sf.headless) {
            m_state->pending_text_instances.clear();
            m_state->recording = false;
            m_state->render_pass_active = false;
            m_state->release_recording_ownership();
            return true;
        }

        if (!m_state->ensure_render_pass_began(rep)) {
            m_state->abort_if_recording();
            return false;
        }
        if (!m_state->flush_text_batch(rep)) {
            m_state->abort_if_recording();
            return false;
        }
        if (!m_state->flush_pending_gpu_writes(rep)) {
            m_state->abort_if_recording();
            return false;
        }

        const auto& dev = sf.ctx->device;
        const VkCommandBuffer cmd = m_state->active_cmd;
        const u32 slot = m_state->active_frame_slot;
        const u32 image_index = m_state->active_image_index;

        if (dev.using_dynamic_rendering()) {
            dev.cmd_end_rendering(cmd);
            ave0::UploadContext::cmd_image_barrier(
                cmd,
                sf.swapchain.images()[image_index],
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                0,
                { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
            );
        } else {
            vkCmdEndRenderPass(cmd);
        }

        if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "vkEndCommandBuffer failed");
            m_state->abort_if_recording();
            return false;
        }

        if (!sf.sync.reset_frame(slot, rep)) {
            rep.report(ErrorAge::FrameFailed, "Failed to reset frame fence");
            m_state->abort_if_recording();
            return false;
        }

        const auto& frame_sync = sf.sync.frame(slot);
        const VkSemaphore render_finished = sf.sync.render_finished(image_index);
        const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

        VkSubmitInfo si {};
        si.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.waitSemaphoreCount   = 1;
        si.pWaitSemaphores      = &frame_sync.image_available;
        si.pWaitDstStageMask    = &wait_stage;
        si.commandBufferCount   = 1;
        si.pCommandBuffers      = &cmd;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores    = &render_finished;

        VkResult sub = VK_SUCCESS;
        VkResult pres = VK_SUCCESS;
        {
            std::lock_guard lock(sf.ctx->queue_mutex);
            sub = vkQueueSubmit(dev.graphics_queue(), 1, &si, frame_sync.in_flight);
            if (sub == VK_SUCCESS) {
                const VkSwapchainKHR sw_handle = sf.swapchain.handle();
                VkPresentInfoKHR pi {};
                pi.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
                pi.waitSemaphoreCount = 1;
                pi.pWaitSemaphores    = &render_finished;
                pi.swapchainCount     = 1;
                pi.pSwapchains        = &sw_handle;
                pi.pImageIndices      = &image_index;
                pres = vkQueuePresentKHR(dev.present_queue(), &pi);
            }
        }
        if (sub != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "vkQueueSubmit failed (VkResult={})", static_cast<int>(sub));
            m_state->abort_if_recording();
            return false;
        }
        m_state->commit_pending_frame_state();
        sf.current_frame = (slot + 1) % sf.sync.frame_count();
        m_state->recording                  = false;
        m_state->render_pass_active         = false;
        m_state->active_cmd                 = VK_NULL_HANDLE;
        m_state->last_bound_object_pipeline = VK_NULL_HANDLE;
        m_state->last_bound_light_ds        = VK_NULL_HANDLE;
        m_state->release_recording_ownership();

        if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR || m_state->last_acquire_result == VK_SUBOPTIMAL_KHR) {
            sf.swapchain_dirty = true;
            return true;
        }
        if (pres != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "vkQueuePresentKHR failed (VkResult={})", static_cast<int>(pres));
            sf.sync_needs_recovery = true;
            return false;
        }
        return true;
    }

    // RenderTargetKind::Image
    if (!m_state->ensure_render_pass_began(rep)) {
        m_state->abort_if_recording();
        return false;
    }
    if (!m_state->flush_text_batch(rep)) {
        m_state->abort_if_recording();
        return false;
    }
    if (!m_state->flush_pending_gpu_writes(rep)) {
        m_state->abort_if_recording();
        return false;
    }

    auto& img = *m_state->image;
    const auto& dev = img.ctx->device;

    img.target.end(img.cmd);
    m_state->render_pass_active = false;
    if (vkEndCommandBuffer(img.cmd) != VK_SUCCESS) {
        rep.report(ErrorAge::FrameFailed, "vkEndCommandBuffer failed for RenderImage");
        m_state->abort_if_recording();
        return false;
    }

    if (vkResetFences(dev.handle(), 1, &img.fence) != VK_SUCCESS) {
        rep.report(ErrorAge::FrameFailed, "vkResetFences failed for RenderImage");
        img.fence_needs_recreate = true;
        m_state->abort_if_recording();
        return false;
    }

    VkSubmitInfo si {};
    si.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers    = &img.cmd;

    VkResult sub = VK_SUCCESS;
    {
        std::lock_guard lock(img.ctx->queue_mutex);
        sub = vkQueueSubmit(dev.graphics_queue(), 1, &si, img.fence);
    }
    if (sub != VK_SUCCESS) {
        rep.report(ErrorAge::FrameFailed, "vkQueueSubmit failed for RenderImage (VkResult={})", static_cast<int>(sub));
        img.fence_needs_recreate = true;
        if (sub == VK_ERROR_DEVICE_LOST) {
            img.device_lost = true;
        }
        m_state->abort_if_recording();
        return false;
    }

    img.fence_pending = true;
    m_state->commit_pending_frame_state();
    m_state->recording                  = false;
    m_state->active_cmd                 = VK_NULL_HANDLE;
    m_state->last_bound_object_pipeline = VK_NULL_HANDLE;
    m_state->last_bound_light_ds        = VK_NULL_HANDLE;
    m_state->release_recording_ownership();

    if (vkWaitForFences(dev.handle(), 1, &img.fence, VK_TRUE, ave0::ave0_default_acquire_timeout_ns) != VK_SUCCESS) {
        rep.report(ErrorAge::FrameFailed, "Timed out waiting for RenderImage submission");
        return false;
    }
    img.fence_pending = false;
    img.has_valid_content = true;
    return true;
}

} // namespace age0

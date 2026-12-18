#pragma once

#include "surface_state.h"

#include <age0/render_target.h>
#include <age0/scene.h>

#include <array>
#include <memory>
#include <span>
#include <vector>

namespace age0::internal {

    struct RenderTargetState {
        RenderTargetKind kind { RenderTargetKind::None };
        std::shared_ptr<RenderSurfaceState> surface {};
        std::shared_ptr<RenderImageState> image {};
        FrameResources& frame_resources() noexcept {
            return surface ? surface->resources[active_frame_slot] : image->resources;
        }
        bool recording { false };
        bool render_pass_active { false };
        Color pending_clear_color { Color::cornflower() };
        u32 active_frame_slot { 0 };
        u32 active_image_index { 0 };
        VkCommandBuffer active_cmd { VK_NULL_HANDLE };
        VkResult last_acquire_result { VK_SUCCESS };
        mat4 custom_vp { 1.0f };
        mat4 cached_view { 1.0f };
        mat4 cached_proj { 1.0f };
        f32  cached_near { 0.1f };
        f32  cached_far  { 500.0f };
        bool cached_is_ortho { false };
        bool has_custom_vp { false };
        bool custom_vp_override { false };
        std::weak_ptr<internal::SceneLifetime> camera_scene_lifetime {};
        alib0::ecs::Entity camera_entity {};
        bool camera_auto_viewport { true };
        RenderTargetFeatures features {};
        ShaderId active_shader_id { kBuiltinObjectShaderId };
        bool frustum_culling_enabled { true };
        u32  layer_mask { 0xFFFFFFFFu };
        u32  frame_culled { 0 };
        u32  frame_drawn  { 0 };
        u32  frame_material_count { 0 };
        u32  frame_unlit_material_count { 0 };
        bool frame_material_overflow_reported { false };
        bool frame_lights_uploaded { false };
        bool frame_shadows_rendered { false };
        u64  shadow_frame_counter { 0 };
        u32  shadow_rr_cursor { 0 };
        u32  frame_shadow_tiles_rendered { 0 };
        u32  frame_shadow_tiles_active   { 0 };
        VkPipeline      last_bound_object_pipeline { VK_NULL_HANDLE };
        VkDescriptorSet last_bound_light_ds        { VK_NULL_HANDLE };
        std::vector<ave0::DefaultGlyphInstance> pending_text_instances {};
        std::vector<SubMesh> scratch_submeshes {};

        // Per-RenderTarget 多帧隔离的文字实例 Arena（避免跨在飞帧/跨目标覆盖）
        std::vector<ave0::MappedLinearArena> text_instance_arenas {};

        // Per-RenderTarget 多帧隔离的 Clustered Forward+ 光照/材质缓冲与 Cached Shadow Atlas
        ave0::Image shadow_atlas_image {};
        VkImageLayout shadow_atlas_layout { VK_IMAGE_LAYOUT_UNDEFINED };
        bool shadow_atlas_initialized { false };
        u64  shadow_atlas_generation { 0 };
        std::array<ShadowTileCacheState, age0_shadow_atlas_max_tiles> shadow_tile_cache {};

        // 录制期挂起的阴影/图像布局状态：仅在 vkQueueSubmit 成功后提交，取消或失败时丢弃回滚
        bool has_pending_shadow_state { false };
        VkImageLayout pending_shadow_atlas_layout { VK_IMAGE_LAYOUT_UNDEFINED };
        bool pending_shadow_atlas_initialized { false };
        u64  pending_shadow_frame_counter { 0 };
        u32  pending_shadow_rr_cursor { 0 };
        std::array<ShadowTileCacheState, age0_shadow_atlas_max_tiles> pending_shadow_tile_cache {};

        bool has_saved_image_layouts { false };
        VkImageLayout saved_image_color_layout { VK_IMAGE_LAYOUT_UNDEFINED };
        VkImageLayout saved_image_depth_layout { VK_IMAGE_LAYOUT_UNDEFINED };

        ave0::DescriptorPool light_ubo_pool {};
        std::vector<TargetLightUboSlot> light_ubo_slots {};
        ave0::DescriptorPool unlit_material_pool {};
        std::vector<TargetUnlitMaterialSlot> unlit_material_slots {};

        RenderTargetState() = default;
        RenderTargetState(const RenderTargetState&) = delete;
        RenderTargetState& operator=(const RenderTargetState&) = delete;

        ~RenderTargetState() noexcept {
            abort_if_recording();
            destroy_light_ubos();
        }

        [[nodiscard]] std::shared_ptr<ContextState> context() const noexcept;
        [[nodiscard]] bool has_depth_attachment() const noexcept;
        [[nodiscard]] bool validate_features(const RenderTargetFeatures& f, Reporter rep) const;
        [[nodiscard]] LightingMode resolve_lighting_mode() const noexcept;
        [[nodiscard]] bool resolve_depth_test() const noexcept;
        [[nodiscard]] bool resolve_shadows_enabled() const noexcept;

        bool ensure_render_pass_began(Reporter rep);
        bool ensure_light_ubo(Reporter rep);
        bool ensure_unlit_material_slots(Reporter rep);
        bool ensure_text_instance_arenas(Reporter rep);
        bool ensure_shadow_atlas(Reporter rep);
        void sync_active_slot_shadow_descriptor(ContextState& ctx) noexcept;
        void destroy_light_ubos() noexcept;
        u32  push_frame_material(const GpuMaterialData& mat, bool unlit, Reporter rep);
        bool flush_pending_gpu_writes(Reporter rep);
        void commit_pending_frame_state() noexcept;
        void discard_pending_frame_state() noexcept;
        void release_recording_ownership() noexcept;
        void render_shadow_atlas(
            std::span<ShadowCasterRequest> requests,
            std::span<const ShadowMeshDrawItem> casters,
            Reporter rep
        );
        void upload_and_cull_lights(
            const SceneLightHeaderUbo& header,
            std::span<const GpuLocalLight> lights,
            Reporter rep
        );
        [[nodiscard]] VkDescriptorSet active_light_descriptor_set() const noexcept;
        [[nodiscard]] VkDescriptorSet active_unlit_descriptor_set() const noexcept;

        void abort_if_recording() noexcept;
        bool flush_text_batch(Reporter rep);
        void sync_bound_camera(Extent2D ext) noexcept;
    };

} // namespace age0::internal

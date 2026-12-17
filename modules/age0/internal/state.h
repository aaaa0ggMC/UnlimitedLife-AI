#pragma once

#include <age0/camera.h>
#include <age0/context.h>
#include <age0/event.h>
#include <age0/input.h>
#include <age0/model.h>
#include <age0/render_image.h>
#include <age0/render_surface.h>
#include <age0/render_target.h>
#include <age0/scene.h>
#include <age0/text.h>

#include <ave0/ave0.h>

#include <array>
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace age0::internal {

    struct TextPipelineKey {
        TextBackend  backend { TextBackend::FastSdf };
        VkFormat     color_format { VK_FORMAT_UNDEFINED };
        VkFormat     depth_format { VK_FORMAT_UNDEFINED };
        VkRenderPass render_pass { VK_NULL_HANDLE };

        [[nodiscard]] bool operator==(const TextPipelineKey&) const noexcept = default;
    };

    struct TextPipelineEntry {
        TextPipelineKey    key {};
        ave0::GraphicsPass pass {};
    };

    struct ObjectPipelineKey {
        ShaderId     shader_id       { kBuiltinObjectShaderId };
        LightingMode lighting_mode   { LightingMode::Pbr };
        bool         depth_test      { true };
        bool         shadows_enabled { true };
        VkFormat     color_format    { VK_FORMAT_UNDEFINED };
        VkFormat     depth_format    { VK_FORMAT_UNDEFINED };
        VkRenderPass render_pass     { VK_NULL_HANDLE };

        [[nodiscard]] bool operator==(const ObjectPipelineKey&) const noexcept = default;
    };

    /// 对齐 cluster_cull.comp / default_object.frag std140 SceneLightHeader（272 bytes）
    struct alignas(16) SceneLightHeaderUbo {
        mat4       view_matrix             { 1.0f };
        mat4       inv_proj_matrix         { 1.0f };
        vec4       camera_pos_count        { 0.0f, 0.0f, 5.0f, 0.0f };
        vec4       dir_direction_intensity { 0.45f, 0.78f, 0.50f, 2.2f };
        vec4       dir_color_pad           { 1.0f, 0.96f, 0.88f, 0.0f };
        vec4       ambient_color_pad       { 0.15f, 0.20f, 0.28f, 0.0f };
        vec4       material_base_color     { 0.78f, 0.86f, 0.82f, 1.0f };
        vec4       material_pbr            { 0.08f, 0.38f, 0.45f, 48.0f };
        vec4       cluster_params          { 0.1f, 500.0f, 8.517193f, 0.0f };
        glm::uvec4 cluster_dims            { age0_cluster_dim_x, age0_cluster_dim_y, age0_cluster_dim_z, age0_cluster_max_lights_per_cluster };
        vec4       viewport_size           { 1280.0f, 720.0f, 1.0f / 1280.0f, 1.0f / 720.0f };
    };
    static_assert(sizeof(SceneLightHeaderUbo) == 272, "SceneLightHeaderUbo must match std140 layout (272 bytes)");

    /// 对齐 std430 GpuLocalLight（64 bytes，单帧最多 age0_max_local_lights = 1024 盏）
    struct alignas(16) GpuLocalLight {
        vec4 pos_range       { 0.0f, 0.0f, 0.0f, 10.0f };
        vec4 color_intensity { 1.0f, 1.0f, 1.0f, 0.0f };
        vec4 dir_inner       { 0.0f, -1.0f, 0.0f, -2.0f };
        vec4 outer_pad       { -2.0f, 0.0f, 0.0f, 0.0f };
    };
    static_assert(sizeof(GpuLocalLight) == 64, "GpuLocalLight must match std430 layout (64 bytes)");

    /// 对齐 default_object.frag std430 GpuMaterialData（64 bytes）
    struct alignas(16) GpuMaterialData {
        vec4 base_color { 0.78f, 0.86f, 0.82f, 1.0f };
        vec4 emissive   { 0.0f, 0.0f, 0.0f, 1.0f }; // a = receive_shadow (1.0 or 0.0)
        vec4 pbr_params { 0.08f, 0.38f, 0.45f, 48.0f }; // metallic, roughness, specular, shininess
        vec4 extra      { 0.0f, 0.0f, 0.0f, 0.0f }; // x = checker_scale
    };
    static_assert(sizeof(GpuMaterialData) == 64, "GpuMaterialData must match std430 layout (64 bytes)");

    /// 对齐 default_object.frag std430 GpuShadowTile（96 bytes）
    struct alignas(16) GpuShadowTile {
        mat4 light_vp      { 1.0f };
        vec4 atlas_uv_rect { 0.0f, 0.0f, 0.25f, 0.25f };
        vec4 params        { 0.002f, 1.0f / static_cast<f32>(age0_shadow_atlas_size), 0.0f, 0.0f }; // z = active
    };
    static_assert(sizeof(GpuShadowTile) == 96, "GpuShadowTile must match std430 layout (96 bytes)");

    /// 单个 Shadow Atlas Tile 的分帧时间片与脏缓存状态
    struct ShadowTileCacheState {
        u64  owner_key           { 0 };
        u64  last_rendered_frame { 0 };
        u64  last_used_frame     { 0 };
        mat4 cached_light_vp     { 1.0f };
        bool valid               { false };
    };

    /// Shadow Atlas 待渲染光源请求（由 Scene::draw 收集）
    struct ShadowCasterRequest {
        u64  owner_key       { 0 };
        mat4 light_vp        { 1.0f };
        f32  bias            { 0.002f };
        u8   update_interval { 1 };
        f32  priority        { 0.0f }; // 越小越优先
        i32* out_tile_index  { nullptr };
    };

    /// Shadow Atlas 待投射物体快照
    struct ShadowMeshDrawItem {
        MeshId mesh         { kInvalidMeshId };
        mat4   model_matrix { 1.0f };
    };

    struct ObjectPipelineEntry {
        ObjectPipelineKey  key {};
        ave0::GraphicsPass pass {};
        bool               uses_light_ubo { true };
    };

    struct ShaderRecord {
        ShaderId              id { kInvalidShaderId };
        std::string           name {};
        ShaderVariantResolver resolver {};
    };

    struct TargetLightUboSlot {
        ave0::Buffer    header_ubo {};
        void*           header_mapped { nullptr };
        ave0::Buffer    lights_ssbo {};
        void*           lights_mapped { nullptr };
        ave0::Buffer    cluster_counts_ssbo {};
        ave0::Buffer    cluster_indices_ssbo {};
        ave0::Buffer    materials_ssbo {};
        void*           materials_mapped { nullptr };
        ave0::Buffer    shadow_tiles_ssbo {};
        void*           shadow_tiles_mapped { nullptr };
        VkDescriptorSet set { VK_NULL_HANDLE };
        u64             bound_shadow_atlas_generation { 0 };
    };

    struct TargetUnlitMaterialSlot {
        ave0::Buffer    materials_ssbo {};
        void*           materials_mapped { nullptr };
        VkDescriptorSet set { VK_NULL_HANDLE };
    };

    struct MeshRecord {
        MeshId               id { kInvalidMeshId };
        std::string          name {};
        ave0::Buffer         vertex_buffer {};
        ave0::Buffer         index_buffer {};
        u32                  vertex_count { 0 };
        u32                  index_count  { 0 };
        std::vector<SubMesh> submeshes {};
        vec3                 aabb_min { 0.0f };
        vec3                 aabb_max { 0.0f };
    };

    struct MaterialRecord {
        MaterialId   id { kInvalidMaterialId };
        MaterialData data {};
    };

    struct ModelState {
        std::shared_ptr<ContextState> ctx {};
        std::string                   name {};
        std::vector<MeshId>           meshes {};
        std::vector<MaterialId>       materials {};
        std::vector<ModelNode>        nodes {};
    };

    /// 单线程专属常驻 Staging 上传槽位（由 ContextState 统一托管生命周期，确保在 Device 销毁前释放）
    struct ThreadUploadSlot {
        std::shared_ptr<ave0::DeviceState> device_state {};
        ave0::CommandPool                  cmd_pool {};
        VkCommandBuffer                    cmd { VK_NULL_HANDLE };
        VkFence                            fence { VK_NULL_HANDLE };
        ave0::Buffer                       staging {};
        void*                              staging_ptr { nullptr };
        usize                              staging_size { 0 };
        u64                                total_uploads { 0 };
        u64                                total_chunks  { 0 };
        u64                                auto_grows    { 0 };

        ThreadUploadSlot() = default;
        ThreadUploadSlot(const ThreadUploadSlot&) = delete;
        ThreadUploadSlot& operator=(const ThreadUploadSlot&) = delete;

        ~ThreadUploadSlot() noexcept {
            if (device_state && device_state->handle != VK_NULL_HANDLE) {
                if (fence != VK_NULL_HANDLE) {
                    (void)vkWaitForFences(device_state->handle, 1, &fence, VK_TRUE, UINT64_MAX);
                    vkDestroyFence(device_state->handle, fence, nullptr);
                    fence = VK_NULL_HANDLE;
                }
            }
            staging.destroy();
            cmd_pool.destroy();
        }
    };

    struct ContextState {
        ContextCreateInfo config {};
        ave0::Context ave_ctx {};
        ave0::Instance instance {};
        ave0::DebugMessenger debug_messenger {};
        ave0::PhysicalDevice physical_device {};
        ave0::Device device {};
        ave0::CommandPool command_pool {};
        ave0::UploadContext upload_ctx {};
        bool has_swapchain_extension { false };

        // 内置文字渲染子系统与 3D 物体管线缓存（按 (ShaderId, ResolvedSpec) 懒编译共享）
        ave0::GlyphPool glyph_pool {};
        std::vector<TextPipelineEntry> text_pipelines {};
        std::vector<ObjectPipelineEntry> object_pipelines {};
        std::vector<ObjectPipelineEntry> retired_object_pipelines {};
        std::atomic<u32> active_recording_targets { 0 };
        ave0::ComputePass cluster_cull_pass {};
        ave0::GraphicsPass shadow_depth_pass {};
        ave0::DescriptorSetLayout light_ubo_layout {};
        ave0::Sampler shadow_sampler {};
        ave0::Image fallback_shadow_image {};
        ave0::DescriptorPool fallback_light_pool {};
        ave0::Buffer fallback_light_ubo {};
        ave0::Buffer fallback_lights_ssbo {};
        ave0::Buffer fallback_counts_ssbo {};
        ave0::Buffer fallback_indices_ssbo {};
        ave0::Buffer fallback_materials_ssbo {};
        ave0::Buffer fallback_shadow_tiles_ssbo {};
        VkDescriptorSet fallback_light_set { VK_NULL_HANDLE };
        std::array<bool, age0_text_backend_count> text_backend_supported {};
        TextBackend active_text_backend { TextBackend::FastSdf };
        bool text_system_ready { false };

        // 着色器动态加载钩子注册表（按 ShaderId 索引，支持覆盖 kBuiltinObjectShaderId）
        ShaderId next_shader_id { 100 };
        alib0::HashMap<ShaderId, ShaderRecord> shaders {};
        alib0::HashMap<
            std::string,
            ShaderId,
            alib0::TransparentStringHash,
            alib0::TransparentStringEqual
        > shader_by_name {};

        // Mesh / Material GPU 资源注册表（按名去重冲突检测）
        MeshId     next_mesh_id { 1 };
        MaterialId next_material_id { 1 };
        alib0::HashMap<MeshId, MeshRecord>         meshes {};
        alib0::HashMap<MaterialId, MaterialRecord> materials {};
        alib0::HashMap<
            std::string,
            MeshId,
            alib0::TransparentStringHash,
            alib0::TransparentStringEqual
        > mesh_by_name {};
        alib0::HashMap<
            std::string,
            MaterialId,
            alib0::TransparentStringHash,
            alib0::TransparentStringEqual
        > material_by_name {};

        // 借出/归还复用型 Staging 池（归还时不析构，直接复用已分配/已扩容的 Vulkan Staging 与 CommandPool）
        mutable std::mutex queue_mutex {};
        mutable std::mutex resource_mutex {};
        mutable std::mutex upload_pool_mutex {};
        std::vector<std::unique_ptr<ThreadUploadSlot>> upload_pool {};
        std::vector<ThreadUploadSlot*> free_upload_slots {};

        ContextState() = default;
        ContextState(const ContextState&) = delete;
        ContextState& operator=(const ContextState&) = delete;

        ~ContextState() noexcept {
            if (device.valid()) {
                (void)device.wait_idle();
            }
            free_upload_slots.clear();
            upload_pool.clear();
            meshes.clear();
            materials.clear();
            mesh_by_name.clear();
            material_by_name.clear();
            text_pipelines.clear();
            object_pipelines.clear();
            retired_object_pipelines.clear();
            shadow_depth_pass.destroy();
            cluster_cull_pass.destroy();
            shaders.clear();
            shader_by_name.clear();
            fallback_light_set = VK_NULL_HANDLE;
            fallback_light_pool.destroy();
            fallback_shadow_tiles_ssbo.destroy();
            fallback_materials_ssbo.destroy();
            fallback_indices_ssbo.destroy();
            fallback_counts_ssbo.destroy();
            fallback_lights_ssbo.destroy();
            fallback_light_ubo.destroy();
            fallback_shadow_image.destroy();
            shadow_sampler.destroy();
            light_ubo_layout.destroy();
            glyph_pool.shutdown();
        }

        bool ensure_instance(std::span<const std::string> extra_extensions, Reporter rep);
        bool ensure_device(const ave0::Surface* surface, Reporter rep);
        bool ensure_text_system(Reporter rep);
        ave0::GraphicsPass* get_or_create_text_pass(const TextPipelineKey& key, Reporter rep);
        ObjectPipelineEntry* get_or_create_object_pass(const ObjectPipelineKey& key, bool has_depth, Reporter rep);
        bool ensure_light_ubo_layout(Reporter rep);
        bool ensure_shadow_resources(Reporter rep);
        bool ensure_shadow_depth_pass(VkRenderPass legacy_rp, Reporter rep);
        bool ensure_cluster_cull_pass(Reporter rep);
        bool ensure_fallback_light_ubo(Reporter rep);

        /// 从复用池借出/归还 Staging 槽位（仅按峰值并发数创建，归还时不析构、零重建）
        ThreadUploadSlot* lease_upload_slot(Reporter rep);
        void release_upload_slot(ThreadUploadSlot* slot) noexcept;
        bool upload_buffer_mt(
            const void* src,
            VkDeviceSize size,
            ave0::Buffer& dst,
            VkDeviceSize dst_offset,
            Reporter rep,
            u32* out_chunk_count = nullptr
        );
    };

    struct TextState {
        std::shared_ptr<ContextState> ctx {};
        ave0::Text text {};
        ave0::TextStyle style {};
        vec3 pos_3d { 0.0f, 0.0f, 0.0f };
        mat4 model { 1.0f };
        bool has_custom_model { false };
    };

    struct ListenerEntry {
        ListenerId id { 0 };
        std::function<void(void*)> fn {};
    };

    struct RenderSurfaceState {
        // 声明顺序决定逆序析构顺序：ctx 最后销毁，window 在 surface 之后销毁
        std::shared_ptr<ContextState> ctx {};
        RenderSurfaceCreateInfo config {};
        std::unique_ptr<ave0::WindowBase> window {};
        ave0::Surface surface {};
        ave0::Swapchain swapchain {};
        std::vector<ave0::Image> depth_images {};
        ave0::RenderPass legacy_render_pass {};
        std::vector<ave0::Framebuffer> legacy_framebuffers {};
        ave0::SyncObjects sync {};
        ave0::CommandPool cmd_pool {};
        std::vector<VkCommandBuffer> frame_cmds {};

        Input input {};
        std::deque<Event> event_queue {};
        ListenerId next_listener_id { 0 };
        std::array<std::vector<ListenerEntry>, age0_event_type_count> listeners {};

        Extent2D logical_size {};
        u32 current_frame { 0 };
        bool swapchain_dirty { false };
        bool resize_vetoed { false };
        bool suspended { false };
        bool sync_needs_recovery { false };
        bool headless { false };
        std::atomic<RenderTargetState*> active_recorder { nullptr };

        RenderSurfaceState() = default;
        RenderSurfaceState(const RenderSurfaceState&) = delete;
        RenderSurfaceState& operator=(const RenderSurfaceState&) = delete;

        ~RenderSurfaceState() noexcept {
            if (ctx && ctx->device.valid()) {
                try {
                    std::lock_guard lock(ctx->queue_mutex);
                    (void)ctx->device.wait_idle();
                } catch (...) {
                }
            }
        }

        [[nodiscard]] bool try_acquire_recorder(RenderTargetState* owner) noexcept {
            RenderTargetState* expected = nullptr;
            return active_recorder.compare_exchange_strong(
                expected, owner, std::memory_order_acq_rel, std::memory_order_acquire
            );
        }

        void release_recorder(RenderTargetState* owner) noexcept {
            RenderTargetState* expected = owner;
            (void)active_recorder.compare_exchange_strong(
                expected, nullptr, std::memory_order_release, std::memory_order_relaxed
            );
        }

        bool recreate_swapchain(Reporter rep, RenderTargetState* caller = nullptr);
        void wire_window_events();

        template<SurfaceEvent E>
        void dispatch_and_queue(E& ev) {
            if constexpr (std::is_same_v<E, EventKey>) {
                input.on_event(ev);
            } else if constexpr (std::is_same_v<E, EventMouseButton>) {
                input.on_event(ev);
            } else if constexpr (std::is_same_v<E, EventMouseMoved>) {
                input.on_event(ev);
            } else if constexpr (std::is_same_v<E, EventMouseScrolled>) {
                input.on_event(ev);
            } else if constexpr (std::is_same_v<E, EventTouch>) {
                input.on_event(ev);
            } else if constexpr (std::is_same_v<E, EventFocusChanged>) {
                if (!ev.focused) {
                    input.clear_all();
                }
            }

            const auto idx = static_cast<usize>(E::type);
            if (!listeners[idx].empty()) {
                const auto snapshot = listeners[idx];
                for (const auto& entry : snapshot) {
                    if (entry.fn) entry.fn(&ev);
                    if (ev.handled) break;
                }
            }

            if (!ev.handled) {
                event_queue.emplace_back(ev);
            }
        }

        template<SurfaceEvent E>
        void dispatch_and_queue(E&& ev) {
            dispatch_and_queue(ev);
        }
    };

    struct RenderImageState {
        std::shared_ptr<ContextState> ctx {};
        RenderImageCreateInfo config {};
        ave0::OffscreenTarget target {};
        ave0::CommandPool cmd_pool {};
        VkCommandBuffer cmd { VK_NULL_HANDLE };
        VkFence fence { VK_NULL_HANDLE };
        bool fence_pending { false };
        bool fence_needs_recreate { false };
        bool has_valid_content { false };
        bool device_lost { false };
        std::atomic<RenderTargetState*> active_recorder { nullptr };

        RenderImageState() = default;
        RenderImageState(const RenderImageState&) = delete;
        RenderImageState& operator=(const RenderImageState&) = delete;

        ~RenderImageState() noexcept {
            if (ctx && ctx->device.valid()) {
                try {
                    std::lock_guard lock(ctx->queue_mutex);
                    (void)ctx->device.wait_idle();
                } catch (...) {
                }
                if (fence != VK_NULL_HANDLE) {
                    vkDestroyFence(ctx->device.handle(), fence, nullptr);
                    fence = VK_NULL_HANDLE;
                }
            }
        }

        [[nodiscard]] bool try_acquire_recorder(RenderTargetState* owner) noexcept {
            RenderTargetState* expected = nullptr;
            return active_recorder.compare_exchange_strong(
                expected, owner, std::memory_order_acq_rel, std::memory_order_acquire
            );
        }

        void release_recorder(RenderTargetState* owner) noexcept {
            RenderTargetState* expected = owner;
            (void)active_recorder.compare_exchange_strong(
                expected, nullptr, std::memory_order_release, std::memory_order_relaxed
            );
        }
    };

    struct RenderTargetState {
        RenderTargetKind kind { RenderTargetKind::None };
        std::shared_ptr<RenderSurfaceState> surface {};
        std::shared_ptr<RenderImageState> image {};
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
        u32  frame_culled { 0 };
        u32  frame_drawn  { 0 };
        u32  frame_material_count { 0 };
        u32  frame_unlit_material_count { 0 };
        bool frame_material_overflow_reported { false };
        bool frame_lights_uploaded { false };
        bool frame_shadows_rendered { false };
        bool counted_active_recorder { false };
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
        u32  push_frame_material(const GpuMaterialData& mat, bool unlit, Reporter rep) noexcept;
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

    [[nodiscard]] std::array<ave0::DescriptorBinding, 7> make_cluster_light_bindings() noexcept;

    [[nodiscard]] ave0::GlyphBackendKind to_ave_text_backend(TextBackend b) noexcept;
    [[nodiscard]] TextBackend from_ave_text_backend(ave0::GlyphBackendKind b) noexcept;

    [[nodiscard]] VkFormat to_vk_format(ImageFormat fmt) noexcept;
    [[nodiscard]] VkPresentModeKHR to_vk_present_mode(PresentMode mode) noexcept;
    [[nodiscard]] ave0::WindowStyle to_ave_window_style(WindowStyle style) noexcept;
    [[nodiscard]] ave0::CursorMode to_ave_cursor_mode(CursorMode mode) noexcept;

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

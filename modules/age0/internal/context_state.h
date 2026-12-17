#pragma once

#include "gpu_layouts.h"

#include <age0/context.h>
#include <age0/model/types.h>
#include <age0/text.h>

#include <alib0/storage/hash_map.h>
#include <alib0/storage/string_hash.h>
#include <ave0/context.h>
#include <ave0/render.h>
#include <ave0/text.h>

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <span>
#include <string>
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

    [[nodiscard]] ave0::GlyphBackendKind to_ave_text_backend(TextBackend b) noexcept;
    [[nodiscard]] TextBackend from_ave_text_backend(ave0::GlyphBackendKind b) noexcept;
    [[nodiscard]] VkFormat to_vk_format(ImageFormat fmt) noexcept;
    [[nodiscard]] VkPresentModeKHR to_vk_present_mode(PresentMode mode) noexcept;
    [[nodiscard]] ave0::WindowStyle to_ave_window_style(WindowStyle style) noexcept;
    [[nodiscard]] ave0::CursorMode to_ave_cursor_mode(CursorMode mode) noexcept;

} // namespace age0::internal

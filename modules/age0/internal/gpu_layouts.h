#pragma once

#include <age0/render_types.h>
#include <ave0/render/buffer.h>
#include <ave0/render/descriptor_pool.h>

#include <array>

namespace age0::internal {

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

    /// 对齐 default_object.frag std430 GpuShadowTile；点光源的 light_vp 仅存公共投影。
    struct alignas(16) GpuShadowTile {
        mat4 light_vp      { 1.0f };
        vec4 atlas_uv_rect { 0.0f, 0.0f, 0.25f, 0.25f };
        vec4 params        { 0.002f, 1.0f / static_cast<f32>(age0_shadow_atlas_size), 0.0f, 0.0f }; // z = active
        vec4 point_origin_face_size { 0.0f }; // xyz = 缓存光心，w = 单面像素边长（非点光为 0）
    };
    static_assert(sizeof(GpuShadowTile) == 112, "GpuShadowTile must match std430 layout (112 bytes)");

    /// 单个 Shadow Atlas Tile 的分帧时间片与脏缓存状态
    struct ShadowTileCacheState {
        u64  owner_key           { 0 };
        u64  last_rendered_frame { 0 };
        u64  last_used_frame     { 0 };
        mat4 cached_light_vp     { 1.0f };
        vec4 point_origin_face_size { 0.0f };
        bool valid               { false };
    };

    /// Shadow Atlas 待渲染光源请求（由 SceneRenderer 收集）
    struct ShadowCasterRequest {
        u64  owner_key       { 0 };
        mat4 light_vp        { 1.0f };
        f32  bias            { 0.002f };
        u8   update_interval { 1 };
        f32  priority        { 0.0f }; // 越小越优先
        i32* out_tile_index  { nullptr };
        vec4 point_origin_face_size { 0.0f };
    };

    /// Shadow Atlas 待投射物体快照
    struct ShadowMeshDrawItem {
        MeshId mesh         { kInvalidMeshId };
        mat4   model_matrix { 1.0f };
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

    [[nodiscard]] std::array<ave0::DescriptorBinding, 7> make_cluster_light_bindings() noexcept;

} // namespace age0::internal

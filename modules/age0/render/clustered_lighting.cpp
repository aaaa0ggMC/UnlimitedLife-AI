#include "../internal/target_state.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <vector>

namespace age0::internal {

namespace {

    alignas(4) constexpr u8 kClusterCullCompSpv[] = {
        #embed "../../../assets/age0/shaders/cluster-cull-comp.spv"
    };

} // namespace

std::array<ave0::DescriptorBinding, 7> make_cluster_light_bindings() noexcept {
    constexpr VkShaderStageFlags cs_fs = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    constexpr VkShaderStageFlags fs    = VK_SHADER_STAGE_FRAGMENT_BIT;
    return {
        ave0::DescriptorBinding { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, cs_fs, nullptr, 0 },
        ave0::DescriptorBinding { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, cs_fs, nullptr, 0 },
        ave0::DescriptorBinding { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, cs_fs, nullptr, 0 },
        ave0::DescriptorBinding { 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, cs_fs, nullptr, 0 },
        ave0::DescriptorBinding { 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, fs,    nullptr, 0 },
        ave0::DescriptorBinding { 5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, fs,    nullptr, 0 },
        ave0::DescriptorBinding { 6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, fs,    nullptr, 0 }
    };
}

bool ContextState::ensure_light_ubo_layout(Reporter rep) {
    if (light_ubo_layout.valid()) {
        return true;
    }
    if (!ensure_device(nullptr, rep)) {
        return false;
    }
    const auto bindings = make_cluster_light_bindings();
    ave0::DescriptorSetLayoutInfo dinfo {};
    dinfo.bindings.assign(bindings.begin(), bindings.end());
    return light_ubo_layout.create(device, dinfo, rep);
}


bool ContextState::ensure_cluster_cull_pass(Reporter rep) {
    if (cluster_cull_pass.valid()) {
        return true;
    }
    if (!ensure_light_ubo_layout(rep)) {
        return false;
    }
    const auto& pd_info = physical_device.info();
    const auto graphics_family = pd_info.indices.graphics;
    const bool graphics_supports_compute = graphics_family.has_value() &&
        (*graphics_family < pd_info.queue_families.size()) &&
        ((pd_info.queue_families[*graphics_family].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0);
    if (!graphics_supports_compute) {
        rep.report(
            ErrorAge::NotSupported,
            "AGE0 graphics queue family does not support VK_QUEUE_COMPUTE_BIT; cluster culling compute pass unavailable"
        );
        return false;
    }
    const auto bindings = make_cluster_light_bindings();
    auto comp_io = alib0::load_entry_from_memory_view(
        std::as_bytes(std::span(kClusterCullCompSpv)),
        "age0:cluster_cull.comp.spv"
    ).open();
    if (!cluster_cull_pass.create(device, comp_io, bindings, {}, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create Clustered Forward+ compute pass");
        return false;
    }
    return true;
}

bool ContextState::ensure_fallback_light_ubo(Reporter rep) {
    if (fallback_light_set != VK_NULL_HANDLE && fallback_light_ubo.valid()) {
        return true;
    }
    if (!ensure_light_ubo_layout(rep) || !ensure_shadow_resources(rep)) {
        return false;
    }

    if (!fallback_light_ubo.create(device, ave0::BufferCreateInfo {
            .size           = sizeof(SceneLightHeaderUbo),
            .usage          = ave0::BufferUsage::Uniform,
            .memory_usage   = ave0::MemoryUsage::CpuToGpu,
            .persistent_map = true
        }, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create fallback SceneLightHeaderUbo");
        return false;
    }
    if (void* ptr = fallback_light_ubo.map(rep); ptr != nullptr) {
        SceneLightHeaderUbo defaults {};
        defaults.camera_pos_count.w = 0.0f;
        defaults.dir_color_pad.w    = -1.0f;
        std::memcpy(ptr, &defaults, sizeof(defaults));
        if (!fallback_light_ubo.flush(0, sizeof(defaults), rep)) {
            rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to flush fallback SceneLightHeaderUbo");
            return false;
        }
    }

    if (!fallback_lights_ssbo.create(device, ave0::BufferCreateInfo {
            .size         = sizeof(GpuLocalLight),
            .usage        = ave0::BufferUsage::Storage,
            .memory_usage = ave0::MemoryUsage::GpuOnly
        }, rep) ||
        !fallback_counts_ssbo.create(device, ave0::BufferCreateInfo {
            .size         = sizeof(u32),
            .usage        = ave0::BufferUsage::Storage,
            .memory_usage = ave0::MemoryUsage::GpuOnly
        }, rep) ||
        !fallback_indices_ssbo.create(device, ave0::BufferCreateInfo {
            .size         = sizeof(u32),
            .usage        = ave0::BufferUsage::Storage,
            .memory_usage = ave0::MemoryUsage::GpuOnly
        }, rep) ||
        !fallback_materials_ssbo.create(device, ave0::BufferCreateInfo {
            .size           = sizeof(GpuMaterialData),
            .usage          = ave0::BufferUsage::Storage,
            .memory_usage   = ave0::MemoryUsage::CpuToGpu,
            .persistent_map = true
        }, rep) ||
        !fallback_shadow_tiles_ssbo.create(device, ave0::BufferCreateInfo {
            .size           = sizeof(GpuShadowTile) * age0_shadow_atlas_max_tiles,
            .usage          = ave0::BufferUsage::Storage,
            .memory_usage   = ave0::MemoryUsage::CpuToGpu,
            .persistent_map = true
        }, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create fallback cluster/material/shadow SSBOs");
        return false;
    }
    if (void* ptr = fallback_materials_ssbo.map(rep); ptr != nullptr) {
        const GpuMaterialData def_mat {};
        std::memcpy(ptr, &def_mat, sizeof(def_mat));
        if (!fallback_materials_ssbo.flush(0, sizeof(def_mat), rep)) {
            rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to flush fallback materials SSBO");
            return false;
        }
    }
    if (void* ptr = fallback_shadow_tiles_ssbo.map(rep); ptr != nullptr) {
        std::array<GpuShadowTile, age0_shadow_atlas_max_tiles> empty_tiles {};
        std::memcpy(ptr, empty_tiles.data(), sizeof(empty_tiles));
        if (!fallback_shadow_tiles_ssbo.flush(0, sizeof(empty_tiles), rep)) {
            rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to flush fallback shadow tiles SSBO");
            return false;
        }
    }

    ave0::DescriptorPoolCreateInfo dpci {};
    dpci.max_sets   = 1;
    dpci.pool_sizes = {
        VkDescriptorPoolSize { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1 },
        VkDescriptorPoolSize { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         5 },
        VkDescriptorPoolSize { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 }
    };
    dpci.flags      = 0;
    if (!fallback_light_pool.create(device, dpci, rep)) {
        return false;
    }
    const auto allocated = fallback_light_pool.allocate(light_ubo_layout.handle(), rep);
    fallback_light_set = allocated.handle();
    if (fallback_light_set == VK_NULL_HANDLE) {
        return false;
    }

    const VkDescriptorBufferInfo bi0 { fallback_light_ubo.handle(),         0, sizeof(SceneLightHeaderUbo) };
    const VkDescriptorBufferInfo bi1 { fallback_lights_ssbo.handle(),       0, sizeof(GpuLocalLight) };
    const VkDescriptorBufferInfo bi2 { fallback_counts_ssbo.handle(),       0, sizeof(u32) };
    const VkDescriptorBufferInfo bi3 { fallback_indices_ssbo.handle(),      0, sizeof(u32) };
    const VkDescriptorBufferInfo bi4 { fallback_materials_ssbo.handle(),    0, sizeof(GpuMaterialData) };
    const VkDescriptorBufferInfo bi5 { fallback_shadow_tiles_ssbo.handle(), 0, sizeof(GpuShadowTile) * age0_shadow_atlas_max_tiles };
    const VkDescriptorImageInfo  ii6 { shadow_sampler.handle(), fallback_shadow_image.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };

    std::array<VkWriteDescriptorSet, 7> writes {};
    for (u32 i = 0; i < 7; ++i) {
        writes[i].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet          = fallback_light_set;
        writes[i].dstBinding      = i;
        writes[i].descriptorCount = 1;
        if (i == 0)      writes[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        else if (i < 6)  writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        else             writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
    writes[0].pBufferInfo = &bi0;
    writes[1].pBufferInfo = &bi1;
    writes[2].pBufferInfo = &bi2;
    writes[3].pBufferInfo = &bi3;
    writes[4].pBufferInfo = &bi4;
    writes[5].pBufferInfo = &bi5;
    writes[6].pImageInfo  = &ii6;
    vkUpdateDescriptorSets(device.handle(), static_cast<u32>(writes.size()), writes.data(), 0, nullptr);
    return true;
}


bool RenderTargetState::ensure_light_ubo(Reporter rep) {
    if (!light_ubo_slots.empty()) {
        return true;
    }
    auto ctx = context();
    if (!ctx || !ctx->ensure_light_ubo_layout(rep) || !ctx->ensure_shadow_resources(rep)) {
        return false;
    }

    u32 slot_count = 1;
    if (kind == RenderTargetKind::Surface && surface && !surface->headless) {
        slot_count = std::max<u32>(1u, surface->sync.frame_count());
    }

    ave0::DescriptorPoolCreateInfo dpci {};
    dpci.max_sets   = slot_count;
    dpci.pool_sizes = {
        VkDescriptorPoolSize { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         slot_count },
        VkDescriptorPoolSize { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         slot_count * 5u },
        VkDescriptorPoolSize { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, slot_count }
    };
    dpci.flags      = 0;
    if (!light_ubo_pool.create(ctx->device, dpci, rep)) {
        return false;
    }

    constexpr VkDeviceSize kLightsBytes      = static_cast<VkDeviceSize>(age0_max_local_lights) * sizeof(GpuLocalLight);
    constexpr VkDeviceSize kCountsBytes      = static_cast<VkDeviceSize>(age0_cluster_total_count) * sizeof(u32);
    constexpr VkDeviceSize kIndicesBytes     = static_cast<VkDeviceSize>(age0_cluster_total_count) * age0_cluster_max_lights_per_cluster * sizeof(u32);
    constexpr VkDeviceSize kMaterialsBytes   = static_cast<VkDeviceSize>(age0_max_materials_per_frame) * sizeof(GpuMaterialData);
    constexpr VkDeviceSize kShadowTilesBytes = static_cast<VkDeviceSize>(age0_shadow_atlas_max_tiles) * sizeof(GpuShadowTile);

    SceneLightHeaderUbo defaults {};
    defaults.dir_color_pad.w = -1.0f;
    const GpuMaterialData default_mat {};
    const std::array<GpuShadowTile, age0_shadow_atlas_max_tiles> empty_tiles {};

    const VkImageView shadow_view = shadow_atlas_image.valid()
        ? shadow_atlas_image.view()
        : ctx->fallback_shadow_image.view();
    const u64 initial_atlas_gen = shadow_atlas_image.valid() ? shadow_atlas_generation : 0u;

    light_ubo_slots.reserve(slot_count);
    for (u32 i = 0; i < slot_count; ++i) {
        TargetLightUboSlot slot {};
        if (!slot.header_ubo.create(ctx->device, ave0::BufferCreateInfo {
                .size           = sizeof(SceneLightHeaderUbo),
                .usage          = ave0::BufferUsage::Uniform,
                .memory_usage   = ave0::MemoryUsage::CpuToGpu,
                .persistent_map = true
            }, rep) ||
            !slot.lights_ssbo.create(ctx->device, ave0::BufferCreateInfo {
                .size           = kLightsBytes,
                .usage          = ave0::BufferUsage::Storage,
                .memory_usage   = ave0::MemoryUsage::CpuToGpu,
                .persistent_map = true
            }, rep) ||
            !slot.cluster_counts_ssbo.create(ctx->device, ave0::BufferCreateInfo {
                .size         = kCountsBytes,
                .usage        = ave0::BufferUsage::Storage,
                .memory_usage = ave0::MemoryUsage::GpuOnly
            }, rep) ||
            !slot.cluster_indices_ssbo.create(ctx->device, ave0::BufferCreateInfo {
                .size         = kIndicesBytes,
                .usage        = ave0::BufferUsage::Storage,
                .memory_usage = ave0::MemoryUsage::GpuOnly
            }, rep) ||
            !slot.materials_ssbo.create(ctx->device, ave0::BufferCreateInfo {
                .size           = kMaterialsBytes,
                .usage          = ave0::BufferUsage::Storage,
                .memory_usage   = ave0::MemoryUsage::CpuToGpu,
                .persistent_map = true
            }, rep) ||
            !slot.shadow_tiles_ssbo.create(ctx->device, ave0::BufferCreateInfo {
                .size           = kShadowTilesBytes,
                .usage          = ave0::BufferUsage::Storage,
                .memory_usage   = ave0::MemoryUsage::CpuToGpu,
                .persistent_map = true
            }, rep)) {
            destroy_light_ubos();
            return false;
        }
        slot.header_mapped       = slot.header_ubo.map(rep);
        slot.lights_mapped       = slot.lights_ssbo.map(rep);
        slot.materials_mapped    = slot.materials_ssbo.map(rep);
        slot.shadow_tiles_mapped = slot.shadow_tiles_ssbo.map(rep);
        if (!slot.header_mapped || !slot.lights_mapped || !slot.materials_mapped || !slot.shadow_tiles_mapped) {
            destroy_light_ubos();
            return false;
        }
        std::memcpy(slot.header_mapped, &defaults, sizeof(defaults));
        auto* mat_dst = static_cast<GpuMaterialData*>(slot.materials_mapped);
        mat_dst[0] = default_mat;
        mat_dst[age0_max_materials_per_frame - 1u] = default_mat;
        std::memcpy(slot.shadow_tiles_mapped, empty_tiles.data(), sizeof(empty_tiles));
        if (!slot.header_ubo.flush(0, sizeof(defaults), rep) ||
            !slot.materials_ssbo.flush(0, sizeof(default_mat), rep) ||
            !slot.materials_ssbo.flush(
                static_cast<VkDeviceSize>(age0_max_materials_per_frame - 1u) * sizeof(GpuMaterialData),
                sizeof(default_mat),
                rep) ||
            !slot.shadow_tiles_ssbo.flush(0, sizeof(empty_tiles), rep)) {
            destroy_light_ubos();
            return false;
        }

        const auto allocated = light_ubo_pool.allocate(ctx->light_ubo_layout.handle(), rep);
        slot.set = allocated.handle();
        if (slot.set == VK_NULL_HANDLE) {
            destroy_light_ubos();
            return false;
        }
        slot.bound_shadow_atlas_generation = initial_atlas_gen;

        const VkDescriptorBufferInfo bi0 { slot.header_ubo.handle(),           0, sizeof(SceneLightHeaderUbo) };
        const VkDescriptorBufferInfo bi1 { slot.lights_ssbo.handle(),          0, kLightsBytes };
        const VkDescriptorBufferInfo bi2 { slot.cluster_counts_ssbo.handle(),  0, kCountsBytes };
        const VkDescriptorBufferInfo bi3 { slot.cluster_indices_ssbo.handle(), 0, kIndicesBytes };
        const VkDescriptorBufferInfo bi4 { slot.materials_ssbo.handle(),       0, kMaterialsBytes };
        const VkDescriptorBufferInfo bi5 { slot.shadow_tiles_ssbo.handle(),    0, kShadowTilesBytes };
        const VkDescriptorImageInfo  ii6 { ctx->shadow_sampler.handle(), shadow_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };

        std::array<VkWriteDescriptorSet, 7> writes {};
        for (u32 b = 0; b < 7; ++b) {
            writes[b].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[b].dstSet          = slot.set;
            writes[b].dstBinding      = b;
            writes[b].descriptorCount = 1;
            if (b == 0)     writes[b].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            else if (b < 6) writes[b].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            else            writes[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        }
        writes[0].pBufferInfo = &bi0;
        writes[1].pBufferInfo = &bi1;
        writes[2].pBufferInfo = &bi2;
        writes[3].pBufferInfo = &bi3;
        writes[4].pBufferInfo = &bi4;
        writes[5].pBufferInfo = &bi5;
        writes[6].pImageInfo  = &ii6;
        vkUpdateDescriptorSets(ctx->device.handle(), static_cast<u32>(writes.size()), writes.data(), 0, nullptr);

        light_ubo_slots.push_back(std::move(slot));
    }
    return true;
}


void RenderTargetState::destroy_light_ubos() noexcept {
    if (light_ubo_slots.empty() && !light_ubo_pool.valid() &&
        unlit_material_slots.empty() && !unlit_material_pool.valid() &&
        text_instance_arenas.empty() && !shadow_atlas_image.valid()) {
        return;
    }
    if (auto ctx = context(); ctx && ctx->device.valid()) {
        try {
            std::lock_guard lock(ctx->queue_mutex);
            (void)ctx->device.wait_idle();
        } catch (...) {
        }
    }
    text_instance_arenas.clear();
    unlit_material_slots.clear();
    unlit_material_pool.destroy();
    light_ubo_slots.clear();
    light_ubo_pool.destroy();
    shadow_atlas_image.destroy();
    shadow_atlas_layout      = VK_IMAGE_LAYOUT_UNDEFINED;
    shadow_atlas_initialized = false;
    shadow_atlas_generation  = 0;
    shadow_tile_cache        = {};
    has_pending_shadow_state = false;
    has_saved_image_layouts  = false;
}


void RenderTargetState::upload_and_cull_lights(
    const SceneLightHeaderUbo& in_header,
    std::span<const GpuLocalLight> lights,
    Reporter rep
) {
    // 必须在写入映射缓冲前检查状态：禁止在 RenderPass 内或同一帧重复覆盖光照数据
    if (!recording || render_pass_active || active_cmd == VK_NULL_HANDLE || frame_lights_uploaded) {
        return;
    }
    if (!ensure_light_ubo(rep)) return;

    auto ctx = context();
    if (!ctx) return;

    SceneLightHeaderUbo header = in_header;
    if (cached_is_ortho && header.cluster_params.w > 0.5f) {
        // 正交投影保留有符号 near（允许负 near，如 [-1,1] / [-100,100]）
        const f32 z_near = cached_near;
        const f32 z_far  = std::max(cached_far, z_near + 1e-3f);
        header.cluster_params = { z_near, z_far, 0.0f, 1.0f };
    } else if (header.cluster_params.w <= 0.5f) {
        const f32 z_near = std::max(header.cluster_params.x, 1e-4f);
        const f32 z_far  = std::max(header.cluster_params.y, z_near + 1e-3f);
        header.cluster_params = { z_near, z_far, std::log(z_far / z_near), 0.0f };
    }

    const usize idx = static_cast<usize>(active_frame_slot) % light_ubo_slots.size();
    auto& slot = light_ubo_slots[idx];

    const bool has_compute = ctx->ensure_cluster_cull_pass(rep);
    if (!has_compute) {
        header.camera_pos_count.w = 0.0f;
    }

    if (slot.header_mapped) {
        std::memcpy(slot.header_mapped, &header, sizeof(header));
        if (!slot.header_ubo.flush(0, sizeof(header), rep)) {
            return;
        }
    }
    if (has_compute && slot.lights_mapped && !lights.empty()) {
        const usize copy_count = std::min<usize>(lights.size(), age0_max_local_lights);
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(copy_count) * sizeof(GpuLocalLight);
        std::memcpy(slot.lights_mapped, lights.data(), static_cast<usize>(bytes));
        if (!slot.lights_ssbo.flush(0, bytes, rep)) {
            return;
        }
    }

    if (!has_compute) {
        frame_lights_uploaded = true;
        return;
    }

    constexpr u32 kGx = (age0_cluster_dim_x + 3u) / 4u;
    constexpr u32 kGy = (age0_cluster_dim_y + 2u) / 3u;
    constexpr u32 kGz = (age0_cluster_dim_z + 3u) / 4u;
    ctx->cluster_cull_pass.bind_descriptor_set(active_cmd, slot.set, 0);
    vkCmdDispatch(active_cmd, kGx, kGy, kGz);

    VkMemoryBarrier mb {};
    mb.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(
        active_cmd,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0,
        1, &mb,
        0, nullptr,
        0, nullptr
    );
    frame_lights_uploaded = true;
}

VkDescriptorSet RenderTargetState::active_light_descriptor_set() const noexcept {
    if (light_ubo_slots.empty()) return VK_NULL_HANDLE;
    const usize idx = static_cast<usize>(active_frame_slot) % light_ubo_slots.size();
    return light_ubo_slots[idx].set;
}


} // namespace age0::internal

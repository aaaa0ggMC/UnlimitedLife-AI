#include "internal/state.h"

#include <array>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>

namespace age0 {

namespace internal {

namespace {

    /// 基于 MVP 矩阵的 Gribb-Hartmann 6 平面齐次裁剪空间 AABB 视锥剔除（天然免疫 w <= 0 透视翻转与大物体中心出界误剔除）
    [[nodiscard]] bool is_aabb_visible_in_mvp(const mat4& mvp, const vec3& aabb_min, const vec3& aabb_max) noexcept {
        if (aabb_min.x > aabb_max.x || aabb_min.y > aabb_max.y || aabb_min.z > aabb_max.z) {
            return true;
        }
        const vec3 center = (aabb_min + aabb_max) * 0.5f;
        const vec3 extent = (aabb_max - aabb_min) * 0.5f;

        const vec4 r0 { mvp[0][0], mvp[1][0], mvp[2][0], mvp[3][0] };
        const vec4 r1 { mvp[0][1], mvp[1][1], mvp[2][1], mvp[3][1] };
        const vec4 r2 { mvp[0][2], mvp[1][2], mvp[2][2], mvp[3][2] };
        const vec4 r3 { mvp[0][3], mvp[1][3], mvp[2][3], mvp[3][3] };

        const std::array<vec4, 6> planes {
            r3 + r0, // Left
            r3 - r0, // Right
            r3 + r1, // Bottom
            r3 - r1, // Top
            r3 + r2, // Near
            r3 - r2  // Far
        };

        for (const vec4& p : planes) {
            const vec3 n { p.x, p.y, p.z };
            const vec3 abs_n { std::abs(p.x), std::abs(p.y), std::abs(p.z) };
            const f32 max_dist = glm::dot(n, center) + glm::dot(abs_n, extent) + p.w;
            if (max_dist < 0.0f) {
                return false;
            }
        }
        return true;
    }

} // namespace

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
    return features.shadows != FeaturePolicy::RequiredOff;
}

bool RenderTargetState::ensure_shadow_atlas(Reporter rep) {
    if (shadow_atlas_image.valid()) {
        if (!shadow_atlas_bound_to_sets && !light_ubo_slots.empty()) {
            auto ctx = context();
            if (ctx && ctx->shadow_sampler.valid()) {
                for (auto& slot : light_ubo_slots) {
                    const VkDescriptorImageInfo ii { ctx->shadow_sampler.handle(), shadow_atlas_image.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                    VkWriteDescriptorSet w {};
                    w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    w.dstSet          = slot.set;
                    w.dstBinding      = 6;
                    w.descriptorCount = 1;
                    w.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                    w.pImageInfo      = &ii;
                    vkUpdateDescriptorSets(ctx->device.handle(), 1, &w, 0, nullptr);
                }
                shadow_atlas_bound_to_sets = true;
            }
        }
        return true;
    }

    auto ctx = context();
    if (!ctx || !ctx->ensure_shadow_resources(rep)) {
        return false;
    }

    ave0::ImageCreateInfo ici {};
    ici.width  = age0_shadow_atlas_size;
    ici.height = age0_shadow_atlas_size;
    ici.format = ave0::Format::D32Sfloat;
    ici.usage  = ave0::ImageUsage::DepthStencilAttachment | ave0::ImageUsage::Sampled;
    ici.aspect = ave0::ImageAspect::Depth;
    if (!shadow_atlas_image.create(ctx->device, ici, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create 2048x2048 Shadow Atlas depth image");
        return false;
    }
    shadow_atlas_layout      = VK_IMAGE_LAYOUT_UNDEFINED;
    shadow_atlas_initialized = false;

    if (!ctx->device.using_dynamic_rendering()) {
        ave0::RenderPassCreateInfo rpci {};
        rpci.color_format = VK_FORMAT_UNDEFINED;
        rpci.depth_format = VK_FORMAT_D32_SFLOAT;
        if (!shadow_atlas_legacy_rp.create(ctx->device, rpci, rep)) {
            return false;
        }
        const VkImageView v = shadow_atlas_image.view();
        const VkExtent2D atlas_ext { age0_shadow_atlas_size, age0_shadow_atlas_size };
        if (!shadow_atlas_legacy_fb.create(
                ctx->device,
                shadow_atlas_legacy_rp.handle(),
                std::span<const VkImageView>(&v, 1),
                atlas_ext,
                1,
                rep
            )) {
            return false;
        }
    }

    if (!ctx->ensure_shadow_depth_pass(shadow_atlas_legacy_rp.handle(), rep)) {
        return false;
    }

    // 同步更新已存在的 per-frame descriptor sets 的 binding 6 为真实 Shadow Atlas
    if (!light_ubo_slots.empty()) {
        for (auto& slot : light_ubo_slots) {
            const VkDescriptorImageInfo ii { ctx->shadow_sampler.handle(), shadow_atlas_image.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            VkWriteDescriptorSet w {};
            w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet          = slot.set;
            w.dstBinding      = 6;
            w.descriptorCount = 1;
            w.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.pImageInfo      = &ii;
            vkUpdateDescriptorSets(ctx->device.handle(), 1, &w, 0, nullptr);
        }
        shadow_atlas_bound_to_sets = true;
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
    shadow_atlas_bound_to_sets = shadow_atlas_image.valid();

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
        std::memcpy(slot.materials_mapped, &default_mat, sizeof(default_mat));
        std::memcpy(slot.shadow_tiles_mapped, empty_tiles.data(), sizeof(empty_tiles));

        const auto allocated = light_ubo_pool.allocate(ctx->light_ubo_layout.handle(), rep);
        slot.set = allocated.handle();
        if (slot.set == VK_NULL_HANDLE) {
            destroy_light_ubos();
            return false;
        }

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
    if (light_ubo_slots.empty() && !light_ubo_pool.valid() && !shadow_atlas_image.valid()) {
        return;
    }
    if (auto ctx = context(); ctx && ctx->device.valid()) {
        (void)ctx->device.wait_idle();
    }
    light_ubo_slots.clear();
    light_ubo_pool.destroy();
    shadow_atlas_legacy_fb.destroy();
    shadow_atlas_legacy_rp.destroy();
    shadow_atlas_image.destroy();
    shadow_atlas_layout        = VK_IMAGE_LAYOUT_UNDEFINED;
    shadow_atlas_initialized   = false;
    shadow_atlas_bound_to_sets = false;
    shadow_tile_cache          = {};
}

u32 RenderTargetState::push_frame_material(const GpuMaterialData& mat) noexcept {
    if (light_ubo_slots.empty()) return 0;
    const usize slot_idx = static_cast<usize>(active_frame_slot) % light_ubo_slots.size();
    auto& slot = light_ubo_slots[slot_idx];
    if (!slot.materials_mapped) return 0;
    const u32 idx = std::min<u32>(frame_material_count, age0_max_materials_per_frame - 1u);
    auto* dst = static_cast<GpuMaterialData*>(slot.materials_mapped);
    dst[idx] = mat;
    if (frame_material_count < age0_max_materials_per_frame) {
        ++frame_material_count;
    }
    return idx;
}

void RenderTargetState::render_shadow_atlas(
    std::span<ShadowCasterRequest> requests,
    std::span<const ShadowMeshDrawItem> casters,
    Reporter rep
) {
    frame_shadow_tiles_rendered = 0;
    frame_shadow_tiles_active   = 0;

    if (!resolve_shadows_enabled() || !recording || render_pass_active || active_cmd == VK_NULL_HANDLE) {
        return;
    }
    if (!ensure_light_ubo(rep) || !ensure_shadow_atlas(rep)) {
        return;
    }

    auto ctx = context();
    if (!ctx || !ctx->shadow_depth_pass.valid()) {
        return;
    }

    ++shadow_frame_counter;
    const u64 cur_frame = shadow_frame_counter;
    const u32 budget    = std::max<u32>(1u, features.shadow_budget_per_frame);

    // 按优先级排序请求（方向光优先，其后按距离/重要度），最多分配 age0_shadow_atlas_max_tiles (16) 个槽位
    const usize req_count = std::min<usize>(requests.size(), age0_shadow_atlas_max_tiles);
    std::array<GpuShadowTile, age0_shadow_atlas_max_tiles> gpu_tiles {};
    std::vector<u32> dirty_tiles;
    dirty_tiles.reserve(req_count);

    constexpr f32 kTileUvSize   = 1.0f / static_cast<f32>(age0_shadow_atlas_grid);
    constexpr u32 kTilePixels   = age0_shadow_atlas_size / age0_shadow_atlas_grid;
    constexpr f32 kInvAtlasSize = 1.0f / static_cast<f32>(age0_shadow_atlas_size);

    for (usize t = 0; t < req_count; ++t) {
        auto& req   = requests[t];
        auto& cache = shadow_tile_cache[t];
        const u32 tx = static_cast<u32>(t) % age0_shadow_atlas_grid;
        const u32 ty = static_cast<u32>(t) / age0_shadow_atlas_grid;

        const bool owner_changed = (!cache.valid || cache.owner_key != req.owner_key);
        bool needs_redraw = owner_changed || !shadow_atlas_initialized;
        if (!needs_redraw && req.update_interval > 0) {
            if (cur_frame - cache.last_rendered_frame >= req.update_interval) {
                needs_redraw = true;
            }
        }

        if (needs_redraw && dirty_tiles.size() < budget) {
            cache.owner_key           = req.owner_key;
            cache.last_rendered_frame = cur_frame;
            cache.cached_light_vp     = req.light_vp;
            cache.valid               = true;
            dirty_tiles.push_back(static_cast<u32>(t));
        }

        // 若因超出单帧预算暂未重绘，本帧仍使用该槽位上一帧缓存的 light_vp 保持画面连贯不闪烁
        const mat4 active_vp = cache.valid ? cache.cached_light_vp : req.light_vp;
        gpu_tiles[t] = GpuShadowTile {
            .light_vp      = active_vp,
            .atlas_uv_rect = { static_cast<f32>(tx) * kTileUvSize, static_cast<f32>(ty) * kTileUvSize, kTileUvSize, kTileUvSize },
            .params        = { req.bias, kInvAtlasSize, cache.valid ? 1.0f : 0.0f, 0.0f }
        };
        if (req.out_tile_index) {
            *req.out_tile_index = cache.valid ? static_cast<i32>(t) : -1;
        }
        if (cache.valid) {
            ++frame_shadow_tiles_active;
        }
    }

    // 上传 ShadowTile 表到当前帧槽位
    const usize slot_idx = static_cast<usize>(active_frame_slot) % light_ubo_slots.size();
    if (light_ubo_slots[slot_idx].shadow_tiles_mapped) {
        std::memcpy(light_ubo_slots[slot_idx].shadow_tiles_mapped, gpu_tiles.data(), sizeof(gpu_tiles));
    }

    const bool need_full_init_clear = !shadow_atlas_initialized;
    if (dirty_tiles.empty() && !need_full_init_clear) {
        // 全部命中静态/分帧缓存：0 次 Shadow Draw Call！
        return;
    }

    const VkCommandBuffer cmd = active_cmd;
    const auto& dev = ctx->device;
    const VkImageSubresourceRange depth_range { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };

    ave0::UploadContext::cmd_image_barrier(
        cmd,
        shadow_atlas_image.handle(),
        shadow_atlas_layout,
        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        (shadow_atlas_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
            : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        (shadow_atlas_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            ? VK_ACCESS_SHADER_READ_BIT
            : 0,
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        depth_range
    );

    if (dev.using_dynamic_rendering()) {
        // 首次使用清空整个 2048x2048 图集为 1.0，保证未使用的 Tile 无残留深度
        if (need_full_init_clear) {
            VkRenderingAttachmentInfo clear_att {};
            clear_att.sType                   = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            clear_att.imageView               = shadow_atlas_image.view();
            clear_att.imageLayout             = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            clear_att.loadOp                  = VK_ATTACHMENT_LOAD_OP_CLEAR;
            clear_att.storeOp                 = VK_ATTACHMENT_STORE_OP_STORE;
            clear_att.clearValue.depthStencil = { 1.0f, 0 };

            VkRenderingInfo clear_ri {};
            clear_ri.sType            = VK_STRUCTURE_TYPE_RENDERING_INFO;
            clear_ri.renderArea       = { { 0, 0 }, { age0_shadow_atlas_size, age0_shadow_atlas_size } };
            clear_ri.layerCount       = 1;
            clear_ri.pDepthAttachment = &clear_att;
            dev.cmd_begin_rendering(cmd, clear_ri);
            dev.cmd_end_rendering(cmd);
            shadow_atlas_initialized = true;
        }

        // 逐脏 Tile 渲染（renderArea 精准锁定单个 512x512 Tile，不破坏其余已缓存 Tile！）
        for (const u32 tile_idx : dirty_tiles) {
            const u32 tx = tile_idx % age0_shadow_atlas_grid;
            const u32 ty = tile_idx / age0_shadow_atlas_grid;
            const VkRect2D tile_rect {
                { static_cast<i32>(tx * kTilePixels), static_cast<i32>(ty * kTilePixels) },
                { kTilePixels, kTilePixels }
            };

            VkRenderingAttachmentInfo depth_att {};
            depth_att.sType                   = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            depth_att.imageView               = shadow_atlas_image.view();
            depth_att.imageLayout             = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            depth_att.loadOp                  = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depth_att.storeOp                 = VK_ATTACHMENT_STORE_OP_STORE;
            depth_att.clearValue.depthStencil = { 1.0f, 0 };

            VkRenderingInfo ri {};
            ri.sType            = VK_STRUCTURE_TYPE_RENDERING_INFO;
            ri.renderArea       = tile_rect;
            ri.layerCount       = 1;
            ri.pDepthAttachment = &depth_att;
            dev.cmd_begin_rendering(cmd, ri);

            const VkViewport vp {
                static_cast<f32>(tile_rect.offset.x),
                static_cast<f32>(tile_rect.offset.y),
                static_cast<f32>(kTilePixels),
                static_cast<f32>(kTilePixels),
                0.0f,
                1.0f
            };
            vkCmdSetViewport(cmd, 0, 1, &vp);
            vkCmdSetScissor(cmd, 0, 1, &tile_rect);

            ctx->shadow_depth_pass.bind(cmd);
            const mat4& light_vp = shadow_tile_cache[tile_idx].cached_light_vp;

            for (const auto& item : casters) {
                VkBuffer vb = VK_NULL_HANDLE;
                VkBuffer ib = VK_NULL_HANDLE;
                u32 v_cnt = 0;
                u32 i_cnt = 0;
                vec3 bmin { 0.0f };
                vec3 bmax { 0.0f };
                {
                    std::lock_guard lock(ctx->resource_mutex);
                    const auto it = ctx->meshes.find(item.mesh);
                    if (it == ctx->meshes.end()) continue;
                    vb    = it->second.vertex_buffer.handle();
                    ib    = it->second.index_buffer.handle();
                    v_cnt = it->second.vertex_count;
                    i_cnt = it->second.index_count;
                    bmin  = it->second.aabb_min;
                    bmax  = it->second.aabb_max;
                }
                if (vb == VK_NULL_HANDLE) continue;

                const mat4 light_mvp = light_vp * item.model_matrix;
                if (!is_aabb_visible_in_mvp(light_mvp, bmin, bmax)) continue;

                ctx->shadow_depth_pass.push_constant(cmd, light_mvp, VK_SHADER_STAGE_VERTEX_BIT);
                const VkDeviceSize off = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &off);
                if (ib != VK_NULL_HANDLE && i_cnt > 0) {
                    vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
                    vkCmdDrawIndexed(cmd, i_cnt, 1, 0, 0, 0);
                } else if (v_cnt > 0) {
                    vkCmdDraw(cmd, v_cnt, 1, 0, 0);
                }
            }

            dev.cmd_end_rendering(cmd);
            ++frame_shadow_tiles_rendered;
        }
    } else {
        shadow_atlas_initialized = true;
    }

    ave0::UploadContext::cmd_image_barrier(
        cmd,
        shadow_atlas_image.handle(),
        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_ACCESS_SHADER_READ_BIT,
        depth_range
    );
    shadow_atlas_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

void RenderTargetState::upload_and_cull_lights(
    const SceneLightHeaderUbo& header,
    std::span<const GpuLocalLight> lights,
    Reporter rep
) {
    if (!ensure_light_ubo(rep)) return;
    const usize idx = static_cast<usize>(active_frame_slot) % light_ubo_slots.size();
    auto& slot = light_ubo_slots[idx];
    if (slot.header_mapped) {
        std::memcpy(slot.header_mapped, &header, sizeof(header));
    }
    if (slot.lights_mapped && !lights.empty()) {
        const usize copy_count = std::min<usize>(lights.size(), age0_max_local_lights);
        std::memcpy(slot.lights_mapped, lights.data(), copy_count * sizeof(GpuLocalLight));
    }

    // 仅在 RenderPass 尚未开启时派发 Compute Cluster Light Culling（Vulkan 禁止在 RenderPass 内 vkCmdDispatch）
    if (!recording || render_pass_active || active_cmd == VK_NULL_HANDLE) {
        return;
    }
    auto ctx = context();
    if (!ctx || !ctx->ensure_cluster_cull_pass(rep)) {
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
}

VkDescriptorSet RenderTargetState::active_light_descriptor_set() const noexcept {
    if (light_ubo_slots.empty()) return VK_NULL_HANDLE;
    const usize idx = static_cast<usize>(active_frame_slot) % light_ubo_slots.size();
    return light_ubo_slots[idx].set;
}

void RenderTargetState::abort_if_recording() noexcept {
    pending_text_instances.clear();
    if (!recording) return;
    if (kind == RenderTargetKind::Surface && surface && !surface->headless) {
        surface->sync_needs_recovery = true;
        surface->swapchain_dirty = true;
    }
    recording = false;
    render_pass_active = false;
    active_cmd = VK_NULL_HANDLE;
}

void RenderTargetState::sync_bound_camera(Extent2D ext) noexcept {
    if (!camera_scene || !camera_scene->valid() || !camera_entity.is_valid()) {
        return;
    }
    if (!camera_scene->is_valid(camera_entity)) {
        camera_scene = nullptr;
        camera_entity = alib0::ecs::Entity::null();
        has_custom_vp = false;
        return;
    }
    auto* tf     = camera_scene->get_raw<Transform>(camera_entity);
    auto* viewer = camera_scene->get_raw<Viewer>(camera_entity);
    auto* proj   = camera_scene->get_raw<Projector>(camera_entity);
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

bool RenderTargetState::flush_text_batch(Reporter rep) {
    if (pending_text_instances.empty() || !recording || active_cmd == VK_NULL_HANDLE) {
        return true;
    }
    if (!ensure_render_pass_began(rep)) {
        pending_text_instances.clear();
        return false;
    }

    std::shared_ptr<ContextState> ctx {};
    VkExtent2D ext { 0, 0 };
    TextPipelineKey key {};

    if (kind == RenderTargetKind::Surface && surface && !surface->headless) {
        ctx = surface->ctx;
        ext = surface->swapchain.extent();
        key.color_format = surface->swapchain.format();
        if (!surface->depth_images.empty() && surface->depth_images[active_image_index].valid()) {
            key.depth_format = surface->depth_images[active_image_index].format();
        }
        key.render_pass = surface->legacy_render_pass.handle();
    } else if (kind == RenderTargetKind::Image && image) {
        ctx = image->ctx;
        ext = image->target.extent();
        key.color_format = image->target.color_format();
        if (image->target.has_depth()) {
            key.depth_format = image->target.depth_format();
        }
        key.render_pass = image->target.render_pass();
    }

    if (!ctx || !ctx->text_system_ready || ext.width == 0 || ext.height == 0) {
        pending_text_instances.clear();
        return true;
    }

    key.backend = ctx->active_text_backend;

    // 刷新新增字形至图集 / SSBO（命令缓冲尚未 submit，立即上传在 submit 前已完成）
    ctx->glyph_pool.flush_uploads();

    ave0::GraphicsPass* pass = ctx->get_or_create_text_pass(key, rep);
    if (!pass || !pass->valid()) {
        pending_text_instances.clear();
        return false;
    }

    const u32 count = static_cast<u32>(pending_text_instances.size());
    auto slice = ctx->text_instance_arena.allocate(
        static_cast<VkDeviceSize>(count) * sizeof(ave0::DefaultGlyphInstance),
        alignof(ave0::DefaultGlyphInstance)
    );
    if (!slice.valid()) {
        rep.report(ErrorAge::FrameFailed, "AGE0 text instance arena exhausted ({} glyphs)", count);
        pending_text_instances.clear();
        return false;
    }

    std::memcpy(slice.cpu, pending_text_instances.data(), static_cast<usize>(count) * sizeof(ave0::DefaultGlyphInstance));

    ave0::DefaultTextPushConstants pc {};
    pc.inv_viewport = { 1.0f / static_cast<f32>(ext.width), 1.0f / static_cast<f32>(ext.height) };
    pc.offset       = { 0.0f, 0.0f };
    pc.zoom         = 1.0f;
    if (key.backend == TextBackend::FastSdf || key.backend == TextBackend::FreeTypeSdf) {
        pc.param0 = 0.08f; // SDF softness
        pc.param1 = 0.0f;  // outline_width
        pc.param2 = 0.0f;  // outline_alpha
    } else if (key.backend == TextBackend::GpuCurves) {
        pc.param0 = 1.0f;  // alpha_gamma
        pc.param1 = 1.0f;  // dual_axis
        pc.param2 = 0.0f;
    } else {
        pc.param0 = 1.0f;  // Atlas alpha_gamma
    }

    pass->bind(active_cmd);
    if (const VkDescriptorSet ds = ctx->glyph_pool.descriptor_set(); ds != VK_NULL_HANDLE) {
        pass->bind_descriptor_set(active_cmd, ds, 0);
    }
    pass->push_constant(active_cmd, pc, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);

    const VkBuffer vb = slice.gpu.buffer;
    const VkDeviceSize off = slice.gpu.offset;
    vkCmdBindVertexBuffers(active_cmd, 0, 1, &vb, &off);
    vkCmdDraw(active_cmd, 6, count, 0, 0);

    pending_text_instances.clear();
    return true;
}

} // namespace internal

RenderTarget::RenderTarget(RenderSurface& surface) noexcept {
    (void)bind(surface, Reporter::silent());
}

RenderTarget::RenderTarget(RenderSurface& surface, const RenderTargetFeatures& features, Reporter rep) noexcept {
    if (bind(surface, rep)) {
        (void)set_features(features, rep);
    }
}

RenderTarget::RenderTarget(RenderImage& image) noexcept {
    (void)bind(image, Reporter::silent());
}

RenderTarget::RenderTarget(RenderImage& image, const RenderTargetFeatures& features, Reporter rep) noexcept {
    if (bind(image, rep)) {
        (void)set_features(features, rep);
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
    st->surface = surface.internal_state();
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
    st->image = image.internal_state();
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
        m_state->custom_vp = vp;
        m_state->has_custom_vp = true;
    }
}

void RenderTarget::reset_view_projection() noexcept {
    if (m_state) {
        m_state->custom_vp = mat4(1.0f);
        m_state->has_custom_vp = false;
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
    return glm::ortho(0.0f, static_cast<f32>(ext.width), static_cast<f32>(ext.height), 0.0f, -1.0f, 1.0f);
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
    m_state->camera_scene         = &scene;
    m_state->camera_entity        = camera_entity;
    m_state->camera_auto_viewport = auto_viewport;
    m_state->sync_bound_camera(size());
    return true;
}

void RenderTarget::unbind_camera() noexcept {
    if (m_state) {
        m_state->camera_scene  = nullptr;
        m_state->camera_entity = alib0::ecs::Entity::null();
        m_state->has_custom_vp = false;
    }
}

bool RenderTarget::has_camera() const noexcept {
    return m_state
        && m_state->camera_scene != nullptr
        && m_state->camera_scene->valid()
        && m_state->camera_scene->is_valid(m_state->camera_entity);
}

alib0::ecs::Entity RenderTarget::camera_entity() const noexcept {
    return has_camera() ? m_state->camera_entity : alib0::ecs::Entity::null();
}

void RenderTarget::sync_camera() noexcept {
    if (m_state) {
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
    m_state->last_bound_object_pass = nullptr;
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
    m_state->last_bound_object_pass = nullptr;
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
    m_state->last_bound_object_pass = nullptr;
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
        if (sf.headless) {
            if (!sf.window || sf.window->framebuffer_size().empty()) return false;
            m_state->sync_bound_camera(size());
            m_state->recording = true;
            return true;
        }

        if (sf.suspended || sf.swapchain_dirty || sf.sync_needs_recovery || !sf.swapchain.valid()) {
            if (!sf.recreate_swapchain(rep)) {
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
            (void)sf.recreate_swapchain(rep);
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

        m_state->active_frame_slot      = slot;
        m_state->active_image_index     = image_index;
        m_state->active_cmd             = cmd;
        m_state->last_acquire_result    = acq;
        m_state->pending_clear_color    = clear_color;
        m_state->render_pass_active     = false;
        m_state->recording              = true;
        m_state->frame_culled           = 0;
        m_state->frame_drawn            = 0;
        m_state->frame_material_count   = 0;
        m_state->frame_shadow_tiles_rendered = 0;
        m_state->frame_shadow_tiles_active   = 0;
        m_state->last_bound_object_pass = nullptr;
        m_state->pending_text_instances.clear();
        m_state->sync_bound_camera(Extent2D { ext.width, ext.height });
        if (sf.ctx->text_system_ready) {
            sf.ctx->glyph_pool.begin_frame();
            sf.ctx->text_instance_arena.reset();
        }
        return true;
    }

    // RenderTargetKind::Image
    auto& img = *m_state->image;
    const auto& dev = img.ctx->device;

    if (vkWaitForFences(dev.handle(), 1, &img.fence, VK_TRUE, ave0::ave0_default_acquire_timeout_ns) != VK_SUCCESS) {
        rep.report(ErrorAge::FrameFailed, "Timed out waiting for RenderImage fence");
        return false;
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

    m_state->active_frame_slot      = 0;
    m_state->active_cmd             = img.cmd;
    m_state->pending_clear_color    = clear_color;
    m_state->render_pass_active     = false;
    m_state->recording              = true;
    m_state->frame_culled           = 0;
    m_state->frame_drawn            = 0;
    m_state->frame_material_count   = 0;
    m_state->frame_shadow_tiles_rendered = 0;
    m_state->frame_shadow_tiles_active   = 0;
    m_state->last_bound_object_pass = nullptr;
    m_state->pending_text_instances.clear();
    m_state->sync_bound_camera(size());
    if (img.ctx->text_system_ready) {
        img.ctx->glyph_pool.begin_frame();
        img.ctx->text_instance_arena.reset();
    }
    return true;
}

void RenderTarget::draw_mesh(MeshId mesh, const mat4& model_matrix, Reporter rep) {
    MaterialParams default_mat {};
    default_mat.base_color = Color { 0.78f, 0.86f, 0.82f, 1.0f };
    default_mat.metallic   = 0.08f;
    default_mat.roughness  = 0.38f;
    default_mat.specular   = 0.45f;
    default_mat.shininess  = 48.0f;
    draw_mesh(mesh, model_matrix, default_mat, true, rep);
}

void RenderTarget::draw_mesh(
    MeshId mesh,
    const mat4& model_matrix,
    const MaterialParams& material,
    bool receive_shadow,
    Reporter rep
) {
    if (!is_recording() || mesh == kInvalidMeshId) return;

    std::shared_ptr<internal::ContextState> ctx {};
    internal::ObjectPipelineKey key {};
    key.shader_id       = m_state->active_shader_id;
    key.lighting_mode   = m_state->resolve_lighting_mode();
    key.depth_test      = m_state->resolve_depth_test();
    key.shadows_enabled = m_state->resolve_shadows_enabled();
    bool has_depth      = false;

    if (m_state->kind == RenderTargetKind::Surface && m_state->surface) {
        if (m_state->surface->headless) return;
        ctx = m_state->surface->ctx;
        key.color_format = m_state->surface->swapchain.format();
        if (!m_state->surface->depth_images.empty() && m_state->surface->depth_images[m_state->active_image_index].valid()) {
            key.depth_format = m_state->surface->depth_images[m_state->active_image_index].format();
            has_depth = true;
        }
        key.render_pass = m_state->surface->legacy_render_pass.handle();
    } else if (m_state->kind == RenderTargetKind::Image && m_state->image) {
        ctx = m_state->image->ctx;
        key.color_format = m_state->image->target.color_format();
        if (m_state->image->target.has_depth()) {
            key.depth_format = m_state->image->target.depth_format();
            has_depth = true;
        }
        key.render_pass = m_state->image->target.render_pass();
    }
    if (!ctx) return;

    VkBuffer vb = VK_NULL_HANDLE;
    VkBuffer ib = VK_NULL_HANDLE;
    u32 vertex_count = 0;
    u32 index_count  = 0;
    vec3 aabb_min { 0.0f };
    vec3 aabb_max { 0.0f };
    std::vector<SubMesh> submeshes;
    {
        std::lock_guard lock(ctx->resource_mutex);
        const auto it = ctx->meshes.find(mesh);
        if (it == ctx->meshes.end()) return;
        vb           = it->second.vertex_buffer.handle();
        ib           = it->second.index_buffer.handle();
        vertex_count = it->second.vertex_count;
        index_count  = it->second.index_count;
        aabb_min     = it->second.aabb_min;
        aabb_max     = it->second.aabb_max;
        submeshes    = it->second.submeshes;
    }
    if (vb == VK_NULL_HANDLE) return;

    // CPU 预计算每物体 MVP + 6 平面齐次 AABB 视锥剔除（被剔除的物体直接跳过管线绑定与提交）
    const mat4 mvp = view_projection() * model_matrix;
    if (m_state->frustum_culling_enabled && !internal::is_aabb_visible_in_mvp(mvp, aabb_min, aabb_max)) {
        ++m_state->frame_culled;
        return;
    }

    if (!m_state->ensure_render_pass_began(rep)) return;

    internal::ObjectPipelineEntry* entry = ctx->get_or_create_object_pass(key, has_depth, rep);
    if (!entry || !entry->pass.valid()) return;
    ave0::GraphicsPass* pass = &entry->pass;

    u32 material_slot = 0;
    const VkCommandBuffer cmd = m_state->active_cmd;
    if (key.lighting_mode != LightingMode::Unlit) {
        if (m_state->ensure_light_ubo(rep)) {
            const internal::GpuMaterialData gmat {
                .base_color = { material.base_color.r, material.base_color.g, material.base_color.b, material.base_color.a },
                .emissive   = {
                    material.emissive.r * material.emissive_strength,
                    material.emissive.g * material.emissive_strength,
                    material.emissive.b * material.emissive_strength,
                    receive_shadow ? 1.0f : 0.0f
                },
                .pbr_params = { material.metallic, material.roughness, material.specular, material.shininess },
                .extra      = { material.checker_scale, 0.0f, 0.0f, 0.0f }
            };
            material_slot = m_state->push_frame_material(gmat);
        }
    }

    if (m_state->last_bound_object_pass != pass) {
        pass->bind(cmd);
        if (entry->uses_light_ubo) {
            VkDescriptorSet light_ds = VK_NULL_HANDLE;
            if (key.lighting_mode != LightingMode::Unlit) {
                if (m_state->ensure_light_ubo(rep)) {
                    light_ds = m_state->active_light_descriptor_set();
                }
            } else {
                // lighting=RequiredOff（Unlit）：零 per-RenderTarget UBO 分配，复用 Context 单份只读空占位描述符
                if (ctx->ensure_fallback_light_ubo(rep)) {
                    light_ds = ctx->fallback_light_set;
                }
            }
            if (light_ds != VK_NULL_HANDLE) {
                pass->bind_descriptor_set(cmd, light_ds, 0);
            }
        }
        m_state->last_bound_object_pass = pass;
    }

    const RenderConstants rc {
        .model_matrix = model_matrix,
        .mvp_matrix   = mvp
    };
    pass->push_constant(cmd, rc, VK_SHADER_STAGE_VERTEX_BIT);

    const VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &off);

    if (ib != VK_NULL_HANDLE && index_count > 0) {
        vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
        if (submeshes.empty()) {
            vkCmdDrawIndexed(cmd, index_count, 1, 0, 0, material_slot);
        } else {
            for (const auto& sm : submeshes) {
                if (sm.index_count > 0) {
                    vkCmdDrawIndexed(cmd, sm.index_count, 1, sm.index_offset, 0, material_slot);
                }
            }
        }
    } else if (vertex_count > 0) {
        vkCmdDraw(cmd, vertex_count, 1, 0, material_slot);
    }
    ++m_state->frame_drawn;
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
        sf.current_frame = (slot + 1) % sf.sync.frame_count();
        m_state->recording          = false;
        m_state->render_pass_active = false;
        m_state->active_cmd         = VK_NULL_HANDLE;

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
        m_state->recording          = false;
        m_state->render_pass_active = false;
        m_state->active_cmd         = VK_NULL_HANDLE;
        return false;
    }
    if (!m_state->flush_text_batch(rep)) {
        m_state->recording          = false;
        m_state->render_pass_active = false;
        m_state->active_cmd         = VK_NULL_HANDLE;
        return false;
    }

    auto& img = *m_state->image;
    const auto& dev = img.ctx->device;

    img.target.end(img.cmd);
    m_state->render_pass_active = false;
    if (vkEndCommandBuffer(img.cmd) != VK_SUCCESS) {
        rep.report(ErrorAge::FrameFailed, "vkEndCommandBuffer failed for RenderImage");
        m_state->recording  = false;
        m_state->active_cmd = VK_NULL_HANDLE;
        return false;
    }

    if (vkResetFences(dev.handle(), 1, &img.fence) != VK_SUCCESS) {
        rep.report(ErrorAge::FrameFailed, "vkResetFences failed for RenderImage");
        m_state->recording  = false;
        m_state->active_cmd = VK_NULL_HANDLE;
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
    m_state->recording  = false;
    m_state->active_cmd = VK_NULL_HANDLE;
    if (sub != VK_SUCCESS) {
        rep.report(ErrorAge::FrameFailed, "vkQueueSubmit failed for RenderImage (VkResult={})", static_cast<int>(sub));
        return false;
    }

    if (vkWaitForFences(dev.handle(), 1, &img.fence, VK_TRUE, ave0::ave0_default_acquire_timeout_ns) != VK_SUCCESS) {
        rep.report(ErrorAge::FrameFailed, "Timed out waiting for RenderImage submission");
        return false;
    }
    return true;
}

} // namespace age0

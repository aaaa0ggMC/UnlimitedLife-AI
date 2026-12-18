#include "../internal/culling.h"
#include "../internal/target_state.h"

#include <ave0/reflect/vertex.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <span>
#include <vector>

namespace age0::internal {

namespace {

    alignas(4) constexpr u8 kShadowDepthVertSpv[] = {
        #embed "../../../assets/age0/shaders/shadow-depth-vert.spv"
    };

} // namespace

bool ContextState::ensure_shadow_resources(Reporter rep) {
    if (shadow_sampler.valid() && fallback_shadow_image.valid()) {
        return true;
    }
    if (!ensure_device(nullptr, rep)) {
        return false;
    }

    if (!shadow_sampler.valid()) {
        ave0::SamplerCreateInfo sci {};
        sci.mag_filter     = ave0::Filter::Linear;
        sci.min_filter     = ave0::Filter::Linear;
        sci.mipmap_mode    = ave0::SamplerMipmapMode::Nearest;
        sci.address_u      = ave0::AddressMode::ClampToBorder;
        sci.address_v      = ave0::AddressMode::ClampToBorder;
        sci.address_w      = ave0::AddressMode::ClampToBorder;
        sci.compare_enable = true;
        sci.compare_op     = ave0::CompareOp::LessOrEqual;
        sci.border_color   = ave0::BorderColor::FloatOpaqueWhite;
        if (!shadow_sampler.create(device, sci, rep)) {
            rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create shadow PCF sampler");
            return false;
        }
    }

    if (!fallback_shadow_image.valid()) {
        ave0::ImageCreateInfo ici {};
        ici.width  = 1;
        ici.height = 1;
        ici.format = ave0::Format::D32Sfloat;
        ici.usage  = ave0::ImageUsage::DepthStencilAttachment | ave0::ImageUsage::Sampled | ave0::ImageUsage::TransferDst;
        ici.aspect = ave0::ImageAspect::Depth;
        if (!fallback_shadow_image.create(device, ici, rep)) {
            rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create 1x1 fallback shadow depth image");
            return false;
        }

        // 将 1x1 占位深度图清为 1.0 并转换至 SHADER_READ_ONLY_OPTIMAL（保证零 Validation 报错）
        bool submitted = false;
        {
            std::lock_guard lock(queue_mutex);
            submitted = upload_ctx.submit_immediate([&](VkCommandBuffer cmd) {
                const VkImageSubresourceRange range { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
                ave0::UploadContext::cmd_image_barrier(
                    cmd, fallback_shadow_image.handle(),
                    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                    range
                );
                const VkClearDepthStencilValue clear_val { 1.0f, 0 };
                vkCmdClearDepthStencilImage(cmd, fallback_shadow_image.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear_val, 1, &range);
                ave0::UploadContext::cmd_image_barrier(
                    cmd, fallback_shadow_image.handle(),
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                    range
                );
            }, rep);
        }
        if (!submitted) {
            fallback_shadow_image.destroy();
            rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to initialize 1x1 fallback shadow depth image");
            return false;
        }
        fallback_shadow_image.set_layout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    return true;
}

bool ContextState::ensure_shadow_depth_pass(VkRenderPass legacy_rp, Reporter rep) {
    if (shadow_depth_pass.valid()) {
        return true;
    }
    if (!ensure_device(nullptr, rep)) {
        return false;
    }

    // 复用 MeshVertex（48B 步长），仅保留 location 0 (vec3 position)
    auto vi = ave0::vertex_layout<MeshVertex>().build(rep);
    if (vi.attributes.size() > 1) {
        vi.attributes.resize(1);
    }

    ave0::GraphicsPassDesc desc {};
    desc.vertex_input        = vi;
    desc.push_constants      = {
        VkPushConstantRange {
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
            .offset     = 0,
            .size       = static_cast<u32>(sizeof(mat4))
        }
    };
    desc.cull_mode           = VK_CULL_MODE_NONE;
    desc.depth_test          = true;
    desc.depth_write         = true;
    desc.depth_compare       = VK_COMPARE_OP_LESS_OR_EQUAL;
    desc.depth_bias_enable   = true;
    desc.depth_bias_constant = 1.25f;
    desc.depth_bias_slope    = 1.75f;
    desc.depth_only          = true;
    desc.blend_enable        = false;
    if (device.using_dynamic_rendering()) {
        desc.depth_format = VK_FORMAT_D32_SFLOAT;
    } else {
        desc.render_pass  = legacy_rp;
    }

    auto vert_io = alib0::load_entry_from_memory_view(
        std::as_bytes(std::span(kShadowDepthVertSpv)),
        "age0:shadow_depth.vert.spv"
    ).open();
    alib0::IOContext empty_frag {};
    if (!shadow_depth_pass.create(device, vert_io, empty_frag, desc, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create Shadow Atlas depth-only pipeline");
        return false;
    }
    return true;
}


void RenderTargetState::sync_active_slot_shadow_descriptor(ContextState& ctx) noexcept {
    if (light_ubo_slots.empty() || !shadow_atlas_image.valid() || !ctx.shadow_sampler.valid()) {
        return;
    }
    const usize slot_idx = static_cast<usize>(active_frame_slot) % light_ubo_slots.size();
    auto& slot = light_ubo_slots[slot_idx];
    if (slot.set == VK_NULL_HANDLE || slot.bound_shadow_atlas_generation == shadow_atlas_generation) {
        return;
    }
    const VkDescriptorImageInfo ii {
        ctx.shadow_sampler.handle(),
        shadow_atlas_image.view(),
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
    };
    VkWriteDescriptorSet w {};
    w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet          = slot.set;
    w.dstBinding      = 6;
    w.descriptorCount = 1;
    w.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo      = &ii;
    vkUpdateDescriptorSets(ctx.device.handle(), 1, &w, 0, nullptr);
    slot.bound_shadow_atlas_generation = shadow_atlas_generation;
}

bool RenderTargetState::ensure_shadow_atlas(Reporter rep) {
    if (shadow_atlas_image.valid()) {
        if (recording) {
            if (auto ctx = context()) {
                sync_active_slot_shadow_descriptor(*ctx);
            }
        }
        return true;
    }

    auto ctx = context();
    if (!ctx || !ctx->ensure_shadow_resources(rep)) {
        return false;
    }
    if (!ctx->device.using_dynamic_rendering()) {
        rep.report(ErrorAge::NotSupported, "AGE0 Shadow Atlas requires dynamic rendering; legacy RenderPass is not supported");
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
    if (!ctx->ensure_shadow_depth_pass(VK_NULL_HANDLE, rep)) {
        shadow_atlas_image.destroy();
        return false;
    }

    shadow_atlas_layout      = VK_IMAGE_LAYOUT_UNDEFINED;
    shadow_atlas_initialized = false;
    ++shadow_atlas_generation;

    // 仅更新当前已完成 fence 等待的 active_frame_slot，禁止修改仍在 GPU 使用中的其他在飞槽位
    if (recording) {
        sync_active_slot_shadow_descriptor(*ctx);
    }
    return true;
}


void RenderTargetState::render_shadow_atlas(
    std::span<ShadowCasterRequest> requests,
    std::span<const ShadowMeshDrawItem> casters,
    Reporter rep
) {
    if (frame_shadows_rendered) {
        for (auto& req : requests) {
            if (req.out_tile_index) *req.out_tile_index = -1;
        }
        return;
    }

    frame_shadow_tiles_rendered = 0;
    frame_shadow_tiles_active   = 0;

    for (auto& req : requests) {
        if (req.out_tile_index) *req.out_tile_index = -1;
    }

    if (!resolve_shadows_enabled() || !recording || render_pass_active || active_cmd == VK_NULL_HANDLE) {
        return;
    }
    if (!ensure_light_ubo(rep) || !ensure_shadow_atlas(rep)) {
        return;
    }

    auto ctx = context();
    if (!ctx || !ctx->shadow_depth_pass.valid() || !ctx->device.using_dynamic_rendering()) {
        return;
    }

    // 初始化挂起状态（仅在 vkQueueSubmit 成功后提交到 shadow_tile_cache / shadow_atlas_layout）
    if (!has_pending_shadow_state) {
        pending_shadow_atlas_layout      = shadow_atlas_layout;
        pending_shadow_atlas_initialized = shadow_atlas_initialized;
        pending_shadow_frame_counter     = shadow_frame_counter;
        pending_shadow_rr_cursor         = shadow_rr_cursor;
        pending_shadow_tile_cache        = shadow_tile_cache;
    }

    const u64 cur_frame = pending_shadow_frame_counter + 1u;
    pending_shadow_frame_counter = cur_frame;
    const u32 budget = features.shadow_budget_per_frame;

    // 1. 按 priority 稳定排序，选取最多 age0_shadow_atlas_max_tiles (16) 个请求
    std::vector<usize> req_order(requests.size());
    for (usize i = 0; i < requests.size(); ++i) {
        req_order[i] = i;
    }
    std::stable_sort(req_order.begin(), req_order.end(), [&](usize a, usize b) {
        return requests[a].priority < requests[b].priority;
    });
    const usize active_count = std::min<usize>(req_order.size(), age0_shadow_atlas_max_tiles);

    // 2. 稳定槽位保留：优先保留 owner_key 相同的历史槽位，剩余请求分配空闲槽位或 LRU 淘汰槽位
    std::array<bool, age0_shadow_atlas_max_tiles> slot_claimed {};
    std::array<i32, age0_shadow_atlas_max_tiles> assigned_slot {};
    assigned_slot.fill(-1);

    for (usize k = 0; k < active_count; ++k) {
        const auto& req = requests[req_order[k]];
        for (u32 t = 0; t < age0_shadow_atlas_max_tiles; ++t) {
            if (!slot_claimed[t] && pending_shadow_tile_cache[t].valid &&
                pending_shadow_tile_cache[t].owner_key == req.owner_key) {
                slot_claimed[t] = true;
                assigned_slot[k] = static_cast<i32>(t);
                pending_shadow_tile_cache[t].last_used_frame = cur_frame;
                break;
            }
        }
    }
    for (usize k = 0; k < active_count; ++k) {
        if (assigned_slot[k] >= 0) continue;
        i32 best_t = -1;
        for (u32 t = 0; t < age0_shadow_atlas_max_tiles; ++t) {
            if (!slot_claimed[t] && !pending_shadow_tile_cache[t].valid) {
                best_t = static_cast<i32>(t);
                break;
            }
        }
        if (best_t < 0) {
            u64 oldest_used = UINT64_MAX;
            for (u32 t = 0; t < age0_shadow_atlas_max_tiles; ++t) {
                if (!slot_claimed[t] && pending_shadow_tile_cache[t].last_used_frame < oldest_used) {
                    oldest_used = pending_shadow_tile_cache[t].last_used_frame;
                    best_t = static_cast<i32>(t);
                }
            }
        }
        if (best_t >= 0) {
            slot_claimed[static_cast<usize>(best_t)] = true;
            assigned_slot[k] = best_t;
            pending_shadow_tile_cache[static_cast<usize>(best_t)].last_used_frame = cur_frame;
        }
    }

    // 3. 公平调度：未渲染/更换 owner 最优先 -> 逾期帧数越多越优先 -> priority 越小越优先 -> round-robin 轮转
    struct DirtyCandidate {
        usize active_idx { 0 };
        u32   tile_idx   { 0 };
        bool  never_rendered { false };
        u64   overdue    { 0 };
        f32   priority   { 0.0f };
        u32   rr_dist    { 0 };
    };
    std::vector<DirtyCandidate> candidates;
    candidates.reserve(active_count);
    const u32 rr_base = pending_shadow_rr_cursor % age0_shadow_atlas_max_tiles;

    for (usize k = 0; k < active_count; ++k) {
        if (assigned_slot[k] < 0) continue;
        const u32 t = static_cast<u32>(assigned_slot[k]);
        const auto& req = requests[req_order[k]];
        const auto& cache = pending_shadow_tile_cache[t];
        const bool owner_matches = (cache.valid && cache.owner_key == req.owner_key);
        const bool never_rendered = !owner_matches || !pending_shadow_atlas_initialized;
        u64 overdue = 0;
        bool needs_redraw = never_rendered;
        if (!needs_redraw && req.update_interval > 0) {
            const u64 age = (cur_frame >= cache.last_rendered_frame)
                ? (cur_frame - cache.last_rendered_frame)
                : 0u;
            if (age >= req.update_interval) {
                needs_redraw = true;
                overdue = age - req.update_interval;
            }
        }
        if (needs_redraw) {
            candidates.push_back(DirtyCandidate {
                .active_idx     = k,
                .tile_idx       = t,
                .never_rendered = never_rendered,
                .overdue        = overdue,
                .priority       = req.priority,
                .rr_dist        = (t + age0_shadow_atlas_max_tiles - rr_base) % age0_shadow_atlas_max_tiles
            });
        }
    }

    std::sort(candidates.begin(), candidates.end(), [](const DirtyCandidate& a, const DirtyCandidate& b) {
        if (a.never_rendered != b.never_rendered) return a.never_rendered;
        if (a.overdue != b.overdue) return a.overdue > b.overdue;
        if (a.priority != b.priority) return a.priority < b.priority;
        return a.rr_dist < b.rr_dist;
    });

    const usize redraw_count = std::min<usize>(candidates.size(), budget);
    std::vector<u32> dirty_tiles;
    dirty_tiles.reserve(redraw_count);
    for (usize i = 0; i < redraw_count; ++i) {
        const auto& c = candidates[i];
        const auto& req = requests[req_order[c.active_idx]];
        auto& cache = pending_shadow_tile_cache[c.tile_idx];
        cache.owner_key           = req.owner_key;
        cache.last_rendered_frame = cur_frame;
        cache.last_used_frame     = cur_frame;
        cache.cached_light_vp     = req.light_vp;
        cache.point_origin_face_size = req.point_origin_face_size;
        cache.valid               = true;
        dirty_tiles.push_back(c.tile_idx);
    }
    if (!dirty_tiles.empty()) {
        pending_shadow_rr_cursor = (dirty_tiles.back() + 1u) % age0_shadow_atlas_max_tiles;
    }

    // 4. 填充 GpuShadowTile 表：仅当 owner_key 匹配且有效时激活，绝不泄漏旧 owner 的深度
    constexpr f32 kTileUvSize   = 1.0f / static_cast<f32>(age0_shadow_atlas_grid);
    constexpr u32 kTilePixels   = age0_shadow_atlas_size / age0_shadow_atlas_grid;
    constexpr f32 kInvAtlasSize = 1.0f / static_cast<f32>(age0_shadow_atlas_size);
    std::array<GpuShadowTile, age0_shadow_atlas_max_tiles> gpu_tiles {};

    for (usize k = 0; k < active_count; ++k) {
        if (assigned_slot[k] < 0) continue;
        const u32 t = static_cast<u32>(assigned_slot[k]);
        auto& req = requests[req_order[k]];
        const auto& cache = pending_shadow_tile_cache[t];
        const bool tile_active = (cache.valid && cache.owner_key == req.owner_key);
        if (!tile_active) {
            continue;
        }
        const u32 tx = t % age0_shadow_atlas_grid;
        const u32 ty = t / age0_shadow_atlas_grid;
        gpu_tiles[t] = GpuShadowTile {
            .light_vp      = cache.cached_light_vp,
            .atlas_uv_rect = { static_cast<f32>(tx) * kTileUvSize, static_cast<f32>(ty) * kTileUvSize, kTileUvSize, kTileUvSize },
            .params        = { req.bias, kInvAtlasSize, 1.0f, 0.0f },
            .point_origin_face_size = cache.point_origin_face_size
        };
        if (req.out_tile_index) {
            *req.out_tile_index = static_cast<i32>(t);
        }
        ++frame_shadow_tiles_active;
    }

    // 上传并刷新 ShadowTile 表到当前帧槽位
    const usize slot_idx = static_cast<usize>(active_frame_slot) % light_ubo_slots.size();
    auto& slot = light_ubo_slots[slot_idx];
    if (slot.shadow_tiles_mapped) {
        std::memcpy(slot.shadow_tiles_mapped, gpu_tiles.data(), sizeof(gpu_tiles));
        if (!slot.shadow_tiles_ssbo.flush(0, sizeof(gpu_tiles), rep)) {
            for (auto& req : requests) {
                if (req.out_tile_index) *req.out_tile_index = -1;
            }
            frame_shadow_tiles_active = 0;
            return;
        }
    }

    const bool need_full_init_clear = !pending_shadow_atlas_initialized;
    if (dirty_tiles.empty() && !need_full_init_clear) {
        has_pending_shadow_state = true;
        frame_shadows_rendered   = true;
        return;
    }

    // 单次加锁抓取所有投射物几何信息，避免在每个 Tile 内重复加锁查表
    struct ResolvedCaster {
        VkBuffer vb { VK_NULL_HANDLE };
        VkBuffer ib { VK_NULL_HANDLE };
        u32      v_cnt { 0 };
        u32      i_cnt { 0 };
        vec3     bmin { 0.0f };
        vec3     bmax { 0.0f };
        mat4     model { 1.0f };
    };
    std::vector<ResolvedCaster> resolved_casters;
    if (!dirty_tiles.empty() && !casters.empty()) {
        resolved_casters.reserve(casters.size());
        std::lock_guard lock(ctx->resource_mutex);
        for (const auto& item : casters) {
            const auto it = ctx->meshes.get(item.mesh);
            if (!it) continue;
            const VkBuffer vb = it->vertex_buffer.handle();
            if (vb == VK_NULL_HANDLE) continue;
            frame_resources().retained.push_back(it);
            resolved_casters.push_back(ResolvedCaster {
                .vb    = vb,
                .ib    = it->index_buffer.handle(),
                .v_cnt = it->vertex_count,
                .i_cnt = it->index_count,
                .bmin  = it->aabb_min,
                .bmax  = it->aabb_max,
                .model = item.model_matrix
            });
        }
    }

    const VkCommandBuffer cmd = active_cmd;
    const auto& dev = ctx->device;
    const VkImageSubresourceRange depth_range { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };

    ave0::UploadContext::cmd_image_barrier(
        cmd,
        shadow_atlas_image.handle(),
        pending_shadow_atlas_layout,
        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        (pending_shadow_atlas_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
            : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        (pending_shadow_atlas_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            ? VK_ACCESS_SHADER_READ_BIT
            : 0,
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        depth_range
    );

    // 单次 Dynamic Rendering 覆盖整张图集（首帧 CLEAR，后续 LOAD + vkCmdClearAttachments 局部清理脏 Tile，消除重叠深度 WAW 竞争）
    VkRenderingAttachmentInfo depth_att {};
    depth_att.sType                   = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    depth_att.imageView               = shadow_atlas_image.view();
    depth_att.imageLayout             = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth_att.loadOp                  = need_full_init_clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    depth_att.storeOp                 = VK_ATTACHMENT_STORE_OP_STORE;
    depth_att.clearValue.depthStencil = { 1.0f, 0 };

    VkRenderingInfo ri {};
    ri.sType            = VK_STRUCTURE_TYPE_RENDERING_INFO;
    ri.renderArea       = { { 0, 0 }, { age0_shadow_atlas_size, age0_shadow_atlas_size } };
    ri.layerCount       = 1;
    ri.pDepthAttachment = &depth_att;
    dev.cmd_begin_rendering(cmd, ri);

    if (!dirty_tiles.empty()) {
        ctx->shadow_depth_pass.bind(cmd);
        const auto draw_view = [&](const VkRect2D& rect, const mat4& light_vp) {
            const VkViewport vp {
                static_cast<f32>(rect.offset.x), static_cast<f32>(rect.offset.y),
                static_cast<f32>(rect.extent.width), static_cast<f32>(rect.extent.height), 0.0f, 1.0f
            };
            vkCmdSetViewport(cmd, 0, 1, &vp);
            vkCmdSetScissor(cmd, 0, 1, &rect);
            for (const auto& rc : resolved_casters) {
                const mat4 light_mvp = light_vp * rc.model;
                if (!is_aabb_visible_in_mvp(light_mvp, rc.bmin, rc.bmax, true)) continue;

                ctx->shadow_depth_pass.push_constant(cmd, light_mvp, VK_SHADER_STAGE_VERTEX_BIT);
                const VkDeviceSize off = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &rc.vb, &off);
                if (rc.ib != VK_NULL_HANDLE && rc.i_cnt > 0) {
                    vkCmdBindIndexBuffer(cmd, rc.ib, 0, VK_INDEX_TYPE_UINT32);
                    vkCmdDrawIndexed(cmd, rc.i_cnt, 1, 0, 0, 0);
                } else if (rc.v_cnt > 0) {
                    vkCmdDraw(cmd, rc.v_cnt, 1, 0, 0);
                }
            }
        };
        for (const u32 tile_idx : dirty_tiles) {
            const u32 tx = tile_idx % age0_shadow_atlas_grid;
            const u32 ty = tile_idx / age0_shadow_atlas_grid;
            const VkRect2D tile_rect {
                { static_cast<i32>(tx * kTilePixels), static_cast<i32>(ty * kTilePixels) },
                { kTilePixels, kTilePixels }
            };

            if (!need_full_init_clear) {
                VkClearAttachment clear_att {};
                clear_att.aspectMask              = VK_IMAGE_ASPECT_DEPTH_BIT;
                clear_att.clearValue.depthStencil = { 1.0f, 0 };
                VkClearRect clear_rect {};
                clear_rect.rect           = tile_rect;
                clear_rect.baseArrayLayer = 0;
                clear_rect.layerCount     = 1;
                vkCmdClearAttachments(cmd, 1, &clear_att, 1, &clear_rect);
            }

            const auto& tile = pending_shadow_tile_cache[tile_idx];
            const u32 size = static_cast<u32>(tile.point_origin_face_size.w);
            if (size == 0) {
                draw_view(tile_rect, tile.cached_light_vp);
            } else {
                // 顺序和朝向与 default_object.frag 的主轴选面一致，投影已翻转 Y。
                static constexpr vec3 dirs[] = {
                    {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}
                };
                static constexpr vec3 ups[] = {
                    {0,-1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}, {0,-1,0}, {0,-1,0}
                };
                const vec3 pos(tile.point_origin_face_size);
                for (u32 face = 0; face < 6; ++face) {
                    VkRect2D rect { tile_rect.offset, { size, size } };
                    rect.offset.x += static_cast<i32>((face % 3) * size);
                    rect.offset.y += static_cast<i32>((face / 3) * size);
                    draw_view(rect, tile.cached_light_vp * glm::lookAt(pos, pos + dirs[face], ups[face]));
                }
            }
            ++frame_shadow_tiles_rendered;
        }
    }

    dev.cmd_end_rendering(cmd);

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

    pending_shadow_atlas_initialized = true;
    pending_shadow_atlas_layout      = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    has_pending_shadow_state         = true;
    frame_shadows_rendered           = true;
}


} // namespace age0::internal

#include "../internal/culling.h"
#include "../internal/target_state.h"

#include <age0/render_target.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace age0 {

namespace internal {
VkDescriptorSet FrameResources::textured_set(ContextState& ctx, VkDescriptorSet source,
                                            VkDescriptorSetLayout layout,
                                            std::shared_ptr<const TextureRecord> texture, Reporter rep) {
    for (const auto& binding : bindings)
        if (binding.source == source && binding.texture == texture) return binding.set;

    constexpr u32 batch = 32;
    const usize page = bindings.size() / batch;
    if (page == pools.size()) {
        ave0::DescriptorPool pool;
        ave0::DescriptorPoolCreateInfo info {};
        info.max_sets = batch;
        info.flags = 0;
        info.pool_sizes = {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, batch},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 5 * batch},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * batch}
        };
        if (!pool.create(ctx.device, info, rep)) return VK_NULL_HANDLE;
        pools.push_back(std::move(pool));
    }
    const auto set = pools[page].allocate(layout, rep).handle();
    if (!set) return VK_NULL_HANDLE;
    std::array<VkCopyDescriptorSet, 7> copies {};
    for (u32 b = 0; b < copies.size(); ++b) {
        copies[b] = {VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, nullptr, source, b, 0, set, b, 0, 1};
    }
    const VkDescriptorImageInfo image {texture->sampler.handle(), texture->image.view(),
                                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkWriteDescriptorSet write {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 7, 0, 1,
                                      VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &image, nullptr, nullptr};
    vkUpdateDescriptorSets(ctx.device.handle(), 1, &write, static_cast<u32>(copies.size()), copies.data());
    bindings.push_back({source, std::move(texture), set});
    return set;
}


bool RenderTargetState::ensure_unlit_material_slots(Reporter rep) {
    if (!unlit_material_slots.empty()) {
        return true;
    }
    auto ctx = context();
    if (!ctx || !ctx->ensure_fallback_light_ubo(rep)) {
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
    dpci.flags = 0;
    if (!unlit_material_pool.create(ctx->device, dpci, rep)) {
        return false;
    }

    constexpr VkDeviceSize kMaterialsBytes = static_cast<VkDeviceSize>(age0_max_materials_per_frame) * sizeof(GpuMaterialData);
    const GpuMaterialData default_mat {};

    unlit_material_slots.reserve(slot_count);
    for (u32 i = 0; i < slot_count; ++i) {
        TargetUnlitMaterialSlot slot {};
        if (!slot.materials_ssbo.create(ctx->device, ave0::BufferCreateInfo {
                .size           = kMaterialsBytes,
                .usage          = ave0::BufferUsage::Storage,
                .memory_usage   = ave0::MemoryUsage::CpuToGpu,
                .persistent_map = true
            }, rep)) {
            unlit_material_slots.clear();
            unlit_material_pool.destroy();
            return false;
        }
        slot.materials_mapped = slot.materials_ssbo.map(rep);
        if (!slot.materials_mapped) {
            unlit_material_slots.clear();
            unlit_material_pool.destroy();
            return false;
        }
        auto* mat_dst = static_cast<GpuMaterialData*>(slot.materials_mapped);
        mat_dst[0] = default_mat;
        mat_dst[age0_max_materials_per_frame - 1u] = default_mat;
        if (!slot.materials_ssbo.flush(0, sizeof(default_mat), rep) ||
            !slot.materials_ssbo.flush(
                static_cast<VkDeviceSize>(age0_max_materials_per_frame - 1u) * sizeof(GpuMaterialData),
                sizeof(default_mat),
                rep)) {
            unlit_material_slots.clear();
            unlit_material_pool.destroy();
            return false;
        }

        const auto allocated = unlit_material_pool.allocate(ctx->light_ubo_layout.handle(), rep);
        slot.set = allocated.handle();
        if (slot.set == VK_NULL_HANDLE) {
            unlit_material_slots.clear();
            unlit_material_pool.destroy();
            return false;
        }

        // Unlit 模式下 bindings 0,1,2,3,5,6 复用 Context 只读空占位资源，仅 binding 4 使用独立每帧材质 SSBO
        const VkDescriptorBufferInfo bi0 { ctx->fallback_light_ubo.handle(),         0, sizeof(SceneLightHeaderUbo) };
        const VkDescriptorBufferInfo bi1 { ctx->fallback_lights_ssbo.handle(),       0, sizeof(GpuLocalLight) };
        const VkDescriptorBufferInfo bi2 { ctx->fallback_counts_ssbo.handle(),       0, sizeof(u32) };
        const VkDescriptorBufferInfo bi3 { ctx->fallback_indices_ssbo.handle(),      0, sizeof(u32) };
        const VkDescriptorBufferInfo bi4 { slot.materials_ssbo.handle(),             0, kMaterialsBytes };
        const VkDescriptorBufferInfo bi5 { ctx->fallback_shadow_tiles_ssbo.handle(), 0, sizeof(GpuShadowTile) * age0_shadow_atlas_max_tiles };
        const VkDescriptorImageInfo  ii6 { ctx->shadow_sampler.handle(), ctx->fallback_shadow_image.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };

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

        unlit_material_slots.push_back(std::move(slot));
    }
    return true;
}


u32 RenderTargetState::push_frame_material(const GpuMaterialData& mat, bool unlit, Reporter rep) {
    constexpr u32 kFallbackSlot = age0_max_materials_per_frame - 1u;
    void* mapped = nullptr;
    u32* count_ptr = nullptr;
    if (unlit) {
        if (unlit_material_slots.empty()) return 0;
        const usize slot_idx = static_cast<usize>(active_frame_slot) % unlit_material_slots.size();
        mapped = unlit_material_slots[slot_idx].materials_mapped;
        count_ptr = &frame_unlit_material_count;
    } else {
        if (light_ubo_slots.empty()) return 0;
        const usize slot_idx = static_cast<usize>(active_frame_slot) % light_ubo_slots.size();
        mapped = light_ubo_slots[slot_idx].materials_mapped;
        count_ptr = &frame_material_count;
    }
    if (!mapped) return 0;

    auto* dst = static_cast<GpuMaterialData*>(mapped);
    if (*count_ptr > 0 && std::memcmp(&dst[*count_ptr - 1u], &mat, sizeof(mat)) == 0) {
        return *count_ptr - 1u;
    }
    if (*count_ptr >= kFallbackSlot) {
        if (!frame_material_overflow_reported) {
            frame_material_overflow_reported = true;
            try {
                rep.report(
                    ErrorAge::FrameFailed,
                    "AGE0 per-frame material capacity exhausted ({} slots); using immutable fallback slot",
                    kFallbackSlot
                );
            } catch (...) {
            }
        }
        return kFallbackSlot;
    }
    const u32 idx = *count_ptr;
    dst[idx] = mat;
    ++(*count_ptr);
    return idx;
}


VkDescriptorSet RenderTargetState::active_unlit_descriptor_set() const noexcept {
    if (unlit_material_slots.empty()) return VK_NULL_HANDLE;
    const usize idx = static_cast<usize>(active_frame_slot) % unlit_material_slots.size();
    return unlit_material_slots[idx].set;
}


} // namespace internal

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

    // CPU 预计算每物体 MVP（在获取 resource_mutex 之前拉取，避免持锁期间访问 ECS）
    const mat4 mvp = view_projection() * model_matrix;

    VkBuffer vb = VK_NULL_HANDLE;
    VkBuffer ib = VK_NULL_HANDLE;
    u32 vertex_count = 0;
    u32 index_count  = 0;
    std::shared_ptr<const internal::TextureRecord> texture;
    bool culled = false;
    bool has_single_submesh = false;
    bool has_multi_submesh  = false;
    SubMesh single_submesh {};
    {
        std::lock_guard lock(ctx->resource_mutex);
        const auto it = ctx->meshes.get(mesh);
        if (!it) return;
        vb = it->vertex_buffer.handle();
        if (vb == VK_NULL_HANDLE) return;

        if (m_state->frustum_culling_enabled &&
            !internal::is_aabb_visible_in_mvp(mvp, it->aabb_min, it->aabb_max, true)) {
            culled = true;
        } else {
            m_state->frame_resources().retained.push_back(it);
            if (material.albedo_map != kInvalidTextureId)
                texture = ctx->textures.get(material.albedo_map);
            key.textured = bool(texture);
            ib           = it->index_buffer.handle();
            vertex_count = it->vertex_count;
            index_count  = it->index_count;
            if (ib != VK_NULL_HANDLE && index_count > 0) {
                const auto& sms = it->submeshes;
                if (sms.size() == 1) {
                    single_submesh = sms[0];
                    has_single_submesh = true;
                } else if (sms.size() > 1) {
                    m_state->scratch_submeshes.assign(sms.begin(), sms.end());
                    has_multi_submesh = true;
                }
            }
        }
    }
    if (culled) {
        ++m_state->frame_culled;
        return;
    }

    if (!m_state->ensure_render_pass_began(rep)) return;

    auto entry = ctx->get_or_create_object_pass(key, has_depth, rep);
    if (!entry || !entry->pass.valid()) return;
    m_state->frame_resources().retained.push_back(entry);
    ave0::GraphicsPass* pass = &entry->pass;
    const VkPipeline pipeline_handle = pass->handle();

    const VkCommandBuffer cmd = m_state->active_cmd;
    const bool is_unlit = (key.lighting_mode == LightingMode::Unlit);
    u32 material_slot = 0;
    VkDescriptorSet light_ds = VK_NULL_HANDLE;

    if (entry->uses_light_ubo) {
        if (!is_unlit) {
            if (!m_state->ensure_light_ubo(rep)) return;
            light_ds = m_state->active_light_descriptor_set();
        } else {
            // lighting=RequiredOff（Unlit）：零 per-RenderTarget Light UBO 分配，仅使用独立材质 SSBO + Context 只读占位描述符
            if (!m_state->ensure_unlit_material_slots(rep)) return;
            light_ds = m_state->active_unlit_descriptor_set();
        }
        // Fail-closed：缺少必需描述符集时绝不发出 Draw Call
        if (light_ds == VK_NULL_HANDLE) {
            return;
        }

        if (entry->key.textured) {
            light_ds = m_state->frame_resources().textured_set(*ctx, light_ds, pass->descriptor_set_layout(), texture, rep);
            if (!light_ds) return;
        }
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
        material_slot = m_state->push_frame_material(gmat, is_unlit, rep);
    }

    const bool need_bind_pipeline = (m_state->last_bound_object_pipeline != pipeline_handle);
    const bool need_bind_ds = entry->uses_light_ubo && (need_bind_pipeline || m_state->last_bound_light_ds != light_ds);
    if (need_bind_pipeline) {
        pass->bind(cmd);
    }
    if (need_bind_ds) {
        pass->bind_descriptor_set(cmd, light_ds, 0);
    }
    m_state->last_bound_object_pipeline = pipeline_handle;
    m_state->last_bound_light_ds        = entry->uses_light_ubo ? light_ds : VK_NULL_HANDLE;

    const RenderConstants rc {
        .model_matrix = model_matrix,
        .mvp_matrix   = mvp
    };
    pass->push_constant(cmd, rc, VK_SHADER_STAGE_VERTEX_BIT);

    const VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &off);

    if (ib != VK_NULL_HANDLE && index_count > 0) {
        vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
        if (has_single_submesh) {
            if (single_submesh.index_count > 0) {
                vkCmdDrawIndexed(cmd, single_submesh.index_count, 1, single_submesh.index_offset, 0, material_slot);
            }
        } else if (has_multi_submesh) {
            for (const auto& sm : m_state->scratch_submeshes) {
                if (sm.index_count > 0) {
                    vkCmdDrawIndexed(cmd, sm.index_count, 1, sm.index_offset, 0, material_slot);
                }
            }
        } else {
            vkCmdDrawIndexed(cmd, index_count, 1, 0, 0, material_slot);
        }
    } else if (vertex_count > 0) {
        vkCmdDraw(cmd, vertex_count, 1, 0, material_slot);
    }
    ++m_state->frame_drawn;
}


} // namespace age0

#include "internal/scene_renderer.h"
#include "internal/state_access.h"
#include "internal/target_state.h"

#include <age0/render_target.h>
#include <age0/scene.h>

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <vector>

namespace age0::internal {

void SceneRenderer::submit(Scene& scene, RenderTarget& target, Reporter rep) {
    auto ctx_st    = StateAccess::context_of(scene);
    auto target_st = StateAccess::get(target);
    const u32 target_mask = target.layer_mask();
    vec3 camera_pos(0.0f);
    if (const auto cam_e = target.camera_entity(); cam_e.is_valid() && scene.is_valid(cam_e)) {
        if (const auto* cam_tf = scene.get_raw<Transform>(cam_e)) {
            camera_pos = vec3(cam_tf->world()[3].x, cam_tf->world()[3].y, cam_tf->world()[3].z);
        }
    }

    // 1. 采集场景光源（Directional / Point / Spot / Area）+ Cached Time-Sliced Shadow Atlas + Clustered Forward+ 裁剪
    if (target.resolved_lighting_mode() != LightingMode::Unlit && target_st && ctx_st && ctx_st->device.valid()) {
        const Extent2D ext = target.size();
        const f32 vw = static_cast<f32>(std::max<u32>(ext.width, 1u));
        const f32 vh = static_cast<f32>(std::max<u32>(ext.height, 1u));

        target_st->sync_bound_camera(ext);

        SceneLightHeaderUbo header {};
        header.view_matrix             = target_st->cached_view;
        header.inv_proj_matrix         = glm::inverse(target_st->cached_proj);
        header.dir_direction_intensity = { 0.45f, 0.78f, 0.50f, 0.0f };
        header.dir_color_pad           = { 1.0f, 0.96f, 0.88f, -1.0f };
        header.viewport_size           = { vw, vh, 1.0f / vw, 1.0f / vh };
        header.cluster_dims            = {
            age0_cluster_dim_x,
            age0_cluster_dim_y,
            age0_cluster_dim_z,
            age0_cluster_max_lights_per_cluster
        };

        if (target_st->cached_is_ortho) {
            const f32 z_near = target_st->cached_near;
            const f32 z_far  = std::max(target_st->cached_far, z_near + 1e-3f);
            header.cluster_params = { z_near, z_far, 0.0f, 1.0f };
        } else {
            const f32 z_near = std::max(target_st->cached_near, 1e-4f);
            const f32 z_far  = std::max(target_st->cached_far, z_near + 1e-3f);
            header.cluster_params = { z_near, z_far, std::log(z_far / z_near), 0.0f };
        }

        if (const auto cam_e = target.camera_entity(); cam_e.is_valid() && scene.is_valid(cam_e)) {
            if (const auto* cam_tf = scene.get_raw<Transform>(cam_e)) {
                const vec3 cp(cam_tf->world()[3].x, cam_tf->world()[3].y, cam_tf->world()[3].z);
                header.camera_pos_count = vec4(cp, 0.0f);
            }
        }

        const bool want_shadows = target.shadows_enabled();
        std::vector<ShadowCasterRequest> shadow_reqs;
        i32 dir_shadow_tile = -1;

        bool has_any_light = false;
        for (auto [e, dl] : scene.view<DirectionalLight>()) {
            if (!dl.enabled) continue;
            const vec3 dir = (glm::dot(dl.direction, dl.direction) > 1e-8f)
                ? glm::normalize(dl.direction)
                : vec3(0.45f, 0.78f, 0.50f);
            header.dir_direction_intensity = vec4(dir, dl.intensity);
            header.dir_color_pad           = vec4(dl.color.r, dl.color.g, dl.color.b, -1.0f);
            header.ambient_color_pad       = vec4(dl.ambient.r, dl.ambient.g, dl.ambient.b, dl.studio_reflection);
            has_any_light = true;

            if (want_shadows && dl.cast_shadow && dl.intensity > 0.0f) {
                const f32 ortho_e = std::max(dl.shadow_ortho_extent, 2.0f);
                const vec3 light_pos = dir * (ortho_e * 1.6f);
                const vec3 up = (std::abs(dir.y) > 0.95f) ? vec3(0.0f, 0.0f, 1.0f) : vec3(0.0f, 1.0f, 0.0f);
                const mat4 lv = glm::lookAt(light_pos, vec3(0.0f), up);
                mat4 lp = glm::orthoZO(-ortho_e, ortho_e, -ortho_e, ortho_e, 0.1f, ortho_e * 4.0f);
                lp[1][1] *= -1.0f;
                shadow_reqs.push_back(ShadowCasterRequest {
                    .owner_key       = compute_shadow_owner_key(scene.scene_id(), e, 1u),
                    .light_vp        = lp * lv,
                    .bias            = dl.shadow_bias,
                    .update_interval = dl.shadow_update_interval,
                    .priority        = 0.0f,
                    .out_tile_index  = &dir_shadow_tile
                });
            }
            break;
        }

        std::vector<GpuLocalLight> local_lights;
        struct LocalShadowBinding {
            usize light_idx { 0 };
            bool  is_area   { false };
            i32   tile_idx  { -1 };
        };
        std::vector<LocalShadowBinding> local_shadow_bindings;
        local_shadow_bindings.reserve(age0_shadow_atlas_max_tiles);
        std::vector<ShadowCasterRequest> point_requests;
        std::vector<usize> point_indices;

        for (auto [e, tf, pl] : scene.view<Transform, PointLight>()) {
            if (!pl.enabled || local_lights.size() >= age0_max_local_lights) continue;
            const vec3 pos(tf.world()[3].x, tf.world()[3].y, tf.world()[3].z);
            local_lights.push_back(GpuLocalLight {
                .pos_range       = vec4(pos, pl.range),
                .color_intensity = vec4(pl.color.r, pl.color.g, pl.color.b, pl.intensity),
                .dir_inner       = vec4(0.0f, -1.0f, 0.0f, -2.0f), // <= -1.5 => PointLight
                .outer_pad       = vec4(-2.0f, -1.0f, 0.0f, 0.0f)
            });
            has_any_light = true;
            if (want_shadows && pl.cast_shadow && pl.intensity > 0.0f && pl.range > 0.0f &&
                point_requests.size() < age0_shadow_atlas_max_tiles) {
                // 六面共用一个缓存键。90° 视野之外每边再留两像素，供接缝处 PCF 采样。
                constexpr f32 face_size = static_cast<f32>(age0_shadow_atlas_size / age0_shadow_atlas_grid / 3u);
                const f32 fov = 2.0f * std::atan(face_size / (face_size - 4.0f));
                mat4 proj = glm::perspectiveZO(fov, 1.0f, std::min(0.05f, pl.range * 0.05f), pl.range);
                proj[1][1] *= -1.0f;
                point_indices.push_back(local_lights.size() - 1);
                point_requests.push_back(ShadowCasterRequest {
                    .owner_key       = compute_shadow_owner_key(scene.scene_id(), e, 4u),
                    .light_vp        = proj,
                    .bias            = pl.shadow_bias,
                    .update_interval = pl.shadow_update_interval,
                    .priority        = 3.0f,
                    .point_origin_face_size = vec4(pos, face_size)
                });
            }
        }
        for (auto [e, tf, sl] : scene.view<Transform, SpotLight>()) {
            if (!sl.enabled || local_lights.size() >= age0_max_local_lights) continue;
            const vec3 pos(tf.world()[3].x, tf.world()[3].y, tf.world()[3].z);
            const vec3 fwd = glm::normalize(mat3(tf.world()) * vec3(0.0f, 0.0f, -1.0f));
            const usize lidx = local_lights.size();
            local_lights.push_back(GpuLocalLight {
                .pos_range       = vec4(pos, sl.range),
                .color_intensity = vec4(sl.color.r, sl.color.g, sl.color.b, sl.intensity),
                .dir_inner       = vec4(fwd, std::cos(glm::radians(sl.inner_cone_deg))),
                .outer_pad       = vec4(std::cos(glm::radians(sl.outer_cone_deg)), -1.0f, 0.0f, 1.0f)
            });
            has_any_light = true;

            if (want_shadows && sl.cast_shadow && sl.intensity > 0.0f &&
                local_shadow_bindings.size() + 1 < age0_shadow_atlas_max_tiles) {
                const vec3 up = (std::abs(fwd.y) > 0.95f) ? vec3(0.0f, 0.0f, 1.0f) : vec3(0.0f, 1.0f, 0.0f);
                const mat4 lv = glm::lookAt(pos, pos + fwd, up);
                const f32 fov = glm::radians(std::clamp(sl.outer_cone_deg * 2.0f + 4.0f, 15.0f, 140.0f));
                mat4 lp = glm::perspectiveZO(fov, 1.0f, 0.15f, std::max(sl.range, 1.0f));
                lp[1][1] *= -1.0f;
                local_shadow_bindings.push_back(LocalShadowBinding { lidx, false, -1 });
                shadow_reqs.push_back(ShadowCasterRequest {
                    .owner_key       = compute_shadow_owner_key(scene.scene_id(), e, 2u),
                    .light_vp        = lp * lv,
                    .bias            = sl.shadow_bias,
                    .update_interval = sl.shadow_update_interval,
                    .priority        = 1.0f,
                    .out_tile_index  = nullptr // 下面统一绑定指针避免 vector 扩容失效
                });
            }
        }
        for (auto [e, tf, al] : scene.view<Transform, AreaLight>()) {
            if (!al.enabled || local_lights.size() >= age0_max_local_lights) continue;
            const mat4& w = tf.world();
            const vec3 pos(w[3].x, w[3].y, w[3].z);
            const mat3 basis(w);
            const vec3 right_axis = glm::normalize(basis * vec3(1.0f, 0.0f, 0.0f));
            const vec3 up_axis    = glm::normalize(basis * vec3(0.0f, 1.0f, 0.0f));
            const vec3 fwd        = glm::normalize(glm::cross(up_axis, right_axis));
            const usize lidx = local_lights.size();
            local_lights.push_back(GpuLocalLight {
                .pos_range       = vec4(pos, al.range),
                .color_intensity = vec4(al.color.r, al.color.g, al.color.b, al.intensity),
                .dir_inner       = vec4(right_axis * (al.width * 0.5f), al.two_sided ? 1.0f : 0.0f),
                .outer_pad       = vec4(up_axis * (al.height * 0.5f), 2.0f)
            });
            has_any_light = true;

            if (want_shadows && al.cast_shadow && al.intensity > 0.0f &&
                local_shadow_bindings.size() + 1 < age0_shadow_atlas_max_tiles) {
                const mat4 lv = glm::lookAt(pos, pos + fwd, up_axis);
                mat4 lp = glm::perspectiveZO(glm::radians(110.0f), 1.0f, 0.15f, std::max(al.range, 1.0f));
                lp[1][1] *= -1.0f;
                local_shadow_bindings.push_back(LocalShadowBinding { lidx, true, -1 });
                shadow_reqs.push_back(ShadowCasterRequest {
                    .owner_key       = compute_shadow_owner_key(scene.scene_id(), e, 3u),
                    .light_vp        = lp * lv,
                    .bias            = al.shadow_bias,
                    .update_interval = al.shadow_update_interval,
                    .priority        = 2.0f,
                    .out_tile_index  = nullptr
                });
            }
        }

        // 点光只使用剩余槽位，不挤掉已有的方向光、聚光和面光。
        for (usize i = 0; i < point_requests.size() && shadow_reqs.size() < age0_shadow_atlas_max_tiles; ++i) {
            local_shadow_bindings.push_back(LocalShadowBinding { point_indices[i], false, -1 });
            shadow_reqs.push_back(point_requests[i]);
        }

        // 绑定局部光源的 out_tile_index 指针（vector 不再扩容）
        usize bind_cursor = 0;
        for (auto& req : shadow_reqs) {
            if (req.out_tile_index == nullptr && bind_cursor < local_shadow_bindings.size()) {
                req.out_tile_index = &local_shadow_bindings[bind_cursor++].tile_idx;
            }
        }

        // 收集投射阴影的几何体并执行 Cached Time-Sliced Shadow Atlas 渲染
        if (want_shadows && !shadow_reqs.empty()) {
            std::vector<ShadowMeshDrawItem> shadow_casters;
            for (auto [e, tf, ren] : scene.view<Transform, Renderable>()) {
                if (!ren.visible || !ren.valid() || !ren.cast_shadow) continue;
                if (const auto* vis = scene.get_raw<Visibility>(e); vis && !vis->visible) continue;
                shadow_casters.push_back(ShadowMeshDrawItem { ren.mesh, tf.world() });
            }
            target_st->render_shadow_atlas(shadow_reqs, shadow_casters, rep);
        }

        // 回填每个光源分配到的 Shadow Atlas Tile 索引
        header.dir_color_pad.w = static_cast<f32>(dir_shadow_tile);
        for (const auto& b : local_shadow_bindings) {
            if (b.tile_idx < 0 || b.light_idx >= local_lights.size()) continue;
            if (b.is_area) {
                local_lights[b.light_idx].outer_pad.w = 3.0f + static_cast<f32>(b.tile_idx);
            } else {
                local_lights[b.light_idx].outer_pad.y = static_cast<f32>(b.tile_idx);
            }
        }

        // 若场景未放任何光源，提供温和的默认摄影棚补光防止纯黑
        if (!has_any_light) {
            header.dir_direction_intensity = { 0.45f, 0.78f, 0.50f, 2.2f };
        }
        header.camera_pos_count.w = static_cast<f32>(local_lights.size());
        target_st->upload_and_cull_lights(header, local_lights, rep);
    }

    // 2. 收集可见 3D (Transform, Renderable) 实体，按 layer_mask 过滤，按队列/sort_order/深度排序后提交
    struct DrawItem {
        MeshId mesh;
        mat4 world;
        MaterialParams mat;
        bool receive_shadow;
        RenderQueue queue;
        i32 sort_order;
        f32 dist2;
    };
    std::vector<DrawItem> items;
    for (auto [e, tf, ren] : scene.view<Transform, Renderable>()) {
        if (!ren.visible || !ren.valid() || (ren.layer_mask & target_mask) == 0u) continue;
        if (const auto* vis = scene.get_raw<Visibility>(e); vis && !vis->visible) continue;
        MaterialParams mat {};
        if (const auto* mp = scene.get_raw<MaterialParams>(e)) {
            mat = *mp;
        } else {
            mat.base_color = ren.tint;
            mat.metallic   = 0.08f;
            mat.roughness  = 0.38f;
            mat.specular   = 0.45f;
            mat.shininess  = 48.0f;
            // 显式的 MaterialParams 是实体覆盖。仅持有 ID 时，每帧解析最近一次发布的材质。
            if (ctx_st && ren.material != kInvalidMaterialId) {
                std::lock_guard lock(ctx_st->resource_mutex);
                if (auto data = ctx_st->materials.get(ren.material)) {
                    mat.base_color = data->base_color;
                    mat.metallic   = data->metallic;
                    mat.roughness  = data->roughness;
                    mat.emissive   = data->emissive;
                    mat.albedo_map = data->albedo_texture;
                    mat.normal_map = data->normal_texture;
                }
            }
        }
        RenderQueue queue = ren.queue;
        if (queue == RenderQueue::Opaque && mat.base_color.a < 0.999f) {
            queue = RenderQueue::Transparent;
        }
        const vec3 pos(tf.world()[3].x, tf.world()[3].y, tf.world()[3].z);
        const vec3 diff = pos - camera_pos;
        const f32 dist2 = glm::dot(diff, diff);
        items.push_back(DrawItem{ren.mesh, tf.world(), mat, ren.receive_shadow, queue, ren.sort_order, dist2});
    }
    std::stable_sort(items.begin(), items.end(), [](const DrawItem& a, const DrawItem& b) {
        if (a.queue != b.queue) return static_cast<u8>(a.queue) < static_cast<u8>(b.queue);
        if (a.sort_order != b.sort_order) return a.sort_order < b.sort_order;
        if (a.queue == RenderQueue::Transparent) return a.dist2 > b.dist2; // back-to-front
        return a.dist2 < b.dist2; // front-to-back
    });
    for (const auto& item : items) {
        target.draw_mesh(item.mesh, item.world, item.mat, item.receive_shadow, rep);
    }
}

} // namespace age0::internal

#include <age0/scene.h>
#include "internal/state.h"

#include <algorithm>
#include <cmath>

namespace age0 {

Scene::~Scene() {
    destroy();
}

Scene::Scene(Scene&& other) noexcept = default;
Scene& Scene::operator=(Scene&& other) noexcept = default;

bool Scene::create(Context& ctx, const SceneCreateInfo& info, Reporter rep) {
    if (!ctx.valid()) {
        rep.report(ErrorAge::NotInitialized, "Scene::create requires a valid age0::Context");
        return false;
    }

    destroy();

    m_ctx  = ctx.internal_state();
    m_name = info.name;
    m_ecs  = std::make_unique<alib0::ecs::EntityManager>(info.entity_reserve, info.pool_reserve);
    m_enabled = true;
    return true;
}

void Scene::destroy() noexcept {
    m_render_systems.clear();
    m_update_systems.clear();
    m_ecs.reset();
    m_ctx.reset();
    m_name.clear();
    m_enabled = true;
}

bool Scene::valid() const noexcept {
    return m_ctx != nullptr && m_ecs != nullptr;
}

SystemId Scene::add_update_system(UpdateSystemFn fn, i32 order, std::string_view sys_name) {
    if (!fn) return 0;
    const SystemId id = ++m_next_system_id;
    UpdateEntry entry {
        .id    = id,
        .order = order,
        .name  = std::string(sys_name),
        .fn    = std::move(fn)
    };
    const auto it = std::upper_bound(
        m_update_systems.begin(),
        m_update_systems.end(),
        order,
        [](i32 ord, const UpdateEntry& e) { return ord < e.order; }
    );
    m_update_systems.insert(it, std::move(entry));
    return id;
}

SystemId Scene::add_render_system(RenderSystemFn fn, i32 order, std::string_view sys_name) {
    if (!fn) return 0;
    const SystemId id = ++m_next_system_id;
    RenderEntry entry {
        .id    = id,
        .order = order,
        .name  = std::string(sys_name),
        .fn    = std::move(fn)
    };
    const auto it = std::upper_bound(
        m_render_systems.begin(),
        m_render_systems.end(),
        order,
        [](i32 ord, const RenderEntry& e) { return ord < e.order; }
    );
    m_render_systems.insert(it, std::move(entry));
    return id;
}

bool Scene::remove_update_system(SystemId id) noexcept {
    if (id == 0) return false;
    const auto it = std::find_if(m_update_systems.begin(), m_update_systems.end(), [id](const UpdateEntry& e) {
        return e.id == id;
    });
    if (it == m_update_systems.end()) return false;
    m_update_systems.erase(it);
    return true;
}

bool Scene::remove_render_system(SystemId id) noexcept {
    if (id == 0) return false;
    const auto it = std::find_if(m_render_systems.begin(), m_render_systems.end(), [id](const RenderEntry& e) {
        return e.id == id;
    });
    if (it == m_render_systems.end()) return false;
    m_render_systems.erase(it);
    return true;
}

void Scene::update(f32 dt) {
    if (!valid() || !m_enabled) return;
    if (!m_update_systems.empty()) {
        const auto snapshot = m_update_systems;
        for (const auto& sys : snapshot) {
            if (sys.fn) sys.fn(*this, dt);
        }
    }
    update_hierarchy();
}

bool Scene::set_parent(Entity child, Entity parent, Reporter rep) {
    if (!valid() || !is_valid(child) || !is_valid(parent)) {
        rep.report(ErrorAge::InvalidArgument, "Scene::set_parent requires valid child and parent entities");
        return false;
    }
    if (child == parent) {
        rep.report(ErrorAge::InvalidArgument, "Scene::set_parent cannot parent an entity to itself");
        return false;
    }

    // 迭代环路检测（严禁递归）：确保 parent 不是 child 的后代
    Entity walker = parent;
    constexpr usize kMaxDepth = 512;
    for (usize depth = 0; depth < kMaxDepth && walker.is_valid(); ++depth) {
        if (walker == child) {
            rep.report(ErrorAge::InvalidArgument, "Scene::set_parent detected a hierarchy cycle");
            return false;
        }
        const auto* p = get_raw<Parent>(walker);
        if (!p || !p->entity.is_valid()) break;
        walker = p->entity;
    }

    // 确保双方均有 Transform（Hive 稳定地址）
    auto* child_tf  = get_raw<Transform>(child);
    if (!child_tf)  child_tf  = &(*add<Transform>(child));
    auto* parent_tf = get_raw<Transform>(parent);
    if (!parent_tf) parent_tf = &(*add<Transform>(parent));

    // 若 child 已有旧父节点，先从旧父节点 Children 中移除
    (void)detach_parent(child);

    auto* parent_link = get_raw<Parent>(parent);
    auto* child_par = get_raw<Parent>(child);
    if (!child_par) {
        child_par = &(*add<Parent>(child));
    }
    child_par->entity               = parent;
    child_par->transform            = parent_tf;
    child_par->parent_link          = parent_link;
    child_par->parent_world_version = 0; // 强制下一轮级联重算

    auto* children = get_raw<Children>(parent);
    if (!children) {
        children = &(*add<Children>(parent));
    }
    if (std::find(children->entities.begin(), children->entities.end(), child) == children->entities.end()) {
        children->entities.push_back(child);
    }

    // 若 child 已有子孙，刷新其直接子节点的 parent_link 指针
    if (auto* child_kids = get_raw<Children>(child)) {
        for (Entity grand : child_kids->entities) {
            if (auto* gp = get_raw<Parent>(grand)) {
                gp->parent_link = child_par;
            }
        }
    }

    child_tf->dm_mark();
    return true;
}

bool Scene::detach_parent(Entity child) noexcept {
    if (!valid() || !is_valid(child)) return false;
    auto* par = get_raw<Parent>(child);
    if (!par) return false;

    const Entity old_parent = par->entity;
    if (old_parent.is_valid() && is_valid(old_parent)) {
        if (auto* kids = get_raw<Children>(old_parent)) {
            const auto it = std::find(kids->entities.begin(), kids->entities.end(), child);
            if (it != kids->entities.end()) {
                kids->entities.erase(it);
            }
        }
    }

    // 同步清空直接子节点的 parent_link，防止移除 Parent 后指针悬空
    if (auto* child_kids = get_raw<Children>(child)) {
        for (Entity grand : child_kids->entities) {
            if (auto* gp = get_raw<Parent>(grand)) {
                gp->parent_link = nullptr;
            }
        }
    }

    (void)remove<Parent>(child);
    if (auto* tf = get_raw<Transform>(child)) {
        tf->dm_mark();
    }
    return true;
}

void Scene::update_hierarchy() {
    if (!valid()) return;
    const u64 stamp = ++m_hierarchy_stamp;

    // 1. 先更新所有无 Parent 的根节点（以及单独存在 Transform 的实体）
    for (auto [e, tf] : view<Transform>()) {
        if (has<Parent>(e)) continue;
        if (tf.dm_check()) {
            tf.world_matrix = tf.build_model_matrix();
            ++tf.world_version;
        }
        tf.world_stamp = stamp;
    }

    // 2. 显式迭代祖先栈更新所有带 Parent 的节点（零递归、直接指针解引用、跳过未脏分支）
    struct StackItem {
        Transform* tf { nullptr };
        Parent*    par { nullptr };
    };
    std::vector<StackItem> chain;
    chain.reserve(16);

    for (auto [e, tf, par] : view<Transform, Parent>()) {
        if (tf.world_stamp == stamp) continue;

        chain.clear();
        Transform* cur_tf  = &tf;
        Parent*    cur_par = &par;

        constexpr usize kMaxDepth = 512;
        for (usize depth = 0; depth < kMaxDepth && cur_tf && cur_tf->world_stamp != stamp; ++depth) {
            chain.push_back(StackItem { cur_tf, cur_par });
            if (!cur_par || !cur_par->transform) break;
            cur_tf  = cur_par->transform;
            cur_par = cur_par->parent_link;
        }

        // 自顶向下依次级联计算 world_matrix
        for (usize i = chain.size(); i > 0; --i) {
            auto& item = chain[i - 1];
            Transform& node_tf = *item.tf;
            Parent* node_par   = item.par;

            if (!node_par || !node_par->transform) {
                if (node_tf.dm_check()) {
                    node_tf.world_matrix = node_tf.build_model_matrix();
                    ++node_tf.world_version;
                }
            } else {
                const Transform& p_tf = *node_par->transform;
                const bool local_dirty  = node_tf.dm_check();
                const bool parent_dirty = (node_par->parent_world_version != p_tf.world_version);
                if (local_dirty || parent_dirty) {
                    const mat4& local = node_tf.build_model_matrix();
                    node_tf.world_matrix = p_tf.world_matrix * local;
                    node_par->parent_world_version = p_tf.world_version;
                    ++node_tf.world_version;
                }
            }
            node_tf.world_stamp = stamp;
        }
    }
}

void Scene::draw(RenderTarget& target) {
    if (!valid() || !m_enabled || !target.is_recording()) return;

    // 1. 采集场景光源（Directional / Point / Spot / Area）+ Cached Time-Sliced Shadow Atlas + Clustered Forward+ 裁剪
    auto target_st = target.internal_state();
    if (target.resolved_lighting_mode() != LightingMode::Unlit && target_st && m_ctx && m_ctx->device.valid()) {
        const Extent2D ext = target.size();
        const f32 vw = static_cast<f32>(std::max<u32>(ext.width, 1u));
        const f32 vh = static_cast<f32>(std::max<u32>(ext.height, 1u));

        target_st->sync_bound_camera(ext);

        internal::SceneLightHeaderUbo header {};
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

        const f32 z_near = std::max(target_st->cached_near, 1e-4f);
        const f32 z_far  = std::max(target_st->cached_far, z_near + 1e-3f);
        header.cluster_params = {
            z_near,
            z_far,
            std::log(z_far / z_near),
            target_st->cached_is_ortho ? 1.0f : 0.0f
        };

        if (const auto cam_e = target.camera_entity(); cam_e.is_valid() && is_valid(cam_e)) {
            if (const auto* cam_tf = get_raw<Transform>(cam_e)) {
                const vec3 cp(cam_tf->world()[3].x, cam_tf->world()[3].y, cam_tf->world()[3].z);
                header.camera_pos_count = vec4(cp, 0.0f);
            }
        }

        const bool want_shadows = target.shadows_enabled();
        std::vector<internal::ShadowCasterRequest> shadow_reqs;
        i32 dir_shadow_tile = -1;

        bool has_any_light = false;
        for (auto [e, dl] : view<DirectionalLight>()) {
            if (!dl.enabled) continue;
            const vec3 dir = (glm::dot(dl.direction, dl.direction) > 1e-8f)
                ? glm::normalize(dl.direction)
                : vec3(0.45f, 0.78f, 0.50f);
            header.dir_direction_intensity = vec4(dir, dl.intensity);
            header.dir_color_pad           = vec4(dl.color.r, dl.color.g, dl.color.b, -1.0f);
            header.ambient_color_pad       = vec4(dl.ambient.r, dl.ambient.g, dl.ambient.b, 0.0f);
            has_any_light = true;

            if (want_shadows && dl.cast_shadow && dl.intensity > 0.0f) {
                const f32 ortho_e = std::max(dl.shadow_ortho_extent, 2.0f);
                const vec3 light_pos = dir * (ortho_e * 1.6f);
                const vec3 up = (std::abs(dir.y) > 0.95f) ? vec3(0.0f, 0.0f, 1.0f) : vec3(0.0f, 1.0f, 0.0f);
                const mat4 lv = glm::lookAt(light_pos, vec3(0.0f), up);
                mat4 lp = glm::orthoZO(-ortho_e, ortho_e, -ortho_e, ortho_e, 0.1f, ortho_e * 4.0f);
                lp[1][1] *= -1.0f;
                shadow_reqs.push_back(internal::ShadowCasterRequest {
                    .owner_key       = (e.id << 4) | 1u,
                    .light_vp        = lp * lv,
                    .bias            = dl.shadow_bias,
                    .update_interval = dl.shadow_update_interval,
                    .priority        = 0.0f,
                    .out_tile_index  = &dir_shadow_tile
                });
            }
            break;
        }

        std::vector<internal::GpuLocalLight> local_lights;
        struct LocalShadowBinding {
            usize light_idx { 0 };
            bool  is_area   { false };
            i32   tile_idx  { -1 };
        };
        std::vector<LocalShadowBinding> local_shadow_bindings;
        local_shadow_bindings.reserve(age0_shadow_atlas_max_tiles);

        for (auto [e, tf, pl] : view<Transform, PointLight>()) {
            if (!pl.enabled || local_lights.size() >= age0_max_local_lights) continue;
            const vec3 pos(tf.world()[3].x, tf.world()[3].y, tf.world()[3].z);
            local_lights.push_back(internal::GpuLocalLight {
                .pos_range       = vec4(pos, pl.range),
                .color_intensity = vec4(pl.color.r, pl.color.g, pl.color.b, pl.intensity),
                .dir_inner       = vec4(0.0f, -1.0f, 0.0f, -2.0f), // <= -1.5 => PointLight
                .outer_pad       = vec4(-2.0f, -1.0f, 0.0f, 0.0f)
            });
            has_any_light = true;
        }
        for (auto [e, tf, sl] : view<Transform, SpotLight>()) {
            if (!sl.enabled || local_lights.size() >= age0_max_local_lights) continue;
            const vec3 pos(tf.world()[3].x, tf.world()[3].y, tf.world()[3].z);
            const vec3 fwd = glm::normalize(mat3(tf.world()) * vec3(0.0f, 0.0f, -1.0f));
            const usize lidx = local_lights.size();
            local_lights.push_back(internal::GpuLocalLight {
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
                shadow_reqs.push_back(internal::ShadowCasterRequest {
                    .owner_key       = (e.id << 4) | 2u,
                    .light_vp        = lp * lv,
                    .bias            = sl.shadow_bias,
                    .update_interval = sl.shadow_update_interval,
                    .priority        = 1.0f,
                    .out_tile_index  = nullptr // 下面统一绑定指针避免 vector 扩容失效
                });
            }
        }
        for (auto [e, tf, al] : view<Transform, AreaLight>()) {
            if (!al.enabled || local_lights.size() >= age0_max_local_lights) continue;
            const mat4& w = tf.world();
            const vec3 pos(w[3].x, w[3].y, w[3].z);
            const mat3 basis(w);
            const vec3 right_axis = glm::normalize(basis * vec3(1.0f, 0.0f, 0.0f));
            const vec3 up_axis    = glm::normalize(basis * vec3(0.0f, 1.0f, 0.0f));
            const vec3 fwd        = glm::normalize(glm::cross(up_axis, right_axis));
            const usize lidx = local_lights.size();
            local_lights.push_back(internal::GpuLocalLight {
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
                shadow_reqs.push_back(internal::ShadowCasterRequest {
                    .owner_key       = (e.id << 4) | 3u,
                    .light_vp        = lp * lv,
                    .bias            = al.shadow_bias,
                    .update_interval = al.shadow_update_interval,
                    .priority        = 2.0f,
                    .out_tile_index  = nullptr
                });
            }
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
            std::vector<internal::ShadowMeshDrawItem> shadow_casters;
            for (auto [e, tf, ren] : view<Transform, Renderable>()) {
                if (!ren.visible || !ren.valid() || !ren.cast_shadow) continue;
                if (const auto* vis = get_raw<Visibility>(e); vis && !vis->visible) continue;
                shadow_casters.push_back(internal::ShadowMeshDrawItem { ren.mesh, tf.world() });
            }
            target_st->render_shadow_atlas(shadow_reqs, shadow_casters, Reporter::silent());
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
        target_st->upload_and_cull_lights(header, local_lights, Reporter::silent());
    }

    // 2. 自动绘制场景内所有可见的 3D (Transform, Renderable) 实体（自动携带每实体 MaterialParams 与 receive_shadow）
    for (auto [e, tf, ren] : view<Transform, Renderable>()) {
        if (!ren.visible || !ren.valid()) continue;
        if (const auto* vis = get_raw<Visibility>(e); vis && !vis->visible) continue;
        if (const auto* mp = get_raw<MaterialParams>(e)) {
            target.draw_mesh(ren.mesh, tf.world(), *mp, ren.receive_shadow);
        } else {
            MaterialParams fallback_mat {};
            fallback_mat.base_color = ren.tint;
            fallback_mat.metallic   = 0.08f;
            fallback_mat.roughness  = 0.38f;
            fallback_mat.specular   = 0.45f;
            fallback_mat.shininess  = 48.0f;
            target.draw_mesh(ren.mesh, tf.world(), fallback_mat, ren.receive_shadow);
        }
    }

    // 3. 按优先级执行自定义 Render 系统（如 2D HUD / 文字叠层 / 特效 Pass）
    if (!m_render_systems.empty()) {
        const auto snapshot = m_render_systems;
        for (const auto& sys : snapshot) {
            if (sys.fn) sys.fn(*this, target);
        }
    }
}

} // namespace age0

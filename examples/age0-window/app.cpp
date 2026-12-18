#include "app.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>

namespace age0_window {

namespace {

    // 展示场景的调色板按 sRGB 选色；光照和材质运算使用线性 RGB。
    age0::Color srgb(age0::u8 r, age0::u8 g, age0::u8 b) {
        const auto linear = [](age0::u8 c) {
            const float x = c / 255.0f;
            return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
        };
        return { linear(r), linear(g), linear(b), 1.0f };
    }

    std::string find_system_font() {
        static constexpr const char* kCandidates[] = {
            "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/noto/NotoSans-Regular.ttf",
            "/usr/share/fonts/TTF/DejaVuSans.ttf"
        };
        for (const char* p : kCandidates) {
            if (std::filesystem::exists(p)) return p;
        }
        return {};
    }

} // namespace

Application::Application(AppConfig cfg, alib0::Logger& log) noexcept
    : m_cfg(std::move(cfg))
    , m_log(log) {}

bool Application::setup() {
    if (!m_ctx.create(age0::ContextCreateInfo {
            .app_name = "AGE0 Stanford Dragon Showcase",
            .enable_validation = m_cfg.validation,
            .headless = m_cfg.headless
        }, m_err)) {
        m_log.error("Failed to create age0::Context");
        return false;
    }

    if (!m_surface.create(m_ctx, age0::RenderSurfaceCreateInfo {
            .title = "AGE0 — Stanford Dragon (Drag/WASD: Orbit, Scroll: Zoom, Space: Pause, B: Text Backend, ESC: Quit)",
            .width = 1280,
            .height = 720,
            .style = age0::WindowStyle::Resizable,
            .present_mode = age0::PresentMode::VSync,
            .enable_depth = true,
            .headless = m_cfg.headless
        }, m_err)) {
        m_log.error("Failed to create age0::RenderSurface");
        return false;
    }

    if (!m_target.bind(m_surface, m_err)) {
        m_log.error("Failed to bind RenderTarget to RenderSurface");
        return false;
    }

    if (!m_scene.create(m_ctx, age0::SceneCreateInfo { .name = "DragonScene" }, m_err)) {
        m_log.error("Failed to create age0::Scene");
        return false;
    }

    // 1. 创建并绑定 3D 透视相机（ECS 复合对象）与 Clustered Forward+ PBR + Cached Shadow Atlas
    m_camera.emplace(m_scene, "MainCamera");
    m_camera->projector() = age0::Projector::classic(16.0f / 9.0f, 45.0f, 0.05f, 100.0f);
    m_camera->transform().set_position({ 0.0f, 1.8f, m_cam_dist }).look_at({ 0.0f, 0.15f, 0.0f });
    if (!m_target.bind_camera(*m_camera, true, m_err)) {
        m_log.error("Failed to bind Camera to RenderTarget");
        return false;
    }
    (void)m_target.set_features(age0::RenderTargetFeatures {
        .lighting                = age0::FeaturePolicy::Optional,
        .preferred_light         = age0::LightingMode::Pbr,
        .depth_test              = age0::FeaturePolicy::RequiredOn,
        .shadows                 = age0::FeaturePolicy::Optional,
        .shadow_budget_per_frame = 7 // 方向光 + 3 聚光 + 2 面光 + 1 点光，运动时同步刷新
    }, m_err);

    // 2. 构建神殿建筑环境（石砖地板、双层基座、8 根石柱、4 个 PBR 材质图腾）与 30 盏可见多类型动态光源
    build_environment_and_lights();

    // 3. 加载斯坦福龙（或回退内置球体），通过包围盒自动居中并安放在中央双层基座上
    alib0::Clock load_clock;
    std::string loaded_label = "Procedural Sphere";
    bool loaded_ok = false;
    if (!m_cfg.model.empty() && std::filesystem::exists(m_cfg.model)) {
        loaded_ok = m_model.load(m_ctx, alib0::load_entry(m_cfg.model, m_err), m_err);
        if (loaded_ok) {
            loaded_label = std::filesystem::path(m_cfg.model).filename().string();
        }
    }
    if (!loaded_ok) {
        loaded_ok = m_model.create_from_mesh(m_ctx, age0::MeshData::sphere(1.0f, 32, 48, "FallbackSphere"), {}, m_err);
    }

    age0::u32 tri_count = 0;
    if (loaded_ok) {
        m_model_root = m_scene.create_entity();
        (void)m_scene.add<age0::Tag>(m_model_root, age0::Tag { .name = "ModelPivot" });
        (void)m_scene.add<age0::Transform>(m_model_root)->set_position({ 0.0f, 0.0f, 0.0f });

        const auto spawned = m_model.instantiate(m_scene, m_model_root, m_err);
        if (!m_model.meshes().empty()) {
            const auto minfo = m_ctx.mesh_info(m_model.meshes()[0]);
            if (minfo.valid) {
                tri_count = minfo.index_count / 3;
                const age0::vec3 center = (minfo.aabb_min + minfo.aabb_max) * 0.5f;
                const age0::vec3 extent = minfo.aabb_max - minfo.aabb_min;
                const float max_dim = std::max({ extent.x, extent.y, extent.z, 1e-4f });
                const float norm_scale = 2.5f / max_dim;
                const float bottom_y = (minfo.aabb_min.y - center.y) * norm_scale;
                for (auto e : spawned) {
                    if (auto* tf = m_scene.get_raw<age0::Transform>(e)) {
                        tf->set_scale(age0::vec3(norm_scale));
                        // 精准贴合基座顶面 (y = -0.80)
                        tf->set_position({
                            -center.x * norm_scale,
                            -center.y * norm_scale - bottom_y - 0.80f,
                            -center.z * norm_scale
                        });
                    }
                    // 抛光翡翠：保留介质高光，靠底色而非金属度表现玉色。
                    auto* mp = m_scene.get_raw<age0::MaterialParams>(e);
                    if (!mp) mp = &(*m_scene.add<age0::MaterialParams>(e));
                    mp->base_color = srgb(105, 217, 174);
                    mp->metallic   = 0.0f;
                    mp->roughness  = 0.31f;
                    mp->specular   = 0.65f;
                    mp->shininess  = 72.0f;
                }
            }
        }
        m_scene.update_hierarchy();
    }

    const auto stats = m_ctx.staging_stats();
    m_log.info("AGE0 initialized | device='{}' | dynamic_rendering={} | model='{}' ({} tris, {:.1f} ms) | staging={} slots ({} KiB, {} grows)",
        m_ctx.device_name().empty() ? "<headless>" : m_ctx.device_name(),
        m_ctx.using_dynamic_rendering(),
        loaded_label,
        tri_count,
        load_clock.get_offset(),
        stats.active_thread_slots,
        stats.total_staging_bytes / 1024,
        stats.auto_grows
    );

    setup_input_bindings();

    // 3. 加载系统字体并挂载文字叠层（自动探测 #embed 着色器 + 自动合批）
    if (const auto font_path = find_system_font(); !font_path.empty()) {
        if (m_ctx.add_font("default", alib0::load_entry(font_path, m_err), m_err)) {
            m_backends = m_ctx.available_text_backends();
            for (age0::usize i = 0; i < m_backends.size(); ++i) {
                if (m_backends[i] == m_ctx.text_backend()) {
                    m_backend_idx = i;
                    break;
                }
            }

            (void)m_title_text.create(
                m_ctx,
                std::format("AGE0 — {} ({} tris)", loaded_label, tri_count),
                age0::TextStyle { .font_size = 34.0f, .color = age0::Color::white() },
                m_err
            );
            m_title_text.set_position({ 32.0f, 48.0f, 0.0f });

            (void)m_hint_text.create(
                m_ctx,
                "",
                age0::TextStyle { .font_size = 17.0f, .color = age0::Color::from_rgba8(205, 222, 240) },
                m_err
            );
            m_hint_text.set_position({ 32.0f, 88.0f, 0.0f });
            refresh_hint_text();

            m_scene.add_render_system([this](age0::Scene&, age0::RenderTarget& rt) {
                if (m_title_text.valid()) rt.draw(m_title_text);
                if (m_hint_text.valid())  rt.draw(m_hint_text);
            }, 10, "HudTextOverlay");
        }
    }

    m_surface.on<age0::EventFramebufferResizing>([this](age0::EventFramebufferResizing& ev) -> bool {
        m_log.info("[Listener] Framebuffer resizing -> {}x{}", ev.width, ev.height);
        return true;
    });

    m_frame_clock.reset();
    return true;
}

void Application::build_environment_and_lights() {
    const age0::MeshId cube_mesh   = m_ctx.register_mesh(age0::MeshData::cube(1.0f, "EnvCube"), m_err);
    const age0::MeshId sphere_mesh = m_ctx.register_mesh(age0::MeshData::sphere(0.5f, 18, 24, "EnvSphere"), m_err);

    auto spawn_box = [&](age0::vec3 pos, age0::vec3 scale, const age0::MaterialParams& mat,
                         bool cast_sh = true, bool recv_sh = true,
                         age0::Scene::Entity parent = age0::Scene::Entity::null()) -> age0::Scene::Entity {
        auto e = m_scene.create_entity();
        (void)m_scene.add<age0::Transform>(e)->set_position(pos).set_scale(scale);
        auto r = m_scene.add<age0::Renderable>(e);
        r->mesh           = cube_mesh;
        r->visible        = true;
        r->cast_shadow    = cast_sh;
        r->receive_shadow = recv_sh;
        (void)m_scene.add<age0::MaterialParams>(e, mat);
        if (parent.is_valid()) {
            (void)m_scene.set_parent(e, parent, m_err);
        }
        return e;
    };

    // 1. 神殿厚石砖台面（顶面 y = -1.25，底面 y = -1.57；带实体厚度，任何视角均不会与基座/柱底共面产生 Z-fighting）
    {
        auto floor_e = m_scene.create_entity();
        (void)m_scene.add<age0::Transform>(floor_e)->set_position({ 0.0f, -1.41f, 0.0f }).set_scale({ 28.0f, 0.32f, 28.0f });
        auto r = m_scene.add<age0::Renderable>(floor_e);
        r->mesh           = cube_mesh;
        r->visible        = true;
        r->cast_shadow    = false;
        r->receive_shadow = true;
        age0::MaterialParams fm {};
        fm.base_color    = srgb(101, 115, 139);
        fm.metallic      = 0.04f;
        fm.roughness     = 0.39f;
        fm.specular      = 0.55f;
        fm.shininess     = 56.0f;
        fm.checker_scale = 0.65f;
        (void)m_scene.add<age0::MaterialParams>(floor_e, fm);
    }

    // 2. 中央双层黑曜石/鎏金基座（略微嵌入石台 0.02 防止共面，顶面在 y = -0.80）
    {
        age0::MaterialParams obsidian {};
        obsidian.base_color = srgb(48, 56, 68);
        obsidian.metallic   = 0.05f;
        obsidian.roughness  = 0.22f;
        obsidian.specular   = 0.70f;
        obsidian.shininess  = 84.0f;

        age0::MaterialParams gold_trim {};
        gold_trim.base_color = srgb(255, 190, 83);
        gold_trim.metallic   = 0.88f;
        gold_trim.roughness  = 0.24f;
        gold_trim.specular   = 0.85f;
        gold_trim.shininess  = 96.0f;

        (void)spawn_box({ 0.0f, -1.13f, 0.0f }, { 3.3f, 0.28f, 3.3f }, obsidian);
        (void)spawn_box({ 0.0f, -0.96f, 0.0f }, { 2.85f, 0.08f, 2.85f }, gold_trim);
        (void)spawn_box({ 0.0f, -0.86f, 0.0f }, { 2.60f, 0.12f, 2.60f }, obsidian);
    }

    // 3. 八角神殿石柱阵（Parent/Children 层级：底座略微嵌入石台 0.02，杜绝共面 Z-fighting）
    {
        age0::MaterialParams stone {};
        stone.base_color = srgb(168, 162, 152);
        stone.metallic   = 0.04f;
        stone.roughness  = 0.78f;
        stone.specular   = 0.22f;
        stone.shininess  = 24.0f;

        age0::MaterialParams cap_bronze {};
        cap_bronze.base_color = srgb(210, 144, 83);
        cap_bronze.metallic   = 0.65f;
        cap_bronze.roughness  = 0.35f;

        constexpr age0::u32 kPillars = 8;
        constexpr float kRingR = 5.8f;
        for (age0::u32 i = 0; i < kPillars; ++i) {
            const float a = (static_cast<float>(i) / static_cast<float>(kPillars)) * 6.2831853f + 0.3927f;
            auto root = m_scene.create_entity();
            (void)m_scene.add<age0::Transform>(root)->set_position({ kRingR * std::cos(a), -1.25f, kRingR * std::sin(a) });
            (void)spawn_box({ 0.0f, 0.21f, 0.0f }, { 0.95f, 0.46f, 0.95f }, stone, true, true, root);
            (void)spawn_box({ 0.0f, 2.10f, 0.0f }, { 0.56f, 3.40f, 0.56f }, stone, true, true, root);
            (void)spawn_box({ 0.0f, 3.92f, 0.0f }, { 0.92f, 0.28f, 0.92f }, cap_bronze, true, true, root);
        }
    }

    // 4. 四个环绕悬浮 PBR 材质展示图腾（镀铬金属 / 紫铜 / 哑光陶土 / 抛光翡翠）
    {
        struct TotemSpec { age0::Color col; float met; float rough; bool is_sphere; };
        const std::array<TotemSpec, 4> specs {{
            { srgb(230, 236, 244), 0.96f, 0.10f, true  }, // 镀铬镜面球
            { srgb(225, 135, 88),  0.86f, 0.22f, false }, // 抛光紫铜块
            { srgb(196, 98,  72),  0.02f, 0.86f, true  }, // 哑光赤陶球
            { srgb(64,  196, 152), 0.0f,  0.16f, false }  // 抛光碧玉块
        }};
        for (age0::usize i = 0; i < specs.size(); ++i) {
            auto e = m_scene.create_entity();
            (void)m_scene.add<age0::Transform>(e)->set_scale(age0::vec3(specs[i].is_sphere ? 0.65f : 0.52f));
            auto r = m_scene.add<age0::Renderable>(e);
            r->mesh           = specs[i].is_sphere ? sphere_mesh : cube_mesh;
            r->visible        = true;
            r->cast_shadow    = true;
            r->receive_shadow = true;
            age0::MaterialParams mp {};
            mp.base_color = specs[i].col;
            mp.metallic   = specs[i].met;
            mp.roughness  = specs[i].rough;
            mp.specular   = 0.6f;
            mp.shininess  = 64.0f;
            (void)m_scene.add<age0::MaterialParams>(e, mp);
            m_totems.push_back(e);
        }
    }

    // 5. 主方向光（开启 Shadow Atlas 实时投射阴影）
    {
        auto sun = m_scene.create_entity();
        (void)m_scene.add<age0::Tag>(sun, age0::Tag { .name = "SunLight" });
        (void)m_scene.add<age0::DirectionalLight>(sun, age0::DirectionalLight {
            .direction              = { 0.55f, 0.85f, 0.42f },
            .color                  = srgb(255, 238, 218),
            .intensity              = 1.45f,
            .ambient                = srgb(55, 70, 97),
            .cast_shadow            = true,
            .shadow_update_interval = 1,
            .shadow_bias            = 0.002f,
            .shadow_ortho_extent    = 9.5f,
            .studio_reflection      = 0.82f
        });
    }

    // 6. 24 盏动态环绕彩色点光源（每盏附带自发光球体，肉眼可见光群穿梭）
    constexpr age0::u32 kPointLightCount = 24;
    m_point_lights.reserve(kPointLightCount);
    for (age0::u32 i = 0; i < kPointLightCount; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kPointLightCount);
        const float hue = t * 6.2831853f;
        const auto channel = [](float phase) {
            const float x = 0.5f + 0.5f * std::sin(phase);
            return 0.015f + 0.985f * x * x;
        };
        const age0::Color col {
            channel(hue),
            channel(hue + 2.0943951f),
            channel(hue + 4.1887902f),
            1.0f
        };

        auto e = m_scene.create_entity();
        (void)m_scene.add<age0::Transform>(e)->set_scale(age0::vec3(0.14f));
        (void)m_scene.add<age0::PointLight>(e, age0::PointLight {
            .color       = col,
            .intensity   = 3.4f,
            .range       = 4.8f,
            .cast_shadow = (i == 0), // 内环一盏灯投射六面阴影，其余仅补光
            .shadow_update_interval = 1
        });
        auto r = m_scene.add<age0::Renderable>(e);
        r->mesh           = sphere_mesh;
        r->visible        = true;
        r->cast_shadow    = false;
        r->receive_shadow = false;
        age0::MaterialParams em {};
        em.base_color        = col;
        em.emissive          = col;
        em.emissive_strength = 3.5f;
        em.roughness         = 0.2f;
        (void)m_scene.add<age0::MaterialParams>(e, em);
        m_point_lights.push_back(e);
    }

    // 7. 3 盏顶部追踪聚光灯，扫动时每帧刷新阴影
    {
        struct SpotSpec { age0::Color col; float outer_deg; };
        const std::array<SpotSpec, 3> spots {{
            { srgb(255, 204, 118), 28.0f },
            { srgb(130, 150, 255), 30.0f },
            { srgb(255, 118, 196), 30.0f }
        }};
        for (const auto& sp : spots) {
            auto e = m_scene.create_entity();
            (void)m_scene.add<age0::Transform>(e)->set_scale({ 0.22f, 0.22f, 0.34f });
            (void)m_scene.add<age0::SpotLight>(e, age0::SpotLight {
                .color                  = sp.col,
                .intensity              = 14.0f,
                .range                  = 14.0f,
                .inner_cone_deg         = 14.0f,
                .outer_cone_deg         = sp.outer_deg,
                .cast_shadow            = true,
                .shadow_update_interval = 1,
                .shadow_bias            = 0.0022f
            });
            auto r = m_scene.add<age0::Renderable>(e);
            r->mesh           = cube_mesh;
            r->visible        = true;
            r->cast_shadow    = false;
            r->receive_shadow = false;
            age0::MaterialParams em {};
            em.base_color        = sp.col;
            em.emissive          = sp.col;
            em.emissive_strength = 2.8f;
            (void)m_scene.add<age0::MaterialParams>(e, em);
            m_spot_lights.push_back(e);
        }
    }

    // 8. 2 块摄影棚矩形柔光区域光与可见发光柔光板实体
    {
        struct AreaSpec { age0::Color col; float w; float h; };
        const std::array<AreaSpec, 2> areas {{
            { srgb(255, 224, 184), 2.4f, 1.3f },
            { srgb(88,  212, 255), 2.6f, 1.4f }
        }};
        for (const auto& ar : areas) {
            auto e = m_scene.create_entity();
            (void)m_scene.add<age0::Transform>(e)->set_scale({ ar.w, ar.h, 0.05f });
            (void)m_scene.add<age0::AreaLight>(e, age0::AreaLight {
                .color                  = ar.col,
                .intensity              = 6.5f,
                .width                  = ar.w,
                .height                 = ar.h,
                .range                  = 14.0f,
                .two_sided              = false,
                .cast_shadow            = true,
                .shadow_update_interval = 1,
                .shadow_bias            = 0.0025f
            });
            auto r = m_scene.add<age0::Renderable>(e);
            r->mesh           = cube_mesh;
            r->visible        = true;
            r->cast_shadow    = false;
            r->receive_shadow = false;
            age0::MaterialParams em {};
            em.base_color        = ar.col;
            em.emissive          = ar.col;
            em.emissive_strength = 2.2f;
            (void)m_scene.add<age0::MaterialParams>(e, em);
            m_area_lights.push_back(e);
        }
    }
}

void Application::refresh_hint_text() {
    if (!m_hint_text.valid()) return;
    m_hint_text.set_string(std::format(
        "Light: {} [L] | Shadow: {} [K] | Cull: {} [F] | 1 Dir + {} Pt + {} Spot + {} Area | Text: {} [B] | [Space] Pause",
        age0::lighting_mode_name(m_target.lighting_mode()),
        m_target.shadows_enabled() ? "ON (Atlas PCF)" : "OFF",
        m_target.frustum_culling() ? "ON" : "OFF",
        m_point_lights.size(),
        m_spot_lights.size(),
        m_area_lights.size(),
        age0::text_backend_name(m_ctx.text_backend())
    ));
}

void Application::setup_input_bindings() {
    auto& in = m_surface.input();
    in.bind_action("toggle_pause", age0::Key::Space);

    in.bind_axis("orbit_x", age0::Key::A, age0::Key::D, 1.5f);
    in.add_axis_source("orbit_x", age0::Input::AxisSource::mouse_x(0.008f, age0::MouseButton::Left));
    in.add_axis_source("orbit_x", age0::Input::AxisSource::touch_x(0.008f));

    in.bind_axis("orbit_y", age0::Key::S, age0::Key::W, 1.2f);
    in.add_axis_source("orbit_y", age0::Input::AxisSource::mouse_y(0.008f, age0::MouseButton::Left));
    in.add_axis_source("orbit_y", age0::Input::AxisSource::touch_y(0.008f));

    in.bind_axis("zoom", age0::Input::AxisSource::scroll_y(-0.25f));
    in.add_axis_source("zoom", age0::Input::AxisSource::touch_pinch(-0.01f));
}

void Application::handle_events() {
    m_surface.poll_events();

    while (auto ev = m_surface.poll_event()) {
        if (ev->is<age0::EventClosed>()) {
            m_surface.close();
        } else if (const auto* k = ev->get_if<age0::EventKey>()) {
            if (k->pressed && !k->repeat) {
                if (k->key == age0::Key::Escape) {
                    m_surface.close();
                } else if (k->key == age0::Key::V) {
                    const auto next = (m_surface.present_mode() == age0::PresentMode::VSync)
                        ? age0::PresentMode::Mailbox
                        : age0::PresentMode::VSync;
                    m_surface.set_present_mode(next);
                    m_log.info("[Event] Switched PresentMode -> {}",
                        next == age0::PresentMode::VSync ? "VSync" : "Mailbox");
                } else if (k->key == age0::Key::L) {
                    const auto next = static_cast<age0::LightingMode>((static_cast<age0::u8>(m_target.lighting_mode()) + 1) % 3);
                    m_target.set_lighting_mode(next);
                    m_log.info("[Event] Switched LightingMode -> {}", age0::lighting_mode_name(next));
                    refresh_hint_text();
                } else if (k->key == age0::Key::K) {
                    auto f = m_target.features();
                    f.shadows = (f.shadows == age0::FeaturePolicy::RequiredOff)
                        ? age0::FeaturePolicy::Optional
                        : age0::FeaturePolicy::RequiredOff;
                    (void)m_target.set_features(f, m_err);
                    m_log.info("[Event] Switched Shadows -> {}", m_target.shadows_enabled() ? "ON" : "OFF");
                    refresh_hint_text();
                } else if (k->key == age0::Key::F) {
                    m_target.set_frustum_culling(!m_target.frustum_culling());
                    m_log.info("[Event] Switched Frustum Culling -> {}", m_target.frustum_culling() ? "ON" : "OFF");
                    refresh_hint_text();
                } else if (k->key == age0::Key::B && !m_backends.empty()) {
                    m_backend_idx = (m_backend_idx + 1) % m_backends.size();
                    const auto next = m_backends[m_backend_idx];
                    if (m_ctx.set_text_backend(next, m_err)) {
                        m_log.info("[Event] Switched TextBackend -> {}", age0::text_backend_name(next));
                        refresh_hint_text();
                    }
                }
            }
        }
    }
}

void Application::update(float dt) {
    const auto& in = m_surface.input();
    if (in.is_action_just_pressed("toggle_pause")) {
        m_paused = !m_paused;
    }

    if (!m_paused) {
        m_yaw += dt * 0.45f;
        m_light_angle += dt * 0.9f;
    }

    // 4 个悬浮 PBR 材质展示图腾绕基座公转自转
    for (age0::usize i = 0; i < m_totems.size(); ++i) {
        if (auto* tf = m_scene.get_raw<age0::Transform>(m_totems[i])) {
            const float a = static_cast<float>(i) * 1.5707963f + m_light_angle * 0.35f + 0.60f;
            const float y = 0.05f + 0.25f * std::sin(m_light_angle * 1.3f + static_cast<float>(i) * 1.4f);
            tf->set_position({ 3.1f * std::cos(a), y, 3.1f * std::sin(a) })
               .set_rotation(glm::angleAxis(m_light_angle * 0.8f + static_cast<float>(i), age0::vec3(0.4f, 1.0f, 0.2f)));
        }
    }

    // 24 盏彩色自发光点光源分双环绕龙与神殿穿梭
    const age0::usize pt_count = m_point_lights.size();
    for (age0::usize i = 0; i < pt_count; ++i) {
        auto* tf = m_scene.get_raw<age0::Transform>(m_point_lights[i]);
        if (!tf) continue;
        const bool upper = (i % 2 == 0);
        const float base_ang = (static_cast<float>(i) / static_cast<float>(pt_count)) * 6.2831853f;
        const float ang = base_ang + (upper ? m_light_angle + 0.24f : -m_light_angle * 0.72f);
        const float radius = upper ? 2.4f : 4.2f;
        const float y = (upper ? 1.10f : -0.35f) + 0.35f * std::sin(m_light_angle * 1.6f + base_ang * 2.0f);
        tf->set_position({ radius * std::cos(ang), y, radius * std::sin(ang) });
    }

    // 3 盏带实时阴影的聚光灯在龙上方扫射追踪
    for (age0::usize i = 0; i < m_spot_lights.size(); ++i) {
        if (auto* tf = m_scene.get_raw<age0::Transform>(m_spot_lights[i])) {
            const float phase = static_cast<float>(i) * 2.0943951f;
            const float a = phase + m_light_angle * (i == 0 ? 0.55f : -0.40f);
            tf->set_position({ 3.2f * std::cos(a), 3.3f, 3.2f * std::sin(a) })
               .look_at({ 0.0f, 0.1f, 0.0f });
        }
    }

    // 2 块带阴影的摄影棚矩形柔光区域光缓慢摆动
    if (m_area_lights.size() >= 2) {
        if (auto* tf = m_scene.get_raw<age0::Transform>(m_area_lights[0])) {
            const float a = 0.55f + 0.45f * std::sin(m_light_angle * 0.35f);
            tf->set_position({ 4.0f * std::cos(a), 1.7f, 4.0f * std::sin(a) }).look_at({ 0.0f, 0.1f, 0.0f });
        }
        if (auto* tf = m_scene.get_raw<age0::Transform>(m_area_lights[1])) {
            const float a = 3.55f + 0.45f * std::cos(m_light_angle * 0.30f);
            tf->set_position({ 4.0f * std::cos(a), 1.4f, 4.0f * std::sin(a) }).look_at({ 0.0f, 0.1f, 0.0f });
        }
    }

    m_yaw   += in.axis_value("orbit_x") * (in.is_mouse_down(age0::MouseButton::Left) ? 1.0f : dt);
    m_pitch  = std::clamp(m_pitch + in.axis_value("orbit_y") * (in.is_mouse_down(age0::MouseButton::Left) ? 1.0f : dt), 0.02f, 1.15f);
    m_cam_dist = std::clamp(m_cam_dist + in.axis_value("zoom"), 2.0f, 16.0f);

    if (m_model_root.is_valid()) {
        if (auto* tf = m_scene.get_raw<age0::Transform>(m_model_root)) {
            tf->set_rotation(glm::angleAxis(1.15f + m_yaw * 0.65f, age0::vec3(0.0f, 1.0f, 0.0f)));
        }
    }

    if (m_camera && m_camera->valid()) {
        const float cam_y = 0.35f + m_cam_dist * std::sin(m_pitch);
        const float horiz = m_cam_dist * std::cos(m_pitch);
        const float cam_x = horiz * std::sin(m_yaw * 0.25f);
        const float cam_z = horiz * std::cos(m_yaw * 0.25f);
        m_camera->transform().set_position({ cam_x, cam_y, cam_z }).look_at({ 0.0f, 0.15f, 0.0f });
        // 镜头绕到单面柔光板背后时只隐藏灯板几何体，仍保留实际照明。
        for (const auto e : m_area_lights) {
            const auto* tf = m_scene.get_raw<age0::Transform>(e);
            auto* panel = m_scene.get_raw<age0::Renderable>(e);
            if (tf && panel) {
                panel->visible = glm::dot(tf->view_direction(), m_camera->transform().position - tf->position) > 0.0f;
            }
        }
    }

    m_scene.update(dt);
}

void Application::render() {
    const age0::Color clear_color = srgb(19, 28, 49);
    if (m_target.begin_frame(clear_color, m_err)) {
        m_target.draw(m_scene);
        (void)m_target.end_frame(m_err);
    }
}

int Application::run() {
    while (m_surface.is_open()) {
        const float dt = static_cast<float>(m_frame_clock.get_offset() * 0.001);
        m_frame_clock.clear_offset();

        handle_events();
        update(dt);
        render();

        ++m_frame_count;
        if (m_cfg.max_frames > 0 && m_frame_count >= m_cfg.max_frames) {
            m_surface.close();
        }
    }

    m_log.info("AGE0 clean exit after {} frames", m_frame_count);
    return 0;
}

} // namespace age0_window

#include <age0/age0.h>
#include <alib0/perf.h>
#include <gtest/gtest.h>

#include <atomic>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

    /// 构造一个合法的最小内存 GLB 2.0（含 2 级父子节点、三角形网格与 PBR 材质）
    std::vector<std::byte> make_test_glb(std::string_view mat_name = "HeroMat") {
        // 3 个顶点 (float3 * 3 = 36 bytes) + 3 个 u16 索引 (6 bytes + 2 bytes pad = 8 bytes) = 44 bytes
        const float positions[9] = {
            0.0f, 0.0f, 0.0f,
            1.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f
        };
        const age0::u16 indices[3] = { 0, 1, 2 };

        std::vector<age0::u8> bin(44, 0);
        std::memcpy(bin.data(), positions, sizeof(positions));
        std::memcpy(bin.data() + 36, indices, sizeof(indices));

        std::string json = std::string(R"({
            "asset": {"version": "2.0"},
            "buffers": [{"byteLength": 44}],
            "bufferViews": [
                {"buffer": 0, "byteOffset": 0, "byteLength": 36},
                {"buffer": 0, "byteOffset": 36, "byteLength": 6}
            ],
            "accessors": [
                {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"},
                {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}
            ],
            "materials": [
                {
                    "name": ")") + std::string(mat_name) + R"(",
                    "pbrMetallicRoughness": {
                        "baseColorFactor": [0.25, 0.5, 0.75, 1.0],
                        "metallicFactor": 0.2,
                        "roughnessFactor": 0.6
                    }
                }
            ],
            "meshes": [
                {
                    "name": "TriMesh",
                    "primitives": [
                        {"attributes": {"POSITION": 0}, "indices": 1, "material": 0}
                    ]
                }
            ],
            "nodes": [
                {"name": "RootArm", "translation": [10.0, 0.0, 0.0], "children": [1]},
                {"name": "ChildBlade", "translation": [0.0, 5.0, 0.0], "mesh": 0}
            ]
        })";

        while (json.size() % 4 != 0) json.push_back(' ');

        const age0::u32 json_len = static_cast<age0::u32>(json.size());
        const age0::u32 bin_len  = static_cast<age0::u32>(bin.size());
        const age0::u32 total_len = 12u + 8u + json_len + 8u + bin_len;

        std::vector<std::byte> glb(total_len);
        age0::u8* dst = reinterpret_cast<age0::u8*>(glb.data());

        // GLB Header: magic="glTF", version=2, length=total_len
        std::memcpy(dst + 0, "glTF", 4);
        const age0::u32 version = 2;
        std::memcpy(dst + 4, &version, 4);
        std::memcpy(dst + 8, &total_len, 4);

        // JSON Chunk
        const age0::u32 json_type = 0x4E4F534Au;
        std::memcpy(dst + 12, &json_len, 4);
        std::memcpy(dst + 16, &json_type, 4);
        std::memcpy(dst + 20, json.data(), json_len);

        // BIN Chunk
        const age0::usize bin_hdr = 20u + json_len;
        const age0::u32 bin_type = 0x004E4942u;
        std::memcpy(dst + bin_hdr + 0, &bin_len, 4);
        std::memcpy(dst + bin_hdr + 4, &bin_type, 4);
        std::memcpy(dst + bin_hdr + 8, bin.data(), bin_len);

        return glb;
    }

} // namespace

TEST(Age0Hierarchy, PointerCachedParentCascadeAndCycleGuard) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, {}, err));

    auto root  = scene.create_entity();
    auto mid   = scene.create_entity();
    auto leaf  = scene.create_entity();

    auto root_tf = scene.add<age0::Transform>(root);
    auto mid_tf  = scene.add<age0::Transform>(mid);
    auto leaf_tf = scene.add<age0::Transform>(leaf);

    root_tf->set_position({ 10.0f, 0.0f, 0.0f });
    mid_tf->set_position({ 0.0f, 5.0f, 0.0f });
    leaf_tf->set_position({ 0.0f, 0.0f, 3.0f });

    ASSERT_TRUE(scene.set_parent(mid, root, err));
    ASSERT_TRUE(scene.set_parent(leaf, mid, err));

    // 验证 Parent 直接缓存了 Hive 稳定地址的父级 Transform* 指针
    const auto* mid_par = scene.get_raw<age0::Parent>(mid);
    const auto* leaf_par = scene.get_raw<age0::Parent>(leaf);
    ASSERT_NE(mid_par, nullptr);
    ASSERT_NE(leaf_par, nullptr);
    EXPECT_EQ(mid_par->transform, &(*root_tf));
    EXPECT_EQ(leaf_par->transform, &(*mid_tf));

    // 环路保护：禁止把 root 挂到 leaf 下
    EXPECT_FALSE(scene.set_parent(root, leaf, err));

    scene.update(0.016f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][0], 10.0f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][1], 5.0f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][2], 3.0f);

    // 移动根节点后再次级联
    root_tf->translate({ -4.0f, 2.0f, 0.0f });
    scene.update(0.016f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][0], 6.0f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][1], 7.0f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][2], 3.0f);

    // 解除父子关系后恢复为独立世界坐标
    ASSERT_TRUE(scene.detach_parent(leaf));
    scene.update(0.016f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][0], 0.0f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][1], 0.0f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][2], 3.0f);
}

TEST(Age0Model, GltfBinarySceneAndMaterialConflictPolicies) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    // 1. 测试手动注册材质重名冲突策略：Error / ReuseExisting / AutoRename
    age0::MaterialData mat { .name = "SharedMetal", .metallic = 0.9f };
    const auto m1 = ctx.register_material(mat, err);
    ASSERT_NE(m1, age0::kInvalidMaterialId);

    alib0::Error conflict_err;
    EXPECT_EQ(ctx.register_material(mat, conflict_err, age0::NameConflictPolicy::Error), age0::kInvalidMaterialId);
    EXPECT_TRUE(conflict_err.has_error());

    EXPECT_EQ(ctx.register_material(mat, err, age0::NameConflictPolicy::ReuseExisting), m1);

    const auto m2 = ctx.register_material(mat, err, age0::NameConflictPolicy::AutoRename);
    ASSERT_NE(m2, age0::kInvalidMaterialId);
    EXPECT_NE(m2, m1);
    EXPECT_EQ(ctx.find_material("SharedMetal#2"), m2);

    // 2. 加载内存 GLB 2.0 并直接返回完整 Scene（含 Parent 层级、Renderable、MaterialParams）
    const auto glb_bytes = make_test_glb("HeroMat");
    const auto entry = alib0::load_entry_from_memory_view(glb_bytes, "hero.glb");

    auto scene_opt = age0::load_gltf_scene(ctx, entry, err);
    ASSERT_TRUE(scene_opt.has_value());
    auto& scene = *scene_opt;
    EXPECT_EQ(scene.entity_count(), 2u);

    age0::Scene::Entity root_e {};
    age0::Scene::Entity blade_e {};
    for (auto [e, tag] : scene.view<age0::Tag>()) {
        if (tag.name == "RootArm") root_e = e;
        if (tag.name == "ChildBlade") blade_e = e;
    }
    ASSERT_TRUE(root_e.is_valid());
    ASSERT_TRUE(blade_e.is_valid());

    // 验证层级指针与世界矩阵级联：(10,0,0) + (0,5,0) = (10,5,0)
    const auto* blade_par = scene.get_raw<age0::Parent>(blade_e);
    ASSERT_NE(blade_par, nullptr);
    EXPECT_EQ(blade_par->entity, root_e);
    EXPECT_EQ(blade_par->transform, scene.get_raw<age0::Transform>(root_e));

    const auto* blade_tf = scene.get_raw<age0::Transform>(blade_e);
    ASSERT_NE(blade_tf, nullptr);
    EXPECT_FLOAT_EQ(blade_tf->world()[3][0], 10.0f);
    EXPECT_FLOAT_EQ(blade_tf->world()[3][1], 5.0f);

    // 验证 Renderable 与 MaterialParams 已自动挂载
    const auto* blade_ren = scene.get_raw<age0::Renderable>(blade_e);
    ASSERT_NE(blade_ren, nullptr);
    EXPECT_TRUE(blade_ren->valid());
    EXPECT_NE(blade_ren->material, age0::kInvalidMaterialId);

    const auto* blade_mp = scene.get_raw<age0::MaterialParams>(blade_e);
    ASSERT_NE(blade_mp, nullptr);
    EXPECT_NEAR(blade_mp->base_color.r, 0.25f, 1e-4f);
    EXPECT_NEAR(blade_mp->metallic, 0.2f, 1e-4f);

    // 3. 再次加载同一份 GLB：默认 AutoRename 自动避开 "HeroMat" 冲突，正常返回新 Scene
    auto scene2_opt = age0::load_gltf_scene(ctx, entry, err);
    ASSERT_TRUE(scene2_opt.has_value());
    EXPECT_NE(ctx.find_material("HeroMat#2"), age0::kInvalidMaterialId);

    // 4. 过程式 Cube 网格创建与实例化
    age0::Model cube_model;
    ASSERT_TRUE(cube_model.create_from_mesh(ctx, age0::MeshData::cube(2.0f, "TestCube"), age0::MaterialData { .name = "CubeMat" }, err));
    const auto spawned = cube_model.instantiate(scene, root_e, err);
    ASSERT_EQ(spawned.size(), 1u);
    EXPECT_TRUE(scene.has<age0::Renderable>(spawned[0]));
    EXPECT_EQ(scene.get_raw<age0::Parent>(spawned[0])->entity, root_e);
}

TEST(Age0Model, MultiThreadedPerTidStagingUploadAndChunking) {
    alib0::Error err;
    age0::Context ctx;
    // 故意使用最小 64 KiB 分片，迫使大网格触发多轮分块拷贝，同时 4 线程并发上传
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo {
        .headless = true,
        .staging_chunk_bytes = 64u * 1024u
    }, err));

    // 生成一个 > 128 KiB 的高细分球体，确保触发多片分块拷贝
    const auto big_sphere = age0::MeshData::sphere(1.0f, 48, 64, "BigSphere");
    ASSERT_GT(big_sphere.vertices.size() * sizeof(age0::MeshVertex), 64u * 1024u);

    constexpr int kThreads = 4;
    constexpr int kMeshesPerThread = 4;
    std::atomic<int> success_count { 0 };
    std::vector<std::thread> workers;
    workers.reserve(kThreads);

    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&, t]() {
            alib0::Error local_err;
            for (int i = 0; i < kMeshesPerThread; ++i) {
                age0::MeshData m = big_sphere;
                m.name = "MT_Sphere"; // 故意同名，验证并发 AutoRename 线程安全
                const auto mid = ctx.register_mesh(m, local_err, age0::NameConflictPolicy::AutoRename);
                if (mid != age0::kInvalidMeshId) {
                    success_count.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    for (auto& w : workers) w.join();

    EXPECT_EQ(success_count.load(std::memory_order_acquire), kThreads * kMeshesPerThread);

    // 验证借出/归还复用池 + 自动扩容：槽位数不超过峰值并发线程数，且已自动扩容
    const auto stats = ctx.staging_stats();
    EXPECT_GE(stats.active_thread_slots, 1u);
    EXPECT_LE(stats.active_thread_slots, static_cast<age0::usize>(kThreads));
    EXPECT_GE(stats.auto_grows, 1u);
    EXPECT_GT(stats.total_staging_bytes, stats.active_thread_slots * 64u * 1024u);
    EXPECT_EQ(stats.total_uploads, static_cast<age0::u64>(kThreads * kMeshesPerThread * 2)); // VB + IB

    // 再顺序跑 5 个短生命周期新线程，验证完全复用已有池槽位（不新增槽位、不析构重建）
    const auto slots_before = stats.active_thread_slots;
    for (int s = 0; s < 5; ++s) {
        std::thread([&]() {
            alib0::Error local_err;
            age0::MeshData m = big_sphere;
            m.name = "SeqReuseSphere";
            EXPECT_NE(ctx.register_mesh(m, local_err, age0::NameConflictPolicy::AutoRename), age0::kInvalidMeshId);
        }).join();
    }
    EXPECT_EQ(ctx.staging_stats().active_thread_slots, slots_before);
}

TEST(Age0Model, DefaultObjectShaderOffscreen3DRender) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::RenderImage image;
    ASSERT_TRUE(image.create(ctx, age0::RenderImageCreateInfo {
        .width = 128,
        .height = 128,
        .format = age0::ImageFormat::RGBA8Unorm,
        .enable_depth = true
    }, err));

    age0::RenderTarget target(image);
    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, {}, err));

    age0::Camera cam(scene, "OffscreenCam");
    cam.projector() = age0::Projector::classic(1.0f, 45.0f, 0.1f, 50.0f);
    cam.transform().set_position({ 0.0f, 1.0f, 4.0f }).look_at({ 0.0f, 0.0f, 0.0f });
    ASSERT_TRUE(target.bind_camera(cam, true, err));

    age0::Model cube;
    ASSERT_TRUE(cube.create_from_mesh(ctx, age0::MeshData::cube(1.6f, "RenderTestCube"), {}, err));
    EXPECT_EQ(ctx.staging_stats().total_uploads, 2u);
    EXPECT_EQ(ctx.staging_stats().total_chunks, 1u);
    const auto spawned = cube.instantiate(scene, age0::Scene::Entity::null(), err);
    ASSERT_EQ(spawned.size(), 1u);

    auto sun = scene.create_entity();
    (void)scene.add<age0::DirectionalLight>(sun, age0::DirectionalLight { .intensity = 2.5f });
    auto pt = scene.create_entity();
    (void)scene.add<age0::Transform>(pt)->set_position({ 2.0f, 1.5f, 2.5f });
    (void)scene.add<age0::PointLight>(pt, age0::PointLight { .color = age0::Color::cyan(), .intensity = 8.0f, .range = 10.0f });
    scene.update_hierarchy();

    // 依次验证三种 Vulkan Specialization Constants 光照模式均能正确特化编译并产出有效像素
    for (age0::LightingMode mode : { age0::LightingMode::Unlit, age0::LightingMode::BlinnPhong, age0::LightingMode::Pbr }) {
        target.set_lighting_mode(mode);
        EXPECT_EQ(target.lighting_mode(), mode);

        ASSERT_TRUE(target.begin_frame(age0::Color::black(), err));
        target.draw(scene);
        ASSERT_TRUE(target.end_frame(err));

        std::vector<age0::u8> pixels;
        ASSERT_TRUE(image.readback_rgba8(pixels, err));
        age0::usize lit_pixels = 0;
        for (age0::usize i = 0; i + 3 < pixels.size(); i += 4) {
            if (pixels[i] > 20 || pixels[i + 1] > 20 || pixels[i + 2] > 20) {
                ++lit_pixels;
            }
        }
        EXPECT_GT(lit_pixels, 500u) << "LightingMode " << age0::lighting_mode_name(mode) << " produced too few lit pixels";
    }
}

TEST(Age0Model, MultiTargetFeaturePolicyAndSpecLazyShaderHook) {
    age0::Context ctx;
    age0::Error err;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo {
        .app_name          = "age0-spec-hook-test",
        .enable_validation = false,
        .headless          = true
    }, err));

    // 1. 两个相同格式的离屏 RenderImage，用于验证 PipelineCache 共享、RequiredOff 零 UBO 分配与多 Target 独立 UBO
    age0::RenderImage img_a;
    age0::RenderImage img_b;
    age0::RenderImage img_no_depth;
    ASSERT_TRUE(img_a.create(ctx, age0::RenderImageCreateInfo { .width = 64, .height = 64, .format = age0::ImageFormat::RGBA8Unorm, .enable_depth = true }, err));
    ASSERT_TRUE(img_b.create(ctx, age0::RenderImageCreateInfo { .width = 64, .height = 64, .format = age0::ImageFormat::RGBA8Unorm, .enable_depth = true }, err));
    ASSERT_TRUE(img_no_depth.create(ctx, age0::RenderImageCreateInfo { .width = 64, .height = 64, .format = age0::ImageFormat::RGBA8Unorm, .enable_depth = false }, err));

    // RequiredOn 约束校验：无深度附件目标开启 depth_test=RequiredOn 应报错，lighting=RequiredOn 配 Unlit 应报错
    age0::RenderTarget target_no_depth(img_no_depth);
    age0::Error policy_err;
    EXPECT_FALSE(target_no_depth.set_features(age0::RenderTargetFeatures {
        .lighting        = age0::FeaturePolicy::Optional,
        .preferred_light = age0::LightingMode::Pbr,
        .depth_test      = age0::FeaturePolicy::RequiredOn
    }, policy_err));
    EXPECT_TRUE(policy_err.has_error());

    policy_err.clear();
    EXPECT_FALSE(target_no_depth.set_features(age0::RenderTargetFeatures {
        .lighting        = age0::FeaturePolicy::RequiredOn,
        .preferred_light = age0::LightingMode::Unlit,
        .depth_test      = age0::FeaturePolicy::Optional
    }, policy_err));
    EXPECT_TRUE(policy_err.has_error());

    // 2. 构建简单立方体场景
    age0::Model cube;
    ASSERT_TRUE(cube.create_from_mesh(ctx, age0::MeshData::cube(1.6f, "SpecCube"), {}, err));

    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, {}, err));
    (void)cube.instantiate(scene);

    age0::Camera cam(scene, "SpecCam");
    ASSERT_TRUE(cam.valid());
    cam.projector() = age0::Projector::classic(1.0f, 60.0f, 0.1f, 50.0f);
    cam.transform().set_position({ 2.2f, 1.8f, 3.0f }).look_at({ 0.0f, 0.0f, 0.0f });
    scene.update_hierarchy();

    // 3. Target A 使用 lighting=RequiredOff：应解析为 Unlit 且零 per-target Light UBO 分配
    age0::RenderTarget target_a(img_a, age0::RenderTargetFeatures {
        .lighting        = age0::FeaturePolicy::RequiredOff,
        .preferred_light = age0::LightingMode::Pbr,
        .depth_test      = age0::FeaturePolicy::Optional
    }, err);
    ASSERT_TRUE(target_a.bind_camera(cam, true, err));
    EXPECT_EQ(target_a.resolved_lighting_mode(), age0::LightingMode::Unlit);
    EXPECT_FALSE(target_a.has_light_ubo_allocated());

    ASSERT_TRUE(target_a.begin_frame(age0::Color::black(), err));
    target_a.draw(scene);
    ASSERT_TRUE(target_a.end_frame(err));
    EXPECT_FALSE(target_a.has_light_ubo_allocated());
    EXPECT_EQ(ctx.cached_object_pipeline_count(), 1u);

    // 4. 注册按 Spec 懒加载的自定义着色器钩子：注册时绝不预枚举，首次命中某 Spec 才调用一次
    age0::u32 resolver_calls = 0;
    age0::ShaderSpec last_spec {};
    const age0::ShaderId custom_shader = ctx.register_shader(
        "lazy_spec_shader",
        [&](const age0::ShaderSpec& spec, age0::Reporter) -> std::optional<age0::ShaderVariantData> {
            ++resolver_calls;
            last_spec = spec;
            // 返回默认空字节码即复用内置着色器字节码，并允许按 Spec 定制管线状态
            return age0::ShaderVariantData {
                .uses_light_ubo = true,
                .blend_enable   = false,
                .double_sided   = true
            };
        },
        err
    );
    ASSERT_NE(custom_shader, age0::kInvalidShaderId);
    EXPECT_EQ(ctx.find_shader("lazy_spec_shader"), custom_shader);
    EXPECT_EQ(resolver_calls, 0u); // 严禁启动时枚举全排列

    // Target A 切换至 Pbr + custom_shader，触发第 1 次懒加载
    ASSERT_TRUE(target_a.set_features(age0::RenderTargetFeatures {
        .lighting        = age0::FeaturePolicy::RequiredOn,
        .preferred_light = age0::LightingMode::Pbr,
        .depth_test      = age0::FeaturePolicy::RequiredOn
    }, err));
    target_a.set_shader(custom_shader);

    ASSERT_TRUE(target_a.begin_frame(age0::Color::black(), err));
    target_a.draw(scene);
    ASSERT_TRUE(target_a.end_frame(err));
    EXPECT_EQ(resolver_calls, 1u);
    EXPECT_EQ(last_spec.shader_id, custom_shader);
    EXPECT_EQ(last_spec.lighting_mode, age0::LightingMode::Pbr);
    EXPECT_TRUE(target_a.has_light_ubo_allocated());
    const age0::usize pipes_after_a = ctx.cached_object_pipeline_count();

    // Target B 与 Target A 规格完全一致：直接命中 Context PipelineCache（钩子不重复调用、管线数不增加），且拥有各自独立的 Light UBO
    age0::RenderTarget target_b(img_b, age0::RenderTargetFeatures {
        .lighting        = age0::FeaturePolicy::Optional,
        .preferred_light = age0::LightingMode::Pbr,
        .depth_test      = age0::FeaturePolicy::Optional
    }, err);
    ASSERT_TRUE(target_b.bind_camera(cam, true, err));
    target_b.set_shader(custom_shader);

    ASSERT_TRUE(target_b.begin_frame(age0::Color::black(), err));
    target_b.draw(scene);
    ASSERT_TRUE(target_b.end_frame(err));
    EXPECT_EQ(resolver_calls, 1u);
    EXPECT_EQ(ctx.cached_object_pipeline_count(), pipes_after_a);
    EXPECT_TRUE(target_b.has_light_ubo_allocated());

    // Target B 切换为 BlinnPhong 新 Spec：按需触发第 2 次懒加载并缓存新变体
    target_b.set_lighting_mode(age0::LightingMode::BlinnPhong);
    ASSERT_TRUE(target_b.begin_frame(age0::Color::black(), err));
    target_b.draw(scene);
    ASSERT_TRUE(target_b.end_frame(err));
    EXPECT_EQ(resolver_calls, 2u);
    EXPECT_EQ(last_spec.lighting_mode, age0::LightingMode::BlinnPhong);
    EXPECT_EQ(ctx.cached_object_pipeline_count(), pipes_after_a + 1u);
}

TEST(Age0Model, ClusteredForwardPlusManyLightsAndFrustumCulling) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::RenderImage image;
    ASSERT_TRUE(image.create(ctx, age0::RenderImageCreateInfo {
        .width        = 128,
        .height       = 128,
        .format       = age0::ImageFormat::RGBA8Unorm,
        .enable_depth = true
    }, err));

    age0::RenderTarget target(image);
    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, {}, err));

    age0::Camera cam(scene, "ClusterCam");
    cam.projector() = age0::Projector::classic(1.0f, 45.0f, 0.1f, 50.0f);
    cam.transform().set_position({ 0.0f, 0.5f, 4.0f }).look_at({ 0.0f, 0.0f, 0.0f });
    ASSERT_TRUE(target.bind_camera(cam, true, err));

    // 3 个立方体：1 个在视锥中心、1 个在相机背后、1 个在视锥左侧外
    const age0::MeshId cube_mesh = ctx.register_mesh(age0::MeshData::cube(1.4f, "ClusterCube"), err);
    ASSERT_NE(cube_mesh, age0::kInvalidMeshId);

    auto e_vis = scene.create_entity();
    (void)scene.add<age0::Transform>(e_vis)->set_position({ 0.0f, 0.0f, 0.0f });
    { auto r = scene.add<age0::Renderable>(e_vis); r->mesh = cube_mesh; r->visible = true; }

    auto e_behind = scene.create_entity();
    (void)scene.add<age0::Transform>(e_behind)->set_position({ 0.0f, 0.0f, 18.0f });
    { auto r = scene.add<age0::Renderable>(e_behind); r->mesh = cube_mesh; r->visible = true; }

    auto e_outside = scene.create_entity();
    (void)scene.add<age0::Transform>(e_outside)->set_position({ -80.0f, 0.0f, 0.0f });
    { auto r = scene.add<age0::Renderable>(e_outside); r->mesh = cube_mesh; r->visible = true; }

    // 关闭方向光（intensity = 0），仅靠 64 盏局部点光源（突破旧 16 盏上限）经 Compute Cluster 裁剪照亮中心立方体
    auto no_sun = scene.create_entity();
    (void)scene.add<age0::DirectionalLight>(no_sun, age0::DirectionalLight {
        .intensity = 0.0f,
        .ambient   = age0::Color::black()
    });

    for (age0::u32 i = 0; i < 64; ++i) {
        const age0::f32 angle = static_cast<age0::f32>(i) * (6.2831853f / 64.0f);
        auto lp = scene.create_entity();
        (void)scene.add<age0::Transform>(lp)->set_position({
            std::cos(angle) * 2.4f,
            (i % 2 == 0) ? 1.2f : -0.8f,
            std::sin(angle) * 2.4f
        });
        (void)scene.add<age0::PointLight>(lp, age0::PointLight {
            .color     = (i % 3 == 0) ? age0::Color::cyan() : ((i % 3 == 1) ? age0::Color::from_rgba8(255, 160, 48) : age0::Color::white()),
            .intensity = 1.2f,
            .range     = 6.0f
        });
    }
    scene.update_hierarchy();

    // 1. 默认开启视锥剔除：应绘制 1 个、剔除 2 个，且 64 盏 Clustered 光源成功点亮立方体
    ASSERT_TRUE(target.frustum_culling());
    ASSERT_TRUE(target.begin_frame(age0::Color::black(), err));
    target.draw(scene);
    ASSERT_TRUE(target.end_frame(err));
    EXPECT_EQ(target.frame_drawn_count(), 1u);
    EXPECT_EQ(target.frame_culled_count(), 2u);

    std::vector<age0::u8> pixels;
    ASSERT_TRUE(image.readback_rgba8(pixels, err));
    age0::usize lit_pixels = 0;
    for (age0::usize i = 0; i + 3 < pixels.size(); i += 4) {
        if (pixels[i] > 25 || pixels[i + 1] > 25 || pixels[i + 2] > 25) {
            ++lit_pixels;
        }
    }
    EXPECT_GT(lit_pixels, 500u);

    // 2. 关闭视锥剔除：全部 3 个物体均提交绘制
    target.set_frustum_culling(false);
    ASSERT_TRUE(target.begin_frame(age0::Color::black(), err));
    target.draw(scene);
    ASSERT_TRUE(target.end_frame(err));
    EXPECT_EQ(target.frame_drawn_count(), 3u);
    EXPECT_EQ(target.frame_culled_count(), 0u);
}

TEST(Age0Model, SpotLightAndRectAreaLightOffscreenRender) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::RenderImage image;
    ASSERT_TRUE(image.create(ctx, age0::RenderImageCreateInfo {
        .width        = 128,
        .height       = 128,
        .format       = age0::ImageFormat::RGBA8Unorm,
        .enable_depth = true
    }, err));

    age0::RenderTarget target(image);
    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, {}, err));

    age0::Camera cam(scene, "AreaSpotCam");
    cam.projector() = age0::Projector::classic(1.0f, 45.0f, 0.1f, 50.0f);
    cam.transform().set_position({ 0.0f, 0.4f, 3.8f }).look_at({ 0.0f, 0.0f, 0.0f });
    ASSERT_TRUE(target.bind_camera(cam, true, err));

    const age0::MeshId sphere_mesh = ctx.register_mesh(age0::MeshData::sphere(1.0f, 24, 32, "AreaSphere"), err);
    ASSERT_NE(sphere_mesh, age0::kInvalidMeshId);

    auto obj = scene.create_entity();
    (void)scene.add<age0::Transform>(obj)->set_position({ 0.0f, 0.0f, 0.0f });
    { auto r = scene.add<age0::Renderable>(obj); r->mesh = sphere_mesh; r->visible = true; }

    // 禁用方向光，仅靠 1 盏 SpotLight + 1 块 Rect AreaLight 照亮球体
    auto no_sun = scene.create_entity();
    (void)scene.add<age0::DirectionalLight>(no_sun, age0::DirectionalLight {
        .intensity = 0.0f,
        .ambient   = age0::Color::black()
    });

    auto spot = scene.create_entity();
    (void)scene.add<age0::Transform>(spot)->set_position({ -2.2f, 1.8f, 2.2f }).look_at({ 0.0f, 0.0f, 0.0f });
    (void)scene.add<age0::SpotLight>(spot, age0::SpotLight {
        .color          = age0::Color::from_rgba8(255, 190, 90),
        .intensity      = 12.0f,
        .range          = 12.0f,
        .inner_cone_deg = 16.0f,
        .outer_cone_deg = 28.0f
    });

    auto area = scene.create_entity();
    (void)scene.add<age0::Transform>(area)->set_position({ 2.4f, 0.8f, 2.0f }).look_at({ 0.0f, 0.0f, 0.0f });
    (void)scene.add<age0::AreaLight>(area, age0::AreaLight {
        .color     = age0::Color::cyan(),
        .intensity = 8.0f,
        .width     = 2.6f,
        .height    = 1.4f,
        .range     = 12.0f,
        .two_sided = false
    });
    scene.update_hierarchy();

    for (age0::LightingMode mode : { age0::LightingMode::BlinnPhong, age0::LightingMode::Pbr }) {
        target.set_lighting_mode(mode);
        ASSERT_TRUE(target.begin_frame(age0::Color::black(), err));
        target.draw(scene);
        ASSERT_TRUE(target.end_frame(err));

        std::vector<age0::u8> pixels;
        ASSERT_TRUE(image.readback_rgba8(pixels, err));
        age0::usize lit_pixels = 0;
        for (age0::usize i = 0; i + 3 < pixels.size(); i += 4) {
            if (pixels[i] > 25 || pixels[i + 1] > 25 || pixels[i + 2] > 25) {
                ++lit_pixels;
            }
        }
        EXPECT_GT(lit_pixels, 500u) << "Spot+Area in mode " << age0::lighting_mode_name(mode) << " produced too few lit pixels";
    }
}

TEST(Age0Model, PerEntityMaterialsAndEmissive) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::RenderImage image;
    ASSERT_TRUE(image.create(ctx, age0::RenderImageCreateInfo {
        .width        = 128,
        .height       = 64,
        .format       = age0::ImageFormat::RGBA8Unorm,
        .enable_depth = true
    }, err));

    age0::RenderTarget target(image);
    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, {}, err));

    age0::Camera cam(scene, "MatCam");
    cam.projector() = age0::Projector::classic(2.0f, 45.0f, 0.1f, 50.0f);
    cam.transform().set_position({ 0.0f, 0.0f, 5.0f }).look_at({ 0.0f, 0.0f, 0.0f });
    ASSERT_TRUE(target.bind_camera(cam, true, err));

    const age0::MeshId cube_mesh = ctx.register_mesh(age0::MeshData::cube(1.4f, "MatCube"), err);
    ASSERT_NE(cube_mesh, age0::kInvalidMeshId);

    // 左侧纯红漫反射立方体，右侧自发光纯蓝立方体
    auto left_e = scene.create_entity();
    (void)scene.add<age0::Transform>(left_e)->set_position({ -1.3f, 0.0f, 0.0f });
    { auto r = scene.add<age0::Renderable>(left_e); r->mesh = cube_mesh; r->visible = true; }
    {
        age0::MaterialParams mp {};
        mp.base_color = age0::Color::from_rgba8(240, 30, 30);
        mp.roughness  = 0.6f;
        (void)scene.add<age0::MaterialParams>(left_e, mp);
    }

    auto right_e = scene.create_entity();
    (void)scene.add<age0::Transform>(right_e)->set_position({ 1.3f, 0.0f, 0.0f });
    { auto r = scene.add<age0::Renderable>(right_e); r->mesh = cube_mesh; r->visible = true; }
    {
        age0::MaterialParams mp {};
        mp.base_color        = age0::Color::from_rgba8(0, 20, 255);
        mp.emissive          = age0::Color::from_rgba8(0, 40, 255);
        mp.emissive_strength = 2.0f;
        mp.roughness         = 0.8f;
        (void)scene.add<age0::MaterialParams>(right_e, mp);
    }

    auto sun = scene.create_entity();
    (void)scene.add<age0::DirectionalLight>(sun, age0::DirectionalLight {
        .direction   = { 0.0f, 0.3f, 1.0f },
        .intensity   = 2.2f,
        .cast_shadow = false
    });
    scene.update_hierarchy();

    ASSERT_TRUE(target.begin_frame(age0::Color::black(), err));
    target.draw(scene);
    ASSERT_TRUE(target.end_frame(err));

    std::vector<age0::u8> pixels;
    ASSERT_TRUE(image.readback_rgba8(pixels, err));
    age0::u64 left_r = 0, left_b = 0, right_r = 0, right_b = 0;
    for (age0::u32 y = 0; y < 64; ++y) {
        for (age0::u32 x = 0; x < 128; ++x) {
            const age0::usize idx = (static_cast<age0::usize>(y) * 128 + x) * 4;
            if (x < 64) {
                left_r += pixels[idx + 0];
                left_b += pixels[idx + 2];
            } else {
                right_r += pixels[idx + 0];
                right_b += pixels[idx + 2];
            }
        }
    }
    EXPECT_GT(left_r, left_b * 2u);
    EXPECT_GT(right_b, right_r * 2u);
}

TEST(Age0Model, CachedTimeSlicedShadowAtlas) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::RenderImage image;
    ASSERT_TRUE(image.create(ctx, age0::RenderImageCreateInfo {
        .width        = 128,
        .height       = 128,
        .format       = age0::ImageFormat::RGBA8Unorm,
        .enable_depth = true
    }, err));

    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, {}, err));

    age0::Camera cam(scene, "ShadowCam");
    cam.projector() = age0::Projector::classic(1.0f, 45.0f, 0.1f, 50.0f);
    cam.transform().set_position({ 0.0f, 4.2f, 5.2f }).look_at({ 0.0f, 0.0f, 0.0f });

    const age0::MeshId floor_mesh = ctx.register_mesh(age0::MeshData::plane(10.0f, 10.0f, "ShadowFloor"), err);
    const age0::MeshId box_mesh   = ctx.register_mesh(age0::MeshData::cube(1.8f, "ShadowOccluder"), err);
    ASSERT_NE(floor_mesh, age0::kInvalidMeshId);
    ASSERT_NE(box_mesh, age0::kInvalidMeshId);

    auto floor_e = scene.create_entity();
    (void)scene.add<age0::Transform>(floor_e)->set_position({ 0.0f, 0.0f, 0.0f });
    { auto r = scene.add<age0::Renderable>(floor_e); r->mesh = floor_mesh; r->visible = true; r->cast_shadow = false; r->receive_shadow = true; }
    {
        age0::MaterialParams mp {};
        mp.base_color = age0::Color::white();
        mp.roughness  = 0.8f;
        (void)scene.add<age0::MaterialParams>(floor_e, mp);
    }

    auto occluder = scene.create_entity();
    (void)scene.add<age0::Transform>(occluder)->set_position({ 0.0f, 2.2f, 0.0f });
    { auto r = scene.add<age0::Renderable>(occluder); r->mesh = box_mesh; r->visible = true; r->cast_shadow = true; r->receive_shadow = false; }

    // 静态阴影方向光（shadow_update_interval = 0 => 首帧渲染后永久缓存，次帧 0 次重绘！）
    auto sun = scene.create_entity();
    (void)scene.add<age0::DirectionalLight>(sun, age0::DirectionalLight {
        .direction              = { 0.0f, 1.0f, 0.05f },
        .color                  = age0::Color::white(),
        .intensity              = 3.0f,
        .ambient                = age0::Color::from_rgba8(10, 10, 10),
        .cast_shadow            = true,
        .shadow_update_interval = 0,
        .shadow_bias            = 0.002f,
        .shadow_ortho_extent    = 6.0f
    });
    scene.update_hierarchy();

    // 1. shadows=RequiredOff：零 Shadow Atlas 分配，地板中心全亮
    age0::RenderTarget target(image, age0::RenderTargetFeatures {
        .lighting        = age0::FeaturePolicy::Optional,
        .preferred_light = age0::LightingMode::Pbr,
        .depth_test      = age0::FeaturePolicy::Optional,
        .shadows         = age0::FeaturePolicy::RequiredOff
    }, err);
    ASSERT_TRUE(target.bind_camera(cam, true, err));
    EXPECT_FALSE(target.shadows_enabled());
    EXPECT_FALSE(target.has_shadow_atlas_allocated());

    ASSERT_TRUE(target.begin_frame(age0::Color::black(), err));
    target.draw(scene);
    ASSERT_TRUE(target.end_frame(err));
    EXPECT_FALSE(target.has_shadow_atlas_allocated());

    std::vector<age0::u8> unshadowed_px;
    ASSERT_TRUE(image.readback_rgba8(unshadowed_px, err));

    // 2. 开启 shadows=Optional：首帧分配并渲染 1 个 Shadow Tile，地板中心被遮挡变暗
    ASSERT_TRUE(target.set_features(age0::RenderTargetFeatures {
        .lighting                = age0::FeaturePolicy::Optional,
        .preferred_light         = age0::LightingMode::Pbr,
        .depth_test              = age0::FeaturePolicy::Optional,
        .shadows                 = age0::FeaturePolicy::Optional,
        .shadow_budget_per_frame = 1
    }, err));

    ASSERT_TRUE(target.begin_frame(age0::Color::black(), err));
    target.draw(scene);
    ASSERT_TRUE(target.end_frame(err));
    EXPECT_TRUE(target.has_shadow_atlas_allocated());
    EXPECT_EQ(target.frame_shadow_tiles_active(), 1u);
    EXPECT_EQ(target.frame_shadow_tiles_rendered(), 1u);

    std::vector<age0::u8> shadowed_px;
    ASSERT_TRUE(image.readback_rgba8(shadowed_px, err));

    // 对比全图亮度总和：开启阴影后地板投影区域应显著变暗
    age0::u64 sum_unshadowed = 0;
    age0::u64 sum_shadowed   = 0;
    for (age0::usize i = 0; i + 3 < unshadowed_px.size(); i += 4) {
        sum_unshadowed += unshadowed_px[i] + unshadowed_px[i + 1] + unshadowed_px[i + 2];
        sum_shadowed   += shadowed_px[i] + shadowed_px[i + 1] + shadowed_px[i + 2];
    }
    EXPECT_LT(sum_shadowed, sum_unshadowed);

    // 3. 静态阴影缓存命中：第二帧应 0 次 Shadow Tile 重绘，且仍保持 1 个活跃阴影块
    ASSERT_TRUE(target.begin_frame(age0::Color::black(), err));
    target.draw(scene);
    ASSERT_TRUE(target.end_frame(err));
    EXPECT_EQ(target.frame_shadow_tiles_active(), 1u);
    EXPECT_EQ(target.frame_shadow_tiles_rendered(), 0u);
}

TEST(Age0Model, PointShadowAtlasFacesAndCache) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));
    age0::RenderImage image;
    ASSERT_TRUE(image.create(ctx, age0::RenderImageCreateInfo {
        .width = 96, .height = 96, .format = age0::ImageFormat::RGBA8Unorm, .enable_depth = true
    }, err));
    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, {}, err));
    age0::Camera cam(scene, "PointShadowCam");
    cam.projector() = age0::Projector::classic(1.0f, 45.0f, 0.1f, 50.0f);
    age0::RenderTarget target(image, age0::RenderTargetFeatures {
        .lighting = age0::FeaturePolicy::Optional, .preferred_light = age0::LightingMode::Pbr,
        .depth_test = age0::FeaturePolicy::RequiredOn, .shadows = age0::FeaturePolicy::RequiredOn,
        .shadow_budget_per_frame = 1
    }, err);
    ASSERT_TRUE(target.bind_camera(cam, true, err));
    const auto cube = ctx.register_mesh(age0::MeshData::cube(1.0f, "PointProbe"), err);
    ASSERT_NE(cube, age0::kInvalidMeshId);
    const auto receiver = scene.create_entity();
    (void)scene.add<age0::Transform>(receiver);
    auto r = scene.add<age0::Renderable>(receiver);
    r->mesh = cube;
    r->cast_shadow = false;
    r->receive_shadow = true;
    const auto blocker = scene.create_entity();
    (void)scene.add<age0::Transform>(blocker)->set_scale(age0::vec3(0.36f));
    auto b = scene.add<age0::Renderable>(blocker);
    b->mesh = cube;
    b->cast_shadow = true;
    const auto lamp = scene.create_entity();
    (void)scene.add<age0::Transform>(lamp);
    (void)scene.add<age0::PointLight>(lamp, age0::PointLight {
        .intensity = 26.0f, .range = 8.0f, .cast_shadow = true, .shadow_update_interval = 1
    });
    auto render = [&] {
        if (!target.begin_frame(age0::Color::black(), err)) return false;
        target.draw(scene);
        return target.end_frame(err);
    };
    std::vector<age0::u8> lit, shaded;
    // 镜头从侧面看向接收面的中心；遮挡方块在光源和该点中间，不挡住镜头。
    // 非轴对称偏移可检查投影翻转；最后一项跨 +X/+Z 接缝。
    using age0::vec3;
    const vec3 offsets[] = {
        {3,0.7f,0.9f}, {-3,0.7f,0.9f}, {0.7f,3,0.9f}, {0.7f,-3,0.9f},
        {0.7f,0.9f,3}, {0.7f,0.9f,-3}, {-3,0.7f,-3}
    };
    for (int i = 0; i < 7; ++i) {
        SCOPED_TRACE(i);
        vec3 normal(0.0f), side(0.0f);
        const int axis = (i / 2) % 3;
        normal[axis] = offsets[i][axis] > 0 ? 1.0f : -1.0f;
        side[(axis + 1) % 3] = -1.0f;
        const vec3 center = normal * 0.5f;
        cam.transform().set_position(center + normal * 2.0f + side * 1.5f).look_at(center);
        scene.get_raw<age0::Transform>(lamp)->set_position(center + offsets[i]);
        scene.get_raw<age0::Transform>(blocker)->set_position(center + offsets[i] * 0.5f);
        scene.update_hierarchy();
        scene.get_raw<age0::PointLight>(lamp)->cast_shadow = false;
        ASSERT_TRUE(render());
        ASSERT_TRUE(image.readback_rgba8(lit, err));
        scene.get_raw<age0::PointLight>(lamp)->cast_shadow = true;
        ASSERT_TRUE(render());
        EXPECT_EQ(target.frame_shadow_tiles_rendered(), 1u);
        EXPECT_EQ(target.frame_shadow_tiles_active(), 1u);
        ASSERT_TRUE(image.readback_rgba8(shaded, err));
        for (int y = 47; y <= 48; ++y) {
            for (int x = 47; x <= 48; ++x) {
                const int px = (y * 96 + x) * 4;
                EXPECT_GT(lit[px], shaded[px] + 20);
            }
        }
    }
    scene.get_raw<age0::PointLight>(lamp)->shadow_update_interval = 0;
    ASSERT_TRUE(render());
    EXPECT_EQ(target.frame_shadow_tiles_rendered(), 0u);
    ASSERT_TRUE(image.readback_rgba8(lit, err));
    EXPECT_EQ(lit, shaded);
    for (int interval : {0, 1}) {
        scene.get_raw<age0::PointLight>(lamp)->shadow_update_interval = interval;
        auto bench = alib0::bench(interval ? "Point shadow redraw frame" : "Point shadow cached frame",
            5, 3, [&] { EXPECT_TRUE(render()); }, 5);
        std::puts(std::format("{}", bench).c_str());
    }
}

TEST(Age0Model, GltfFailureRollbackAndObjConflictPolicy) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create({.headless = true}, err));

    // Broken glTF with valid material "wood" followed by invalid primitive must roll back "wood".
    auto bad = alib0::load_entry_from_memory_view(
        R"({"asset":{"version":"2.0"},"materials":[{"name":"wood"}],"meshes":[{"primitives":[{}]}]})",
        "broken.gltf");
    age0::Model model;
    EXPECT_FALSE(model.load(ctx, bad, err));
    EXPECT_EQ(ctx.find_material("wood"), age0::kInvalidMaterialId);
    err.clear();
    EXPECT_FALSE(model.load(ctx, bad, err));
    EXPECT_EQ(ctx.find_material("wood#2"), age0::kInvalidMaterialId);

    // OBJ must forward NameConflictPolicy::AutoRename (default) and ReuseExisting.
    auto obj = alib0::load_entry_from_memory_view("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", "simple.obj");
    age0::Model a, b, c;
    err.clear();
    EXPECT_TRUE(a.load(ctx, obj, err));
    EXPECT_TRUE(b.load(ctx, obj, err));
    EXPECT_TRUE(c.load(ctx, obj, err, age0::NameConflictPolicy::ReuseExisting));
    EXPECT_NE(a.meshes().front(), b.meshes().front());
    EXPECT_EQ(a.meshes().front(), c.meshes().front());
}

TEST(Age0SceneRenderer, DrawReporterAndLayerMask) {
    alib0::Error err;
    age0::Context ctx;
    age0::RenderImage image;
    age0::Scene scene;
    age0::RenderTarget target;
    ASSERT_TRUE(ctx.create({.headless = true}, err));
    ASSERT_TRUE(image.create(ctx, {.width = 32, .height = 32}, err));
    ASSERT_TRUE(scene.create(ctx, {}, err));
    ASSERT_TRUE(target.bind(image, err));
    const auto mesh = ctx.register_mesh(age0::MeshData::cube(.5f, "probe_mask"), err);
    ASSERT_NE(mesh, age0::kInvalidMeshId);

    auto e1 = scene.create_entity();
    (void)scene.add<age0::Transform>(e1);
    auto r1 = scene.add<age0::Renderable>(e1);
    r1->mesh = mesh;
    r1->layer_mask = 1u << 0;

    auto e2 = scene.create_entity();
    (void)scene.add<age0::Transform>(e2);
    auto r2 = scene.add<age0::Renderable>(e2);
    r2->mesh = mesh;
    r2->layer_mask = 1u << 1;
    scene.update(0.f);

    target.set_frustum_culling(false);
    target.set_lighting_mode(age0::LightingMode::Unlit);
    target.set_layer_mask(1u << 1);
    ASSERT_TRUE(target.begin_frame(age0::Color::black(), err));
    target.draw(scene, err);
    ASSERT_TRUE(target.end_frame(err));
    EXPECT_EQ(target.frame_drawn_count(), 1u);
    EXPECT_TRUE(err.empty());

    // Failing shader resolver must propagate diagnostics through target.draw(scene, err).
    auto shader = ctx.register_shader(
        "empty_probe",
        [](const age0::ShaderSpec&, age0::Reporter) -> std::optional<age0::ShaderVariantData> { return std::nullopt; },
        err);
    target.set_shader(shader);
    err.clear();
    ASSERT_TRUE(target.begin_frame(age0::Color::black(), err));
    target.draw(scene, err);
    ASSERT_TRUE(target.end_frame(err));
    EXPECT_EQ(target.frame_drawn_count(), 0u);
    EXPECT_FALSE(err.empty());
}

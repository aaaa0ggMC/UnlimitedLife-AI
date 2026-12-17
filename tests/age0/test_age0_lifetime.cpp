#include <age0/age0.h>
#include <gtest/gtest.h>

#include <cmath>
#include <optional>
#include <vector>

namespace {

    bool mat4_is_finite(const age0::mat4& m) noexcept {
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) {
                if (!std::isfinite(m[c][r])) return false;
            }
        }
        return true;
    }

} // namespace

// ==================== P0-09: Hierarchy cached pointer safety ====================

TEST(Age0Lifetime, DestroyParentViaSceneAndEcsDetachesChildren) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, {}, err));

    // 1. 通过 Scene::destroy_entity 销毁父节点
    auto p1 = scene.create_entity();
    auto c1 = scene.create_entity();
    auto p1_tf = scene.add<age0::Transform>(p1);
    auto c1_tf = scene.add<age0::Transform>(c1);
    p1_tf->set_position({ 10.0f, 0.0f, 0.0f });
    c1_tf->set_position({ 1.0f, 2.0f, 3.0f });
    ASSERT_TRUE(scene.set_parent(c1, p1, err));
    scene.update_hierarchy();
    EXPECT_FLOAT_EQ(c1_tf->world()[3][0], 11.0f);

    ASSERT_TRUE(scene.destroy_entity(p1, err));
    EXPECT_FALSE(scene.has<age0::Parent>(c1));
    scene.update_hierarchy();
    EXPECT_FLOAT_EQ(c1_tf->world()[3][0], 1.0f);
    EXPECT_FLOAT_EQ(c1_tf->world()[3][1], 2.0f);
    EXPECT_FLOAT_EQ(c1_tf->world()[3][2], 3.0f);

    // 2. 绕过 Scene 直接通过 ecs().destroy_entity 销毁父节点（含槽位复用 version+1）
    auto root = scene.create_entity();
    auto mid  = scene.create_entity();
    auto leaf = scene.create_entity();
    scene.add<age0::Transform>(root)->set_position({ 100.0f, 0.0f, 0.0f });
    auto mid_tf  = scene.add<age0::Transform>(mid);
    auto leaf_tf = scene.add<age0::Transform>(leaf);
    mid_tf->set_position({ 2.0f, 0.0f, 0.0f });
    leaf_tf->set_position({ 0.0f, 3.0f, 0.0f });
    ASSERT_TRUE(scene.set_parent(mid, root, err));
    ASSERT_TRUE(scene.set_parent(leaf, mid, err));
    scene.update_hierarchy();
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][0], 102.0f);

    const auto old_root_id = root.id;
    const auto old_root_ver = root.version;
    ASSERT_TRUE(scene.ecs().destroy_entity(root, err));

    // 复用被销毁的 root 槽位并赋予极大的平移，验证 mid 不会错误挂接到新实体
    auto impostor = scene.create_entity();
    ASSERT_EQ(impostor.id, old_root_id);
    ASSERT_GT(impostor.version, old_root_ver);
    scene.add<age0::Transform>(impostor)->set_position({ 9999.0f, 0.0f, 0.0f });

    scene.update_hierarchy();
    EXPECT_FALSE(scene.has<age0::Parent>(mid));
    EXPECT_FLOAT_EQ(mid_tf->world()[3][0], 2.0f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][0], 2.0f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][1], 3.0f);
    const auto* leaf_par = scene.get_raw<age0::Parent>(leaf);
    ASSERT_NE(leaf_par, nullptr);
    EXPECT_EQ(leaf_par->entity, mid);
    EXPECT_EQ(leaf_par->parent_link, nullptr);
}

TEST(Age0Lifetime, RemoveParentTransformOrParentComponentDirectly) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, {}, err));

    auto root = scene.create_entity();
    auto mid  = scene.create_entity();
    auto leaf = scene.create_entity();
    scene.add<age0::Transform>(root)->set_position({ 50.0f, 0.0f, 0.0f });
    auto mid_tf  = scene.add<age0::Transform>(mid);
    auto leaf_tf = scene.add<age0::Transform>(leaf);
    mid_tf->set_position({ 5.0f, 0.0f, 0.0f });
    leaf_tf->set_position({ 0.0f, 7.0f, 0.0f });

    ASSERT_TRUE(scene.set_parent(mid, root, err));
    ASSERT_TRUE(scene.set_parent(leaf, mid, err));
    scene.update_hierarchy();
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][0], 55.0f);

    // 直接通过 ecs() 移除 mid 的 Parent：mid 变根，leaf 仍挂在 mid 下
    ASSERT_TRUE(scene.ecs().remove_component<age0::Parent>(mid, err));
    mid_tf->dm_mark();
    scene.update_hierarchy();
    EXPECT_FLOAT_EQ(mid_tf->world()[3][0], 5.0f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][0], 5.0f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][1], 7.0f);
    const auto* leaf_par = scene.get_raw<age0::Parent>(leaf);
    ASSERT_NE(leaf_par, nullptr);
    EXPECT_EQ(leaf_par->parent_link, nullptr);

    // 直接移除 mid 的 Transform：leaf 应安全脱离
    ASSERT_TRUE(scene.ecs().remove_component<age0::Transform>(mid, err));
    scene.update_hierarchy();
    EXPECT_FALSE(scene.has<age0::Parent>(leaf));
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][0], 0.0f);
    EXPECT_FLOAT_EQ(leaf_tf->world()[3][1], 7.0f);

    // 销毁子节点后，父节点 Children 列表应自动清理
    auto p = scene.create_entity();
    auto c = scene.create_entity();
    ASSERT_TRUE(scene.set_parent(c, p, err));
    ASSERT_TRUE(scene.ecs().destroy_entity(c, err));
    scene.update_hierarchy();
    const auto* kids = scene.get_raw<age0::Children>(p);
    ASSERT_NE(kids, nullptr);
    EXPECT_TRUE(kids->entities.empty());
}

// ==================== P0-10: Scene lifetime sentinel & Camera safety ====================

TEST(Age0Lifetime, CameraTracksSceneMoveAndInvalidatesOnDestroy) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    std::optional<age0::Camera> cam;
    std::weak_ptr<age0::internal::SceneLifetime> token;
    {
        age0::Scene s1;
        ASSERT_TRUE(s1.create(ctx, { .name = "S1" }, err));
        const age0::u64 orig_id = s1.scene_id();
        EXPECT_NE(orig_id, 0u);
        token = s1.lifetime_token();
        EXPECT_FALSE(token.expired());

        cam.emplace(s1, "HeroCam");
        ASSERT_TRUE(cam->valid());
        EXPECT_EQ(cam->scene(), &s1);
        cam->transform().set_position({ 0.0f, 0.0f, 8.0f });
        const age0::mat4 v_before = cam->view_matrix();
        EXPECT_NEAR(v_before[3][2], -8.0f, 1e-4f);

        // 移动构造后 Camera 自动指向新 Scene 地址
        age0::Scene s2(std::move(s1));
        EXPECT_FALSE(s1.valid());
        EXPECT_TRUE(s2.valid());
        EXPECT_EQ(s2.scene_id(), orig_id);
        EXPECT_TRUE(cam->valid());
        EXPECT_EQ(cam->scene(), &s2);
        EXPECT_NEAR(cam->view_matrix()[3][2], -8.0f, 1e-4f);

        // 移动赋值：被覆盖的旧 Scene 的 Camera 应失效
        age0::Scene s3;
        ASSERT_TRUE(s3.create(ctx, { .name = "S3" }, err));
        age0::Camera old_cam(s3, "OldCam");
        ASSERT_TRUE(old_cam.valid());

        s3 = std::move(s2);
        EXPECT_FALSE(old_cam.valid());
        EXPECT_EQ(old_cam.scene(), nullptr);
        EXPECT_EQ(old_cam.view_matrix(), age0::mat4(1.0f));
        EXPECT_EQ(old_cam.vp_matrix(), age0::mat4(1.0f));

        EXPECT_TRUE(cam->valid());
        EXPECT_EQ(cam->scene(), &s3);

        // 移除必需组件后 Camera::valid() 返回 false，且访问矩阵安全返回单位阵
        ASSERT_TRUE(s3.remove<age0::Viewer>(cam->entity()));
        EXPECT_FALSE(cam->valid());
        EXPECT_EQ(cam->view_matrix(), age0::mat4(1.0f));
        EXPECT_EQ(cam->vp_matrix(), age0::mat4(1.0f));
    }

    // s3 离开作用域析构后 sentinel 过期，Camera 安全失效
    EXPECT_TRUE(token.expired());
    EXPECT_FALSE(cam->valid());
    EXPECT_EQ(cam->scene(), nullptr);
    cam->set_viewport(1280.0f, 720.0f);
    EXPECT_EQ(cam->view_matrix(), age0::mat4(1.0f));
    EXPECT_EQ(cam->projection_matrix(), age0::mat4(1.0f));
    EXPECT_EQ(cam->vp_matrix(), age0::mat4(1.0f));
}

// ==================== P1-08: Parented Camera uses world Transform ====================

TEST(Age0Lifetime, ParentedCameraUsesWorldTransformAndPreservesDirty) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, {}, err));

    auto rig = scene.create_entity();
    auto rig_tf = scene.add<age0::Transform>(rig);
    rig_tf->set_position({ 10.0f, 0.0f, 20.0f });

    age0::Camera cam(scene, "RigCam");
    cam.transform().set_position({ 0.0f, 2.0f, 5.0f });
    ASSERT_TRUE(scene.set_parent(cam.entity(), rig, err));

    // 在 update_hierarchy 之前查询 view_matrix 不应吞掉 dirty 标志
    (void)cam.view_matrix();
    EXPECT_TRUE(cam.transform().dm_check());

    scene.update_hierarchy();
    EXPECT_FALSE(cam.transform().dm_check());

    // 世界位置应为 (10, 2, 25)，view_matrix 平移应为 (-10, -2, -25)
    const age0::mat4 v1 = cam.view_matrix();
    EXPECT_NEAR(v1[3][0], -10.0f, 1e-4f);
    EXPECT_NEAR(v1[3][1], -2.0f, 1e-4f);
    EXPECT_NEAR(v1[3][2], -25.0f, 1e-4f);
    const age0::mat4 vp1 = cam.vp_matrix();

    // 仅移动父节点 rig，相机本地 Transform 未变，update_hierarchy 后 view/vp 必须刷新
    rig_tf->translate({ -4.0f, 3.0f, 0.0f });
    scene.update_hierarchy();
    const age0::mat4 v2 = cam.view_matrix();
    EXPECT_NEAR(v2[3][0], -6.0f, 1e-4f);
    EXPECT_NEAR(v2[3][1], -5.0f, 1e-4f);
    EXPECT_NEAR(v2[3][2], -25.0f, 1e-4f);
    EXPECT_NE(cam.vp_matrix(), vp1);

    // 直接调用 build_model_matrix() 清掉 dirty 后，下一次 update_hierarchy() 仍能刷新 world_matrix
    rig_tf->set_position({ 1.0f, 2.0f, 3.0f });
    (void)rig_tf->build_model_matrix();
    EXPECT_FALSE(rig_tf->dm_check());
    scene.update_hierarchy();
    EXPECT_FLOAT_EQ(rig_tf->world()[3][0], 1.0f);
    EXPECT_FLOAT_EQ(rig_tf->world()[3][1], 2.0f);
    EXPECT_FLOAT_EQ(rig_tf->world()[3][2], 3.0f);

    // 零缩放奇异矩阵不应产生 NaN
    age0::Viewer singular_viewer;
    age0::Transform singular_tf;
    singular_tf.set_scale({ 0.0f, 0.0f, 0.0f });
    EXPECT_TRUE(mat4_is_finite(singular_viewer.build_view_matrix(singular_tf)));
}

// ==================== P1-09: Deep hierarchy & cycle detection (>512) ====================

TEST(Age0Lifetime, DeepHierarchyNoTruncationAndFullCycleDetection) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, { .entity_reserve = 1200 }, err));

    constexpr age0::usize kDepth = 700; // 大于旧 512 上限
    std::vector<age0::Scene::Entity> nodes;
    nodes.reserve(kDepth);
    for (age0::usize i = 0; i < kDepth; ++i) {
        auto e = scene.create_entity();
        scene.add<age0::Transform>(e)->set_position({ 1.0f, 0.0f, 0.0f });
        nodes.push_back(e);
        if (i > 0) {
            ASSERT_TRUE(scene.set_parent(nodes[i], nodes[i - 1], err));
        }
    }

    // 跨越 >512 层的环路必须被拒绝并报错
    alib0::Error cycle_err;
    EXPECT_FALSE(scene.set_parent(nodes.front(), nodes.back(), cycle_err));
    EXPECT_TRUE(cycle_err.has_error());

    // 全链 700 层级联更新无静默截断
    scene.update_hierarchy();
    const auto* leaf_tf = scene.get_raw<age0::Transform>(nodes.back());
    ASSERT_NE(leaf_tf, nullptr);
    EXPECT_NEAR(leaf_tf->world()[3][0], static_cast<float>(kDepth), 1e-2f);

    // 直接通过 ecs() 注入非法环路，update_hierarchy 必须安全破环且不死循环
    auto a = scene.create_entity();
    auto b = scene.create_entity();
    scene.add<age0::Transform>(a)->set_position({ 2.0f, 0.0f, 0.0f });
    scene.add<age0::Transform>(b)->set_position({ 3.0f, 0.0f, 0.0f });
    scene.ecs().add_component<age0::Parent>(a, age0::Parent { .entity = b });
    scene.ecs().add_component<age0::Parent>(b, age0::Parent { .entity = a });

    scene.update_hierarchy();
    // 至少有一条环边被安全断开
    EXPECT_FALSE(scene.has<age0::Parent>(a) && scene.has<age0::Parent>(b));
}

// ==================== P1-03: Shadow owner_key uniqueness ====================

TEST(Age0Lifetime, ShadowOwnerKeyDistinguishesSceneVersionAndLightType) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::Scene s1;
    age0::Scene s2;
    ASSERT_TRUE(s1.create(ctx, {}, err));
    ASSERT_TRUE(s2.create(ctx, {}, err));
    EXPECT_NE(s1.scene_id(), s2.scene_id());

    auto e1 = s1.create_entity();
    auto e2 = s2.create_entity();
    ASSERT_EQ(e1.id, e2.id);
    ASSERT_EQ(e1.version, e2.version);

    const age0::u64 k_s1_dir  = age0::internal::compute_shadow_owner_key(s1.scene_id(), e1, 1u);
    const age0::u64 k_s1_spot = age0::internal::compute_shadow_owner_key(s1.scene_id(), e1, 2u);
    const age0::u64 k_s1_area = age0::internal::compute_shadow_owner_key(s1.scene_id(), e1, 3u);
    const age0::u64 k_s2_dir  = age0::internal::compute_shadow_owner_key(s2.scene_id(), e2, 1u);

    EXPECT_NE(k_s1_dir, 0u);
    EXPECT_NE(k_s1_dir, k_s1_spot);
    EXPECT_NE(k_s1_dir, k_s1_area);
    EXPECT_NE(k_s1_spot, k_s1_area);
    EXPECT_NE(k_s1_dir, k_s2_dir);

    // 销毁并复用同一 EntityId（version 递增）
    ASSERT_TRUE(s1.destroy_entity(e1, err));
    auto e1_reused = s1.create_entity();
    ASSERT_EQ(e1_reused.id, e1.id);
    ASSERT_GT(e1_reused.version, e1.version);
    EXPECT_NE(age0::internal::compute_shadow_owner_key(s1.scene_id(), e1_reused, 1u), k_s1_dir);

    // 独立验证场景身份变化和实体代际失效。
    const age0::u64 id_before_clear = s2.scene_id();
    s2.clear_entities();
    EXPECT_NE(s2.scene_id(), id_before_clear);
    auto e2_after_clear = s2.create_entity();
    EXPECT_EQ(e2_after_clear.id, e2.id);
    EXPECT_GT(e2_after_clear.version, e2.version);
    EXPECT_FALSE(s2.is_valid(e2));
    EXPECT_TRUE(s2.is_valid(e2_after_clear));
    EXPECT_NE(age0::internal::compute_shadow_owner_key(s2.scene_id(), e2, 1u), k_s2_dir);
    EXPECT_NE(age0::internal::compute_shadow_owner_key(s2.scene_id(), e2_after_clear, 1u), k_s2_dir);
}

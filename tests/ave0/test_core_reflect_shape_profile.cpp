#include <gtest/gtest.h>

#include <ave0/context.h>
#include <ave0/core/vk_bindings.h>
#include <ave0/core/vk_info.h>
#include <ave0/error.h>
#include <ave0/reflect/debug_table.h>
#include <ave0/profile/fps_detective.h>
#include <ave0/profile/pipeline.h>
#include <ave0/profile/renderer.h>
#include <ave0/profile/report.h>
#include <ave0/reflect.h>
#include <ave0/render/pass.h>
#include <ave0/render/swapchain.h>
#include <ave0/shape.h>
#include <ave0/window.h>

#include <alib0/data/json.h>
#include <alib0/perf.h>

#include <cmath>
#include <cstring>
#include <format>
#include <iostream>
#include <string>

namespace {

    struct alignas(16) ValidStd140UBO {
        ave0::mat4 model;
        ave0::vec4 color;
        ave0::vec4 params;
    };

    struct BadStd140UBO {
        ave0::f32 a;
        ave0::vec3 b; // std140 requires vec3 at offset 16, C++ puts it at offset 4!
    };

    struct TestVertex {
        ave0::vec3 position;
        ave0::vec3 normal;
        ave0::vec2 uv;
    };

    struct TestInstanceData {
        ave0::mat4 transform;
        ave0::vec4 tint;
    };

    struct TestPushConstants {
        ave0::mat4 mvp;
        ave0::vec4 color;
        ave0::u32  flags;
    };

} // namespace

TEST(Ave0Core, ContextAndStringPool) {
    ave0::Context ctx;
    const auto a = ctx.intern("VK_KHR_swapchain");
    const auto b = ctx.intern("VK_KHR_swapchain");
    const auto c = ctx.intern("VK_EXT_debug_utils");
    EXPECT_EQ(a, b);
    EXPECT_EQ(a.data(), b.data()); // interned pointer identity
    EXPECT_NE(a, c);
}

TEST(Ave0Core, VersionFormatting) {
    const auto v = ave0::ave0_vk_1_3;
    EXPECT_EQ(v.major, 1u);
    EXPECT_EQ(v.minor, 3u);
    EXPECT_EQ(v.patch, 0u);
    EXPECT_EQ(std::format("{}", v), "1.3.0");
}

TEST(Ave0Reflect, Std140LayoutVerification) {
    const auto ok_report = ave0::verify_shader_layout<ValidStd140UBO, ave0::BufferLayoutStandard::Std140>();
    EXPECT_TRUE(ok_report.ok);
    EXPECT_EQ(ok_report.fields.size(), 3u);

    const auto bad_report = ave0::verify_shader_layout<BadStd140UBO, ave0::BufferLayoutStandard::Std140>();
    EXPECT_FALSE(bad_report.ok);
    const auto tbl = ave0::to_table(bad_report);
    EXPECT_FALSE(tbl.str().empty());
}

TEST(Ave0Reflect, VertexLayoutAndComposite) {
    constexpr auto vb = ave0::VertexLayoutBuilder<TestVertex>()
        .with_binding(0)
        .with_start_location(0);

    const auto vstate = vb.build();
    ASSERT_EQ(vstate.bindings.size(), 1u);
    EXPECT_EQ(vstate.bindings[0].binding, 0u);
    EXPECT_EQ(vstate.bindings[0].stride, sizeof(TestVertex));
    ASSERT_EQ(vstate.attributes.size(), 3u);
    EXPECT_EQ(vstate.attributes[0].format, VK_FORMAT_R32G32B32_SFLOAT);
    EXPECT_EQ(vstate.attributes[2].format, VK_FORMAT_R32G32_SFLOAT);

    constexpr auto ib = ave0::VertexLayoutBuilder<TestInstanceData>()
        .with_binding(1)
        .as_instance()
        .with_start_location(3); // mat4 occupies locations 3,4,5,6; tint occupies 7

    // mat4 expands into 4 vec4 attributes + 1 tint = 5 attributes
    EXPECT_EQ(ib.attributes().size(), 5u);

    ave0::VertexLayoutComposite comp;
    comp.add(vb);
    comp.add(ib);

    ave0::Reporter rep;
    const auto combined = comp.build(rep);
    EXPECT_EQ(combined.bindings.size(), 2u);
    EXPECT_EQ(combined.attributes.size(), 8u);

    const auto info = combined.to_create_info();
    EXPECT_EQ(info.info().vertexBindingDescriptionCount, 2u);
    EXPECT_EQ(info.info().vertexAttributeDescriptionCount, 8u);

    // Duplicate location should fail validation
    constexpr auto dup = ave0::VertexLayoutBuilder<TestVertex>()
        .with_binding(2)
        .with_start_location(0);
    comp.add(dup);
    ave0::Error err;
    ave0::Reporter err_rep(err);
    (void)comp.build(err_rep);
    EXPECT_TRUE(static_cast<bool>(err));
}

TEST(Ave0Reflect, ConstantLayoutRanges) {
    const auto layout = ave0::constant_layout<TestPushConstants>().build();
    EXPECT_EQ(layout.attributes.size(), 3u);

    const auto mvp_info = ave0::get_member_info<&TestPushConstants::mvp>();
    EXPECT_EQ(mvp_info.offset, 0u);
    EXPECT_EQ(mvp_info.size, sizeof(ave0::mat4));

    const auto range = ave0::get_member_range_info<&TestPushConstants::color, &TestPushConstants::flags>();
    EXPECT_EQ(range.offset, offsetof(TestPushConstants, color));
    EXPECT_EQ(range.size, offsetof(TestPushConstants, flags) + sizeof(ave0::u32) - offsetof(TestPushConstants, color));
}

TEST(Ave0Shape, PrefabsAndLoaders) {
    const auto cube = ave0::Prefab::cube(2.0f);
    EXPECT_EQ(cube.vertices.size(), 24u);
    EXPECT_EQ(cube.indices.size(), 36u);

    const auto plane = ave0::Prefab::plane(4.0f, 4.0f);
    EXPECT_EQ(plane.vertices.size(), 4u);
    EXPECT_EQ(plane.indices.size(), 6u);

    const auto sphere = ave0::Prefab::sphere(16, 1.0f);
    EXPECT_EQ(sphere.vertices.size(), 17u * 17u);
    EXPECT_EQ(sphere.indices.size(), 16u * 16u * 6u);

    const auto torus = ave0::Prefab::torus(12, 1.0f, 0.3f);
    EXPECT_EQ(torus.vertices.size(), 13u * 13u);
    EXPECT_EQ(torus.indices.size(), 12u * 12u * 6u);

    // OBJ with quad (fan-triangulated to 2 triangles = 6 indices) and negative indices
    constexpr std::string_view obj_src = R"(
        # sample quad
        v 0 0 0
        v 1 0 0
        v 1 1 0
        v 0 1 0
        vt 0 0
        vt 1 0
        vt 1 1
        vt 0 1
        vn 0 0 1
        f 1/1/1 2/2/1 3/3/1 4/4/1
    )";
    const auto obj = ave0::ShapeLoader::load(alib0::IOContext::from_memory_view(obj_src), ave0::ShapeFormat::Obj);
    ASSERT_TRUE(obj.has_value());
    EXPECT_EQ(obj->vertices.size(), 4u);
    EXPECT_EQ(obj->indices.size(), 6u);
    // 默认 flip_v = false（与 AVE 一致）：vt 0 0 应保持 v == 0.0f
    EXPECT_FLOAT_EQ(obj->vertices[0].uv.y, 0.0f);
    EXPECT_EQ(std::format("{}", ave0::ShapeFormat::Obj), "Obj");
    EXPECT_EQ(std::format("{}", ave0::ShapeFormat::Stl), "Stl");

    // ASCII STL
    constexpr std::string_view stl_ascii = R"(
        solid tri
          facet normal 0 0 1
            outer loop
              vertex 0 0 0
              vertex 1 0 0
              vertex 0 1 0
            endloop
          endfacet
        endsolid tri
    )";
    const auto stl = ave0::ShapeLoader::load(alib0::IOContext::from_memory_view(stl_ascii), ave0::ShapeFormat::Auto);
    ASSERT_TRUE(stl.has_value());
    EXPECT_EQ(stl->vertices.size(), 3u);
    EXPECT_EQ(stl->indices.size(), 3u);
}

TEST(Ave0Window, HeadlessWindowResizeCallback) {
    ave0::HeadlessWindow win(800, 600);
    EXPECT_TRUE(win.valid());
    EXPECT_EQ(win.backend(), ave0::WindowBackend::Headless);
    EXPECT_EQ(win.framebuffer_size().width, 800u);

    ave0::u32 cb_w = 0, cb_h = 0;
    const auto lid = win.on_resize([&](ave0::u32 w, ave0::u32 h) { cb_w = w; cb_h = h; });
    win.resize(1920, 1080);
    EXPECT_EQ(cb_w, 1920u);
    EXPECT_EQ(cb_h, 1080u);
    EXPECT_EQ(win.framebuffer_size().height, 1080u);
    EXPECT_TRUE(win.delete_listener(lid));

    // 防抖 AfterWindowFramebufferResizeEvent（debounce = 0ms 时 process_events 立即触发）
    win.set_resize_debounce_ms(0);
    ave0::u32 after_w = 0, after_h = 0;
    (void)win.on<ave0::AfterWindowFramebufferResizeEvent>([&](const ave0::AfterWindowFramebufferResizeEvent& ev) {
        after_w = ev.width;
        after_h = ev.height;
    });
    win.resize(1600, 900);
    win.process_events();
    EXPECT_EQ(after_w, 1600u);
    EXPECT_EQ(after_h, 900u);

    // Input 键鼠 + 滚轮 + 动作/轴映射
    ave0::Input input;
    input.bind_action("jump", ave0::KeyCode::Space);
    input.bind_axis("horizontal", ave0::KeyCode::A, ave0::KeyCode::D);
    input.on_event(ave0::KeyEvent { .key = ave0::KeyCode::Space, .pressed = true, .mods = ave0::KeyModifier::Shift });
    EXPECT_TRUE(ave0::has_modifier(input.modifiers(), ave0::KeyModifier::Shift));
    input.on_event(ave0::KeyEvent { .key = ave0::KeyCode::D, .pressed = true, .mods = ave0::KeyModifier::Shift });
    input.on_event(ave0::MouseButtonEvent { .button = ave0::MouseButton::Left, .pressed = true, .mods = ave0::KeyModifier::Shift });
    input.on_event(ave0::MouseScrollEvent { .dx = 0.0, .dy = 1.5 });
    EXPECT_TRUE(input.is_action_just_pressed("jump"));
    EXPECT_FLOAT_EQ(input.axis_value("horizontal"), 1.0f);
    EXPECT_TRUE(input.is_mouse_just_pressed(ave0::MouseButton::Left));
    EXPECT_FLOAT_EQ(input.scroll_delta().y, 1.5f);
    EXPECT_TRUE(ave0::has_modifier(input.modifiers(), ave0::KeyModifier::Shift));
    input.end_frame();
    EXPECT_FALSE(input.is_action_just_pressed("jump"));
    EXPECT_TRUE(input.is_action_down("jump"));
    EXPECT_FLOAT_EQ(input.scroll_delta().y, 0.0f);
}

TEST(Ave0Reflect, CompileTimeStd140AndStd430Concepts) {
    struct alignas(16) GoodStd430 {
        glm::mat4 mvp;
        glm::vec4 color;
        glm::vec4 arr[2];
    };
    struct BadStd140 {
        float a;
        glm::vec4 b; // offset 4 != 16 in std140
    };
    static_assert(ave0::is_std430_compatible_v<GoodStd430>);
    static_assert(ave0::Std430Compatible<GoodStd430>);
    static_assert(ave0::is_std140_compatible_v<GoodStd430>);
    static_assert(ave0::Std140Compatible<GoodStd430>);
    static_assert(!ave0::is_std140_compatible_v<BadStd140>);

    const auto bindings = ave0::parse_descriptor_bindings(
        R"({"stage":"fragment","bindings":[["ubo",0,"vertex|fragment"],["sampler",1],["ssbo",2,"compute"]]})");
    ASSERT_EQ(bindings.size(), 3u);
    EXPECT_EQ(bindings[0].binding, 0u);
    EXPECT_EQ(bindings[0].descriptor_type, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
    EXPECT_EQ(bindings[0].stage_flags, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
    EXPECT_EQ(bindings[1].descriptor_type, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    EXPECT_EQ(bindings[2].stage_flags, VK_SHADER_STAGE_COMPUTE_BIT);

    // 回归测试：bool 成员拒绝、嵌套结构体校验
    struct HasBool {
        bool flag;
        float x;
    };
    static_assert(!ave0::is_std140_compatible_v<HasBool>);
    static_assert(!ave0::is_std430_compatible_v<HasBool>);
    EXPECT_FALSE((ave0::verify_shader_layout<HasBool, ave0::BufferLayoutStandard::Std430>().ok));

    struct InnerGood {
        glm::vec4 pos;
        glm::vec4 vel;
    };
    struct OuterGood {
        InnerGood a;
        glm::vec4 tint;
    };
    struct OuterBadNested {
        BadStd140 inner;
        glm::vec4 tint;
    };
    static_assert(ave0::is_std140_compatible_v<OuterGood>);
    static_assert(ave0::is_std430_compatible_v<OuterGood>);
    static_assert(!ave0::is_std140_compatible_v<OuterBadNested>);

    // 回归测试：parse_descriptor_bindings fail-closed + count + dynamic 类型 + 对象形式
    ave0::Error perr;
    EXPECT_TRUE(ave0::parse_descriptor_bindings(R"([["unknown_kind", 0]])", VK_SHADER_STAGE_FRAGMENT_BIT, perr).empty());
    EXPECT_TRUE(perr.has_error());
    perr.clear();
    EXPECT_TRUE(ave0::parse_descriptor_bindings(R"([["ubo", 0, "bogus_stage"]])", VK_SHADER_STAGE_FRAGMENT_BIT, perr).empty());
    EXPECT_TRUE(perr.has_error());
    perr.clear();
    const auto ext_bindings = ave0::parse_descriptor_bindings(
        R"([["DYNAMIC_UBO", 0, "VERTEX|FRAGMENT", 4], {"type":"dynamic_ssbo","binding":1,"stage":"compute","count":2}])",
        VK_SHADER_STAGE_FRAGMENT_BIT,
        perr
    );
    EXPECT_FALSE(perr.has_error());
    ASSERT_EQ(ext_bindings.size(), 2u);
    EXPECT_EQ(ext_bindings[0].descriptor_type, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC);
    EXPECT_EQ(ext_bindings[0].descriptor_count, 4u);
    EXPECT_EQ(ext_bindings[1].descriptor_type, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC);
    EXPECT_EQ(ext_bindings[1].descriptor_count, 2u);

    // 回归测试：SwapchainPolicy::choose_format (UNDEFINED & B8G8R8_SRGB 回退)
    ave0::SwapchainPolicy sw_pol;
    const std::array undef_fmts { VkSurfaceFormatKHR { VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR } };
    EXPECT_EQ(sw_pol.choose_format(undef_fmts).format, sw_pol.preferred_format);
    const std::array bgr_fmts {
        VkSurfaceFormatKHR { VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
        VkSurfaceFormatKHR { VK_FORMAT_B8G8R8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR }
    };
    EXPECT_EQ(sw_pol.choose_format(bgr_fmts).format, VK_FORMAT_B8G8R8_SRGB);

    // 回归测试：Input::clear_all / reset_mouse_tracking 与 FrameRecorder 不可拷贝
    ave0::Input inp;
    inp.on_event(ave0::KeyEvent { .key = ave0::KeyCode::W, .pressed = true });
    inp.on_event(ave0::MouseMoveEvent { .x = 100.0, .y = 50.0 });
    inp.on_event(ave0::MouseMoveEvent { .x = 120.0, .y = 60.0 });
    EXPECT_FLOAT_EQ(inp.mouse_delta().x, 20.0f);
    inp.clear_all();
    EXPECT_FALSE(inp.is_key_down(ave0::KeyCode::W));
    EXPECT_FLOAT_EQ(inp.mouse_delta().x, 0.0f);
    inp.on_event(ave0::MouseMoveEvent { .x = 500.0, .y = 300.0 });
    EXPECT_FLOAT_EQ(inp.mouse_delta().x, 0.0f); // reset_mouse_tracking 避免首帧跳变

    static_assert(!std::is_copy_constructible_v<ave0::FrameRecorder>);
    static_assert(!std::is_copy_assignable_v<ave0::FrameRecorder>);
    static_assert(std::is_move_constructible_v<ave0::FrameRecorder>);
}

TEST(Ave0Profile, BuildPipelineFullSkipShortCircuitAndTailRebuild) {
    struct MockCtx {
        bool enable_debug { false };
        bool fail_device { false };
        int swapchain_builds { 0 };
        int image_builds { 0 };
    };

    ave0::BuildPipeline<MockCtx> pipe;
    pipe.add_stage(ave0::StageId::CreateInstance, [](MockCtx&, ave0::RenderBuildStage& st, ave0::Reporter) {
            st["summary"] = "instance ok";
            return true;
        })
        .add_stage(ave0::StageId::DebugMessenger,
            [](MockCtx&, ave0::RenderBuildStage&, ave0::Reporter) { return true; },
            [](const MockCtx& c) { return !c.enable_debug; },
            "validation disabled")
        .add_stage(ave0::StageId::CreateDevice, [](MockCtx& c, ave0::RenderBuildStage& st, ave0::Reporter) {
            if (c.fail_device) {
                st.fail("no suitable GPU");
                return false;
            }
            st["summary"] = "mock GPU";
            return true;
        })
        .add_stage(ave0::StageId::CreateSwapchain, [](MockCtx& c, ave0::RenderBuildStage& st, ave0::Reporter) {
            ++c.swapchain_builds;
            st["build_num"] = static_cast<ave0::i64>(c.swapchain_builds);
            return true;
        })
        .add_stage(ave0::StageId::CreateImages, [](MockCtx& c, ave0::RenderBuildStage&, ave0::Reporter) {
            ++c.image_builds;
            return true;
        });

    MockCtx ctx;
    ave0::RenderBuildReport report;
    ASSERT_TRUE(pipe.run(ctx, report));
    EXPECT_TRUE(report.succeeded());
    EXPECT_EQ(report.stage_status(ave0::StageId::CreateInstance), ave0::StageStatus::Succeeded);
    EXPECT_EQ(report.stage_status(ave0::StageId::DebugMessenger), ave0::StageStatus::Skipped);
    EXPECT_EQ(report.stage_status(ave0::StageId::CreateSwapchain), ave0::StageStatus::Succeeded);
    EXPECT_EQ(ctx.swapchain_builds, 1);
    EXPECT_EQ(ctx.image_builds, 1);

    // Tail rebuild (swapchain recreate) should only re-run CreateSwapchain..CreateImages!
    ASSERT_TRUE(pipe.run_from(ave0::StageId::CreateSwapchain, ctx, report));
    EXPECT_EQ(ctx.swapchain_builds, 2);
    EXPECT_EQ(ctx.image_builds, 2);
    EXPECT_EQ(report.stage_status(ave0::StageId::CreateInstance), ave0::StageStatus::Succeeded);

    // Verify alib0::Data export and table rendering
    const auto data = report.to_data();
    EXPECT_TRUE(data.is_object());
    EXPECT_EQ(data["status"].value().as_string_view(), "Succeeded");
    const auto tbl = report.to_table();
    EXPECT_FALSE(tbl.str().empty());

    // Failure short-circuit test
    ctx.fail_device = true;
    EXPECT_FALSE(pipe.run(ctx, report));
    EXPECT_TRUE(report.failed());
    EXPECT_EQ(report.stage_status(ave0::StageId::CreateDevice), ave0::StageStatus::Failed);
    EXPECT_EQ(report.stage_status(ave0::StageId::CreateSwapchain), ave0::StageStatus::Skipped);
    EXPECT_EQ(report.stage_status(ave0::StageId::CreateImages), ave0::StageStatus::Skipped);
}

TEST(Ave0Profile, FpsDetectiveStats) {
    ave0::FPSDetective det(false);
    // 100 frames at 16.0 ms + 2 stutter spikes at 50.0 ms
    ave0::f64 t = 0.0;
    for (int i = 0; i < 100; ++i) {
        t += (i == 30 || i == 70) ? 50.0 : 16.0;
        det.push_timestamp_ms(t);
    }
    const auto res = det.calc();
    EXPECT_EQ(res.sampled_frames, 100u);
    EXPECT_NEAR(res.p50, 16.0, 0.01);
    EXPECT_EQ(res.stutter_count, 2u);
    EXPECT_NEAR(res.smoothness_score, 98.0, 0.01);
    const auto tbl = res.to_table();
    EXPECT_FALSE(tbl.str().empty());
}

TEST(Ave0SwarmAuditFixes, DescriptorParserShapePlusAndConstantOffset) {
    // 1. parse_descriptor_bindings: "image" alias, 2-elem auto-binding, stage arrays, +/, delimiters, null stage, full tess names
    alib0::Error err;
    alib0::Reporter rep(err);
    const auto bindings = ave0::parse_descriptor_bindings(
        R"([
            ["image", "compute"],
            ["ubo", 1, ["vertex", "fragment"], 2],
            ["ssbo", 2, null, 3],
            ["sampler", 3, "tessellation_control + tessellation_evaluation"]
        ])",
        VK_SHADER_STAGE_FRAGMENT_BIT,
        rep
    );
    ASSERT_EQ(bindings.size(), 4u) << err.records.size();
    EXPECT_EQ(bindings[0].binding, 0u);
    EXPECT_EQ(bindings[0].descriptor_type, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
    EXPECT_EQ(bindings[0].stage_flags, VK_SHADER_STAGE_COMPUTE_BIT);
    EXPECT_EQ(bindings[1].binding, 1u);
    EXPECT_EQ(bindings[1].stage_flags, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
    EXPECT_EQ(bindings[1].descriptor_count, 2u);
    EXPECT_EQ(bindings[2].stage_flags, VK_SHADER_STAGE_FRAGMENT_BIT);
    EXPECT_EQ(bindings[2].descriptor_count, 3u);
    EXPECT_EQ(bindings[3].stage_flags,
              VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT);

    // 2. ShapeLoader::load parses leading '+' floats in OBJ
    constexpr std::string_view plus_obj =
        "v +1.5 +2.5 +3.5\nv -1.0 +0.0 +0.0\nv +0.0 +1.0 +0.0\nf 1 2 3\n";
    const auto shape = ave0::ShapeLoader::load(alib0::IOContext::from_memory_view(plus_obj), ave0::ShapeFormat::Obj);
    ASSERT_TRUE(shape.has_value());
    ASSERT_EQ(shape->vertex_count(), 3u);
    EXPECT_FLOAT_EQ(shape->vertices[0].position.x, 1.5f);
    EXPECT_FLOAT_EQ(shape->vertices[0].position.y, 2.5f);
    EXPECT_FLOAT_EQ(shape->vertices[0].position.z, 3.5f);

    // 3. BufferSlice::operator== & same_region
    ave0::BufferSlice s1 { reinterpret_cast<VkBuffer>(0x100), 16, 64 };
    ave0::BufferSlice s2 { reinterpret_cast<VkBuffer>(0x100), 16, 64 };
    ave0::BufferSlice s3 { reinterpret_cast<VkBuffer>(0x100), 32, 64 };
    EXPECT_EQ(s1, s2);
    EXPECT_TRUE(s1.same_region(s2));
    EXPECT_NE(s1, s3);

    // 4. ConstantLayout::to_range() preserves with_offset()
    struct PushBlock { glm::vec4 color; };
    const auto cl = ave0::ConstantLayoutBuilder<PushBlock>{}
        .with_offset(32)
        .build();
    EXPECT_EQ(cl.to_range().offset, 32u);
    EXPECT_EQ(cl.to_range().size, sizeof(PushBlock));
}

TEST(Ave0Profile, AstraAuditPipelineExceptionsDuplicatesAndReportConsistency) {
    struct Ctx { int runs { 0 }; };

    // 1. 重复阶段 ID 去重 + 空 handler 直接失败
    ave0::BuildPipeline<Ctx> dup_pipe;
    dup_pipe
        .add_stage(ave0::StageId::CreateInstance, [](Ctx& c, ave0::RenderBuildStage&, ave0::Reporter) {
            c.runs += 100;
            return true;
        })
        .add_stage(ave0::StageId::CreateInstance, [](Ctx& c, ave0::RenderBuildStage&, ave0::Reporter) {
            c.runs += 1;
            return true;
        })
        .add_stage(ave0::StageId::CreateDevice, nullptr);

    EXPECT_EQ(dup_pipe.stage_count(), 2u);
    Ctx ctx {};
    ave0::RenderBuildReport report;
    alib0::Error err;
    EXPECT_FALSE(dup_pipe.run(ctx, report, alib0::Reporter(err)));
    EXPECT_EQ(ctx.runs, 1);
    EXPECT_TRUE(report.failed());
    EXPECT_EQ(report.stage_status(ave0::StageId::CreateDevice), ave0::StageStatus::Failed);

    // 2. 阶段抛异常时安全收敛、后续阶段 skipped、report.finish() 执行
    ave0::BuildPipeline<Ctx> exc_pipe;
    exc_pipe
        .add_stage(ave0::StageId::CreateInstance, [](Ctx&, ave0::RenderBuildStage&, ave0::Reporter) -> bool {
            throw std::runtime_error("boom-in-stage");
        })
        .add_stage(ave0::StageId::CreateDevice, [](Ctx&, ave0::RenderBuildStage&, ave0::Reporter) {
            return true;
        });
    ave0::RenderBuildReport exc_report;
    EXPECT_FALSE(exc_pipe.run(ctx, exc_report));
    EXPECT_TRUE(exc_report.failed());
    EXPECT_EQ(exc_report.stage_status(ave0::StageId::CreateInstance), ave0::StageStatus::Failed);
    EXPECT_EQ(exc_report.stage_status(ave0::StageId::CreateDevice), ave0::StageStatus::Skipped);
    EXPECT_GE(exc_report.last_run_duration_ms, 0.0);

    // 3. 消除双重真相：阶段标 Failed 但返回 true 时仍判失败
    ave0::BuildPipeline<Ctx> truth_pipe;
    truth_pipe.add_stage(ave0::StageId::CreateInstance, [](Ctx&, ave0::RenderBuildStage& st, ave0::Reporter) {
        st.mark_failed("explicit failure");
        return true;
    });
    ave0::RenderBuildReport truth_report;
    EXPECT_FALSE(truth_pipe.run(ctx, truth_report));
    EXPECT_TRUE(truth_report.failed());

    // 4. RenderBuildStage::partial() 重载无二义性（非 const 对象可安全查询）
    auto& st_ref = truth_report.stage(ave0::StageId::CreateDevice);
    EXPECT_FALSE(st_ref.partial());
    st_ref.mark_partial("optional missing");
    EXPECT_TRUE(st_ref.partial());
    EXPECT_TRUE(st_ref.is_partial());
}

TEST(Ave0Profile, AstraAuditRendererSessionContractsAndNoCopy) {
    static_assert(!std::is_copy_constructible_v<ave0::Renderer>);
    static_assert(!std::is_copy_assignable_v<ave0::Renderer>);
    static_assert(!std::is_copy_constructible_v<ave0::FrameRecorder>);
    static_assert(!std::is_copy_assignable_v<ave0::FrameRecorder>);
    static_assert(!std::is_copy_constructible_v<ave0::OffscreenRecorder>);
    static_assert(!std::is_copy_assignable_v<ave0::OffscreenRecorder>);

    // frames_in_flight == 0 必须在 build() 入口被拒绝
    ave0::RenderProfile zero_prof;
    auto zero_spec = ave0::ProfileSpec::headless_compute();
    zero_spec.pool.frames_in_flight = 0;
    alib0::Error err;
    EXPECT_FALSE(zero_prof.build(zero_spec, alib0::Reporter(err)));
    EXPECT_TRUE(err.has_error());

    // 未 begin() 的空 FrameRecorder 调绑定/绘制不崩溃
    ave0::FrameRecorder empty_frame;
    EXPECT_FALSE(empty_frame.valid());
    EXPECT_FALSE(empty_frame.is_recording());
    empty_frame.draw(3);
    empty_frame.draw_indexed(3);
    empty_frame.end();

    // 放弃已 acquire 的 FrameRecorder 必须标记 sync_needs_recovery
    ave0::RenderProfile dummy_prof;
    auto session = dummy_prof.frame_session();
    ASSERT_NE(session, nullptr);
    {
        ++session->active_recorders;
        ave0::FrameRecorder abandoned(dummy_prof, session, session->swapchain_generation, 0, 0, VK_NULL_HANDLE, VK_SUCCESS);
        EXPECT_EQ(abandoned.state(), ave0::FrameState::Acquired);
    }
    EXPECT_EQ(session->active_recorders, 0u);
    EXPECT_TRUE(session->sync_needs_recovery);
    EXPECT_TRUE(session->swapchain_dirty);
}

TEST(Ave0Profile, AstraAuditHeadlessOptionalExtsHooksExternalDeviceAndDestroy) {
    // 1. 缺失必需扩展时一次报告所有缺失项并失败
    {
        ave0::RenderProfile prof;
        auto spec = ave0::ProfileSpec::headless_compute();
        spec.instance.extra_extensions = { "VK_EXT_nonexistent_req_a", "VK_EXT_nonexistent_req_b" };
        alib0::Error err;
        EXPECT_FALSE(prof.build(spec, alib0::Reporter(err)));
        EXPECT_TRUE(err.has_error());
        const auto& ext_st = prof.report().stage(ave0::StageId::InstanceExtensions);
        EXPECT_TRUE(ext_st.is_failed());
        EXPECT_NE(ext_st["missing_required"].value().as_string_view().find("VK_EXT_nonexistent_req_a"), std::string_view::npos);
        EXPECT_NE(ext_st["missing_required"].value().as_string_view().find("VK_EXT_nonexistent_req_b"), std::string_view::npos);
    }

    // 2. 缺失可选扩展时标 Partial 但构建成功，configure_device 与 before_device_destroy 触发，
    //    自别名 build(profile.spec()) 安全，外部借用 Device 在子 Profile 销毁后仍保持有效，destroy() 清空 m_physical
    bool configure_called = false;
    bool before_destroy_called = false;

    ave0::RenderProfile host;
    auto spec = ave0::ProfileSpec::offscreen(64, 64);
    spec.instance.optional_extensions = { "VK_EXT_nonexistent_opt_ext" };
    spec.device.optional_extensions   = { "VK_EXT_nonexistent_dev_opt" };
    spec.device.configure_device = [&](const ave0::PhysicalDevice&, ave0::DeviceCreateInfo&) {
        configure_called = true;
    };
    spec.before_device_destroy = [&]() {
        before_destroy_called = true;
    };

    alib0::Error err;
    if (!host.build(spec, alib0::Reporter(err))) {
        GTEST_SKIP() << "Headless Vulkan unavailable in this environment";
    }
    EXPECT_TRUE(configure_called);
    EXPECT_TRUE(host.report().stage(ave0::StageId::InstanceExtensions).is_partial());
    EXPECT_TRUE(host.physical_device().valid());

    // 外部借用 host 的 Device 构建子 Profile，销毁子 Profile 后 host.device() 仍有效
    {
        ave0::RenderProfile borrowed;
        auto sub_spec = ave0::ProfileSpec::headless_compute();
        sub_spec.external.device = &host.device();
        ASSERT_TRUE(borrowed.build(sub_spec, alib0::Reporter(err)));
        EXPECT_EQ(borrowed.device().handle(), host.device().handle());
    }
    EXPECT_TRUE(host.device().valid());

    // Offscreen 重入防护验证
    ave0::Renderer renderer(host);
    bool reentrant_result = true;
    ASSERT_TRUE(renderer.render_offscreen(0.1f, 0.2f, 0.3f, 1.0f, [&](ave0::OffscreenRecorder& rec) {
        EXPECT_TRUE(rec.valid());
        reentrant_result = renderer.render_offscreen(0.0f, 0.0f, 0.0f, 1.0f, [](ave0::OffscreenRecorder&) {});
    }));
    EXPECT_FALSE(reentrant_result);

    // 自别名 build(host.spec()) 安全执行且触发 before_device_destroy
    ASSERT_TRUE(host.build(host.spec(), alib0::Reporter(err)));
    EXPECT_TRUE(before_destroy_called);

    // destroy() 后 m_physical 必须被清空
    host.destroy();
    EXPECT_FALSE(host.valid());
    EXPECT_FALSE(host.physical_device().valid());
    EXPECT_EQ(host.swapchain_state(), ave0::SwapchainState::Empty);

    // 5. ave0 built-in Vulkan enum wrappers & bitmask operators
    static_assert(ave0::to_vk(ave0::Format::R8G8B8A8Srgb) == VK_FORMAT_R8G8B8A8_SRGB);
    static_assert(ave0::from_vk<ave0::Format>(VK_FORMAT_D32_SFLOAT) == ave0::Format::D32Sfloat);
    constexpr auto img_usage = ave0::ImageUsage::Sampled | ave0::ImageUsage::TransferDst;
    static_assert(ave0::has_flag(img_usage, ave0::ImageUsage::Sampled));
    static_assert(!ave0::has_flag(img_usage, ave0::ImageUsage::Storage));
    static_assert(ave0::to_vk(img_usage) == (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT));
    ave0::ImageCreateInfo ici { .format = ave0::Format::R8G8B8A8Srgb, .usage = img_usage };
    EXPECT_EQ(ici.format.vk(), VK_FORMAT_R8G8B8A8_SRGB);
    EXPECT_EQ(std::format("{}", ave0::Format::R8G8B8A8Srgb), "R8G8B8A8Srgb");
}

TEST(Ave0Bench, ShapeAndPipelineBenchmarks) {
    auto bench_sphere = alib0::bench("Prefab::sphere(32)", 100, 3, [] {
        auto s = ave0::Prefab::sphere(32, 1.0f);
        alib0::do_not_optimize(s.vertices.size());
    });

    constexpr std::string_view obj_quad =
        "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n"
        "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
        "vn 0 0 1\nf 1/1/1 2/2/1 3/3/1 4/4/1\n";
    auto bench_obj = alib0::bench("ShapeLoader::load(OBJ)", 200, 3, [&] {
        auto s = ave0::ShapeLoader::load(alib0::IOContext::from_memory_view(obj_quad), ave0::ShapeFormat::Obj);
        alib0::do_not_optimize(s->indices.size());
    });

    const auto tbl = alib0::table::make_table({ bench_sphere, bench_obj });
    EXPECT_FALSE(tbl.str().empty());
}

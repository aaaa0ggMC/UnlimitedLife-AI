#include <age0/age0.h>
#include <gtest/gtest.h>

#include <cmath>
#include <vector>

// 编译期隔离守卫：确认纯 age0 头文件不会引入 Vulkan 或 GLFW 宏
#if defined(VK_VERSION_1_0) || defined(GLFW_VERSION_MAJOR)
#error "age0 public headers leaked Vulkan or GLFW symbols!"
#endif

TEST(Age0Core, ContextAndStringInterning) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_FALSE(ctx.valid());
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo {
        .app_name = "Age0UnitTest",
        .headless = true
    }, err));
    EXPECT_TRUE(ctx.valid());
    EXPECT_TRUE(ctx.is_headless());

    const auto a = ctx.intern("player_sprite");
    const auto b = ctx.intern("player_sprite");
    const auto c = ctx.intern("enemy_sprite");
    EXPECT_EQ(a, b);
    EXPECT_EQ(a.data(), b.data());
    EXPECT_NE(a, c);
}

TEST(Age0Core, AndroidNativeWindowConvention) {
    int dummy = 42;
    age0::set_android_native_window(&dummy);
    EXPECT_EQ(age0::android_native_window(), &dummy);
    age0::set_android_native_window(nullptr);
    EXPECT_EQ(age0::android_native_window(), nullptr);
}

TEST(Age0Core, HeadlessSurfaceEventsAndInput) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::RenderSurface surface;
    ASSERT_TRUE(surface.create(ctx, age0::RenderSurfaceCreateInfo {
        .title = "Headless Test",
        .width = 800,
        .height = 600,
        .headless = true
    }, err));
    ASSERT_TRUE(surface.valid());
    EXPECT_TRUE(surface.is_open());
    EXPECT_TRUE(surface.is_headless());
    EXPECT_EQ(surface.size(), (age0::Extent2D { 800, 600 }));
    EXPECT_EQ(surface.framebuffer_size(), (age0::Extent2D { 800, 600 }));

    // 绑定动作与轴
    surface.input().bind_action("jump", age0::Key::Space);
    surface.input().bind_axis("move_x", age0::Key::A, age0::Key::D);

    // 监听器拦截测试
    int listener_hits = 0;
    const auto lid = surface.on<age0::EventTextEntered>([&](age0::EventTextEntered& ev) {
        ++listener_hits;
        if (ev.codepoint == U'X') {
            ev.handled = true; // 拦截 'X'，不进入 poll_event() 队列
        }
    });
    ASSERT_NE(lid, 0u);

    surface.poll_events();
    surface.push_event(age0::EventKey { .key = age0::Key::Space, .pressed = true });
    surface.push_event(age0::EventKey { .key = age0::Key::D, .pressed = true });
    surface.push_event(age0::EventTextEntered { .codepoint = U'X' });
    surface.push_event(age0::EventTextEntered { .codepoint = U'Y' });
    surface.push_event(age0::EventMouseMoved { .x = 100.0, .y = 50.0 });
    surface.push_event(age0::EventMouseMoved { .x = 115.0, .y = 40.0 });
    surface.push_event(age0::EventMouseScrolled { .dx = 0.0, .dy = 2.0 });

    EXPECT_EQ(listener_hits, 2);
    EXPECT_TRUE(surface.input().is_key_down(age0::Key::Space));
    EXPECT_TRUE(surface.input().is_key_just_pressed(age0::Key::Space));
    EXPECT_TRUE(surface.input().is_action_just_pressed("jump"));
    EXPECT_FLOAT_EQ(surface.input().axis_value("move_x"), 1.0f);
    EXPECT_FLOAT_EQ(surface.input().mouse_delta().x, 15.0f);
    EXPECT_FLOAT_EQ(surface.input().mouse_delta().y, -10.0f);
    EXPECT_FLOAT_EQ(surface.input().scroll_delta().y, 2.0f);

    // 验证 'X' 已被 handled 拦截，仅 'Y' 进入队列
    int text_events_in_queue = 0;
    char32_t last_cp = 0;
    while (auto ev = surface.poll_event()) {
        if (const auto* te = ev->get_if<age0::EventTextEntered>()) {
            ++text_events_in_queue;
            last_cp = te->codepoint;
        }
    }
    EXPECT_EQ(text_events_in_queue, 1);
    EXPECT_EQ(last_cp, U'Y');

    // 下一帧 poll_events 自动清除边沿状态但保持持续按住状态
    surface.poll_events();
    EXPECT_TRUE(surface.input().is_key_down(age0::Key::Space));
    EXPECT_FALSE(surface.input().is_key_just_pressed(age0::Key::Space));
    EXPECT_FLOAT_EQ(surface.input().mouse_delta().x, 0.0f);

    // 失焦自动清除按键状态，防止卡键
    surface.push_event(age0::EventFocusChanged { .focused = false });
    EXPECT_FALSE(surface.input().is_key_down(age0::Key::Space));
    EXPECT_FLOAT_EQ(surface.input().axis_value("move_x"), 0.0f);

    // 解绑监听器
    EXPECT_TRUE(surface.off(lid));
    EXPECT_FALSE(surface.off(lid));

    // 验证 EventFramebufferResizing 回调返回 bool 控制 allow_resize
    bool veto_active = true;
    surface.on<age0::EventFramebufferResizing>([&](age0::EventFramebufferResizing& ev) -> bool {
        return !veto_active || ev.width >= 640;
    });
    surface.clear_events();
    surface.push_event(age0::EventFramebufferResizing { .width = 320, .height = 240 });
    auto ev_small = surface.poll_event();
    ASSERT_TRUE(ev_small.has_value());
    ASSERT_NE(ev_small->get_if<age0::EventFramebufferResizing>(), nullptr);
    EXPECT_FALSE(ev_small->get_if<age0::EventFramebufferResizing>()->allow_resize);

    surface.push_event(age0::EventFramebufferResizing { .width = 1024, .height = 768 });
    auto ev_large = surface.poll_event();
    ASSERT_TRUE(ev_large.has_value());
    EXPECT_TRUE(ev_large->get_if<age0::EventFramebufferResizing>()->allow_resize);

    surface.close();
    EXPECT_FALSE(surface.is_open());
}

TEST(Age0Core, OffscreenRenderImageAndTargetReadback) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo {
        .app_name = "Age0OffscreenTest",
        .headless = true
    }, err));

    age0::RenderImage image;
    ASSERT_TRUE(image.create(ctx, age0::RenderImageCreateInfo {
        .width = 64,
        .height = 32,
        .format = age0::ImageFormat::RGBA8Unorm,
        .enable_depth = false
    }, err));
    ASSERT_TRUE(image.valid());
    EXPECT_EQ(image.size(), (age0::Extent2D { 64, 32 }));

    age0::RenderTarget target;
    ASSERT_TRUE(target.bind(image, err));
    EXPECT_TRUE(target.is_bound());
    EXPECT_EQ(target.kind(), age0::RenderTargetKind::Image);
    EXPECT_EQ(target.size(), (age0::Extent2D { 64, 32 }));

    const auto clear = age0::Color::from_rgba8(64, 128, 224, 255);
    ASSERT_TRUE(target.begin_frame(clear, err));
    EXPECT_TRUE(target.is_recording());
    ASSERT_TRUE(target.end_frame(err));
    EXPECT_FALSE(target.is_recording());

    std::vector<age0::u8> pixels;
    ASSERT_TRUE(image.readback_rgba8(pixels, err));
    ASSERT_EQ(pixels.size(), 64u * 32u * 4u);

    // 校验中心像素是否与清屏色一致（允许 ±1 量化误差）
    const age0::usize center = (16u * 64u + 32u) * 4u;
    EXPECT_NEAR(pixels[center + 0], 64, 1);
    EXPECT_NEAR(pixels[center + 1], 128, 1);
    EXPECT_NEAR(pixels[center + 2], 224, 1);
    EXPECT_NEAR(pixels[center + 3], 255, 1);
}

TEST(Age0Core, ChildResourcesSafelyOutliveContext) {
    alib0::Error err;
    age0::RenderImage image;
    age0::RenderTarget target;

    {
        age0::Context ctx;
        ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));
        ASSERT_TRUE(image.create(ctx, age0::RenderImageCreateInfo { .width = 16, .height = 16 }, err));
        ASSERT_TRUE(target.bind(image, err));
        // ctx 在此处先析构，但 image / target 共享 ContextState，仍可安全渲染与销毁
    }

    ASSERT_TRUE(image.valid());
    ASSERT_TRUE(target.begin_frame(age0::Color::green(), err));
    ASSERT_TRUE(target.end_frame(err));
    target.unbind();
    image.destroy();
}

TEST(Age0Core, MultiSourceAxisMouseAndTouch) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::RenderSurface surface;
    ASSERT_TRUE(surface.create(ctx, age0::RenderSurfaceCreateInfo { .headless = true }, err));

    auto& in = surface.input();
    in.bind_axis("pan_x", age0::Key::A, age0::Key::D, 1.0f);
    in.add_axis_source("pan_x", age0::Input::AxisSource::mouse_x(0.5f, age0::MouseButton::Left));
    in.add_axis_source("pan_x", age0::Input::AxisSource::touch_x(0.25f));

    in.bind_axis("zoom", age0::Input::AxisSource::scroll_y(1.0f));
    in.add_axis_source("zoom", age0::Input::AxisSource::touch_pinch(0.1f));

    // 1. 鼠标未按下左键时，MouseDeltaX 不触发 pan_x
    surface.poll_events();
    surface.push_event(age0::EventMouseMoved { .x = 10.0, .y = 10.0 });
    surface.push_event(age0::EventMouseMoved { .x = 30.0, .y = 10.0 });
    EXPECT_FLOAT_EQ(in.axis_value("pan_x"), 0.0f);

    // 2. 按住左键拖拽 + 按住 D 键，两者叠加：1.0 + 20.0 * 0.5 = 11.0
    surface.poll_events();
    surface.push_event(age0::EventMouseButton { .button = age0::MouseButton::Left, .pressed = true });
    surface.push_event(age0::EventKey { .key = age0::Key::D, .pressed = true });
    surface.push_event(age0::EventMouseMoved { .x = 50.0, .y = 10.0 });
    EXPECT_FLOAT_EQ(in.axis_value("pan_x"), 11.0f);

    // 3. 单指触摸拖拽 + 双指捏合缩放
    surface.poll_events();
    surface.push_event(age0::EventKey { .key = age0::Key::D, .pressed = false });
    surface.push_event(age0::EventMouseButton { .button = age0::MouseButton::Left, .pressed = false });
    surface.push_event(age0::EventTouch { .pointer_id = 1, .phase = age0::TouchPhase::Began, .x = 100.0, .y = 100.0 });
    surface.push_event(age0::EventTouch { .pointer_id = 1, .phase = age0::TouchPhase::Moved, .x = 140.0, .y = 100.0 });
    EXPECT_EQ(in.touch_count(), 1u);
    EXPECT_FLOAT_EQ(in.touch_delta().x, 40.0f);
    EXPECT_FLOAT_EQ(in.axis_value("pan_x"), 10.0f); // 40 * 0.25

    // 第二指按下，距离 100 -> 150，pinch_delta = +50 -> zoom = +5.0
    surface.poll_events();
    surface.push_event(age0::EventTouch { .pointer_id = 2, .phase = age0::TouchPhase::Began, .x = 240.0, .y = 100.0 });
    surface.push_event(age0::EventTouch { .pointer_id = 2, .phase = age0::TouchPhase::Moved, .x = 290.0, .y = 100.0 });
    EXPECT_EQ(in.touch_count(), 2u);
    EXPECT_NEAR(in.pinch_delta(), 50.0f, 1e-3f);
    EXPECT_NEAR(in.axis_value("zoom"), 5.0f, 1e-3f);

    // 抬起两指
    surface.push_event(age0::EventTouch { .pointer_id = 1, .phase = age0::TouchPhase::Ended, .x = 140.0, .y = 100.0 });
    surface.push_event(age0::EventTouch { .pointer_id = 2, .phase = age0::TouchPhase::Ended, .x = 290.0, .y = 100.0 });
    EXPECT_EQ(in.touch_count(), 0u);
}

TEST(Age0Scene, EcsSystemsAndTargetDrawDoubleDispatch) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    age0::RenderSurface surface;
    ASSERT_TRUE(surface.create(ctx, age0::RenderSurfaceCreateInfo { .headless = true }, err));

    age0::RenderTarget target(surface);
    ASSERT_TRUE(target.is_bound());

    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, age0::SceneCreateInfo { .name = "MainWorld" }, err));
    ASSERT_TRUE(scene.valid());
    EXPECT_EQ(scene.name(), "MainWorld");

    struct Velocity2D {
        age0::vec2 v { 0.0f, 0.0f };
    };

    auto e1 = scene.create_entity();
    scene.add<age0::Tag>(e1, age0::Tag { .name = "Player" });
    scene.add<age0::Transform2D>(e1, age0::Transform2D { .position = { 10.0f, 20.0f } });
    scene.add<Velocity2D>(e1, Velocity2D { .v = { 5.0f, -2.0f } });

    auto e2 = scene.create_entity();
    scene.add<age0::Transform2D>(e2, age0::Transform2D { .position = { 0.0f, 0.0f } });
    EXPECT_EQ(scene.entity_count(), 2u);

    // 验证 Update 系统按 order 优先级执行
    std::vector<int> exec_order;
    scene.add_update_system([&](age0::Scene& s, age0::f32 dt) {
        exec_order.push_back(20);
        for (auto [e, tf, vel] : s.view<age0::Transform2D, Velocity2D>()) {
            tf.position += vel.v * dt;
        }
    }, 20, "Integrate");

    scene.add_update_system([&](age0::Scene&, age0::f32) {
        exec_order.push_back(10);
    }, 10, "PreUpdate");

    scene.update(2.0f);
    ASSERT_EQ(exec_order.size(), 2u);
    EXPECT_EQ(exec_order[0], 10);
    EXPECT_EQ(exec_order[1], 20);

    const auto* tf1 = scene.get_raw<age0::Transform2D>(e1);
    ASSERT_NE(tf1, nullptr);
    EXPECT_FLOAT_EQ(tf1->position.x, 20.0f);
    EXPECT_FLOAT_EQ(tf1->position.y, 16.0f);

    // 验证 target.draw(scene) 模板双分发 -> scene.draw(target) 按 order 执行
    std::vector<int> draw_order;
    const auto r1 = scene.add_render_system([&](age0::Scene&, age0::RenderTarget& rt) {
        EXPECT_EQ(rt.size(), (age0::Extent2D { 1280, 720 }));
        draw_order.push_back(100);
    }, 100, "Overlay");
    scene.add_render_system([&](age0::Scene&, age0::RenderTarget&) {
        draw_order.push_back(0);
    }, 0, "World");

    // 帧外调用 target.draw(scene) 应静默跳过
    target.draw(scene);
    EXPECT_TRUE(draw_order.empty());

    // 帧内调用 target.draw(scene)
    ASSERT_TRUE(target.begin_frame(age0::Color::black(), err));
    target.draw(scene);
    ASSERT_TRUE(target.end_frame(err));
    ASSERT_EQ(draw_order.size(), 2u);
    EXPECT_EQ(draw_order[0], 0);
    EXPECT_EQ(draw_order[1], 100);

    // 移除渲染系统 + 自定义 Drawable 结构体验证
    EXPECT_TRUE(scene.remove_render_system(r1));
    draw_order.clear();

    struct CustomDrawable {
        int* hits { nullptr };
        void draw(age0::RenderTarget&) const {
            if (hits) ++(*hits);
        }
    };
    static_assert(age0::Drawable<CustomDrawable>);

    int custom_hits = 0;
    CustomDrawable custom { &custom_hits };
    ASSERT_TRUE(target.begin_frame(age0::Color::black(), err));
    target.draw(scene);
    target.draw(custom);
    ASSERT_TRUE(target.end_frame(err));

    ASSERT_EQ(draw_order.size(), 1u);
    EXPECT_EQ(draw_order[0], 0);
    EXPECT_EQ(custom_hits, 1);

    // 禁用 Scene 时跳过 update 与 draw
    scene.set_enabled(false);
    draw_order.clear();
    ASSERT_TRUE(target.begin_frame(age0::Color::black(), err));
    target.draw(scene);
    ASSERT_TRUE(target.end_frame(err));
    EXPECT_TRUE(draw_order.empty());

    EXPECT_TRUE(scene.destroy_entity(e2, err));
    EXPECT_EQ(scene.entity_count(), 1u);
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

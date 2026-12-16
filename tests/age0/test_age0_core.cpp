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
    }, alib0::Reporter(err)));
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
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, alib0::Reporter(err)));

    age0::RenderSurface surface;
    ASSERT_TRUE(surface.create(ctx, age0::RenderSurfaceCreateInfo {
        .title = "Headless Test",
        .width = 800,
        .height = 600,
        .headless = true
    }, alib0::Reporter(err)));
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

    surface.close();
    EXPECT_FALSE(surface.is_open());
}

TEST(Age0Core, OffscreenRenderImageAndTargetReadback) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo {
        .app_name = "Age0OffscreenTest",
        .headless = true
    }, alib0::Reporter(err)));

    age0::RenderImage image;
    ASSERT_TRUE(image.create(ctx, age0::RenderImageCreateInfo {
        .width = 64,
        .height = 32,
        .format = age0::ImageFormat::RGBA8Unorm,
        .enable_depth = false
    }, alib0::Reporter(err)));
    ASSERT_TRUE(image.valid());
    EXPECT_EQ(image.size(), (age0::Extent2D { 64, 32 }));

    age0::RenderTarget target;
    ASSERT_TRUE(target.bind(image, alib0::Reporter(err)));
    EXPECT_TRUE(target.is_bound());
    EXPECT_EQ(target.kind(), age0::RenderTargetKind::Image);
    EXPECT_EQ(target.size(), (age0::Extent2D { 64, 32 }));

    const auto clear = age0::Color::from_rgba8(64, 128, 224, 255);
    ASSERT_TRUE(target.begin_frame(clear, alib0::Reporter(err)));
    EXPECT_TRUE(target.is_recording());
    ASSERT_TRUE(target.end_frame(alib0::Reporter(err)));
    EXPECT_FALSE(target.is_recording());

    std::vector<age0::u8> pixels;
    ASSERT_TRUE(image.readback_rgba8(pixels, alib0::Reporter(err)));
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
        ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, alib0::Reporter(err)));
        ASSERT_TRUE(image.create(ctx, age0::RenderImageCreateInfo { .width = 16, .height = 16 }, alib0::Reporter(err)));
        ASSERT_TRUE(target.bind(image, alib0::Reporter(err)));
        // ctx 在此处先析构，但 image / target 共享 ContextState，仍可安全渲染与销毁
    }

    ASSERT_TRUE(image.valid());
    ASSERT_TRUE(target.begin_frame(age0::Color::green(), alib0::Reporter(err)));
    ASSERT_TRUE(target.end_frame(alib0::Reporter(err)));
    target.unbind();
    image.destroy();
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

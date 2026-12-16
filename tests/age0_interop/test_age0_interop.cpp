#include <age0/ave0_interop.h>
#include <gtest/gtest.h>

TEST(Age0Interop, NativeHandleSpecializations) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, alib0::Reporter(err)));

    // 创建子对象前 Device 尚未拉起，native_handle 安全返回 nullptr
    EXPECT_NE(age0::native_handle<ave0::Context>(ctx), nullptr);
    EXPECT_EQ(age0::native_handle<ave0::Device>(ctx), nullptr);

    age0::RenderImage image;
    ASSERT_TRUE(image.create(ctx, age0::RenderImageCreateInfo { .width = 32, .height = 32 }, alib0::Reporter(err)));

    auto* dev = age0::native_handle<ave0::Device>(ctx);
    ASSERT_NE(dev, nullptr);
    EXPECT_TRUE(dev->valid());

    auto* ave_rt = age0::native_handle<ave0::RenderTarget>(image);
    ASSERT_NE(ave_rt, nullptr);
    EXPECT_TRUE(ave_rt->valid());

    auto* ave_img = age0::native_handle<ave0::Image>(image);
    ASSERT_NE(ave_img, nullptr);
    EXPECT_TRUE(ave_img->valid());

    age0::RenderTarget target(image);
    EXPECT_EQ(age0::native_handle<ave0::RenderTarget>(target), ave_rt);
    EXPECT_EQ(age0::native_handle<ave0::Swapchain>(target), nullptr);
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

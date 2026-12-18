#include <age0/ave0_interop.h>
#include <gtest/gtest.h>

TEST(Age0Interop, NativeHandleSpecializations) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create(age0::ContextCreateInfo { .headless = true }, err));

    // 创建子对象前 Device 尚未拉起，native_handle 安全返回 nullptr
    EXPECT_NE(age0::native_handle<ave0::Context>(ctx), nullptr);
    EXPECT_EQ(age0::native_handle<ave0::Device>(ctx), nullptr);

    age0::RenderImage image;
    ASSERT_TRUE(image.create(ctx, age0::RenderImageCreateInfo { .width = 32, .height = 32 }, err));

    auto* dev = age0::native_handle<ave0::Device>(ctx);
    ASSERT_NE(dev, nullptr);
    EXPECT_TRUE(dev->valid());

    auto* ave_rt = age0::native_handle<ave0::OffscreenTarget>(image);
    ASSERT_NE(ave_rt, nullptr);
    EXPECT_TRUE(ave_rt->valid());

    auto* ave_img = age0::native_handle<ave0::Image>(image);
    ASSERT_NE(ave_img, nullptr);
    EXPECT_TRUE(ave_img->valid());

    age0::RenderTarget target(image);
    EXPECT_EQ(age0::native_handle<ave0::OffscreenTarget>(target), ave_rt);
    EXPECT_EQ(age0::native_handle<ave0::Swapchain>(target), nullptr);
}

TEST(Ave0FrameRecovery, ClassifyPresentResult) {
    using ave0::classify_present_result;
    const auto ok = classify_present_result(VK_SUCCESS, VK_SUCCESS);
    EXPECT_TRUE(ok.ok);
    EXPECT_FALSE(ok.swapchain_dirty);

    const auto sub_ok = classify_present_result(VK_SUBOPTIMAL_KHR, VK_SUCCESS);
    EXPECT_TRUE(sub_ok.ok);
    EXPECT_TRUE(sub_ok.swapchain_dirty);

    const auto ood = classify_present_result(VK_SUCCESS, VK_ERROR_OUT_OF_DATE_KHR);
    EXPECT_TRUE(ood.ok);
    EXPECT_TRUE(ood.swapchain_dirty);

    const auto sub_dev_lost = classify_present_result(VK_SUBOPTIMAL_KHR, VK_ERROR_DEVICE_LOST);
    EXPECT_FALSE(sub_dev_lost.ok);
    EXPECT_TRUE(sub_dev_lost.device_lost);
    EXPECT_TRUE(sub_dev_lost.sync_needs_recovery);

    const auto sub_surf_lost = classify_present_result(VK_SUBOPTIMAL_KHR, VK_ERROR_SURFACE_LOST_KHR);
    EXPECT_FALSE(sub_surf_lost.ok);
    EXPECT_TRUE(sub_surf_lost.surface_lost);
    EXPECT_TRUE(sub_surf_lost.sync_needs_recovery);
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

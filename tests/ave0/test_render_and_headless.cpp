#include <gtest/gtest.h>

#include <alib0/perf.h>
#include <ave0/ave0.h>

#include <iostream>
#include <limits>
#include <vector>

TEST(Ave0RenderLogic, SwapchainPolicySelection) {
    ave0::SwapchainPolicy policy;

    // Preferred format match
    const std::vector<VkSurfaceFormatKHR> fmts {
        { VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
        { VK_FORMAT_B8G8R8A8_SRGB,  VK_COLOR_SPACE_SRGB_NONLINEAR_KHR }
    };
    const auto chosen_fmt = policy.choose_format(fmts);
    EXPECT_EQ(chosen_fmt.format, VK_FORMAT_B8G8R8A8_SRGB);

    // Fallback to first when preferred absent
    const std::vector<VkSurfaceFormatKHR> fallback_fmts {
        { VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR }
    };
    EXPECT_EQ(policy.choose_format(fallback_fmts).format, VK_FORMAT_R8G8B8A8_UNORM);

    // Present mode fallback to FIFO
    const std::vector<VkPresentModeKHR> modes { VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_FIFO_KHR };
    EXPECT_EQ(policy.choose_present_mode(modes), VK_PRESENT_MODE_FIFO_KHR);

    const std::vector<VkPresentModeKHR> modes_mailbox { VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR };
    EXPECT_EQ(policy.choose_present_mode(modes_mailbox), VK_PRESENT_MODE_MAILBOX_KHR);

    // Extent clamping when currentExtent is UINT32_MAX
    VkSurfaceCapabilitiesKHR caps {};
    caps.currentExtent  = { std::numeric_limits<ave0::u32>::max(), std::numeric_limits<ave0::u32>::max() };
    caps.minImageExtent = { 320, 240 };
    caps.maxImageExtent = { 1920, 1080 };
    caps.minImageCount  = 2;
    caps.maxImageCount  = 4;

    const auto ext = policy.choose_extent(caps, { 4096, 100 });
    EXPECT_EQ(ext.width, 1920u);
    EXPECT_EQ(ext.height, 240u);
    EXPECT_EQ(policy.choose_image_count(caps), 3u);
}

TEST(Ave0RenderLogic, LinearBufferArenaAlignment) {
    EXPECT_EQ(ave0::align_up(0, 16), 0u);
    EXPECT_EQ(ave0::align_up(1, 16), 16u);
    EXPECT_EQ(ave0::align_up(16, 16), 16u);
    EXPECT_EQ(ave0::align_up(17, 64), 64u);

    auto dummy_buf = reinterpret_cast<VkBuffer>(static_cast<std::uintptr_t>(0x1000));
    ave0::LinearBufferArena unaligned(dummy_buf, 32, 3);
    ASSERT_EQ(unaligned.allocate(16, 16).value().offset, 16u);
    EXPECT_EQ(unaligned.used(), 29u);
    ave0::LinearBufferArena overflow(dummy_buf, 32, UINT64_MAX - 2);
    EXPECT_FALSE(overflow.allocate(1, 16));
    ave0::LinearBufferArena arena(dummy_buf, 256, 64);

    const auto s1 = arena.allocate(20, 16);
    ASSERT_TRUE(s1.has_value());
    EXPECT_EQ(s1->offset, 64u);
    EXPECT_EQ(s1->size, 20u);

    const auto s2 = arena.allocate(32, 64);
    ASSERT_TRUE(s2.has_value());
    EXPECT_EQ(s2->offset, 64u + 64u); // cursor 20 aligned up to 64
    EXPECT_EQ(s2->size, 32u);

    // Requesting more than remaining fails cleanly
    EXPECT_FALSE(arena.allocate(200, 16).has_value());

    arena.reset();
    EXPECT_EQ(arena.used(), 0u);
    EXPECT_EQ(arena.remaining(), 256u);
}

TEST(Ave0RenderLogic, PhysicalDeviceScoring) {
    ave0::PhysicalDeviceInfo discrete {};
    discrete.properties.deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    discrete.indices.graphics = 0;
    discrete.indices.present  = 0;
    discrete.supports_swapchain = true;
    discrete.supports_dynamic_rendering = true;

    ave0::PhysicalDeviceInfo integrated {};
    integrated.properties.deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    integrated.indices.graphics = 0;
    integrated.indices.present  = 0;
    integrated.supports_swapchain = true;

    EXPECT_GT(
        ave0::default_score_physical_device(discrete, true),
        ave0::default_score_physical_device(integrated, true)
    );

    // Missing swapchain when surface required -> score 0
    integrated.supports_swapchain = false;
    EXPECT_EQ(ave0::default_score_physical_device(integrated, true), 0u);
    // Headless mode does not require swapchain
    EXPECT_GT(ave0::default_score_physical_device(integrated, false), 0u);
}

TEST(Ave0VulkanHeadless, FullPipelineAndVmaUpload) {
    // Check if Vulkan ICD + physical device are available in this environment
    ave0::Context ctx;
    ave0::RenderProfile profile;
    ave0::Error err;
    ave0::Reporter rep(err);

    if (!profile.build_headless(&ctx, false, rep)) {
        // Inside isolated --read-only --network=none Docker without /dev/dri or ICD, skip gracefully
        GTEST_SKIP() << "Headless Vulkan unavailable in sandbox: "
                     << (err.records.empty() ? std::string_view("unknown") : std::string_view(err.records.back().message));
    }

    EXPECT_TRUE(profile.valid());
    EXPECT_TRUE(profile.headless());
    EXPECT_TRUE(profile.report().succeeded());
    EXPECT_EQ(profile.report().stage_status(ave0::StageId::CreateSurface), ave0::StageStatus::Skipped);
    EXPECT_EQ(profile.report().stage_status(ave0::StageId::CreateSwapchain), ave0::StageStatus::Skipped);
    EXPECT_EQ(profile.report().stage_status(ave0::StageId::CreateDevice), ave0::StageStatus::Succeeded);

    // Print RenderBuildReport table for diagnostic inspection
    std::cout << "\n" << profile.report().to_table().str() << "\n";

    // Upload a Prefab::cube vertex buffer to real GPU memory via VMA + UploadContext
    const auto cube = ave0::Prefab::cube(1.0f);
    const VkDeviceSize vb_size = static_cast<VkDeviceSize>(cube.vertices.size() * sizeof(ave0::Shape::Vertex));
    auto vb = ave0::Buffer::create_vertex(profile.device(), vb_size, rep);
    ASSERT_TRUE(vb.valid());
    EXPECT_FALSE(profile.upload_context().upload_buffer(cube.vertices.data(), vb_size, vb, 1));
    ASSERT_TRUE(profile.upload_context().upload_buffer(cube.vertices.data(), vb_size, vb, 0, rep));

    // Create a GPU texture + upload 4x4 RGBA pixels
    ave0::Image tex;
    ASSERT_TRUE(tex.create(profile.device(), ave0::ImageCreateInfo {
        .width  = 4,
        .height = 4,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .usage  = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT
    }, rep));
    std::vector<ave0::u8> pixels(4 * 4 * 4, 255);
    std::vector<ave0::u8> invalid_readback;
    EXPECT_FALSE(profile.upload_context().readback_image(tex, invalid_readback, 1));
    EXPECT_FALSE(profile.upload_context().upload_image(pixels.data(), pixels.size() - 1, tex));
    ASSERT_TRUE(profile.upload_context().upload_image(pixels.data(), pixels.size(), tex, rep));
    EXPECT_EQ(tex.layout(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    // Create Sampler, DescriptorSetLayout, QueryPool & run a real GPU timestamp query
    ave0::Sampler sampler;
    ASSERT_TRUE(sampler.create(profile.device(), {}, rep));

    ave0::DescriptorSetLayoutInfo dsl_info {
        ave0::DescriptorBinding::combined_image_sampler(0, VK_SHADER_STAGE_FRAGMENT_BIT)
    };
    ave0::DescriptorSetLayout dsl;
    ASSERT_TRUE(dsl.create(profile.device(), dsl_info, rep));
    const VkDescriptorSet dset = profile.descriptor_pool().allocate(dsl.handle(), rep);
    EXPECT_NE(dset, VK_NULL_HANDLE);

    ave0::QueryPool qp;
    ASSERT_TRUE(qp.create(profile.device(), 2, VK_QUERY_TYPE_TIMESTAMP, rep));
    ASSERT_TRUE(profile.upload_context().submit_immediate([&](VkCommandBuffer cmd) {
        qp.cmd_reset(cmd, 0, 2);
        qp.cmd_write_timestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0);
        qp.cmd_write_timestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 1);
    }, rep));
    const auto ts = qp.get_results(0, 2, rep);
    ASSERT_EQ(ts.size(), 2u);
    EXPECT_GE(ts[1], ts[0]);
}

TEST(Ave0RenderHeadless, WithProfileOffscreenRenderAndReadback) {
    for (const auto mode : { ave0::DynamicRenderingMode::Auto, ave0::DynamicRenderingMode::ForceLegacy }) {
        ave0::Context ctx;
        auto spec = ave0::WithProfile::offscreen(16, 16, ave0::Format::R8G8B8A8Unorm, &ctx);
        spec.device.rendering_mode = mode;

        ave0::RenderProfile profile;
        alib0::Error err;
        alib0::Reporter rep(err);
        if (!profile.build(spec, rep)) {
            GTEST_SKIP() << "Vulkan offscreen profile build skipped (no GPU driver in environment)";
        }

        ASSERT_TRUE(profile.headless());
        ASSERT_TRUE(profile.has_offscreen_target());
        EXPECT_EQ(profile.offscreen_target().extent().width, 16u);
        EXPECT_EQ(profile.offscreen_target().extent().height, 16u);
        EXPECT_TRUE(profile.offscreen_target().has_depth());

        ave0::Renderer renderer(profile);
        ASSERT_TRUE(renderer.render_offscreen(
            1.0f, 0.5f, 0.25f, 1.0f,
            [](ave0::OffscreenRecorder& rec) {
                EXPECT_TRUE(rec.valid());
            },
            rep
        ));

        std::vector<ave0::u8> pixels;
        ASSERT_TRUE(profile.upload_context().readback_image(
            profile.offscreen_target().color_image(), pixels, 4, rep
        ));
        ASSERT_EQ(pixels.size(), 16u * 16u * 4u);
        // Verify first & last pixel RGBA cleared values on real GPU
        EXPECT_NEAR(pixels[0], 255, 2);
        EXPECT_NEAR(pixels[1], 128, 2);
        EXPECT_NEAR(pixels[2], 64, 2);
        EXPECT_EQ(pixels[3], 255);
        const ave0::usize last = pixels.size() - 4;
        EXPECT_NEAR(pixels[last + 0], 255, 2);
        EXPECT_NEAR(pixels[last + 1], 128, 2);
        EXPECT_NEAR(pixels[last + 2], 64, 2);
        EXPECT_EQ(pixels[last + 3], 255);

        // Test GPU Image::to_pixels -> Pixels::save(PNG/TGA/JPG) -> Pixels::load round-trip
        auto cpu_pixels = profile.offscreen_target().color_image().to_pixels(profile.upload_context(), rep);
        ASSERT_TRUE(cpu_pixels.valid());
        EXPECT_EQ(cpu_pixels.width(), 16u);
        EXPECT_EQ(cpu_pixels.height(), 16u);
        EXPECT_EQ(cpu_pixels.channels(), 4u);
        EXPECT_NEAR(static_cast<int>(cpu_pixels[0][0].r), 255, 2);
        EXPECT_NEAR(static_cast<int>(cpu_pixels[15][15].g), 128, 2);

        for (const auto fmt : { ave0::ImageFileFormat::Png, ave0::ImageFileFormat::Tga, ave0::ImageFileFormat::Bmp }) {
            auto mem_io = alib0::IOContext::from_memory(std::pmr::vector<std::byte>{});
            ASSERT_TRUE(profile.offscreen_target().color_image().save(profile.upload_context(), mem_io, fmt, 90, rep));
            auto encoded = mem_io.get();
            ASSERT_TRUE(encoded.has_value());
            ASSERT_FALSE(encoded->empty());

            auto decoded = ave0::Pixels::load(
                alib0::IOContext::from_memory_view(std::span<const std::byte>(*encoded)),
                4, rep
            );
            ASSERT_TRUE(decoded.valid());
            EXPECT_EQ(decoded.width(), 16u);
            EXPECT_EQ(decoded.height(), 16u);
            EXPECT_NEAR(static_cast<int>(decoded[0][0].r), 255, 2);
            EXPECT_NEAR(static_cast<int>(decoded[0][0].g), 128, 2);
            EXPECT_NEAR(static_cast<int>(decoded[0][0].b), 64, 2);
        }
    }
}

TEST(Ave0RenderHeadless, PartialClearAndSampledImageCopy) {
    for (const auto mode : { ave0::DynamicRenderingMode::Auto, ave0::DynamicRenderingMode::ForceLegacy }) {
        SCOPED_TRACE(static_cast<int>(mode));
        ave0::Context ctx;
        auto spec = ave0::WithProfile::offscreen(16, 16, ave0::Format::R8G8B8A8Unorm, &ctx);
        spec.device.rendering_mode = mode;
        spec.target.enable_depth = false;
        ave0::RenderProfile profile;
        alib0::Error err;
        const bool built = profile.build(spec, err);
        if (!built && mode == ave0::DynamicRenderingMode::Auto) {
            GTEST_SKIP() << "Vulkan offscreen profile unavailable";
        }
        ASSERT_TRUE(built);

        auto& target = profile.offscreen_target();
        auto& src = target.color_image();
        const auto& upload = profile.upload_context();
        using ave0::ImageUsage;
        ave0::Image snapshot;
        ASSERT_TRUE(snapshot.create(profile.device(), {
            .width = 16, .height = 16, .format = ave0::Format::R8G8B8A8Unorm,
            .usage = ImageUsage::Sampled | ImageUsage::TransferSrc | ImageUsage::TransferDst
        }, err));

        alib0::Error rejected;
        EXPECT_FALSE(upload.copy_sampled_image(src, snapshot, rejected));
        EXPECT_TRUE(rejected.has_error());
        EXPECT_EQ(snapshot.layout(), VK_IMAGE_LAYOUT_UNDEFINED);

        ASSERT_TRUE(upload.submit_immediate([&](VkCommandBuffer cmd) {
            target.begin(cmd, 1.f, 0.f, 0.f);
            target.end(cmd);
        }, err));
        EXPECT_FALSE(upload.copy_sampled_image(src, src));
        ASSERT_TRUE(upload.copy_sampled_image(src, snapshot, err));
        const auto first = snapshot.to_pixels(upload, err);
        ASSERT_TRUE(first.valid());
        EXPECT_EQ(first[3][4].r, 255);
        EXPECT_EQ(first[3][4].g, 0);

        ASSERT_TRUE(upload.submit_immediate([&](VkCommandBuffer cmd) {
            target.begin(cmd, 0.f, 0.f, 0.f, 1.f, 1.f, 0, true);
            const ave0::GraphicsContext graphics(profile.device(), cmd);
            const auto timing = alib0::bench("GraphicsContext viewport + scissor", 128, 3, [&] {
                graphics.set_viewport(target.extent());
                graphics.set_scissor({{0, 0}, {1, 1}});
            }, 0).calculate();
            std::printf("[Bench] viewport + scissor: %.6f ms\n", timing.global_aver);

            // Attachment clears use their own rectangles, independent of the 1x1 scissor.
            const VkClearRect areas[] { {{{2, 3}, {4, 5}}, 0, 1}, {{{12, 12}, {2, 2}}, 0, 1} };
            graphics.clear_color_attachment({}, {0.f, 0.f, 1.f, 1.f});
            graphics.clear_color_attachment(areas, {0.f, 1.f, 0.f, 1.f});
            target.end(cmd);
        }, err));
        ASSERT_TRUE(upload.copy_sampled_image(src, snapshot, err));
        EXPECT_EQ(src.layout(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        EXPECT_EQ(snapshot.layout(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        const auto second = snapshot.to_pixels(upload, err);
        ASSERT_TRUE(second.valid());
        for (ave0::u32 x = 0; x < 16; ++x) {
            for (ave0::u32 y = 0; y < 16; ++y) {
                const bool green = (x >= 2 && x < 6 && y >= 3 && y < 8) ||
                                   (x >= 12 && x < 14 && y >= 12 && y < 14);
                const auto pixel = second[x][y];
                ASSERT_EQ(pixel.r, green ? 0 : 255) << x << ", " << y;
                ASSERT_EQ(pixel.g, green ? 255 : 0) << x << ", " << y;
                ASSERT_EQ(pixel.b, 0);
                ASSERT_EQ(pixel.a, 255);
            }
        }
    }
}

TEST(Ave0Image, PixelsChannelsAndSubscriptAccess) {
    // 1 / 2 / 3 / 4 channel subscript safety & conversion
    auto p1 = ave0::Pixels::create(4, 4, 1);
    p1[2][3].r = 200;
    p1[2][3].g = 99; // safe no-op on 1-channel image
    EXPECT_EQ(static_cast<ave0::u8>(p1[2][3].r), 200u);
    EXPECT_EQ(static_cast<ave0::u8>(p1[2][3].g), 0u);
    EXPECT_EQ(static_cast<ave0::u8>(p1[2][3].a), 255u);

    auto p3 = ave0::Pixels::create(8, 6, 3);
    p3[5][4].set(10, 20, 30);
    EXPECT_EQ(static_cast<ave0::u8>(p3[5][4].r), 10u);
    EXPECT_EQ(static_cast<ave0::u8>(p3[5][4].g), 20u);
    EXPECT_EQ(static_cast<ave0::u8>(p3[5][4].b), 30u);
    EXPECT_EQ(static_cast<ave0::u8>(p3[5][4].a), 255u);

    auto p4 = p3.convert_channels(4);
    EXPECT_EQ(p4.channels(), 4u);
    EXPECT_EQ(static_cast<ave0::u8>(p4[5][4].r), 10u);
    EXPECT_EQ(static_cast<ave0::u8>(p4[5][4].g), 20u);
    EXPECT_EQ(static_cast<ave0::u8>(p4[5][4].b), 30u);
    EXPECT_EQ(static_cast<ave0::u8>(p4[5][4].a), 255u);

    // JPG encode test
    auto jpg_io = alib0::IOContext::from_memory(std::pmr::vector<std::byte>{});
    ASSERT_TRUE(p3.save(jpg_io, ave0::ImageFileFormat::Jpg, 92));
    auto jpg_bytes = jpg_io.get();
    ASSERT_TRUE(jpg_bytes.has_value());
    EXPECT_GT(jpg_bytes->size(), 32u);
}

TEST(Ave0Image, CanvasInfiniteChunksFullClipAndBudget) {
    ave0::Canvas canvas(ave0::CanvasConfig {
        .chunk_size = 64,
        .channels = 4,
        .fill_color = { 10, 20, 30, 255 },
        .max_chunks = 64,
        .max_export_bytes = 16ULL * 1024ULL * 1024ULL
    });

    // 1. 读未分配坐标不分配 chunk，返回 fill_color
    EXPECT_EQ(canvas.chunk_count(), 0u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[-1000][-500].r), 10u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[-1000][-500].g), 20u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[-1000][-500].b), 30u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[-1000][-500].a), 255u);
    EXPECT_EQ(canvas.chunk_count(), 0u);

    // 2. 在负坐标 (-10,-10) 与远处正坐标 (+500,+200) 各画 4x4 块，验证 Full vs Clip
    ASSERT_TRUE(canvas.fill_rect(-10, -10, 4, 4, 255, 0, 0, 255));
    ASSERT_TRUE(canvas.fill_rect(500, 200, 4, 4, 0, 0, 255, 255));
    EXPECT_EQ(canvas.chunk_count(), 2u);
    EXPECT_EQ(canvas.pixel_count(), 32u);

    const auto ext_full = canvas.estimate_extent(ave0::SaveOption::Full);
    EXPECT_EQ(ext_full.width, 514u);
    EXPECT_EQ(ext_full.height, 214u);
    EXPECT_EQ(canvas.estimate_size(ave0::SaveOption::Full), 514ULL * 214ULL * 4ULL);

    const auto ext_clip = canvas.estimate_extent(ave0::SaveOption::Clip);
    EXPECT_EQ(ext_clip.width, 8u);
    EXPECT_EQ(ext_clip.height, 8u);
    EXPECT_EQ(canvas.estimate_size(ave0::SaveOption::Clip), 8ULL * 8ULL * 4ULL);

    // 3. 验证 Full 导出：中间空白填 fill_color，两端颜色精确
    const auto full_img = canvas.to_pixels(ave0::SaveOption::Full);
    ASSERT_EQ(full_img.width(), 514u);
    ASSERT_EQ(full_img.height(), 214u);
    EXPECT_EQ(static_cast<ave0::u8>(full_img[0][0].r), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(full_img[0][0].b), 0u);
    EXPECT_EQ(static_cast<ave0::u8>(full_img[200][100].r), 10u); // 中间空白 = fill_color
    EXPECT_EQ(static_cast<ave0::u8>(full_img[200][100].g), 20u);
    EXPECT_EQ(static_cast<ave0::u8>(full_img[513][213].b), 255u);

    // 4. 验证 Clip 导出：8x8 紧凑拼合（左上红、右下蓝、其余为 fill_color）
    const auto clip_img = canvas.to_pixels(ave0::SaveOption::Clip);
    ASSERT_EQ(clip_img.width(), 8u);
    ASSERT_EQ(clip_img.height(), 8u);
    EXPECT_EQ(static_cast<ave0::u8>(clip_img[0][0].r), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(clip_img[3][3].r), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(clip_img[7][0].r), 10u);  // 右上空白 = fill_color
    EXPECT_EQ(static_cast<ave0::u8>(clip_img[4][4].b), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(clip_img[7][7].b), 255u);

    // 5. PNG 编码往返校验
    auto png_io = alib0::IOContext::from_memory(std::pmr::vector<std::byte>{});
    ASSERT_TRUE(canvas.save(png_io, ave0::ImageFileFormat::Png, ave0::SaveOption::Clip));
    auto png_bytes = png_io.get();
    ASSERT_TRUE(png_bytes.has_value());
    auto decoded = ave0::Pixels::load(alib0::IOContext::from_memory_view(*png_bytes), 4);
    ASSERT_EQ(decoded.width(), 8u);
    ASSERT_EQ(decoded.height(), 8u);
    EXPECT_EQ(static_cast<ave0::u8>(decoded[0][0].r), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(decoded[7][7].b), 255u);

    // 6. 跨 chunk 贴图 blit + set_view + 超出 max_export_bytes 安全拒绝
    auto patch = ave0::Pixels::create(10, 10, 4);
    patch.fill(0, 255, 0, 255);
    ASSERT_TRUE(canvas.blit(-5, -5, patch)); // 跨越 (-1,-1), (0,-1), (-1,0), (0,0) 四个 chunk
    EXPECT_EQ(static_cast<ave0::u8>(canvas[-1][-1].g), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[0][0].g), 255u);

    canvas.set_view(-2, -2, 4, 4);
    const auto view_img = canvas.to_pixels(ave0::SaveOption::Full);
    ASSERT_EQ(view_img.width(), 4u);
    ASSERT_EQ(view_img.height(), 4u);
    EXPECT_EQ(static_cast<ave0::u8>(view_img[2][2].g), 255u);
    canvas.reset_view();

    // 修改 fill_color 后 Full 导出应反映新背景色
    canvas.set_fill_color(99, 88, 77, 255);
    const auto recolored = canvas.to_pixels(ave0::SaveOption::Full);
    EXPECT_EQ(static_cast<ave0::u8>(recolored[200][100].r), 99u);

    // 超出导出字节上限被安全拒绝
    canvas.set_max_export_bytes(1024);
    alib0::Error err;
    const auto rejected = canvas.to_pixels(ave0::SaveOption::Full, alib0::Reporter(err));
    EXPECT_TRUE(rejected.empty());
    EXPECT_FALSE(err.empty());

    // 7. 性能基准测试（alib0/perf.h）
    auto sprite = ave0::Pixels::create(128, 128, 4);
    sprite.fill(120, 180, 240, 255);
    auto b_blit = alib0::bench("Canvas::blit 128x128 + Full", 40, 3, [&]() {
        ave0::Canvas c;
        (void)c.blit(-64, -64, sprite);
        auto out = c.to_pixels(ave0::SaveOption::Full);
        alib0::do_not_optimize(out.byte_size());
    }, 5);
    EXPECT_GT(b_blit.calculate().times, 0u);
    std::printf("\n[Bench] Canvas blit 128x128 + to_pixels(Full): %.4f ms\n",
                b_blit.calculate().global_aver);
}

TEST(Ave0Image, StrokesPainterPrimitivesBlendAndObserverClosureFill) {
    using namespace ave0::strokes;

    ave0::Canvas canvas(ave0::CanvasConfig {
        .chunk_size = 64,
        .channels = 4,
        .fill_color = { 0, 0, 0, 0 }
    });
    Painter painter(canvas);
    EXPECT_TRUE(painter.valid());

    // 1. 画一个缺底边的 U 形开口框 [-20..20] x [-20..20]
    painter.set_brush({ .color = Color::Red(), .radius = 0, .shape = BrushShape::Circle });
    painter.line(-20, -20, 20, -20);  // top
    painter.line(-20, -20, -20, 20);  // left
    painter.line(20, -20, 20, 20);    // right
    EXPECT_GT(painter.observed_dirty_events(), 0u);

    // 开口区域 flood_fill：必须安全返回 Unclosed 且零污染
    const auto r_open1 = painter.flood_fill(0, 0, Color::Blue());
    EXPECT_EQ(r_open1.status, FillStatus::Unclosed);
    EXPECT_EQ(r_open1.pixels_filled, 0u);
    EXPECT_FALSE(r_open1.cache_hit);
    EXPECT_FALSE(canvas.has_pixel(0, 0));
    EXPECT_GT(painter.cached_unclosed_entries(), 0u);

    // 再次对同一未封闭点调用：直接命中 Observer 闭包缓存 O(1) 返回
    const auto r_open2 = painter.flood_fill(0, 0, Color::Blue());
    EXPECT_EQ(r_open2.status, FillStatus::Unclosed);
    EXPECT_TRUE(r_open2.cache_hit);

    // 2. 补齐底边形成闭包：Observer 自动失效缓存，随后 flood_fill 精确填满内部 39x39 = 1521 像素
    painter.line(-20, 20, 20, 20);
    EXPECT_EQ(painter.cached_unclosed_entries(), 0u);

    const auto r_closed = painter.flood_fill(0, 0, Color::Blue());
    EXPECT_EQ(r_closed.status, FillStatus::Filled);
    EXPECT_EQ(r_closed.pixels_filled, 39u * 39u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[0][0].b), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[-19][-19].b), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[19][19].b), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[-20][-20].r), 255u); // 边框完好

    // 3. 对贴着画布边界的实心颜色块做 flood_fill（目标色 != 画布背景色，不应误判为逃逸）
    const auto r_recolor = painter.flood_fill(0, 0, Color::Green());
    EXPECT_EQ(r_recolor.status, FillStatus::Filled);
    EXPECT_EQ(r_recolor.pixels_filled, 39u * 39u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[0][0].g), 255u);

    // 4. 笔刷形状、混合模式、圆/椭圆/贝塞尔/填充多边形
    painter.set_brush({ .color = Color { 255, 0, 0, 128 }, .radius = 3, .shape = BrushShape::SoftCircle, .blend = BlendMode::AlphaOver });
    painter.stamp(0, 0);
    EXPECT_GT(static_cast<ave0::u8>(canvas[0][0].r), 50u);
    EXPECT_GT(static_cast<ave0::u8>(canvas[0][0].g), 50u);

    painter.set_brush({ .color = Color::Yellow(), .radius = 0, .blend = BlendMode::Replace });
    painter.circle(80, 0, 10, true);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[80][0].r), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[80][0].g), 255u);
    painter.ellipse(120, 0, 12, 6, true);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[120][0].r), 255u);
    painter.quadratic_bezier({ 0, 40 }, { 20, 60 }, { 40, 40 });
    painter.cubic_bezier({ 0, 70 }, { 10, 90 }, { 30, 50 }, { 40, 70 });
    const ave0::ivec2 tri[3] { { 60, 40 }, { 80, 70 }, { 40, 70 } };
    painter.polygon(tri, true);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[60][60].r), 255u);

    // 5. Canvas 先于 Painter 析构时安全解绑，无悬垂访问
    {
        std::optional<ave0::Canvas> tmp_canvas;
        tmp_canvas.emplace();
        Painter tmp_painter(*tmp_canvas);
        EXPECT_TRUE(tmp_painter.valid());
        tmp_canvas.reset();
        EXPECT_FALSE(tmp_painter.valid());
        const auto detached = tmp_painter.flood_fill(0, 0, Color::White());
        EXPECT_EQ(detached.status, FillStatus::Detached);
    }

    // 6. 性能基准测试（128x128 闭区域扫描线填充）
    ave0::Canvas bench_canvas;
    Painter bench_painter(bench_canvas);
    bench_painter.set_brush({ .color = Color::White(), .radius = 0 });
    bench_painter.rect(-64, -64, 128, 128, false);
    bool toggle = false;
    auto b_fill = alib0::bench("Painter::flood_fill 126x126", 40, 3, [&]() {
        toggle = !toggle;
        auto r = bench_painter.flood_fill(0, 0, toggle ? Color::Blue() : Color::Cyan());
        alib0::do_not_optimize(r.pixels_filled);
    }, 5);
    EXPECT_GT(b_fill.calculate().times, 0u);
    std::printf("\n[Bench] Painter::flood_fill 126x126 (15876 px): %.4f ms\n",
                b_fill.calculate().global_aver);
}

TEST(Ave0Image, StrokesUvMappingAndGpuBridge) {
    using namespace ave0::strokes;

    // 2x2 四色棋盘纹理：左上红、右上绿、左下蓝、右下黄
    auto tex = ave0::Pixels::create(2, 2, 4);
    tex[0][0].set(255, 0, 0, 255);
    tex[1][0].set(0, 255, 0, 255);
    tex[0][1].set(0, 0, 255, 255);
    tex[1][1].set(255, 255, 0, 255);

    ave0::Canvas canvas;
    Painter painter(canvas);

    // 1. Nearest 缩放 2x2 -> 4x4
    painter.blit_rect(0, 0, 4, 4, tex, { 0.0f, 0.0f }, { 1.0f, 1.0f },
        SampleOptions { .filter = FilterMode::Nearest, .blend = BlendMode::Replace });
    EXPECT_EQ(static_cast<ave0::u8>(canvas[0][0].r), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[3][0].g), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[0][3].b), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[3][3].r), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[3][3].g), 255u);

    // 2. Repeat 平铺（uv_max = 2x2）
    painter.blit_rect(10, 0, 4, 4, tex, { 0.0f, 0.0f }, { 2.0f, 2.0f },
        SampleOptions { .filter = FilterMode::Nearest, .wrap_u = WrapMode::Repeat, .wrap_v = WrapMode::Repeat, .blend = BlendMode::Replace });
    EXPECT_EQ(static_cast<ave0::u8>(canvas[10][0].r), 255u); // (0,0) 红
    EXPECT_EQ(static_cast<ave0::u8>(canvas[12][0].r), 255u); // 重复平铺起点再现红
    EXPECT_EQ(static_cast<ave0::u8>(canvas[13][0].g), 255u);

    // 3. Bilinear 旋转/菱形 UV 四边形（覆盖负坐标）
    painter.textured_quad(
        UvVertex { {   0.0f, -10.0f }, { 0.0f, 0.0f } },
        UvVertex { {  10.0f,   0.0f }, { 1.0f, 0.0f } },
        UvVertex { {   0.0f,  10.0f }, { 1.0f, 1.0f } },
        UvVertex { { -10.0f,   0.0f }, { 0.0f, 1.0f } },
        tex,
        SampleOptions { .filter = FilterMode::Bilinear, .blend = BlendMode::Replace }
    );
    // 中心 (0,0) 对应 uv=(0.5, 0.5)，四色双线性混合后 R/G/B 均 > 40
    EXPECT_GT(static_cast<ave0::u8>(canvas[0][0].r), 40u);
    EXPECT_GT(static_cast<ave0::u8>(canvas[0][0].g), 40u);
    EXPECT_GT(static_cast<ave0::u8>(canvas[0][0].b), 40u);

    // 4. GPU Vulkan Image -> Canvas / Painter 端到端桥接
    ave0::RenderProfile profile;
    ASSERT_TRUE(profile.build(ave0::WithProfile::offscreen(32, 32)));
    ASSERT_TRUE(profile.valid());

    ave0::Image gpu_tex = ave0::Image::from_pixels(
        profile.device(),
        profile.upload_context(),
        tex,
        ave0::Format::R8G8B8A8Unorm
    );
    ASSERT_TRUE(gpu_tex.valid());

    ave0::Canvas gpu_canvas;
    Painter gpu_painter(gpu_canvas);
    ASSERT_TRUE(ave0::blit_image_to_canvas(gpu_tex, profile.upload_context(), gpu_canvas, -2, -2));
    EXPECT_EQ(static_cast<ave0::u8>(gpu_canvas[-2][-2].r), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(gpu_canvas[-1][-2].g), 255u);

    ASSERT_TRUE(ave0::draw_image_to_painter(
        gpu_tex,
        profile.upload_context(),
        gpu_painter,
        20, 20, 8, 8,
        SampleOptions { .filter = FilterMode::Nearest, .blend = BlendMode::Replace }
    ));
    EXPECT_EQ(static_cast<ave0::u8>(gpu_canvas[20][20].r), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(gpu_canvas[27][20].g), 255u);
    EXPECT_EQ(static_cast<ave0::u8>(gpu_canvas[20][27].b), 255u);

    ASSERT_TRUE(ave0::draw_image_quad_to_painter(
        gpu_tex,
        profile.upload_context(),
        gpu_painter,
        UvVertex { { 40.0f, 40.0f }, { 0.0f, 0.0f } },
        UvVertex { { 56.0f, 42.0f }, { 1.0f, 0.0f } },
        UvVertex { { 54.0f, 56.0f }, { 1.0f, 1.0f } },
        UvVertex { { 38.0f, 54.0f }, { 0.0f, 1.0f } },
        SampleOptions { .filter = FilterMode::Bilinear, .blend = BlendMode::Replace }
    ));
    EXPECT_TRUE(gpu_canvas.has_pixel(47, 47));

    // 5. UV Quad 光栅化性能基准测试
    auto b_uv = alib0::bench("Painter::textured_quad 64x64 Bilinear", 40, 3, [&]() {
        ave0::Canvas c;
        Painter p(c);
        p.textured_quad(
            UvVertex { {  0.0f,  0.0f }, { 0.0f, 0.0f } },
            UvVertex { { 64.0f,  4.0f }, { 1.0f, 0.0f } },
            UvVertex { { 60.0f, 64.0f }, { 1.0f, 1.0f } },
            UvVertex { {  4.0f, 60.0f }, { 0.0f, 1.0f } },
            tex,
            SampleOptions { .filter = FilterMode::Bilinear, .blend = BlendMode::Replace }
        );
        alib0::do_not_optimize(c.pixel_count());
    }, 5);
    EXPECT_GT(b_uv.calculate().times, 0u);
    std::printf("\n[Bench] Painter::textured_quad 64x64 Bilinear: %.4f ms\n",
                b_uv.calculate().global_aver);
}

TEST(Ave0RenderHeadless, PainterBoundaryFloodFillOverGradientAndUnclosed) {
    using namespace ave0::strokes;

    ave0::Canvas canvas;
    Painter painter(canvas);

    // 1. 铺设大跨度渐变背景（普通单种子容差无法一次填满）
    for (ave0::i32 y = 0; y < 32; ++y) {
        const ave0::u8 v = static_cast<ave0::u8>(y * 7);
        (void)canvas.fill_rect(0, y, 32, 1, v, static_cast<ave0::u8>(255 - v), 80, 255);
    }

    // 2. 用纯白线框围住 [4..27] x [4..27]
    const Color border = Color::White();
    painter.set_brush(Brush { .color = border, .radius = 0, .blend = BlendMode::Replace });
    painter.rect(4, 4, 24, 24, false);

    FillOptions opts {};
    opts.require_closed = true;
    opts.boundary_color = border;
    opts.tolerance = 2;

    const Color fill_col { 50, 200, 255, 255 };
    const FillResult r = painter.flood_fill(15, 15, fill_col, opts);
    EXPECT_EQ(r.status, FillStatus::Filled);
    EXPECT_EQ(r.pixels_filled, 22u * 22u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[5][5].r), 50u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[26][26].b), 255u);
    // 边界线与框外像素未被污染
    EXPECT_EQ(static_cast<ave0::u8>(canvas[4][4].r), 255u);
    EXPECT_NE(static_cast<ave0::u8>(canvas[2][2].r), 50u);

    // 3. 框外区域未封闭：必须安全返回 Unclosed 且零污染
    const ave0::u8 before_r = static_cast<ave0::u8>(canvas[1][1].r);
    const FillResult open_r = painter.flood_fill(1, 1, Color::Red(), opts);
    EXPECT_EQ(open_r.status, FillStatus::Unclosed);
    EXPECT_EQ(open_r.pixels_filled, 0u);
    EXPECT_EQ(static_cast<ave0::u8>(canvas[1][1].r), before_r);
}

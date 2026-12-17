#include <ave0/ave0.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace {
    std::string find_test_font() {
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

TEST(Ave0Lifetime, ChildResourcesSafelyOutliveDeviceAndInstance) {
    ave0::RenderProfile prof;
    auto spec = ave0::ProfileSpec::headless_compute();
    alib0::Error err;
    if (!prof.build(spec, alib0::Reporter(err))) {
        GTEST_SKIP() << "Headless Vulkan unavailable in this environment";
    }

    // 创建子资源后，故意先销毁 RenderProfile（触发 Device / Instance 释放），验证 shared_ptr 依赖链保活
    ave0::Buffer buf;
    ave0::Image img;
    ave0::Sampler samp;
    ave0::DescriptorSetLayout dsl;

    ASSERT_TRUE(buf.create(prof.device(), ave0::BufferCreateInfo {
        .size = 256,
        .usage = ave0::BufferUsage::Vertex,
        .memory_usage = ave0::MemoryUsage::CpuToGpu,
        .persistent_map = true
    }));
    ASSERT_TRUE(img.create(prof.device(), ave0::ImageCreateInfo {
        .width = 32,
        .height = 32,
        .format = ave0::Format::R8Unorm,
        .usage = ave0::ImageUsage::Sampled
    }));
    ASSERT_TRUE(samp.create(prof.device(), ave0::SamplerCreateInfo {}));
    ave0::DescriptorSetLayoutInfo dsl_info;
    dsl_info.bindings = ave0::parse_descriptor_bindings(
        R"([["sampler", 0, "fragment"]])", VK_SHADER_STAGE_FRAGMENT_BIT);
    ASSERT_TRUE(dsl.create(prof.device(), dsl_info));

    ave0::UploadContext retained;
    ASSERT_TRUE(retained.create(prof.device()));
    auto vertex = ave0::Buffer::create_vertex(prof.device(), 16);
    // 先销毁父级 RenderProfile（Device + Instance 句柄被子资源的 shared_ptr<DeviceState> 延后释放）
    prof.destroy();
    EXPECT_FALSE(prof.valid());
    const float data[4] {};
    EXPECT_TRUE(retained.upload_buffer(data, sizeof(data), vertex));

    // 子资源仍可安全销毁，绝不触发 UAF 或 Vulkan 销毁顺序报错
    dsl.destroy();
    samp.destroy();
    img.destroy();
    buf.destroy();
}

TEST(Ave0Text, GlyphPoolEditableTextMappedSliceAndFourBackends) {
    const std::string font_path = find_test_font();
    if (font_path.empty()) {
        GTEST_SKIP() << "No system font found for Ave0Text test";
    }

    ave0::RenderProfile prof;
    auto spec = ave0::ProfileSpec::offscreen(256, 256);
    alib0::Error err;
    if (!prof.build(spec, alib0::Reporter(err))) {
        GTEST_SKIP() << "Headless Vulkan unavailable in this environment";
    }

    ave0::Context ctx;
    const auto interned_name = ctx.intern("runtime_font_alias");

    ave0::GlyphPool pool;
    ASSERT_TRUE(pool.init(prof, ave0::GlyphBackendKind::FastEdtSdf, alib0::Reporter(err)));
    ASSERT_TRUE(pool.add_font("default", alib0::load_entry(font_path, alib0::Reporter(err)), alib0::Reporter(err)));
    ASSERT_TRUE(pool.add_font(interned_name, alib0::load_entry(font_path, alib0::Reporter(err)).open(), alib0::Reporter(err)));

    auto text = pool.load("中文Ab", ave0::TextStyle {
        .font_size = 32.0f,
        .font_name = "default",
        .color = { 1.0f, 1.0f, 1.0f, 1.0f }
    });
    ASSERT_EQ(text.size(), 4u); // 2 个中文 + 2 个 ASCII = 4 个 char32_t

    // 逐字编辑：支持单字 UTF-8 / char32_t / ASCII + 颜色/斜体/旋转/字号/间距
    text[0].data = "字";
    EXPECT_EQ(static_cast<char32_t>(text[0].data), U'字');
    text[1].color = glm::vec4(1.0f, 0.2f, 0.3f, 1.0f);
    text[1].italic = 0.25f;
    text[2].rotation = 30.0f;
    text[2].size = 48.0f;
    text[3].padding = 8.0f;
    text.set_position({ 10.0f, 50.0f });

    ave0::MappedLinearArena arena;
    ASSERT_TRUE(arena.create(prof.device(), 64u * sizeof(ave0::DefaultGlyphInstance)));

    // 依次切换全部 4 种后端并验证 MappedSlice::as<DefaultGlyphInstance>() 写出
    const ave0::GlyphBackendKind kinds[] = {
        ave0::GlyphBackendKind::BitmapAtlas,
        ave0::GlyphBackendKind::FreeTypeSdf,
        ave0::GlyphBackendKind::FastEdtSdf,
        ave0::GlyphBackendKind::GpuVectorCurves
    };
    for (auto k : kinds) {
        ASSERT_TRUE(pool.switch_backend(k, alib0::Reporter(err)));
        pool.begin_frame();
        ave0::TextBatch batch;
        batch.push(text);
        pool.flush_uploads();
        ASSERT_GT(batch.instance_count(), 0u);

        arena.reset();
        auto slice = batch.upload(arena);
        ASSERT_TRUE(slice.valid());
        auto span = slice.as<ave0::DefaultGlyphInstance>();
        ASSERT_EQ(span.size(), batch.instance_count());
        EXPECT_FLOAT_EQ(span[1].italic_shear, 0.25f);
        EXPECT_FLOAT_EQ(span[1].color.r, 1.0f);
    }
}

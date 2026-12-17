#include <age0/age0.h>
#include <age0/lua_resources.h>
#include <alib0/perf.h>
#include <gtest/gtest.h>
#include <filesystem>
#include <fstream>
#include <random>

namespace {
    using namespace age0;
    static_assert(sizeof(MeshId) == 8 && !std::is_convertible_v<MeshId, TextureId>);
    static_assert(!std::is_convertible_v<MaterialId, MeshId>);

    TEST(Age0Resources, MaterialSnapshotsLuaAndContextIsolation) {
        Context ctx, other;
        ASSERT_TRUE(ctx.create({.headless = true}));
        ASSERT_TRUE(other.create({.headless = true}));
        auto id = ctx.register_material({.name = "wood", .base_color = Color::red()});
        ASSERT_NE(id, kInvalidMaterialId);
        ASSERT_NE(other.register_material({.name = "wood"}), id);
        EXPECT_FALSE(other.unload_material(id));
        auto first = ctx.material_snapshot(id);
        ASSERT_TRUE(first);
        alib0::lua::State lua(alib0::lua::Lib::Safe);
        bind_lua_resources(lua, ctx);
        EXPECT_TRUE(lua.exec<bool>(R"(
            held = age0_find_resource("material", "wood")
            return age0_resource_valid(held) and not age0_resource_valid("mesh:bogus")
                and age0_find_resource("mesh", "wood") == nil
        )").value_or(false));
        ASSERT_TRUE(ctx.reload_material(id, {.name = "ignored", .base_color = Color::blue()}));
        EXPECT_EQ(first->base_color.r, 1.f);
        EXPECT_EQ(ctx.material_snapshot(id)->base_color.b, 1.f);
        EXPECT_EQ(ctx.find_material("wood"), id);
        EXPECT_TRUE(lua.exec<bool>("return age0_resource_valid(held)").value_or(false));
        ASSERT_TRUE(ctx.unload_material(id));
        EXPECT_FALSE(ctx.unload_material(id));
        auto next = ctx.register_material({.name = "wood"});
        ASSERT_NE(next, id);
        EXPECT_FALSE(ctx.material_snapshot(id));
        EXPECT_FALSE(ctx.reload_material(id, {}));
        EXPECT_TRUE(lua.exec<bool>(R"(
            current = age0_find_resource("material", "wood")
            return not age0_resource_valid(held) and age0_resource_valid(current)
        )").value_or(false));
        auto bench = alib0::bench("AGE0 material snapshot", 10000, 5, [&] {
            alib0::do_not_optimize(ctx.material_snapshot(next).get());
        }, 10);
        std::puts(std::format("{}", bench).c_str());
        ctx.destroy();
        EXPECT_TRUE(lua.exec<bool>("return not age0_resource_valid(current)").value_or(false));
    }

    TEST(Age0Resources, TextureReloadDuringRecordingAndAsyncUpload) {
        Context ctx;
        Error err;
        ASSERT_TRUE(ctx.create({.headless = true, .staging_chunk_bytes = 65537, .staging_grow_chunk_threshold = 0}, err));
        RenderImage image;
        ASSERT_TRUE(image.create(ctx, {.width = 64, .height = 64, .format = ImageFormat::RGBA8Unorm}, err));
        RenderTarget target(image);
        target.set_lighting_mode(LightingMode::Unlit);
        target.set_view_projection(mat4(1.f));
        // 1x1 无压缩 BGR TGA，解码在后台完成。
        std::vector<u8> tga {0,0,2, 0,0,0,0,0, 0,0,0,0, 1,0,1,0,24,0, 0,0,255};
        auto pending = ctx.load_texture_async("paint", tga);
        auto mesh = ctx.upload_mesh_async(MeshData::cube(1.f, "box")).get();
        auto tex = pending.get();
        ASSERT_NE(mesh, kInvalidMeshId);
        ASSERT_NE(tex, kInvalidTextureId);
        ASSERT_EQ(ctx.find_texture("paint"), tex);
        EXPECT_EQ(ctx.texture_info(tex).width, 1u);
        EXPECT_FALSE(ctx.reload_texture(tex, {"", 2, 2, {1}}));
        EXPECT_FALSE(ctx.reload_mesh(mesh, {}));
        EXPECT_EQ(ctx.mesh_info(mesh).index_count, 36u);
        auto material = ctx.register_material({.name = "surface", .albedo_texture = tex});
        Scene scene;
        ASSERT_TRUE(scene.create(ctx));
        auto e = scene.create_entity();
        (void)scene.add<Transform>(e);
        auto r = scene.add<Renderable>(e);
        r->mesh = mesh;
        r->material = material;
        scene.update_hierarchy();
        for (int frame = 0; frame < 3; ++frame) {
            ASSERT_TRUE(target.begin_frame(Color::black(), err));
            target.draw(scene);
            ASSERT_EQ(target.frame_drawn_count(), 1u);
            if (frame == 0) {
                ASSERT_TRUE(ctx.reload_texture(tex, {"new", 1, 1, {0,0,255,255}}, err));
                ASSERT_TRUE(ctx.reload_mesh(mesh, MeshData::cube(1.2f), err));
                EXPECT_EQ(ctx.find_mesh("box"), mesh);
                EXPECT_EQ(ctx.find_texture("paint"), tex);
                ASSERT_TRUE(ctx.set_shader_resolver(kBuiltinObjectShaderId, {}, err));
            } else if (frame == 1) {
                ASSERT_TRUE(ctx.reload_material(material, {.base_color = Color::green()}));
                ASSERT_TRUE(ctx.unload_texture(tex));
            } else {
                ASSERT_TRUE(ctx.unload_mesh(mesh));
                EXPECT_FALSE(ctx.mesh_info(mesh).valid);
                target.draw(scene);
                EXPECT_EQ(target.frame_drawn_count(), 1u);
            }
            ASSERT_TRUE(target.end_frame(err));
            std::vector<u8> pixels;
            ASSERT_TRUE(image.readback_rgba8(pixels, err));
            const auto* center = pixels.data() + (32 * 64 + 32) * 4;
            const int channel = frame == 0 ? 0 : frame == 1 ? 2 : 1;
            EXPECT_GT(center[channel], 100) << frame;
            EXPECT_LT(center[(channel + 1) % 3], 10) << frame;
            EXPECT_LT(center[(channel + 2) % 3], 10) << frame;
        }
        const auto before = ctx.staging_stats();
        TextureData large {"wide", 257, 140, std::vector<u8>(257 * 140 * 4, 255)};
        const auto wide = ctx.register_texture(large);
        ASSERT_NE(wide, kInvalidTextureId);
        EXPECT_EQ(ctx.staging_stats().total_chunks - before.total_chunks, 3u);
        EXPECT_EQ(ctx.register_texture(large, err, NameConflictPolicy::ReuseExisting), wide);
        EXPECT_EQ(ctx.staging_stats().total_uploads - before.total_uploads, 1u);
        auto next = ctx.register_texture({"paint", 1, 1, {255,255,255,255}});
        ASSERT_NE(next, kInvalidTextureId);
        EXPECT_NE(next, tex);
        EXPECT_EQ(ctx.load_texture_async("stale", tga, tex).get(), kInvalidTextureId);
        EXPECT_TRUE(ctx.texture_info(next).valid);
        EXPECT_EQ(ctx.load_texture_async("broken", {1,2,3}).get(), kInvalidTextureId);

        // xmake run 与直接启动测试的工作目录不同，使用本次测试独占的文件。
        const auto path = std::filesystem::temp_directory_path() /
            std::format("age0-{:x}.tga", std::random_device{}());
        std::ofstream out(path, std::ios::binary | std::ios::noreplace);
        ASSERT_TRUE(out);
        struct TempFile {
            std::filesystem::path path;
            ~TempFile() {
                std::error_code ec;
                std::filesystem::remove(path, ec);
            }
        } temp {path};
        out.write(reinterpret_cast<const char*>(tga.data()), tga.size());
        out.close();
        ASSERT_TRUE(out);
        const auto file = ctx.load_texture_file_async("wood", path.string(), {}, false).get();
        ASSERT_TRUE(ctx.texture_info(file).valid);
        EXPECT_FALSE(ctx.texture_info(file).srgb);
        EXPECT_FALSE(ctx.unload_mesh(mesh));
    }
}

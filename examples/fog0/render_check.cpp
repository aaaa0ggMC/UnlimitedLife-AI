#include "fog_types.h"

#include <alib0/ecs.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fog0 {

namespace {

    void require_ok(bool cond, std::string_view msg) {
        if (!cond) throw std::runtime_error(std::string(msg));
    }

    struct TransformComp {
        ave0::vec3 pos { 0.0f };
        ave0::vec3 scale { 1.0f };
        ave0::f32 yaw_deg { 0.0f };
    };

    struct MaterialComp {
        ave0::vec3 color { 0.8f };
        ave0::f32 emission { 0.0f };
        ave0::f32 specular { 0.35f };
        ave0::f32 shininess { 32.0f };
        bool is_sphere { false };
    };

    bool write_tga_rgba(std::string_view path, ave0::u32 w, ave0::u32 h, const ave0::u8* rgba) {
        std::ofstream ofs(std::string(path), std::ios::binary);
        if (!ofs.is_open()) return false;
        std::array<ave0::u8, 18> header {};
        header[2]  = 2; // uncompressed true-color
        header[12] = static_cast<ave0::u8>(w & 0xFF);
        header[13] = static_cast<ave0::u8>((w >> 8) & 0xFF);
        header[14] = static_cast<ave0::u8>(h & 0xFF);
        header[15] = static_cast<ave0::u8>((h >> 8) & 0xFF);
        header[16] = 32;   // 32-bit BGRA
        header[17] = 0x28; // top-left origin + 8-bit alpha
        ofs.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));

        std::vector<ave0::u8> bgra(ave0::usize(w) * h * 4);
        for (ave0::usize i = 0; i < ave0::usize(w) * h; ++i) {
            bgra[i * 4 + 0] = rgba[i * 4 + 2];
            bgra[i * 4 + 1] = rgba[i * 4 + 1];
            bgra[i * 4 + 2] = rgba[i * 4 + 0];
            bgra[i * 4 + 3] = rgba[i * 4 + 3];
        }
        ofs.write(reinterpret_cast<const char*>(bgra.data()), static_cast<std::streamsize>(bgra.size()));
        return ofs.good();
    }

} // namespace

int run_render_check(
    std::string_view asset_root,
    std::string_view out_tga,
    ave0::u32 width,
    ave0::u32 height,
    bool enable_validation
) {
    try {
        ave0::Context ctx;
        ave0::RenderProfile profile;
        ave0::Error err;
        ave0::Reporter rep(err);

        require_ok(profile.build_headless(&ctx, enable_validation, rep),
            "RenderProfile::build_headless failed");
        require_ok(profile.device().using_dynamic_rendering(),
            "Offscreen render-check requires Vulkan Dynamic Rendering");

        std::cout << "\n" << profile.report().to_table().str() << "\n";

        // Verify CameraFogUbo matches std140 via C++26 reflection
        const auto layout_rep = ave0::verify_shader_layout<CameraFogUbo, ave0::BufferLayoutStandard::Std140>();
        require_ok(layout_rep.ok, "CameraFogUbo failed C++26 std140 shader layout verification");

        const auto& dev = profile.device();
        const auto shader_path = [&](std::string_view name) {
            return std::format("{}/shaders/{}", asset_root, name);
        };

        // 1. Build ECS scene (ground + stone monoliths + warm lanterns)
        alib0::ecs::EntityManager ecs;
        const auto spawn = [&](ave0::vec3 pos, ave0::vec3 scale, ave0::vec3 color, ave0::f32 emission = 0.0f, bool sphere = false) {
            auto e = ecs.create_entity();
            ecs.add_component<TransformComp>(e, TransformComp { .pos = pos, .scale = scale });
            ecs.add_component<MaterialComp>(e, MaterialComp { .color = color, .emission = emission, .is_sphere = sphere });
        };
        spawn({ 0.0f, -0.5f, 0.0f },  { 60.0f, 1.0f, 60.0f }, { 0.24f, 0.30f, 0.22f }); // ground
        spawn({ -4.5f, 2.5f, -4.0f }, { 2.0f, 6.0f, 2.0f },   { 0.55f, 0.58f, 0.62f }); // monolith L
        spawn({  4.5f, 3.0f, -6.0f }, { 2.2f, 7.0f, 2.2f },   { 0.52f, 0.50f, 0.48f }); // monolith R
        spawn({  0.0f, 1.5f, -9.0f }, { 3.5f, 4.0f, 1.5f },   { 0.48f, 0.52f, 0.58f }); // distant arch
        spawn({ -2.0f, 1.6f, -2.5f }, { 0.45f, 0.45f, 0.45f }, { 1.0f, 0.55f, 0.18f }, 12.0f, true); // warm lantern
        spawn({  2.5f, 2.0f, -4.0f }, { 0.45f, 0.45f, 0.45f }, { 0.25f, 0.72f, 1.0f }, 10.0f, true); // cyan lantern

        // 2. Upload Prefab::cube & Prefab::sphere to GPU via VMA + UploadContext
        const auto cube   = ave0::Prefab::cube(1.0f);
        const auto sphere = ave0::Prefab::sphere(16, 1.0f);

        const auto upload_mesh = [&](const ave0::Shape& sh, ave0::Buffer& vb, ave0::Buffer& ib) {
            const auto vb_bytes = static_cast<VkDeviceSize>(sh.vertices.size() * sizeof(ave0::Shape::Vertex));
            const auto ib_bytes = static_cast<VkDeviceSize>(sh.indices.size() * sizeof(ave0::u32));
            vb = ave0::Buffer::create_vertex(dev, vb_bytes, rep);
            ib = ave0::Buffer::create_index(dev, ib_bytes, rep);
            require_ok(vb.valid() && ib.valid(), "Mesh buffer creation failed");
            require_ok(profile.upload_context().upload_buffer(sh.vertices.data(), vb_bytes, vb, 0, rep), "VB upload failed");
            require_ok(profile.upload_context().upload_buffer(sh.indices.data(), ib_bytes, ib, 0, rep), "IB upload failed");
        };
        ave0::Buffer cube_vb, cube_ib, sphere_vb, sphere_ib;
        upload_mesh(cube, cube_vb, cube_ib);
        upload_mesh(sphere, sphere_vb, sphere_ib);

        // 3. Allocate Froxel 3D volume buffers (160x90x64) + UBO + local media
        constexpr ave0::u32 fx = 80, fy = 45, fz = 64;
        constexpr ave0::usize froxel_cells = ave0::usize(fx) * fy * fz;
        constexpr ave0::usize control_cells = ave0::usize(fog_control_grid_size) * fog_control_grid_size * fog_control_grid_size;

        auto camera_ubo      = ave0::Buffer::create_uniform(dev, sizeof(CameraFogUbo), rep);
        auto froxel_inj      = ave0::Buffer::create_storage(dev, froxel_cells * sizeof(ave0::vec4), ave0::MemoryUsage::GpuOnly, rep);
        auto froxel_int      = ave0::Buffer::create_storage(dev, (froxel_cells + 2) * sizeof(ave0::vec4), ave0::MemoryUsage::GpuOnly, rep);
        auto light_mask      = ave0::Buffer::create_storage(dev, ave0::usize(fx) * fy * sizeof(ave0::u32), ave0::MemoryUsage::GpuOnly, rep);
        auto media_buf       = ave0::Buffer::create_storage(dev, sizeof(LocalFogUpload), ave0::MemoryUsage::CpuToGpu, rep);
        auto control_density = ave0::Buffer::create_storage(dev, control_cells * sizeof(ave0::f32), ave0::MemoryUsage::GpuOnly, rep);
        auto control_fields  = ave0::Buffer::create_storage(dev, sizeof(GpuFogControlField), ave0::MemoryUsage::CpuToGpu, rep);
        require_ok(camera_ubo.valid() && froxel_inj.valid() && froxel_int.valid()
                && light_mask.valid() && media_buf.valid() && control_density.valid() && control_fields.valid(),
            "Failed to allocate froxel buffers");

        // 4. Populate CameraFogUbo with dramatic sunset + volumetric fog + 2 local point lights
        const ave0::vec3 cam_pos(0.0f, 3.2f, 9.5f);
        const ave0::vec3 cam_target(0.0f, 1.8f, -4.0f);
        const ave0::mat4 view = glm::lookAt(cam_pos, cam_target, ave0::vec3(0.0f, 1.0f, 0.0f));
        ave0::mat4 proj = glm::perspective(glm::radians(55.0f), static_cast<ave0::f32>(width) / static_cast<ave0::f32>(height), 0.1f, 300.0f);
        proj[1][1] *= -1.0f; // Vulkan Y-flip

        CameraFogUbo ubo {};
        ubo.view              = view;
        ubo.proj              = proj;
        ubo.inverse_view_proj = glm::inverse(proj * view);
        ubo.camera_position   = ave0::vec4(cam_pos, 1.0f);
        ubo.fog_color         = ave0::vec4(0.62f, 0.74f, 0.88f, 1.0f);
        ubo.fog_params        = ave0::vec4(2.0f, 300.0f, 0.04f, 0.45f);
        ubo.light_direction   = ave0::vec4(glm::normalize(ave0::vec3(0.45f, 0.55f, -0.70f)), 0.28f);
        ubo.light_color       = ave0::vec4(2.6f, 2.2f, 1.7f, 1.0f);
        ubo.fog_extra         = ave0::vec4(0.32f, -0.5f, 0.09f, 0.035f);
        ubo.froxel_grid       = ave0::vec4(static_cast<ave0::f32>(fx), static_cast<ave0::f32>(fy), static_cast<ave0::f32>(fz), 1.0f);
        ubo.volume_params     = ave0::vec4(0.55f, 0.90f, 40.0f, 4.0f);
        ubo.display_params    = ave0::vec4(0.2f, 1.0f, 1.0f, 0.0f);
        ubo.local_light_info  = ave0::vec4(2.0f, 0.0f, 1.0f, 0.0f);
        ubo.local_light_position_range[0]  = ave0::vec4(-2.0f, 1.6f, -2.5f, 14.0f);
        ubo.local_light_color_intensity[0] = ave0::vec4(1.0f, 0.52f, 0.16f, 28.0f);
        ubo.local_light_params[0]          = ave0::vec4(0.18f, -1.0f, 1.0f, 0.0f);
        ubo.local_light_position_range[1]  = ave0::vec4(2.5f, 2.0f, -4.0f, 14.0f);
        ubo.local_light_color_intensity[1] = ave0::vec4(0.22f, 0.68f, 1.0f, 24.0f);
        ubo.local_light_params[1]          = ave0::vec4(0.18f, -1.0f, 1.0f, 0.0f);
        require_ok(camera_ubo.write(&ubo, sizeof(ubo), 0, rep), "camera_ubo write failed");

        LocalFogUpload media {};
        require_ok(media_buf.write(&media, sizeof(media), 0, rep), "media_buf write failed");
        GpuFogControlField ctrl_field {};
        require_ok(control_fields.write(&ctrl_field, sizeof(ctrl_field), 0, rep), "control_fields write failed");

        // 5. Offscreen color + depth images, plus 1x1 dummy textures for normal/shadow/atlas bindings
        ave0::Image color_img, depth_img, white_tex, flat_normal, shadow_tex, point_shadow, atlas_3d;
        require_ok(color_img.create(dev, ave0::ImageCreateInfo {
            .width = width, .height = height, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
        }, rep), "Cannot create offscreen color target");
        depth_img = ave0::Image::create_depth(dev, width, height, VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_1_BIT, rep);
        require_ok(depth_img.valid(), "Cannot create offscreen depth target");

        require_ok(white_tex.create(dev, ave0::ImageCreateInfo {
            .width = 1, .height = 1, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT
        }, rep), "Cannot create white_tex");
        require_ok(flat_normal.create(dev, ave0::ImageCreateInfo {
            .width = 1, .height = 1, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT
        }, rep), "Cannot create flat_normal");
        require_ok(shadow_tex.create(dev, ave0::ImageCreateInfo {
            .width = 1, .height = 1, .format = VK_FORMAT_R8_UNORM, .usage = VK_IMAGE_USAGE_SAMPLED_BIT
        }, rep), "Cannot create shadow_tex");
        require_ok(point_shadow.create(dev, ave0::ImageCreateInfo {
            .width = 1, .height = 1, .array_layers = 6, .format = VK_FORMAT_R8_UNORM, .usage = VK_IMAGE_USAGE_SAMPLED_BIT
        }, rep), "Cannot create point_shadow");
        require_ok(atlas_3d.create(dev, ave0::ImageCreateInfo {
            .width = 1, .height = 1, .depth = 1, .image_type = VK_IMAGE_TYPE_3D,
            .format = VK_FORMAT_R8_UNORM, .usage = VK_IMAGE_USAGE_SAMPLED_BIT
        }, rep), "Cannot create atlas_3d");

        const std::array<ave0::u8, 4> px_white  { 255, 255, 255, 255 };
        const std::array<ave0::u8, 4> px_normal { 128, 128, 255, 255 };
        require_ok(profile.upload_context().upload_image(px_white.data(), 4, white_tex, rep), "white_tex upload failed");
        require_ok(profile.upload_context().upload_image(px_normal.data(), 4, flat_normal, rep), "flat_normal upload failed");
        require_ok(profile.upload_context().submit_immediate([&](VkCommandBuffer cmd) {
            ave0::UploadContext::cmd_transition_image_layout(cmd, shadow_tex.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1);
            ave0::UploadContext::cmd_transition_image_layout(cmd, point_shadow.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 6);
            ave0::UploadContext::cmd_transition_image_layout(cmd, atlas_3d.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1);
        }, rep), "Dummy image transitions failed");

        ave0::Sampler sampler;
        require_ok(sampler.create(dev, {}, rep), "Sampler creation failed");

        // 6. Create Compute Pipelines (light-cull -> froxel -> froxel-integrate)
        ave0::ShaderModule sm_cull, sm_froxel, sm_integ;
        require_ok(sm_cull.create_from_file(dev, shader_path("light-cull.spv"), rep)
                && sm_froxel.create_from_file(dev, shader_path("froxel.spv"), rep)
                && sm_integ.create_from_file(dev, shader_path("froxel-integrate.spv"), rep),
            "Failed to load compute shaders");

        ave0::DescriptorSetLayout dsl_cull, dsl_froxel, dsl_integ;
        require_ok(dsl_cull.create(dev, ave0::DescriptorSetLayoutInfo {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(12, VK_SHADER_STAGE_COMPUTE_BIT)
        }, rep), "dsl_cull failed");
        require_ok(dsl_froxel.create(dev, ave0::DescriptorSetLayoutInfo {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(4, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(6, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(9, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(10, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(11, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(12, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(14, VK_SHADER_STAGE_COMPUTE_BIT)
        }, rep), "dsl_froxel failed");
        require_ok(dsl_integ.create(dev, ave0::DescriptorSetLayoutInfo {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(3, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(4, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(8, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(9, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(10, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(11, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(14, VK_SHADER_STAGE_COMPUTE_BIT)
        }, rep), "dsl_integ failed");

        ave0::PipelineLayout pl_cull, pl_froxel, pl_integ;
        ave0::ComputePipeline cp_cull, cp_froxel, cp_integ;
        require_ok(pl_cull.create(dev, std::array { dsl_cull.handle() }, {}, rep)
                && cp_cull.create(dev, { pl_cull.handle(), sm_cull.handle() }, rep)
                && pl_froxel.create(dev, std::array { dsl_froxel.handle() }, {}, rep)
                && cp_froxel.create(dev, { pl_froxel.handle(), sm_froxel.handle() }, rep)
                && pl_integ.create(dev, std::array { dsl_integ.handle() }, {}, rep)
                && cp_integ.create(dev, { pl_integ.handle(), sm_integ.handle() }, rep),
            "Failed to create froxel compute pipelines");

        // 7. Create Graphics Pipelines (sky + fog surface, both via Dynamic Rendering)
        ave0::ShaderModule sm_sky_v, sm_sky_f, sm_fog_v, sm_fog_f;
        require_ok(sm_sky_v.create_from_file(dev, shader_path("sky-vert.spv"), rep)
                && sm_sky_f.create_from_file(dev, shader_path("sky-frag.spv"), rep)
                && sm_fog_v.create_from_file(dev, shader_path("fog-vert.spv"), rep)
                && sm_fog_f.create_from_file(dev, shader_path("fog-frag.spv"), rep),
            "Failed to load graphics shaders");

        ave0::DescriptorSetLayout dsl_sky, dsl_fog;
        require_ok(dsl_sky.create(dev, ave0::DescriptorSetLayoutInfo {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::combined_image_sampler(1, VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::ssbo(3, VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::combined_image_sampler(4, VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::ssbo(9, VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::combined_image_sampler(10, VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::ssbo(11, VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::combined_image_sampler(14, VK_SHADER_STAGE_FRAGMENT_BIT)
        }, rep), "dsl_sky failed");

        ave0::DescriptorSetLayoutInfo fog_dsl_info {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::combined_image_sampler(1, VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::ssbo(3, VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::combined_image_sampler(4, VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::ssbo(9, VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::combined_image_sampler(10, VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::ssbo(11, VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::combined_image_sampler(14, VK_SHADER_STAGE_FRAGMENT_BIT)
        };
        for (ave0::u32 b = 15; b <= 22; ++b) {
            fog_dsl_info.bindings.push_back(ave0::DescriptorBinding::combined_image_sampler(b, VK_SHADER_STAGE_FRAGMENT_BIT));
        }
        require_ok(dsl_fog.create(dev, fog_dsl_info, rep), "dsl_fog failed");

        const VkPushConstantRange sky_pc { VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ave0::vec4) };
        const VkPushConstantRange fog_pc { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ModelPushConstants) };
        ave0::PipelineLayout pl_sky, pl_fog;
        require_ok(pl_sky.create(dev, std::array { dsl_sky.handle() }, std::array { sky_pc }, rep)
                && pl_fog.create(dev, std::array { dsl_fog.handle() }, std::array { fog_pc }, rep),
            "Failed to create graphics pipeline layouts");

        // C++26 reflected vertex layout for ave0::Shape::Vertex!
        const auto vstate = ave0::VertexLayoutBuilder<ave0::Shape::Vertex>().build(rep);
        ave0::VertexInputState sky_vstate;
        sky_vstate.bindings   = vstate.bindings;
        sky_vstate.attributes = { vstate.attributes.front() }; // sky.vert consumes only location 0 (position)

        ave0::GraphicsPipeline gp_sky, gp_fog;
        require_ok(gp_sky.create(dev, ave0::GraphicsPipelineDesc {
            .layout          = pl_sky.handle(),
            .vertex_shader   = sm_sky_v.handle(),
            .fragment_shader = sm_sky_f.handle(),
            .vertex_input    = sky_vstate,
            .cull_mode       = VK_CULL_MODE_NONE,
            .depth_test      = true,
            .depth_write     = false,
            .depth_compare   = VK_COMPARE_OP_LESS_OR_EQUAL,
            .color_formats   = { VK_FORMAT_R8G8B8A8_UNORM },
            .depth_format    = VK_FORMAT_D32_SFLOAT
        }, rep), "Failed to create sky graphics pipeline");

        require_ok(gp_fog.create(dev, ave0::GraphicsPipelineDesc {
            .layout          = pl_fog.handle(),
            .vertex_shader   = sm_fog_v.handle(),
            .fragment_shader = sm_fog_f.handle(),
            .vertex_input    = vstate,
            .cull_mode       = VK_CULL_MODE_BACK_BIT,
            .depth_test      = true,
            .depth_write     = true,
            .depth_compare   = VK_COMPARE_OP_LESS,
            .color_formats   = { VK_FORMAT_R8G8B8A8_UNORM },
            .depth_format    = VK_FORMAT_D32_SFLOAT
        }, rep), "Failed to create fog graphics pipeline");

        // 8. Allocate & write all descriptor sets
        const auto& dpool = profile.descriptor_pool();
        const VkDescriptorSet ds_cull = dpool.allocate_and_write(dsl_cull.handle(), {
            ave0::DescriptorWrite::ubo(0, camera_ubo),
            ave0::DescriptorWrite::ssbo(12, light_mask)
        }, rep);
        const VkDescriptorSet ds_froxel = dpool.allocate_and_write(dsl_froxel.handle(), {
            ave0::DescriptorWrite::ubo(0, camera_ubo),
            ave0::DescriptorWrite::image(4, sampler, shadow_tex),
            ave0::DescriptorWrite::ssbo(6, froxel_inj),
            ave0::DescriptorWrite::ssbo(9, media_buf),
            ave0::DescriptorWrite::image(10, sampler, atlas_3d),
            ave0::DescriptorWrite::ssbo(11, control_density),
            ave0::DescriptorWrite::ssbo(12, light_mask),
            ave0::DescriptorWrite::image(14, sampler, point_shadow)
        }, rep);
        const VkDescriptorSet ds_integ = dpool.allocate_and_write(dsl_integ.handle(), {
            ave0::DescriptorWrite::ubo(0, camera_ubo),
            ave0::DescriptorWrite::ssbo(3, froxel_int),
            ave0::DescriptorWrite::image(4, sampler, shadow_tex),
            ave0::DescriptorWrite::ssbo(8, froxel_inj),
            ave0::DescriptorWrite::ssbo(9, media_buf),
            ave0::DescriptorWrite::image(10, sampler, atlas_3d),
            ave0::DescriptorWrite::ssbo(11, control_density),
            ave0::DescriptorWrite::image(14, sampler, point_shadow)
        }, rep);
        const VkDescriptorSet ds_sky = dpool.allocate_and_write(dsl_sky.handle(), {
            ave0::DescriptorWrite::ubo(0, camera_ubo),
            ave0::DescriptorWrite::image(1, sampler, white_tex),
            ave0::DescriptorWrite::ssbo(3, froxel_int),
            ave0::DescriptorWrite::image(4, sampler, shadow_tex),
            ave0::DescriptorWrite::ssbo(9, media_buf),
            ave0::DescriptorWrite::image(10, sampler, atlas_3d),
            ave0::DescriptorWrite::ssbo(11, control_density),
            ave0::DescriptorWrite::image(14, sampler, point_shadow)
        }, rep);

        std::vector<ave0::DescriptorWrite> fog_writes {
            ave0::DescriptorWrite::ubo(0, camera_ubo),
            ave0::DescriptorWrite::image(1, sampler, white_tex),
            ave0::DescriptorWrite::ssbo(3, froxel_int),
            ave0::DescriptorWrite::image(4, sampler, shadow_tex),
            ave0::DescriptorWrite::ssbo(9, media_buf),
            ave0::DescriptorWrite::image(10, sampler, atlas_3d),
            ave0::DescriptorWrite::ssbo(11, control_density),
            ave0::DescriptorWrite::image(14, sampler, point_shadow)
        };
        for (ave0::u32 b = 15; b <= 22; ++b) {
            fog_writes.push_back(ave0::DescriptorWrite::image(b, sampler, flat_normal));
        }
        const VkDescriptorSet ds_fog = dpool.allocate_and_write(dsl_fog.handle(), fog_writes, rep);
        require_ok(ds_cull && ds_froxel && ds_integ && ds_sky && ds_fog, "Descriptor set allocation failed");

        // 9. Readback buffer + GPU Timestamp QueryPool
        const VkDeviceSize readback_bytes = VkDeviceSize(width) * height * 4;
        auto readback = ave0::Buffer::create_storage(dev, readback_bytes, ave0::MemoryUsage::GpuToCpu, rep);
        require_ok(readback.valid(), "Readback buffer creation failed");

        ave0::QueryPool qp;
        require_ok(qp.create(dev, 4, VK_QUERY_TYPE_TIMESTAMP, rep), "QueryPool creation failed");

        // 10. Record & execute the full volumetric fog frame on the RTX 5060!
        require_ok(profile.upload_context().submit_immediate([&](VkCommandBuffer cmd) {
            ave0::GraphicsContext gc(dev, cmd);
            qp.cmd_reset(cmd, 0, 4);
            qp.cmd_write_timestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0);

            // Compute Pass A: Light Cull
            gc.bind_compute_pipeline(cp_cull);
            gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, pl_cull, 0, std::array { ds_cull });
            gc.dispatch((fx + 7) / 8, (fy + 7) / 8, 1);
            ave0::UploadContext::cmd_memory_barrier(cmd,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

            // Compute Pass B: Froxel Injection
            gc.bind_compute_pipeline(cp_froxel);
            gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, pl_froxel, 0, std::array { ds_froxel });
            gc.dispatch((fx + 3) / 4, (fy + 3) / 4, (fz + 3) / 4);
            ave0::UploadContext::cmd_memory_barrier(cmd,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

            // Compute Pass C: Froxel Raymarch Integration
            gc.bind_compute_pipeline(cp_integ);
            gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, pl_integ, 0, std::array { ds_integ });
            gc.dispatch((fx + 7) / 8, (fy + 7) / 8, 1);
            ave0::UploadContext::cmd_memory_barrier(cmd,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

            qp.cmd_write_timestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 1);

            // Transition offscreen color & depth targets for Dynamic Rendering
            ave0::UploadContext::cmd_transition_image_layout(cmd, color_img.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            ave0::UploadContext::cmd_transition_image_layout(cmd, depth_img.handle(), VK_IMAGE_ASPECT_DEPTH_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);

            VkRenderingAttachmentInfo color_att {};
            color_att.sType            = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            color_att.imageView        = color_img.view();
            color_att.imageLayout      = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color_att.loadOp           = VK_ATTACHMENT_LOAD_OP_CLEAR;
            color_att.storeOp          = VK_ATTACHMENT_STORE_OP_STORE;
            color_att.clearValue.color = {{ 0.05f, 0.07f, 0.12f, 1.0f }};

            VkRenderingAttachmentInfo depth_att {};
            depth_att.sType                   = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            depth_att.imageView               = depth_img.view();
            depth_att.imageLayout             = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            depth_att.loadOp                  = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depth_att.storeOp                 = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            depth_att.clearValue.depthStencil = { 1.0f, 0 };

            VkRenderingInfo rinfo {};
            rinfo.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
            rinfo.renderArea           = { { 0, 0 }, { width, height } };
            rinfo.layerCount           = 1;
            rinfo.colorAttachmentCount = 1;
            rinfo.pColorAttachments    = &color_att;
            rinfo.pDepthAttachment     = &depth_att;

            dev.cmd_begin_rendering(cmd, rinfo);
            gc.set_viewport_scissor({ width, height });

            // Graphics Pass 1: Fog-shaded ECS geometry (zero-overhead structured binding View!)
            gc.bind_graphics_pipeline(gp_fog);
            gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_GRAPHICS, pl_fog, 0, std::array { ds_fog });
            for (auto [e, tf, mat] : ecs.view<TransformComp, MaterialComp>()) {
                (void)e;
                ModelPushConstants pc {};
                pc.model      = glm::translate(ave0::mat4(1.0f), tf.pos) * glm::scale(ave0::mat4(1.0f), tf.scale);
                pc.params     = ave0::vec4(1.0f, mat.specular, mat.shininess, 0.0f);
                pc.base_color = ave0::vec4(mat.color, mat.emission);
                gc.push_constants(pl_fog, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, pc);
                if (mat.is_sphere) {
                    gc.bind_vertex_buffer(sphere_vb);
                    gc.bind_index_buffer(sphere_ib);
                    gc.draw_indexed(static_cast<ave0::u32>(sphere.indices.size()));
                } else {
                    gc.bind_vertex_buffer(cube_vb);
                    gc.bind_index_buffer(cube_ib);
                    gc.draw_indexed(static_cast<ave0::u32>(cube.indices.size()));
                }
            }

            // Graphics Pass 2: Volumetric Skybox
            gc.bind_graphics_pipeline(gp_sky);
            gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_GRAPHICS, pl_sky, 0, std::array { ds_sky });
            const ave0::vec4 sky_params(1.0f, 0.0f, 0.0f, 0.0f);
            gc.push_constants(pl_sky, VK_SHADER_STAGE_FRAGMENT_BIT, sky_params);
            gc.bind_vertex_buffer(cube_vb);
            gc.bind_index_buffer(cube_ib);
            gc.draw_indexed(static_cast<ave0::u32>(cube.indices.size()));

            dev.cmd_end_rendering(cmd);
            qp.cmd_write_timestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 2);

            // Copy rendered image to host-visible readback buffer
            ave0::UploadContext::cmd_transition_image_layout(cmd, color_img.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            VkBufferImageCopy region {};
            region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            region.imageExtent      = { width, height, 1 };
            vkCmdCopyImageToBuffer(cmd, color_img.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                readback.handle(), 1, &region);
            ave0::UploadContext::cmd_memory_barrier(cmd,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
            qp.cmd_write_timestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 3);
        }, rep), "Offscreen volumetric fog frame submission failed");

        // 11. Inspect GPU timing & rendered pixel statistics
        const auto ts = qp.get_results(0, 4, rep);
        const ave0::f64 ns_per_tick = static_cast<ave0::f64>(profile.physical_device().info().properties.limits.timestampPeriod);
        const ave0::f64 compute_ms  = (ts.size() == 4) ? (static_cast<ave0::f64>(ts[1] - ts[0]) * ns_per_tick / 1e6) : 0.0;
        const ave0::f64 graphics_ms = (ts.size() == 4) ? (static_cast<ave0::f64>(ts[2] - ts[1]) * ns_per_tick / 1e6) : 0.0;
        const ave0::f64 total_ms    = (ts.size() == 4) ? (static_cast<ave0::f64>(ts[3] - ts[0]) * ns_per_tick / 1e6) : 0.0;

        require_ok(readback.invalidate(0, VK_WHOLE_SIZE, rep), "readback invalidate failed");
        const auto* px = static_cast<const ave0::u8*>(readback.mapped_data());
        require_ok(px != nullptr, "readback not mapped");

        ave0::u64 sum_r = 0, sum_g = 0, sum_b = 0;
        ave0::u8 min_luma = 255, max_luma = 0;
        const ave0::usize total_px = ave0::usize(width) * height;
        for (ave0::usize i = 0; i < total_px; ++i) {
            const ave0::u8 r = px[i * 4 + 0];
            const ave0::u8 g = px[i * 4 + 1];
            const ave0::u8 b = px[i * 4 + 2];
            sum_r += r; sum_g += g; sum_b += b;
            const auto luma = static_cast<ave0::u8>((r * 77 + g * 150 + b * 29) >> 8);
            if (luma < min_luma) min_luma = luma;
            if (luma > max_luma) max_luma = luma;
        }
        const ave0::f64 avg_r = static_cast<ave0::f64>(sum_r) / static_cast<ave0::f64>(total_px);
        const ave0::f64 avg_g = static_cast<ave0::f64>(sum_g) / static_cast<ave0::f64>(total_px);
        const ave0::f64 avg_b = static_cast<ave0::f64>(sum_b) / static_cast<ave0::f64>(total_px);

        require_ok(max_luma > min_luma + 20, "Rendered image lacks contrast (possible blank frame)");
        require_ok(avg_r > 5.0 || avg_g > 5.0 || avg_b > 5.0, "Rendered image is completely black");

        if (!out_tga.empty()) {
            require_ok(write_tga_rgba(out_tga, width, height, px), "Failed to write TGA screenshot");
        }

        std::cout << std::format(
            "[fog0] Offscreen Render PASS ({}x{} on {}):\n"
            "  GPU Timing : Froxel Compute = {:.3f} ms | Graphics (Fog+Sky) = {:.3f} ms | Total w/ Readback = {:.3f} ms\n"
            "  Pixel Stats: Mean RGB = ({:.1f}, {:.1f}, {:.1f}) | Luma Range = [{}..{}]\n",
            width, height, profile.physical_device().info().device_name(),
            compute_ms, graphics_ms, total_ms, avg_r, avg_g, avg_b,
            static_cast<unsigned>(min_luma), static_cast<unsigned>(max_luma)
        );
        if (!out_tga.empty()) {
            std::cout << "  Screenshot : " << out_tga << "\n";
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[fog0] Offscreen Render FAIL: " << e.what() << "\n";
        return 1;
    }
}

} // namespace fog0

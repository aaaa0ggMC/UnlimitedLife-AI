#include "fog_engine.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <iostream>
#include <numbers>

namespace fog0 {

namespace {

    [[nodiscard]] ave0::mat4 compute_sun_shadow_matrix(const ave0::vec3& sun_dir_in, ave0::f32 extent) {
        const ave0::vec3 dir = glm::normalize(sun_dir_in);
        const ave0::vec3 up  = (std::abs(dir.y) > 0.98f) ? ave0::vec3(0.0f, 0.0f, 1.0f) : ave0::vec3(0.0f, 1.0f, 0.0f);
        const ave0::vec3 eye = dir * extent;
        const ave0::mat4 view = glm::lookAtRH(eye, ave0::vec3(0.0f), up);
        ave0::mat4 proj = glm::orthoRH_ZO(-extent, extent, -extent, extent, 0.5f, extent * 3.0f);
        proj[1][1] *= -1.0f;
        return proj * view;
    }

    [[nodiscard]] ave0::mat4 make_volume_world_to_local(const LocalFogVolume& v) {
        ave0::mat4 m = glm::translate(ave0::mat4(1.0f), v.pos);
        if (v.angle != 0.0f && glm::dot(v.axis, v.axis) > 1e-6f) {
            m = glm::rotate(m, glm::radians(v.angle), glm::normalize(v.axis));
        }
        m = glm::scale(m, v.scale);
        return glm::inverse(m);
    }

} // namespace

bool FogEngine::init(
    ave0::RenderProfile& profile,
    std::string_view assets_dir,
    VkFormat color_format,
    VkFormat depth_format,
    VkRenderPass legacy_render_pass,
    ave0::Reporter rep
) {
    destroy();
    m_profile   = &profile;
    m_device    = &profile.device();
    m_use_dyn   = m_device->using_dynamic_rendering();
    m_legacy_rp = legacy_render_pass;

    const auto& dev    = *m_device;
    const auto& upload = profile.upload_context();

    // 1. Load config.fog.json + scene.json
    load_config_fog_json(std::format("{}/config.fog.json", assets_dir), settings);
    if (!load_scene_json(std::format("{}/scene.json", assets_dir), scene, rep)) {
        return false;
    }
    baseline_settings = settings;
    baseline_lights   = scene.lights;
    baseline_volumes  = scene.fog_volumes;

    // 2. Upload Cube & Dragon meshes
    const auto cube = ave0::Prefab::cube(1.0f);
    const auto upload_mesh = [&](const ave0::Shape& sh, ave0::Buffer& vb, ave0::Buffer& ib) -> bool {
        const auto vbytes = static_cast<VkDeviceSize>(sh.vertices.size() * sizeof(ave0::Shape::Vertex));
        const auto ibytes = static_cast<VkDeviceSize>(sh.indices.size() * sizeof(ave0::u32));
        vb = ave0::Buffer::create_vertex(dev, vbytes, rep);
        ib = ave0::Buffer::create_index(dev, ibytes, rep);
        return vb.valid() && ib.valid()
            && upload.upload_buffer(sh.vertices.data(), vbytes, vb, 0, rep)
            && upload.upload_buffer(sh.indices.data(), ibytes, ib, 0, rep);
    };
    if (!upload_mesh(cube, m_cube_vb, m_cube_ib)) return false;

    const std::string dragon_path = std::format("{}/test_data/dragon.obj", assets_dir);
    if (std::filesystem::exists(dragon_path)) {
        if (auto dragon = ave0::ShapeLoader::from_obj_file(dragon_path, rep); dragon && !dragon->empty()) {
            if (upload_mesh(*dragon, m_dragon_vb, m_dragon_ib)) {
                m_dragon_index_count = static_cast<ave0::u32>(dragon->indices.size());
                std::cout << "[fog0] Loaded dragon.obj: " << dragon->vertices.size()
                          << " verts, " << (m_dragon_index_count / 3) << " tris\n";
            }
        }
    }

    // 3. Upload instanced opaque & water SSBOs
    const auto upload_instances = [&](const std::vector<ModelPushConstants>& src, ave0::Buffer& dst) -> bool {
        std::vector<ModelPushConstants> data = src;
        if (data.empty()) data.push_back(ModelPushConstants {});
        const auto bytes = static_cast<VkDeviceSize>(data.size() * sizeof(ModelPushConstants));
        dst = ave0::Buffer::create_storage(dev, bytes, ave0::MemoryUsage::GpuOnly, rep);
        return dst.valid() && upload.upload_buffer(data.data(), bytes, dst, 0, rep);
    };
    if (!upload_instances(scene.opaque_instances, m_opaque_ssbo) ||
        !upload_instances(scene.water_instances,  m_water_ssbo)) {
        return false;
    }
    std::cout << "[fog0] Scene loaded: " << scene.opaque_instances.size() << " opaque cubes, "
              << scene.water_instances.size() << " water cubes, "
              << scene.direct_draws.size() << " direct objects, "
              << scene.lights.size() << " point lights\n";

    // 4. Load 8 real normal map PNGs + 1x1 white albedo + 3D atlas
    const auto make_1x1 = [&](ave0::Image& img, std::array<ave0::u8, 4> px) -> bool {
        return img.create(dev, { .width = 1, .height = 1, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT }, rep)
            && upload.upload_image(px.data(), 4, img, rep);
    };
    if (!make_1x1(m_white_tex, { 255, 255, 255, 255 })) return false;

    const auto load_tex_or_flat = [&](ave0::Image& img, std::string_view rel) -> bool {
        const std::string p = std::format("{}/fog/textures/{}", assets_dir, rel);
        if (std::filesystem::exists(p)) {
            img = ave0::Image::create_from_file(dev, upload, p, VK_FORMAT_R8G8B8A8_UNORM, rep);
            if (img.valid()) return true;
        }
        return make_1x1(img, { 128, 128, 255, 255 });
    };
    if (!load_tex_or_flat(m_water_normal, "water_normal.png")) return false;
    constexpr std::array<std::string_view, 7> block_tex_names {
        "grass_top_normal.png", "grass_side_normal.png", "stone_normal.png",
        "wood_normal.png", "leaves_normal.png", "sand_normal.png", "roof_normal.png"
    };
    for (ave0::usize i = 0; i < block_tex_names.size(); ++i) {
        if (!load_tex_or_flat(m_block_normals[i], block_tex_names[i])) return false;
    }

    if (!m_atlas_3d.create(dev, {
        .width = 1, .height = 1, .depth = 1, .image_type = VK_IMAGE_TYPE_3D,
        .format = VK_FORMAT_R8_UNORM, .usage = VK_IMAGE_USAGE_SAMPLED_BIT
    }, rep)) return false;

    if (!upload.submit_immediate([&](VkCommandBuffer cmd) {
        ave0::UploadContext::cmd_transition_image_layout(cmd, m_atlas_3d.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1);
    }, rep)) return false;

    // 5. Samplers
    if (!m_linear_sampler.create(dev, {}, rep) ||
        !m_repeat_sampler.create(dev, ave0::SamplerCreateInfo {
            .address_u = VK_SAMPLER_ADDRESS_MODE_REPEAT,
            .address_v = VK_SAMPLER_ADDRESS_MODE_REPEAT,
            .address_w = VK_SAMPLER_ADDRESS_MODE_REPEAT
        }, rep) ||
        !m_shadow_sampler.create(dev, ave0::SamplerCreateInfo {
            .mag_filter   = VK_FILTER_NEAREST,
            .min_filter   = VK_FILTER_NEAREST,
            .mipmap_mode  = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .address_u    = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
            .address_v    = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
            .address_w    = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
            .border_color = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE
        }, rep)) {
        return false;
    }

    // 6. Shadow Maps (2048 Sun + 5x6 512 Point Light Cube Array) + Depth-only Shadow RenderPass
    m_shadow_format = profile.physical_device().find_supported_format(
        std::array { VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM },
        VK_IMAGE_TILING_OPTIMAL,
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT
    ).value_or(VK_FORMAT_D32_SFLOAT);

    if (!m_sun_shadow_img.create(dev, ave0::ImageCreateInfo {
        .width  = sun_shadow_resolution,
        .height = sun_shadow_resolution,
        .format = m_shadow_format,
        .usage  = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .aspect = VK_IMAGE_ASPECT_DEPTH_BIT
    }, rep)) return false;

    const ave0::u32 pt_layers = max_shadow_lights * point_shadow_faces;
    if (!m_point_shadow_img.create(dev, ave0::ImageCreateInfo {
        .width        = point_shadow_resolution,
        .height       = point_shadow_resolution,
        .array_layers = pt_layers,
        .format       = m_shadow_format,
        .usage        = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .aspect       = VK_IMAGE_ASPECT_DEPTH_BIT
    }, rep)) return false;

    if (!m_shadow_rp.create(dev, ave0::RenderPassCreateInfo {
        .color_format = VK_FORMAT_UNDEFINED,
        .depth_format = m_shadow_format
    }, rep)) return false;

    if (!m_sun_shadow_fb.create(dev, m_shadow_rp.handle(), std::array { m_sun_shadow_img.view() },
            { sun_shadow_resolution, sun_shadow_resolution }, 1, rep)) return false;

    m_point_layer_views.reserve(pt_layers);
    m_point_shadow_fbs.reserve(pt_layers);
    for (ave0::u32 layer = 0; layer < pt_layers; ++layer) {
        ave0::ImageView lv;
        if (!lv.create(dev, ave0::ImageViewCreateInfo {
            .image            = m_point_shadow_img.handle(),
            .format           = m_shadow_format,
            .aspect           = VK_IMAGE_ASPECT_DEPTH_BIT,
            .view_type        = VK_IMAGE_VIEW_TYPE_2D,
            .base_array_layer = layer,
            .layer_count      = 1
        }, rep)) return false;
        ave0::Framebuffer fb;
        if (!fb.create(dev, m_shadow_rp.handle(), std::array { lv.handle() },
                { point_shadow_resolution, point_shadow_resolution }, 1, rep)) return false;
        m_point_layer_views.push_back(std::move(lv));
        m_point_shadow_fbs.push_back(std::move(fb));
    }

    // 7. Froxel + Control Field + UBO Buffers
    constexpr ave0::usize froxel_cells  = ave0::usize(kFroxelX) * kFroxelY * kFroxelZ;
    constexpr ave0::usize froxel_int_n  = ave0::usize(kFroxelX) * kFroxelY * (kFroxelZ + 2);
    constexpr ave0::usize ctrl_bytes    = ave0::usize(fog_control_grid_size) * fog_control_grid_size * fog_control_grid_size * max_local_fog_volumes * sizeof(ave0::f32);

    m_ubo                   = ave0::Buffer::create_uniform(dev, sizeof(CameraFogUbo), rep);
    m_local_fog_ssbo        = ave0::Buffer::create_storage(dev, sizeof(LocalFogUpload), ave0::MemoryUsage::CpuToGpu, rep);
    m_control_fields_ssbo   = ave0::Buffer::create_storage(dev, sizeof(GpuFogControlField) * max_local_fog_volumes, ave0::MemoryUsage::CpuToGpu, rep);
    m_control_density_ssbo  = ave0::Buffer::create_storage(dev, ctrl_bytes, ave0::MemoryUsage::GpuOnly, rep);
    m_light_mask_ssbo       = ave0::Buffer::create_storage(dev, ave0::usize(kFroxelX) * kFroxelY * sizeof(ave0::u32), ave0::MemoryUsage::GpuOnly, rep);
    m_froxel_inj_ssbo       = ave0::Buffer::create_storage(dev, froxel_cells * sizeof(ave0::vec4), ave0::MemoryUsage::GpuOnly, rep);
    m_froxel_hist_ssbo[0]   = ave0::Buffer::create_storage(dev, froxel_cells * sizeof(ave0::vec4), ave0::MemoryUsage::GpuOnly, rep);
    m_froxel_hist_ssbo[1]   = ave0::Buffer::create_storage(dev, froxel_cells * sizeof(ave0::vec4), ave0::MemoryUsage::GpuOnly, rep);
    m_froxel_int_ssbo       = ave0::Buffer::create_storage(dev, froxel_int_n * sizeof(ave0::vec4), ave0::MemoryUsage::GpuOnly, rep);
    if (!m_ubo.valid() || !m_local_fog_ssbo.valid() || !m_control_fields_ssbo.valid() || !m_control_density_ssbo.valid()
     || !m_light_mask_ssbo.valid() || !m_froxel_inj_ssbo.valid() || !m_froxel_hist_ssbo[0].valid()
     || !m_froxel_hist_ssbo[1].valid() || !m_froxel_int_ssbo.valid()) {
        return false;
    }

    // 8. Shaders & Pipelines
    const auto spv = [&](std::string_view n) { return std::format("{}/fog/shaders/{}", assets_dir, n); };
    if (!m_sm_ctrl.create_from_file(dev, spv("control-density.spv"), rep)
     || !m_sm_cull.create_from_file(dev, spv("light-cull.spv"), rep)
     || !m_sm_froxel.create_from_file(dev, spv("froxel.spv"), rep)
     || !m_sm_temp.create_from_file(dev, spv("froxel-temporal.spv"), rep)
     || !m_sm_integ.create_from_file(dev, spv("froxel-integrate.spv"), rep)
     || !m_sm_sh_v.create_from_file(dev, spv("shadow-vert.spv"), rep)
     || !m_sm_sh_iv.create_from_file(dev, spv("shadow-instanced-vert.spv"), rep)
     || !m_sm_sh_f.create_from_file(dev, spv("shadow-frag.spv"), rep)
     || !m_sm_fog_v.create_from_file(dev, spv("fog-vert.spv"), rep)
     || !m_sm_fog_iv.create_from_file(dev, spv("fog-instanced-vert.spv"), rep)
     || !m_sm_fog_f.create_from_file(dev, spv("fog-frag.spv"), rep)
     || !m_sm_sky_v.create_from_file(dev, spv("sky-vert.spv"), rep)
     || !m_sm_sky_f.create_from_file(dev, spv("sky-frag.spv"), rep)) {
        return false;
    }

    if (!m_dsl_ctrl.create(dev, {
            ave0::DescriptorBinding::ssbo(11, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(12, VK_SHADER_STAGE_COMPUTE_BIT)
        }, rep)
     || !m_dsl_cull.create(dev, {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(12, VK_SHADER_STAGE_COMPUTE_BIT)
        }, rep)
     || !m_dsl_froxel.create(dev, {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(4, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(6, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(9, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(10, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(11, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(12, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(14, VK_SHADER_STAGE_COMPUTE_BIT)
        }, rep)
     || !m_dsl_temp.create(dev, {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(6, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(7, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(8, VK_SHADER_STAGE_COMPUTE_BIT)
        }, rep)
     || !m_dsl_integ.create(dev, {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(3, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(4, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(8, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(9, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(10, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(11, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(14, VK_SHADER_STAGE_COMPUTE_BIT)
        }, rep)
     || !m_dsl_shadow.create(dev, {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_VERTEX_BIT),
            ave0::DescriptorBinding::ssbo(2, VK_SHADER_STAGE_VERTEX_BIT)
        }, rep)
     || !m_dsl_sky.create(dev, {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::combined_image_sampler(1, VK_SHADER_STAGE_FRAGMENT_BIT),
            ave0::DescriptorBinding::ssbo(3, VK_SHADER_STAGE_FRAGMENT_BIT)
        }, rep)) {
        return false;
    }

    ave0::DescriptorSetLayoutInfo fog_dsl_info {
        ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT),
        ave0::DescriptorBinding::combined_image_sampler(1, VK_SHADER_STAGE_FRAGMENT_BIT),
        ave0::DescriptorBinding::ssbo(2, VK_SHADER_STAGE_VERTEX_BIT),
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
    if (!m_dsl_fog.create(dev, fog_dsl_info, rep)) return false;

    const VkPushConstantRange ctrl_pc { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(ave0::uvec4) };
    const VkPushConstantRange sh_pc   { VK_SHADER_STAGE_VERTEX_BIT,  0, sizeof(ShadowPushConstants) };
    const VkPushConstantRange fog_pc  { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ModelPushConstants) };
    const VkPushConstantRange sky_pc  { VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ave0::vec4) };

    if (!m_pl_ctrl.create(dev, std::array { m_dsl_ctrl.handle() }, std::array { ctrl_pc }, rep)
     || !m_pl_cull.create(dev, std::array { m_dsl_cull.handle() }, {}, rep)
     || !m_pl_froxel.create(dev, std::array { m_dsl_froxel.handle() }, {}, rep)
     || !m_pl_temp.create(dev, std::array { m_dsl_temp.handle() }, {}, rep)
     || !m_pl_integ.create(dev, std::array { m_dsl_integ.handle() }, {}, rep)
     || !m_pl_shadow.create(dev, std::array { m_dsl_shadow.handle() }, std::array { sh_pc }, rep)
     || !m_pl_fog.create(dev, std::array { m_dsl_fog.handle() }, std::array { fog_pc }, rep)
     || !m_pl_sky.create(dev, std::array { m_dsl_sky.handle() }, std::array { sky_pc }, rep)) {
        return false;
    }

    if (!m_cp_ctrl.create(dev, { m_pl_ctrl.handle(), m_sm_ctrl.handle() }, rep)
     || !m_cp_cull.create(dev, { m_pl_cull.handle(), m_sm_cull.handle() }, rep)
     || !m_cp_froxel.create(dev, { m_pl_froxel.handle(), m_sm_froxel.handle() }, rep)
     || !m_cp_temp.create(dev, { m_pl_temp.handle(), m_sm_temp.handle() }, rep)
     || !m_cp_integ.create(dev, { m_pl_integ.handle(), m_sm_integ.handle() }, rep)) {
        return false;
    }

    const auto vstate = ave0::VertexLayoutBuilder<ave0::Shape::Vertex>().build(rep);
    ave0::VertexInputState pos_only_vstate;
    pos_only_vstate.bindings   = vstate.bindings;
    pos_only_vstate.attributes = { vstate.attributes.front() };

    if (!m_gp_sh.create(dev, ave0::GraphicsPipelineDesc {
            .layout              = m_pl_shadow.handle(),
            .vertex_shader       = m_sm_sh_v.handle(),
            .fragment_shader     = m_sm_sh_f.handle(),
            .vertex_input        = pos_only_vstate,
            .cull_mode           = VK_CULL_MODE_BACK_BIT,
            .depth_test          = true,
            .depth_write         = true,
            .depth_compare       = VK_COMPARE_OP_LESS_OR_EQUAL,
            .depth_bias_enable   = true,
            .depth_bias_constant = 1.25f,
            .depth_bias_slope    = 1.75f,
            .depth_only          = true,
            .render_pass         = m_shadow_rp.handle()
        }, rep)
     || !m_gp_sh_inst.create(dev, ave0::GraphicsPipelineDesc {
            .layout              = m_pl_shadow.handle(),
            .vertex_shader       = m_sm_sh_iv.handle(),
            .fragment_shader     = m_sm_sh_f.handle(),
            .vertex_input        = pos_only_vstate,
            .cull_mode           = VK_CULL_MODE_BACK_BIT,
            .depth_test          = true,
            .depth_write         = true,
            .depth_compare       = VK_COMPARE_OP_LESS_OR_EQUAL,
            .depth_bias_enable   = true,
            .depth_bias_constant = 1.25f,
            .depth_bias_slope    = 1.75f,
            .depth_only          = true,
            .render_pass         = m_shadow_rp.handle()
        }, rep)) {
        return false;
    }

    const VkRenderPass main_rp = m_use_dyn ? VK_NULL_HANDLE : m_legacy_rp;
    if (!m_gp_fog.create(dev, ave0::GraphicsPipelineDesc {
            .layout          = m_pl_fog.handle(),
            .vertex_shader   = m_sm_fog_v.handle(),
            .fragment_shader = m_sm_fog_f.handle(),
            .vertex_input    = vstate,
            .cull_mode       = VK_CULL_MODE_BACK_BIT,
            .depth_test      = true,
            .depth_write     = true,
            .depth_compare   = VK_COMPARE_OP_LESS,
            .blend_enable    = false,
            .render_pass     = main_rp,
            .color_formats   = { color_format },
            .depth_format    = depth_format
        }, rep)
     || !m_gp_fog_inst.create(dev, ave0::GraphicsPipelineDesc {
            .layout          = m_pl_fog.handle(),
            .vertex_shader   = m_sm_fog_iv.handle(),
            .fragment_shader = m_sm_fog_f.handle(),
            .vertex_input    = vstate,
            .cull_mode       = VK_CULL_MODE_BACK_BIT,
            .depth_test      = true,
            .depth_write     = true,
            .depth_compare   = VK_COMPARE_OP_LESS,
            .blend_enable    = false,
            .render_pass     = main_rp,
            .color_formats   = { color_format },
            .depth_format    = depth_format
        }, rep)
     || !m_gp_water.create(dev, ave0::GraphicsPipelineDesc {
            .layout          = m_pl_fog.handle(),
            .vertex_shader   = m_sm_fog_iv.handle(),
            .fragment_shader = m_sm_fog_f.handle(),
            .vertex_input    = vstate,
            .cull_mode       = VK_CULL_MODE_BACK_BIT,
            .depth_test      = true,
            .depth_write     = false,
            .depth_compare   = VK_COMPARE_OP_LESS,
            .blend_enable    = true,
            .render_pass     = main_rp,
            .color_formats   = { color_format },
            .depth_format    = depth_format
        }, rep)
     || !m_gp_sky.create(dev, ave0::GraphicsPipelineDesc {
            .layout          = m_pl_sky.handle(),
            .vertex_shader   = m_sm_sky_v.handle(),
            .fragment_shader = m_sm_sky_f.handle(),
            .vertex_input    = pos_only_vstate,
            .cull_mode       = VK_CULL_MODE_FRONT_BIT,
            .depth_test      = true,
            .depth_write     = false,
            .depth_compare   = VK_COMPARE_OP_LESS_OR_EQUAL,
            .blend_enable    = false,
            .render_pass     = main_rp,
            .color_formats   = { color_format },
            .depth_format    = depth_format
        }, rep)) {
        return false;
    }

    // 9. Descriptor Sets
    const auto& dp = profile.descriptor_pool();
    const auto sun_w = ave0::DescriptorWrite::image(4, m_shadow_sampler, m_sun_shadow_img, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    const auto pt_w  = ave0::DescriptorWrite::image(14, m_shadow_sampler, m_point_shadow_img, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);

    m_ds_ctrl = dp.allocate_and_write(m_dsl_ctrl.handle(), {
        ave0::DescriptorWrite::ssbo(11, m_control_density_ssbo),
        ave0::DescriptorWrite::ssbo(12, m_control_fields_ssbo)
    }, rep);
    m_ds_cull = dp.allocate_and_write(m_dsl_cull.handle(), {
        ave0::DescriptorWrite::ubo(0, m_ubo),
        ave0::DescriptorWrite::ssbo(12, m_light_mask_ssbo)
    }, rep);
    m_ds_froxel = dp.allocate_and_write(m_dsl_froxel.handle(), {
        ave0::DescriptorWrite::ubo(0, m_ubo),
        sun_w,
        ave0::DescriptorWrite::ssbo(6, m_froxel_inj_ssbo),
        ave0::DescriptorWrite::ssbo(9, m_local_fog_ssbo),
        ave0::DescriptorWrite::image(10, m_linear_sampler, m_atlas_3d),
        ave0::DescriptorWrite::ssbo(11, m_control_density_ssbo),
        ave0::DescriptorWrite::ssbo(12, m_light_mask_ssbo),
        pt_w
    }, rep);
    for (ave0::u32 out = 0; out < 2; ++out) {
        m_ds_temp[out] = dp.allocate_and_write(m_dsl_temp.handle(), {
            ave0::DescriptorWrite::ubo(0, m_ubo),
            ave0::DescriptorWrite::ssbo(6, m_froxel_inj_ssbo),
            ave0::DescriptorWrite::ssbo(7, m_froxel_hist_ssbo[1 - out]),
            ave0::DescriptorWrite::ssbo(8, m_froxel_hist_ssbo[out])
        }, rep);
        m_ds_integ[out] = dp.allocate_and_write(m_dsl_integ.handle(), {
            ave0::DescriptorWrite::ubo(0, m_ubo),
            ave0::DescriptorWrite::ssbo(3, m_froxel_int_ssbo),
            sun_w,
            ave0::DescriptorWrite::ssbo(8, m_froxel_hist_ssbo[out]),
            ave0::DescriptorWrite::ssbo(9, m_local_fog_ssbo),
            ave0::DescriptorWrite::image(10, m_linear_sampler, m_atlas_3d),
            ave0::DescriptorWrite::ssbo(11, m_control_density_ssbo),
            pt_w
        }, rep);
    }
    m_ds_shadow = dp.allocate_and_write(m_dsl_shadow.handle(), {
        ave0::DescriptorWrite::ubo(0, m_ubo),
        ave0::DescriptorWrite::ssbo(2, m_opaque_ssbo)
    }, rep);
    m_ds_sky = dp.allocate_and_write(m_dsl_sky.handle(), {
        ave0::DescriptorWrite::ubo(0, m_ubo),
        ave0::DescriptorWrite::image(1, m_linear_sampler, m_white_tex),
        ave0::DescriptorWrite::ssbo(3, m_froxel_int_ssbo)
    }, rep);

    const auto make_fog_ds = [&](const ave0::Buffer& inst_buf) {
        std::vector<ave0::DescriptorWrite> w {
            ave0::DescriptorWrite::ubo(0, m_ubo),
            ave0::DescriptorWrite::image(1, m_linear_sampler, m_white_tex),
            ave0::DescriptorWrite::ssbo(2, inst_buf),
            ave0::DescriptorWrite::ssbo(3, m_froxel_int_ssbo),
            sun_w,
            ave0::DescriptorWrite::ssbo(9, m_local_fog_ssbo),
            ave0::DescriptorWrite::image(10, m_linear_sampler, m_atlas_3d),
            ave0::DescriptorWrite::ssbo(11, m_control_density_ssbo),
            pt_w,
            ave0::DescriptorWrite::image(15, m_repeat_sampler, m_water_normal)
        };
        for (ave0::u32 i = 0; i < 7; ++i) {
            w.push_back(ave0::DescriptorWrite::image(16 + i, m_repeat_sampler, m_block_normals[i]));
        }
        return dp.allocate_and_write(m_dsl_fog.handle(), w, rep);
    };
    m_ds_fog_opaque = make_fog_ds(m_opaque_ssbo);
    m_ds_fog_water  = make_fog_ds(m_water_ssbo);

    (void)m_query_pool.create(dev, 4, VK_QUERY_TYPE_TIMESTAMP, rep);
    return m_ds_ctrl && m_ds_cull && m_ds_froxel && m_ds_temp[0] && m_ds_integ[0]
        && m_ds_shadow && m_ds_sky && m_ds_fog_opaque && m_ds_fog_water;
}

void FogEngine::apply_preset(int index) {
    apply_scene_preset(index, baseline_settings, baseline_lights, baseline_volumes,
                       settings, scene.lights, scene.fog_volumes);
    reset_temporal_history();
}

void FogEngine::record_frame(
    VkCommandBuffer cmd,
    VkImage color_image,
    VkImageView color_view,
    VkImage depth_image,
    VkImageView depth_view,
    VkFramebuffer legacy_fb,
    VkExtent2D extent,
    const ave0::vec3& cam_pos,
    const ave0::mat4& view,
    const ave0::mat4& proj,
    ave0::f32 time_sec,
    ave0::f32 dt,
    bool manual_srgb_encode,
    bool transition_to_present,
    const std::function<void(VkCommandBuffer)>& overlay_fn
) {
    const auto& dev = *m_device;
    ave0::GraphicsContext gc(dev, cmd);

    if (settings.anim_period > 0.01f) {
        m_fog_phase = std::fmod(m_fog_phase + dt * (2.0f * std::numbers::pi_v<ave0::f32> / settings.anim_period),
                                2.0f * std::numbers::pi_v<ave0::f32>);
    }

    // 1. Select up to max_shadow_lights closest enabled point lights
    std::vector<ave0::u32> active_shadow_lights;
    for (ave0::u32 i = 0; i < scene.lights.size(); ++i) {
        if (scene.lights[i].enabled && scene.lights[i].cast_shadow && settings.local_lights_enabled && settings.point_shadows_enabled) {
            active_shadow_lights.push_back(i);
        }
    }
    std::ranges::sort(active_shadow_lights, [&](ave0::u32 a, ave0::u32 b) {
        const auto da = glm::dot(scene.lights[a].position - cam_pos, scene.lights[a].position - cam_pos);
        const auto db = glm::dot(scene.lights[b].position - cam_pos, scene.lights[b].position - cam_pos);
        return da < db;
    });
    if (active_shadow_lights.size() > max_shadow_lights) active_shadow_lights.resize(max_shadow_lights);

    std::array<ave0::i32, max_local_lights> light_shadow_base;
    light_shadow_base.fill(-1);
    for (ave0::u32 slot = 0; slot < active_shadow_lights.size(); ++slot) {
        light_shadow_base[active_shadow_lights[slot]] = static_cast<ave0::i32>(slot * point_shadow_faces);
    }

    // 2. Pack LocalFogUpload & Control Fields
    LocalFogUpload local_upload {};
    std::array<GpuFogControlField, max_local_fog_volumes> ctrl_fields {};
    std::vector<ave0::u32> dispatch_ctrl_slots;
    ave0::u32 active_vol_count = 0;
    for (auto& vol : scene.fog_volumes) {
        if (!vol.enabled || active_vol_count >= max_local_fog_volumes) continue;
        const ave0::u32 slot = active_vol_count++;
        auto& dst = local_upload.entries[slot];
        dst.world_to_local = make_volume_world_to_local(vol);
        dst.scattering     = ave0::vec4(vol.color, vol.albedo);
        dst.params         = ave0::vec4(vol.density, vol.edge_fade, static_cast<ave0::f32>(vol.shape), 0.0f);
        dst.bounds         = ave0::vec4(vol.pos, glm::length(vol.scale) * 0.5f);
        if (vol.control.enabled && !vol.control.points.empty()) {
            dst.atlas_scale.w = static_cast<ave0::f32>(slot + 1);
            local_upload.counts.y |= (1u << slot);
            if (vol.control.animated && vol.control.period > 0.01f) {
                vol.control.cycle = std::fmod(vol.control.cycle + static_cast<ave0::f64>(dt) / vol.control.period, 1.0);
            }
            const ave0::f32 angle = static_cast<ave0::f32>(vol.control.cycle * 2.0 * std::numbers::pi);
            auto& cf = ctrl_fields[slot];
            const ave0::u32 pcnt = static_cast<ave0::u32>(std::min<ave0::usize>(vol.control.points.size(), max_fog_control_points));
            cf.info         = ave0::uvec4(pcnt, static_cast<ave0::u32>(vol.control.seed), static_cast<ave0::u32>(vol.control.octaves), 0u);
            cf.noise        = ave0::vec4(vol.control.noise_scale, vol.control.noise_strength, 0.0f, 0.0f);
            cf.noise_offset = ave0::vec4(std::cos(angle) * 0.25f, std::sin(angle) * 0.15f, std::sin(angle) * 0.25f, 0.0f);
            for (ave0::u32 pi = 0; pi < pcnt; ++pi) {
                const auto& sp = vol.control.points[pi];
                const ave0::f32 a = angle * static_cast<ave0::f32>(sp.frequency) + sp.phase;
                const ave0::vec3 pos = glm::clamp(sp.position + ave0::vec3(std::cos(a), std::sin(a), std::cos(a + 1.0f)) * sp.amplitude,
                                                  ave0::vec3(0.0f), ave0::vec3(1.0f));
                cf.points[pi].position_radius  = ave0::vec4(pos, sp.radius);
                cf.points[pi].density_softness = ave0::vec4(sp.density, sp.softness, 0.0f, 0.0f);
            }
            dispatch_ctrl_slots.push_back(slot);
        }
    }
    local_upload.counts.x = active_vol_count;
    (void)m_local_fog_ssbo.write(&local_upload, sizeof(local_upload), 0);
    if (!dispatch_ctrl_slots.empty()) {
        (void)m_control_fields_ssbo.write(ctrl_fields.data(), sizeof(ctrl_fields), 0);
    }

    // 3. Pack CameraFogUbo
    const ave0::mat4 sun_vp = compute_sun_shadow_matrix(settings.sun_direction, settings.sun_extent);
    const ave0::mat4 view_proj = proj * view;
    CameraFogUbo ubo {};
    ubo.view               = view;
    ubo.proj               = proj;
    ubo.fog_color          = ave0::vec4(settings.fog_color, 1.0f);
    ubo.fog_params         = ave0::vec4(settings.fog_start, 300.0f, settings.mist_density, settings.noise_amount);
    ubo.camera_position    = ave0::vec4(cam_pos, 1.0f);
    ubo.light_direction    = ave0::vec4(glm::normalize(settings.sun_direction), settings.ambient);
    ubo.light_color        = ave0::vec4(settings.sun_color, settings.specular ? 1.0f : 0.0f);
    ubo.fog_extra          = ave0::vec4(settings.height_falloff, settings.ground_y, settings.noise_scale, settings.density);
    ubo.fog_anim           = ave0::vec4(m_fog_phase, settings.anim_amplitude, settings.anim_frequency, settings.near_cutoff ? 1.0f : 0.0f);
    ubo.inverse_view_proj  = glm::inverse(view_proj);
    ubo.froxel_grid        = ave0::vec4(static_cast<ave0::f32>(kFroxelX), static_cast<ave0::f32>(kFroxelY), static_cast<ave0::f32>(kFroxelZ), 1.0f);
    ubo.light_view_proj[0] = sun_vp;
    ubo.light_view_proj[1] = ave0::mat4(1.0f);
    ubo.previous_view      = m_history_valid ? m_prev_view : view;
    ubo.previous_view_proj = m_history_valid ? m_prev_view_proj : view_proj;
    ubo.shadow_params      = ave0::vec4(settings.shadows ? 1.0f : 0.0f, settings.shadow_bias, settings.normal_bias, static_cast<ave0::f32>(settings.surface_shadow_radius));
    ubo.local_light_info   = ave0::vec4(static_cast<ave0::f32>(scene.lights.size()), static_cast<ave0::f32>(active_shadow_lights.size()),
                                        settings.local_lights_enabled ? 1.0f : 0.0f, settings.point_shadows_enabled ? 1.0f : 0.0f);
    for (ave0::u32 i = 0; i < scene.lights.size() && i < max_local_lights; ++i) {
        const auto& l = scene.lights[i];
        ubo.local_light_position_range[i]  = ave0::vec4(l.position, l.range);
        ubo.local_light_color_intensity[i] = ave0::vec4(l.color, l.enabled ? l.intensity : 0.0f);
        ubo.local_light_params[i]          = ave0::vec4(l.radius, static_cast<ave0::f32>(light_shadow_base[i]), l.enabled ? 1.0f : 0.0f, 0.0f);
    }
    ubo.volume_params  = ave0::vec4(settings.anisotropy, settings.scattering_albedo, settings.sunlight_path, static_cast<ave0::f32>(settings.light_steps));
    ubo.fog_shape      = ave0::vec4(static_cast<ave0::f32>(settings.weather), settings.layer_center, settings.layer_thickness, settings.wind_speed);
    ubo.temporal       = ave0::vec4(settings.temporal ? settings.history_weight : 0.0f, m_history_valid ? 1.0f : 0.0f,
                                    static_cast<ave0::f32>(m_frame_counter), static_cast<ave0::f32>(settings.debug));
    ubo.local_fog_info = ave0::vec4(static_cast<ave0::f32>(active_vol_count), 0.0f, 0.0f, 0.0f);
    ubo.display_params = ave0::vec4(settings.exposure_ev, settings.tone_mapping ? 1.0f : 0.0f, manual_srgb_encode ? 1.0f : 0.0f, 0.0f);
    ubo.surface_params = ave0::vec4(time_sec, settings.surface_wind, settings.water_normal, 0.78f);
    (void)m_ubo.write(&ubo, sizeof(ubo), 0);

    // 4. Begin GPU Timestamps
    if (m_query_pool.valid()) {
        m_query_pool.cmd_reset(cmd, 0, 4);
        m_query_pool.cmd_write_timestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0);
    }

    // 5. Shadow Passes (Sun 2048 + Point Cube Faces 512)
    const auto draw_shadow_casters = [&](const ave0::mat4& lv_proj) {
        if (!scene.opaque_instances.empty()) {
            gc.bind_graphics_pipeline(m_gp_sh_inst);
            gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_GRAPHICS, m_pl_shadow, 0, std::array { m_ds_shadow });
            const ShadowPushConstants pc { ave0::mat4(1.0f), lv_proj };
            gc.push_constants(m_pl_shadow, VK_SHADER_STAGE_VERTEX_BIT, pc);
            gc.bind_vertex_buffer(m_cube_vb);
            gc.bind_index_buffer(m_cube_ib);
            gc.draw_indexed(36, static_cast<ave0::u32>(scene.opaque_instances.size()));
        }
        gc.bind_graphics_pipeline(m_gp_sh);
        gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_GRAPHICS, m_pl_shadow, 0, std::array { m_ds_shadow });
        for (const auto& item : scene.direct_draws) {
            if (!item.cast_shadow || item.draw_data.base_color.w > 0.0f) continue;
            if (item.is_dragon && m_dragon_index_count == 0) continue;
            const ShadowPushConstants pc { item.draw_data.model, lv_proj };
            gc.push_constants(m_pl_shadow, VK_SHADER_STAGE_VERTEX_BIT, pc);
            if (item.is_dragon) {
                gc.bind_vertex_buffer(m_dragon_vb);
                gc.bind_index_buffer(m_dragon_ib);
                gc.draw_indexed(m_dragon_index_count);
            } else {
                gc.bind_vertex_buffer(m_cube_vb);
                gc.bind_index_buffer(m_cube_ib);
                gc.draw_indexed(36);
            }
        }
    };

    {
        VkClearValue clear {};
        clear.depthStencil = { 1.0f, 0 };
        VkRenderPassBeginInfo rpbi {};
        rpbi.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rpbi.renderPass      = m_shadow_rp.handle();
        rpbi.framebuffer     = m_sun_shadow_fb.handle();
        rpbi.renderArea      = { { 0, 0 }, { sun_shadow_resolution, sun_shadow_resolution } };
        rpbi.clearValueCount = 1;
        rpbi.pClearValues    = &clear;
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        gc.set_viewport_scissor({ sun_shadow_resolution, sun_shadow_resolution });
        if (settings.shadows) draw_shadow_casters(sun_vp);
        vkCmdEndRenderPass(cmd);
    }

    // Point light cube shadows (6 faces per slot; unused slots cleared on first frame to enter READ_ONLY layout)
    static constexpr std::array<ave0::vec3, 6> face_dir {
        ave0::vec3(1, 0, 0), ave0::vec3(-1, 0, 0), ave0::vec3(0, 1, 0),
        ave0::vec3(0, -1, 0), ave0::vec3(0, 0, 1), ave0::vec3(0, 0, -1)
    };
    static constexpr std::array<ave0::vec3, 6> face_up {
        ave0::vec3(0, -1, 0), ave0::vec3(0, -1, 0), ave0::vec3(0, 0, 1),
        ave0::vec3(0, 0, -1), ave0::vec3(0, -1, 0), ave0::vec3(0, -1, 0)
    };
    for (ave0::u32 slot = 0; slot < max_shadow_lights; ++slot) {
        const bool has_light = (slot < active_shadow_lights.size());
        if (!has_light && m_point_shadows_initialized) continue;
        ave0::mat4 pt_proj(1.0f);
        ave0::vec3 lpos(0.0f);
        if (has_light) {
            const auto& l = scene.lights[active_shadow_lights[slot]];
            lpos = l.position;
            pt_proj = glm::perspectiveRH_ZO(glm::radians(90.0f), 1.0f, 0.05f, std::max(l.range, 0.2f));
            pt_proj[1][1] *= -1.0f;
        }
        for (ave0::u32 f = 0; f < point_shadow_faces; ++f) {
            const ave0::u32 layer = slot * point_shadow_faces + f;
            VkClearValue clear {};
            clear.depthStencil = { 1.0f, 0 };
            VkRenderPassBeginInfo rpbi {};
            rpbi.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            rpbi.renderPass      = m_shadow_rp.handle();
            rpbi.framebuffer     = m_point_shadow_fbs[layer].handle();
            rpbi.renderArea      = { { 0, 0 }, { point_shadow_resolution, point_shadow_resolution } };
            rpbi.clearValueCount = 1;
            rpbi.pClearValues    = &clear;
            vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            gc.set_viewport_scissor({ point_shadow_resolution, point_shadow_resolution });
            if (has_light) {
                const ave0::mat4 lv = glm::lookAtRH(lpos, lpos + face_dir[f], face_up[f]);
                draw_shadow_casters(pt_proj * lv);
            }
            vkCmdEndRenderPass(cmd);
        }
    }
    m_point_shadows_initialized = true;

    if (m_query_pool.valid()) m_query_pool.cmd_write_timestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 1);

    // 6. Control Density Compute (if any local fog control fields are active)
    if (!dispatch_ctrl_slots.empty()) {
        gc.bind_compute_pipeline(m_cp_ctrl);
        gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, m_pl_ctrl, 0, std::array { m_ds_ctrl });
        const ave0::u32 g = (fog_control_grid_size + 3) / 4;
        for (const ave0::u32 slot : dispatch_ctrl_slots) {
            const ave0::uvec4 pc(slot);
            gc.push_constants(m_pl_ctrl, VK_SHADER_STAGE_COMPUTE_BIT, pc);
            gc.dispatch(g, g, g);
        }
        ave0::UploadContext::cmd_memory_barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    }

    // 7. 4-Stage Temporal Froxel Compute Pipeline
    const ave0::u32 out_hist = m_hist_idx;
    gc.bind_compute_pipeline(m_cp_cull);
    gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, m_pl_cull, 0, std::array { m_ds_cull });
    gc.dispatch((kFroxelX + 7) / 8, (kFroxelY + 7) / 8, 1);
    ave0::UploadContext::cmd_memory_barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

    gc.bind_compute_pipeline(m_cp_froxel);
    gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, m_pl_froxel, 0, std::array { m_ds_froxel });
    gc.dispatch((kFroxelX + 3) / 4, (kFroxelY + 3) / 4, (kFroxelZ + 3) / 4);
    ave0::UploadContext::cmd_memory_barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

    gc.bind_compute_pipeline(m_cp_temp);
    gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, m_pl_temp, 0, std::array { m_ds_temp[out_hist] });
    gc.dispatch((kFroxelX + 3) / 4, (kFroxelY + 3) / 4, (kFroxelZ + 3) / 4);
    ave0::UploadContext::cmd_memory_barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

    gc.bind_compute_pipeline(m_cp_integ);
    gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, m_pl_integ, 0, std::array { m_ds_integ[out_hist] });
    gc.dispatch((kFroxelX + 7) / 8, (kFroxelY + 7) / 8, 1);
    ave0::UploadContext::cmd_memory_barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

    if (m_query_pool.valid()) m_query_pool.cmd_write_timestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 2);

    // 8. Main Graphics Pass (Voxel Island + Dragon + Torches + Skybox + Water + ImGui)
    if (m_use_dyn) {
        ave0::UploadContext::cmd_transition_image_layout(cmd, color_image, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        ave0::UploadContext::cmd_transition_image_layout(cmd, depth_image, VK_IMAGE_ASPECT_DEPTH_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);

        VkRenderingAttachmentInfo color_att {};
        color_att.sType            = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        color_att.imageView        = color_view;
        color_att.imageLayout      = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color_att.loadOp           = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color_att.storeOp          = VK_ATTACHMENT_STORE_OP_STORE;
        color_att.clearValue.color = {{ 0.05f, 0.07f, 0.12f, 1.0f }};

        VkRenderingAttachmentInfo depth_att {};
        depth_att.sType                   = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        depth_att.imageView               = depth_view;
        depth_att.imageLayout             = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth_att.loadOp                  = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth_att.storeOp                 = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth_att.clearValue.depthStencil = { 1.0f, 0 };

        VkRenderingInfo rinfo {};
        rinfo.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
        rinfo.renderArea           = { { 0, 0 }, extent };
        rinfo.layerCount           = 1;
        rinfo.colorAttachmentCount = 1;
        rinfo.pColorAttachments    = &color_att;
        rinfo.pDepthAttachment     = &depth_att;
        dev.cmd_begin_rendering(cmd, rinfo);
    } else {
        std::array<VkClearValue, 2> clears {};
        clears[0].color        = {{ 0.05f, 0.07f, 0.12f, 1.0f }};
        clears[1].depthStencil = { 1.0f, 0 };
        VkRenderPassBeginInfo rpbi {};
        rpbi.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rpbi.renderPass      = m_legacy_rp;
        rpbi.framebuffer     = legacy_fb;
        rpbi.renderArea      = { { 0, 0 }, extent };
        rpbi.clearValueCount = static_cast<ave0::u32>(clears.size());
        rpbi.pClearValues    = clears.data();
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    }

    gc.set_viewport_scissor(extent);

    // 8a. Instanced Opaque Voxel Island
    if (!scene.opaque_instances.empty()) {
        gc.bind_graphics_pipeline(m_gp_fog_inst);
        gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_GRAPHICS, m_pl_fog, 0, std::array { m_ds_fog_opaque });
        gc.bind_vertex_buffer(m_cube_vb);
        gc.bind_index_buffer(m_cube_ib);
        gc.draw_indexed(36, static_cast<ave0::u32>(scene.opaque_instances.size()));
    }

    // 8b. Direct Draws (Stanford Dragon + Torches + Lanterns)
    gc.bind_graphics_pipeline(m_gp_fog);
    gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_GRAPHICS, m_pl_fog, 0, std::array { m_ds_fog_opaque });
    for (const auto& item : scene.direct_draws) {
        if (item.is_dragon && m_dragon_index_count == 0) continue;
        gc.push_constants(m_pl_fog, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, item.draw_data);
        if (item.is_dragon) {
            gc.bind_vertex_buffer(m_dragon_vb);
            gc.bind_index_buffer(m_dragon_ib);
            gc.draw_indexed(m_dragon_index_count);
        } else {
            gc.bind_vertex_buffer(m_cube_vb);
            gc.bind_index_buffer(m_cube_ib);
            gc.draw_indexed(36);
        }
    }

    // 8c. Volumetric Skybox
    gc.bind_graphics_pipeline(m_gp_sky);
    gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_GRAPHICS, m_pl_sky, 0, std::array { m_ds_sky });
    const ave0::vec4 sky_params(settings.sky_exposure, 0.0f, 0.0f, 0.0f);
    gc.push_constants(m_pl_sky, VK_SHADER_STAGE_FRAGMENT_BIT, sky_params);
    gc.bind_vertex_buffer(m_cube_vb);
    gc.bind_index_buffer(m_cube_ib);
    gc.draw_indexed(36);

    // 8d. Alpha-blended Water Pond (after opaque & skybox!)
    if (!scene.water_instances.empty()) {
        gc.bind_graphics_pipeline(m_gp_water);
        gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_GRAPHICS, m_pl_fog, 0, std::array { m_ds_fog_water });
        gc.bind_vertex_buffer(m_cube_vb);
        gc.bind_index_buffer(m_cube_ib);
        gc.draw_indexed(36, static_cast<ave0::u32>(scene.water_instances.size()));
    }

    // 8e. Optional ImGui Overlay
    if (overlay_fn) overlay_fn(cmd);

    if (m_use_dyn) {
        dev.cmd_end_rendering(cmd);
        if (transition_to_present) {
            ave0::UploadContext::cmd_transition_image_layout(cmd, color_image, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        }
    } else {
        vkCmdEndRenderPass(cmd);
    }

    if (m_query_pool.valid()) m_query_pool.cmd_write_timestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 3);

    m_prev_view      = view;
    m_prev_view_proj = view_proj;
    m_history_valid  = true;
    m_hist_idx       = 1 - m_hist_idx;
    ++m_frame_counter;
}

void FogEngine::read_gpu_timings(FogGpuTimings& out) const {
    if (!m_query_pool.valid() || !m_profile) return;
    const auto ts = m_query_pool.get_results(0, 4);
    if (ts.size() < 4) return;
    const ave0::f64 ns_per_tick = static_cast<ave0::f64>(m_profile->physical_device().info().properties.limits.timestampPeriod);
    out.shadows_ms = static_cast<ave0::f64>(ts[1] - ts[0]) * ns_per_tick / 1e6;
    out.froxel_ms  = static_cast<ave0::f64>(ts[2] - ts[1]) * ns_per_tick / 1e6;
    out.main_ms    = static_cast<ave0::f64>(ts[3] - ts[2]) * ns_per_tick / 1e6;
    out.total_ms   = static_cast<ave0::f64>(ts[3] - ts[0]) * ns_per_tick / 1e6;
}

void FogEngine::destroy() noexcept {
    if (m_device && m_device->valid()) m_device->wait_idle();
    m_query_pool.destroy();
    m_gp_sky.destroy(); m_gp_water.destroy(); m_gp_fog_inst.destroy(); m_gp_fog.destroy();
    m_gp_sh_inst.destroy(); m_gp_sh.destroy();
    m_cp_integ.destroy(); m_cp_temp.destroy(); m_cp_froxel.destroy(); m_cp_cull.destroy(); m_cp_ctrl.destroy();
    m_pl_sky.destroy(); m_pl_fog.destroy(); m_pl_shadow.destroy();
    m_pl_integ.destroy(); m_pl_temp.destroy(); m_pl_froxel.destroy(); m_pl_cull.destroy(); m_pl_ctrl.destroy();
    m_dsl_sky.destroy(); m_dsl_fog.destroy(); m_dsl_shadow.destroy();
    m_dsl_integ.destroy(); m_dsl_temp.destroy(); m_dsl_froxel.destroy(); m_dsl_cull.destroy(); m_dsl_ctrl.destroy();
    m_sm_sky_f.destroy(); m_sm_sky_v.destroy();
    m_sm_fog_f.destroy(); m_sm_fog_iv.destroy(); m_sm_fog_v.destroy();
    m_sm_sh_f.destroy(); m_sm_sh_iv.destroy(); m_sm_sh_v.destroy();
    m_sm_integ.destroy(); m_sm_temp.destroy(); m_sm_froxel.destroy(); m_sm_cull.destroy(); m_sm_ctrl.destroy();
    m_froxel_int_ssbo.destroy(); m_froxel_hist_ssbo[0].destroy(); m_froxel_hist_ssbo[1].destroy();
    m_froxel_inj_ssbo.destroy(); m_light_mask_ssbo.destroy(); m_control_density_ssbo.destroy();
    m_control_fields_ssbo.destroy(); m_local_fog_ssbo.destroy(); m_ubo.destroy();
    m_point_shadow_fbs.clear(); m_sun_shadow_fb.destroy(); m_shadow_rp.destroy();
    m_point_layer_views.clear(); m_point_shadow_img.destroy(); m_sun_shadow_img.destroy();
    m_shadow_sampler.destroy(); m_repeat_sampler.destroy(); m_linear_sampler.destroy();
    m_atlas_3d.destroy();
    for (auto& img : m_block_normals) img.destroy();
    m_water_normal.destroy(); m_white_tex.destroy();
    m_water_ssbo.destroy(); m_opaque_ssbo.destroy();
    m_dragon_ib.destroy(); m_dragon_vb.destroy();
    m_cube_ib.destroy(); m_cube_vb.destroy();
    m_dragon_index_count = 0;
    m_point_shadows_initialized = false;
    m_history_valid = false;
    m_device = nullptr;
    m_profile = nullptr;
}

} // namespace fog0

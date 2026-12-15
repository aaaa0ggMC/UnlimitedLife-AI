#include "fog_types.h"

#include <alib0/clock.h>
#include <alib0/ecs.h>
#include <glm/gtc/matrix_transform.hpp>

#include <imgui.h>
#if !defined(__ANDROID__)
#include <imgui_impl_glfw.h>
#endif
#include <imgui_impl_vulkan.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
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
    };

    struct MaterialComp {
        ave0::vec3 color { 0.8f };
        ave0::f32 emission { 0.0f };
        ave0::f32 specular { 0.35f };
        ave0::f32 shininess { 32.0f };
        bool is_sphere { false };
        int lantern_slot { -1 }; // 0 or 1 for animated orbiting lanterns
    };

    struct InteractiveParams {
        ave0::f32 base_density { 0.032f };
        ave0::f32 mist_density { 0.045f };
        ave0::f32 height_falloff { 0.32f };
        ave0::f32 anisotropy { 0.55f };
        ave0::f32 albedo { 0.90f };
        ave0::f32 exposure_ev { 0.25f };
        ave0::f32 sun_elevation_deg { 26.0f };
        ave0::f32 sun_azimuth_deg { -35.0f };
        ave0::f32 fog_color[3] { 0.62f, 0.74f, 0.88f };
        bool tone_mapping { true };
        bool animate_lights { true };
        ave0::f32 warm_intensity { 28.0f };
        ave0::f32 cyan_intensity { 24.0f };
        bool ui_visible { true };
    };

} // namespace

int run_interactive(
    std::string_view asset_root,
    ave0::u32 width,
    ave0::u32 height,
    bool enable_validation
) {
#if defined(__ANDROID__)
    (void)asset_root; (void)width; (void)height; (void)enable_validation;
    std::cerr << "[fog0] Interactive GLFW window is desktop-only; use Android native activity on Android.\n";
    return 1;
#else
    try {
        ave0::Context ctx;
        ave0::Error err;
        ave0::Reporter rep(err);

        ave0::GlfwWindow window;
        require_ok(window.create(ave0::CreateWindowInfo {
            .ctx    = &ctx,
            .title  = "AVE0 · Volumetric Fog (ImGui + Froxel + Dynamic Rendering)",
            .width  = width,
            .height = height,
            .style  = ave0::WindowStyle::Resizable
        }, rep), "Failed to create GLFW window (is DISPLAY / WAYLAND_DISPLAY available?)");

        ave0::Input input;
        window.bind_input(&input);

        bool framebuffer_resized = false;
        window.on_resize([&](ave0::u32, ave0::u32) { framebuffer_resized = true; });

        ave0::ProfileSpec spec {};
        spec.ctx = &ctx;
        spec.window = &window;
        spec.instance.app_name = "fog0 interactive";
        spec.instance.enable_validation = enable_validation;
        spec.swapchain.enable_depth = true;

        ave0::RenderProfile profile;
        require_ok(profile.build(spec, rep), "RenderProfile::build failed");
        std::cout << "\n" << profile.report().to_table().str() << "\n";

        const auto& dev = profile.device();
        const bool use_dyn = dev.using_dynamic_rendering();
        const VkFormat color_fmt = profile.swapchain().format();
        const VkFormat depth_fmt = profile.depth_image().format();

        // 1. Initialize ImGui (GLFW + Vulkan)
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGui::StyleColorsDark();
        ImGui_ImplGlfw_InitForVulkan(window.glfw_handle(), true);

        VkPipelineRenderingCreateInfo imgui_dyn {};
        imgui_dyn.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        imgui_dyn.colorAttachmentCount    = 1;
        imgui_dyn.pColorAttachmentFormats = &color_fmt;
        imgui_dyn.depthAttachmentFormat   = depth_fmt;

        ImGui_ImplVulkan_InitInfo vk_ui {};
        vk_ui.ApiVersion          = profile.instance().api_version().to_vk();
        vk_ui.Instance            = profile.instance().handle();
        vk_ui.PhysicalDevice      = profile.physical_device().handle();
        vk_ui.Device              = dev.handle();
        vk_ui.QueueFamily         = dev.queue_families().graphics.value_or(0);
        vk_ui.Queue               = dev.graphics_queue();
        vk_ui.DescriptorPoolSize  = 32;
        vk_ui.MinImageCount       = 2;
        vk_ui.ImageCount          = std::max<ave0::u32>(2, profile.swapchain().image_count());
        vk_ui.UseDynamicRendering = use_dyn;
        if (use_dyn) {
            vk_ui.PipelineInfoMain.PipelineRenderingCreateInfo = imgui_dyn;
        } else {
            vk_ui.PipelineInfoMain.RenderPass = profile.render_pass().handle();
        }
        require_ok(ImGui_ImplVulkan_Init(&vk_ui), "ImGui_ImplVulkan_Init failed");

        struct ImGuiGuard {
            const ave0::Device* d;
            ~ImGuiGuard() {
                if (d) d->wait_idle();
                ImGui_ImplVulkan_Shutdown();
                ImGui_ImplGlfw_Shutdown();
                ImGui::DestroyContext();
            }
        } imgui_guard { &dev };

        // 2. Build ECS scene
        alib0::ecs::EntityManager ecs;
        const auto spawn = [&](ave0::vec3 pos, ave0::vec3 scale, ave0::vec3 color, ave0::f32 emission = 0.0f, bool sphere = false, int slot = -1) {
            auto e = ecs.create_entity();
            ecs.add_component<TransformComp>(e, TransformComp { .pos = pos, .scale = scale });
            ecs.add_component<MaterialComp>(e, MaterialComp {
                .color = color, .emission = emission, .is_sphere = sphere, .lantern_slot = slot
            });
        };
        spawn({ 0.0f, -0.5f, 0.0f },   { 80.0f, 1.0f, 80.0f }, { 0.24f, 0.30f, 0.22f });
        spawn({ -4.5f, 2.5f, -4.0f },  { 2.0f, 6.0f, 2.0f },   { 0.55f, 0.58f, 0.62f });
        spawn({  4.5f, 3.0f, -6.0f },  { 2.2f, 7.0f, 2.2f },   { 0.52f, 0.50f, 0.48f });
        spawn({  0.0f, 1.8f, -10.0f }, { 4.0f, 4.5f, 1.5f },   { 0.48f, 0.52f, 0.58f });
        spawn({ -8.0f, 2.0f, -12.0f }, { 2.5f, 5.0f, 2.5f },   { 0.45f, 0.47f, 0.50f });
        spawn({  8.0f, 2.2f, -11.0f }, { 2.5f, 5.5f, 2.5f },   { 0.47f, 0.44f, 0.42f });
        spawn({ -2.0f, 1.8f, -2.5f },  { 0.40f, 0.40f, 0.40f }, { 1.0f, 0.52f, 0.16f }, 12.0f, true, 0);
        spawn({  2.5f, 2.0f, -4.0f },  { 0.40f, 0.40f, 0.40f }, { 0.22f, 0.68f, 1.0f }, 10.0f, true, 1);

        // 3. Upload Prefab meshes
        const auto cube   = ave0::Prefab::cube(1.0f);
        const auto sphere = ave0::Prefab::sphere(16, 1.0f);
        const auto upload_mesh = [&](const ave0::Shape& sh, ave0::Buffer& vb, ave0::Buffer& ib) {
            const auto vbytes = static_cast<VkDeviceSize>(sh.vertices.size() * sizeof(ave0::Shape::Vertex));
            const auto ibytes = static_cast<VkDeviceSize>(sh.indices.size() * sizeof(ave0::u32));
            vb = ave0::Buffer::create_vertex(dev, vbytes, rep);
            ib = ave0::Buffer::create_index(dev, ibytes, rep);
            require_ok(vb.valid() && ib.valid(), "Mesh buffer alloc failed");
            require_ok(profile.upload_context().upload_buffer(sh.vertices.data(), vbytes, vb, 0, rep), "VB upload failed");
            require_ok(profile.upload_context().upload_buffer(sh.indices.data(), ibytes, ib, 0, rep), "IB upload failed");
        };
        ave0::Buffer cube_vb, cube_ib, sphere_vb, sphere_ib;
        upload_mesh(cube, cube_vb, cube_ib);
        upload_mesh(sphere, sphere_vb, sphere_ib);

        // 4. Froxel compute buffers & dummy textures
        constexpr ave0::u32 fx = 80, fy = 45, fz = 64;
        constexpr ave0::usize froxel_cells  = ave0::usize(fx) * fy * fz;
        constexpr ave0::usize control_cells = ave0::usize(fog_control_grid_size) * fog_control_grid_size * fog_control_grid_size;

        auto camera_ubo      = ave0::Buffer::create_uniform(dev, sizeof(CameraFogUbo), rep);
        auto froxel_inj      = ave0::Buffer::create_storage(dev, froxel_cells * sizeof(ave0::vec4), ave0::MemoryUsage::GpuOnly, rep);
        auto froxel_int      = ave0::Buffer::create_storage(dev, ave0::usize(fx) * fy * (fz + 2) * sizeof(ave0::vec4), ave0::MemoryUsage::GpuOnly, rep);
        auto light_mask      = ave0::Buffer::create_storage(dev, ave0::usize(fx) * fy * sizeof(ave0::u32), ave0::MemoryUsage::GpuOnly, rep);
        auto media_buf       = ave0::Buffer::create_storage(dev, sizeof(LocalFogUpload), ave0::MemoryUsage::CpuToGpu, rep);
        auto control_density = ave0::Buffer::create_storage(dev, control_cells * sizeof(ave0::f32), ave0::MemoryUsage::GpuOnly, rep);

        LocalFogUpload media {};
        require_ok(media_buf.write(&media, sizeof(media), 0, rep), "media_buf write failed");

        ave0::Image white_tex, flat_normal, shadow_tex, point_shadow, atlas_3d;
        require_ok(white_tex.create(dev, { .width = 1, .height = 1, .format = VK_FORMAT_R8G8B8A8_UNORM, .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT }, rep)
                && flat_normal.create(dev, { .width = 1, .height = 1, .format = VK_FORMAT_R8G8B8A8_UNORM, .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT }, rep)
                && shadow_tex.create(dev, { .width = 1, .height = 1, .format = VK_FORMAT_R8_UNORM, .usage = VK_IMAGE_USAGE_SAMPLED_BIT }, rep)
                && point_shadow.create(dev, { .width = 1, .height = 1, .array_layers = 6, .format = VK_FORMAT_R8_UNORM, .usage = VK_IMAGE_USAGE_SAMPLED_BIT }, rep)
                && atlas_3d.create(dev, { .width = 1, .height = 1, .depth = 1, .image_type = VK_IMAGE_TYPE_3D, .format = VK_FORMAT_R8_UNORM, .usage = VK_IMAGE_USAGE_SAMPLED_BIT }, rep),
            "Dummy image creation failed");

        const std::array<ave0::u8, 4> px_white { 255, 255, 255, 255 };
        const std::array<ave0::u8, 4> px_norm  { 128, 128, 255, 255 };
        require_ok(profile.upload_context().upload_image(px_white.data(), 4, white_tex, rep)
                && profile.upload_context().upload_image(px_norm.data(), 4, flat_normal, rep),
            "Dummy texture upload failed");
        require_ok(profile.upload_context().submit_immediate([&](VkCommandBuffer cmd) {
            ave0::UploadContext::cmd_transition_image_layout(cmd, shadow_tex.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1);
            ave0::UploadContext::cmd_transition_image_layout(cmd, point_shadow.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 6);
            ave0::UploadContext::cmd_transition_image_layout(cmd, atlas_3d.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1);
        }, rep), "Dummy transitions failed");

        ave0::Sampler sampler;
        require_ok(sampler.create(dev, {}, rep), "Sampler creation failed");

        // 5. Shaders & Pipelines
        const auto shader_path = [&](std::string_view name) { return std::format("{}/shaders/{}", asset_root, name); };
        ave0::ShaderModule sm_cull, sm_froxel, sm_integ, sm_sky_v, sm_sky_f, sm_fog_v, sm_fog_f;
        require_ok(sm_cull.create_from_file(dev, shader_path("light-cull.spv"), rep)
                && sm_froxel.create_from_file(dev, shader_path("froxel.spv"), rep)
                && sm_integ.create_from_file(dev, shader_path("froxel-integrate.spv"), rep)
                && sm_sky_v.create_from_file(dev, shader_path("sky-vert.spv"), rep)
                && sm_sky_f.create_from_file(dev, shader_path("sky-frag.spv"), rep)
                && sm_fog_v.create_from_file(dev, shader_path("fog-vert.spv"), rep)
                && sm_fog_f.create_from_file(dev, shader_path("fog-frag.spv"), rep),
            "Shader load failed");

        ave0::DescriptorSetLayout dsl_cull, dsl_froxel, dsl_integ, dsl_sky, dsl_fog;
        require_ok(dsl_cull.create(dev, {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(12, VK_SHADER_STAGE_COMPUTE_BIT)
        }, rep), "dsl_cull failed");
        require_ok(dsl_froxel.create(dev, {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(4, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(6, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(9, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(10, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(11, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(12, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(14, VK_SHADER_STAGE_COMPUTE_BIT)
        }, rep), "dsl_froxel failed");
        require_ok(dsl_integ.create(dev, {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(3, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(4, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(8, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(9, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(10, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(11, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(14, VK_SHADER_STAGE_COMPUTE_BIT)
        }, rep), "dsl_integ failed");
        require_ok(dsl_sky.create(dev, {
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
        ave0::PipelineLayout pl_cull, pl_froxel, pl_integ, pl_sky, pl_fog;
        ave0::ComputePipeline cp_cull, cp_froxel, cp_integ;
        require_ok(pl_cull.create(dev, std::array { dsl_cull.handle() }, {}, rep)
                && cp_cull.create(dev, { pl_cull.handle(), sm_cull.handle() }, rep)
                && pl_froxel.create(dev, std::array { dsl_froxel.handle() }, {}, rep)
                && cp_froxel.create(dev, { pl_froxel.handle(), sm_froxel.handle() }, rep)
                && pl_integ.create(dev, std::array { dsl_integ.handle() }, {}, rep)
                && cp_integ.create(dev, { pl_integ.handle(), sm_integ.handle() }, rep)
                && pl_sky.create(dev, std::array { dsl_sky.handle() }, std::array { sky_pc }, rep)
                && pl_fog.create(dev, std::array { dsl_fog.handle() }, std::array { fog_pc }, rep),
            "Pipeline layout / compute pipeline failed");

        const auto vstate = ave0::VertexLayoutBuilder<ave0::Shape::Vertex>().build(rep);
        ave0::VertexInputState sky_vstate;
        sky_vstate.bindings   = vstate.bindings;
        sky_vstate.attributes = { vstate.attributes.front() };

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
            .render_pass     = use_dyn ? VK_NULL_HANDLE : profile.render_pass().handle(),
            .color_formats   = { color_fmt },
            .depth_format    = depth_fmt
        }, rep), "gp_sky failed");

        require_ok(gp_fog.create(dev, ave0::GraphicsPipelineDesc {
            .layout          = pl_fog.handle(),
            .vertex_shader   = sm_fog_v.handle(),
            .fragment_shader = sm_fog_f.handle(),
            .vertex_input    = vstate,
            .cull_mode       = VK_CULL_MODE_BACK_BIT,
            .depth_test      = true,
            .depth_write     = true,
            .depth_compare   = VK_COMPARE_OP_LESS,
            .render_pass     = use_dyn ? VK_NULL_HANDLE : profile.render_pass().handle(),
            .color_formats   = { color_fmt },
            .depth_format    = depth_fmt
        }, rep), "gp_fog failed");

        // 6. Descriptor sets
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
        for (ave0::u32 b = 15; b <= 22; ++b) fog_writes.push_back(ave0::DescriptorWrite::image(b, sampler, flat_normal));
        const VkDescriptorSet ds_fog = dpool.allocate_and_write(dsl_fog.handle(), fog_writes, rep);
        require_ok(ds_cull && ds_froxel && ds_integ && ds_sky && ds_fog, "Descriptor set alloc failed");

        // 7. Interactive loop state
        InteractiveParams params {};
        ave0::vec3 cam_pos(0.0f, 3.2f, 9.5f);
        ave0::f32 cam_yaw   = -90.0f;
        ave0::f32 cam_pitch = -8.0f;

        ave0::FPSDetective fps;
        fps.start();
        alib0::Clock frame_clock(true);
        ave0::f64 prev_t_ms = 0.0;
        ave0::u32 frame_idx = 0;

        std::cout << "[fog0] Interactive Controls: M lock/unlock mouse, WASD move, Space/E up, Shift/Q down, F1 toggle UI, ESC quit.\n";

        while (!window.should_close()) {
            window.poll_events();
            if (window.should_close()) break;

            const ave0::f64 now_ms = frame_clock.now().first;
            const ave0::f32 dt = std::clamp(static_cast<ave0::f32>((now_ms - prev_t_ms) * 0.001), 0.0001f, 0.1f);
            prev_t_ms = now_ms;
            const ave0::f32 t_sec = static_cast<ave0::f32>(now_ms * 0.001);

            if (input.is_key_just_pressed(ave0::KeyCode::Escape)) break;
            if (input.is_key_just_pressed(ave0::KeyCode::F1)) params.ui_visible = !params.ui_visible;
            if (input.is_key_just_pressed(ave0::KeyCode::M)) {
                const bool lock = (window.cursor_mode() != ave0::CursorMode::Disabled);
                window.set_cursor_mode(lock ? ave0::CursorMode::Disabled : ave0::CursorMode::Normal);
            }

            // Camera movement (when mouse locked or ImGui doesn't want keyboard)
            if (window.cursor_mode() == ave0::CursorMode::Disabled) {
                const auto md = input.mouse_delta();
                cam_yaw   += md.x * 0.12f;
                cam_pitch = std::clamp(cam_pitch - md.y * 0.12f, -85.0f, 85.0f);
            }
            const ave0::f32 yr = glm::radians(cam_yaw);
            const ave0::f32 pr = glm::radians(cam_pitch);
            const ave0::vec3 forward = glm::normalize(ave0::vec3(std::cos(yr) * std::cos(pr), std::sin(pr), std::sin(yr) * std::cos(pr)));
            const ave0::vec3 right   = glm::normalize(glm::cross(forward, ave0::vec3(0.0f, 1.0f, 0.0f)));
            const ave0::f32 speed = 6.5f * dt;
            if (!ImGui::GetIO().WantCaptureKeyboard) {
                if (input.is_key_down(ave0::KeyCode::W)) cam_pos += forward * speed;
                if (input.is_key_down(ave0::KeyCode::S)) cam_pos -= forward * speed;
                if (input.is_key_down(ave0::KeyCode::D)) cam_pos += right * speed;
                if (input.is_key_down(ave0::KeyCode::A)) cam_pos -= right * speed;
                if (input.is_key_down(ave0::KeyCode::Space) || input.is_key_down(ave0::KeyCode::E)) cam_pos.y += speed;
                if (input.is_key_down(ave0::KeyCode::LeftShift) || input.is_key_down(ave0::KeyCode::Q)) cam_pos.y -= speed;
            }
            input.end_frame();

            // Animate orbiting lanterns
            ave0::vec3 l0_pos(-2.0f, 1.8f, -2.5f);
            ave0::vec3 l1_pos( 2.5f, 2.0f, -4.0f);
            if (params.animate_lights) {
                l0_pos = { std::cos(t_sec * 0.7f) * 3.0f, 1.8f + std::sin(t_sec * 1.4f) * 0.5f, -3.5f + std::sin(t_sec * 0.7f) * 2.5f };
                l1_pos = { std::cos(-t_sec * 0.55f + 2.0f) * 3.8f, 2.2f + std::cos(t_sec * 1.1f) * 0.4f, -4.5f + std::sin(-t_sec * 0.55f + 2.0f) * 2.5f };
            }
            for (auto [e, tf, mat] : ecs.view<TransformComp, MaterialComp>()) {
                (void)e;
                if (mat.lantern_slot == 0) tf.pos = l0_pos;
                if (mat.lantern_slot == 1) tf.pos = l1_pos;
            }

            // Build ImGui frame
            ImGui_ImplVulkan_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
            if (params.ui_visible) {
                ImGui::SetNextWindowPos(ImVec2(14, 14), ImGuiCond_FirstUseEver);
                ImGui::SetNextWindowSize(ImVec2(340, 420), ImGuiCond_FirstUseEver);
                if (ImGui::Begin("AVE0 Volumetric Fog")) {
                    ImGui::Text("GPU: %s", profile.physical_device().info().device_name().data());
                    ImGui::Text("FPS: %.1f (%.2f ms)", ImGui::GetIO().Framerate, 1000.0f / std::max(ImGui::GetIO().Framerate, 0.001f));
                    ImGui::Text("Cam: (%.1f, %.1f, %.1f)", cam_pos.x, cam_pos.y, cam_pos.z);
                    ImGui::Separator();
                    ImGui::SliderFloat("Base Density",   &params.base_density,   0.0f, 0.25f, "%.4f");
                    ImGui::SliderFloat("Mist Density",   &params.mist_density,   0.0f, 0.30f, "%.4f");
                    ImGui::SliderFloat("Height Falloff", &params.height_falloff, 0.05f, 1.5f);
                    ImGui::SliderFloat("Anisotropy (g)", &params.anisotropy,    -0.85f, 0.85f);
                    ImGui::SliderFloat("Scat. Albedo",   &params.albedo,         0.1f, 1.0f);
                    ImGui::ColorEdit3("Fog Color",       params.fog_color);
                    ImGui::Separator();
                    ImGui::SliderFloat("Sun Elevation",  &params.sun_elevation_deg, 2.0f, 85.0f);
                    ImGui::SliderFloat("Sun Azimuth",    &params.sun_azimuth_deg, -180.0f, 180.0f);
                    ImGui::SliderFloat("Exposure (EV)",  &params.exposure_ev,   -3.0f, 3.0f);
                    ImGui::Checkbox("ACES Tone Mapping", &params.tone_mapping);
                    ImGui::Separator();
                    ImGui::Checkbox("Orbit Lanterns",    &params.animate_lights);
                    ImGui::SliderFloat("Warm Light",     &params.warm_intensity, 0.0f, 80.0f);
                    ImGui::SliderFloat("Cyan Light",     &params.cyan_intensity, 0.0f, 80.0f);
                    ImGui::Separator();
                    ImGui::TextDisabled("M: Mouse Look | WASD+Space/Shift | F1: UI | ESC: Quit");
                }
                ImGui::End();
            }
            ImGui::Render();

            // Wait & acquire swapchain image
            const auto& sync = profile.sync().frame(frame_idx);
            (void)profile.sync().wait_frame(frame_idx, UINT64_MAX, rep);

            ave0::u32 img_idx = 0;
            const VkResult acq = vkAcquireNextImageKHR(
                dev.handle(), profile.swapchain().handle(), UINT64_MAX,
                sync.image_available, VK_NULL_HANDLE, &img_idx
            );
            if (acq == VK_ERROR_OUT_OF_DATE_KHR || framebuffer_resized) {
                framebuffer_resized = false;
                const auto ext = window.framebuffer_size();
                if (!ext.empty()) (void)profile.recreate_swapchain(ext, rep);
                continue;
            }
            if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) continue;

            (void)profile.sync().reset_frame(frame_idx, rep);

            // Update CameraFogUbo
            const auto ext = profile.swapchain().extent();
            const ave0::mat4 view = glm::lookAt(cam_pos, cam_pos + forward, ave0::vec3(0.0f, 1.0f, 0.0f));
            ave0::mat4 proj = glm::perspective(glm::radians(55.0f), static_cast<ave0::f32>(ext.width) / static_cast<ave0::f32>(std::max(ext.height, 1u)), 0.1f, 300.0f);
            proj[1][1] *= -1.0f;

            const ave0::f32 el = glm::radians(params.sun_elevation_deg);
            const ave0::f32 az = glm::radians(params.sun_azimuth_deg);
            const ave0::vec3 sun_dir = glm::normalize(ave0::vec3(std::cos(el) * std::sin(az), std::sin(el), -std::cos(el) * std::cos(az)));

            CameraFogUbo ubo {};
            ubo.view              = view;
            ubo.proj              = proj;
            ubo.inverse_view_proj = glm::inverse(proj * view);
            ubo.camera_position   = ave0::vec4(cam_pos, 1.0f);
            ubo.fog_color         = ave0::vec4(params.fog_color[0], params.fog_color[1], params.fog_color[2], 1.0f);
            ubo.fog_params        = ave0::vec4(2.0f, 300.0f, params.mist_density, 0.45f);
            ubo.light_direction   = ave0::vec4(sun_dir, 0.28f);
            ubo.light_color       = ave0::vec4(2.6f, 2.2f, 1.7f, 1.0f);
            ubo.fog_extra         = ave0::vec4(params.height_falloff, -0.5f, 0.09f, params.base_density);
            ubo.froxel_grid       = ave0::vec4(static_cast<ave0::f32>(fx), static_cast<ave0::f32>(fy), static_cast<ave0::f32>(fz), 1.0f);
            ubo.volume_params     = ave0::vec4(params.anisotropy, params.albedo, 40.0f, 4.0f);
            ubo.display_params    = ave0::vec4(params.exposure_ev, params.tone_mapping ? 1.0f : 0.0f, 0.0f, 0.0f); // swapchain is SRGB!
            ubo.surface_params    = ave0::vec4(t_sec, 1.0f, 1.0f, 0.0f);
            ubo.local_light_info  = ave0::vec4(2.0f, 0.0f, 1.0f, 0.0f);
            ubo.local_light_position_range[0]  = ave0::vec4(l0_pos, 14.0f);
            ubo.local_light_color_intensity[0] = ave0::vec4(1.0f, 0.52f, 0.16f, params.warm_intensity);
            ubo.local_light_params[0]          = ave0::vec4(0.18f, -1.0f, 1.0f, 0.0f);
            ubo.local_light_position_range[1]  = ave0::vec4(l1_pos, 14.0f);
            ubo.local_light_color_intensity[1] = ave0::vec4(0.22f, 0.68f, 1.0f, params.cyan_intensity);
            ubo.local_light_params[1]          = ave0::vec4(0.18f, -1.0f, 1.0f, 0.0f);
            (void)camera_ubo.write(&ubo, sizeof(ubo), 0, rep);

            // Record command buffer
            const VkCommandBuffer cmd = profile.command_buffers()[frame_idx];
            vkResetCommandBuffer(cmd, 0);
            VkCommandBufferBeginInfo bi {};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            vkBeginCommandBuffer(cmd, &bi);

            ave0::GraphicsContext gc(dev, cmd);

            // Compute: Light Cull -> Froxel Inject -> Froxel Integrate
            gc.bind_compute_pipeline(cp_cull);
            gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, pl_cull, 0, std::array { ds_cull });
            gc.dispatch((fx + 7) / 8, (fy + 7) / 8, 1);
            ave0::UploadContext::cmd_memory_barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

            gc.bind_compute_pipeline(cp_froxel);
            gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, pl_froxel, 0, std::array { ds_froxel });
            gc.dispatch((fx + 3) / 4, (fy + 3) / 4, (fz + 3) / 4);
            ave0::UploadContext::cmd_memory_barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

            gc.bind_compute_pipeline(cp_integ);
            gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, pl_integ, 0, std::array { ds_integ });
            gc.dispatch((fx + 7) / 8, (fy + 7) / 8, 1);
            ave0::UploadContext::cmd_memory_barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

            const VkImage swap_img = profile.swapchain().images()[img_idx];
            if (use_dyn) {
                ave0::UploadContext::cmd_transition_image_layout(cmd, swap_img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                ave0::UploadContext::cmd_transition_image_layout(cmd, profile.depth_image().handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);

                VkRenderingAttachmentInfo color_att {};
                color_att.sType            = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                color_att.imageView        = profile.swapchain().views()[img_idx].handle();
                color_att.imageLayout      = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                color_att.loadOp           = VK_ATTACHMENT_LOAD_OP_CLEAR;
                color_att.storeOp          = VK_ATTACHMENT_STORE_OP_STORE;
                color_att.clearValue.color = {{ 0.05f, 0.07f, 0.12f, 1.0f }};

                VkRenderingAttachmentInfo depth_att {};
                depth_att.sType                   = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                depth_att.imageView               = profile.depth_image().view();
                depth_att.imageLayout             = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                depth_att.loadOp                  = VK_ATTACHMENT_LOAD_OP_CLEAR;
                depth_att.storeOp                 = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                depth_att.clearValue.depthStencil = { 1.0f, 0 };

                VkRenderingInfo rinfo {};
                rinfo.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
                rinfo.renderArea           = { { 0, 0 }, ext };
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
                rpbi.renderPass      = profile.render_pass().handle();
                rpbi.framebuffer     = profile.framebuffers()[img_idx].handle();
                rpbi.renderArea      = { { 0, 0 }, ext };
                rpbi.clearValueCount = static_cast<ave0::u32>(clears.size());
                rpbi.pClearValues    = clears.data();
                vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            }

            gc.set_viewport_scissor(ext);

            // Scene geometry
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

            // Skybox
            gc.bind_graphics_pipeline(gp_sky);
            gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_GRAPHICS, pl_sky, 0, std::array { ds_sky });
            const ave0::vec4 sky_params(1.0f, 0.0f, 0.0f, 0.0f);
            gc.push_constants(pl_sky, VK_SHADER_STAGE_FRAGMENT_BIT, sky_params);
            gc.bind_vertex_buffer(cube_vb);
            gc.bind_index_buffer(cube_ib);
            gc.draw_indexed(static_cast<ave0::u32>(cube.indices.size()));

            // ImGui overlay
            ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);

            if (use_dyn) {
                dev.cmd_end_rendering(cmd);
                ave0::UploadContext::cmd_transition_image_layout(cmd, swap_img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
            } else {
                vkCmdEndRenderPass(cmd);
            }
            vkEndCommandBuffer(cmd);

            // Submit & Present
            const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            VkSubmitInfo si {};
            si.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.waitSemaphoreCount   = 1;
            si.pWaitSemaphores      = &sync.image_available;
            si.pWaitDstStageMask    = &wait_stage;
            si.commandBufferCount   = 1;
            si.pCommandBuffers      = &cmd;
            si.signalSemaphoreCount = 1;
            si.pSignalSemaphores    = &sync.render_finished;
            vkQueueSubmit(dev.graphics_queue(), 1, &si, sync.in_flight);

            const VkSwapchainKHR sc = profile.swapchain().handle();
            VkPresentInfoKHR pi {};
            pi.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
            pi.waitSemaphoreCount = 1;
            pi.pWaitSemaphores    = &sync.render_finished;
            pi.swapchainCount     = 1;
            pi.pSwapchains        = &sc;
            pi.pImageIndices      = &img_idx;
            const VkResult pres = vkQueuePresentKHR(dev.present_queue(), &pi);
            if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR || framebuffer_resized) {
                framebuffer_resized = false;
                const auto cur_ext = window.framebuffer_size();
                if (!cur_ext.empty()) (void)profile.recreate_swapchain(cur_ext, rep);
            }

            frame_idx = (frame_idx + 1) % profile.sync().frame_count();
            (void)fps.next_frame();
        }

        dev.wait_idle();
        std::cout << "\n" << fps.calc().to_table().str() << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[fog0] Interactive FAIL: " << e.what() << "\n";
        return 1;
    }
#endif
}

} // namespace fog0

/**
 * @file app_setup.cpp
 * @author aaaa0ggmc (lovelinux@yslwd.eu.org)
 * @brief 初始化流程（1:1 移植至 ave0 + alib0）
 */
#include "app.h"
#include "ui_bridge.h"
#include <cstdlib>

App::App(const AppConfig & cfg)
:cfg(cfg)
,lg(logger, "Fog")
,vklg(logger, "Vulkan") {
    logger.add_mod<alib0::ConsoleTarget>("console");

    const auto env_float = [](const char* name, float fallback) {
        if(const char* v = std::getenv(name); v && *v) return std::strtof(v, nullptr);
        return fallback;
    };
    if(const char* v = std::getenv("FOG_MASCOT"); v && *v && std::string_view(v) != "0") {
        mascot.enabled = true;
        mascot.output = std::getenv("FOG_MASCOT_OUT") ? std::getenv("FOG_MASCOT_OUT") : "mascot.tga";
        mascot.orbit_deg = env_float("FOG_MASCOT_ORBIT", mascot.orbit_deg);
        mascot.elevation_deg = env_float("FOG_MASCOT_ELEV", mascot.elevation_deg);
        mascot.distance = env_float("FOG_MASCOT_DIST", mascot.distance);
        mascot.fov_deg = env_float("FOG_MASCOT_FOV", mascot.fov_deg);
        mascot.frames = static_cast<int>(env_float("FOG_MASCOT_FRAMES", float(mascot.frames)));
        mascot.halo = env_float("FOG_MASCOT_HALO", mascot.halo ? 1.0f : 0.0f) > 0.5f;
        ui_visible = false;
    }
}

auto App::setup() -> void {
    setup_create_window();
    setup_renderer();
    setup_geometry();
    setup_pipeline();
    setup_textures();
    setup_world();
    sync_local_fog();
    setup_instances();
    setup_ubo();
    setup_imgui();
}

auto App::setup_create_window() -> void {
    window.emplace();
    ave0::CreateWindowInfo wci {
        .ctx = &context,
        // Dont change this forever, and never ~
        .title = "Fog Simulation",
        .width = cfg.window.width,
        .height = cfg.window.height
    };
    if(!window->create(wci)) {
        panicf("Cannot create Fog Simulation window.");
    }
    window->bind_input(&input);
    window->on<ave0::AfterWindowFramebufferResizeEvent>([this](const ave0::AfterWindowFramebufferResizeEvent& ev) {
        if(ev.width == 0 || ev.height == 0) return;
        renderer.mark_swapchain_dirty();
    });
}

auto App::setup_renderer() -> void {
    ave0::ProfileSpec spec {};
    spec.ctx = &context;
    spec.window = &(*window);
    spec.instance.app_name = "fog";
    spec.instance.engine_name = "ave0";
#if defined(__ANDROID__)
    spec.instance.api_version = ave0::ApiVersion(0, 1, 1, 0);
    spec.instance.enable_validation = false;
#else
    spec.instance.api_version = ave0::ApiVersion(0, 1, 3, 0);
    spec.instance.enable_validation = true;
    if(const char* v = std::getenv("FOG_VALIDATION"); v && std::string_view(v) == "0") {
        spec.instance.enable_validation = false;
    }
#endif
    {
        const char* mode = std::getenv("FOG_RENDER_MODE");
        spec.device.rendering_mode = (mode && std::string_view(mode) == "legacy")
            ? ave0::DynamicRenderingMode::ForceLegacy
            : ave0::DynamicRenderingMode::Auto;
    }
    spec.swapchain.image_usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    alib0::Error err;
    alib0::Reporter rep(err);
    if(!profile.build(spec, rep)) {
        panicf("RenderProfile::build failed ({} errors).", err.records.size());
    }
    renderer.bind(profile);

    const auto ext = window->framebuffer_size();
    lg << "Framebuffer: " << ext.width << "x" << ext.height << alib0::endlog;
    lg << "Render backend: " << (profile.device().using_dynamic_rendering() ? "dynamic rendering" : "legacy render pass")
       << ", present mode: " << static_cast<int>(profile.swapchain().present_mode())
       << " (1=MAILBOX, 2=FIFO, 0=IMMEDIATE)." << alib0::endlog;
}

auto App::setup_geometry() -> void {
    ave0::Shape cube_shape = ave0::Prefab::cube(1.0f);
    ave0::Shape loaded_shape;
    if(!cfg.shape.path.empty()) {
        try {
            alib0::Error err;
            alib0::Reporter rep(err);
            auto entry = alib0::load_entry(cfg.shape.path, rep);
            auto io = entry.valid() ? entry.open(alib0::OpenMode::Read, alib0::IOBackend::Mixed, rep) : alib0::IOContext{};
            if(io.is_open()) {
                if(auto loaded = ave0::ShapeLoader::load(io, ave0::ShapeFormat::Auto, {}, rep);
                   loaded && !loaded->empty()) {
                    loaded_shape = std::move(*loaded);
                    shape_index_count = static_cast<std::uint32_t>(loaded_shape.index_count());
                    lg << "Loaded Shape: " << cfg.shape.path << ", " << loaded_shape.vertex_count()
                       << " vertices, " << shape_index_count / 3 << " triangles." << alib0::endlog;
                } else {
                    lg(alib0::LogLevel::Warn) << "Shape has no usable geometry: " << cfg.shape.path
                             << "; keeping prefab scene." << alib0::endlog;
                }
            } else {
                lg(alib0::LogLevel::Warn) << "Cannot open shape file: " << cfg.shape.path
                         << "; keeping prefab scene." << alib0::endlog;
            }
        } catch(const std::exception& e) {
            lg(alib0::LogLevel::Warn) << "Shape load failed: " << e.what() << "; keeping prefab scene." << alib0::endlog;
        }
    }

    constexpr VkDeviceSize geometry_buffer_size = 64u * 1024u * 1024u;
    geometry_buffer.emplace();
    if(!geometry_buffer->create(
            profile.device(),
            geometry_buffer_size,
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            ave0::MemoryUsage::GpuOnly)) {
        panicf("Cannot create geometry buffer.");
    }

    cube_vertices = geometry_buffer->alloc_and_upload(cube_shape.vertices, profile.upload_context());
    cube_indices  = geometry_buffer->alloc_and_upload(cube_shape.indices, profile.upload_context());
    if(!loaded_shape.empty()) {
        shape_vertices = geometry_buffer->alloc_and_upload(loaded_shape.vertices, profile.upload_context());
        shape_indices  = geometry_buffer->alloc_and_upload(loaded_shape.indices, profile.upload_context());
    }

    lg << "Uploaded " << cube_shape.vertex_count() << " cube vertices + "
       << cube_shape.index_count() << " indices + loaded Shape." << alib0::endlog;
}

auto App::setup_pipeline() -> void {
    const auto family = profile.device().queue_families().graphics.value_or(0);
    if(!profile.device().queue_family_supports(family, VK_QUEUE_COMPUTE_BIT)) {
        panicf("Froxel fog requires a graphics queue with compute support.");
    }
    auto vertex_input = ave0::vertex_layout<ave0::Shape::Vertex>().build();
    auto push_layout  = ave0::constant_layout<PushConstant>().build();
    auto sky_push     = ave0::constant_layout<SkyPushConstant>().build();

    lg << "Vertex Input Layout Table:\n" << vertex_input.to_table() << alib0::endlog;
    lg << "Push Constant Layout Table:\n" << push_layout.to_table() << alib0::endlog;

    const auto make_compute = [&](std::string_view spv, std::string_view bindings_json,
                                  std::span<const VkPushConstantRange> push_ranges = {}) {
        auto pass = std::make_unique<ave0::ComputePass>();
        auto bindings = ave0::parse_descriptor_bindings(bindings_json, VK_SHADER_STAGE_COMPUTE_BIT);
        if(!pass->create(profile.device(), alib0::load_entry(spv).open(), bindings, push_ranges)) {
            panicf("Cannot create compute pipeline '{}'.", spv);
        }
        return pass;
    };

    const VkPushConstantRange ctrl_push { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(glm::uvec4) };
    control_fog_pipeline = make_compute("fog/shaders/control-density.spv",
        R"([["ssbo",11],["ssbo",12]])", std::span<const VkPushConstantRange>(&ctrl_push, 1));
    froxel_pipeline = make_compute("fog/shaders/froxel.spv",
        R"([["ubo",0],["sampler",4],["ssbo",6],["ssbo",9],["sampler",10],["ssbo",11],["ssbo",12],["sampler",14]])");
    temporal_pipeline = make_compute("fog/shaders/froxel-temporal.spv",
        R"([["ubo",0],["ssbo",6],["ssbo",7],["ssbo",8]])");
    integrate_pipeline = make_compute("fog/shaders/froxel-integrate.spv",
        R"([["ubo",0],["ssbo",3],["ssbo",8],["sampler",4],["ssbo",9],["sampler",10],["ssbo",11],["sampler",14]])");
    light_cull_pipeline = make_compute("fog/shaders/light-cull.spv",
        R"([["ubo",0],["ssbo",12]])");

    const VkRenderPass main_rp = profile.device().using_dynamic_rendering()
        ? VK_NULL_HANDLE : profile.render_pass().handle();
    const VkFormat color_fmt = profile.swapchain().format();
    const VkFormat depth_fmt = profile.depth_image().format();

    ave0::GraphicsPassDesc scene_desc {};
    scene_desc.vertex_input   = vertex_input;
    scene_desc.bindings       = ave0::parse_descriptor_bindings(R"(
        {"stage":"fragment","bindings":[
            ["ubo",0,"vertex|fragment"],["sampler",1],["ssbo",2,"vertex"],["ssbo",3],
            ["sampler",4],["ssbo",9],["sampler",10],["ssbo",11],["sampler",14],["sampler",15],
            ["sampler",16],["sampler",17],["sampler",18],["sampler",19],["sampler",20],["sampler",21],["sampler",22]
        ]}
    )");
    scene_desc.push_constants = push_layout.to_ranges();
    scene_desc.render_pass    = main_rp;
    scene_desc.color_format   = color_fmt;
    scene_desc.depth_format   = depth_fmt;

    pipeline = std::make_unique<ave0::GraphicsPass>();
    if(!pipeline->create(profile.device(),
        alib0::load_entry("fog/shaders/fog-vert.spv").open(),
        alib0::load_entry("fog/shaders/fog-frag.spv").open(), scene_desc)) {
        panicf("Cannot create main graphics pipeline.");
    }

    auto inst_desc = scene_desc;
    inst_desc.push_constants.clear();
    instanced_pipeline = std::make_unique<ave0::GraphicsPass>();
    if(!instanced_pipeline->create(profile.device(),
        alib0::load_entry("fog/shaders/fog-instanced-vert.spv").open(),
        alib0::load_entry("fog/shaders/fog-frag.spv").open(), inst_desc)) {
        panicf("Cannot create instanced graphics pipeline.");
    }

    auto water_desc = inst_desc;
    water_desc.depth_write  = false;
    water_desc.blend_enable = true;
    water_pipeline = std::make_unique<ave0::GraphicsPass>();
    if(!water_pipeline->create(profile.device(),
        alib0::load_entry("fog/shaders/fog-instanced-vert.spv").open(),
        alib0::load_entry("fog/shaders/fog-frag.spv").open(), water_desc)) {
        panicf("Cannot create water graphics pipeline.");
    }

    ave0::GraphicsPassDesc sky_desc {};
    sky_desc.vertex_input   = vertex_input;
    sky_desc.vertex_input.attributes.resize(1);
    sky_desc.bindings       = ave0::parse_descriptor_bindings(
        R"({"stage":"fragment","bindings":[["ubo",0,"vertex|fragment"],["sampler",1],["ssbo",3]]})");
    sky_desc.push_constants = sky_push.to_ranges();
    sky_desc.cull_mode      = VK_CULL_MODE_FRONT_BIT;
    sky_desc.depth_write    = false;
    sky_desc.depth_compare  = VK_COMPARE_OP_LESS_OR_EQUAL;
    sky_desc.render_pass    = main_rp;
    sky_desc.color_format   = color_fmt;
    sky_desc.depth_format   = depth_fmt;
    sky_pipeline = std::make_unique<ave0::GraphicsPass>();
    if(!sky_pipeline->create(profile.device(),
        alib0::load_entry("fog/shaders/sky-vert.spv").open(),
        alib0::load_entry("fog/shaders/sky-frag.spv").open(), sky_desc)) {
        panicf("Cannot create sky graphics pipeline.");
    }
}

auto App::setup_ubo() -> void {
    profile.device().wait_idle();
    descriptor_cubes.clear();
    descriptor_water.clear();
    descriptor_sky.clear();
    descriptor_froxel.clear();
    descriptor_temporal.clear();
    descriptor_integrate.clear();
    descriptor_shadow.clear();
    descriptor_control_fog.clear();
    descriptor_light_cull.clear();
    light_mask_buffers.clear();
    scene_descriptor_pool.reset();
    ubo_buffers.clear();
    local_fog_buffers.clear();
    control_fog_buffers.clear();
    control_density_buffers.clear();
    uploaded_ubos.clear();
    uploaded_local_fog.clear();
    froxel_buffers.clear();
    injection_buffers.clear();
    history_buffers.clear();
    volume_history.clear();

    const auto fb = window->framebuffer_size();
    const int width = static_cast<int>(fb.width);
    const int height = static_cast<int>(fb.height);
    volume.pixel_size = std::clamp(volume.pixel_size, 4, 32);
    volume.depth_slices = std::clamp(volume.depth_slices, 16, 96);
    const auto tile = volume.pixel_size;
    const auto grid_x = std::clamp((std::max(width, 1) + tile - 1) / tile, 1, 192);
    const auto grid_y = std::clamp((std::max(height, 1) + tile - 1) / tile, 1, 128);
    froxel_extent = glm::uvec2(grid_x, grid_y);
    froxel_depth = static_cast<unsigned>(volume.depth_slices);
    const auto count = profile.swapchain().image_count();
    uploaded_local_fog.assign(count, 0);
    uploaded_control_fog.assign(count, {});
    generated_control_fog.assign(count, {});
    if(fog_control_grid_bytes > profile.device().limits().maxStorageBufferRange)
        panicf("Device storage buffer range cannot host control fog density fields.");
    if(!shadow_renders[0] || shadow_owner_swapchain != &profile.swapchain()) setup_shadows();
    else gpu_queries->submitted.assign(count, false);

    scene_descriptor_pool = std::make_unique<ave0::DescriptorPool>();
    ave0::DescriptorPoolCreateInfo dpci {};
    dpci.max_sets = count * 12;
    dpci.pool_sizes = {
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count * 12 },
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count * 40 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count * 32 },
    };
    if(!scene_descriptor_pool->create(profile.device(), dpci)) {
        panicf("Cannot create scene descriptor pool.");
    }

    const auto make_buf = [&](VkDeviceSize size, VkBufferUsageFlags usage, ave0::MemoryUsage mem, bool map = false) {
        auto b = std::make_unique<ave0::ArenaBuffer>();
        if(!b->create(profile.device(), size, usage, mem, map)) {
            panicf("Cannot allocate GPU buffer ({} bytes).", size);
        }
        return b;
    };

    for(ave0::u32 i = 0; i < count; ++i) {
        uploaded_ubos.emplace_back();
        ubo_buffers.push_back(make_buf(sizeof(CameraFogUbo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, ave0::MemoryUsage::CpuToGpu, true));
        local_fog_buffers.push_back(make_buf(sizeof(LocalFogUpload), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, ave0::MemoryUsage::CpuToGpu, true));
        control_fog_buffers.push_back(make_buf(sizeof(FogControlUpload), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, ave0::MemoryUsage::CpuToGpu, true));
        control_density_buffers.push_back(make_buf(fog_control_grid_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, ave0::MemoryUsage::GpuOnly));
        light_mask_buffers.push_back(make_buf(VkDeviceSize(grid_x) * grid_y * froxel_depth * sizeof(std::uint32_t),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, ave0::MemoryUsage::GpuOnly));

        descriptor_light_cull.push_back(scene_descriptor_pool->allocate_and_write(
            light_cull_pipeline->descriptor_set_layout(), {
                ave0::DescriptorWrite::ubo(0, ubo_buffers.back()->buf),
                ave0::DescriptorWrite::ssbo(12, light_mask_buffers.back()->buf),
            }));
        descriptor_control_fog.push_back(scene_descriptor_pool->allocate_and_write(
            control_fog_pipeline->descriptor_set_layout(), {
                ave0::DescriptorWrite::ssbo(11, control_density_buffers.back()->buf),
                ave0::DescriptorWrite::ssbo(12, control_fog_buffers.back()->buf),
            }));

        const auto make_volume = [&](unsigned slices) {
            return make_buf(VkDeviceSize(grid_x) * grid_y * slices * sizeof(glm::vec4),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, ave0::MemoryUsage::GpuOnly);
        };
        froxel_buffers.push_back(make_volume(froxel_depth + 2));
        injection_buffers.push_back(make_volume(froxel_depth));
        history_buffers.push_back({ make_volume(froxel_depth), make_volume(froxel_depth) });
        volume_history.emplace_back();

        const auto shadow_write = [&](unsigned binding, unsigned light) {
            return ave0::DescriptorWrite::image(binding, *shadow_sampler,
                shadow_images[light].at(i)->view(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        };
        const auto pt_shadow_write = ave0::DescriptorWrite::image(14, *point_shadow_sampler,
            point_shadow_array_views.at(i)->handle(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);

        descriptor_froxel.push_back(scene_descriptor_pool->allocate_and_write(
            froxel_pipeline->descriptor_set_layout(), {
                ave0::DescriptorWrite::ubo(0, ubo_buffers.back()->buf),
                shadow_write(4, 0),
                ave0::DescriptorWrite::ssbo(6, injection_buffers.back()->buf),
                ave0::DescriptorWrite::ssbo(9, local_fog_buffers.back()->buf),
                ave0::DescriptorWrite::image(10, *local_fog_sampler, *local_fog_atlas),
                ave0::DescriptorWrite::ssbo(11, control_density_buffers.back()->buf),
                ave0::DescriptorWrite::ssbo(12, light_mask_buffers.back()->buf),
                pt_shadow_write,
            }));

        std::array<VkDescriptorSet, 2> temporal_sets {};
        std::array<VkDescriptorSet, 2> integrate_sets {};
        for(unsigned output = 0; output < 2; ++output) {
            temporal_sets[output] = scene_descriptor_pool->allocate_and_write(
                temporal_pipeline->descriptor_set_layout(), {
                    ave0::DescriptorWrite::ubo(0, ubo_buffers.back()->buf),
                    ave0::DescriptorWrite::ssbo(6, injection_buffers.back()->buf),
                    ave0::DescriptorWrite::ssbo(7, history_buffers.back()[1 - output]->buf),
                    ave0::DescriptorWrite::ssbo(8, history_buffers.back()[output]->buf),
                });
            integrate_sets[output] = scene_descriptor_pool->allocate_and_write(
                integrate_pipeline->descriptor_set_layout(), {
                    ave0::DescriptorWrite::ubo(0, ubo_buffers.back()->buf),
                    ave0::DescriptorWrite::ssbo(3, froxel_buffers.back()->buf),
                    ave0::DescriptorWrite::ssbo(8, history_buffers.back()[output]->buf),
                    shadow_write(4, 0),
                    ave0::DescriptorWrite::ssbo(9, local_fog_buffers.back()->buf),
                    ave0::DescriptorWrite::image(10, *local_fog_sampler, *local_fog_atlas),
                    ave0::DescriptorWrite::ssbo(11, control_density_buffers.back()->buf),
                    pt_shadow_write,
                });
        }
        descriptor_temporal.push_back(temporal_sets);
        descriptor_integrate.push_back(integrate_sets);
        descriptor_shadow.push_back(scene_descriptor_pool->allocate_and_write(
            shadow_pipeline->descriptor_set_layout(), {
                ave0::DescriptorWrite::ubo(0, ubo_buffers.back()->buf),
                ave0::DescriptorWrite::ssbo(2, instance_buffer->buf),
            }));

        descriptor_cubes.push_back(scene_descriptor_pool->allocate_and_write(
            pipeline->descriptor_set_layout(),
            {
                ave0::DescriptorWrite::ubo(0, ubo_buffers.back()->buf),
                ave0::DescriptorWrite::image(1, *sampler, *cube_texture),
                ave0::DescriptorWrite::ssbo(2, instance_buffer->buf),
                ave0::DescriptorWrite::ssbo(3, froxel_buffers.back()->buf),
                shadow_write(4, 0),
                ave0::DescriptorWrite::ssbo(9, local_fog_buffers.back()->buf),
                ave0::DescriptorWrite::image(10, *local_fog_sampler, *local_fog_atlas),
                ave0::DescriptorWrite::ssbo(11, control_density_buffers.back()->buf),
                pt_shadow_write,
                ave0::DescriptorWrite::image(15, *water_normal_sampler, *water_normal_texture),
                ave0::DescriptorWrite::image(16, *water_normal_sampler, *block_normal_textures[0]),
                ave0::DescriptorWrite::image(17, *water_normal_sampler, *block_normal_textures[1]),
                ave0::DescriptorWrite::image(18, *water_normal_sampler, *block_normal_textures[2]),
                ave0::DescriptorWrite::image(19, *water_normal_sampler, *block_normal_textures[3]),
                ave0::DescriptorWrite::image(20, *water_normal_sampler, *block_normal_textures[4]),
                ave0::DescriptorWrite::image(21, *water_normal_sampler, *block_normal_textures[5]),
                ave0::DescriptorWrite::image(22, *water_normal_sampler, *block_normal_textures[6]),
            }
        ));
        descriptor_water.push_back(scene_descriptor_pool->allocate_and_write(
            water_pipeline->descriptor_set_layout(),
            {
                ave0::DescriptorWrite::ubo(0, ubo_buffers.back()->buf),
                ave0::DescriptorWrite::image(1, *sampler, *cube_texture),
                ave0::DescriptorWrite::ssbo(2, water_instance_buffer->buf),
                ave0::DescriptorWrite::ssbo(3, froxel_buffers.back()->buf),
                shadow_write(4, 0),
                ave0::DescriptorWrite::ssbo(9, local_fog_buffers.back()->buf),
                ave0::DescriptorWrite::image(10, *local_fog_sampler, *local_fog_atlas),
                ave0::DescriptorWrite::ssbo(11, control_density_buffers.back()->buf),
                pt_shadow_write,
                ave0::DescriptorWrite::image(15, *water_normal_sampler, *water_normal_texture),
                ave0::DescriptorWrite::image(16, *water_normal_sampler, *block_normal_textures[0]),
                ave0::DescriptorWrite::image(17, *water_normal_sampler, *block_normal_textures[1]),
                ave0::DescriptorWrite::image(18, *water_normal_sampler, *block_normal_textures[2]),
                ave0::DescriptorWrite::image(19, *water_normal_sampler, *block_normal_textures[3]),
                ave0::DescriptorWrite::image(20, *water_normal_sampler, *block_normal_textures[4]),
                ave0::DescriptorWrite::image(21, *water_normal_sampler, *block_normal_textures[5]),
                ave0::DescriptorWrite::image(22, *water_normal_sampler, *block_normal_textures[6]),
            }
        ));
        descriptor_sky.push_back(scene_descriptor_pool->allocate_and_write(
            sky_pipeline->descriptor_set_layout(),
            {
                ave0::DescriptorWrite::ubo(0, ubo_buffers.back()->buf),
                ave0::DescriptorWrite::image(1, *sky_sampler, *sky_texture),
                ave0::DescriptorWrite::ssbo(3, froxel_buffers.back()->buf),
            }
        ));
    }
    const auto bytes = VkDeviceSize(grid_x) * grid_y * (froxel_depth * 4 + 2) * sizeof(glm::vec4)
        + fog_control_grid_bytes + sizeof(FogControlUpload);
    volume_status = std::format("Froxel {}x{}x{} + control 64^3x16 | {:.1f} MiB/image, {:.1f} MiB total (SSBO only)",
        grid_x, grid_y, froxel_depth, double(bytes) / 1048576.0, double(bytes * count) / 1048576.0);
    lg << volume_status << alib0::endlog;
}

auto App::setup_textures() -> void {
    sampler = std::make_shared<ave0::Sampler>();
    if(!sampler->create(profile.device())) panicf("Cannot create default sampler.");

    cube_texture = std::make_shared<ave0::Image>(ave0::Image::load(
        profile.device(), profile.upload_context(),
        alib0::load_entry("test_data/imgs/ice.png").open(), VK_FORMAT_R8G8B8A8_SRGB));
    if(!cube_texture || !cube_texture->valid()) panicf("Cannot load test_data/imgs/ice.png.");

    sky_sampler = std::make_shared<ave0::Sampler>();
    {
        ave0::SamplerCreateInfo sci {};
        sci.address_u = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sci.address_v = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.address_w = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if(!sky_sampler->create(profile.device(), sci)) panicf("Cannot create sky sampler.");
    }
    sky_texture = cube_texture;

    water_normal_sampler = std::make_shared<ave0::Sampler>();
    {
        ave0::SamplerCreateInfo sci {};
        sci.address_u = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sci.address_v = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sci.address_w = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        if(!water_normal_sampler->create(profile.device(), sci)) panicf("Cannot create water normal sampler.");
    }

    const auto load_normal = [&](const std::string& file) -> std::shared_ptr<ave0::Image> {
        for(const auto* prefix : { "fog/textures/", "../examples/fog/textures/",
                                   "examples/fog/textures/", "textures/" }) {
            auto img = std::make_shared<ave0::Image>(ave0::Image::load(
                profile.device(), profile.upload_context(),
                alib0::load_entry(std::string(prefix) + file).open(), VK_FORMAT_R8G8B8A8_UNORM));
            if(img->valid()) {
                return img;
            }
        }
        panicf("Cannot find or load texture '{}'; run examples/fog/build_shaders.sh.", file);
    };

    water_normal_texture = load_normal("water_normal.png");

    const std::array<const char*, 7> block_normal_files {
        "grass_top_normal.png", "grass_side_normal.png", "stone_normal.png",
        "wood_normal.png", "leaves_normal.png", "sand_normal.png", "roof_normal.png"
    };
    for(std::size_t i = 0; i < block_normal_textures.size(); ++i)
        block_normal_textures[i] = load_normal(block_normal_files[i]);
    lg << "Loaded " << block_normal_textures.size() << " block normal maps (256x256)." << alib0::endlog;

    if(!cfg.sky.texture.empty()) {
        auto sky = std::make_shared<ave0::Image>(ave0::Image::load(
            profile.device(), profile.upload_context(),
            alib0::load_entry(cfg.sky.texture).open(), VK_FORMAT_R8G8B8A8_SRGB));
        if(sky->valid()) sky_texture = std::move(sky);
    }

    lg << "Loaded ice.png (cubes) " << cube_texture->extent().width << "x"
       << cube_texture->extent().height << "; water normal "
       << water_normal_texture->extent().width << "x"
       << water_normal_texture->extent().height << alib0::endlog;
}

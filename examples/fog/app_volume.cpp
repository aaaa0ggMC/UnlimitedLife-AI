#include "app.h"

namespace {
constexpr std::array<unsigned, 1> shadow_sizes { 2048 };
constexpr unsigned query_count = 6;

struct alignas(16) ShadowPush {
    glm::mat4 model { 1.0f };
    glm::mat4 light_view_proj { 1.0f };
};
static_assert(sizeof(ShadowPush) == 128);

void compute_dependency(VkCommandBuffer commands, VkPipelineStageFlags destination) {
    fog_bridge::memory_barrier(commands, {
        .src_stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        .src_access = VK_ACCESS_SHADER_WRITE_BIT,
        .dst_stage = destination,
        .dst_access = VK_ACCESS_SHADER_READ_BIT,
    });
}
} // namespace

auto App::setup_shadows() -> void {
    shadow_pipeline.reset();
    shadow_instanced_pipeline.reset();
    for(auto& render : shadow_renders) render.reset();
    for(auto& images : shadow_images) images.clear();
    point_shadow_sampler.reset();
    for(auto& slot : point_shadow_renders) for(auto& render : slot) render.reset();
    point_shadow_images.clear();
    point_shadow_array_views.clear();
    point_shadow_layer_views.clear();
    point_shadow_cache.clear();
    const auto count = profile.swapchain().image_count();
    shadow_cache.assign(count, {});
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
    const auto required = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    for(const auto format : { VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM }) {
        if(fog_bridge::supports_format(profile.device(), format, required)) { depth_format = format; break; }
    }
    if(depth_format == VK_FORMAT_UNDEFINED) panicf("No sampled depth format for fog shadows.");
    shadow_sampler = std::make_shared<ave0::Sampler>();
    {
        ave0::SamplerCreateInfo sci {};
        sci.mag_filter = VK_FILTER_NEAREST;
        sci.min_filter = VK_FILTER_NEAREST;
        sci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.address_u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        sci.address_v = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        sci.address_w = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        sci.border_color = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        if(!shadow_sampler->create(profile.device(), sci)) panicf("Cannot create shadow sampler.");
    }
    for(unsigned light = 0; light < shadow_sizes.size(); ++light) {
        std::vector<VkImageView> views;
        views.reserve(count);
        for(unsigned i = 0; i < count; ++i) {
            auto image = std::make_shared<ave0::Image>();
            ave0::ImageCreateInfo ici {};
            ici.width = shadow_sizes[light];
            ici.height = shadow_sizes[light];
            ici.format = depth_format;
            ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            ici.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
            if(!image->create(profile.device(), ici)) panicf("Cannot allocate shadow image.");
            views.push_back(image->view());
            shadow_images[light].push_back(std::move(image));
        }
        shadow_renders[light] = std::make_unique<fog_bridge::DepthPass>();
        if(!shadow_renders[light]->create(profile.device(), &profile.swapchain(), depth_format,
            { shadow_sizes[light], shadow_sizes[light] }, views)) {
            panicf("Cannot create shadow render pass.");
        }
    }
    // 点光 cube shadow：每张交换链图像一份 2D array（6*max_shadow_lights 层）。
    point_shadow_sampler = std::make_shared<ave0::Sampler>();
    {
        ave0::SamplerCreateInfo sci {};
        sci.mag_filter = VK_FILTER_NEAREST;
        sci.min_filter = VK_FILTER_NEAREST;
        sci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.address_u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        sci.address_v = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        sci.address_w = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        sci.border_color = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        if(!point_shadow_sampler->create(profile.device(), sci)) panicf("Cannot create point shadow sampler.");
    }
    const unsigned shadow_layers = point_shadow_faces * max_shadow_lights;
    point_shadow_images.assign(count, {});
    point_shadow_array_views.assign(count, {});
    point_shadow_layer_views.assign(count, {});
    for(unsigned i = 0; i < count; ++i) {
        auto image = std::make_shared<ave0::Image>();
        ave0::ImageCreateInfo ici {};
        ici.width = point_shadow_resolution;
        ici.height = point_shadow_resolution;
        ici.array_layers = shadow_layers;
        ici.format = depth_format;
        ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ici.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
        ici.create_view = false;
        if(!image->create(profile.device(), ici)) panicf("Cannot allocate point shadow cube array.");
        point_shadow_images[i] = image;

        auto arr_view = std::make_shared<ave0::ImageView>();
        ave0::ImageViewCreateInfo avci {};
        avci.image = image->handle();
        avci.format = depth_format;
        avci.view_type = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        avci.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
        avci.layer_count = shadow_layers;
        if(!arr_view->create(profile.device(), avci)) panicf("Cannot create point shadow array view.");
        point_shadow_array_views[i] = std::move(arr_view);

        point_shadow_layer_views[i].reserve(shadow_layers);
        for(unsigned layer = 0; layer < shadow_layers; ++layer) {
            auto view = std::make_shared<ave0::ImageView>();
            ave0::ImageViewCreateInfo lvci {};
            lvci.image = image->handle();
            lvci.format = depth_format;
            lvci.view_type = VK_IMAGE_VIEW_TYPE_2D;
            lvci.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
            lvci.base_array_layer = layer;
            lvci.layer_count = 1;
            if(!view->create(profile.device(), lvci)) panicf("Cannot create point shadow layer view.");
            point_shadow_layer_views[i].push_back(std::move(view));
        }
    }
    for(unsigned slot = 0; slot < max_shadow_lights; ++slot) {
        for(unsigned face = 0; face < point_shadow_faces; ++face) {
            std::vector<VkImageView> views;
            views.reserve(count);
            for(unsigned i = 0; i < count; ++i) {
                views.push_back(point_shadow_layer_views[i][slot * point_shadow_faces + face]->handle());
            }
            point_shadow_renders[slot][face] = std::make_unique<fog_bridge::DepthPass>();
            if(!point_shadow_renders[slot][face]->create(profile.device(), &profile.swapchain(), depth_format,
                { point_shadow_resolution, point_shadow_resolution }, views)) {
                panicf("Cannot create point shadow render pass.");
            }
        }
    }
    point_shadow_cache.assign(count, {});
    point_shadow_cleared.assign(count, {});

    auto vertex = ave0::vertex_layout<ave0::Shape::Vertex>().build();
    vertex.attributes.resize(1);
    const auto shadow_bindings = fog_bridge::parse_descriptor_bindings(
        R"([["ubo",0],["ssbo",2]])", fog_bridge::ShaderStage::vertex);
    const VkPushConstantRange shadow_push { VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(ShadowPush) };

    shadow_pipeline = std::make_unique<fog_bridge::GraphicsPass>();
    if(!shadow_pipeline->create(profile.device(), "fog/shaders/shadow-vert.spv", "fog/shaders/shadow-frag.spv",
        vertex, shadow_bindings, std::span<const VkPushConstantRange>(&shadow_push, 1),
        VK_CULL_MODE_BACK_BIT, VK_FRONT_FACE_COUNTER_CLOCKWISE,
        true, true, VK_COMPARE_OP_LESS, false, true, true, 1.25f, 1.75f,
        shadow_renders[0]->render_pass, VK_FORMAT_UNDEFINED, depth_format)) {
        panicf("Cannot create shadow pipeline.");
    }
    shadow_instanced_pipeline = std::make_unique<fog_bridge::GraphicsPass>();
    if(!shadow_instanced_pipeline->create(profile.device(), "fog/shaders/shadow-instanced-vert.spv", "fog/shaders/shadow-frag.spv",
        vertex, shadow_bindings, std::span<const VkPushConstantRange>(&shadow_push, 1),
        VK_CULL_MODE_BACK_BIT, VK_FRONT_FACE_COUNTER_CLOCKWISE,
        true, true, VK_COMPARE_OP_LESS, false, true, true, 1.25f, 1.75f,
        shadow_renders[0]->render_pass, VK_FORMAT_UNDEFINED, depth_format)) {
        panicf("Cannot create shadow instanced pipeline.");
    }

    gpu_queries = std::make_unique<FogGpuQueries>();
    const auto gfx_family = profile.device().queue_families().graphics.value_or(0);
    gpu_queries->valid_bits = fog_bridge::queue_timestamp_valid_bits(profile.device(), gfx_family);
    if(gpu_queries->valid_bits > 0) {
        gpu_queries->pool = std::make_unique<ave0::QueryPool>();
        if(!gpu_queries->pool->create(profile.device(), count * query_count, VK_QUERY_TYPE_TIMESTAMP)) {
            gpu_queries->pool.reset();
            gpu_status = "Cannot create GPU timestamp pool";
        }
    } else {
        gpu_status = "GPU timestamps unsupported by selected queue";
    }
    gpu_queries->submitted.assign(count, false);
}

auto App::record_shadows(VkCommandBuffer commands, unsigned image) -> void {
    const auto set = descriptor_shadow.at(image);
    for(unsigned light = 0; light < shadow_sizes.size(); ++light) {
        const auto& cached = shadow_cache.at(image)[light];
        const glm::mat4& matrix = sun_shadow_matrix;
        const bool enabled = volume.shadows;
        // Each swapchain image owns its maps. Only a completed submission may validate them.
        if(cached.reusable(matrix, geometry_revision, enabled)) continue;
        // 禁用的图也要清空/进入可采样布局：描述符始终指向已初始化的图像。
        shadow_renders[light]->begin(commands, image);
        if(enabled) {
            shadow_pipeline->bind(commands);
            shadow_pipeline->bind_descriptor_set(commands, set);
            em.view<fog::Transform, fog::Renderable, fog::SurfaceMaterial, fog::DirectDraw>().each(
                [&](auto& transform, auto& renderable, auto& material, auto&) {
                    if(material.emission > 0.0f || !renderable.cast_shadow) return;
                    const ShadowPush push { transform.build_model_matrix(), matrix };
                    shadow_pipeline->push_constant(commands, push, VK_SHADER_STAGE_VERTEX_BIT);
                    const auto buffer = renderable.vertices.buffer;
                    const auto offset = renderable.vertices.offset;
                    vkCmdBindVertexBuffers(commands, 0, 1, &buffer, &offset);
                    vkCmdBindIndexBuffer(commands, renderable.indices.buffer,
                        renderable.indices.offset, VK_INDEX_TYPE_UINT32);
                    vkCmdDrawIndexed(commands, renderable.index_count, 1, 0, 0, 0);
                });
            if(instance_count > 0) {
                shadow_instanced_pipeline->bind(commands);
                shadow_instanced_pipeline->bind_descriptor_set(commands, set);
                const ShadowPush push { glm::mat4(1.0f), matrix };
                shadow_instanced_pipeline->push_constant(commands, push, VK_SHADER_STAGE_VERTEX_BIT);
                const auto buffer = cube_vertices.buffer;
                const auto offset = cube_vertices.offset;
                vkCmdBindVertexBuffers(commands, 0, 1, &buffer, &offset);
                vkCmdBindIndexBuffer(commands, cube_indices.buffer, cube_indices.offset, VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(commands, 36, instance_count, 0, 0, 0);
            }
        }
        shadow_renders[light]->end(commands);
    }
}

auto App::record_point_shadows(VkCommandBuffer commands, unsigned image) -> void {
    if(point_shadow_images.empty()) return;
    const auto set = descriptor_shadow.at(image);
    // Six 90° faces matching lighting.glsl's CUBE_DIR/CUBE_UP tables.
    static const glm::vec3 face_direction[point_shadow_faces] = {
        { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }
    };
    static const glm::vec3 face_up[point_shadow_faces] = {
        { 0, -1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }, { 0, -1, 0 }, { 0, -1, 0 }
    };
    for(unsigned slot = 0; slot < max_shadow_lights; ++slot) {
        const unsigned index = shadowed_lights[slot];
        auto& cleared = point_shadow_cleared.at(image).at(slot);
        const bool has_light = index < local_lights.size() && local_lights[index].enabled;
        if(!has_light) {
            // 无灯的 slot 也必须清一次并转入 READ_ONLY；否则描述符仍指向 UNDEFINED 图像。
            if(cleared) continue;
            for(unsigned face = 0; face < point_shadow_faces; ++face) {
                auto& render = point_shadow_renders[slot][face];
                if(!render) continue;
                render->begin(commands, image);
                render->end(commands);
            }
            cleared = true;
            continue;
        }
        const auto& light = local_lights[index];
        auto& cache = point_shadow_cache.at(image).at(slot);
        if(cache.reusable(index, light.position, light.range, geometry_revision)) continue;
        const float far_plane = std::max(light.range, 0.2f);
        auto projection = glm::perspectiveRH_ZO(glm::radians(90.0f), 1.0f, 0.05f, far_plane);
        projection[1][1] *= -1.0f;
        for(unsigned face = 0; face < point_shadow_faces; ++face) {
            auto& render = point_shadow_renders[slot][face];
            if(!render) continue;
            const glm::mat4 view = glm::lookAtRH(light.position,
                light.position + face_direction[face], face_up[face]);
            const glm::mat4 matrix = projection * view;
            render->begin(commands, image);
            shadow_pipeline->bind(commands);
            shadow_pipeline->bind_descriptor_set(commands, set);
            em.view<fog::Transform, fog::Renderable, fog::SurfaceMaterial, fog::DirectDraw>().each(
                [&](auto& transform, auto& renderable, auto& material, auto&) {
                    if(material.emission > 0.0f || !renderable.cast_shadow) return;
                    const ShadowPush push { transform.build_model_matrix(), matrix };
                    shadow_pipeline->push_constant(commands, push, VK_SHADER_STAGE_VERTEX_BIT);
                    const auto buffer = renderable.vertices.buffer;
                    const auto offset = renderable.vertices.offset;
                    vkCmdBindVertexBuffers(commands, 0, 1, &buffer, &offset);
                    vkCmdBindIndexBuffer(commands, renderable.indices.buffer,
                        renderable.indices.offset, VK_INDEX_TYPE_UINT32);
                    vkCmdDrawIndexed(commands, renderable.index_count, 1, 0, 0, 0);
                });
            if(instance_count > 0) {
                shadow_instanced_pipeline->bind(commands);
                shadow_instanced_pipeline->bind_descriptor_set(commands, set);
                const ShadowPush push { glm::mat4(1.0f), matrix };
                shadow_instanced_pipeline->push_constant(commands, push, VK_SHADER_STAGE_VERTEX_BIT);
                const auto buffer = cube_vertices.buffer;
                const auto offset = cube_vertices.offset;
                vkCmdBindVertexBuffers(commands, 0, 1, &buffer, &offset);
                vkCmdBindIndexBuffer(commands, cube_indices.buffer, cube_indices.offset, VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(commands, 36, instance_count, 0, 0, 0);
            }
            render->end(commands);
        }
        cache = PointShadowCache{ light.position, light.range, geometry_revision, true, index };
        cleared = true;
    }
}

auto App::record_volume(VkCommandBuffer commands, unsigned image, unsigned output) -> void {
    const auto stamp = [&](unsigned slot) {
        if(gpu_queries->pool) gpu_queries->pool->cmd_write_timestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
            image * query_count + slot);
    };
    if(gpu_queries->pool) {
        gpu_queries->pool->cmd_reset(commands, image * query_count, query_count);
        gpu_queries->pool->cmd_write_timestamp(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, image * query_count);
    }
    record_shadows(commands, image);
    // 位置切分 + 点光 cube shadow：先算每 cell 的光源掩码，再渲染阴影。
    if(light_cull_pipeline && light_mask_buffers.size() && local_lights_enabled) {
        light_cull_pipeline->bind_descriptor_set(commands, descriptor_light_cull.at(image));
        light_cull_pipeline->dispatch(commands, (froxel_extent.x + 3) / 4,
            (froxel_extent.y + 3) / 4, (froxel_depth + 3) / 4);
        compute_dependency(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    }
    record_point_shadows(commands, image);
    compute_dependency(commands, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    stamp(1);
#ifdef __ANDROID__
    if(android_no_volume) {
        // Keep all timestamp slots defined without executing any volume compute pass.
        stamp(2);
        stamp(3);
        stamp(4);
        return;
    }
#endif
    bool generated = false;
    for(unsigned slot = 0; slot < max_local_fog_volumes; ++slot) {
        if(!(local_fog_snapshot->counts.y & (1u << slot))
            || generated_control_fog.at(image)[slot] == control_fog_revisions[slot]) continue;
        control_fog_pipeline->dispatch_with_push(commands, descriptor_control_fog.at(image),
            glm::uvec4(slot, 0u, 0u, 0u),
            fog_control_grid_size / 4, fog_control_grid_size / 4, fog_control_grid_size / 4);
        generated = true;
    }
    // Per-image fences protect reuse; publish new density to all sampling stages.
    if(generated) compute_dependency(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    froxel_pipeline->bind_descriptor_set(commands, descriptor_froxel.at(image));
    froxel_pipeline->dispatch(commands, (froxel_extent.x + 3) / 4, (froxel_extent.y + 3) / 4, (froxel_depth + 3) / 4);
    compute_dependency(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    stamp(2);
    temporal_pipeline->bind_descriptor_set(commands, descriptor_temporal.at(image)[output]);
    temporal_pipeline->dispatch(commands, (froxel_extent.x + 3) / 4, (froxel_extent.y + 3) / 4, (froxel_depth + 3) / 4);
    compute_dependency(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    stamp(3);
    integrate_pipeline->bind_descriptor_set(commands, descriptor_integrate.at(image)[output]);
    integrate_pipeline->dispatch(commands, (froxel_extent.x + 7) / 8, (froxel_extent.y + 7) / 8);
    compute_dependency(commands, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    stamp(4);
}

auto App::read_gpu_timings(unsigned image) -> void {
    if(!gpu_queries->pool || !gpu_queries->submitted.at(image)) return;
    std::array<std::uint64_t, query_count> ticks {};
    // 不阻塞 CPU 等待 profiling 结果：未就绪直接跳过本帧。
    if(vkGetQueryPoolResults(
            profile.device().handle(),
            gpu_queries->pool->handle(),
            image * query_count,
            query_count,
            sizeof(ticks),
            ticks.data(),
            sizeof(std::uint64_t),
            VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
        return;
    }
    const auto bits = gpu_queries->valid_bits;
    const auto mask = bits == 64 ? ~std::uint64_t(0) : (std::uint64_t(1) << bits) - 1;
    const double scale = fog_bridge::device_limits(profile.device()).timestampPeriod * 1e-6;
    const auto ms = [&](unsigned a, unsigned b) { return double((ticks[b] - ticks[a]) & mask) * scale; };
    gpu_status = std::format("GPU ms | shadow {:.2f} | density+inject {:.2f} | temporal {:.2f} | integrate {:.2f} | scene+UI {:.2f} | total {:.2f}",
        ms(0, 1), ms(1, 2), ms(2, 3), ms(3, 4), ms(4, 5), ms(0, 5));
}

auto App::apply_weather() -> void {
    volume.weather = std::clamp(volume.weather, 0, 3);
    if(applied_weather == volume.weather) return;
    applied_weather = volume.weather;
    ++history_epoch;
    if(volume.weather == 0) return; // Custom keeps the current values.
    auto& params = fog.params();
    params.start = 0.5f;
    cfg.fog.anim_period = 90.0f;
    cfg.fog.height_falloff = 0.25f;
    cfg.fog.ground_y = -0.5f;
    if(volume.weather == 1) {
        cfg.fog.density = 0.10f; cfg.fog.mist_density = 0.035f;
        cfg.fog.noise_amount = 0.15f; cfg.fog.noise_scale = 0.06f;
        cfg.fog.anim_amplitude = 0.12f;
        params.color = glm::vec3(0.75f, 0.79f, 0.82f);
    } else if(volume.weather == 2) {
        cfg.fog.density = 0.035f; cfg.fog.mist_density = 0.16f;
        cfg.fog.noise_amount = 1.0f; cfg.fog.noise_scale = 0.14f;
        cfg.fog.anim_amplitude = 0.45f;
        params.color = glm::vec3(0.58f, 0.70f, 0.78f);
    } else {
        cfg.fog.density = 0.008f; cfg.fog.mist_density = 0.035f;
        cfg.fog.noise_amount = 0.55f; cfg.fog.noise_scale = 0.08f;
        cfg.fog.anim_amplitude = 0.20f;
        volume.layer_center = 18.0f; volume.layer_thickness = 5.0f;
        params.color = glm::vec3(0.68f, 0.77f, 0.88f);
    }
}

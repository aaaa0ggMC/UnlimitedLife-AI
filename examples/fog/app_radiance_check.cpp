#include "app.h"
#include <iostream>

namespace {
void require_gpu(bool condition, std::string_view message) {
    if(!condition) throw std::runtime_error(std::string(message));
}

std::size_t exercise_radiance(ave0::RenderProfile& profile) {
    const auto& dev = profile.device();
    const auto& upload = profile.upload_context();

    const auto make_compute = [&](std::string_view spv, std::string_view bindings_json,
                                  std::span<const VkPushConstantRange> push_ranges = {}) {
        auto pass = std::make_unique<fog_bridge::ComputePass>();
        auto bindings = fog_bridge::parse_descriptor_bindings(bindings_json, fog_bridge::ShaderStage::compute);
        require_gpu(pass->create(dev, spv, bindings, push_ranges), std::format("Cannot create compute pipeline '{}'", spv));
        return pass;
    };

    auto pipeline = make_compute("fog/shaders/radiance-check.spv",
        R"([["ubo",0],["ssbo",3],["sampler",4],["ssbo",9],["sampler",10],["ssbo",11],["ssbo",13],["sampler",14]])");

    constexpr unsigned control_size = fog_control_grid_size;
    constexpr std::size_t control_cells = std::size_t(control_size) * control_size * control_size;

    fog_bridge::GpuBuffer control_density;
    require_gpu(control_density.create(dev, control_cells * sizeof(float), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, ave0::MemoryUsage::GpuToCpu, true),
        "Cannot create control_density buffer");
    fog_bridge::GpuBuffer control_fields;
    require_gpu(control_fields.create(dev, sizeof(GpuFogControlField), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, ave0::MemoryUsage::CpuToGpu, true),
        "Cannot create control_fields buffer");

    const VkPushConstantRange ctrl_push { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(glm::uvec4) };
    auto control_pipeline = make_compute("fog/shaders/control-density.spv",
        R"([["ssbo",11],["ssbo",12]])", std::span<const VkPushConstantRange>(&ctrl_push, 1));

    fog_bridge::GpuBuffer camera;
    require_gpu(camera.create(dev, sizeof(CameraFogUbo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, ave0::MemoryUsage::CpuToGpu, true), "Cannot create camera buffer");
    fog_bridge::GpuBuffer output;
    require_gpu(output.create(dev, 1088 * sizeof(glm::vec4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, ave0::MemoryUsage::GpuToCpu, true), "Cannot create output buffer");
    fog_bridge::GpuBuffer integrated;
    require_gpu(integrated.create(dev, 66 * sizeof(glm::vec4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, ave0::MemoryUsage::GpuToCpu, true), "Cannot create integrated buffer");
    fog_bridge::GpuBuffer filtered;
    require_gpu(filtered.create(dev, 64 * sizeof(glm::vec4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, ave0::MemoryUsage::CpuToGpu, true), "Cannot create filtered buffer");

    auto integrate_pipeline = make_compute("fog/shaders/froxel-integrate.spv",
        R"([["ubo",0],["ssbo",3],["ssbo",8],["sampler",4],["ssbo",9],["sampler",10],["ssbo",11],["sampler",14]])");

    fog_bridge::GpuBuffer media;
    require_gpu(media.create(dev, sizeof(LocalFogUpload), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, ave0::MemoryUsage::CpuToGpu, true), "Cannot create media buffer");

    ave0::Image shadow;
    {
        ave0::ImageCreateInfo ici {};
        ici.width = 1; ici.height = 1; ici.format = VK_FORMAT_R8_UNORM; ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
        require_gpu(shadow.create(dev, ici), "Cannot create dummy shadow image");
    }
    ave0::Image point_shadow;
    {
        ave0::ImageCreateInfo ici {};
        ici.width = 1; ici.height = 1; ici.array_layers = 6; ici.format = VK_FORMAT_R8_UNORM;
        ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT; ici.create_view = false;
        require_gpu(point_shadow.create(dev, ici), "Cannot create dummy point_shadow image");
    }
    ave0::ImageView point_shadow_view;
    {
        ave0::ImageViewCreateInfo vci {};
        vci.image = point_shadow.handle(); vci.format = VK_FORMAT_R8_UNORM;
        vci.view_type = VK_IMAGE_VIEW_TYPE_2D_ARRAY; vci.aspect = VK_IMAGE_ASPECT_COLOR_BIT; vci.layer_count = 6;
        require_gpu(point_shadow_view.create(dev, vci), "Cannot create dummy point_shadow_view");
    }
    ave0::Image atlas;
    {
        ave0::ImageCreateInfo ici {};
        ici.width = 1; ici.height = 1; ici.depth = 1; ici.image_type = VK_IMAGE_TYPE_3D;
        ici.format = VK_FORMAT_R8_UNORM; ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
        require_gpu(atlas.create(dev, ici), "Cannot create dummy atlas image");
    }
    ave0::Sampler sampler;
    require_gpu(sampler.create(dev), "Cannot create dummy sampler");

    ave0::DescriptorPool descriptors;
    {
        ave0::DescriptorPoolCreateInfo dpci {};
        dpci.max_sets = 3;
        dpci.pool_sizes = {
            { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2 },
            { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 10 },
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8 },
        };
        require_gpu(descriptors.create(dev, dpci), "Cannot create radiance descriptor pool");
    }
    const auto set = descriptors.allocate_and_write(pipeline->descriptor_set_layout(), {
        ave0::DescriptorWrite::ubo(0, camera.buf), ave0::DescriptorWrite::ssbo(13, output.buf),
        ave0::DescriptorWrite::ssbo(11, control_density.buf),
        ave0::DescriptorWrite::ssbo(3, integrated.buf),
        ave0::DescriptorWrite::ssbo(9, media.buf), ave0::DescriptorWrite::image(4, sampler, shadow),
        ave0::DescriptorWrite::image(10, sampler, atlas),
        ave0::DescriptorWrite::image(14, sampler, point_shadow_view.handle())
    });
    require_gpu(set != VK_NULL_HANDLE, "Cannot allocate radiance descriptors");
    const auto integrate_set = descriptors.allocate_and_write(integrate_pipeline->descriptor_set_layout(), {
        ave0::DescriptorWrite::ubo(0, camera.buf), ave0::DescriptorWrite::ssbo(3, integrated.buf),
        ave0::DescriptorWrite::ssbo(8, filtered.buf), ave0::DescriptorWrite::ssbo(9, media.buf),
        ave0::DescriptorWrite::ssbo(11, control_density.buf),
        ave0::DescriptorWrite::image(4, sampler, shadow),
        ave0::DescriptorWrite::image(10, sampler, atlas),
        ave0::DescriptorWrite::image(14, sampler, point_shadow_view.handle())
    });
    require_gpu(integrate_set != VK_NULL_HANDLE, "Cannot allocate froxel integration descriptors");
    const auto control_set = descriptors.allocate_and_write(control_pipeline->descriptor_set_layout(), {
        ave0::DescriptorWrite::ssbo(11, control_density.buf), ave0::DescriptorWrite::ssbo(12, control_fields.buf)
    });
    require_gpu(control_set != VK_NULL_HANDLE, "Cannot allocate control-density descriptors");

    require_gpu(upload.submit_immediate([&](VkCommandBuffer command) {
        fog_bridge::image_barrier(command, {
            .image = point_shadow.handle(),
            .old_layout = VK_IMAGE_LAYOUT_UNDEFINED,
            .new_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            .dst_stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            .dst_access = VK_ACCESS_SHADER_READ_BIT,
            .subresource_range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6 },
        });
        fog_bridge::image_barrier(command, {
            .image = shadow.handle(),
            .old_layout = VK_IMAGE_LAYOUT_UNDEFINED,
            .new_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            .dst_stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            .dst_access = VK_ACCESS_SHADER_READ_BIT,
        });
        fog_bridge::image_barrier(command, {
            .image = atlas.handle(),
            .old_layout = VK_IMAGE_LAYOUT_UNDEFINED,
            .new_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            .dst_stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            .dst_access = VK_ACCESS_SHADER_READ_BIT,
        });
    }), "Cannot submit radiance-check image transitions");

    // Run generation once per regression fixture, never inside the radiance parameter sweep.
    const auto generate_control = [&](const GpuFogControlField& field) {
        require_gpu(control_fields.upload(field), "Cannot upload control-density fixture");
        require_gpu(upload.submit_immediate([&](VkCommandBuffer command) {
            control_pipeline->dispatch_with_push(command, control_set, glm::uvec4(0u),
                (control_size + 3) / 4, (control_size + 3) / 4, (control_size + 3) / 4);
            fog_bridge::memory_barrier(command, {
                .src_stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                .src_access = VK_ACCESS_SHADER_WRITE_BIT,
                .dst_stage = VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                .dst_access = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_SHADER_READ_BIT,
            });
        }), "Cannot submit control-density dispatch");
        require_gpu(control_density.buf.invalidate(), "Cannot invalidate control-density readback");
        const auto* values = static_cast<const float*>(control_density.buf.mapped_data());
        require_gpu(values != nullptr, "control_density not mapped");
        std::vector<float> result(values, values + control_cells);
        for(float value : result) require_gpu(std::isfinite(value) && value >= 0.0f && value <= 1.0f,
            "Control density is nonfinite or outside [0,1]");
        return result;
    };
    GpuFogControlField field {};
    const auto empty = generate_control(field);
    require_gpu(std::ranges::all_of(empty, [](float value) { return value == 0.0f; }),
        "Empty control field is not zero");
    field.info = glm::uvec4(1, 17, 1, 0);
    field.points[0].position_radius = glm::vec4(0.5f, 0.5f, 0.5f, 0.35f);
    field.points[0].density_softness = glm::vec4(2.0f, 0.5f, 0.0f, 0.0f);
    const auto plain = generate_control(field);
    const float core_density = 1.0f - std::exp(-2.0f);
    for(unsigned z = 0; z < control_size; ++z) for(unsigned y = 0; y < control_size; ++y)
        for(unsigned x = 0; x < control_size; ++x) {
            const glm::vec3 p = glm::vec3(x, y, z) / float(control_size - 1);
            const float radius = glm::length(p - glm::vec3(0.5f));
            const float value = plain[(std::size_t(z) * control_size + y) * control_size + x];
            if(radius <= 0.175f) require_gpu(std::abs(value - core_density) < 0.000002f,
                "Single control point core disagrees with 1-exp(-density)");
            if(radius >= 0.35f) require_gpu(value == 0.0f, "Control density escaped point radius");
        }
    field.noise = glm::vec4(3.5f, 0.8f, 0.0f, 0.0f);
    field.noise_offset = glm::vec4(0.13f, 0.27f, 0.41f, 0.0f);
    const auto single_octave = generate_control(field);
    field.info.z = 4;
    const auto noisy = generate_control(field);
    require_gpu(noisy != plain && noisy != single_octave, "Multilayer noise did not change the control field");
    require_gpu(noisy == generate_control(field), "Control noise is not repeatable");
    field.info.y = 91;
    const auto reseeded = generate_control(field);
    require_gpu(reseeded != noisy, "Control noise seed did not change the field");
    require_gpu(reseeded == generate_control(field), "Reseeded control noise is not repeatable");
    // Generate empty again after populated fields to detect stale density on regeneration.
    require_gpu(empty == generate_control(GpuFogControlField{}), "Empty regeneration retained stale control density");
    std::size_t checked = 0;
    bool images_initialized = false;
    for(float g : { -0.85f, -0.45f, 0.0f, 0.45f, 0.85f })
        for(float density : { 0.0f, 1e-12f, 0.035f, 0.475f, 3.0f }) for(float exposure : { -3.0f, 0.0f, 3.0f })
            for(bool cutoff : { false, true }) for(bool locals : { false, true }) for(bool slant : {false, true})
                for(bool encoded : {false, true}) {
        CameraFogUbo ubo {};
        ubo.volume_params.x = g;
        ubo.fog_extra.w = density;
        ubo.fog_params = glm::vec4(8.0f, 300.0f, 0.0f, 0.0f);
        ubo.view = glm::mat4(1.0f);
        ubo.proj = glm::mat4(1.0f);
        ubo.inverse_view_proj = glm::scale(glm::mat4(1.0f), glm::vec3(1, 1, -1));
        ubo.inverse_view_proj[3].x = slant ? 1.0f : 0.0f;
        ubo.froxel_grid = glm::vec4(1, 1, 64, 1);
        ubo.fog_anim.w = cutoff ? 1.0f : 0.0f;
        ubo.local_fog_info.x = locals ? 1.0f : 0.0f;
        ubo.fog_color = glm::vec4(0.7f, 0.8f, 0.9f, 1.0f);
        ubo.light_direction.w = 0.24f;
        ubo.volume_params.y = 0.9f;
        ubo.display_params = glm::vec4(exposure, 1.0f, encoded ? 1.0f : 0.0f, 0.0f);
        LocalFogUpload local;
        if(locals) {
            local.counts.x = 1;
            // A local slab beyond the old end=55 remains part of the world-space medium.
            auto& slab = local.entries[0];
            slab.world_to_local = glm::inverse(glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -72))
                * glm::scale(glm::mat4(1.0f), glm::vec3(10, 10, 4)));
            slab.params = glm::vec4(0.2f, 0, 0, 0);
            slab.scattering = glm::vec4(0.7f, 0.8f, 0.9f, 0.9f);
            slab.bounds = glm::vec4(0, 0, -72, glm::length(glm::vec3(10, 10, 4)) * 0.5f);
        }
        require_gpu(media.upload(local), "Cannot upload radiance local media");
        std::array<glm::vec4, 64> coefficients;
        coefficients.fill(glm::vec4(glm::vec3(ubo.fog_color) * (density * 0.9f * 0.24f), density));
        require_gpu(filtered.upload(coefficients), "Cannot upload homogeneous integration coefficients");
        require_gpu(camera.upload(ubo), "Cannot upload radiance UBO");
        require_gpu(upload.submit_immediate([&](VkCommandBuffer command) {
            integrate_pipeline->bind_descriptor_set(command, integrate_set);
            integrate_pipeline->dispatch(command, 1, 1);
            fog_bridge::memory_barrier(command, {
                .src_stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                .src_access = VK_ACCESS_SHADER_WRITE_BIT,
                .dst_stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                .dst_access = VK_ACCESS_SHADER_READ_BIT,
            });
            pipeline->bind_descriptor_set(command, set);
            pipeline->dispatch(command, 1);
            fog_bridge::memory_barrier(command, {
                .src_stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                .src_access = VK_ACCESS_SHADER_WRITE_BIT,
                .dst_stage = VK_PIPELINE_STAGE_HOST_BIT,
                .dst_access = VK_ACCESS_HOST_READ_BIT,
            });
        }), "Cannot submit radiance dispatch");
        require_gpu(output.buf.invalidate(), "Cannot invalidate GPU readback");
        const auto* values = static_cast<const glm::vec4*>(output.buf.mapped_data());
        require_gpu(values != nullptr, "output buffer not mapped");
        for(unsigned i = 0; i < 64; ++i) {
            const auto composite = values[i];
            const auto source_data = values[64 + i];
            const auto source = values[128 + i];
            const auto fog = values[192 + i];
            const auto near = values[256 + i];
            const auto path = values[320 + i];
            const auto distant_lamp = values[384 + i];
            const auto surface = values[448 + i];
            const auto sky = values[512 + i];
            const float visibility[] = {1e-6f, 0.0001f, 0.001f, 0.01f, 0.1f, 0.5f, 0.9f, 1.0f};
            const float visible = visibility[i / 8];
            const auto linear_display = [encoded](float value) {
                if(!encoded) return value;
                return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
            };
            for(int c = 0; c < 3; ++c) {
                const float marker = linear_display(values[576 + i][c]);
                const float background = linear_display(values[640 + i][c]);
                const float material = linear_display(values[832 + i][c]);
                const float reflected = linear_display(values[896 + i][c]);
                require_gpu(std::abs(marker - background) <= visible + 0.000004f,
                    "Emissive marker screen contrast exceeds fog visibility (HDR is saturating through fog)");
                require_gpu(std::abs(material - reflected) <= visible + 0.000004f,
                    "Ordinary material emission bypassed fog visibility");
                if(visible <= 0.0001f) require_gpu(std::abs(values[576 + i][c] - values[640 + i][c]) < 1.0f / 255.0f,
                    "Heavily obscured emissive marker still differs by an 8-bit display level");
                const float glow = linear_display(values[704 + i][c]);
                require_gpu(std::abs(marker - std::min(background + visible * glow, 1.0f)) < 0.000004f,
                    "Emission is not attenuated in linear display space");
                require_gpu(std::abs(values[704 + i][c] - values[768 + i][c]) < 0.000002f,
                    "No-fog emission display changed");
                require_gpu(std::abs(values[960 + i][c] - values[1024 + i][c]) < 0.000004f,
                    "No-fog reflective/emissive material display changed");
            }
            const float distances[] = {1, 8, 16, 55, 80, 120, 240, 400};
            const float view_distance = distances[i / 8];
            const float tau = density * std::max(view_distance - (cutoff ? 8.0f : 0.0f), 0.0f)
                + (locals ? 0.2f * std::clamp(view_distance - 70.0f, 0.0f, 4.0f) : 0.0f);
            const float expected_t = std::exp(-tau);
            if(!locals) {
                const bool in_frustum = view_distance * (slant ? 0.70710678f : 1.0f) <= ubo.fog_params.y;
                if(in_frustum) require_gpu(std::abs(surface.a - expected_t) < std::max(1e-7f, expected_t * 0.0003f),
                    "Production froxel sampling froze attenuation for ordinary surfaces");
                require_gpu(density == 0.0f ? std::abs(sky.a - 1.0f) < 1e-6f : sky.a < 1e-6f,
                    "Sky stopped at a finite distance instead of converging optically");
                for(int c = 0; c < 3; ++c) {
                    if(in_frustum) require_gpu(std::abs(surface[c] - ubo.fog_color[c] * 0.9f * 0.24f * (1.0f - expected_t)) < 0.00005f,
                        "Production froxel scattering disagrees with homogeneous transport");
                    const float expected_sky = density == 0.0f ? 0.0f : ubo.fog_color[c] * 0.9f * 0.24f;
                    require_gpu(std::abs(sky[c] - expected_sky) < 0.00005f, "Sky asymptote is incorrect");
                }
            }
            require_gpu(std::abs(path.a - expected_t) < std::max(1e-7f, expected_t * 0.0003f),
                "Full camera-to-emitter transmittance disagrees with analytic global/local optical depth");
            for(int c = 0; c < 3; ++c) {
                const float expected_s = ubo.fog_color[c] * 0.9f * 0.24f * (1.0f - expected_t);
                require_gpu(std::abs(path[c] - expected_s) < 0.00005f,
                    "Full camera-to-emitter scattering disagrees with analytic transport");
                require_gpu(std::isfinite(distant_lamp[c]), "Distant lamp display is not finite");
                if(density == 0.0f && !locals)
                    require_gpu(std::abs(distant_lamp[c] - values[128 + i][c]) < 0.00001f,
                        "Vacuum introduced artificial view-distance dimming");
                if(i >= 8) require_gpu(distant_lamp[c] <= values[384 + i - 8][c] + 0.00001f,
                    "Distant lamp brightened while optical depth increased");
                if(density == 0.035f && exposure == 0.0f && i / 8 == 7)
                    require_gpu(distant_lamp[c] < values[384 + 24][c] - 0.1f,
                        "Lamp remained visually saturated beyond the froxel far boundary");
            }
            const float expected_start = cutoff ? 8.0f : 0.0f;
            require_gpu(near.x == expected_start && near.y == (locals ? 0.0f : expected_start),
                "Global/local near-cutoff interval mismatch");
            const float near_distance = 0.5f + float(i % 16);
            const float expected_near_t = std::exp(-density * std::max(near_distance - expected_start, 0.0f));
            require_gpu(std::abs(near.z - expected_near_t) < 0.00001f,
                "Near-distance transmittance disagrees with the configured cutoff");
            require_gpu(near.w == (cutoff && locals && near_distance < expected_start ? 0.0f : 1.0f),
                "Global injection cutoff leaked into local-medium range");
            require_gpu(std::isfinite(composite.w) && composite.w > 0.0f && composite.w <= 1.00001f,
                "GPU finite-emitter probability is out of bounds");
            require_gpu(std::isfinite(source_data.x) && source_data.x >= 0.0f && source_data.x <= source_data.y + 0.001f,
                "GPU scattering exceeds source radiance");
            const double mu = -1.0 + 2.0 * double(i % 8) / 7.0;
            const double phase = (1.0 - double(g) * g) / (4.0 * 3.141592653589793
                * std::pow(1.0 + double(g) * g - 2.0 * g * mu, 1.5));
            require_gpu(std::abs(source_data.z - phase) <= std::max(1e-6, phase * 0.0001),
                "GPU HG normalization disagrees with analytic phase");
            if(i / 8 == 0) {
                const double expected = 24.0 * 1e-6 / (0.11 * 0.11) * phase;
                require_gpu(std::abs(source_data.x / expected - 1.0) < 0.0002,
                    "GPU finite emitter does not approach point-source transport");
            }
            for(int c = 0; c < 3; ++c) {
                require_gpu(std::isfinite(composite[c]) && composite[c] >= 0.0f && composite[c] <= 1.00001f,
                    "GPU mapped composite is out of display range");
                require_gpu(source[c] > 0.95f && source[c] <= 1.00001f, "Emitter is not bright without fog");
                require_gpu(fog[c] >= 0.0f && fog[c] <= source[c] + 0.0001f, "Mapped fog exceeds the emitter");
                if(density == 0.0f) {
                    require_gpu(std::abs(composite[c] - source[c]) < 0.0001f, "Zero fog changed source radiance");
                    require_gpu(std::abs(fog[c]) < 0.00001f, "Zero fog generated scattering");
                }
            }
            ++checked;
        }
    }
    return checked;
}
} // namespace

int check_radiance_gpu() {
    try {
        ave0::Context context;
        ave0::RenderProfile profile;
        require_gpu(profile.build_headless(&context, false), "Cannot create headless Vulkan profile");
        const auto checked = exercise_radiance(profile);
        std::cout << "Radiance GPU PASS: " << checked << " cases, production control-density empty/core/bounds/multilayer/seed/repeatability, emissive display contrast/sRGB, production froxel integration/sampling, slanted rays, optical sky convergence, near-cutoff modes, zero-fog invariance\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr << "Radiance GPU FAIL: " << error.what() << '\n';
        return 1;
    }
}

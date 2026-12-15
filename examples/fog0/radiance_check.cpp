#include "fog_types.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fog0 {

namespace {

    void require_gpu(bool cond, std::string_view msg) {
        if (!cond) throw std::runtime_error(std::string(msg));
    }

    struct ComputePass {
        ave0::ShaderModule shader;
        ave0::DescriptorSetLayout set_layout;
        ave0::PipelineLayout layout;
        ave0::ComputePipeline pipeline;

        bool create(
            const ave0::Device& device,
            std::string_view spv_path,
            const ave0::DescriptorSetLayoutInfo& dsl_info,
            std::span<const VkPushConstantRange> pcs,
            ave0::Reporter rep
        ) {
            const auto entry = alib0::load_entry(spv_path);
            return shader.create_from_entry(device, entry, rep)
                && set_layout.create(device, dsl_info, rep)
                && layout.create(device, std::array { set_layout.handle() }, pcs, rep)
                && pipeline.create(device, ave0::ComputePipelineDesc {
                    .layout = layout.handle(),
                    .compute_shader = shader.handle()
                }, rep);
        }
    };

} // namespace

int run_radiance_check(std::string_view asset_root, bool enable_validation) {
    try {
        ave0::Context ctx;
        ave0::RenderProfile profile;
        ave0::Error err;
        ave0::Reporter rep(err);

        std::atomic<ave0::u32> val_errors { 0 };
        require_gpu(profile.build_headless(&ctx, enable_validation, rep),
            "Failed to build headless Vulkan RenderProfile");

        if (enable_validation && profile.debug_messenger().valid()) {
            // Re-bind callback to count validation errors
            profile.debug_messenger().destroy();
            (void)profile.debug_messenger().create(profile.instance(), ave0::DebugMessengerCreateInfo {
                .callback = [&](VkDebugUtilsMessageSeverityFlagBitsEXT sev, VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT& d) {
                    if ((sev & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0) {
                        val_errors.fetch_add(1, std::memory_order_relaxed);
                    }
                    if (d.pMessage) std::cerr << "[Validation] " << d.pMessage << "\n";
                }
            }, rep);
        }

        const auto& dev = profile.device();
        const auto shader_path = [&](std::string_view name) {
            return std::format("{}/fog/shaders/{}", asset_root, name);
        };

        // 1. Create the 3 production compute pipelines
        ComputePass radiance_pass;
        require_gpu(radiance_pass.create(dev, shader_path("radiance-check.spv"), ave0::DescriptorSetLayoutInfo {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(3, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(4, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(9, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(10, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(11, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(13, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(14, VK_SHADER_STAGE_COMPUTE_BIT)
        }, {}, rep), "Cannot create radiance-check compute pipeline");

        ComputePass control_pass;
        const VkPushConstantRange ctrl_pc { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(ave0::uvec4) };
        require_gpu(control_pass.create(dev, shader_path("control-density.spv"), ave0::DescriptorSetLayoutInfo {
            ave0::DescriptorBinding::ssbo(11, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(12, VK_SHADER_STAGE_COMPUTE_BIT)
        }, std::array { ctrl_pc }, rep), "Cannot create control-density compute pipeline");

        ComputePass integrate_pass;
        require_gpu(integrate_pass.create(dev, shader_path("froxel-integrate.spv"), ave0::DescriptorSetLayoutInfo {
            ave0::DescriptorBinding::ubo(0, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(3, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(8, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(4, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(9, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(10, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::ssbo(11, VK_SHADER_STAGE_COMPUTE_BIT),
            ave0::DescriptorBinding::combined_image_sampler(14, VK_SHADER_STAGE_COMPUTE_BIT)
        }, {}, rep), "Cannot create froxel-integrate compute pipeline");

        // 2. Allocate VMA buffers (host-accessible for sweep & readback)
        constexpr ave0::usize control_cells = ave0::usize(fog_control_grid_size) * fog_control_grid_size * fog_control_grid_size;
        auto control_density = ave0::Buffer::create_storage(dev, control_cells * sizeof(ave0::f32), ave0::MemoryUsage::GpuToCpu, rep);
        auto control_fields  = ave0::Buffer::create_storage(dev, sizeof(GpuFogControlField), ave0::MemoryUsage::CpuToGpu, rep);
        auto camera_ubo      = ave0::Buffer::create_uniform(dev, sizeof(CameraFogUbo), rep);
        auto output_buf      = ave0::Buffer::create_storage(dev, 1088 * sizeof(ave0::vec4), ave0::MemoryUsage::GpuToCpu, rep);
        auto integrated_buf  = ave0::Buffer::create_storage(dev, 66 * sizeof(ave0::vec4), ave0::MemoryUsage::GpuToCpu, rep);
        auto filtered_buf    = ave0::Buffer::create_storage(dev, 64 * sizeof(ave0::vec4), ave0::MemoryUsage::CpuToGpu, rep);
        auto media_buf       = ave0::Buffer::create_storage(dev, sizeof(LocalFogUpload), ave0::MemoryUsage::CpuToGpu, rep);
        require_gpu(control_density.valid() && control_fields.valid() && camera_ubo.valid()
                 && output_buf.valid() && integrated_buf.valid() && filtered_buf.valid() && media_buf.valid(),
            "Failed to allocate radiance-check VMA buffers");

        // 3. Dummy 2D, 2DArray(6), and 3D images + sampler
        ave0::Image shadow, point_shadow, atlas;
        require_gpu(shadow.create(dev, ave0::ImageCreateInfo {
            .width = 1, .height = 1, .format = VK_FORMAT_R8_UNORM, .usage = VK_IMAGE_USAGE_SAMPLED_BIT
        }, rep), "Cannot create dummy shadow image");
        require_gpu(point_shadow.create(dev, ave0::ImageCreateInfo {
            .width = 1, .height = 1, .array_layers = 6, .format = VK_FORMAT_R8_UNORM, .usage = VK_IMAGE_USAGE_SAMPLED_BIT
        }, rep), "Cannot create dummy point_shadow array image");
        require_gpu(atlas.create(dev, ave0::ImageCreateInfo {
            .width = 1, .height = 1, .depth = 1, .image_type = VK_IMAGE_TYPE_3D,
            .format = VK_FORMAT_R8_UNORM, .usage = VK_IMAGE_USAGE_SAMPLED_BIT
        }, rep), "Cannot create dummy 3D atlas image");

        ave0::Sampler sampler;
        require_gpu(sampler.create(dev, {}, rep), "Cannot create sampler");

        // Transition all 3 dummy images into SHADER_READ_ONLY_OPTIMAL
        require_gpu(profile.upload_context().submit_immediate([&](VkCommandBuffer cmd) {
            ave0::UploadContext::cmd_transition_image_layout(cmd, shadow.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1);
            ave0::UploadContext::cmd_transition_image_layout(cmd, point_shadow.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 6);
            ave0::UploadContext::cmd_transition_image_layout(cmd, atlas.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1);
        }, rep), "Failed to transition dummy images");

        // 4. Allocate & write descriptor sets using ave0::DescriptorPool::allocate_and_write
        const auto& dpool = profile.descriptor_pool();
        const VkDescriptorSet rad_set = dpool.allocate_and_write(radiance_pass.set_layout.handle(), {
            ave0::DescriptorWrite::ubo(0, camera_ubo),
            ave0::DescriptorWrite::ssbo(3, integrated_buf),
            ave0::DescriptorWrite::image(4, sampler, shadow),
            ave0::DescriptorWrite::ssbo(9, media_buf),
            ave0::DescriptorWrite::image(10, sampler, atlas),
            ave0::DescriptorWrite::ssbo(11, control_density),
            ave0::DescriptorWrite::ssbo(13, output_buf),
            ave0::DescriptorWrite::image(14, sampler, point_shadow)
        }, rep);
        const VkDescriptorSet int_set = dpool.allocate_and_write(integrate_pass.set_layout.handle(), {
            ave0::DescriptorWrite::ubo(0, camera_ubo),
            ave0::DescriptorWrite::ssbo(3, integrated_buf),
            ave0::DescriptorWrite::ssbo(8, filtered_buf),
            ave0::DescriptorWrite::image(4, sampler, shadow),
            ave0::DescriptorWrite::ssbo(9, media_buf),
            ave0::DescriptorWrite::image(10, sampler, atlas),
            ave0::DescriptorWrite::ssbo(11, control_density),
            ave0::DescriptorWrite::image(14, sampler, point_shadow)
        }, rep);
        const VkDescriptorSet ctrl_set = dpool.allocate_and_write(control_pass.set_layout.handle(), {
            ave0::DescriptorWrite::ssbo(11, control_density),
            ave0::DescriptorWrite::ssbo(12, control_fields)
        }, rep);
        require_gpu(rad_set != VK_NULL_HANDLE && int_set != VK_NULL_HANDLE && ctrl_set != VK_NULL_HANDLE,
            "Failed to allocate descriptor sets");

        // 5. Exercise production control-density.spv
        const auto generate_control = [&](const GpuFogControlField& field) {
            require_gpu(control_fields.write(&field, sizeof(field), 0, rep), "control_fields write failed");
            require_gpu(profile.upload_context().submit_immediate([&](VkCommandBuffer cmd) {
                ave0::GraphicsContext gc(dev, cmd);
                gc.bind_compute_pipeline(control_pass.pipeline);
                gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, control_pass.layout, 0, std::array { ctrl_set });
                const ave0::uvec4 slot(0u);
                gc.push_constants(control_pass.layout, VK_SHADER_STAGE_COMPUTE_BIT, slot);
                const ave0::u32 g = (fog_control_grid_size + 3) / 4;
                gc.dispatch(g, g, g);
                ave0::UploadContext::cmd_memory_barrier(cmd,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_ACCESS_HOST_READ_BIT | VK_ACCESS_SHADER_READ_BIT);
            }, rep), "control-density dispatch failed");

            require_gpu(control_density.invalidate(0, VK_WHOLE_SIZE, rep), "control_density invalidate failed");
            const auto* vals = static_cast<const ave0::f32*>(control_density.mapped_data());
            require_gpu(vals != nullptr, "control_density not mapped");
            std::vector<ave0::f32> out(vals, vals + control_cells);
            for (const ave0::f32 v : out) {
                require_gpu(std::isfinite(v) && v >= 0.0f && v <= 1.0f, "Control density out of [0,1]");
            }
            return out;
        };

        GpuFogControlField field {};
        const auto empty = generate_control(field);
        require_gpu(std::ranges::all_of(empty, [](ave0::f32 v) { return v == 0.0f; }), "Empty control field non-zero");

        field.info = ave0::uvec4(1, 17, 1, 0);
        field.points[0].position_radius  = ave0::vec4(0.5f, 0.5f, 0.5f, 0.35f);
        field.points[0].density_softness = ave0::vec4(2.0f, 0.5f, 0.0f, 0.0f);
        const auto plain = generate_control(field);
        const ave0::f32 core_density = 1.0f - std::exp(-2.0f);
        for (ave0::u32 z = 0; z < fog_control_grid_size; ++z)
            for (ave0::u32 y = 0; y < fog_control_grid_size; ++y)
                for (ave0::u32 x = 0; x < fog_control_grid_size; ++x) {
                    const ave0::vec3 p = ave0::vec3(x, y, z) / static_cast<ave0::f32>(fog_control_grid_size - 1);
                    const ave0::f32 r = glm::length(p - ave0::vec3(0.5f));
                    const ave0::f32 v = plain[(ave0::usize(z) * fog_control_grid_size + y) * fog_control_grid_size + x];
                    if (r <= 0.175f) require_gpu(std::abs(v - core_density) < 0.000002f, "Core density mismatch");
                    if (r >= 0.35f)  require_gpu(v == 0.0f, "Control density escaped radius");
                }

        field.noise        = ave0::vec4(3.5f, 0.8f, 0.0f, 0.0f);
        field.noise_offset = ave0::vec4(0.13f, 0.27f, 0.41f, 0.0f);
        const auto single_oct = generate_control(field);
        field.info.z = 4;
        const auto noisy = generate_control(field);
        require_gpu(noisy != plain && noisy != single_oct, "Multilayer noise had no effect");
        require_gpu(noisy == generate_control(field), "Control noise not repeatable");
        require_gpu(empty == generate_control(GpuFogControlField {}), "Empty regeneration retained stale data");

        // 6. Full 76,800-case volumetric radiance + froxel integration parameter sweep
        ave0::usize checked = 0;
        for (ave0::f32 g : { -0.85f, -0.45f, 0.0f, 0.45f, 0.85f })
        for (ave0::f32 density : { 0.0f, 1e-12f, 0.035f, 0.475f, 3.0f })
        for (ave0::f32 exposure : { -3.0f, 0.0f, 3.0f })
        for (bool cutoff : { false, true })
        for (bool locals : { false, true })
        for (bool slant : { false, true })
        for (bool encoded : { false, true }) {
            CameraFogUbo ubo {};
            ubo.volume_params.x   = g;
            ubo.fog_extra.w       = density;
            ubo.fog_params        = ave0::vec4(8.0f, 300.0f, 0.0f, 0.0f);
            ubo.view              = ave0::mat4(1.0f);
            ubo.proj              = ave0::mat4(1.0f);
            ubo.inverse_view_proj = glm::scale(ave0::mat4(1.0f), ave0::vec3(1, 1, -1));
            ubo.inverse_view_proj[3].x = slant ? 1.0f : 0.0f;
            ubo.froxel_grid       = ave0::vec4(1, 1, 64, 1);
            ubo.fog_anim.w        = cutoff ? 1.0f : 0.0f;
            ubo.local_fog_info.x  = locals ? 1.0f : 0.0f;
            ubo.fog_color         = ave0::vec4(0.7f, 0.8f, 0.9f, 1.0f);
            ubo.light_direction.w = 0.24f;
            ubo.volume_params.y   = 0.9f;
            ubo.display_params    = ave0::vec4(exposure, 1.0f, encoded ? 1.0f : 0.0f, 0.0f);

            LocalFogUpload local {};
            if (locals) {
                local.counts.x = 1;
                auto& slab = local.entries[0];
                slab.world_to_local = glm::inverse(
                    glm::translate(ave0::mat4(1.0f), ave0::vec3(0, 0, -72)) *
                    glm::scale(ave0::mat4(1.0f), ave0::vec3(10, 10, 4))
                );
                slab.params     = ave0::vec4(0.2f, 0, 0, 0);
                slab.scattering = ave0::vec4(0.7f, 0.8f, 0.9f, 0.9f);
                slab.bounds     = ave0::vec4(0, 0, -72, glm::length(ave0::vec3(10, 10, 4)) * 0.5f);
            }
            require_gpu(media_buf.write(&local, sizeof(local), 0, rep), "media write failed");
            std::array<ave0::vec4, 64> coeffs;
            coeffs.fill(ave0::vec4(ave0::vec3(ubo.fog_color) * (density * 0.9f * 0.24f), density));
            require_gpu(filtered_buf.write(coeffs.data(), sizeof(coeffs), 0, rep), "filtered write failed");
            require_gpu(camera_ubo.write(&ubo, sizeof(ubo), 0, rep), "camera write failed");

            require_gpu(profile.upload_context().submit_immediate([&](VkCommandBuffer cmd) {
                ave0::GraphicsContext gc(dev, cmd);
                gc.bind_compute_pipeline(integrate_pass.pipeline);
                gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, integrate_pass.layout, 0, std::array { int_set });
                gc.dispatch(1, 1, 1);

                ave0::UploadContext::cmd_memory_barrier(cmd,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

                gc.bind_compute_pipeline(radiance_pass.pipeline);
                gc.bind_descriptor_sets(VK_PIPELINE_BIND_POINT_COMPUTE, radiance_pass.layout, 0, std::array { rad_set });
                gc.dispatch(1, 1, 1);

                ave0::UploadContext::cmd_memory_barrier(cmd,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
            }, rep), "radiance dispatch failed");

            require_gpu(output_buf.invalidate(0, VK_WHOLE_SIZE, rep), "output invalidate failed");
            const auto* values = static_cast<const ave0::vec4*>(output_buf.mapped_data());
            for (ave0::u32 i = 0; i < 64; ++i) {
                const auto composite   = values[i];
                const auto source_data = values[64 + i];
                const auto source      = values[128 + i];
                const auto fog         = values[192 + i];
                const auto path        = values[320 + i];
                const auto surface     = values[448 + i];
                const auto sky         = values[512 + i];

                constexpr ave0::f32 distances[] = { 1, 8, 16, 55, 80, 120, 240, 400 };
                const ave0::f32 view_dist = distances[i / 8];
                const ave0::f32 tau = density * std::max(view_dist - (cutoff ? 8.0f : 0.0f), 0.0f)
                    + (locals ? 0.2f * std::clamp(view_dist - 70.0f, 0.0f, 4.0f) : 0.0f);
                const ave0::f32 expected_t = std::exp(-tau);

                if (!locals) {
                    const bool in_frustum = view_dist * (slant ? 0.70710678f : 1.0f) <= ubo.fog_params.y;
                    if (in_frustum) {
                        require_gpu(std::abs(surface.a - expected_t) < std::max(1e-7f, expected_t * 0.0003f),
                            "Froxel surface transmittance mismatch");
                    }
                    require_gpu(density == 0.0f ? std::abs(sky.a - 1.0f) < 1e-6f : sky.a < 1e-6f,
                        "Sky optical convergence mismatch");
                }
                require_gpu(std::abs(path.a - expected_t) < std::max(1e-7f, expected_t * 0.0003f),
                    "Path transmittance mismatch");

                const ave0::f64 mu = -1.0 + 2.0 * static_cast<ave0::f64>(i % 8) / 7.0;
                const ave0::f64 phase = (1.0 - ave0::f64(g) * g)
                    / (4.0 * 3.141592653589793 * std::pow(1.0 + ave0::f64(g) * g - 2.0 * g * mu, 1.5));
                require_gpu(std::abs(source_data.z - phase) <= std::max(1e-6, phase * 0.0001),
                    "HG phase normalization mismatch");

                for (int c = 0; c < 3; ++c) {
                    require_gpu(std::isfinite(composite[c]) && composite[c] >= 0.0f && composite[c] <= 1.00001f,
                        "Composite out of display range");
                    require_gpu(source[c] > 0.95f && fog[c] >= 0.0f && fog[c] <= source[c] + 0.0001f,
                        "Emitter/fog monotonicity violated");
                }
                ++checked;
            }
        }

        require_gpu(val_errors.load(std::memory_order_relaxed) == 0, "Vulkan validation reported errors");
        std::cout << "[fog0] Radiance GPU PASS: " << checked
                  << " volumetric radiance cases + control-density 3D compute verified on "
                  << profile.physical_device().info().device_name()
                  << " (validation=" << (enable_validation ? "on, 0 errors" : "off") << ")\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[fog0] Radiance GPU FAIL: " << e.what() << "\n";
        return 1;
    }
}

} // namespace fog0

#include <ave0/profile.h>

#include <algorithm>
#include <format>
#include <set>
#include <string>
#include <vector>

namespace ave0 {

namespace internal {

    struct ProfileBuildState {
        RenderProfile* profile { nullptr };
        const ProfileSpec* spec { nullptr };
        WindowExtent desired_extent { 1280, 720 };
        std::vector<std::string> resolved_extensions {};
        std::vector<std::string> resolved_layers {};
        bool validation_available { false };
        VkFormat depth_format { VK_FORMAT_UNDEFINED };
    };

    [[nodiscard]] BuildPipeline<ProfileBuildState> make_vulkan_build_pipeline() {
        BuildPipeline<ProfileBuildState> pipe;

        // 1. Instance Extensions
        pipe.add_stage(StageId::InstanceExtensions,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const auto available = Instance::enumerate_extensions(nullptr, rep);
                const auto has_avail = [&](std::string_view name) {
                    return std::ranges::any_of(available, [&](const ExtensionProperties& e) { return e.name == name; });
                };

                std::set<std::string> req;
                if (!s.spec->is_headless() && s.spec->window) {
                    for (const auto& e : s.spec->window->required_instance_extensions()) {
                        req.insert(e);
                    }
                }
                for (const auto& e : s.spec->instance.extra_extensions) {
                    req.insert(e);
                }
                if (s.spec->instance.enable_validation && has_avail(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
                    req.insert(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                }
                if (s.spec->instance.api_version.to_vk() < VK_API_VERSION_1_1 &&
                    s.spec->device.rendering_mode != DynamicRenderingMode::ForceLegacy &&
                    has_avail(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME)) {
                    req.insert(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
                }

                s.resolved_extensions.clear();
                for (const auto& e : req) {
                    if (!has_avail(e)) {
                        st.fail(std::format("missing required instance extension '{}'", e));
                        rep.report(ErrorAve::VkCreateInstance, "Missing required instance extension '{}'", e);
                        return false;
                    }
                    s.resolved_extensions.push_back(e);
                }
                st["count"] = static_cast<i64>(s.resolved_extensions.size());
                st["summary"] = std::format("{} extensions enabled", s.resolved_extensions.size());
                return true;
            });

        // 2. Instance Layers
        pipe.add_stage(StageId::InstanceLayers,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const auto available = Instance::enumerate_layers(rep);
                const auto has_avail = [&](std::string_view name) {
                    return std::ranges::any_of(available, [&](const LayerProperties& l) { return l.name == name; });
                };

                s.resolved_layers.clear();
                s.validation_available = false;

                if (s.spec->instance.enable_validation) {
                    if (has_avail(ave0_validation_layer_name)) {
                        s.resolved_layers.emplace_back(ave0_validation_layer_name);
                        s.validation_available = true;
                    } else {
                        st.partial("VK_LAYER_KHRONOS_validation not installed; continuing without validation");
                    }
                }
                for (const auto& l : s.spec->instance.extra_layers) {
                    if (has_avail(l)) {
                        s.resolved_layers.push_back(l);
                    } else {
                        st.fail(std::format("missing required layer '{}'", l));
                        rep.report(ErrorAve::VkCreateInstance, "Missing required instance layer '{}'", l);
                        return false;
                    }
                }
                st["count"] = static_cast<i64>(s.resolved_layers.size());
                if (st.status == StageStatus::NotRun) {
                    st["summary"] = std::format("{} layers enabled", s.resolved_layers.size());
                }
                return true;
            });

        // 3. Create Instance
        pipe.add_stage(StageId::CreateInstance,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                InstanceCreateInfo ci {
                    .ctx            = s.spec->ctx,
                    .app_name       = s.spec->instance.app_name,
                    .app_version    = s.spec->instance.app_version,
                    .engine_name    = s.spec->instance.engine_name,
                    .engine_version = s.spec->instance.engine_version,
                    .api_version    = s.spec->instance.api_version,
                    .extensions     = s.resolved_extensions,
                    .layers         = s.resolved_layers
                };
                if (!s.profile->instance().create(ci, rep)) {
                    st.fail("vkCreateInstance failed");
                    return false;
                }
                st["api_version"] = std::format("{}", s.profile->instance().api_version());
                st["summary"] = std::format("Vulkan {}", s.profile->instance().api_version());
                return true;
            });

        // 4. Debug Messenger
        pipe.add_stage(StageId::DebugMessenger,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                if (!s.profile->debug_messenger().create(s.profile->instance(), {}, rep)) {
                    st.partial("debug messenger unavailable");
                    return true;
                }
                st["summary"] = "active";
                return true;
            },
            [](const ProfileBuildState& s) {
                return !s.spec->instance.enable_validation || !s.validation_available;
            },
            "validation disabled or unavailable");

        // 5. Create Surface
        pipe.add_stage(StageId::CreateSurface,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                if (!s.profile->surface().create(s.profile->instance(), *s.spec->window, rep)) {
                    st.fail("surface creation failed");
                    return false;
                }
                st["backend"] = to_string(s.spec->window->backend());
                st["summary"] = std::string(to_string(s.spec->window->backend()));
                return true;
            },
            [](const ProfileBuildState& s) { return s.spec->is_headless(); },
            "headless mode");

        // 6. Select Physical Device
        pipe.add_stage(StageId::SelectPhysicalDevice,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const Surface* surf = s.spec->is_headless() ? nullptr : &s.profile->surface();
                auto candidates = PhysicalDevice::enumerate(s.profile->instance(), surf, rep);
                // 过滤缺少必需 extra_extensions 或评分不合格的设备
                std::erase_if(candidates, [&](const PhysicalDevice& pd) {
                    if (pd.info().score == 0) return true;
                    for (const auto& req_ext : s.spec->device.extra_extensions) {
                        if (!pd.info().has_extension(req_ext)) return true;
                    }
                    return false;
                });
                if (candidates.empty()) {
                    st.fail("no suitable physical device found");
                    rep.report(ErrorAve::VkSelectPhysicalDevice, "No suitable Vulkan physical device found");
                    return false;
                }

                usize chosen_idx = 0;
                if (s.spec->device.select_device) {
                    const auto sel = s.spec->device.select_device(candidates);
                    if (!sel || *sel >= candidates.size()) {
                        st.fail("custom select_device returned invalid index");
                        rep.report(ErrorAve::VkSelectPhysicalDevice, "Custom select_device callback rejected all GPUs");
                        return false;
                    }
                    chosen_idx = *sel;
                }

                auto best = std::move(candidates[chosen_idx]);
                s.depth_format = best.find_depth_format().value_or(VK_FORMAT_D32_SFLOAT);
                st["device_name"] = best.info().device_name();
                st["api_version"] = std::format("{}", best.info().api_version());
                st["score"]       = static_cast<i64>(best.info().score);
                st["dynamic_rendering"] = best.info().supports_dynamic_rendering;
                st["summary"]     = std::format("{} (score={})", best.info().device_name(), best.info().score);

                const_cast<PhysicalDevice&>(s.profile->physical_device()) = std::move(best);
                return true;
            });

        // 7. Create Device (+ VMA + UploadContext)
        pipe.add_stage(StageId::CreateDevice,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                DeviceCreateInfo dci {
                    .extensions       = s.spec->device.extra_extensions,
                    .enabled_features = s.spec->device.enabled_features,
                    .rendering_mode   = s.spec->device.rendering_mode,
                    .enable_vma       = s.spec->device.enable_vma
                };
                if (!s.spec->is_headless()) {
                    const bool has_sc = std::ranges::any_of(dci.extensions, [](const std::string& e) {
                        return e == VK_KHR_SWAPCHAIN_EXTENSION_NAME;
                    });
                    if (!has_sc) dci.extensions.emplace_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
                }

                if (!s.profile->device().create(s.profile->instance(), s.profile->physical_device(), dci, rep)) {
                    st.fail("vkCreateDevice failed");
                    return false;
                }
                if (!s.profile->upload_context().create(s.profile->device(), rep)) {
                    st.fail("UploadContext creation failed");
                    return false;
                }
                st["dynamic_rendering"] = s.profile->device().using_dynamic_rendering();
                st["vma"]               = (s.profile->device().vma_allocator() != nullptr);
                st["summary"]           = s.profile->device().using_dynamic_rendering()
                    ? "Dynamic Rendering + VMA"
                    : "Legacy RenderPass + VMA";
                return true;
            });

        // 8. Create Swapchain
        pipe.add_stage(StageId::CreateSwapchain,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const VkExtent2D ext = (s.desired_extent.width > 0 && s.desired_extent.height > 0)
                    ? s.desired_extent.to_vk()
                    : s.spec->window->framebuffer_size().to_vk();

                SwapchainCreateInfo sci {
                    .desired_extent = ext,
                    .policy         = s.spec->swapchain.policy,
                    .image_usage    = s.spec->swapchain.image_usage,
                    .old_swapchain  = VK_NULL_HANDLE
                };
                if (!s.profile->swapchain().create(s.profile->device(), s.profile->surface(), sci, rep)) {
                    st.fail("swapchain creation failed");
                    return false;
                }
                const auto actual = s.profile->swapchain().extent();
                st["width"]       = static_cast<i64>(actual.width);
                st["height"]      = static_cast<i64>(actual.height);
                st["image_count"] = static_cast<i64>(s.profile->swapchain().image_count());
                st["summary"]     = std::format("{}x{} ({} images)", actual.width, actual.height, s.profile->swapchain().image_count());
                return true;
            },
            [](const ProfileBuildState& s) { return s.spec->is_headless(); },
            "headless mode");

        // 9. Create Depth Image / Offscreen RenderTarget
        pipe.add_stage(StageId::CreateImages,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                std::string summary;
                if (!s.spec->is_headless() && s.spec->swapchain.enable_depth) {
                    const auto ext = s.profile->swapchain().extent();
                    s.profile->depth_image() = Image::create_depth(
                        s.profile->device(), ext.width, ext.height, s.depth_format, SampleCount::S1, rep
                    );
                    if (!s.profile->depth_image().valid()) {
                        st.fail("depth image creation failed");
                        return false;
                    }
                    summary = std::format("depth {}x{}", ext.width, ext.height);
                }
                if (s.spec->target.enabled) {
                    const auto& os = s.spec->target;
                    if (!s.profile->offscreen_target().create(s.profile->device(), RenderTargetCreateInfo {
                        .width              = os.width,
                        .height             = os.height,
                        .color_format       = os.color_format,
                        .depth_format       = os.depth_format,
                        .enable_depth       = os.enable_depth,
                        .color_usage        = os.color_usage,
                        .samples            = SampleCount::S1,
                        .final_color_layout = os.final_color_layout
                    }, rep)) {
                        st.fail("offscreen render target creation failed");
                        return false;
                    }
                    if (!summary.empty()) summary += ", ";
                    summary += std::format("offscreen {}x{}", os.width, os.height);
                }
                st["summary"] = summary;
                return true;
            },
            [](const ProfileBuildState& s) {
                const bool need_swap_depth = !s.spec->is_headless() && s.spec->swapchain.enable_depth;
                return !need_swap_depth && !s.spec->target.enabled;
            },
            "headless without offscreen or depth disabled");

        // 10. Create Sync Objects
        pipe.add_stage(StageId::CreateSyncObjects,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const u32 sw_images = s.profile->swapchain().valid() ? s.profile->swapchain().image_count() : 0u;
                if (!s.profile->sync().create(s.profile->device(), s.spec->pool.frames_in_flight, sw_images, rep)) {
                    st.fail("sync objects creation failed");
                    return false;
                }
                st["frames_in_flight"] = static_cast<i64>(s.spec->pool.frames_in_flight);
                st["summary"]          = std::format("{} frames in flight", s.spec->pool.frames_in_flight);
                return true;
            });

        // 11. Create Render Pass (Legacy fallback only)
        pipe.add_stage(StageId::CreateRenderPass,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                RenderPassCreateInfo rpci {
                    .color_format = s.profile->swapchain().format(),
                    .depth_format = s.spec->swapchain.enable_depth ? s.depth_format : VK_FORMAT_UNDEFINED
                };
                if (!s.profile->render_pass().create(s.profile->device(), rpci, rep)) {
                    st.fail("render pass creation failed");
                    return false;
                }
                st["summary"] = "legacy render pass created";
                return true;
            },
            [](const ProfileBuildState& s) {
                return s.spec->is_headless() || s.profile->device().using_dynamic_rendering();
            },
            "headless or using dynamic rendering");

        // 12. Create Framebuffers (Legacy fallback only)
        pipe.add_stage(StageId::CreateFramebuffers,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                auto& fbs = const_cast<std::vector<Framebuffer>&>(s.profile->framebuffers());
                fbs.clear();
                fbs.reserve(s.profile->swapchain().views().size());
                const auto ext = s.profile->swapchain().extent();

                for (const auto& color_view : s.profile->swapchain().views()) {
                    std::vector<VkImageView> atts { color_view.handle() };
                    if (s.spec->swapchain.enable_depth && s.profile->depth_image().valid()) {
                        atts.push_back(s.profile->depth_image().view());
                    }
                    Framebuffer fb;
                    if (!fb.create(s.profile->device(), s.profile->render_pass().handle(), atts, ext, 1, rep)) {
                        fbs.clear();
                        st.fail("framebuffer creation failed");
                        return false;
                    }
                    fbs.push_back(std::move(fb));
                }
                st["count"]   = static_cast<i64>(fbs.size());
                st["summary"] = std::format("{} framebuffers", fbs.size());
                return true;
            },
            [](const ProfileBuildState& s) {
                return s.spec->is_headless() || s.profile->device().using_dynamic_rendering();
            },
            "headless or using dynamic rendering");

        // 13. Create Command Pool
        pipe.add_stage(StageId::CreateCommandPool,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                CommandPoolCreateInfo cpci {
                    .queue_family_index = s.profile->device().queue_families().graphics.value_or(0)
                };
                if (!s.profile->command_pool().create(s.profile->device(), cpci, rep)) {
                    st.fail("command pool creation failed");
                    return false;
                }
                st["queue_family"] = static_cast<i64>(cpci.queue_family_index);
                st["summary"]      = std::format("family {}", cpci.queue_family_index);
                return true;
            });

        // 14. Allocate Command Buffers
        pipe.add_stage(StageId::AllocateCommandBuffers,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                auto cmds = s.profile->command_pool().allocate(
                    s.spec->pool.frames_in_flight,
                    VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                    rep
                );
                if (cmds.empty()) {
                    st.fail("command buffer allocation failed");
                    return false;
                }
                const_cast<std::vector<VkCommandBuffer>&>(s.profile->command_buffers()) = std::move(cmds);
                st["count"]   = static_cast<i64>(s.spec->pool.frames_in_flight);
                st["summary"] = std::format("{} primary buffers", s.spec->pool.frames_in_flight);
                return true;
            });

        // 15. Create Descriptor Pool
        pipe.add_stage(StageId::CreateDescriptorPool,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                if (!s.profile->descriptor_pool().create(s.profile->device(), s.spec->pool.descriptor_pool, rep)) {
                    st.fail("descriptor pool creation failed");
                    return false;
                }
                st["max_sets"] = static_cast<i64>(s.spec->pool.descriptor_pool.max_sets);
                st["summary"]  = std::format("max_sets={}", s.spec->pool.descriptor_pool.max_sets);
                return true;
            });

        return pipe;
    }

} // namespace internal

bool RenderProfile::build(const ProfileSpec& spec, Reporter rep) {
    destroy();
    m_spec = spec;

    internal::ProfileBuildState state {
        .profile        = this,
        .spec           = &m_spec,
        .desired_extent = (m_spec.window != nullptr) ? m_spec.window->framebuffer_size() : WindowExtent { 0, 0 }
    };

    const auto pipeline = internal::make_vulkan_build_pipeline();
    const bool ok = pipeline.run(state, m_report, rep);
    if (!ok) {
        destroy();
        return false;
    }
    return true;
}

bool RenderProfile::build_headless(Context* ctx, bool enable_validation, Reporter rep) {
    ProfileSpec spec {};
    spec.ctx = ctx;
    spec.window = nullptr;
    spec.instance.enable_validation = enable_validation;
    return build(spec, rep);
}

bool RenderProfile::recreate_swapchain(WindowExtent new_extent, Reporter rep) {
    if (!valid() || headless()) {
        rep.report(ErrorAve::VkCreateSwapchain, "RenderProfile::recreate_swapchain: invalid or headless profile");
        return false;
    }
    if (new_extent.empty()) {
        return false;
    }

    m_device.wait_idle();

    // 事务化重建：先使用旧 Swapchain 创建新链，成功后再销毁旧链及依赖资源，失败时旧状态完好无损
    Swapchain new_sc;
    SwapchainCreateInfo sci {
        .desired_extent = new_extent.to_vk(),
        .policy         = m_spec.swapchain.policy,
        .image_usage    = m_spec.swapchain.image_usage,
        .old_swapchain  = m_swapchain.handle()
    };
    if (!new_sc.create(m_device, m_surface, sci, rep)) {
        return false;
    }

    m_framebuffers.clear();
    m_depth_image.destroy();
    m_swapchain = std::move(new_sc);

    internal::ProfileBuildState state {
        .profile        = this,
        .spec           = &m_spec,
        .desired_extent = new_extent,
        .depth_format   = m_physical.find_depth_format().value_or(VK_FORMAT_D32_SFLOAT)
    };

    const auto pipeline = internal::make_vulkan_build_pipeline();
    if (!pipeline.run_range(StageId::CreateImages, StageId::CreateImages, state, m_report, rep)) {
        return false;
    }
    if (!m_sync.resize_swapchain_images(m_swapchain.image_count(), rep)) {
        return false;
    }
    if (!m_device.using_dynamic_rendering()) {
        if (!pipeline.run_range(StageId::CreateRenderPass, StageId::CreateFramebuffers, state, m_report, rep)) {
            return false;
        }
    }
    return true;
}

void RenderProfile::destroy() noexcept {
    if (m_device.valid()) {
        m_device.wait_idle();
    }
    m_upload_context.destroy();
    m_descriptor_pool.destroy();
    m_command_buffers.clear();
    m_command_pool.destroy();
    m_framebuffers.clear();
    m_render_pass.destroy();
    m_sync.destroy();
    m_offscreen_target.destroy();
    m_depth_image.destroy();
    m_swapchain.destroy();
    m_device.destroy();
    m_surface.destroy();
    m_debug.destroy();
    m_instance.destroy();
}

} // namespace ave0

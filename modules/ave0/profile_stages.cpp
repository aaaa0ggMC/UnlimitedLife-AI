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

        // 8. Create Command Pool（设备常驻段：不依赖 Swapchain）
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

        // 9. Allocate Command Buffers（按 frames_in_flight 分配，不依赖 Swapchain 图像数）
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

        // 10. Create Descriptor Pool（设备常驻段：重建 Swapchain 时保留业务已分配的 DescriptorSet）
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

        // 11. Create Offscreen RenderTarget（独立离屏目标，不随窗口 Swapchain 尺寸变化重建）
        pipe.add_stage(StageId::CreateOffscreenTarget,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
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
                st["summary"] = std::format("offscreen {}x{}", os.width, os.height);
                return true;
            },
            [](const ProfileBuildState& s) { return !s.spec->target.enabled; },
            "offscreen target disabled");

        // ==================== 尾部 Swapchain 依赖段（recreate_swapchain 从此处 run_from 整段执行） ====================

        // 12. Create Swapchain（支持事务化 old_swapchain 替换，失败时保留旧链与依赖资源）
        pipe.add_stage(StageId::CreateSwapchain,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const VkExtent2D ext = (s.desired_extent.width > 0 && s.desired_extent.height > 0)
                    ? s.desired_extent.to_vk()
                    : s.spec->window->framebuffer_size().to_vk();
                if (ext.width == 0 || ext.height == 0) {
                    st.fail("swapchain extent is zero");
                    return false;
                }

                const VkSwapchainKHR old_sc = s.profile->swapchain().valid()
                    ? s.profile->swapchain().handle()
                    : VK_NULL_HANDLE;

                Swapchain new_sc;
                SwapchainCreateInfo sci {
                    .desired_extent = ext,
                    .policy         = s.spec->swapchain.policy,
                    .image_usage    = s.spec->swapchain.image_usage,
                    .old_swapchain  = old_sc
                };
                if (!new_sc.create(s.profile->device(), s.profile->surface(), sci, rep)) {
                    st.fail("swapchain creation failed");
                    return false;
                }

                // 新链创建成功后，先释放旧依赖图像与帧缓冲，再提交新链（事务化切换）
                const_cast<std::vector<Framebuffer>&>(s.profile->framebuffers()).clear();
                s.profile->depth_image().destroy();
                s.profile->swapchain() = std::move(new_sc);

                const auto actual = s.profile->swapchain().extent();
                st["width"]       = static_cast<i64>(actual.width);
                st["height"]      = static_cast<i64>(actual.height);
                st["image_count"] = static_cast<i64>(s.profile->swapchain().image_count());
                st["summary"]     = std::format("{}x{} ({} images)", actual.width, actual.height, s.profile->swapchain().image_count());
                return true;
            },
            [](const ProfileBuildState& s) { return s.spec->is_headless(); },
            "headless mode");

        // 13. Create Swapchain Depth Image
        pipe.add_stage(StageId::CreateImages,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const auto ext = s.profile->swapchain().extent();
                s.profile->depth_image() = Image::create_depth(
                    s.profile->device(), ext.width, ext.height, s.depth_format, SampleCount::S1, rep
                );
                if (!s.profile->depth_image().valid()) {
                    st.fail("depth image creation failed");
                    return false;
                }
                st["summary"] = std::format("depth {}x{}", ext.width, ext.height);
                return true;
            },
            [](const ProfileBuildState& s) {
                return s.spec->is_headless() || !s.spec->swapchain.enable_depth;
            },
            "headless or swapchain depth disabled");

        // 14. Create Sync Objects（随 Swapchain 图像数同步重建，确保 images_in_flight 一致）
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

        // 15. Create Render Pass (Legacy fallback only)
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

        // 16. Create Framebuffers (Legacy fallback only)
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

    internal::ProfileBuildState state {
        .profile        = this,
        .spec           = &m_spec,
        .desired_extent = new_extent,
        .depth_format   = m_physical.find_depth_format().value_or(VK_FORMAT_D32_SFLOAT)
    };

    // 复用同一条声明式流水线的 Swapchain 尾部依赖链：
    // CreateSwapchain -> CreateImages -> CreateSyncObjects -> CreateRenderPass -> CreateFramebuffers
    const auto pipeline = internal::make_vulkan_build_pipeline();
    return pipeline.run_from(StageId::CreateSwapchain, state, m_report, rep);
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

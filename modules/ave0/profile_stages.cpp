#include <ave0/profile.h>

#include <algorithm>
#include <format>
#include <ranges>
#include <string>
#include <vector>

namespace ave0 {

namespace internal {

    /// 供完整事务化 Swapchain 重建暂存候选资源，全部成功后才原子提交至 RenderProfile
    struct SwapchainCandidateBundle {
        Swapchain swapchain {};
        std::vector<Image> depth_images {};
        SyncObjects sync {};
        RenderPass render_pass {};
        std::vector<Framebuffer> framebuffers {};
        bool active { false };
        bool old_retired { false };
        bool zero_extent_suspended { false };
    };

    struct ProfileBuildState {
        RenderProfile* profile { nullptr };
        const ProfileSpec* spec { nullptr };
        std::vector<std::string> enabled_extensions {};
        std::vector<std::string> enabled_layers {};
        bool validation_available { false };
        bool debug_utils_available { false };
        WindowExtent desired_extent { 0, 0 };
        VkFormat depth_format { VK_FORMAT_UNDEFINED };
        SwapchainCandidateBundle* candidate { nullptr }; ///< 非空表示事务化重建模式，所有尾部写入暂存至候选包
    };

    inline void push_unique(std::vector<std::string>& dst, std::string_view item) {
        if (item.empty()) return;
        if (std::ranges::find(dst, item) == dst.end()) {
            dst.emplace_back(item);
        }
    }

    /// 校验物理设备是否满足用户请求的所有 VkPhysicalDeviceFeatures（按 VkBool32 数组逐项比较）
    [[nodiscard]] inline bool features_supported(
        const VkPhysicalDeviceFeatures& avail,
        const VkPhysicalDeviceFeatures& req
    ) noexcept {
        constexpr usize count = sizeof(VkPhysicalDeviceFeatures) / sizeof(VkBool32);
        const auto* a = reinterpret_cast<const VkBool32*>(&avail);
        const auto* r = reinterpret_cast<const VkBool32*>(&req);
        for (usize i = 0; i < count; ++i) {
            if (r[i] == VK_TRUE && a[i] != VK_TRUE) {
                return false;
            }
        }
        return true;
    }

    inline std::string join_names(const std::vector<std::string>& items) {
        std::string out;
        for (usize i = 0; i < items.size(); ++i) {
            if (i > 0) out += ", ";
            out += items[i];
        }
        return out;
    }

    inline BuildPipeline<ProfileBuildState> make_vulkan_build_pipeline() {
        BuildPipeline<ProfileBuildState> pipe;

        // 1. Instance Extensions（必需 + 可选协商 + 全量缺失诊断）
        pipe.add_stage(StageId::InstanceExtensions,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                std::vector<std::string> required;
                if (!s.spec->is_headless() && s.spec->window != nullptr && s.spec->external.surface == nullptr) {
                    for (const auto& e : s.spec->window->required_instance_extensions()) {
                        push_unique(required, e);
                    }
                }
                for (const auto& e : s.spec->instance.extra_extensions) {
                    push_unique(required, e);
                }

                std::vector<std::string> optional;
                for (const auto& e : s.spec->instance.optional_extensions) {
                    push_unique(optional, e);
                }
                if (s.spec->instance.enable_validation || s.spec->instance.enable_debug_messenger) {
                    push_unique(optional, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                }

                const auto avail = Instance::enumerate_extensions(nullptr, rep);
                auto has_ext = [&](std::string_view name) {
                    return std::ranges::any_of(avail, [&](const ExtensionProperties& ep) {
                        return ep.name == name;
                    });
                };

                std::vector<std::string> missing_req;
                std::vector<std::string> satisfied;
                for (const auto& e : required) {
                    if (has_ext(e)) {
                        push_unique(s.enabled_extensions, e);
                        satisfied.push_back(e);
                    } else {
                        missing_req.push_back(e);
                    }
                }

                std::vector<std::string> missing_opt;
                for (const auto& e : optional) {
                    if (has_ext(e)) {
                        push_unique(s.enabled_extensions, e);
                        satisfied.push_back(e);
                        if (e == VK_EXT_DEBUG_UTILS_EXTENSION_NAME) {
                            s.debug_utils_available = true;
                        }
                    } else {
                        missing_opt.push_back(e);
                    }
                }

                st["requested_required"] = join_names(required);
                st["requested_optional"] = join_names(optional);
                st["satisfied"]          = join_names(satisfied);
                st["missing_required"]   = join_names(missing_req);
                st["missing_optional"]   = join_names(missing_opt);
                st["count"]              = static_cast<i64>(s.enabled_extensions.size());

                if (!missing_req.empty()) {
                    const std::string msg = std::format("missing required instance extension(s): {}", join_names(missing_req));
                    st.mark_failed(msg);
                    rep.report(ErrorAve::VkCreateInstance, "{}", msg);
                    return false;
                }

                st["summary"] = missing_opt.empty()
                    ? std::format("{} extensions enabled", s.enabled_extensions.size())
                    : std::format("{} enabled ({} optional missing)", s.enabled_extensions.size(), missing_opt.size());
                if (!missing_opt.empty()) {
                    st.mark_partial(st["summary"].value().as_string_view());
                }
                return true;
            },
            [](const ProfileBuildState& s) { return s.spec->external.instance != nullptr; },
            "using external instance");

        // 2. Instance Layers（必需 + 可选协商 + 全量缺失诊断）
        pipe.add_stage(StageId::InstanceLayers,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const auto avail = Instance::enumerate_layers(rep);
                auto has_layer = [&](std::string_view name) {
                    return std::ranges::any_of(avail, [&](const LayerProperties& lp) {
                        return lp.name == name;
                    });
                };

                std::vector<std::string> required = s.spec->instance.extra_layers;
                std::vector<std::string> optional = s.spec->instance.optional_layers;

                std::vector<std::string> missing_req;
                std::vector<std::string> satisfied;
                for (const auto& l : required) {
                    if (has_layer(l)) {
                        push_unique(s.enabled_layers, l);
                        satisfied.push_back(l);
                    } else {
                        missing_req.push_back(l);
                    }
                }

                std::vector<std::string> missing_opt;
                for (const auto& l : optional) {
                    if (has_layer(l)) {
                        push_unique(s.enabled_layers, l);
                        satisfied.push_back(l);
                    } else {
                        missing_opt.push_back(l);
                    }
                }

                if (s.spec->instance.enable_validation) {
                    if (has_layer("VK_LAYER_KHRONOS_validation")) {
                        push_unique(s.enabled_layers, "VK_LAYER_KHRONOS_validation");
                        satisfied.push_back("VK_LAYER_KHRONOS_validation");
                        s.validation_available = true;
                    } else {
                        missing_opt.emplace_back("VK_LAYER_KHRONOS_validation");
                    }
                }

                st["requested_required"] = join_names(required);
                st["requested_optional"] = join_names(optional);
                st["satisfied"]          = join_names(satisfied);
                st["missing_required"]   = join_names(missing_req);
                st["missing_optional"]   = join_names(missing_opt);
                st["count"]              = static_cast<i64>(s.enabled_layers.size());

                if (!missing_req.empty()) {
                    const std::string msg = std::format("missing required instance layer(s): {}", join_names(missing_req));
                    st.mark_failed(msg);
                    rep.report(ErrorAve::VkCreateInstance, "{}", msg);
                    return false;
                }

                st["summary"] = std::format("{} layers enabled", s.enabled_layers.size());
                if (s.spec->instance.enable_validation && !s.validation_available) {
                    st.mark_partial("VK_LAYER_KHRONOS_validation unavailable; continuing without validation");
                }
                return true;
            },
            [](const ProfileBuildState& s) { return s.spec->external.instance != nullptr; },
            "using external instance");

        // 3. Create Instance
        pipe.add_stage(StageId::CreateInstance,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                InstanceCreateInfo ici {
                    .ctx            = s.spec->ctx,
                    .app_name       = s.spec->instance.app_name,
                    .app_version    = s.spec->instance.app_version,
                    .engine_name    = s.spec->instance.engine_name,
                    .engine_version = s.spec->instance.engine_version,
                    .api_version    = s.spec->instance.api_version,
                    .extensions     = s.enabled_extensions,
                    .layers         = s.enabled_layers
                };
                if (!s.profile->instance().create(ici, rep)) {
                    st.mark_failed("vkCreateInstance failed");
                    return false;
                }
                const std::string ver_str = std::format("{}.{}.{}",
                    ici.api_version.major, ici.api_version.minor, ici.api_version.patch);
                st["api_version"] = ver_str;
                st["summary"]     = std::format("Vulkan {}", ver_str);
                return true;
            },
            [](const ProfileBuildState& s) { return s.spec->external.instance != nullptr; },
            "using external instance");

        // 4. Debug Messenger（支持独立开启与自定义 DebugMessengerCreateInfo）
        pipe.add_stage(StageId::DebugMessenger,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                if (!s.profile->debug_messenger().create(s.profile->instance(), s.spec->instance.debug_messenger, rep)) {
                    st.mark_partial("debug messenger unavailable");
                    return true;
                }
                st["summary"] = "VK_EXT_debug_utils active";
                return true;
            },
            [](const ProfileBuildState& s) {
                if (s.spec->external.instance != nullptr && !s.spec->instance.enable_debug_messenger) {
                    return true;
                }
                const bool want = s.spec->instance.enable_debug_messenger ||
                                  (s.spec->instance.enable_validation && s.validation_available);
                if (!want) return true;
                if (s.spec->external.instance == nullptr && !s.debug_utils_available) return true;
                return false;
            },
            "debug messenger disabled or VK_EXT_debug_utils unavailable");

        // 5. Create Surface
        pipe.add_stage(StageId::CreateSurface,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                if (!s.profile->surface().create(s.profile->instance(), *s.spec->window, rep)) {
                    st.mark_failed("surface creation failed");
                    return false;
                }
                st["summary"] = std::format("window ({})", to_string(s.spec->window->backend()));
                return true;
            },
            [](const ProfileBuildState& s) {
                return s.spec->is_headless() || s.spec->external.surface != nullptr;
            },
            "headless mode or using external surface");

        // 6. Select Physical Device（显式按分数降序排序 + 能力/特性/动态渲染/深度格式校验 + 过滤诊断）
        pipe.add_stage(StageId::SelectPhysicalDevice,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const Surface* surf_ptr = s.spec->is_headless() ? nullptr : &s.profile->surface();
                auto all_candidates = PhysicalDevice::enumerate(s.profile->instance(), surf_ptr, rep);
                st["enumerated_count"] = static_cast<i64>(all_candidates.size());

                std::vector<PhysicalDevice> candidates;
                std::vector<std::string> rejected_reasons;
                candidates.reserve(all_candidates.size());

                for (auto& pd : all_candidates) {
                    const auto& info = pd.info();
                    if (!s.spec->is_headless() && (!info.indices.has_graphics() || !info.indices.has_present() || !info.supports_swapchain)) {
                        rejected_reasons.push_back(std::format("{}: missing graphics/present/swapchain", info.device_name()));
                        continue;
                    }
                    if (s.spec->device.require_graphics && !info.indices.has_graphics()) {
                        rejected_reasons.push_back(std::format("{}: missing graphics queue", info.device_name()));
                        continue;
                    }
                    if (s.spec->device.require_compute && !info.indices.compute.has_value()) {
                        rejected_reasons.push_back(std::format("{}: missing compute queue", info.device_name()));
                        continue;
                    }
                    if (s.spec->device.rendering_mode == DynamicRenderingMode::ForceDynamic && !info.supports_dynamic_rendering) {
                        rejected_reasons.push_back(std::format("{}: missing dynamic rendering", info.device_name()));
                        continue;
                    }
                    if (!features_supported(info.features, s.spec->device.enabled_features)) {
                        rejected_reasons.push_back(std::format("{}: missing required VkPhysicalDeviceFeatures", info.device_name()));
                        continue;
                    }
                    std::vector<std::string> missing_dev_exts;
                    for (const auto& req_ext : s.spec->device.extra_extensions) {
                        if (!info.has_extension(req_ext)) {
                            missing_dev_exts.push_back(req_ext);
                        }
                    }
                    if (!missing_dev_exts.empty()) {
                        rejected_reasons.push_back(std::format("{}: missing ext(s) [{}]", info.device_name(), join_names(missing_dev_exts)));
                        continue;
                    }
                    if (!s.spec->is_headless() && s.spec->swapchain.enable_depth && !pd.find_depth_format().has_value()) {
                        rejected_reasons.push_back(std::format("{}: no supported depth format", info.device_name()));
                        continue;
                    }
                    candidates.push_back(std::move(pd));
                }

                // 显式按分数降序排序，确立稳定契约（不隐式假设 enumerate() 顺序）
                std::ranges::stable_sort(candidates, [](const PhysicalDevice& a, const PhysicalDevice& b) {
                    return a.info().score > b.info().score;
                });

                st["eligible_count"] = static_cast<i64>(candidates.size());
                if (!rejected_reasons.empty()) {
                    st["rejected"] = join_names(rejected_reasons);
                }

                if (candidates.empty()) {
                    const std::string msg = rejected_reasons.empty()
                        ? "no Vulkan physical devices found"
                        : std::format("no suitable physical device found ({})", join_names(rejected_reasons));
                    st.mark_failed(msg);
                    rep.report(ErrorAve::VkSelectPhysicalDevice, "{}", msg);
                    return false;
                }

                usize chosen_idx = 0;
                if (s.spec->device.select_device) {
                    const auto picked = s.spec->device.select_device(candidates);
                    if (!picked || *picked >= candidates.size()) {
                        st.mark_failed("custom device selector returned invalid index");
                        rep.report(ErrorAve::VkSelectPhysicalDevice, "custom device selector returned invalid index");
                        return false;
                    }
                    chosen_idx = *picked;
                }

                const_cast<PhysicalDevice&>(s.profile->physical_device()) = std::move(candidates[chosen_idx]);
                const auto& chosen = s.profile->physical_device();
                const auto& props = chosen.info().properties;
                if (const auto df = chosen.find_depth_format()) {
                    s.depth_format = *df;
                } else {
                    s.depth_format = VK_FORMAT_UNDEFINED;
                }

                st["selected_index"]    = static_cast<i64>(chosen_idx);
                st["device_name"]       = chosen.info().device_name();
                st["vendor_id"]         = static_cast<i64>(props.vendorID);
                st["device_id"]         = static_cast<i64>(props.deviceID);
                st["discrete"]          = (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
                const auto pd_ver = chosen.info().api_version();
                st["api_version"]       = std::format("{}.{}.{}", pd_ver.major, pd_ver.minor, pd_ver.patch);
                st["score"]             = static_cast<i64>(chosen.info().score);
                st["dynamic_rendering"] = chosen.info().supports_dynamic_rendering;
                st["summary"]           = std::format("{} (score={})", chosen.info().device_name(), chosen.info().score);
                return true;
            },
            [](const ProfileBuildState& s) {
                return s.spec->external.physical_device != nullptr || s.spec->external.device != nullptr;
            },
            "using external physical device or device");

        // 7. Create Device（支持可选扩展协商 + configure_device 钩子）
        pipe.add_stage(StageId::CreateDevice,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const auto& pd = s.profile->physical_device();
                DeviceCreateInfo dci {
                    .extensions       = s.spec->device.extra_extensions,
                    .enabled_features = s.spec->device.enabled_features,
                    .rendering_mode   = s.spec->device.rendering_mode,
                    .enable_vma       = s.spec->device.enable_vma
                };

                std::vector<std::string> opt_enabled;
                std::vector<std::string> opt_missing;
                for (const auto& opt_ext : s.spec->device.optional_extensions) {
                    if (pd.info().has_extension(opt_ext)) {
                        push_unique(dci.extensions, opt_ext);
                        opt_enabled.push_back(opt_ext);
                    } else {
                        opt_missing.push_back(opt_ext);
                    }
                }

                if (!s.spec->is_headless()) {
                    push_unique(dci.extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
                }

                if (s.spec->device.configure_device) {
                    s.spec->device.configure_device(pd, dci);
                }

                if (!s.profile->device().create(s.profile->instance(), pd, dci, rep)) {
                    st.mark_failed("vkCreateDevice failed");
                    return false;
                }
                if (!s.profile->upload_context().create(s.profile->device(), rep)) {
                    st.mark_failed("UploadContext creation failed");
                    return false;
                }
                st["dynamic_rendering"]        = s.profile->device().using_dynamic_rendering();
                st["vma"]                      = (s.profile->device().vma_allocator() != nullptr);
                st["optional_ext_enabled"]     = join_names(opt_enabled);
                st["optional_ext_missing"]     = join_names(opt_missing);
                st["summary"]                  = s.profile->device().using_dynamic_rendering()
                    ? "Dynamic Rendering + VMA"
                    : "Legacy RenderPass + VMA";
                return true;
            },
            [](const ProfileBuildState& s) {
                if (s.spec->external.device == nullptr) return false;
                // 借用外部 Device 时仍需创建属于本 Profile 的 UploadContext
                return false;
            });

        // 8. Create Command Pool（设备常驻段：支持 Graphics 队列或 Compute-only 队列）
        pipe.add_stage(StageId::CreateCommandPool,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const auto& qf = s.profile->device().queue_families();
                std::optional<u32> chosen_family;
                if (s.spec->device.require_graphics || !s.spec->is_headless()) {
                    chosen_family = qf.graphics;
                }
                if (!chosen_family.has_value() && s.spec->device.require_compute) {
                    chosen_family = qf.compute;
                }
                if (!chosen_family.has_value()) {
                    chosen_family = qf.graphics.has_value() ? qf.graphics : qf.compute;
                }
                if (!chosen_family.has_value()) {
                    st.mark_failed("no suitable graphics or compute queue family available");
                    rep.report(ErrorAve::VkCreateCommandPool, "CreateCommandPool: no graphics or compute queue family");
                    return false;
                }

                CommandPoolCreateInfo cpci { .queue_family_index = *chosen_family };
                if (!s.profile->command_pool().create(s.profile->device(), cpci, rep)) {
                    st.mark_failed("command pool creation failed");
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
                    st.mark_failed("command buffer allocation failed");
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
                    st.mark_failed("descriptor pool creation failed");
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
                    st.mark_failed("offscreen render target creation failed");
                    return false;
                }
                st["summary"] = std::format("offscreen {}x{}", os.width, os.height);
                return true;
            },
            [](const ProfileBuildState& s) { return !s.spec->target.enabled; },
            "offscreen target disabled");

        // ==================== 尾部 Swapchain 依赖段（完整事务：先写候选包，全部成功才原子提交） ====================

        // 12. Create Swapchain（支持零尺寸挂起、查询驱动 configure_swapchain 钩子与精确 old_retired 追踪）
        pipe.add_stage(StageId::CreateSwapchain,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const WindowExtent win_ext = (s.spec->window != nullptr)
                    ? s.spec->window->framebuffer_size()
                    : WindowExtent { 0, 0 };
                const VkExtent2D ext = (s.desired_extent.width > 0 && s.desired_extent.height > 0)
                    ? s.desired_extent.to_vk()
                    : win_ext.to_vk();

                if (ext.width == 0 || ext.height == 0) {
                    if (s.candidate != nullptr) {
                        s.candidate->zero_extent_suspended = true;
                    }
                    st.mark_skipped("window extent is 0x0 (suspended)");
                    return true;
                }

                // 仅当旧链处于 Ready 时才作为 old_swapchain 传入；已 Retired 的句柄禁止再次传入
                const VkSwapchainKHR old_sc =
                    (s.profile->swapchain().valid() && s.profile->swapchain_state() == SwapchainState::Ready)
                        ? s.profile->swapchain().handle()
                        : VK_NULL_HANDLE;

                SwapchainCreateInfo sci {
                    .desired_extent       = ext,
                    .policy               = s.spec->swapchain.policy,
                    .image_usage          = s.spec->swapchain.image_usage,
                    .optional_image_usage = s.spec->swapchain.optional_image_usage,
                    .old_swapchain        = old_sc,
                    .out_old_retired      = s.candidate ? &s.candidate->old_retired : nullptr
                };

                if (s.spec->swapchain.configure_swapchain) {
                    const auto support = s.profile->physical_device().query_swapchain_support(s.profile->surface().handle());
                    s.spec->swapchain.configure_swapchain(support, sci);
                }

                Swapchain& dst_sc = s.candidate ? s.candidate->swapchain : s.profile->swapchain();
                if (!dst_sc.create(s.profile->device(), s.profile->surface(), sci, rep)) {
                    st.mark_failed("swapchain creation failed");
                    return false;
                }

                const auto actual = dst_sc.extent();
                st["width"]        = static_cast<i64>(actual.width);
                st["height"]       = static_cast<i64>(actual.height);
                st["image_count"]  = static_cast<i64>(dst_sc.image_count());
                st["format"]       = static_cast<i64>(dst_sc.format());
                st["color_space"]  = static_cast<i64>(dst_sc.color_space());
                st["present_mode"] = static_cast<i64>(dst_sc.present_mode());
                st["summary"]      = std::format("{}x{} ({} images, fmt={}, pm={})",
                    actual.width, actual.height, dst_sc.image_count(),
                    static_cast<i32>(dst_sc.format()), static_cast<i32>(dst_sc.present_mode()));
                return true;
            },
            [](const ProfileBuildState& s) { return s.spec->is_headless(); },
            "headless mode");

        // 13. Create Swapchain Depth Images（按 swapchain.image_count() 独立分配，消除多帧在飞写入竞争）
        pipe.add_stage(StageId::CreateImages,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const Swapchain& sc = s.candidate ? s.candidate->swapchain : s.profile->swapchain();
                if (!sc.valid()) {
                    st.mark_skipped("swapchain suspended");
                    return true;
                }
                if (s.depth_format == VK_FORMAT_UNDEFINED) {
                    st.mark_failed("depth enabled but physical device reports no supported depth format");
                    rep.report(ErrorAve::VkCreateImage, "CreateImages: no supported depth format on physical device");
                    return false;
                }

                const auto ext = sc.extent();
                const u32 count = sc.image_count();
                std::vector<Image>& dst_depths = s.candidate ? s.candidate->depth_images : s.profile->depth_images();
                dst_depths.clear();
                dst_depths.reserve(count);

                for (u32 i = 0; i < count; ++i) {
                    Image img = Image::create_depth(
                        s.profile->device(), ext.width, ext.height, s.depth_format, SampleCount::S1, rep
                    );
                    if (!img.valid()) {
                        dst_depths.clear();
                        st.mark_failed("depth image creation failed");
                        return false;
                    }
                    dst_depths.push_back(std::move(img));
                }
                st["count"]   = static_cast<i64>(count);
                st["format"]  = static_cast<i64>(s.depth_format);
                st["summary"] = std::format("{}x depth {}x{}", count, ext.width, ext.height);
                return true;
            },
            [](const ProfileBuildState& s) {
                if (s.spec->is_headless() || !s.spec->swapchain.enable_depth) return true;
                if (s.candidate && s.candidate->zero_extent_suspended) return true;
                return false;
            },
            "headless, suspended, or swapchain depth disabled");

        // 14. Create Sync Objects（随 Swapchain 图像数同步重建，确保 images_in_flight 与 render_finished 一致）
        pipe.add_stage(StageId::CreateSyncObjects,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const Swapchain& sc = s.candidate ? s.candidate->swapchain : s.profile->swapchain();
                const u32 sw_images = sc.valid() ? sc.image_count() : 0u;
                SyncObjects& dst_sync = s.candidate ? s.candidate->sync : s.profile->sync();
                if (!dst_sync.create(s.profile->device(), s.spec->pool.frames_in_flight, sw_images, rep)) {
                    st.mark_failed("sync objects creation failed");
                    return false;
                }
                st["frames_in_flight"] = static_cast<i64>(s.spec->pool.frames_in_flight);
                st["image_semaphores"] = static_cast<i64>(sw_images);
                st["summary"]          = std::format("{} frames in flight, {} img sems", s.spec->pool.frames_in_flight, sw_images);
                return true;
            },
            [](const ProfileBuildState& s) {
                return s.candidate && s.candidate->zero_extent_suspended;
            },
            "swapchain suspended");

        // 15. Create Render Pass (Legacy fallback only)
        pipe.add_stage(StageId::CreateRenderPass,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const Swapchain& sc = s.candidate ? s.candidate->swapchain : s.profile->swapchain();
                if (!sc.valid()) {
                    st.mark_skipped("swapchain suspended");
                    return true;
                }
                RenderPassCreateInfo rpci {
                    .color_format = sc.format(),
                    .depth_format = s.spec->swapchain.enable_depth ? s.depth_format : VK_FORMAT_UNDEFINED
                };
                RenderPass& dst_rp = s.candidate ? s.candidate->render_pass : s.profile->render_pass();
                if (!dst_rp.create(s.profile->device(), rpci, rep)) {
                    st.mark_failed("render pass creation failed");
                    return false;
                }
                st["summary"] = "legacy render pass created";
                return true;
            },
            [](const ProfileBuildState& s) {
                if (s.spec->is_headless() || s.profile->device().using_dynamic_rendering()) return true;
                if (s.candidate && s.candidate->zero_extent_suspended) return true;
                return false;
            },
            "headless, suspended, or using dynamic rendering");

        // 16. Create Framebuffers (Legacy fallback only，每个 Swapchain Image 绑定独立 DepthImageView)
        pipe.add_stage(StageId::CreateFramebuffers,
            [](ProfileBuildState& s, RenderBuildStage& st, Reporter rep) -> bool {
                const Swapchain& sc = s.candidate ? s.candidate->swapchain : s.profile->swapchain();
                if (!sc.valid()) {
                    st.mark_skipped("swapchain suspended");
                    return true;
                }
                const auto& depths = s.candidate ? s.candidate->depth_images : s.profile->depth_images();
                const RenderPass& rp = s.candidate ? s.candidate->render_pass : s.profile->render_pass();
                auto& fbs = s.candidate
                    ? s.candidate->framebuffers
                    : const_cast<std::vector<Framebuffer>&>(s.profile->framebuffers());

                fbs.clear();
                fbs.reserve(sc.views().size());
                const auto ext = sc.extent();

                for (usize i = 0; i < sc.views().size(); ++i) {
                    std::vector<VkImageView> atts { sc.views()[i].handle() };
                    if (s.spec->swapchain.enable_depth && i < depths.size() && depths[i].valid()) {
                        atts.push_back(depths[i].view());
                    }
                    Framebuffer fb;
                    if (!fb.create(s.profile->device(), rp.handle(), atts, ext, 1, rep)) {
                        fbs.clear();
                        st.mark_failed("framebuffer creation failed");
                        return false;
                    }
                    fbs.push_back(std::move(fb));
                }
                st["count"]   = static_cast<i64>(fbs.size());
                st["summary"] = std::format("{} framebuffers", fbs.size());
                return true;
            },
            [](const ProfileBuildState& s) {
                if (s.spec->is_headless() || s.profile->device().using_dynamic_rendering()) return true;
                if (s.candidate && s.candidate->zero_extent_suspended) return true;
                return false;
            },
            "headless, suspended, or using dynamic rendering");

        return pipe;
    }

} // namespace internal

bool RenderProfile::build(const ProfileSpec& spec_in, Reporter rep) {
    if (m_session && m_session->active_recorders > 0) {
        rep.report(ErrorAve::ProfileStageFailed,
            "RenderProfile::build: cannot rebuild while {} active recorder(s) exist",
            m_session->active_recorders);
        return false;
    }
    if (spec_in.pool.frames_in_flight == 0) {
        rep.report(ErrorAve::InvalidArgument, "RenderProfile::build: pool.frames_in_flight must be >= 1");
        return false;
    }

    // 先拷贝配置再销毁旧状态，兼容 `profile.build(profile.spec())` 自别名调用
    ProfileSpec spec_copy = spec_in;
    destroy();
    m_spec = std::move(spec_copy);

    m_ext_instance = m_spec.external.instance;
    m_ext_physical = m_spec.external.physical_device;
    m_ext_device   = m_spec.external.device;
    m_ext_surface  = m_spec.external.surface;

    // 若借用了外部 Device，优先从中同步 PhysicalDevice 与 Instance
    if (m_ext_device != nullptr) {
        if (m_ext_physical == nullptr) {
            m_ext_physical = &m_ext_device->physical_device();
        }
        if (m_ext_instance == nullptr && m_ext_device->instance() != nullptr) {
            m_ext_instance = m_ext_device->instance();
        }
    }

    internal::SwapchainCandidateBundle build_bundle {};
    internal::ProfileBuildState state {
        .profile        = this,
        .spec           = &m_spec,
        .desired_extent = (m_spec.window != nullptr) ? m_spec.window->framebuffer_size() : WindowExtent { 0, 0 },
        .candidate      = nullptr
    };
    if (m_ext_physical != nullptr && m_ext_physical->valid()) {
        state.depth_format = m_ext_physical->find_depth_format().value_or(VK_FORMAT_UNDEFINED);
    }

    // 借用外部 Device 时，CreateDevice 阶段只建 UploadContext
    auto pipeline = internal::make_vulkan_build_pipeline();
    if (m_ext_device != nullptr) {
        pipeline.add_stage(StageId::CreateDevice,
            [](internal::ProfileBuildState& s, RenderBuildStage& st, Reporter r) -> bool {
                if (!s.profile->upload_context().create(s.profile->device(), r)) {
                    st.mark_failed("UploadContext creation failed for external device");
                    return false;
                }
                st["summary"] = "external device (UploadContext created)";
                return true;
            });
    }

    // 使用候选包追踪首次构建时的 0x0 窗口挂起（保留已创建的 Device 和常驻资源）
    state.candidate = &build_bundle;

    bool ok = false;
    try {
        ok = pipeline.run(state, m_report, rep);
    } catch (...) {
        destroy();
        throw;
    }

    if (!ok) {
        destroy();
        return false;
    }

    if (m_spec.is_headless()) {
        m_sync = std::move(build_bundle.sync);
        m_swapchain_state = SwapchainState::Empty;
    } else if (build_bundle.zero_extent_suspended) {
        m_swapchain_state = SwapchainState::Suspended;
    } else {
        m_swapchain    = std::move(build_bundle.swapchain);
        m_depth_images = std::move(build_bundle.depth_images);
        m_sync         = std::move(build_bundle.sync);
        m_render_pass  = std::move(build_bundle.render_pass);
        m_framebuffers = std::move(build_bundle.framebuffers);
        m_swapchain_state = SwapchainState::Ready;
        if (m_session) {
            m_session->current_frame = 0;
            m_session->swapchain_generation = 1;
            m_session->swapchain_dirty = false;
            m_session->sync_needs_recovery = false;
            m_session->last_acquire_result = VK_SUCCESS;
            m_session->last_error = VK_SUCCESS;
        }
        m_last_change = SwapchainChange {
            .extent_changed = true,
            .image_count_changed = true,
            .rendering_signature_changed = true,
            .generation = swapchain_generation()
        };
    }

    return true;
}

bool RenderProfile::build_headless(Context* ctx, bool enable_validation, Reporter rep) {
    return build(ProfileSpec::headless_compute(ctx, enable_validation), rep);
}

RecreateResult RenderProfile::recreate_swapchain_detailed(WindowExtent new_extent, Reporter rep) {
    if (!valid() || headless()) {
        rep.report(ErrorAve::VkCreateSwapchain, "RenderProfile::recreate_swapchain: invalid or headless profile");
        return RecreateResult::Failed;
    }
    if (m_swapchain_state == SwapchainState::DeviceLost) {
        rep.report(ErrorAve::VkCreateSwapchain, "RenderProfile::recreate_swapchain: device is lost");
        return RecreateResult::DeviceLost;
    }
    if (m_swapchain_state == SwapchainState::SurfaceLost) {
        rep.report(ErrorAve::VkCreateSwapchain, "RenderProfile::recreate_swapchain: surface is lost");
        return RecreateResult::SurfaceLost;
    }
    if (m_session && m_session->active_recorders > 0) {
        rep.report(ErrorAve::VkCreateSwapchain,
            "RenderProfile::recreate_swapchain: cannot recreate while {} active recorder(s) exist",
            m_session->active_recorders);
        return RecreateResult::BusyActiveFrame;
    }
    if (new_extent.empty()) {
        m_swapchain_state = SwapchainState::Suspended;
        return RecreateResult::DeferredZeroExtent;
    }

    const VkResult idle_res = device().wait_idle();
    if (idle_res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateSwapchain,
            "RenderProfile::recreate_swapchain: vkDeviceWaitIdle failed (VkResult={})",
            static_cast<i32>(idle_res));
        if (idle_res == VK_ERROR_DEVICE_LOST) {
            mark_device_lost();
            return RecreateResult::DeviceLost;
        }
        return RecreateResult::Failed;
    }

    const VkExtent2D old_extent = m_swapchain.extent();
    const u32 old_image_count = m_swapchain.image_count();
    const RenderingSignature old_sig = compute_rendering_signature();

    internal::SwapchainCandidateBundle candidate {};
    candidate.active = true;

    internal::ProfileBuildState state {
        .profile        = this,
        .spec           = &m_spec,
        .desired_extent = new_extent,
        .depth_format   = physical_device().find_depth_format().value_or(VK_FORMAT_UNDEFINED),
        .candidate      = &candidate
    };

    // 完整事务化尾部重建：先在 candidate 中构建全部下游阶段，全部成功后再原子提交
    const auto pipeline = internal::make_vulkan_build_pipeline();
    const bool ok = pipeline.run_from(StageId::CreateSwapchain, state, m_report, rep);

    if (candidate.zero_extent_suspended) {
        m_swapchain_state = SwapchainState::Suspended;
        return RecreateResult::DeferredZeroExtent;
    }

    if (!ok) {
        if (candidate.old_retired) {
            // Vulkan 规范：oldSwapchain 传入 vkCreateSwapchainKHR 后即已退休，不可继续 acquire
            m_framebuffers.clear();
            m_depth_images.clear();
            m_swapchain.destroy();
            m_swapchain_state = SwapchainState::Retired;
            if (m_session) {
                m_session->swapchain_dirty = true;
                m_session->sync_needs_recovery = true;
            }
        }
        return RecreateResult::Failed;
    }

    // 全部尾部阶段成功：先销毁旧 Framebuffer/Depth/RenderPass/Sync，再原子提交新候选包
    m_framebuffers.clear();
    m_depth_images.clear();
    m_render_pass.destroy();
    m_sync.destroy();
    m_swapchain    = std::move(candidate.swapchain);
    m_depth_images = std::move(candidate.depth_images);
    m_sync         = std::move(candidate.sync);
    m_render_pass  = std::move(candidate.render_pass);
    m_framebuffers = std::move(candidate.framebuffers);
    m_swapchain_state = SwapchainState::Ready;

    const RenderingSignature new_sig = compute_rendering_signature();
    if (m_session) {
        ++m_session->swapchain_generation;
        m_session->current_frame = 0;
        m_session->swapchain_dirty = false;
        m_session->sync_needs_recovery = false;
        m_session->last_acquire_result = VK_SUCCESS;
        m_session->last_error = VK_SUCCESS;
    }
    m_last_change = SwapchainChange {
        .extent_changed              = (m_swapchain.extent().width != old_extent.width || m_swapchain.extent().height != old_extent.height),
        .image_count_changed         = (m_swapchain.image_count() != old_image_count),
        .rendering_signature_changed = (new_sig != old_sig),
        .generation                  = swapchain_generation()
    };
    return RecreateResult::Recreated;
}

bool RenderProfile::recreate_swapchain(WindowExtent new_extent, Reporter rep) {
    return recreate_swapchain_detailed(new_extent, rep) == RecreateResult::Recreated;
}

void RenderProfile::destroy() noexcept {
    if (device().valid()) {
        (void)device().wait_idle();
        if (m_spec.before_device_destroy) {
            try {
                m_spec.before_device_destroy();
            } catch (...) {
            }
        }
    }

    m_upload_context.destroy();
    m_descriptor_pool.destroy();
    m_command_buffers.clear();
    m_command_pool.destroy();
    m_framebuffers.clear();
    m_render_pass.destroy();
    m_sync.destroy();
    m_offscreen_target.destroy();
    m_depth_images.clear();
    m_swapchain.destroy();

    if (m_ext_device == nullptr) {
        m_device.destroy();
    }
    if (m_ext_surface == nullptr) {
        m_surface.destroy();
    }
    m_debug.destroy();
    if (m_ext_instance == nullptr) {
        m_instance.destroy();
    }

    // 清空过期物理设备与借用指针，防止销毁 Instance 后仍返回旧句柄
    m_physical = PhysicalDevice {};
    m_ext_instance = nullptr;
    m_ext_physical = nullptr;
    m_ext_device   = nullptr;
    m_ext_surface  = nullptr;

    m_swapchain_state = SwapchainState::Empty;
    m_last_change = SwapchainChange {};
    if (m_session) {
        m_session->current_frame = 0;
        m_session->swapchain_dirty = false;
        m_session->sync_needs_recovery = false;
    }
}

} // namespace ave0

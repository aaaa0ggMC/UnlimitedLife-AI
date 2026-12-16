#pragma once

/// @file imgui.h
/// @brief ave0 可选 Header-Only ImGui 适配层（半自动绑定至 RenderProfile / WindowBase）
///
/// 设计约定：
/// - 仅在需要 ImGui 的目标中按需 `#include <ave0/extra/imgui.h>`（不放入 `<ave0/ave0.h>`），
///   目标需在 xmake 中 `add_packages("imgui")`；核心 `ave0.so` 保持零 ImGui 依赖，
///   同时天然规避跨 `.so` 边界出现双份 `GImGui` 全局上下文的问题。
/// - 默认采用半自动模式（`install_callbacks = true`）：零侵入 `WindowBase` / `GlfwWindow`，
///   并提供 `fix_cursor_lock`、`fix_input_capture`、`fix_swapchain_image_count`、
///   `fix_srgb_texture_format` 等辅助函数，由业务层按需组合。
/// - 详见 `docs/ave0/imgui.md`。

#include <ave0/error.h>
#include <ave0/profile.h>
#include <ave0/window/input.h>
#include <ave0/window/window_base.h>

#include <imgui.h>
#if defined(__ANDROID__)
#include <android/native_window.h>
#include <imgui_impl_android.h>
#else
#include <GLFW/glfw3.h>
#include <imgui_impl_glfw.h>
#endif
#include <imgui_impl_vulkan.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>

namespace ave0::imgui {

    /// ImGui 适配层初始化配置
    struct Config {
        /// 可选 TTF 字体路径（为空时使用 ImGui 内置默认字体）
        std::string font_path {};
        /// 基准字号（像素），实际字号会乘以 ui_scale
        float font_size_px { 16.0f };
        /// 加载自定义字体时是否附带常用简体中文字符集
        bool chinese_glyphs { true };
        /// UI 整体缩放（同时缩放字体与 ImGuiStyle 内边距/控件尺寸）
        float ui_scale { 1.0f };
        /// 启用键盘导航
        bool enable_keyboard_nav { true };
        /// 启用 Docking（注意：Multi-Viewport 默认关闭，避免 ImGui 绕过 ave0 自建窗口/Swapchain）
        bool enable_docking { false };
        /// 默认禁用 imgui.ini 落盘，防止在工作目录生成杂项文件
        bool disable_ini { true };
        /// 是否让 ImGui_ImplGlfw 安装并链式转发 GLFW 回调（半自动推荐 true）
        bool install_callbacks { true };
        /// 使用 Dark 配色主题（false 时保持 ImGui 默认或由调用方自定义）
        bool dark_theme { true };
        /// 在 begin_frame() 中自动同步 WindowBase::cursor_mode()（解决光标锁定时 ImGui 抢光标/误触）
        bool auto_sync_cursor_lock { true };
        /// ImGui_ImplVulkan 内部 DescriptorPool 容量
        u32 descriptor_pool_size { 64 };
        /// 可选自定义 Vulkan 分配器
        const VkAllocationCallbacks* allocator { nullptr };
    };

    namespace internal {

        inline void default_check_vk(VkResult err) {
            if (err != VK_SUCCESS) {
                std::fprintf(stderr, "[ave0::imgui] Vulkan backend error: VkResult=%d\n", static_cast<int>(err));
            }
        }

        /// RAII 上下文切换守卫，确保多窗口/多 ImGuiLayer 实例互不踩踏 GImGui
        class ScopedContext {
        public:
            explicit ScopedContext(ImGuiContext* ctx) noexcept
                : m_prev(ImGui::GetCurrentContext()) {
                if (ctx != nullptr && ctx != m_prev) {
                    ImGui::SetCurrentContext(ctx);
                    m_switched = true;
                }
            }
            ~ScopedContext() noexcept {
                if (m_switched) {
                    ImGui::SetCurrentContext(m_prev);
                }
            }
            ScopedContext(const ScopedContext&) = delete;
            ScopedContext& operator=(const ScopedContext&) = delete;

        private:
            ImGuiContext* m_prev { nullptr };
            bool m_switched { false };
        };

    } // namespace internal

    // ==================== 半自动 Fix 辅助函数 ====================

    /// 判断 Swapchain 格式是否为 sRGB；用于在 ImGui::Image 预览纹理时避免双重 Gamma 偏浅
    [[nodiscard]] inline constexpr bool is_srgb_swapchain_format(VkFormat fmt) noexcept {
        return fmt == VK_FORMAT_B8G8R8A8_SRGB
            || fmt == VK_FORMAT_R8G8B8A8_SRGB
            || fmt == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
    }

    /// 根据 Swapchain 格式返回匹配的 RGBA8 纹理格式（sRGB Swapchain 配 R8G8B8A8Srgb，线性配 Unorm）
    [[nodiscard]] inline constexpr FormatField fix_srgb_texture_format(VkFormat swapchain_format) noexcept {
        return is_srgb_swapchain_format(swapchain_format)
            ? Format::R8G8B8A8Srgb
            : Format::R8G8B8A8Unorm;
    }

    /// 修复光标锁定（CursorMode::Disabled）与 ImGui 抢鼠标/改光标形状的冲突
    /// - 当 locked == true：关闭 ImGui 鼠标输入与光标形状修改，防止隐藏鼠标在后台误点 UI 或把光标改回箭头
    /// - 当 locked == false：恢复 ImGui 鼠标输入，并同步当前 GLFW 光标坐标避免首帧跳变
    inline void fix_cursor_lock(const WindowBase& window, bool locked) noexcept {
        if (!ImGui::GetCurrentContext()) return;
        ImGuiIO& io = ImGui::GetIO();
        if (locked) {
            io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
            io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        } else {
            const bool was_locked = (io.ConfigFlags & ImGuiConfigFlags_NoMouse) != 0;
            io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
            io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
#if !defined(__ANDROID__)
            if (was_locked && window.backend() == WindowBackend::GLFW && window.native_handle() != nullptr) {
                double x = 0.0;
                double y = 0.0;
                glfwGetCursorPos(static_cast<GLFWwindow*>(window.native_handle()), &x, &y);
                io.AddMousePosEvent(static_cast<float>(x), static_cast<float>(y));
            }
#else
            (void)was_locked;
            (void)window;
#endif
        }
    }

    /// 按窗口当前 CursorMode 自动同步 ImGui 鼠标捕获状态
    inline void fix_cursor_lock(const WindowBase& window) noexcept {
        fix_cursor_lock(window, window.cursor_mode() == CursorMode::Disabled);
    }

    /// 当 ImGui 正在捕获鼠标或键盘时，抑制 ave0::Input 的鼠标增量，避免拖 UI 控件时场景视角/画布跟着动
    /// 返回 true 表示本帧有任一类输入被 ImGui 接管
    inline bool fix_input_capture(Input& input) noexcept {
        if (!ImGui::GetCurrentContext()) return false;
        const ImGuiIO& io = ImGui::GetIO();
        if (io.WantCaptureMouse) {
            input.reset_mouse_tracking();
        }
        return io.WantCaptureMouse || io.WantCaptureKeyboard;
    }

    /// 封装 ImGui_ImplVulkan_AddTexture（供 ImGui::Image 显示离屏/画布/图集纹理）
    [[nodiscard]] inline VkDescriptorSet register_texture(
        VkSampler sampler,
        VkImageView image_view,
        VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
    ) {
        if (sampler == VK_NULL_HANDLE || image_view == VK_NULL_HANDLE) {
            return VK_NULL_HANDLE;
        }
        return ImGui_ImplVulkan_AddTexture(sampler, image_view, layout);
    }

    /// 封装 ImGui_ImplVulkan_RemoveTexture（调用前需确保 GPU 已空闲或该帧已执行完毕）
    inline void unregister_texture(VkDescriptorSet& ds) {
        if (ds != VK_NULL_HANDLE) {
            ImGui_ImplVulkan_RemoveTexture(ds);
            ds = VK_NULL_HANDLE;
        }
    }

    // ==================== 核心适配类 ====================

    /// 绑定至 ave0::RenderProfile 的 ImGui 覆盖层（Header-Only, RAII, 支持多实例独立 Context）
    class Layer {
    public:
        Layer() noexcept = default;
        ~Layer() noexcept { destroy(); }

        Layer(const Layer&) = delete;
        Layer& operator=(const Layer&) = delete;

        Layer(Layer&& other) noexcept
            : m_profile(std::exchange(other.m_profile, nullptr))
            , m_ctx(std::exchange(other.m_ctx, nullptr))
            , m_last_image_count(std::exchange(other.m_last_image_count, 0))
            , m_auto_sync_cursor_lock(other.m_auto_sync_cursor_lock)
            , m_platform_ready(std::exchange(other.m_platform_ready, false))
            , m_vulkan_ready(std::exchange(other.m_vulkan_ready, false)) {}

        Layer& operator=(Layer&& other) noexcept {
            if (this != &other) {
                destroy();
                m_profile               = std::exchange(other.m_profile, nullptr);
                m_ctx                   = std::exchange(other.m_ctx, nullptr);
                m_last_image_count      = std::exchange(other.m_last_image_count, 0);
                m_auto_sync_cursor_lock = other.m_auto_sync_cursor_lock;
                m_platform_ready        = std::exchange(other.m_platform_ready, false);
                m_vulkan_ready          = std::exchange(other.m_vulkan_ready, false);
            }
            return *this;
        }

        /// 将 ImGui 绑定到已构建完成的 RenderProfile（自动匹配 Dynamic Rendering / Legacy RenderPass 与 Depth/Stencil 格式）
        [[nodiscard]] inline bool bind(
            RenderProfile& profile,
            const Config& cfg = {},
            Reporter rep = Reporter::silent()
        ) {
            destroy();

            if (!profile.valid() || profile.headless()) {
                rep.report(ErrorAve::InvalidArgument, "ave0::imgui::Layer::bind requires a valid windowed RenderProfile");
                return false;
            }
            WindowBase* window = profile.spec().window;
            if (window == nullptr || !window->valid() || window->native_handle() == nullptr) {
                rep.report(ErrorAve::InvalidArgument, "ave0::imgui::Layer::bind requires a valid WindowBase with native_handle()");
                return false;
            }

            const auto graphics_family = profile.physical_device().info().indices.graphics;
            if (!graphics_family.has_value()) {
                rep.report(ErrorAve::ProfileStageFailed, "ave0::imgui::Layer::bind: graphics queue family missing");
                return false;
            }

            m_profile = &profile;
            m_auto_sync_cursor_lock = cfg.auto_sync_cursor_lock;

            IMGUI_CHECKVERSION();
            m_ctx = ImGui::CreateContext();
            if (m_ctx == nullptr) {
                rep.report(ErrorAve::WindowInitFailed, "ImGui::CreateContext() failed");
                destroy();
                return false;
            }

            internal::ScopedContext scope(m_ctx);
            ImGuiIO& io = ImGui::GetIO();
            if (cfg.enable_keyboard_nav) {
                io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            }
            if (cfg.enable_docking) {
                io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
            }
            // 显式关闭多视口，防止 ImGui 绕过 ave0 自建窗口/Swapchain
            io.ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
            if (cfg.disable_ini) {
                io.IniFilename = nullptr;
            }
            if (cfg.dark_theme) {
                ImGui::StyleColorsDark();
            }

            const float scale = cfg.ui_scale > 0.0f ? cfg.ui_scale : 1.0f;
            if (!cfg.font_path.empty()) {
                const ImWchar* ranges = cfg.chinese_glyphs
                    ? io.Fonts->GetGlyphRangesChineseSimplifiedCommon()
                    : nullptr;
                if (ImFont* font = io.Fonts->AddFontFromFileTTF(
                        cfg.font_path.c_str(), cfg.font_size_px * scale, nullptr, ranges)) {
                    io.FontDefault = font;
                }
            }
            if (scale != 1.0f) {
                ImGui::GetStyle().ScaleAllSizes(scale);
            }

            // 1. 平台后端初始化
#if defined(__ANDROID__)
            if (window->backend() != WindowBackend::Android) {
                rep.report(ErrorAve::InvalidArgument, "ave0::imgui::Layer::bind: expected AndroidWindow on Android");
                destroy();
                return false;
            }
            if (!ImGui_ImplAndroid_Init(static_cast<ANativeWindow*>(window->native_handle()))) {
                rep.report(ErrorAve::WindowInitFailed, "ImGui_ImplAndroid_Init() failed");
                destroy();
                return false;
            }
#else
            if (window->backend() != WindowBackend::GLFW) {
                rep.report(ErrorAve::InvalidArgument, "ave0::imgui::Layer::bind: expected GlfwWindow on desktop");
                destroy();
                return false;
            }
            if (!ImGui_ImplGlfw_InitForVulkan(
                    static_cast<GLFWwindow*>(window->native_handle()), cfg.install_callbacks)) {
                rep.report(ErrorAve::WindowInitFailed, "ImGui_ImplGlfw_InitForVulkan() failed");
                destroy();
                return false;
            }
#endif
            m_platform_ready = true;

            // 2. Vulkan 后端初始化（自动匹配 Dynamic Rendering / Legacy RenderPass 与 Depth/Stencil）
            const bool use_dyn = profile.device().using_dynamic_rendering();
            const VkFormat color_fmt = profile.swapchain().format();
            VkFormat depth_fmt = VK_FORMAT_UNDEFINED;
            VkFormat stencil_fmt = VK_FORMAT_UNDEFINED;
            if (profile.depth_image().valid()) {
                depth_fmt = profile.depth_image().format();
                if ((profile.depth_image().aspect() & VK_IMAGE_ASPECT_STENCIL_BIT) != 0) {
                    stencil_fmt = depth_fmt;
                }
            }

            VkPipelineRenderingCreateInfo rendering_info {};
            rendering_info.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
            rendering_info.colorAttachmentCount = 1;
            rendering_info.pColorAttachmentFormats = &color_fmt;
            rendering_info.depthAttachmentFormat = depth_fmt;
            rendering_info.stencilAttachmentFormat = stencil_fmt;

            m_last_image_count = std::max<u32>(2u, profile.swapchain().image_count());

            ImGui_ImplVulkan_InitInfo vk_info {};
#if defined(__ANDROID__)
            vk_info.ApiVersion = VK_API_VERSION_1_1;
#else
            vk_info.ApiVersion = VK_API_VERSION_1_3;
#endif
            vk_info.Instance = profile.instance().handle();
            vk_info.PhysicalDevice = profile.physical_device().handle();
            vk_info.Device = profile.device().handle();
            vk_info.QueueFamily = *graphics_family;
            vk_info.Queue = profile.device().graphics_queue();
            vk_info.DescriptorPoolSize = std::max<u32>(16u, cfg.descriptor_pool_size);
            vk_info.MinImageCount = 2;
            vk_info.ImageCount = m_last_image_count;
            vk_info.UseDynamicRendering = use_dyn;
            vk_info.Allocator = cfg.allocator;
            vk_info.CheckVkResultFn = internal::default_check_vk;
            vk_info.MinAllocationSize = 1024 * 1024;
            if (use_dyn) {
                vk_info.PipelineInfoMain.PipelineRenderingCreateInfo = rendering_info;
            } else {
                vk_info.PipelineInfoMain.RenderPass = profile.render_pass().handle();
            }

            if (!ImGui_ImplVulkan_Init(&vk_info)) {
                rep.report(ErrorAve::ProfileStageFailed, "ImGui_ImplVulkan_Init() failed");
                destroy();
                return false;
            }
            m_vulkan_ready = true;
            return true;
        }

        /// 幂等销毁（须在 RenderProfile / WindowBase 销毁之前调用，或由外层按逆序析构自动调用）
        inline void destroy() noexcept {
            if (m_ctx == nullptr && !m_vulkan_ready && !m_platform_ready) {
                m_profile = nullptr;
                return;
            }
            if (m_vulkan_ready && m_profile != nullptr && m_profile->device().valid()) {
                vkDeviceWaitIdle(m_profile->device().handle());
            }
            if (m_ctx != nullptr) {
                internal::ScopedContext scope(m_ctx);
                if (m_vulkan_ready) {
                    ImGui_ImplVulkan_Shutdown();
                    m_vulkan_ready = false;
                }
                if (m_platform_ready) {
#if defined(__ANDROID__)
                    ImGui_ImplAndroid_Shutdown();
#else
                    ImGui_ImplGlfw_Shutdown();
#endif
                    m_platform_ready = false;
                }
                ImGui::DestroyContext(m_ctx);
                m_ctx = nullptr;
            }
            m_profile = nullptr;
            m_last_image_count = 0;
        }

        [[nodiscard]] inline bool valid() const noexcept {
            return m_ctx != nullptr && m_platform_ready && m_vulkan_ready;
        }

        [[nodiscard]] inline ImGuiContext* context() const noexcept { return m_ctx; }

        /// 切换当前线程 ImGui 上下文并开启新的一帧（同时自动同步 Swapchain image_count 与光标锁）
        inline void begin_frame() {
            if (!valid()) return;
            ImGui::SetCurrentContext(m_ctx);

            if (m_profile != nullptr) {
                const u32 cur_images = std::max<u32>(2u, m_profile->swapchain().image_count());
                if (cur_images != m_last_image_count) {
                    fix_swapchain_image_count(cur_images);
                }
                if (m_auto_sync_cursor_lock && m_profile->spec().window != nullptr) {
                    fix_cursor_lock(*m_profile->spec().window);
                }
            }

            ImGui_ImplVulkan_NewFrame();
#if defined(__ANDROID__)
            ImGui_ImplAndroid_NewFrame();
#else
            ImGui_ImplGlfw_NewFrame();
#endif
            ImGui::NewFrame();
        }

        /// 结束 ImGui UI 构建（生成 ImDrawData），供稍后在渲染 Pass 中调用 render(cmd)
        inline void end_frame() {
            if (!valid()) return;
            internal::ScopedContext scope(m_ctx);
            ImGui::Render();
        }

        /// 判断是否已存在可复用的 ImDrawData（配合 alib0::RateLimiter 限频更新 UI、高帧率复用绘制数据）
        [[nodiscard]] inline bool has_draw_data() const noexcept {
            if (!valid()) return false;
            internal::ScopedContext scope(m_ctx);
            const ImDrawData* dd = ImGui::GetDrawData();
            return dd != nullptr && dd->Valid;
        }

        /// 将当前帧（或上一 UI 刷新周期缓存的）ImGui DrawData 录制到已开启的主渲染 Pass 命令缓冲中
        inline void render(VkCommandBuffer cmd) {
            if (!valid() || cmd == VK_NULL_HANDLE) return;
            internal::ScopedContext scope(m_ctx);
            if (ImDrawData* draw_data = ImGui::GetDrawData(); draw_data != nullptr && draw_data->Valid) {
                ImGui_ImplVulkan_RenderDrawData(draw_data, cmd);
            }
        }

        /// 一步完成 ImGui::Render() 并录制到当前命令缓冲
        inline void end_frame_and_render(VkCommandBuffer cmd) {
            end_frame();
            render(cmd);
        }

        /// Swapchain 重建后手动同步最小图像数量（begin_frame() 也会自动检测）
        inline void fix_swapchain_image_count(u32 new_image_count) {
            if (!valid()) return;
            internal::ScopedContext scope(m_ctx);
            const u32 clamped = std::max<u32>(2u, new_image_count);
            ImGui_ImplVulkan_SetMinImageCount(clamped);
            m_last_image_count = clamped;
        }

        [[nodiscard]] inline bool want_capture_mouse() const noexcept {
            if (!valid()) return false;
            internal::ScopedContext scope(m_ctx);
            return ImGui::GetIO().WantCaptureMouse;
        }

        [[nodiscard]] inline bool want_capture_keyboard() const noexcept {
            if (!valid()) return false;
            internal::ScopedContext scope(m_ctx);
            return ImGui::GetIO().WantCaptureKeyboard;
        }

        [[nodiscard]] inline bool want_capture_input() const noexcept {
            if (!valid()) return false;
            internal::ScopedContext scope(m_ctx);
            const ImGuiIO& io = ImGui::GetIO();
            return io.WantCaptureMouse || io.WantCaptureKeyboard;
        }

        /// 返回与当前绑定 Swapchain 匹配的纹理上传格式（避免 sRGB 双重 Gamma）
        [[nodiscard]] inline FormatField matched_texture_format() const noexcept {
            if (m_profile == nullptr) return Format::R8G8B8A8Unorm;
            return fix_srgb_texture_format(m_profile->swapchain().format());
        }

    private:
        RenderProfile* m_profile { nullptr };
        ImGuiContext* m_ctx { nullptr };
        u32 m_last_image_count { 0 };
        bool m_auto_sync_cursor_lock { true };
        bool m_platform_ready { false };
        bool m_vulkan_ready { false };
    };

} // namespace ave0::imgui

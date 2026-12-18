#pragma once

#include <ave0/profile/fps_detective.h>
#include <ave0/profile/pipeline.h>
#include <ave0/profile/report.h>
#include <ave0/profile/specs.h>
#include <ave0/render.h>

#include <memory>
#include <vector>

namespace ave0 {

    /// Swapchain 显式运行时生命周期状态（避免把已 retired 的旧句柄误判为可用）
    enum class SwapchainState : u8 {
        Empty = 0,       ///< 尚未创建或无头模式
        Ready,           ///< 正常可 acquire / present
        Suspended,       ///< 窗口最小化或 0x0 零尺寸，暂停绘制但保留 Device 与常驻资源
        Retired,         ///< 旧链已调用 vkCreateSwapchainKHR 进入退休态且新链未成功提交，不可再 acquire
        SurfaceLost,     ///< 遇到 VK_ERROR_SURFACE_LOST_KHR，需重建 Surface 后再重建 Swapchain
        DeviceLost,      ///< 遇到 VK_ERROR_DEVICE_LOST，需重建 Device
        Failed           ///< 不可恢复或初始化失败状态
    };

    /// Swapchain 重建的细粒度结果
    enum class RecreateResult : u8 {
        Recreated = 0,       ///< 成功原子提交新 Swapchain 及全部下游资源
        DeferredZeroExtent,  ///< 窗口 0x0 最小化，已切入 Suspended 状态（保留 Device）
        BusyActiveFrame,     ///< 当前存在活动 FrameRecorder / OffscreenRecorder，拒绝重入
        SurfaceLost,         ///< Surface 已丢失
        DeviceLost,          ///< Device 已丢失（wait_idle 或创建返回 VK_ERROR_DEVICE_LOST）
        Failed               ///< 其他重建失败
    };

    /// 渲染异常后建议的恢复动作
    enum class RenderRecovery : u8 {
        None = 0,
        Suspended,
        RecreateSwapchain,
        RecreateSurface,
        RecreateDevice,
        Fatal
    };

    /// 渲染目标兼容性签名（用于判定 Swapchain 重建后外部 GraphicsPass 是否需要重建）
    struct RenderingSignature {
        VkFormat color_format { VK_FORMAT_UNDEFINED };
        VkFormat depth_format { VK_FORMAT_UNDEFINED };
        VkFormat stencil_format { VK_FORMAT_UNDEFINED };
        VkSampleCountFlagBits samples { VK_SAMPLE_COUNT_1_BIT };
        bool dynamic_rendering { false };

        [[nodiscard]] constexpr bool operator==(const RenderingSignature&) const noexcept = default;
    };

    /// Swapchain 重建前后的变更摘要
    struct SwapchainChange {
        bool extent_changed { false };
        bool image_count_changed { false };
        bool rendering_signature_changed { false };
        u64 generation { 0 };
    };

    /// RenderProfile 与所有绑定 Renderer / FrameRecorder 共享的帧会话控制块（稳定生命周期，杜绝裸指针悬空）
    struct FrameSessionState {
        u32 active_recorders { 0 };
        u32 current_frame { 0 };
        u64 swapchain_generation { 0 };
        bool swapchain_dirty { false };
        /// 当已 acquire 的帧被放弃或 vkQueueSubmit 失败时置位，阻止脏二进制信号量/未 signal fence 继续 acquire
        bool sync_needs_recovery { false };
        VkResult last_acquire_result { VK_SUCCESS };
        VkResult last_error { VK_SUCCESS };
    };

    /// 渲染目标输出兼容签名（值类型，不含底层资源所有权；用于判断合成管线是否需要重建）。
    struct RenderTargetFormat {
        Format color { Format::Undefined };
        Format depth { Format::Undefined };
        u64 render_pass_id { 0 }; ///< Dynamic Rendering 下为 0；Legacy 下为非拥有 VkRenderPass 句柄标识
        [[nodiscard]] constexpr bool operator==(const RenderTargetFormat&) const noexcept = default;
    };

    /// 引擎级 Vulkan 渲染环境总管（由声明式 BuildPipeline 驱动构建与事务化 Swapchain 重建）
    class RenderProfile {
    public:
        RenderProfile();
        ~RenderProfile();

        RenderProfile(const RenderProfile&) = delete;
        RenderProfile& operator=(const RenderProfile&) = delete;

        /// 按给定规格执行完整 16 阶段构建流水线（支持窗口模式、离屏模式与无头计算模式）
        bool build(const ProfileSpec& spec, Reporter rep = Reporter::silent());

        /// 一键无头计算构建（等价于 `build(ProfileSpec::headless_compute(ctx, enable_validation), rep)`）
        bool build_headless(Context* ctx = nullptr, bool enable_validation = false, Reporter rep = Reporter::silent());

        /// 一键离屏渲染构建（等价于 `build(ProfileSpec::offscreen(width, height, color_format, ctx, enable_validation), rep)`）
        inline bool build_offscreen(
            u32 width,
            u32 height,
            FormatField color_format = Format::R8G8B8A8Unorm,
            Context* ctx = nullptr,
            bool enable_validation = false,
            Reporter rep = Reporter::silent()
        ) {
            return build(ProfileSpec::offscreen(width, height, color_format, ctx, enable_validation), rep);
        }

        /// 事务化重建 Swapchain 及全部下游依赖阶段，返回细粒度 RecreateResult
        [[nodiscard]] RecreateResult recreate_swapchain_detailed(
            WindowExtent new_extent,
            Reporter rep = Reporter::silent()
        );

        /// 兼容 bool 返回值的 Swapchain 重建入口
        bool recreate_swapchain(WindowExtent new_extent, Reporter rep = Reporter::silent());

        /// 从当前绑定的 WindowBase 自动读取帧缓冲尺寸并重建 Swapchain
        inline bool recreate_swapchain(Reporter rep = Reporter::silent()) {
            if (!valid() || m_spec.window == nullptr) {
                rep.report(ErrorAve::VkCreateSwapchain, "RenderProfile::recreate_swapchain: invalid profile or no window bound");
                return false;
            }
            return recreate_swapchain(m_spec.window->framebuffer_size(), rep);
        }

        /// 严格按依赖逆序释放所有 owned Vulkan 资源（不销毁外部借用对象）
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return device().valid(); }
        [[nodiscard]] inline bool headless() const noexcept { return m_spec.is_headless(); }
        [[nodiscard]] inline SwapchainState swapchain_state() const noexcept { return m_swapchain_state; }
        [[nodiscard]] inline bool swapchain_ready() const noexcept {
            return m_swapchain_state == SwapchainState::Ready && m_swapchain.valid();
        }
        [[nodiscard]] inline u64 swapchain_generation() const noexcept {
            return m_session ? m_session->swapchain_generation : 0;
        }
        [[nodiscard]] inline const SwapchainChange& last_swapchain_change() const noexcept {
            return m_last_change;
        }
        [[nodiscard]] inline RenderingSignature rendering_signature() const noexcept {
            return compute_rendering_signature();
        }
        [[nodiscard]] inline std::shared_ptr<FrameSessionState> frame_session() const noexcept {
            return m_session;
        }

        inline void mark_surface_lost() noexcept {
            m_swapchain_state = SwapchainState::SurfaceLost;
            if (m_session) {
                m_session->swapchain_dirty = true;
                m_session->sync_needs_recovery = true;
                m_session->last_error = VK_ERROR_SURFACE_LOST_KHR;
            }
        }

        inline void mark_device_lost() noexcept {
            m_swapchain_state = SwapchainState::DeviceLost;
            if (m_session) {
                m_session->swapchain_dirty = true;
                m_session->sync_needs_recovery = true;
                m_session->last_error = VK_ERROR_DEVICE_LOST;
            }
        }

        [[nodiscard]] inline const ProfileSpec& spec() const noexcept { return m_spec; }
        [[nodiscard]] inline const RenderBuildReport& report() const noexcept { return m_report; }

        [[nodiscard]] inline Instance& instance() noexcept {
            return m_ext_instance ? const_cast<Instance&>(*m_ext_instance) : m_instance;
        }
        [[nodiscard]] inline const Instance& instance() const noexcept {
            return m_ext_instance ? *m_ext_instance : m_instance;
        }
        [[nodiscard]] inline DebugMessenger& debug_messenger() noexcept { return m_debug; }
        [[nodiscard]] inline Surface& surface() noexcept {
            return m_ext_surface ? const_cast<Surface&>(*m_ext_surface) : m_surface;
        }
        [[nodiscard]] inline const Surface& surface() const noexcept {
            return m_ext_surface ? *m_ext_surface : m_surface;
        }
        [[nodiscard]] inline const PhysicalDevice& physical_device() const noexcept {
            return m_ext_physical ? *m_ext_physical : m_physical;
        }
        [[nodiscard]] inline Device& device() noexcept {
            return m_ext_device ? const_cast<Device&>(*m_ext_device) : m_device;
        }
        [[nodiscard]] inline const Device& device() const noexcept {
            return m_ext_device ? *m_ext_device : m_device;
        }

        [[nodiscard]] inline Swapchain& swapchain() noexcept { return m_swapchain; }
        [[nodiscard]] inline const Swapchain& swapchain() const noexcept { return m_swapchain; }

        /// 按交换链图像索引获取独立深度图（杜绝多帧在飞写入竞争）
        [[nodiscard]] inline const std::vector<Image>& depth_images() const noexcept { return m_depth_images; }
        [[nodiscard]] inline std::vector<Image>& depth_images() noexcept { return m_depth_images; }
        [[nodiscard]] inline Image& depth_image(u32 image_index) noexcept {
            if (image_index < m_depth_images.size()) return m_depth_images[image_index];
            return m_empty_image;
        }
        [[nodiscard]] inline const Image& depth_image(u32 image_index) const noexcept {
            if (image_index < m_depth_images.size()) return m_depth_images[image_index];
            return m_empty_image;
        }
        /// 向后兼容入口：返回第 0 张深度图（用于查询深度格式与 valid()）
        [[nodiscard]] inline Image& depth_image() noexcept {
            return m_depth_images.empty() ? m_empty_image : m_depth_images.front();
        }
        [[nodiscard]] inline const Image& depth_image() const noexcept {
            return m_depth_images.empty() ? m_empty_image : m_depth_images.front();
        }

        [[nodiscard]] inline OffscreenTarget& offscreen_target() noexcept { return m_offscreen_target; }
        [[nodiscard]] inline const OffscreenTarget& offscreen_target() const noexcept { return m_offscreen_target; }
        [[nodiscard]] inline bool has_offscreen_target() const noexcept { return m_offscreen_target.valid(); }
        [[nodiscard]] inline SyncObjects& sync() noexcept { return m_sync; }
        [[nodiscard]] inline const SyncObjects& sync() const noexcept { return m_sync; }
        [[nodiscard]] inline RenderPass& render_pass() noexcept { return m_render_pass; }
        [[nodiscard]] inline const RenderPass& render_pass() const noexcept { return m_render_pass; }
        [[nodiscard]] inline const std::vector<Framebuffer>& framebuffers() const noexcept { return m_framebuffers; }
        [[nodiscard]] inline CommandPool& command_pool() noexcept { return m_command_pool; }
        [[nodiscard]] inline const std::vector<VkCommandBuffer>& command_buffers() const noexcept { return m_command_buffers; }
        [[nodiscard]] inline DescriptorPool& descriptor_pool() noexcept { return m_descriptor_pool; }
        [[nodiscard]] inline UploadContext& upload_context() noexcept { return m_upload_context; }

        /// 查询当前呈现目标（离屏或交换链）的输出格式与 RenderPass 兼容签名。
        [[nodiscard]] inline RenderTargetFormat present_target_format() const noexcept {
            auto pass_id = [](auto rp) noexcept -> u64 {
                if constexpr (std::is_pointer_v<decltype(rp)>) {
                    return static_cast<u64>(reinterpret_cast<std::uintptr_t>(rp));
                } else {
                    return static_cast<u64>(rp);
                }
            };
            if (headless()) {
                return {
                    .color = from_vk<Format>(m_offscreen_target.color_format()),
                    .depth = from_vk<Format>(m_offscreen_target.depth_format()),
                    .render_pass_id = pass_id(m_offscreen_target.render_pass()),
                };
            }
            const VkRenderPass rp = (device().valid() && device().using_dynamic_rendering())
                ? VK_NULL_HANDLE : m_render_pass.handle();
            return {
                .color = from_vk<Format>(m_swapchain.format()),
                .depth = from_vk<Format>(m_depth_images.empty() ? VK_FORMAT_UNDEFINED : m_depth_images.front().format()),
                .render_pass_id = pass_id(rp),
            };
        }

    private:
        [[nodiscard]] inline RenderingSignature compute_rendering_signature() const noexcept {
            RenderingSignature sig {};
            sig.dynamic_rendering = device().valid() && device().using_dynamic_rendering();
            if (m_swapchain.valid()) {
                sig.color_format = m_swapchain.format();
            }
            if (!m_depth_images.empty() && m_depth_images.front().valid()) {
                sig.depth_format = m_depth_images.front().format();
                if ((m_depth_images.front().aspect() & VK_IMAGE_ASPECT_STENCIL_BIT) != 0) {
                    sig.stencil_format = sig.depth_format;
                }
            }
            return sig;
        }

        std::shared_ptr<FrameSessionState> m_session {};
        ProfileSpec m_spec {};
        RenderBuildReport m_report {};
        SwapchainState m_swapchain_state { SwapchainState::Empty };
        SwapchainChange m_last_change {};

        // 可选外部借用句柄（非空时跳过创建且 destroy() 不销毁）
        const Instance*       m_ext_instance { nullptr };
        const PhysicalDevice* m_ext_physical { nullptr };
        const Device*         m_ext_device   { nullptr };
        const Surface*        m_ext_surface  { nullptr };

        // 声明顺序即析构逆序：最后销毁 Instance
        Instance m_instance {};
        DebugMessenger m_debug {};
        Surface m_surface {};
        PhysicalDevice m_physical {};
        Device m_device {};
        Swapchain m_swapchain {};
        std::vector<Image> m_depth_images {};
        Image m_empty_image {};
        OffscreenTarget m_offscreen_target {};
        SyncObjects m_sync {};
        RenderPass m_render_pass {};
        std::vector<Framebuffer> m_framebuffers {};
        CommandPool m_command_pool {};
        std::vector<VkCommandBuffer> m_command_buffers {};
        DescriptorPool m_descriptor_pool {};
        UploadContext m_upload_context {};
    };

} // namespace ave0

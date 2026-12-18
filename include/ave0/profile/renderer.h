#pragma once

#include <ave0/profile.h>
#include <ave0/render/buffer_slice.h>
#include <ave0/render/pass.h>

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <memory>
#include <utility>

namespace ave0 {

    /// 单帧录制器显式状态机
    enum class FrameState : u8 {
        Empty = 0,
        Acquired,
        Recording,
        Submitted,
        Presented,
        Abandoned,
        Failed
    };

    /// 统一的 acquire + present 结果分类，避免 ave0 与 age0 对 SUBOPTIMAL / DEVICE_LOST / SURFACE_LOST 出现判定分歧。
    struct PresentOutcome {
        bool ok { false };
        bool swapchain_dirty { false };
        bool device_lost { false };
        bool surface_lost { false };
        bool sync_needs_recovery { false };
    };

    /// 按严重程度优先分类：DEVICE_LOST / SURFACE_LOST_KHR > OUT_OF_DATE_KHR / SUBOPTIMAL_KHR > SUCCESS > 其它致命错误。
    [[nodiscard]] inline constexpr PresentOutcome classify_present_result(
        VkResult acquire_result,
        VkResult present_result
    ) noexcept {
        if (present_result == VK_ERROR_DEVICE_LOST) {
            return { .ok = false, .swapchain_dirty = true, .device_lost = true, .sync_needs_recovery = true };
        }
        if (present_result == VK_ERROR_SURFACE_LOST_KHR) {
            return { .ok = false, .swapchain_dirty = true, .surface_lost = true, .sync_needs_recovery = true };
        }
        if (present_result == VK_ERROR_OUT_OF_DATE_KHR ||
            present_result == VK_SUBOPTIMAL_KHR ||
            (present_result == VK_SUCCESS && acquire_result == VK_SUBOPTIMAL_KHR)) {
            return { .ok = true, .swapchain_dirty = true };
        }
        if (present_result == VK_SUCCESS) {
            return { .ok = true };
        }
        return { .ok = false, .swapchain_dirty = true, .sync_needs_recovery = true };
    }

    /// 单帧录制上下文（不可拷贝，防重入，共享 FrameSessionState 杜绝裸指针悬空，自动追踪放弃帧与提交失败恢复）
    class FrameRecorder {
    public:
        FrameRecorder() noexcept = default;
        FrameRecorder(
            RenderProfile& profile,
            std::shared_ptr<FrameSessionState> session,
            u64 generation,
            u32 frame_slot,
            u32 image_index,
            VkCommandBuffer cmd,
            VkResult acquire_res
        ) noexcept
            : m_profile(&profile)
            , m_session(std::move(session))
            , m_generation(generation)
            , m_frame_slot(frame_slot)
            , m_image_index(image_index)
            , m_cmd(cmd)
            , m_acquire_result(acquire_res)
            , m_result(acquire_res)
            , m_state((acquire_res == VK_SUCCESS || acquire_res == VK_SUBOPTIMAL_KHR)
                          ? FrameState::Acquired
                          : FrameState::Failed) {}

        FrameRecorder(const FrameRecorder&) = delete;
        FrameRecorder& operator=(const FrameRecorder&) = delete;

        FrameRecorder(FrameRecorder&& other) noexcept
            : m_profile(std::exchange(other.m_profile, nullptr))
            , m_session(std::move(other.m_session))
            , m_generation(other.m_generation)
            , m_frame_slot(other.m_frame_slot)
            , m_image_index(other.m_image_index)
            , m_cmd(std::exchange(other.m_cmd, VK_NULL_HANDLE))
            , m_acquire_result(other.m_acquire_result)
            , m_result(other.m_result)
            , m_bound(std::exchange(other.m_bound, nullptr))
            , m_state(std::exchange(other.m_state, FrameState::Empty)) {}

        FrameRecorder& operator=(FrameRecorder&& other) noexcept {
            if (this != &other) {
                finalize_on_exit();
                m_profile        = std::exchange(other.m_profile, nullptr);
                m_session        = std::move(other.m_session);
                m_generation     = other.m_generation;
                m_frame_slot     = other.m_frame_slot;
                m_image_index    = other.m_image_index;
                m_cmd            = std::exchange(other.m_cmd, VK_NULL_HANDLE);
                m_acquire_result = other.m_acquire_result;
                m_result         = other.m_result;
                m_bound          = std::exchange(other.m_bound, nullptr);
                m_state          = std::exchange(other.m_state, FrameState::Empty);
            }
            return *this;
        }

        ~FrameRecorder() { finalize_on_exit(); }

        [[nodiscard]] inline bool valid() const noexcept {
            return m_profile != nullptr
                && m_session != nullptr
                && m_generation == m_session->swapchain_generation
                && (m_state == FrameState::Acquired || m_state == FrameState::Recording);
        }
        [[nodiscard]] inline explicit operator bool() const noexcept { return valid(); }
        [[nodiscard]] inline FrameState state() const noexcept { return m_state; }
        [[nodiscard]] inline u32 image_index() const noexcept { return m_image_index; }
        [[nodiscard]] inline u32 frame_slot() const noexcept { return m_frame_slot; }
        [[nodiscard]] inline u64 swapchain_generation() const noexcept { return m_generation; }
        [[nodiscard]] inline VkCommandBuffer cmd() const noexcept { return m_cmd; }
        [[nodiscard]] inline VkResult acquire_result() const noexcept { return m_acquire_result; }
        [[nodiscard]] inline VkResult result() const noexcept {
            if (m_result == VK_SUCCESS && m_acquire_result == VK_SUBOPTIMAL_KHR) {
                return VK_SUBOPTIMAL_KHR;
            }
            return m_result;
        }
        [[nodiscard]] inline bool is_recording() const noexcept {
            return valid() && m_state == FrameState::Recording && m_cmd != VK_NULL_HANDLE;
        }

        /// 显式放弃当前已获取但未提交的帧：标记同步资源需要恢复，禁止复用已 signal 的 acquire semaphore
        inline void abort() noexcept {
            if (m_state == FrameState::Acquired || m_state == FrameState::Recording) {
                if (m_session) {
                    m_session->sync_needs_recovery = true;
                    m_session->swapchain_dirty = true;
                }
                m_state = FrameState::Abandoned;
                release_session();
            }
        }

        /// 开启主渲染作用域（防重入），并允许在进入主 Pass 之前通过 pre_pass(cmd) 录制阴影 / Compute Pass
        template<class PrePassFn>
        void begin(f32 r, f32 g, f32 b, f32 a, PrePassFn&& pre_pass) {
            if (!valid() || m_state != FrameState::Acquired) return;

            const VkResult reset_res = vkResetCommandBuffer(m_cmd, 0);
            if (reset_res != VK_SUCCESS) {
                mark_failed_and_require_recovery(reset_res);
                return;
            }
            VkCommandBufferBeginInfo bi {};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            const VkResult begin_res = vkBeginCommandBuffer(m_cmd, &bi);
            if (begin_res != VK_SUCCESS) {
                mark_failed_and_require_recovery(begin_res);
                return;
            }

            try {
                pre_pass(m_cmd);
            } catch (...) {
                mark_failed_and_require_recovery(VK_ERROR_UNKNOWN);
                throw;
            }

            const auto& dev = m_profile->device();
            const auto& sw  = m_profile->swapchain();
            const VkExtent2D ext = sw.extent();
            const Image& depth_img = m_profile->depth_image(m_image_index);

            if (dev.using_dynamic_rendering()) {
                UploadContext::cmd_image_barrier(
                    m_cmd,
                    sw.images().at(m_image_index),
                    VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                    0,
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
                );
                if (depth_img.valid()) {
                    const VkImageAspectFlags depth_aspect = depth_img.aspect();
                    UploadContext::cmd_image_barrier(
                        m_cmd,
                        depth_img.handle(),
                        VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        { depth_aspect, 0, 1, 0, 1 }
                    );
                }

                VkRenderingAttachmentInfo color_att {};
                color_att.sType            = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                color_att.imageView        = sw.views().at(m_image_index).handle();
                color_att.imageLayout      = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                color_att.loadOp           = VK_ATTACHMENT_LOAD_OP_CLEAR;
                color_att.storeOp          = VK_ATTACHMENT_STORE_OP_STORE;
                color_att.clearValue.color = { { r, g, b, a } };

                VkRenderingAttachmentInfo depth_att {};
                const bool has_depth = depth_img.valid();
                const bool has_stencil = has_depth && format_has_stencil(depth_img.format());
                if (has_depth) {
                    depth_att.sType                   = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                    depth_att.imageView               = depth_img.view();
                    depth_att.imageLayout             = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                    depth_att.loadOp                  = VK_ATTACHMENT_LOAD_OP_CLEAR;
                    depth_att.storeOp                 = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    depth_att.clearValue.depthStencil = { 1.0f, 0 };
                }

                VkRenderingInfo ri {};
                ri.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
                ri.renderArea           = { { 0, 0 }, ext };
                ri.layerCount           = 1;
                ri.colorAttachmentCount = 1;
                ri.pColorAttachments    = &color_att;
                ri.pDepthAttachment     = has_depth ? &depth_att : nullptr;
                ri.pStencilAttachment   = has_stencil ? &depth_att : nullptr;
                dev.cmd_begin_rendering(m_cmd, ri);
            } else {
                std::array<VkClearValue, 2> clears {};
                clears[0].color        = { { r, g, b, a } };
                clears[1].depthStencil = { 1.0f, 0 };
                VkRenderPassBeginInfo rpbi {};
                rpbi.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
                rpbi.renderPass      = m_profile->render_pass().handle();
                rpbi.framebuffer     = m_profile->framebuffers().at(m_image_index).handle();
                rpbi.renderArea      = { { 0, 0 }, ext };
                rpbi.clearValueCount = depth_img.valid() ? 2u : 1u;
                rpbi.pClearValues    = clears.data();
                vkCmdBeginRenderPass(m_cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            }

            VkViewport vp { 0.0f, 0.0f, static_cast<f32>(ext.width), static_cast<f32>(ext.height), 0.0f, 1.0f };
            VkRect2D sc { { 0, 0 }, ext };
            vkCmdSetViewport(m_cmd, 0, 1, &vp);
            vkCmdSetScissor(m_cmd, 0, 1, &sc);
            m_state = FrameState::Recording;
        }

        void begin(f32 r = 0.0f, f32 g = 0.0f, f32 b = 0.0f, f32 a = 1.0f) {
            begin(r, g, b, a, [](VkCommandBuffer) {});
        }

        inline void bind_pipeline(const GraphicsPass& pass) noexcept {
            if (!is_recording() || !pass.valid()) return;
            m_bound = &pass;
            pass.bind(m_cmd);
        }

        inline void bind_descriptor_set(u32 set_idx, VkDescriptorSet set) noexcept {
            if (!is_recording() || !m_bound || set == VK_NULL_HANDLE) return;
            m_bound->bind_descriptor_set(m_cmd, set, set_idx);
        }

        template<class PushT>
        inline void push_constant(const PushT& value, VkShaderStageFlags stages = 0) noexcept {
            if (!is_recording() || !m_bound) return;
            m_bound->push_constant(m_cmd, value, stages);
        }

        inline void bind_vertex_buffer(const BufferSlice& slice, u32 binding = 0) noexcept {
            if (!is_recording() || !slice.valid()) return;
            const VkBuffer b = slice.buffer;
            const VkDeviceSize off = slice.offset;
            vkCmdBindVertexBuffers(m_cmd, binding, 1, &b, &off);
        }

        template<class IndexT = u32>
        inline void bind_index_buffer(const BufferSlice& slice) noexcept {
            static_assert(sizeof(IndexT) == 2 || sizeof(IndexT) == 4, "IndexT must be u16 or u32");
            if (!is_recording() || !slice.valid()) return;
            constexpr VkIndexType idx_type = (sizeof(IndexT) == 2) ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
            vkCmdBindIndexBuffer(m_cmd, slice.buffer, slice.offset, idx_type);
        }

        inline void draw(u32 vertex_count, u32 instance_count = 1, u32 first_vertex = 0, u32 first_instance = 0) noexcept {
            if (!is_recording()) return;
            vkCmdDraw(m_cmd, vertex_count, instance_count, first_vertex, first_instance);
        }

        inline void draw_indexed(u32 index_count, u32 instance_count = 1, u32 first_index = 0, i32 vertex_offset = 0, u32 first_instance = 0) noexcept {
            if (!is_recording()) return;
            vkCmdDrawIndexed(m_cmd, index_count, instance_count, first_index, vertex_offset, first_instance);
        }

        void end() {
            if (!is_recording() || !m_profile) return;
            const auto& dev = m_profile->device();
            const auto& sw  = m_profile->swapchain();

            if (dev.using_dynamic_rendering()) {
                dev.cmd_end_rendering(m_cmd);
                UploadContext::cmd_image_barrier(
                    m_cmd,
                    sw.images().at(m_image_index),
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                    0,
                    { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
                );
            } else {
                vkCmdEndRenderPass(m_cmd);
            }

            const VkResult end_res = vkEndCommandBuffer(m_cmd);
            if (end_res != VK_SUCCESS) {
                mark_failed_and_require_recovery(end_res);
                return;
            }

            const auto& sync = m_profile->sync().frame(m_frame_slot);
            const VkSemaphore render_finished_sem = m_profile->sync().render_finished(m_image_index);
            if (!m_profile->sync().reset_frame(m_frame_slot)) {
                mark_failed_and_require_recovery(VK_ERROR_UNKNOWN);
                return;
            }

            const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            VkSubmitInfo si {};
            si.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.waitSemaphoreCount   = 1;
            si.pWaitSemaphores      = &sync.image_available;
            si.pWaitDstStageMask    = &wait_stage;
            si.commandBufferCount   = 1;
            si.pCommandBuffers      = &m_cmd;
            si.signalSemaphoreCount = 1;
            si.pSignalSemaphores    = &render_finished_sem;

            m_result = vkQueueSubmit(dev.graphics_queue(), 1, &si, sync.in_flight);
            if (m_result != VK_SUCCESS) {
                // reset_frame 已执行，若 submit 失败 fence 处于 unsignaled，必须标记同步恢复防下帧死锁
                if (m_result == VK_ERROR_DEVICE_LOST) {
                    m_profile->mark_device_lost();
                }
                mark_failed_and_require_recovery(m_result);
                return;
            }
            m_state = FrameState::Submitted;

            const VkSwapchainKHR swap_handle = sw.handle();
            VkPresentInfoKHR pi {};
            pi.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
            pi.waitSemaphoreCount = 1;
            pi.pWaitSemaphores    = &render_finished_sem;
            pi.swapchainCount     = 1;
            pi.pSwapchains        = &swap_handle;
            pi.pImageIndices      = &m_image_index;
            m_result = vkQueuePresentKHR(dev.present_queue(), &pi);

            const PresentOutcome outcome = classify_present_result(m_acquire_result, m_result);
            if (outcome.device_lost) {
                m_profile->mark_device_lost();
            } else if (outcome.surface_lost) {
                m_profile->mark_surface_lost();
            }
            if (m_session && outcome.swapchain_dirty) {
                m_session->swapchain_dirty = true;
            }
            m_state = outcome.ok ? FrameState::Presented : FrameState::Failed;

            if (m_session && m_profile->sync().frame_count() > 0) {
                m_session->current_frame = (m_frame_slot + 1) % m_profile->sync().frame_count();
            }
            release_session();
        }

    private:
        inline void mark_failed_and_require_recovery(VkResult err) noexcept {
            m_result = err;
            m_state = FrameState::Failed;
            if (m_session) {
                m_session->sync_needs_recovery = true;
                m_session->swapchain_dirty = true;
                m_session->last_error = err;
            }
            release_session();
        }

        inline void finalize_on_exit() noexcept {
            if (m_state == FrameState::Acquired || m_state == FrameState::Recording) {
                abort();
            } else {
                release_session();
            }
        }

        inline void release_session() noexcept {
            if (m_session) {
                if (m_session->active_recorders > 0) {
                    --m_session->active_recorders;
                }
                m_session.reset();
            }
            m_bound = nullptr;
        }

        RenderProfile* m_profile { nullptr };
        std::shared_ptr<FrameSessionState> m_session {};
        u64 m_generation { 0 };
        u32 m_frame_slot { 0 };
        u32 m_image_index { 0 };
        VkCommandBuffer m_cmd { VK_NULL_HANDLE };
        VkResult m_acquire_result { VK_ERROR_UNKNOWN };
        VkResult m_result { VK_ERROR_UNKNOWN };
        const GraphicsPass* m_bound { nullptr };
        FrameState m_state { FrameState::Empty };
    };

    /// 离屏渲染录制器（不可拷贝，绑定作用域 token，回调结束后自动失效防逃逸）
    class OffscreenRecorder {
    public:
        OffscreenRecorder(VkCommandBuffer cmd, OffscreenTarget& target, const bool* active_token = nullptr) noexcept
            : m_cmd(cmd)
            , m_target(&target)
            , m_active_token(active_token) {}

        OffscreenRecorder(const OffscreenRecorder&) = delete;
        OffscreenRecorder& operator=(const OffscreenRecorder&) = delete;
        OffscreenRecorder(OffscreenRecorder&&) = delete;
        OffscreenRecorder& operator=(OffscreenRecorder&&) = delete;

        [[nodiscard]] inline bool valid() const noexcept {
            return m_cmd != VK_NULL_HANDLE
                && m_target != nullptr
                && (m_active_token == nullptr || *m_active_token);
        }
        [[nodiscard]] inline VkCommandBuffer cmd() const noexcept { return m_cmd; }
        [[nodiscard]] inline const OffscreenTarget& target() const noexcept { return *m_target; }

        inline void bind_pipeline(const GraphicsPass& pass) noexcept {
            if (!valid() || !pass.valid()) return;
            m_bound = &pass;
            pass.bind(m_cmd);
        }

        inline void bind_descriptor_set(u32 set_idx, VkDescriptorSet set) noexcept {
            if (valid() && m_bound && set != VK_NULL_HANDLE) {
                m_bound->bind_descriptor_set(m_cmd, set, set_idx);
            }
        }

        inline void bind_descriptor_set(VkDescriptorSet set, u32 set_idx = 0) noexcept {
            bind_descriptor_set(set_idx, set);
        }

        inline void bind_vertex_buffer(const BufferSlice& slice, u32 binding = 0) noexcept {
            if (!valid() || !slice.valid()) return;
            vkCmdBindVertexBuffers(m_cmd, binding, 1, &slice.buffer, &slice.offset);
        }

        inline void bind_index_buffer(const BufferSlice& slice, VkIndexType type = VK_INDEX_TYPE_UINT32) noexcept {
            if (!valid() || !slice.valid()) return;
            vkCmdBindIndexBuffer(m_cmd, slice.buffer, slice.offset, type);
        }

        template<class T>
        inline void push_constant(const T& value, VkShaderStageFlags stages = 0) noexcept {
            if (!valid() || !m_bound) return;
            m_bound->push_constant(m_cmd, value, stages);
        }

        inline void draw(u32 vertex_count, u32 instance_count = 1, u32 first_vertex = 0, u32 first_instance = 0) noexcept {
            if (!valid()) return;
            vkCmdDraw(m_cmd, vertex_count, instance_count, first_vertex, first_instance);
        }

        inline void draw_indexed(u32 index_count, u32 instance_count = 1, u32 first_index = 0, i32 vertex_offset = 0, u32 first_instance = 0) noexcept {
            if (!valid()) return;
            vkCmdDrawIndexed(m_cmd, index_count, instance_count, first_index, vertex_offset, first_instance);
        }

    private:
        VkCommandBuffer m_cmd { VK_NULL_HANDLE };
        OffscreenTarget* m_target { nullptr };
        const bool* m_active_token { nullptr };
        const GraphicsPass* m_bound { nullptr };
    };

    /// 高层帧循环驱动器（不可拷贝，共享 RenderProfile::frame_session() 控制块，提供安全 acquire / recreate / offscreen）
    class Renderer {
    public:
        Renderer() noexcept = default;
        explicit Renderer(RenderProfile& profile) noexcept
            : m_profile(&profile)
            , m_session(profile.frame_session()) {}

        Renderer(const Renderer&) = delete;
        Renderer& operator=(const Renderer&) = delete;

        Renderer(Renderer&& other) noexcept
            : m_profile(std::exchange(other.m_profile, nullptr))
            , m_session(std::move(other.m_session)) {}

        Renderer& operator=(Renderer&& other) noexcept {
            if (this != &other) {
                m_profile = std::exchange(other.m_profile, nullptr);
                m_session = std::move(other.m_session);
            }
            return *this;
        }

        /// 绑定到 RenderProfile（活动帧录制期间拒绝重绑）
        inline bool bind(RenderProfile& profile) noexcept {
            if (m_session && m_session->active_recorders > 0) {
                return false;
            }
            m_profile = &profile;
            m_session = profile.frame_session();
            return true;
        }

        [[nodiscard]] inline bool valid() const noexcept {
            return m_profile != nullptr && m_profile->valid() && m_session != nullptr;
        }
        [[nodiscard]] inline RenderProfile& profile() noexcept { return *m_profile; }
        [[nodiscard]] inline const RenderProfile& profile() const noexcept { return *m_profile; }

        inline void mark_swapchain_dirty() noexcept {
            if (m_session) m_session->swapchain_dirty = true;
        }
        [[nodiscard]] inline bool swapchain_dirty() const noexcept {
            return m_session != nullptr && m_session->swapchain_dirty;
        }
        [[nodiscard]] inline bool sync_needs_recovery() const noexcept {
            return m_session != nullptr && m_session->sync_needs_recovery;
        }
        [[nodiscard]] inline VkResult last_acquire_result() const noexcept {
            return m_session ? m_session->last_acquire_result : VK_ERROR_UNKNOWN;
        }

        /// 根据当前 Profile / Session 状态返回建议的恢复动作
        [[nodiscard]] inline RenderRecovery recovery_action() const noexcept {
            if (!valid()) return RenderRecovery::Fatal;
            switch (m_profile->swapchain_state()) {
            case SwapchainState::DeviceLost:  return RenderRecovery::RecreateDevice;
            case SwapchainState::SurfaceLost: return RenderRecovery::RecreateSurface;
            case SwapchainState::Suspended:   return RenderRecovery::Suspended;
            case SwapchainState::Retired:
            case SwapchainState::Failed:      return RenderRecovery::RecreateSwapchain;
            case SwapchainState::Empty:
            case SwapchainState::Ready:       break;
            }
            if (m_session->sync_needs_recovery || m_session->swapchain_dirty) {
                return RenderRecovery::RecreateSwapchain;
            }
            return RenderRecovery::None;
        }

        /// 立即事务化重建 Swapchain（返回细粒度 RecreateResult）
        [[nodiscard]] inline RecreateResult recreate_swapchain_detailed(
            WindowExtent extent,
            Reporter rep = Reporter::silent()
        ) {
            if (!valid()) return RecreateResult::Failed;
            return m_profile->recreate_swapchain_detailed(extent, rep);
        }

        /// 立即重建 Swapchain 及其下游依赖（适合在 AfterWindowFramebufferResizeEvent 回调中直接调用）
        inline bool recreate_swapchain(WindowExtent extent, Reporter rep = Reporter::silent()) {
            return recreate_swapchain_detailed(extent, rep) == RecreateResult::Recreated;
        }

        /// 从当前绑定窗口自动读取帧缓冲尺寸并立即重建 Swapchain
        inline bool recreate_swapchain(Reporter rep = Reporter::silent()) {
            if (!valid() || m_profile->spec().window == nullptr) return false;
            return recreate_swapchain(m_profile->spec().window->framebuffer_size(), rep);
        }

        /// 延迟标脏模式的便捷重建入口（同时覆盖 sync_needs_recovery 恢复）
        inline bool recreate_if_dirty(WindowExtent extent, Reporter rep = Reporter::silent()) {
            if (!valid()) return false;
            if (!m_session->swapchain_dirty && !m_session->sync_needs_recovery &&
                m_profile->swapchain_state() == SwapchainState::Ready) {
                return false;
            }
            return recreate_swapchain(extent, rep);
        }

        [[nodiscard]] inline FrameRecorder acquire_frame(u64 timeout_ns = ave0_default_acquire_timeout_ns) {
            if (!valid() || m_profile->headless() || m_session->active_recorders > 0) {
                return FrameRecorder {};
            }
            if (!m_profile->swapchain_ready() || m_session->sync_needs_recovery) {
                m_session->last_acquire_result = VK_ERROR_OUT_OF_DATE_KHR;
                return FrameRecorder {};
            }

            const auto& sw = m_profile->swapchain();
            const auto& sync_objs = m_profile->sync();
            const u32 frame_count = sync_objs.frame_count();
            const u32 image_count = sw.image_count();

            // 完整前置不变式校验，杜绝除零与越界访问
            if (frame_count == 0 || image_count == 0 ||
                m_profile->command_buffers().size() < frame_count ||
                sync_objs.image_semaphore_count() < image_count) {
                m_session->last_acquire_result = VK_ERROR_INITIALIZATION_FAILED;
                return FrameRecorder {};
            }
            if (!m_profile->device().using_dynamic_rendering() &&
                m_profile->framebuffers().size() < image_count) {
                m_session->last_acquire_result = VK_ERROR_INITIALIZATION_FAILED;
                return FrameRecorder {};
            }

            const u32 slot = m_session->current_frame % frame_count;
            if (!sync_objs.wait_frame(slot, timeout_ns)) {
                m_session->last_acquire_result = VK_TIMEOUT;
                return FrameRecorder {};
            }

            const auto& sync = sync_objs.frame(slot);
            u32 image_index = 0;
            const VkResult res = vkAcquireNextImageKHR(
                m_profile->device().handle(),
                sw.handle(),
                timeout_ns,
                sync.image_available,
                VK_NULL_HANDLE,
                &image_index
            );
            m_session->last_acquire_result = res;

            if (res == VK_TIMEOUT || res == VK_NOT_READY) {
                return FrameRecorder {};
            }
            if (res == VK_ERROR_OUT_OF_DATE_KHR) {
                m_session->swapchain_dirty = true;
                return FrameRecorder {};
            }
            if (res == VK_ERROR_SURFACE_LOST_KHR) {
                m_profile->mark_surface_lost();
                return FrameRecorder {};
            }
            if (res == VK_ERROR_DEVICE_LOST) {
                m_profile->mark_device_lost();
                return FrameRecorder {};
            }
            if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
                m_session->last_error = res;
                return FrameRecorder {};
            }
            if (image_index >= image_count) {
                m_session->sync_needs_recovery = true;
                m_session->swapchain_dirty = true;
                return FrameRecorder {};
            }
            if (!m_profile->sync().wait_image_in_flight(image_index, slot, timeout_ns)) {
                // image_available 已被本次 acquire 安排 signal，必须标为需恢复
                m_session->sync_needs_recovery = true;
                m_session->swapchain_dirty = true;
                return FrameRecorder {};
            }

            ++m_session->active_recorders;
            const VkCommandBuffer cmd = m_profile->command_buffers().at(slot);
            return FrameRecorder(
                *m_profile,
                m_session,
                m_session->swapchain_generation,
                slot,
                image_index,
                cmd,
                res
            );
        }

        /// 向指定离屏 OffscreenTarget 同步录制并提交一帧（含 Device 归属检查、重入防护、异常安全与 token 失效）
        template<class DrawFn>
        inline bool render_offscreen(
            OffscreenTarget& target,
            f32 clear_r, f32 clear_g, f32 clear_b, f32 clear_a,
            DrawFn&& draw_fn,
            Reporter rep = Reporter::silent()
        ) {
            if (!valid() || !target.valid() || m_session->active_recorders > 0) {
                rep.report(ErrorAve::InvalidArgument, "Renderer::render_offscreen: invalid renderer/target or active recorder in progress");
                return false;
            }
            if (target.device() != nullptr && target.device() != &m_profile->device()) {
                rep.report(ErrorAve::InvalidArgument, "Renderer::render_offscreen: OffscreenTarget belongs to a different Device");
                return false;
            }

            struct ActiveGuard {
                std::shared_ptr<FrameSessionState> session;
                explicit ActiveGuard(std::shared_ptr<FrameSessionState> s) noexcept : session(std::move(s)) {
                    ++session->active_recorders;
                }
                ~ActiveGuard() noexcept {
                    if (session && session->active_recorders > 0) --session->active_recorders;
                }
            } guard(m_session);

            return m_profile->upload_context().submit_immediate([&](VkCommandBuffer cmd) {
                target.begin(cmd, clear_r, clear_g, clear_b, clear_a);
                bool token_alive = true;
                try {
                    OffscreenRecorder rec(cmd, target, &token_alive);
                    draw_fn(rec);
                } catch (...) {
                    token_alive = false;
                    target.end(cmd);
                    throw;
                }
                token_alive = false;
                target.end(cmd);
            }, rep);
        }

        /// 向 RenderProfile 内置离屏目标 `profile.offscreen_target()` 同步录制并提交一帧
        template<class DrawFn>
        inline bool render_offscreen(
            f32 clear_r, f32 clear_g, f32 clear_b, f32 clear_a,
            DrawFn&& draw_fn,
            Reporter rep = Reporter::silent()
        ) {
            if (!valid() || !m_profile->has_offscreen_target()) {
                rep.report(ErrorAve::InvalidArgument, "Renderer::render_offscreen: profile has no offscreen_target()");
                return false;
            }
            return render_offscreen(m_profile->offscreen_target(), clear_r, clear_g, clear_b, clear_a, std::forward<DrawFn>(draw_fn), rep);
        }

        inline VkResult wait_idle() const noexcept {
            if (valid()) return m_profile->device().wait_idle();
            return VK_SUCCESS;
        }

    private:
        RenderProfile* m_profile { nullptr };
        std::shared_ptr<FrameSessionState> m_session {};
    };

} // namespace ave0

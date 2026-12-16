#pragma once

#include <ave0/profile.h>
#include <ave0/render/buffer_slice.h>
#include <ave0/render/pass.h>

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>

namespace ave0 {

    /// 单帧录制上下文（不可拷贝，防重入，封装 Dynamic Rendering / Legacy RenderPass 自动切换、清屏、提交与呈现）
    class FrameRecorder {
    public:
        FrameRecorder() noexcept = default;
        FrameRecorder(
            RenderProfile& profile,
            u32 frame_slot,
            u32 image_index,
            VkCommandBuffer cmd,
            VkResult acquire_res,
            bool* active_flag = nullptr,
            bool* dirty_flag = nullptr,
            u32* current_frame = nullptr
        ) noexcept
            : m_profile(&profile)
            , m_frame_slot(frame_slot)
            , m_image_index(image_index)
            , m_cmd(cmd)
            , m_acquire_result(acquire_res)
            , m_result(acquire_res)
            , m_active_flag(active_flag)
            , m_dirty_flag(dirty_flag)
            , m_current_frame(current_frame) {}

        FrameRecorder(const FrameRecorder&) = delete;
        FrameRecorder& operator=(const FrameRecorder&) = delete;

        FrameRecorder(FrameRecorder&& other) noexcept
            : m_profile(std::exchange(other.m_profile, nullptr))
            , m_frame_slot(other.m_frame_slot)
            , m_image_index(other.m_image_index)
            , m_cmd(std::exchange(other.m_cmd, VK_NULL_HANDLE))
            , m_acquire_result(other.m_acquire_result)
            , m_result(other.m_result)
            , m_bound(std::exchange(other.m_bound, nullptr))
            , m_began(std::exchange(other.m_began, false))
            , m_ended(std::exchange(other.m_ended, true))
            , m_active_flag(std::exchange(other.m_active_flag, nullptr))
            , m_dirty_flag(std::exchange(other.m_dirty_flag, nullptr))
            , m_current_frame(std::exchange(other.m_current_frame, nullptr)) {}

        FrameRecorder& operator=(FrameRecorder&& other) noexcept {
            if (this != &other) {
                release_active();
                m_profile        = std::exchange(other.m_profile, nullptr);
                m_frame_slot     = other.m_frame_slot;
                m_image_index    = other.m_image_index;
                m_cmd            = std::exchange(other.m_cmd, VK_NULL_HANDLE);
                m_acquire_result = other.m_acquire_result;
                m_result         = other.m_result;
                m_bound          = std::exchange(other.m_bound, nullptr);
                m_began          = std::exchange(other.m_began, false);
                m_ended          = std::exchange(other.m_ended, true);
                m_active_flag    = std::exchange(other.m_active_flag, nullptr);
                m_dirty_flag     = std::exchange(other.m_dirty_flag, nullptr);
                m_current_frame  = std::exchange(other.m_current_frame, nullptr);
            }
            return *this;
        }

        ~FrameRecorder() { release_active(); }

        [[nodiscard]] inline bool valid() const noexcept {
            return m_profile != nullptr && !m_ended && (m_result == VK_SUCCESS || m_result == VK_SUBOPTIMAL_KHR);
        }
        [[nodiscard]] inline explicit operator bool() const noexcept { return valid(); }
        [[nodiscard]] inline u32 image_index() const noexcept { return m_image_index; }
        [[nodiscard]] inline u32 frame_slot() const noexcept { return m_frame_slot; }
        [[nodiscard]] inline VkCommandBuffer cmd() const noexcept { return m_cmd; }
        [[nodiscard]] inline VkResult acquire_result() const noexcept { return m_acquire_result; }
        [[nodiscard]] inline VkResult result() const noexcept {
            if (m_result == VK_SUCCESS && m_acquire_result == VK_SUBOPTIMAL_KHR) {
                return VK_SUBOPTIMAL_KHR;
            }
            return m_result;
        }
        [[nodiscard]] inline bool is_recording() const noexcept { return m_began; }

        /// 开启主渲染作用域（防重入），并允许在进入主 Pass 之前通过 pre_pass(cmd) 录制阴影 / Compute Pass
        template<class PrePassFn>
        void begin(f32 r, f32 g, f32 b, f32 a, PrePassFn&& pre_pass) {
            if (!valid() || m_began) return;
            if (vkResetCommandBuffer(m_cmd, 0) != VK_SUCCESS) {
                m_result = VK_ERROR_UNKNOWN;
                return;
            }
            VkCommandBufferBeginInfo bi {};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (vkBeginCommandBuffer(m_cmd, &bi) != VK_SUCCESS) {
                m_result = VK_ERROR_UNKNOWN;
                return;
            }

            pre_pass(m_cmd);

            const auto& dev = m_profile->device();
            const auto& sw  = m_profile->swapchain();
            const VkExtent2D ext = sw.extent();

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
                if (m_profile->depth_image().valid()) {
                    const VkImageAspectFlags depth_aspect = m_profile->depth_image().aspect();
                    UploadContext::cmd_image_barrier(
                        m_cmd,
                        m_profile->depth_image().handle(),
                        VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                        0,
                        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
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
                const bool has_depth = m_profile->depth_image().valid();
                const bool has_stencil = has_depth && format_has_stencil(m_profile->depth_image().format());
                if (has_depth) {
                    depth_att.sType                   = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                    depth_att.imageView               = m_profile->depth_image().view();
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
                rpbi.clearValueCount = m_profile->depth_image().valid() ? 2u : 1u;
                rpbi.pClearValues    = clears.data();
                vkCmdBeginRenderPass(m_cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            }

            VkViewport vp { 0.0f, 0.0f, static_cast<f32>(ext.width), static_cast<f32>(ext.height), 0.0f, 1.0f };
            VkRect2D sc { { 0, 0 }, ext };
            vkCmdSetViewport(m_cmd, 0, 1, &vp);
            vkCmdSetScissor(m_cmd, 0, 1, &sc);
            m_began = true;
        }

        void begin(f32 r = 0.0f, f32 g = 0.0f, f32 b = 0.0f, f32 a = 1.0f) {
            begin(r, g, b, a, [](VkCommandBuffer) {});
        }

        inline void bind_pipeline(const GraphicsPass& pass) noexcept {
            m_bound = &pass;
            pass.bind(m_cmd);
        }

        inline void bind_descriptor_set(u32 set_idx, VkDescriptorSet set) noexcept {
            if (m_bound) m_bound->bind_descriptor_set(m_cmd, set, set_idx);
        }

        template<class PushT>
        inline void push_constant(const PushT& value, VkShaderStageFlags stages = 0) noexcept {
            if (m_bound) m_bound->push_constant(m_cmd, value, stages);
        }

        inline void bind_vertex_buffer(const BufferSlice& slice, u32 binding = 0) noexcept {
            const VkBuffer b = slice.buffer;
            const VkDeviceSize off = slice.offset;
            vkCmdBindVertexBuffers(m_cmd, binding, 1, &b, &off);
        }

        template<class IndexT = u32>
        inline void bind_index_buffer(const BufferSlice& slice) noexcept {
            static_assert(sizeof(IndexT) == 2 || sizeof(IndexT) == 4, "IndexT must be u16 or u32");
            constexpr VkIndexType idx_type = (sizeof(IndexT) == 2) ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
            vkCmdBindIndexBuffer(m_cmd, slice.buffer, slice.offset, idx_type);
        }

        inline void draw(u32 vertex_count, u32 instance_count = 1, u32 first_vertex = 0, u32 first_instance = 0) noexcept {
            if (!m_began) return;
            vkCmdDraw(m_cmd, vertex_count, instance_count, first_vertex, first_instance);
        }

        inline void draw_indexed(u32 index_count, u32 instance_count = 1, u32 first_index = 0, i32 vertex_offset = 0, u32 first_instance = 0) noexcept {
            if (!m_began) return;
            vkCmdDrawIndexed(m_cmd, index_count, instance_count, first_index, vertex_offset, first_instance);
        }

        void end() {
            if (!m_began || !m_profile) return;
            m_began = false;
            m_ended = true;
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

            if (vkEndCommandBuffer(m_cmd) != VK_SUCCESS) {
                m_result = VK_ERROR_UNKNOWN;
                release_active();
                return;
            }

            const auto& sync = m_profile->sync().frame(m_frame_slot);
            const VkSemaphore render_finished_sem = m_profile->sync().render_finished(m_image_index);
            if (!m_profile->sync().reset_frame(m_frame_slot)) {
                m_result = VK_ERROR_UNKNOWN;
                release_active();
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
                release_active();
                return;
            }

            const VkSwapchainKHR swap_handle = sw.handle();
            VkPresentInfoKHR pi {};
            pi.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
            pi.waitSemaphoreCount = 1;
            pi.pWaitSemaphores    = &render_finished_sem;
            pi.swapchainCount     = 1;
            pi.pSwapchains        = &swap_handle;
            pi.pImageIndices      = &m_image_index;
            m_result = vkQueuePresentKHR(dev.present_queue(), &pi);
            if (m_dirty_flag &&
                (m_result == VK_ERROR_OUT_OF_DATE_KHR ||
                 m_result == VK_SUBOPTIMAL_KHR ||
                 m_acquire_result == VK_SUBOPTIMAL_KHR)) {
                *m_dirty_flag = true;
            }
            if (m_current_frame && m_profile->sync().frame_count() > 0) {
                *m_current_frame = (m_frame_slot + 1) % m_profile->sync().frame_count();
            }
            release_active();
        }

    private:
        inline void release_active() noexcept {
            if (m_active_flag) {
                *m_active_flag = false;
                m_active_flag = nullptr;
            }
            m_dirty_flag = nullptr;
            m_current_frame = nullptr;
        }

        RenderProfile* m_profile { nullptr };
        u32 m_frame_slot { 0 };
        u32 m_image_index { 0 };
        VkCommandBuffer m_cmd { VK_NULL_HANDLE };
        VkResult m_acquire_result { VK_ERROR_UNKNOWN };
        VkResult m_result { VK_ERROR_UNKNOWN };
        const GraphicsPass* m_bound { nullptr };
        bool m_began { false };
        bool m_ended { false };
        bool* m_active_flag { nullptr };
        bool* m_dirty_flag { nullptr };
        u32* m_current_frame { nullptr };
    };

    /// 离屏渲染录制器（接口与 FrameRecorder 保持一致，供 Renderer::render_offscreen 录制到 RenderTarget）
    class OffscreenRecorder {
    public:
        explicit OffscreenRecorder(VkCommandBuffer cmd, RenderTarget& target) noexcept
            : m_cmd(cmd), m_target(&target) {}

        [[nodiscard]] inline bool valid() const noexcept { return m_cmd != VK_NULL_HANDLE && m_target != nullptr; }
        [[nodiscard]] inline VkCommandBuffer cmd() const noexcept { return m_cmd; }
        [[nodiscard]] inline RenderTarget& target() noexcept { return *m_target; }
        [[nodiscard]] inline const RenderTarget& target() const noexcept { return *m_target; }

        inline void bind_pipeline(const GraphicsPass& pass) noexcept {
            if (!valid()) return;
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
        RenderTarget* m_target { nullptr };
        const GraphicsPass* m_bound { nullptr };
    };

    /// 高层帧循环驱动器：包装 RenderProfile，提供 acquire_frame()（窗口）、render_offscreen()（离屏）与 wait_idle()
    class Renderer {
    public:
        Renderer() noexcept = default;
        explicit Renderer(RenderProfile& profile) noexcept : m_profile(&profile) {}

        inline void bind(RenderProfile& profile) noexcept {
            m_profile = &profile;
            m_current_frame = 0;
            m_swapchain_dirty = false;
        }

        [[nodiscard]] inline bool valid() const noexcept {
            return m_profile != nullptr && m_profile->valid();
        }
        [[nodiscard]] inline RenderProfile& profile() noexcept { return *m_profile; }
        [[nodiscard]] inline const RenderProfile& profile() const noexcept { return *m_profile; }

        inline void mark_swapchain_dirty() noexcept { m_swapchain_dirty = true; }
        [[nodiscard]] inline bool swapchain_dirty() const noexcept { return m_swapchain_dirty; }

        /// 立即重建 Swapchain 及其下游依赖（适合在 AfterWindowFramebufferResizeEvent 回调中直接调用）
        inline bool recreate_swapchain(WindowExtent extent, Reporter rep = Reporter::silent()) {
            if (!valid() || extent.empty() || m_active_frame) return false;
            if (!m_profile->recreate_swapchain(extent, rep)) {
                return false;
            }
            m_swapchain_dirty = false;
            m_current_frame = 0;
            return true;
        }

        /// 从当前绑定窗口自动读取帧缓冲尺寸并立即重建 Swapchain
        inline bool recreate_swapchain(Reporter rep = Reporter::silent()) {
            if (!valid() || m_profile->spec().window == nullptr) return false;
            return recreate_swapchain(m_profile->spec().window->framebuffer_size(), rep);
        }

        /// 延迟标脏模式的便捷重建入口（内部直接复用 recreate_swapchain，无重复逻辑）
        inline bool recreate_if_dirty(WindowExtent extent, Reporter rep = Reporter::silent()) {
            if (!m_swapchain_dirty) return false;
            return recreate_swapchain(extent, rep);
        }

        [[nodiscard]] inline FrameRecorder acquire_frame() {
            if (!valid() || m_profile->headless() || m_active_frame) {
                return FrameRecorder {};
            }
            const u32 slot = m_current_frame % m_profile->sync().frame_count();
            if (!m_profile->sync().wait_frame(slot)) {
                return FrameRecorder {};
            }
            const auto& sync = m_profile->sync().frame(slot);
            u32 image_index = 0;
            const VkResult res = vkAcquireNextImageKHR(
                m_profile->device().handle(),
                m_profile->swapchain().handle(),
                UINT64_MAX,
                sync.image_available,
                VK_NULL_HANDLE,
                &image_index
            );
            if (res == VK_ERROR_OUT_OF_DATE_KHR) {
                m_swapchain_dirty = true;
                return FrameRecorder {};
            }
            if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
                return FrameRecorder {};
            }
            if (!m_profile->sync().wait_image_in_flight(image_index, slot)) {
                return FrameRecorder {};
            }
            m_active_frame = true;
            const VkCommandBuffer cmd = m_profile->command_buffers().at(slot);
            return FrameRecorder(*m_profile, slot, image_index, cmd, res, &m_active_frame, &m_swapchain_dirty, &m_current_frame);
        }

        /// 向指定离屏 RenderTarget 同步录制并提交一帧（提交完成即可直接采样或 readback_image 回读）
        template<class DrawFn>
        inline bool render_offscreen(
            RenderTarget& target,
            f32 clear_r, f32 clear_g, f32 clear_b, f32 clear_a,
            DrawFn&& draw_fn,
            Reporter rep = Reporter::silent()
        ) {
            if (!valid() || !target.valid() || m_active_frame) {
                rep.report(ErrorAve::InvalidArgument, "Renderer::render_offscreen: invalid renderer or target");
                return false;
            }
            return m_profile->upload_context().submit_immediate([&](VkCommandBuffer cmd) {
                target.begin(cmd, clear_r, clear_g, clear_b, clear_a);
                OffscreenRecorder rec(cmd, target);
                draw_fn(rec);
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

        inline void wait_idle() const noexcept {
            if (valid()) m_profile->device().wait_idle();
        }

    private:
        RenderProfile* m_profile { nullptr };
        u32 m_current_frame { 0 };
        bool m_swapchain_dirty { false };
        bool m_active_frame { false };
    };

} // namespace ave0

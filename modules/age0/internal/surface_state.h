#pragma once

#include "context_state.h"

#include <age0/event.h>
#include <age0/internal/callback_list.h>
#include <age0/input.h>
#include <age0/render_image.h>
#include <age0/render_surface.h>
#include <age0/text.h>

#include <ave0/window.h>

#include <array>
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

namespace age0::internal {

    struct RenderTargetState;

    struct TextState {
        std::shared_ptr<ContextState> ctx {};
        ave0::Text text {};
        ave0::TextStyle style {};
        vec3 pos_3d { 0.0f, 0.0f, 0.0f };
        mat4 model { 1.0f };
        bool has_custom_model { false };
    };

    struct ListenerEntry {
        ListenerId id { 0 };
        i32 order { 0 };
        std::function<void(void*)> fn {};
    };

    // 资源归属提交的帧槽，即使 RenderTarget 被替换也保持到 fence 完成。
    struct FrameResources {
        std::vector<std::shared_ptr<const void>> retained;
        struct Binding {
            VkDescriptorSet source;
            std::shared_ptr<const TextureRecord> texture;
            VkDescriptorSet set;
        };
        std::vector<Binding> bindings;
        std::vector<ave0::DescriptorPool> pools;

        VkDescriptorSet textured_set(ContextState&, VkDescriptorSet, VkDescriptorSetLayout,
                                     std::shared_ptr<const TextureRecord>, Reporter);
        void recycle() {
            bindings.clear();
            retained.clear();
            for (auto& pool : pools) {
                if (!pool.reset()) {
                    pools.clear();
                    break;
                }
            }
        }
    };

    struct RenderSurfaceState {
        // 声明顺序决定逆序析构顺序：ctx 最后销毁，window 在 surface 之后销毁
        std::shared_ptr<ContextState> ctx {};
        std::array<FrameResources, age0_default_frames_in_flight> resources;
        RenderSurfaceCreateInfo config {};
        std::unique_ptr<ave0::WindowBase> window {};
        ave0::Surface surface {};
        ave0::Swapchain swapchain {};
        std::vector<ave0::Image> depth_images {};
        ave0::RenderPass legacy_render_pass {};
        std::vector<ave0::Framebuffer> legacy_framebuffers {};
        ave0::SyncObjects sync {};
        ave0::CommandPool cmd_pool {};
        std::vector<VkCommandBuffer> frame_cmds {};

        Input input {};
        std::deque<Event> event_queue {};
        ListenerId next_listener_id { 0 };
        std::array<CallbackList<ListenerEntry>, age0_event_type_count> listeners {};

        Extent2D logical_size {};
        u32 current_frame { 0 };
        bool swapchain_dirty { false };
        bool resize_vetoed { false };
        bool suspended { false };
        bool sync_needs_recovery { false };
        bool headless { false };
        std::atomic<RenderTargetState*> active_recorder { nullptr };

        RenderSurfaceState() = default;
        RenderSurfaceState(const RenderSurfaceState&) = delete;
        RenderSurfaceState& operator=(const RenderSurfaceState&) = delete;

        ~RenderSurfaceState() noexcept {
            if (ctx && ctx->device.valid()) {
                try {
                    std::lock_guard lock(ctx->queue_mutex);
                    (void)ctx->device.wait_idle();
                } catch (...) {
                }
            }
        }

        [[nodiscard]] bool try_acquire_recorder(RenderTargetState* owner) noexcept {
            RenderTargetState* expected = nullptr;
            return active_recorder.compare_exchange_strong(
                expected, owner, std::memory_order_acq_rel, std::memory_order_acquire
            );
        }

        void release_recorder(RenderTargetState* owner) noexcept {
            RenderTargetState* expected = owner;
            (void)active_recorder.compare_exchange_strong(
                expected, nullptr, std::memory_order_release, std::memory_order_relaxed
            );
        }

        bool recreate_swapchain(Reporter rep, RenderTargetState* caller = nullptr);
        void wire_window_events();

        template<SurfaceEvent E>
        void dispatch_and_queue(E& ev) {
            if constexpr (std::is_same_v<E, EventKey>) {
                input.on_event(ev);
            } else if constexpr (std::is_same_v<E, EventMouseButton>) {
                input.on_event(ev);
            } else if constexpr (std::is_same_v<E, EventMouseMoved>) {
                input.on_event(ev);
            } else if constexpr (std::is_same_v<E, EventMouseScrolled>) {
                input.on_event(ev);
            } else if constexpr (std::is_same_v<E, EventTouch>) {
                input.on_event(ev);
            } else if constexpr (std::is_same_v<E, EventFocusChanged>) {
                if (!ev.focused) {
                    input.clear_all();
                }
            }

            const auto idx = static_cast<usize>(E::type);
            if (auto snapshot = listeners[idx].snapshot()) {
                for (const auto& entry : *snapshot) {
                    entry->fn(&ev);
                    if (ev.handled) break;
                }
            }

            if (!ev.handled) {
                event_queue.emplace_back(ev);
            }
        }

        template<SurfaceEvent E>
        void dispatch_and_queue(E&& ev) {
            dispatch_and_queue(ev);
        }
    };

    struct RenderImageState {
        std::shared_ptr<ContextState> ctx {};
        FrameResources resources;
        RenderImageCreateInfo config {};
        ave0::OffscreenTarget target {};
        ave0::CommandPool cmd_pool {};
        VkCommandBuffer cmd { VK_NULL_HANDLE };
        VkFence fence { VK_NULL_HANDLE };
        bool fence_pending { false };
        bool fence_needs_recreate { false };
        bool has_valid_content { false };
        bool device_lost { false };
        std::atomic<RenderTargetState*> active_recorder { nullptr };

        RenderImageState() = default;
        RenderImageState(const RenderImageState&) = delete;
        RenderImageState& operator=(const RenderImageState&) = delete;

        ~RenderImageState() noexcept {
            if (ctx && ctx->device.valid()) {
                try {
                    std::lock_guard lock(ctx->queue_mutex);
                    (void)ctx->device.wait_idle();
                } catch (...) {
                }
                if (fence != VK_NULL_HANDLE) {
                    vkDestroyFence(ctx->device.handle(), fence, nullptr);
                    fence = VK_NULL_HANDLE;
                }
            }
        }

        [[nodiscard]] bool try_acquire_recorder(RenderTargetState* owner) noexcept {
            RenderTargetState* expected = nullptr;
            return active_recorder.compare_exchange_strong(
                expected, owner, std::memory_order_acq_rel, std::memory_order_acquire
            );
        }

        void release_recorder(RenderTargetState* owner) noexcept {
            RenderTargetState* expected = owner;
            (void)active_recorder.compare_exchange_strong(
                expected, nullptr, std::memory_order_release, std::memory_order_relaxed
            );
        }
    };

} // namespace age0::internal

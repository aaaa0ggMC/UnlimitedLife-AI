#include "internal/state_access.h"
#include "internal/surface_state.h"

#if defined(__ANDROID__)
#include <android/input.h>
#else
#include <GLFW/glfw3.h>
#endif

#include <algorithm>
#include <array>
#include <meta>
#include <type_traits>

namespace age0 {

namespace internal {

namespace {

    template<class EnumA, class EnumB>
    consteval bool verify_enum_value_parity() {
        return []() consteval {
            try {
                const auto a_list = std::meta::enumerators_of(^^EnumA);
                const auto b_list = std::meta::enumerators_of(^^EnumB);
                if (a_list.size() != b_list.size()) return false;
                for (std::size_t i = 0; i < a_list.size(); ++i) {
                    if (std::meta::identifier_of(a_list[i]) != std::meta::identifier_of(b_list[i])) {
                        return false;
                    }
                    const auto va = static_cast<std::int64_t>(std::meta::extract<EnumA>(a_list[i]));
                    const auto vb = static_cast<std::int64_t>(std::meta::extract<EnumB>(b_list[i]));
                    if (va != vb) return false;
                }
                return true;
            } catch (const std::meta::exception&) {
                return false;
            }
        }();
    }

    static_assert(verify_enum_value_parity<ave0::KeyCode, Key>(),
        "age0::Key must stay in exact 1:1 name+value parity with ave0::KeyCode");
    static_assert(verify_enum_value_parity<ave0::MouseButton, MouseButton>(),
        "age0::MouseButton must stay in exact 1:1 name+value parity with ave0::MouseButton");
    static_assert(verify_enum_value_parity<ave0::KeyModifier, KeyMod>(),
        "age0::KeyMod must stay in exact 1:1 name+value parity with ave0::KeyModifier");

    Key translate_key(ave0::KeyCode k) noexcept {
        return static_cast<Key>(static_cast<u16>(k));
    }

    MouseButton translate_mouse_button(ave0::MouseButton b) noexcept {
        return static_cast<MouseButton>(static_cast<u8>(b));
    }

    KeyMod translate_mods(ave0::KeyModifier m) noexcept {
        return static_cast<KeyMod>(static_cast<u8>(m));
    }

    bool create_depth_and_legacy_pass(
        RenderSurfaceState& st,
        Reporter rep
    ) {
        const auto& dev = st.ctx->device;
        const auto& sw  = st.swapchain;
        const auto ext  = sw.extent();
        const u32 img_count = static_cast<u32>(sw.images().size());

        st.depth_images.clear();
        st.legacy_framebuffers.clear();
        st.legacy_render_pass.destroy();

        VkFormat depth_fmt = VK_FORMAT_UNDEFINED;
        if (st.config.enable_depth) {
            constexpr std::array<VkFormat, 3> candidates {
                VK_FORMAT_D32_SFLOAT,
                VK_FORMAT_D32_SFLOAT_S8_UINT,
                VK_FORMAT_D24_UNORM_S8_UINT
            };
            const auto found = dev.physical_device().find_supported_format(
                candidates,
                VK_IMAGE_TILING_OPTIMAL,
                VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT
            );
            if (!found.has_value()) {
                rep.report(ErrorAge::SwapchainFailed, "No supported depth format found for RenderSurface");
                return false;
            }
            depth_fmt = *found;
            st.depth_images.resize(img_count);
            for (u32 i = 0; i < img_count; ++i) {
                ave0::ImageCreateInfo ici {};
                ici.width  = ext.width;
                ici.height = ext.height;
                ici.format = static_cast<ave0::Format>(depth_fmt);
                ici.usage  = ave0::ImageUsage::DepthStencilAttachment;
                ici.aspect = ave0::format_has_stencil(depth_fmt)
                    ? (ave0::ImageAspect::Depth | ave0::ImageAspect::Stencil)
                    : ave0::ImageAspect::Depth;
                if (!st.depth_images[i].create(dev, ici, rep)) {
                    rep.report(ErrorAge::SwapchainFailed, "Failed to create depth image for RenderSurface");
                    return false;
                }
            }
        }

        if (!dev.using_dynamic_rendering()) {
            ave0::RenderPassCreateInfo rpci {};
            rpci.color_format       = sw.format();
            rpci.final_color_layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            if (st.config.enable_depth) {
                rpci.depth_format = depth_fmt;
            }
            if (!st.legacy_render_pass.create(dev, rpci, rep)) {
                rep.report(ErrorAge::SwapchainFailed, "Failed to create legacy render pass for RenderSurface");
                return false;
            }

            st.legacy_framebuffers.resize(img_count);
            for (u32 i = 0; i < img_count; ++i) {
                std::vector<VkImageView> views;
                views.push_back(sw.views()[i].handle());
                if (st.config.enable_depth) {
                    views.push_back(st.depth_images[i].view());
                }
                if (!st.legacy_framebuffers[i].create(dev, st.legacy_render_pass.handle(), views, ext, 1, rep)) {
                    rep.report(ErrorAge::SwapchainFailed, "Failed to create legacy framebuffer for RenderSurface");
                    return false;
                }
            }
        }

        return true;
    }

} // namespace

bool RenderSurfaceState::recreate_swapchain(Reporter rep, RenderTargetState* caller) {
    if (headless) {
        swapchain_dirty = false;
        suspended = false;
        return true;
    }
    if (const auto* rec = active_recorder.load(std::memory_order_acquire); rec != nullptr && rec != caller) {
        rep.report(ErrorAge::SwapchainFailed, "RenderSurfaceState::recreate_swapchain called while another RenderTarget is recording");
        return false;
    }
    if (!ctx || !ctx->device.valid() || !window || !surface.valid()) {
        rep.report(ErrorAge::SwapchainFailed, "RenderSurfaceState::recreate_swapchain called on uninitialized surface");
        return false;
    }

    const auto fb = window->framebuffer_size();
    if (fb.empty()) {
        suspended = true;
        swapchain_dirty = true;
        return true;
    }

    {
        std::lock_guard lock(ctx->queue_mutex);
        (void)ctx->device.wait_idle();
    }

    bool old_retired = false;
    ave0::SwapchainCreateInfo sci {};
    sci.desired_extent = fb.to_vk();
    sci.policy.preferred_present_mode = to_vk_present_mode(config.present_mode);
    sci.old_swapchain = swapchain.handle();
    sci.out_old_retired = &old_retired;

    ave0::Swapchain next_sw {};
    if (!next_sw.create(ctx->device, surface, sci, rep)) {
        if (old_retired) {
            // Vulkan 规范：oldSwapchain 传入 vkCreateSwapchainKHR 后即已退休，不可继续复用或再次作为 oldSwapchain
            legacy_framebuffers.clear();
            legacy_render_pass.destroy();
            depth_images.clear();
            swapchain.destroy();
            swapchain_dirty = true;
            sync_needs_recovery = true;
        }
        rep.report(ErrorAge::SwapchainFailed, "Failed to create/recreate swapchain");
        return false;
    }

    // 销毁依赖旧 Swapchain 的旧资源再提交新 Swapchain
    legacy_framebuffers.clear();
    legacy_render_pass.destroy();
    depth_images.clear();
    swapchain = std::move(next_sw);

    if (!create_depth_and_legacy_pass(*this, rep)) {
        swapchain_dirty = true;
        sync_needs_recovery = true;
        return false;
    }

    const u32 img_count = static_cast<u32>(swapchain.images().size());
    if (!sync.valid() || sync_needs_recovery) {
        sync.destroy();
        if (!sync.create(ctx->device, age0_default_frames_in_flight, img_count, rep)) {
            rep.report(ErrorAge::SwapchainFailed, "Failed to create frame sync objects");
            return false;
        }
        current_frame = 0;
        sync_needs_recovery = false;
    } else if (sync.image_semaphore_count() != img_count) {
        if (!sync.resize_swapchain_images(img_count, rep)) {
            rep.report(ErrorAge::SwapchainFailed, "Failed to resize swapchain image semaphores");
            return false;
        }
    }

    if (!cmd_pool.valid()) {
        const auto graphics_family = ctx->physical_device.info().indices.graphics.value_or(0);
        if (!cmd_pool.create(ctx->device, ave0::CommandPoolCreateInfo { .queue_family_index = graphics_family }, rep)) {
            rep.report(ErrorAge::SwapchainFailed, "Failed to create surface command pool");
            return false;
        }
        frame_cmds = cmd_pool.allocate(age0_default_frames_in_flight, VK_COMMAND_BUFFER_LEVEL_PRIMARY, rep);
        if (frame_cmds.size() != age0_default_frames_in_flight) {
            rep.report(ErrorAge::SwapchainFailed, "Failed to allocate surface frame command buffers");
            return false;
        }
    }

    suspended = false;
    swapchain_dirty = false;
    return true;
}

void RenderSurfaceState::wire_window_events() {
    if (!window) return;

    window->on<ave0::WindowCloseEvent>([this](ave0::WindowCloseEvent&) {
        dispatch_and_queue(EventClosed {});
    });

    window->on<ave0::WindowResizeEvent>([this](ave0::WindowResizeEvent& ev) {
        logical_size = Extent2D { ev.width, ev.height };
        dispatch_and_queue(EventResized { .width = ev.width, .height = ev.height });
    });

    window->on<ave0::WindowFramebufferResizeEvent>([this](ave0::WindowFramebufferResizeEvent& ev) {
        EventFramebufferResizing age_ev { .width = ev.width, .height = ev.height, .allow_resize = true };
        dispatch_and_queue(age_ev);
        if (age_ev.allow_resize) {
            resize_vetoed = false;
            swapchain_dirty = true;
            if (ev.width == 0 || ev.height == 0) {
                suspended = true;
            }
        } else {
            resize_vetoed = true;
        }
    });

    window->on<ave0::AfterWindowFramebufferResizeEvent>([this](ave0::AfterWindowFramebufferResizeEvent&) {
        if (!resize_vetoed) {
            swapchain_dirty = true;
        }
    });

    window->on<ave0::WindowFocusEvent>([this](ave0::WindowFocusEvent& ev) {
        dispatch_and_queue(EventFocusChanged { .focused = ev.focused });
    });

    window->on<ave0::KeyEvent>([this](ave0::KeyEvent& ev) {
        dispatch_and_queue(EventKey {
            .key      = translate_key(ev.key),
            .scancode = ev.scancode,
            .pressed  = ev.pressed,
            .repeat   = ev.repeat,
            .mods     = translate_mods(ev.mods)
        });
    });

    window->on<ave0::CharEvent>([this](ave0::CharEvent& ev) {
        dispatch_and_queue(EventTextEntered {
            .codepoint = static_cast<char32_t>(ev.codepoint)
        });
    });

    window->on<ave0::MouseButtonEvent>([this](ave0::MouseButtonEvent& ev) {
        dispatch_and_queue(EventMouseButton {
            .button  = translate_mouse_button(ev.button),
            .pressed = ev.pressed,
            .mods    = translate_mods(ev.mods)
        });
    });

    window->on<ave0::MouseMoveEvent>([this](ave0::MouseMoveEvent& ev) {
        dispatch_and_queue(EventMouseMoved { .x = ev.x, .y = ev.y });
    });

    window->on<ave0::MouseScrollEvent>([this](ave0::MouseScrollEvent& ev) {
        dispatch_and_queue(EventMouseScrolled { .dx = ev.dx, .dy = ev.dy });
    });
}

} // namespace internal

RenderSurface::~RenderSurface() {
    destroy();
}

RenderSurface::RenderSurface(RenderSurface&& other) noexcept = default;
RenderSurface& RenderSurface::operator=(RenderSurface&& other) noexcept = default;

bool RenderSurface::create(Context& ctx, const RenderSurfaceCreateInfo& info, Reporter rep) {
    if (!ctx.valid()) {
        rep.report(ErrorAge::NotInitialized, "RenderSurface::create requires a valid age0::Context");
        return false;
    }

    destroy();

    auto st = std::make_shared<internal::RenderSurfaceState>();
    st->ctx = internal::StateAccess::get(ctx);
    st->config = info;
    st->logical_size = Extent2D { info.width, info.height };
    st->headless = info.headless || st->ctx->config.headless;

    if (st->headless) {
        st->window = std::make_unique<ave0::HeadlessWindow>(info.width, info.height);
        st->wire_window_events();
        m_state = std::move(st);
        return true;
    }

#if defined(__ANDROID__)
    auto android_win = std::make_unique<ave0::AndroidWindow>();
    void* nw = info.native_window;
    if (!nw) nw = st->ctx->config.native_window;
    if (!nw) nw = android_native_window();
    if (!android_win->attach(static_cast<ANativeWindow*>(nw), rep)) {
        rep.report(
            ErrorAge::WindowCreateFailed,
            "Android RenderSurface requires ANativeWindow* via RenderSurfaceCreateInfo::native_window, ContextCreateInfo::native_window, or age0::set_android_native_window()"
        );
        return false;
    }
    const auto fb_ext = android_win->framebuffer_size();
    st->logical_size = Extent2D { fb_ext.width, fb_ext.height };
    st->window = std::move(android_win);
#else
    auto glfw_win = std::make_unique<ave0::GlfwWindow>();
    ave0::CreateWindowInfo wci {};
    wci.ctx                = &st->ctx->ave_ctx;
    wci.title              = info.title;
    wci.width              = info.width;
    wci.height             = info.height;
    wci.style              = internal::to_ave_window_style(info.style);
    wci.cursor_mode        = internal::to_ave_cursor_mode(info.cursor_mode);
    wci.resize_debounce_ms = info.resize_debounce_ms;
    if (!glfw_win->create(wci, rep)) {
        rep.report(ErrorAge::WindowCreateFailed, "Failed to create desktop window '{}'", info.title);
        return false;
    }
    st->window = std::move(glfw_win);
#endif

    st->wire_window_events();

    const auto req_exts = st->window->required_instance_extensions();
    if (!st->ctx->ensure_instance(req_exts, rep)) {
        return false;
    }

    if (!st->surface.create(st->ctx->instance, *st->window, rep)) {
        rep.report(ErrorAge::SurfaceCreateFailed, "Failed to create presentation surface");
        return false;
    }

    if (!st->ctx->ensure_device(&st->surface, rep)) {
        return false;
    }

    if (!st->recreate_swapchain(rep)) {
        return false;
    }

    m_state = std::move(st);
    return true;
}

void RenderSurface::destroy() noexcept {
    m_state.reset();
}

bool RenderSurface::valid() const noexcept {
    return m_state && m_state->window && m_state->window->valid();
}

bool RenderSurface::is_open() const noexcept {
    return valid() && !m_state->window->should_close();
}

void RenderSurface::close() noexcept {
    if (m_state && m_state->window) {
        m_state->window->request_close();
    }
}

bool RenderSurface::is_headless() const noexcept {
    return m_state && m_state->headless;
}

Extent2D RenderSurface::size() const noexcept {
    if (!m_state) return {};
    return m_state->logical_size;
}

Extent2D RenderSurface::framebuffer_size() const noexcept {
    if (!m_state || !m_state->window) return {};
    const auto ext = m_state->window->framebuffer_size();
    return Extent2D { ext.width, ext.height };
}

void RenderSurface::set_title(std::string_view title) {
    if (!m_state) return;
    m_state->config.title.assign(title.data(), title.size());
#if !defined(__ANDROID__)
    if (!m_state->headless && m_state->window) {
        if (auto* handle = static_cast<GLFWwindow*>(m_state->window->native_handle())) {
            glfwSetWindowTitle(handle, m_state->config.title.c_str());
        }
    }
#endif
}

void RenderSurface::set_cursor_mode(CursorMode mode) noexcept {
    if (!m_state) return;
    m_state->config.cursor_mode = mode;
    if (m_state->window) {
        m_state->window->set_cursor_mode(internal::to_ave_cursor_mode(mode));
    }
    m_state->input.reset_mouse_tracking();
}

CursorMode RenderSurface::cursor_mode() const noexcept {
    return m_state ? m_state->config.cursor_mode : CursorMode::Normal;
}

void RenderSurface::set_present_mode(PresentMode mode) noexcept {
    if (!m_state) return;
    if (m_state->config.present_mode != mode) {
        m_state->config.present_mode = mode;
        m_state->swapchain_dirty = true;
    }
}

PresentMode RenderSurface::present_mode() const noexcept {
    return m_state ? m_state->config.present_mode : PresentMode::VSync;
}

bool RenderSurface::rebind_native_window(void* native_window, Reporter rep) {
    if (!m_state) {
        rep.report(ErrorAge::NotInitialized, "RenderSurface::rebind_native_window called on invalid surface");
        return false;
    }
#if defined(__ANDROID__)
    if (m_state->headless) return true;
    if (m_state->ctx && m_state->ctx->device.valid()) {
        std::lock_guard lock(m_state->ctx->queue_mutex);
        (void)m_state->ctx->device.wait_idle();
    }
    m_state->legacy_framebuffers.clear();
    m_state->legacy_render_pass.destroy();
    m_state->depth_images.clear();
    m_state->swapchain.destroy();
    m_state->surface.destroy();

    auto* android_win = static_cast<ave0::AndroidWindow*>(m_state->window.get());
    if (!native_window) {
        android_win->detach();
        m_state->suspended = true;
        return true;
    }
    if (!android_win->attach(static_cast<ANativeWindow*>(native_window), rep)) {
        return false;
    }
    const auto fb_ext = android_win->framebuffer_size();
    m_state->logical_size = Extent2D { fb_ext.width, fb_ext.height };
    if (!m_state->surface.create(m_state->ctx->instance, *m_state->window, rep)) {
        rep.report(ErrorAge::SurfaceCreateFailed, "Failed to recreate Android presentation surface");
        return false;
    }
    m_state->sync_needs_recovery = true;
    return m_state->recreate_swapchain(rep);
#else
    (void)native_window;
    (void)rep;
    return true;
#endif
}

bool RenderSurface::handle_android_input_event(const void* a_input_event) {
#if defined(__ANDROID__)
    if (!m_state || !a_input_event) return false;
    const auto* ev = static_cast<const AInputEvent*>(a_input_event);
    if (AInputEvent_getType(ev) != AINPUT_EVENT_TYPE_MOTION) {
        return false;
    }

    const int32_t action = AMotionEvent_getAction(ev);
    const int32_t masked = action & AMOTION_EVENT_ACTION_MASK;
    const size_t count = AMotionEvent_getPointerCount(ev);

    auto emit_pointer = [&](size_t idx, TouchPhase phase) {
        EventTouch te {
            .pointer_id = static_cast<i64>(AMotionEvent_getPointerId(ev, idx)),
            .phase      = phase,
            .x          = static_cast<f64>(AMotionEvent_getX(ev, idx)),
            .y          = static_cast<f64>(AMotionEvent_getY(ev, idx)),
            .pressure   = AMotionEvent_getPressure(ev, idx)
        };
        m_state->dispatch_and_queue(te);
    };

    switch (masked) {
    case AMOTION_EVENT_ACTION_DOWN:
    case AMOTION_EVENT_ACTION_POINTER_DOWN: {
        const size_t idx = static_cast<size_t>((action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
        if (idx < count) emit_pointer(idx, TouchPhase::Began);
        return true;
    }
    case AMOTION_EVENT_ACTION_MOVE: {
        for (size_t i = 0; i < count; ++i) {
            emit_pointer(i, TouchPhase::Moved);
        }
        return true;
    }
    case AMOTION_EVENT_ACTION_UP:
    case AMOTION_EVENT_ACTION_POINTER_UP: {
        const size_t idx = static_cast<size_t>((action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
        if (idx < count) emit_pointer(idx, TouchPhase::Ended);
        return true;
    }
    case AMOTION_EVENT_ACTION_CANCEL: {
        for (size_t i = 0; i < count; ++i) {
            emit_pointer(i, TouchPhase::Cancelled);
        }
        return true;
    }
    default:
        return false;
    }
#else
    (void)a_input_event;
    return false;
#endif
}

void RenderSurface::poll_events() {
    if (!m_state || !m_state->window) return;
    m_state->input.begin_frame();
    m_state->window->poll_events();
    m_state->window->process_events();
}

std::optional<Event> RenderSurface::poll_event() {
    if (!m_state || m_state->event_queue.empty()) {
        return std::nullopt;
    }
    Event ev = std::move(m_state->event_queue.front());
    m_state->event_queue.pop_front();
    return ev;
}

void RenderSurface::clear_events() noexcept {
    if (m_state) {
        m_state->event_queue.clear();
    }
}

void RenderSurface::push_event(Event ev) {
    if (!m_state) return;
    ev.visit([this](auto& typed_ev) {
        m_state->dispatch_and_queue(typed_ev);
    });
}

ListenerId RenderSurface::add_listener_raw(EventType type, std::function<void(void*)> fn) {
    if (!m_state) return 0;
    const auto idx = static_cast<usize>(type);
    if (idx >= age0_event_type_count) return 0;
    const ListenerId id = ++m_state->next_listener_id;
    m_state->listeners[idx].push_back(internal::ListenerEntry {
        .id = id,
        .fn = std::move(fn)
    });
    return id;
}

bool RenderSurface::off(ListenerId id) noexcept {
    if (!m_state || id == 0) return false;
    for (auto& bucket : m_state->listeners) {
        const auto it = std::find_if(bucket.begin(), bucket.end(), [id](const internal::ListenerEntry& e) {
            return e.id == id;
        });
        if (it != bucket.end()) {
            bucket.erase(it);
            return true;
        }
    }
    return false;
}

Input& RenderSurface::input() noexcept {
    static Input empty_input {};
    return m_state ? m_state->input : empty_input;
}

const Input& RenderSurface::input() const noexcept {
    static const Input empty_input {};
    return m_state ? m_state->input : empty_input;
}

} // namespace age0

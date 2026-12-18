#include "internal/target_state.h"
#include "internal/state_access.h"

#include <algorithm>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <span>

namespace age0 {

namespace internal {

namespace {

    // C++26 #embed 直接内嵌全部内置文字 SPIR-V 着色器，桌面与 Android 零外部文件路径依赖
    alignas(4) constexpr unsigned char kTextVertSpv[] = {
        #embed "../../assets/ave0/shaders/text/text-instanced-vert.spv"
    };
    alignas(4) constexpr unsigned char kTextAtlasFragSpv[] = {
        #embed "../../assets/ave0/shaders/text/text-instanced-atlas-frag.spv"
    };
    alignas(4) constexpr unsigned char kTextSdfFragSpv[] = {
        #embed "../../assets/ave0/shaders/text/text-instanced-sdf-frag.spv"
    };
    alignas(4) constexpr unsigned char kTextCurveFragSpv[] = {
        #embed "../../assets/ave0/shaders/text/text-instanced-curve-frag.spv"
    };

    [[nodiscard]] std::span<const std::byte> as_byte_span(std::span<const unsigned char> raw) noexcept {
        return std::as_bytes(raw);
    }

    [[nodiscard]] std::span<const u32> as_u32_span(std::span<const unsigned char> raw) noexcept {
        return std::span<const u32>(reinterpret_cast<const u32*>(raw.data()), raw.size() / sizeof(u32));
    }

    [[nodiscard]] std::span<const unsigned char> frag_spv_for(TextBackend b) noexcept {
        switch (b) {
        case TextBackend::BitmapAtlas: return kTextAtlasFragSpv;
        case TextBackend::FreeTypeSdf:
        case TextBackend::FastSdf:     return kTextSdfFragSpv;
        case TextBackend::GpuCurves:   return kTextCurveFragSpv;
        }
        return kTextSdfFragSpv;
    }

    [[nodiscard]] ave0::TextStyle to_ave_text_style(const TextStyle& s) noexcept {
        return ave0::TextStyle {
            .font_size         = s.font_size,
            .font_name         = s.font_name,
            .color             = s.color.to_vec4(),
            .italic            = s.italic,
            .rotation          = s.rotation,
            .padding           = s.padding,
            .bold              = s.bold,
            .line_height_scale = s.line_height_scale
        };
    }

} // namespace

ave0::GlyphBackendKind to_ave_text_backend(TextBackend b) noexcept {
    switch (b) {
    case TextBackend::BitmapAtlas: return ave0::GlyphBackendKind::BitmapAtlas;
    case TextBackend::FreeTypeSdf: return ave0::GlyphBackendKind::FreeTypeSdf;
    case TextBackend::FastSdf:     return ave0::GlyphBackendKind::FastEdtSdf;
    case TextBackend::GpuCurves:   return ave0::GlyphBackendKind::GpuVectorCurves;
    }
    return ave0::GlyphBackendKind::FastEdtSdf;
}

TextBackend from_ave_text_backend(ave0::GlyphBackendKind b) noexcept {
    switch (b) {
    case ave0::GlyphBackendKind::BitmapAtlas:     return TextBackend::BitmapAtlas;
    case ave0::GlyphBackendKind::FreeTypeSdf:     return TextBackend::FreeTypeSdf;
    case ave0::GlyphBackendKind::FastEdtSdf:      return TextBackend::FastSdf;
    case ave0::GlyphBackendKind::GpuVectorCurves: return TextBackend::GpuCurves;
    }
    return TextBackend::FastSdf;
}

bool ContextState::ensure_text_system(Reporter rep) {
    if (text_system_ready) {
        return true;
    }
    if (!ensure_device(nullptr, rep)) {
        return false;
    }

    // 1. 探测并编译验证所有内嵌文字着色器，不支持的后端自动舍弃
    ave0::ShaderModule vert_probe {};
    const bool vert_ok = vert_probe.create_from_spirv(device, as_u32_span(kTextVertSpv), Reporter::silent());
    vert_probe.destroy();

    text_backend_supported.fill(false);
    if (vert_ok) {
        auto probe_frag = [&](std::span<const unsigned char> spv) -> bool {
            ave0::ShaderModule frag {};
            const bool ok = frag.create_from_spirv(device, as_u32_span(spv), Reporter::silent());
            frag.destroy();
            return ok;
        };

        const bool atlas_ok = probe_frag(kTextAtlasFragSpv);
        const bool sdf_ok   = probe_frag(kTextSdfFragSpv);
        const bool curve_ok = probe_frag(kTextCurveFragSpv);

        text_backend_supported[static_cast<usize>(TextBackend::BitmapAtlas)] = atlas_ok;
        text_backend_supported[static_cast<usize>(TextBackend::FreeTypeSdf)] = sdf_ok;
        text_backend_supported[static_cast<usize>(TextBackend::FastSdf)]     = sdf_ok;
        text_backend_supported[static_cast<usize>(TextBackend::GpuCurves)]   = curve_ok;
    }

    // 2. 按最优顺位择优选择当前最佳文字后端：FastSdf -> BitmapAtlas -> FreeTypeSdf -> GpuCurves
    constexpr std::array<TextBackend, age0_text_backend_count> kPriority {
        TextBackend::FastSdf,
        TextBackend::BitmapAtlas,
        TextBackend::FreeTypeSdf,
        TextBackend::GpuCurves
    };

    bool found_any = false;
    for (TextBackend candidate : kPriority) {
        if (!text_backend_supported[static_cast<usize>(candidate)]) continue;
        if (glyph_pool.init(device, upload_ctx, to_ave_text_backend(candidate), rep)) {
            active_text_backend = candidate;
            found_any = true;
            break;
        }
        // 运行期初始化失败的后端同步舍弃
        text_backend_supported[static_cast<usize>(candidate)] = false;
    }

    if (!found_any) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to initialize any built-in text rendering backend");
        return false;
    }

    text_system_ready = true;
    return true;
}

ave0::GraphicsPass* ContextState::get_or_create_text_pass(const TextPipelineKey& key, Reporter rep) {
    for (auto& entry : text_pipelines) {
        if (entry.key == key && entry.pass.valid()) {
            return &entry.pass;
        }
    }

    const auto vertex_input = ave0::vertex_layout<ave0::DefaultGlyphInstance>().as_instance().build(rep);
    const auto push_layout  = ave0::constant_layout<ave0::DefaultTextPushConstants>().build();

    ave0::GraphicsPassDesc desc {};
    desc.vertex_input = vertex_input;
    if (key.backend == TextBackend::GpuCurves) {
        desc.bindings = ave0::parse_descriptor_bindings(
            R"([["ssbo", 0, "fragment"], ["ssbo", 1, "fragment"], ["ssbo", 2, "fragment"]])",
            VK_SHADER_STAGE_FRAGMENT_BIT,
            rep
        );
    } else {
        desc.bindings = ave0::parse_descriptor_bindings(
            R"([["sampler", 0, "fragment"]])",
            VK_SHADER_STAGE_FRAGMENT_BIT,
            rep
        );
    }
    desc.push_constants = {
        VkPushConstantRange {
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            .offset     = 0,
            .size       = static_cast<ave0::u32>(push_layout.total_size)
        }
    };
    desc.cull_mode    = VK_CULL_MODE_NONE;
    desc.depth_test   = false;
    desc.depth_write  = false;
    desc.blend_enable = true;

    if (device.using_dynamic_rendering()) {
        desc.color_format = key.color_format;
        desc.depth_format = key.depth_format;
    } else {
        desc.render_pass = key.render_pass;
    }

    auto vert_io = alib0::load_entry_from_memory_view(as_byte_span(kTextVertSpv), "age0:text.vert.spv").open();
    auto frag_io = alib0::load_entry_from_memory_view(as_byte_span(frag_spv_for(key.backend)), "age0:text.frag.spv").open();

    ave0::GraphicsPass pass {};
    if (!pass.create(device, vert_io, frag_io, desc, rep)) {
        rep.report(ErrorAge::RenderTargetFailed, "AGE0 failed to build cached text pipeline");
        return nullptr;
    }

    text_pipelines.push_back(TextPipelineEntry { .key = key, .pass = std::move(pass) });
    return &text_pipelines.back().pass;
}

} // namespace internal

// ==================== Context 字体与文字后端管理 ====================

bool Context::add_font(alib0::stable_string_view name, const alib0::Entry& entry, Reporter rep) {
    auto io = entry.open();
    return add_font(name, io, rep);
}

bool Context::add_font(alib0::stable_string_view name, alib0::IOContext& io, Reporter rep) {
    if (!m_state) {
        rep.report(ErrorAge::NotInitialized, "Context::add_font requires a valid age0::Context");
        return false;
    }
    if (!m_state->ensure_text_system(rep)) {
        return false;
    }
    return m_state->glyph_pool.add_font(name, io, rep);
}

TextBackend Context::text_backend() const noexcept {
    if (!m_state) return TextBackend::FastSdf;
    return m_state->active_text_backend;
}

std::vector<TextBackend> Context::available_text_backends() const {
    std::vector<TextBackend> out;
    if (!m_state) return out;
    if (!m_state->text_system_ready) {
        (void)m_state->ensure_text_system(Reporter::silent());
    }
    for (usize i = 0; i < age0_text_backend_count; ++i) {
        if (m_state->text_backend_supported[i]) {
            out.push_back(static_cast<TextBackend>(i));
        }
    }
    return out;
}

bool Context::set_text_backend(TextBackend backend, Reporter rep) {
    if (!m_state) {
        rep.report(ErrorAge::NotInitialized, "Context::set_text_backend requires a valid age0::Context");
        return false;
    }
    if (!m_state->ensure_text_system(rep)) {
        return false;
    }
    const auto idx = static_cast<usize>(backend);
    if (idx >= age0_text_backend_count || !m_state->text_backend_supported[idx]) {
        rep.report(ErrorAge::NotSupported, "Requested text backend '{}' is not supported on this device", text_backend_name(backend));
        return false;
    }
    if (m_state->active_text_backend == backend) {
        return true;
    }
    {
        std::lock_guard lock(m_state->queue_mutex);
        (void)m_state->device.wait_idle();
    }
    if (!m_state->glyph_pool.switch_backend(internal::to_ave_text_backend(backend), rep)) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to switch text backend to '{}'", text_backend_name(backend));
        return false;
    }
    m_state->active_text_backend = backend;
    return true;
}

// ==================== age0::Text ====================

Text::~Text() {
    destroy();
}

Text::Text(Text&& other) noexcept = default;
Text& Text::operator=(Text&& other) noexcept = default;

bool Text::create(Context& ctx, std::string_view utf8, const TextStyle& style, Reporter rep) {
    if (!ctx.valid()) {
        rep.report(ErrorAge::NotInitialized, "Text::create requires a valid age0::Context");
        return false;
    }
    auto ctx_state = internal::StateAccess::get(ctx);
    if (!ctx_state->ensure_text_system(rep)) {
        return false;
    }

    destroy();
    auto st = std::make_shared<internal::TextState>();
    st->ctx   = std::move(ctx_state);
    st->style = internal::to_ave_text_style(style);
    st->text  = st->ctx->glyph_pool.load(utf8, st->style);
    m_state = std::move(st);
    return true;
}

void Text::destroy() noexcept {
    m_state.reset();
}

bool Text::valid() const noexcept {
    return m_state && m_state->ctx != nullptr;
}

void Text::set_string(std::string_view utf8) {
    if (m_state) {
        m_state->text.set_text(utf8, m_state->style);
    }
}

void Text::set_position(vec3 pos) noexcept {
    if (m_state) {
        m_state->pos_3d = pos;
        m_state->text.set_position({ pos.x, pos.y });
        if (!m_state->has_custom_model) {
            m_state->model = glm::translate(mat4(1.0f), pos);
        }
    }
}

vec3 Text::position() const noexcept {
    return m_state ? m_state->pos_3d : vec3(0.0f);
}

void Text::set_model_matrix(const mat4& model) noexcept {
    if (m_state) {
        m_state->model = model;
        m_state->has_custom_model = true;
        m_state->pos_3d = vec3(model[3].x, model[3].y, model[3].z);
        m_state->text.set_position({ m_state->pos_3d.x, m_state->pos_3d.y });
    }
}

mat4 Text::model_matrix() const noexcept {
    return m_state ? m_state->model : mat4(1.0f);
}

void Text::set_color(Color c) noexcept {
    if (!m_state) return;
    const usize n = m_state->text.size();
    const vec4 v = c.to_vec4();
    for (usize i = 0; i < n; ++i) {
        m_state->text[i].color = v;
    }
}

void Text::set_font_size(f32 px) noexcept {
    if (!m_state) return;
    const usize n = m_state->text.size();
    for (usize i = 0; i < n; ++i) {
        m_state->text[i].size = px;
    }
}

usize Text::char_count() const noexcept {
    return m_state ? m_state->text.size() : 0;
}

Text::CharRef& Text::CharRef::set_char(char32_t cp) noexcept {
    if (m_owner.m_state && m_index < m_owner.m_state->text.size()) {
        m_owner.m_state->text[m_index].data = cp;
    }
    return *this;
}

Text::CharRef& Text::CharRef::set_char(std::string_view utf8_char) noexcept {
    if (m_owner.m_state && m_index < m_owner.m_state->text.size()) {
        m_owner.m_state->text[m_index].data = utf8_char;
    }
    return *this;
}

Text::CharRef& Text::CharRef::set_color(Color c) noexcept {
    if (m_owner.m_state && m_index < m_owner.m_state->text.size()) {
        m_owner.m_state->text[m_index].color = c.to_vec4();
    }
    return *this;
}

Text::CharRef& Text::CharRef::set_italic(f32 shear) noexcept {
    if (m_owner.m_state && m_index < m_owner.m_state->text.size()) {
        m_owner.m_state->text[m_index].italic = shear;
    }
    return *this;
}

Text::CharRef& Text::CharRef::set_size(f32 px) noexcept {
    if (m_owner.m_state && m_index < m_owner.m_state->text.size()) {
        m_owner.m_state->text[m_index].size = px;
    }
    return *this;
}

Text::CharRef& Text::CharRef::set_rotation(f32 deg) noexcept {
    if (m_owner.m_state && m_index < m_owner.m_state->text.size()) {
        m_owner.m_state->text[m_index].rotation = deg;
    }
    return *this;
}

Text::CharRef& Text::CharRef::set_padding(f32 px) noexcept {
    if (m_owner.m_state && m_index < m_owner.m_state->text.size()) {
        m_owner.m_state->text[m_index].padding = px;
    }
    return *this;
}

Text::CharRef& Text::CharRef::set_bold(f32 weight) noexcept {
    if (m_owner.m_state && m_index < m_owner.m_state->text.size()) {
        m_owner.m_state->text[m_index].bold = weight;
    }
    return *this;
}

Text::CharRef& Text::CharRef::set_font(std::string_view font_name) noexcept {
    if (m_owner.m_state && m_index < m_owner.m_state->text.size()) {
        m_owner.m_state->text[m_index].font = font_name;
    }
    return *this;
}

Text::CharRef& Text::CharRef::set_user_data(vec4 data) noexcept {
    if (m_owner.m_state && m_index < m_owner.m_state->text.size()) {
        m_owner.m_state->text.at_mut(m_index).user_data = data;
    }
    return *this;
}

Text::CharRef& Text::CharRef::set_user_flags(u32 flags) noexcept {
    if (m_owner.m_state && m_index < m_owner.m_state->text.size()) {
        m_owner.m_state->text.at_mut(m_index).user_flags = flags;
    }
    return *this;
}

void Text::draw(RenderTarget& target, Reporter rep) {
    if (!valid()) {
        rep.report(ErrorAge::NotInitialized, "Text::draw called on an invalid Text object");
        return;
    }
    if (!target.is_recording()) {
        rep.report(ErrorAge::InvalidArgument, "Text::draw called outside begin_frame/end_frame");
        return;
    }
    auto& rt_state = internal::StateAccess::get(target);
    if (!rt_state) return;

    // Headless 虚拟 Surface 不执行 GPU 渲染，仅做逻辑验证
    if (rt_state->kind == RenderTargetKind::Surface && rt_state->surface && rt_state->surface->headless) {
        return;
    }

    m_state->text.sync();
    const auto instances = m_state->text.instances();
    if (instances.empty()) return;

    rt_state->pending_text_instances.insert(
        rt_state->pending_text_instances.end(),
        instances.begin(),
        instances.end()
    );
}


namespace internal {

namespace {
    constexpr VkDeviceSize kTextInstanceArenaBytes = 32768u * sizeof(ave0::DefaultGlyphInstance);
} // namespace

bool RenderTargetState::ensure_text_instance_arenas(Reporter rep) {
    u32 slot_count = 1;
    if (kind == RenderTargetKind::Surface && surface && !surface->headless) {
        slot_count = std::max<u32>(1u, surface->sync.frame_count());
    }
    if (text_instance_arenas.size() >= slot_count) {
        return true;
    }
    auto ctx = context();
    if (!ctx || !ctx->device.valid()) {
        return false;
    }
    const usize old_size = text_instance_arenas.size();
    text_instance_arenas.resize(slot_count);
    for (usize i = old_size; i < slot_count; ++i) {
        if (!text_instance_arenas[i].create(ctx->device, kTextInstanceArenaBytes, ave0::BufferUsage::Vertex, rep)) {
            text_instance_arenas.resize(i);
            rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create per-frame text instance arena");
            return false;
        }
    }
    return true;
}


bool RenderTargetState::flush_text_batch(Reporter rep) {
    if (pending_text_instances.empty() || !recording || active_cmd == VK_NULL_HANDLE) {
        return true;
    }
    if (!ensure_render_pass_began(rep)) {
        pending_text_instances.clear();
        return false;
    }

    std::shared_ptr<ContextState> ctx {};
    VkExtent2D ext { 0, 0 };
    TextPipelineKey key {};

    if (kind == RenderTargetKind::Surface && surface && !surface->headless) {
        ctx = surface->ctx;
        ext = surface->swapchain.extent();
        key.color_format = surface->swapchain.format();
        if (!surface->depth_images.empty() && surface->depth_images[active_image_index].valid()) {
            key.depth_format = surface->depth_images[active_image_index].format();
        }
        key.render_pass = surface->legacy_render_pass.handle();
    } else if (kind == RenderTargetKind::Image && image) {
        ctx = image->ctx;
        ext = image->target.extent();
        key.color_format = image->target.color_format();
        if (image->target.has_depth()) {
            key.depth_format = image->target.depth_format();
        }
        key.render_pass = image->target.render_pass();
    }

    if (!ctx || !ctx->text_system_ready || ext.width == 0 || ext.height == 0) {
        pending_text_instances.clear();
        return true;
    }

    key.backend = ctx->active_text_backend;

    // 刷新新增字形至图集 / SSBO（命令缓冲尚未 submit，立即上传在 submit 前已完成）
    {
        std::lock_guard lock(ctx->queue_mutex);
        ctx->glyph_pool.flush_uploads();
    }

    const VkDescriptorSet glyph_ds = ctx->glyph_pool.descriptor_set();
    if (glyph_ds == VK_NULL_HANDLE) {
        rep.report(ErrorAge::FrameFailed, "AGE0 glyph pool descriptor set is null");
        pending_text_instances.clear();
        return false;
    }

    ave0::GraphicsPass* pass = ctx->get_or_create_text_pass(key, rep);
    if (!pass || !pass->valid()) {
        pending_text_instances.clear();
        return false;
    }

    if (!ensure_text_instance_arenas(rep) || text_instance_arenas.empty()) {
        pending_text_instances.clear();
        return false;
    }
    auto& arena = text_instance_arenas[static_cast<usize>(active_frame_slot) % text_instance_arenas.size()];

    const u32 count = static_cast<u32>(pending_text_instances.size());
    auto slice = arena.allocate(
        static_cast<VkDeviceSize>(count) * sizeof(ave0::DefaultGlyphInstance),
        alignof(ave0::DefaultGlyphInstance)
    );
    if (!slice.valid()) {
        rep.report(ErrorAge::FrameFailed, "AGE0 text instance arena exhausted ({} glyphs)", count);
        pending_text_instances.clear();
        return false;
    }

    std::memcpy(slice.cpu, pending_text_instances.data(), static_cast<usize>(count) * sizeof(ave0::DefaultGlyphInstance));

    ave0::DefaultTextPushConstants pc {};
    pc.inv_viewport = { 1.0f / static_cast<f32>(ext.width), 1.0f / static_cast<f32>(ext.height) };
    pc.offset       = { 0.0f, 0.0f };
    pc.zoom         = 1.0f;
    if (key.backend == TextBackend::FastSdf || key.backend == TextBackend::FreeTypeSdf) {
        pc.param0 = 0.08f; // SDF softness
        pc.param1 = 0.0f;  // outline_width
        pc.param2 = 0.0f;  // outline_alpha
    } else if (key.backend == TextBackend::GpuCurves) {
        pc.param0 = 1.0f;  // alpha_gamma
        pc.param1 = 1.0f;  // dual_axis
        pc.param2 = 0.0f;
    } else {
        pc.param0 = 1.0f;  // Atlas alpha_gamma
    }

    pass->bind(active_cmd);
    pass->bind_descriptor_set(active_cmd, glyph_ds, 0);
    pass->push_constant(active_cmd, pc, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);

    const VkBuffer vb = slice.gpu.buffer;
    const VkDeviceSize off = slice.gpu.offset;
    vkCmdBindVertexBuffers(active_cmd, 0, 1, &vb, &off);
    vkCmdDraw(active_cmd, 6, count, 0, 0);

    last_bound_object_pipeline = VK_NULL_HANDLE;
    last_bound_light_ds        = VK_NULL_HANDLE;
    pending_text_instances.clear();
    return true;
}


} // namespace internal

} // namespace age0

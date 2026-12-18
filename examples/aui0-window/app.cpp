#include "app.h"
#include <ave0/reflect/vertex.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <thread>
#include <vector>

namespace aui_window {
using namespace aui0::layout;
using namespace aui0::ui;
using L = Length;

namespace {
    using Kind = ave0::GlyphBackendKind;
    struct alignas(32) RectInstance {
        glm::vec2 center {}, size {};
        glm::vec4 fill {}, border {};
        ave0::f32 rotation_rad {}, radius {}, border_width {}, pad {};
    };
    static_assert(sizeof(RectInstance) == 64);

    struct RectPushConstants {
        glm::vec2 inv_viewport {}, mask_origin {}, mask_size {}, mask_cs {1.f, 0.f};
    };
    static_assert(sizeof(RectPushConstants) == 32);

    enum class RunKind { Rect, Text };
    struct DrawRun {
        RunKind kind;
        VkRect2D scissor;
        const Clip* mask;
        ave0::u32 first, count;
    };

    glm::vec4 srgb_to_linear(Color c) {
        auto linear = [](float v) {
            v /= 255.f;
            return v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f);
        };
        return {linear(c.r), linear(c.g), linear(c.b), c.a / 255.f};
    }

    struct GlyphPlacement {
        ave0::ResolvedGlyph glyph;
        float x, y;
    };

    Size layout_text_glyphs(ave0::GlyphPool& pool, ave0::FontId font_id, const Text& text,
                            float max_width, std::vector<GlyphPlacement>* out_glyphs) {
        const float px = std::clamp(text.scale * 8.f, 6.f, 256.f);
        const float step = px * (std::isfinite(text.line_height) && text.line_height > 0 ? text.line_height : 1.f);
        const bool bounded = max_width > 0 && max_width < 1e20f;
        const auto chars = ave0::GlyphPool::decode_utf8(text.content);
        std::vector<ave0::ResolvedGlyph> glyphs;
        glyphs.reserve(chars.size());
        for (auto cp : chars)
            glyphs.push_back(cp == U'\n' ? ave0::ResolvedGlyph{} : pool.resolve(font_id, cp, px));

        if (out_glyphs) out_glyphs->clear();
        std::size_t start = 0, lines = 0, space = 0;
        float width = 0, widest = 0, before_space = 0;
        auto finish = [&](std::size_t end, float line_width) {
            widest = std::max(widest, line_width);
            if (out_glyphs) {
                const float extra = bounded ? max_width - line_width : 0.f;
                float pen = text.align == TextAlign::End ? extra : text.align == TextAlign::Center ? extra / 2 : 0;
                const float baseline = lines * step + px * .85f;
                for (auto j = start; j < end; ++j) {
                    const auto& g = glyphs[j];
                    if (g.drawable) out_glyphs->push_back({g, pen + g.bearing_x, baseline - g.bearing_y});
                    pen += g.advance;
                }
            }
            ++lines;
            width = 0;
        };
        for (std::size_t i = 0; i < chars.size();) {
            const auto cp = chars[i];
            if (cp == U'\n') {
                finish(i, width);
                start = ++i;
                continue;
            }
            if (cp == U' ') {
                space = i;
                before_space = width;
            }
            if (text.wrap && bounded && i > start && width + glyphs[i].advance > max_width) {
                if (cp < 0x2E80 && space > start) {
                    finish(space, before_space);
                    i = space + 1;
                } else {
                    finish(i, width);
                }
                start = i;
                continue;
            }
            width += glyphs[i++].advance;
        }
        finish(chars.size(), width);
        return {widest, lines * step};
    }

    ave0::GraphicsPassDesc layer_desc(const ave0::OffscreenTarget& target, ave0::u32 push_size) {
        ave0::GraphicsPassDesc desc {};
        desc.color_format = target.color_format();
        desc.render_pass = target.render_pass();
        desc.cull_mode = VK_CULL_MODE_NONE;
        desc.depth_test = desc.depth_write = false;
        desc.blend_enable = true;
        desc.push_constants = {{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, push_size}};
        return desc;
    }

    struct PulseBadge { bool on = true; };
    constexpr auto mint = Color::hex(0x62ead0);
    constexpr auto gold = Color::hex(0xffcb80);
    constexpr auto muted = Color::hex(0xb2c6e0);
    constexpr Visual card{Color::hex(0x17263e), Color::hex(0x304767), 1, 14};

    std::string entity_id(alib0::ecs::Entity e) {
        return e.is_valid() ? std::to_string(e.id) : "-";
    }
}

void Application::build_ui() {
    auto* root = m_ui.root();
    m_ui.set_style(root, {.mode = Mode::Column, .padding = 20, .gap = 14});
    auto* top = m_ui.create_panel(root, {.mode = Mode::Column, .padding = 16, .gap = 8}, card);
    (void)m_ui.create_text(top, m_cjk ? "AUI0 - ECS UI 演示" : "AUI0 - ECS UI Demo", {}, {.scale = 3.5f});
    (void)m_ui.create_text(top, m_cjk ? "[D] 边框  [P] 内边距  [R] 旋转  [B] 文字后端  [Tab] 聚焦  [Esc] 退出"
                                      : "[D] Borders  [P] Padding  [R] Rotate  [B] Text backend  [Tab] Focus  [Esc] Quit",
                           {}, {.color = muted, .scale = 1.75f});

    auto* body = m_ui.create(root, {.mode = Mode::Row, .height = L::fill(), .gap = 16});
    auto* left = m_ui.create_panel(body, {.mode = Mode::Column, .width = L::percent(52),
                                         .padding = 16, .gap = 10}, card);
    (void)m_ui.create_text(left, m_cjk ? "Text & 自动布局" : "Text & Auto Layout", {}, {.color = mint, .scale = 2.5f});
    (void)m_ui.create_text(left, m_cjk ? "调整窗口宽度，观察文字自动换行。添加便签，看看下方的徽标如何移动。"
                                       : "Resize to wrap this paragraph. Add a note to move the badge below.",
                           {.padding = 6}, {.color = muted, .scale = 2.f, .line_height = 1.5f});

    const auto names = m_cjk ? std::array{"点击我 (0)", "切换调试边框", "添加 / 删除便签"}
                             : std::array{"Click me (0)", "Toggle Debug Borders", "Add / Remove Note"};
    std::array<Node*, 3> labels {};
    for (std::size_t i = 0; i < names.size(); ++i) {
        auto* button = m_buttons[i] = m_ui.create_panel(left, {.mode = Mode::Column, .padding = 11});
        labels[i] = m_ui.create_text(button, names[i], {}, {.align = TextAlign::Center});
        m_ui.attach<CanTab>(button);
        m_ui.attach<CanHover>(button, CanHover{.on_hover = [this, button](Entity, bool) { style_button(button); }});
        style_button(button);
    }
    m_ui.attach<CanClick>(m_buttons[0], CanClick{.on_click = [this, label = labels[0]](Entity, Point) {
        m_ui.set_text(label, std::format("{} ({})", m_cjk ? "点击我" : "Click me", ++m_clicks));
    }});
    m_ui.attach<CanClick>(m_buttons[1], CanClick{.on_click = [this](Entity, Point) {
        m_debug.show_borders = !m_debug.show_borders;
        m_ui_dirty = true;
    }});
    auto* group = m_ui.create(left, {.mode = Mode::Column});
    Node* note = nullptr;
    m_ui.attach<CanClick>(m_buttons[2], CanClick{.on_click = [this, group, note](Entity, Point) mutable {
        if (note) {
            m_ui.remove(note);
            note = nullptr;
        } else {
            note = m_ui.create_text(group, m_cjk ? "新便签：容器已自动增高！" : "New note: this group grew to fit!",
                                    {.padding = 4}, {.color = gold, .scale = 2.f});
        }
    }});

    auto* badge = m_ui.create(left, {.mode = Mode::Row, .gap = 10, .align = Align::Center});
    auto* dot = m_ui.create_panel(badge, {.width = L::px(12), .height = L::px(12)},
                                  {.background = mint, .radius = 6});
    (void)m_ui.create_text(badge, "PulseBadge  /  CanTick every 0.5s", {.width = L::fill()},
                           {.color = muted, .scale = 1.75f});
    m_ui.attach<PulseBadge>(dot);
    m_ui.attach<CanTick>(dot, CanTick{.interval_sec = .5, .on_tick = [this, dot](Entity, double) {
        auto& pulse = *m_ui.get<PulseBadge>(dot);
        pulse.on = !pulse.on;
        m_ui.get<Visual>(dot)->background = pulse.on ? mint : Color::hex(0x376071);
        m_ui.invalidate_rect(dot, {0, 0, 12, 12});
        return true;
    }});

    auto* right = m_ui.create_panel(body, {.mode = Mode::Column, .width = L::fill(),
                                          .padding = 16, .gap = 12}, card);
    (void)m_ui.create_text(right, m_cjk ? "旋转与斜边裁剪" : "Rotation & Clipping", {}, {.color = gold, .scale = 2.5f});
    auto* stage = m_ui.create_panel(right, {.height = L::fill(), .align = Align::Center},
                                    {.background = Color::hex(0x0e192d), .radius = 10});
    m_rotated = m_ui.create_panel(stage, {.width = L::percent(83), .height = L::px(142),
                                         .align = Align::Center, .rotation = 12},
                                  {Color::hex(0x464098), Color::hex(0xa99eff), 2, 10});
    (void)m_ui.create_panel(m_rotated, {.width = L::px(95), .height = L::px(95), .x = 96, .y = 55,
                                        .rotation = 22}, {Color::hex(0x7863de), gold, 4, 8});
    (void)m_ui.create_text(m_rotated, "Rotated & Clipped Text!", {.y = -16}, {.scale = 2.f, .wrap = false});
    (void)m_ui.create_text(right, "[R] Cycle 12 / 0 / -15 degrees", {}, {.color = muted, .scale = 1.75f});
    const auto prompt = m_cjk ? "点击这段纯文本 Text" : "Click this plain Text";
    auto* link = m_ui.create_text(right, prompt, {.padding = 5}, {.color = mint, .align = TextAlign::Center});
    auto paint_link = [this, link, prompt](bool toggle) {
        auto props = *m_ui.get<Text>(link);
        bool active = props.content == "Text handles clicks!";
        if (toggle) active = !active;
        props.content = active ? "Text handles clicks!" : prompt;
        props.color = active ? gold : mint;
        if (m_ui.get<CanHover>(link)->hovered) props.color = active ? Color::hex(0xff9472) : Color::white();
        m_ui.set_text_props(link, std::move(props));
    };
    m_ui.attach<CanHover>(link, CanHover{.on_hover = [paint_link](Entity, bool) { paint_link(false); }});
    m_ui.attach<CanClick>(link, CanClick{.on_click = [paint_link](Entity, Point) { paint_link(true); }});

    auto* bottom = m_ui.create_panel(root, {.mode = Mode::Column, .padding = 12}, card);
    m_status = m_ui.create_text(bottom, "", {}, {.color = muted, .scale = 1.75f, .wrap = false});
    update_status();
}

void Application::style_button(Node* button) {
    const bool focused = m_focused == button->data.get_entity();
    const bool hover = m_ui.get<CanHover>(button)->hovered;
    const auto bg = focused ? 0x5147a1 : hover ? 0x176675 : 0x26456a;
    m_ui.set_visual(button, {Color::hex(bg), focused ? gold : hover ? mint : Color::hex(0x39628e),
                             focused ? 2.f : 1.f, 8});
}

void Application::focus_next(bool reverse) {
    m_focused = m_ui.next_tab(m_focused, reverse);
    for (auto* button : m_buttons) style_button(button);
}

void Application::update_status() {
    // Snapshot on interaction only: the counters must not invalidate an otherwise idle frame.
    m_ui.set_text(m_status, std::format("{}   nodes {}   focused {}   hovered {}",
        ave0::glyph_backend_id(m_pool.backend_kind()).view(), m_ui.layout().node_count(),
        entity_id(m_focused), entity_id(m_ui.hovered())));
}

bool Application::fail(std::string_view step) {
    m_log.error("{}: {}", step, alib0::format_error_summary(m_err));
    return false;
}

bool Application::setup() {
    if (!m_cfg.headless) {
        if (!m_window.create({.ctx = &m_context, .title = "AUI0 - ECS UI Demo",
                              .width = m_cfg.width, .height = m_cfg.height}, m_err)) return fail("Window");
        m_window.bind_input(m_input);
        m_window.on<ave0::WindowResizeEvent>([this](const auto& ev) { m_window_size = {ev.width, ev.height}; });
        m_debug.show_borders = m_cfg.debug;
    }
    auto spec = m_cfg.headless
        ? ave0::WithProfile::offscreen(m_cfg.width, m_cfg.height, ave0::Format::R8G8B8A8Srgb, &m_context, m_cfg.validation)
        : ave0::WithProfile::windowed(m_window, &m_context, m_cfg.validation);
    spec.instance.app_name = "aui0-window";
    if (!m_profile.build(spec, m_err)) return fail("RenderProfile");
    m_renderer = ave0::Renderer(m_profile);
    if (!m_sampler.create(m_profile.device(), {}, m_err)) return fail("Sampler");
    if (!create_ui_pass()) return false;
    if (!m_descriptors.create(m_profile.device(), {.max_sets = 1, .pool_sizes = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}}},
                       m_err)) return fail("Descriptor pool");
    m_texture = m_descriptors.allocate(m_ui_pass.descriptor_set_layout(), m_err);
    if (!m_texture) return fail("Descriptor set");
    if (!m_pool.init(m_profile, Kind::FastEdtSdf, m_err)) return fail("Glyph pool");
    std::error_code ec;
    if (m_cfg.font.empty()) {
        for (auto path : {"/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                          "/usr/share/fonts/noto/NotoSans-Regular.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf"}) {
            if (std::filesystem::is_regular_file(path, ec)) {
                m_cfg.font = path;
                break;
            }
        }
    }
    if (!std::filesystem::is_regular_file(m_cfg.font, ec)) {
        m_log.error("Font not found: '{}'. Specify --font PATH", m_cfg.font);
        return false;
    }
    if (!m_pool.add_font("default", alib0::load_entry(m_cfg.font, m_err), m_err))
        return fail("Failed to load font: " + m_cfg.font);
    m_cjk = m_cfg.font.contains("NotoSansCJK");
    m_font_id = m_pool.find_font("default");
    if (!m_rect_arena.create(m_profile.device(), 4096 * sizeof(RectInstance), ave0::BufferUsage::Vertex, m_err) ||
        !m_text_arena.create(m_profile.device(), 32768 * sizeof(ave0::DefaultGlyphInstance), ave0::BufferUsage::Vertex, m_err))
        return fail("Instance arenas");
    refresh_measurer();
    build_ui();
    return true;
}

void Application::refresh_measurer() {
    m_ui.set_text_measurer({this, [](void* data, const Text& text, float width) noexcept -> Size {
        auto& app = *static_cast<Application*>(data);
        try {
            return layout_text_glyphs(app.m_pool, app.m_font_id, text, width, nullptr);
        } catch (...) { return {}; }
    }});
}

bool Application::create_ui_pass() {
    ave0::GraphicsPassDesc desc {};
    desc.depth_test = desc.depth_write = false;
    desc.cull_mode = VK_CULL_MODE_NONE;
    desc.bindings = {ave0::DescriptorBinding::combined_image_sampler(0)};
    if (m_profile.headless()) {
        const auto& target = m_profile.offscreen_target();
        desc.color_format = target.color_format();
        desc.depth_format = target.depth_format();
        desc.render_pass = target.render_pass();
    } else {
        desc.color_format = m_profile.swapchain().format();
        desc.depth_format = m_profile.depth_image().format();
        desc.render_pass = m_profile.device().using_dynamic_rendering() ? VK_NULL_HANDLE : m_profile.render_pass().handle();
    }
    if (!m_ui_pass.create(m_profile.device(),
            alib0::load_entry("build/aui0-window/shaders/fullscreen.vert.spv", m_err).open(),
            alib0::load_entry("build/aui0-window/shaders/composite.frag.spv", m_err).open(), desc, m_err))
        return fail("UI pass");
    return true;
}

bool Application::create_text_pass() {
    m_text_pass.destroy();
    auto desc = layer_desc(m_ui_target, sizeof(ave0::DefaultTextPushConstants));
    desc.vertex_input = ave0::vertex_layout<ave0::DefaultGlyphInstance>().as_instance().build(m_err);
    desc.bindings = ave0::parse_descriptor_bindings(m_pool.backend_kind() == Kind::GpuVectorCurves
        ? R"([["ssbo", 0, "fragment"], ["ssbo", 1, "fragment"], ["ssbo", 2, "fragment"]])"
        : R"([["sampler", 0, "fragment"]])", VK_SHADER_STAGE_FRAGMENT_BIT, m_err);
    const auto shaders = m_pool.default_shaders();
    return m_text_pass.create(m_profile.device(), alib0::load_entry(shaders.vert_spv.view(), m_err).open(),
        alib0::load_entry(shaders.frag_spv.view(), m_err).open(), desc, m_err) || fail("Text pass");
}

bool Application::update_texture(VkExtent2D size) {
    m_redrawn = false;
    const auto old = m_ui_target.extent();
    const bool resize = !m_ui_target.valid() || old.width != size.width || old.height != size.height;
    m_pool.begin_frame(); // Layout measurement can resolve glyphs too.
    if (!m_ui.update({float(size.width), float(size.height)})) return fail("UI layout");
    if (resize || !m_ui.layout().damage().empty()) m_ui_dirty = true;
    if (!m_ui_dirty) return true;
    if (!m_cfg.headless) m_renderer.wait_idle();
    if (resize) {
        auto& device = m_profile.device();
        if (!m_ui_target.create(device, {.width = size.width, .height = size.height,
                .color_format = ave0::Format::R8G8B8A8Srgb}, m_err)) return fail("UI layer");
        m_texture.updater().image(0, m_sampler, m_ui_target.color_image()).commit();
        // Resizing keeps the formats and legacy render pass compatibility unchanged.
        if (!m_rect_pass.valid()) {
            auto desc = layer_desc(m_ui_target, sizeof(RectPushConstants));
            desc.vertex_input = ave0::vertex_layout<RectInstance>().as_instance().build(m_err);
            if (!m_rect_pass.create(device,
                    alib0::load_entry("build/aui0-window/shaders/rect.vert.spv", m_err).open(),
                    alib0::load_entry("build/aui0-window/shaders/rect.frag.spv", m_err).open(), desc, m_err))
                return fail("Rectangle pass");
            if (!create_text_pass()) return false;
        }
    }
    if (!redraw_layer(size)) return false;
    m_redrawn = true;
    m_ui_dirty = false;
    return true;
}

bool Application::redraw_layer(VkExtent2D size) {
    std::vector<RectInstance> rects;
    std::vector<ave0::DefaultGlyphInstance> letters;
    std::vector<GlyphPlacement> glyphs;
    std::vector<DrawRun> runs;
    std::vector<Node*> stack{m_ui.root()};
    while (!stack.empty()) {
        auto* node = stack.back();
        stack.pop_back();
        const auto clip = node->clip;
        if (!node->placed || clip.empty()) continue;
        stack.insert(stack.end(), node->next_layer.rbegin(), node->next_layer.rend());
        const auto x = static_cast<int>(std::max(0.f, std::floor(clip.x)));
        const auto y = static_cast<int>(std::max(0.f, std::floor(clip.y)));
        const auto right = std::min(float(size.width), std::ceil(clip.x + clip.width));
        const auto bottom = std::min(float(size.height), std::ceil(clip.y + clip.height));
        if (right <= x || bottom <= y) continue;
        const VkRect2D scissor{{x, y}, {ave0::u32(right - x), ave0::u32(bottom - y)}};
        const Clip* mask = node->parent ? node->parent->child_mask : nullptr;
        auto append = [&](RunKind kind, ave0::u32 first, ave0::u32 count) {
            if (!count) return;
            if (!runs.empty()) {
                auto& last = runs.back();
                const auto& s = last.scissor;
                if (last.kind == kind && last.mask == mask && s.offset.x == x && s.offset.y == y &&
                    s.extent.width == scissor.extent.width && s.extent.height == scissor.extent.height) {
                    last.count += count;
                    return;
                }
            }
            runs.push_back({kind, scissor, mask, first, count});
        };
        const float w = node->box.width, h = node->box.height, pad = node->style.padding;
        const auto center = node->world.map({w / 2, h / 2});
        const float angle = glm::radians(node->angle);
        auto rect = [&](const Visual& v, float inset = 0) {
            append(RunKind::Rect, rects.size(), 1);
            rects.push_back({{center.x, center.y}, {w - 2 * inset, h - 2 * inset},
                srgb_to_linear(v.background), srgb_to_linear(v.border), angle, v.radius, v.border_width});
        };
        if (auto* v = m_ui.get<Visual>(node); v && (v->background.a || (v->border.a && v->border_width > 0)))
            rect(*v);
        if (auto* text = m_ui.get<Text>(node); text && text->color.a && !text->content.empty()) {
            layout_text_glyphs(m_pool, m_font_id, *text, w - 2 * pad, &glyphs);
            const auto color = srgb_to_linear(text->color);
            append(RunKind::Text, letters.size(), glyphs.size());
            for (const auto& [g, gx, gy] : glyphs) {
                const auto sc = node->world.map({pad + gx + g.width / 2, pad + gy + g.height / 2});
                letters.push_back({.pos = {sc.x - g.width / 2, sc.y - g.height / 2},
                    .size = {g.width, g.height}, .uv_or_em = g.uv_or_em, .color = color,
                    .rotation_rad = angle, .resource_id = g.resource_id});
            }
        }
        if (m_debug.show_borders) {
            const auto color = angle != 0 ? m_debug.rotated_color :
                node->next_layer.empty() ? m_debug.leaf_color : m_debug.container_color;
            rect({.border = color, .border_width = m_debug.border_width});
        }
        if (m_debug.show_padding && pad > 0 && w > 2 * pad && h > 2 * pad)
            rect({.border = m_debug.padding_color, .border_width = m_debug.border_width}, pad);
    }
    m_pool.flush_uploads();
    auto upload = []<class T>(ave0::MappedLinearArena& arena, const std::vector<T>& instances) {
        arena.reset();
        if (instances.empty()) return true;
        const auto slice = arena.allocate_n<T>(instances.size());
        if (!slice.valid()) return false;
        std::memcpy(slice.cpu, instances.data(), instances.size() * sizeof(T));
        return true;
    };
    if (!upload(m_rect_arena, rects) || !upload(m_text_arena, letters)) {
        m_log.error("UI instance capacity exceeded: {} rectangles, {} glyphs", rects.size(), letters.size());
        return false;
    }

    const glm::vec2 inv{1.f / size.width, 1.f / size.height};
    ave0::DefaultTextPushConstants text_pc{.inv_viewport = inv};
    if (m_pool.backend_kind() == Kind::GpuVectorCurves) text_pc.param1 = 1.f;
    else if (m_pool.backend_kind() != Kind::BitmapAtlas) text_pc.param2 = .9f;
    return m_profile.upload_context().submit_immediate([&](VkCommandBuffer cmd) {
        m_ui_target.begin(cmd, .010f, .015f, .026f, 1.f);
        for (const auto& run : runs) {
            const bool is_rect = run.kind == RunKind::Rect;
            const auto vb = (is_rect ? m_rect_arena : m_text_arena).buffer().handle();
            constexpr VkDeviceSize offset = 0; // One allocation per reset arena.
            vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &offset);
            vkCmdSetScissor(cmd, 0, 1, &run.scissor);
            if (is_rect) {
                m_rect_pass.bind(cmd);
                RectPushConstants pc{.inv_viewport = inv};
                if (run.mask) {
                    const auto& t = run.mask->transform;
                    pc.mask_origin = {t.tx, t.ty};
                    pc.mask_size = {run.mask->size.width, run.mask->size.height};
                    pc.mask_cs = {t.c, t.s};
                }
                m_rect_pass.push_constant(cmd, pc);
            } else {
                m_text_pass.bind(cmd);
                m_text_pass.bind_descriptor_set(cmd, m_pool.descriptor_set(), 0);
                m_text_pass.push_constant(cmd, text_pc);
            }
            vkCmdDraw(cmd, 6, run.count, 0, run.first);
        }
        m_ui_target.end(cmd);
        if (!m_profile.device().using_dynamic_rendering())
            ave0::UploadContext::cmd_memory_barrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    }, m_err) || fail("UI layer render");
}

void Application::draw(auto& frame) const {
    frame.bind_pipeline(m_ui_pass);
    frame.bind_descriptor_set(0, m_texture.handle());
    frame.draw(3);
}

bool Application::render_offscreen() {
    std::error_code ec;
    std::filesystem::create_directories("build/aui0-window", ec);
    if (ec) {
        m_log.error("Output directory: {}", ec.message());
        return false;
    }
    auto& target = m_profile.offscreen_target();
    auto& upload = m_profile.upload_context();
    auto render = [&](int index, const char* path) {
        if (!update_texture(target.extent())) return false;
        if (!upload.submit_immediate([&](VkCommandBuffer cmd) {
            target.begin(cmd);
            ave0::OffscreenRecorder frame(cmd, target);
            draw(frame);
            target.end(cmd);
        }, m_err)) return fail("Offscreen render");
        const auto stats = m_ui.layout().stats();
        m_log.info("Frame {}: nodes = {}, measured = {}, arranged = {}, committed = {}, clicks = {}, focused = {}, hovered = {}, damage = {}, redrawn = {}",
            index, m_ui.layout().node_count(), stats.measured, stats.arranged, stats.committed, m_clicks,
            entity_id(m_focused), entity_id(m_ui.hovered()), m_ui.layout().damage().size(), m_redrawn);
        if (!path) return !m_redrawn && m_ui.layout().damage().empty();
        auto out = alib0::load_entry(path, m_err).open(alib0::OpenMode::Write, alib0::native::Sync{}, m_err);
        if (!out.is_open() || !target.color_image().save(upload, out, ave0::ImageFileFormat::Png, 90, m_err))
            return fail("Save PNG");
        m_log.info("Saved {} ({}x{})", path, m_cfg.width, m_cfg.height);
        return true;
    };
    if (!render(1, "build/aui0-window/frame.png")) return false;
    const auto r = m_ui.get<UIRect>(m_buttons.front())->rect;
    const Point pointer{r.x + r.width / 2, r.y + r.height / 2};
    m_ui.dispatch_pointer_move(pointer);
    m_ui.dispatch_click(pointer);
    focus_next(false);
    m_debug = {.show_borders = true, .show_padding = true};
    m_ui_dirty = true;
    update_status();
    return render(2, "build/aui0-window/frame_debug.png") && render(3, nullptr);
}

bool Application::handle_input(VkExtent2D size) {
    using Key = ave0::KeyCode;
    const auto previous = m_ui.hovered();
    const bool click = m_input.is_mouse_just_pressed(ave0::MouseButton::Left);
    if (!m_window_size.empty()) {
        const auto mouse = m_input.mouse_pos();
        const Point p{mouse.x * size.width / m_window_size.width, mouse.y * size.height / m_window_size.height};
        m_ui.dispatch_pointer_move(p);
        if (click) m_ui.dispatch_click(p);
    }
    const bool borders = m_input.is_key_just_pressed(Key::D);
    const bool padding = m_input.is_key_just_pressed(Key::P);
    const bool rotate = m_input.is_key_just_pressed(Key::R);
    const bool tab = m_input.is_key_just_pressed(Key::Tab);
    const bool backend = m_input.is_key_just_pressed(Key::B);
    if (backend) {
        const auto kind = m_pool.backend_kind();
        const auto next = kind == Kind::FastEdtSdf ? Kind::BitmapAtlas : kind == Kind::BitmapAtlas ? Kind::FreeTypeSdf :
                          kind == Kind::FreeTypeSdf ? Kind::GpuVectorCurves : Kind::FastEdtSdf;
        m_renderer.wait_idle();
        if (!m_pool.switch_backend(next, m_err)) return fail("Switch glyph backend");
        if (m_ui_target.valid() && !create_text_pass()) return false;
        refresh_measurer();
        m_ui_dirty = true;
    }
    if (borders || padding) m_ui_dirty = true;
    if (borders) m_debug.show_borders = !m_debug.show_borders;
    if (padding) m_debug.show_padding = !m_debug.show_padding;
    if (rotate) {
        auto style = m_rotated->style;
        style.rotation = style.rotation == 12 ? 0 : style.rotation == 0 ? -15 : 12;
        m_ui.set_style(m_rotated, style);
    }
    if (tab) focus_next(m_input.is_key_down(Key::LeftShift) || m_input.is_key_down(Key::RightShift));
    if (previous != m_ui.hovered() || click || borders || padding || rotate || tab || backend) update_status();
    m_input.end_frame();
    return true;
}

bool Application::run_windowed() {
    using Clock = std::chrono::steady_clock;
    while (!m_window.should_close()) {
        m_window.poll_events();
        if (m_window.should_close() || m_input.is_key_just_pressed(ave0::KeyCode::Escape)) break;
        const auto fb = m_window.framebuffer_size();
        if (fb.empty()) {
            m_input.end_frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        const auto extent = m_profile.swapchain().extent();
        if (m_renderer.swapchain_dirty() || fb.width != extent.width || fb.height != extent.height) {
            const auto format = m_profile.swapchain().format();
            if (!m_renderer.recreate_swapchain(fb, m_err)) return fail("Resize");
            if (format != m_profile.swapchain().format() && !create_ui_pass()) return false;
        }
        const auto size = m_profile.swapchain().extent();
        if (!handle_input(size)) return false;
        m_ui.tick(std::chrono::duration<double>(Clock::now().time_since_epoch()).count());
        if (!update_texture(size)) return false;
        auto frame = m_renderer.acquire_frame();
        if (!frame) {
            const auto status = m_renderer.last_acquire_result();
            if (m_renderer.swapchain_dirty() || status == VK_TIMEOUT || status == VK_NOT_READY) continue;
            m_log.error("Frame acquisition failed: {}", static_cast<int>(status));
            return false;
        }
        frame.begin(0, 0, 0, 1);
        draw(frame);
        frame.end();
        if (frame.state() == ave0::FrameState::Failed) {
            m_log.error("Frame failed: {}", static_cast<int>(frame.result()));
            return false;
        }
    }
    return true;
}

int Application::run() {
    if (m_cfg.headless) return render_offscreen() ? 0 : 1;
    const bool ok = run_windowed();
    m_renderer.wait_idle();
    return ok ? 0 : 1;
}
} // namespace aui_window

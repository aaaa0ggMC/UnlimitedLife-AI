#include <aui0/layout.h>
namespace aui0::ui { using layout::UINode; }
#include <aui0/render/renderer.h>
#include <aui0/render/shaders.h>
#include <aui0/ui/canvas.h>
#include <ave0/reflect/vertex.h>
#include <ave0/render/command_context.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <vector>

namespace aui0::render {
using namespace aui0::layout;
using namespace aui0::ui;

namespace {
    void add_region(std::vector<Rect>& regions, Rect r) {
        // Restart after each union: the larger bounds can reach earlier regions.
        for (size_t i = 0; i < regions.size();) {
            const Rect b = regions[i];
            if (r.x > b.x+b.width || b.x > r.x+r.width || r.y > b.y+b.height || b.y > r.y+r.height) {
                ++i;
                continue;
            }
            const float x = std::min(r.x, b.x), y = std::min(r.y, b.y);
            r = {x, y, std::max(r.x+r.width, b.x+b.width)-x, std::max(r.y+r.height, b.y+b.height)-y};
            regions[i] = regions.back();
            regions.pop_back();
            i = 0;
        }
        regions.push_back(r);
    }

    VkRect2D pixel_rect(Rect r) {
        return {{int(r.x), int(r.y)}, {ave0::u32(r.width), ave0::u32(r.height)}};
    }

    using Kind = ave0::GlyphBackendKind;
    struct alignas(32) RectInstance {
        glm::vec2 center {}, size {};
        glm::vec4 fill0 {}, fill1 {}, border {}, border_widths {}, params {};
    };
    static_assert(sizeof(RectInstance) == 96);

    struct RectPushConstants {
        glm::vec2 inv_viewport {}, mask_origin {}, mask_size {}, mask_cs {1.f, 0.f};
    };
    static_assert(sizeof(RectPushConstants) == 32);

    struct TextPushConstants {
        glm::vec2 inv_viewport {}, offset {};
        ave0::f32 zoom {1.f}, param0 {.9f}, param1 {}, param2 {.9f};
        glm::vec2 mask_origin {}, mask_size {}, mask_cs {1.f, 0.f};
    };
    static_assert(sizeof(TextPushConstants) == 56);
    static_assert(sizeof(ave0::DefaultGlyphInstance) == 64);

    void apply_mask(auto& pc, const Clip* mask) {
        if (!mask) return;
        const auto& t = mask->transform;
        pc.mask_origin = {t.tx, t.ty};
        pc.mask_size = {mask->size.width, mask->size.height};
        pc.mask_cs = {t.c, t.s};
    }

    struct alignas(8) PolyVertex {
        glm::vec2 pos;
        glm::vec4 color;
    };
    static_assert(sizeof(PolyVertex) == 24);

    bool tessellate(const VectorCanvas& canvas, float cw, float ch, auto map, auto linear,
                    std::vector<PolyVertex>& out, std::size_t limit) {
        auto quad = [&](PolyVertex a, PolyVertex b, PolyVertex c, PolyVertex d) {
            if (out.size() + 6 > limit) return false;
            out.insert(out.end(), {a,b,c, a,c,d});
            return true;
        };
        for (const auto& cmd : canvas.commands) {
            const auto& pts = cmd.points;
            if (pts.empty()) continue;
            auto screen = [&](Point p) {
                const auto q = map(cmd.normalized ? p.x*cw : p.x, cmd.normalized ? p.y*ch : p.y);
                return glm::vec2(q.x, q.y);
            };
            const auto color = linear(cmd.color);
            if (cmd.kind == CanvasCmdKind::Circle) {
                const auto center = screen(pts.front());
                auto disk = [&](float radius, glm::vec4 fill) {
                    if (radius <= 0 || fill.a <= 0) return true;
                    if (out.size() + 72 > limit) return false;
                    auto prev = center + glm::vec2(radius, 0);
                    for (int i = 1; i <= 24; ++i) {
                        const float a = i * std::numbers::pi_v<float> / 12;
                        const auto next = center + radius * glm::vec2(std::cos(a), std::sin(a));
                        out.insert(out.end(), {{center,fill}, {prev,fill}, {next,fill}});
                        prev = next;
                    }
                    return true;
                };
                if (cmd.stroke_width > 0 && cmd.stroke.a && !disk(cmd.width + cmd.stroke_width, linear(cmd.stroke))) return false;
                if (!disk(cmd.width, color)) return false;
                continue;
            }
            const auto bottom = linear(cmd.color_bottom);
            for (std::size_t i = 1; i < pts.size(); i += cmd.kind == CanvasCmdKind::Line ? 2 : 1) {
                const auto a = screen(pts[i-1]), b = screen(pts[i]);
                if (cmd.kind == CanvasCmdKind::Area) {
                    const auto c = screen({pts[i].x, cmd.baseline_y}), d = screen({pts[i-1].x, cmd.baseline_y});
                    if (!quad({a,color}, {b,color}, {c,bottom}, {d,bottom})) return false;
                    continue;
                }
                const float len = glm::length(b-a);
                if (!std::isfinite(len) || len <= .0001f || cmd.width <= 0) continue;
                const auto dir = (b-a)/len;
                const auto normal = glm::vec2(-dir.y, dir.x) * (cmd.width*.5f);
                const float dash = cmd.dash > .5f ? cmd.dash : len;
                for (double t = 0; t < len; t += 2.0*dash) {
                    const auto p = a + dir*float(t), q = a + dir*std::min(len, float(t+dash));
                    if (!quad({p-normal,color}, {q-normal,color}, {q+normal,color}, {p+normal,color})) return false;
                }
            }
        }
        return true;
    }

    struct TransitionPushConstants {
        float progress, aspect;
        float origin[2];
        float softness;
        std::uint32_t kind;
        float pad[2] {};
    };
    static_assert(sizeof(TransitionPushConstants) == 32);

    ave0::OffscreenTargetCreateInfo layer_info(VkExtent2D size) {
        using ave0::ImageUsage;
        return {.width = size.width, .height = size.height, .color_format = ave0::Format::R8G8B8A8Srgb,
                .color_usage = ImageUsage::ColorAttachment | ImageUsage::Sampled |
                               ImageUsage::TransferSrc | ImageUsage::TransferDst};
    }

    enum class RunKind { Rect, Poly, Text, Custom };
    struct DrawRun {
        RunKind kind;
        VkRect2D scissor;
        const Clip* mask;
        ave0::u32 first, count;
        const UINode* node {};
        CustomDraw* custom {};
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

    struct LineSpan { float x, y_baseline, width; };

    float font_size_px(const Text& text) { return std::clamp(text.scale * 8.f, 6.f, 256.f); }

    Size layout_text_glyphs(ave0::GlyphPool& pool, ave0::FontId font_id, const Text& text,
                            float max_width, std::vector<GlyphPlacement>* out_glyphs = nullptr,
                            std::vector<LineSpan>* spans = nullptr,
                            const TextSelection* selection = nullptr,
                            std::vector<Rect>* out_sel_rects = nullptr) {
        const float px = font_size_px(text);
        const float step = px * (std::isfinite(text.line_height) && text.line_height > 0 ? text.line_height : 1.f);
        const bool bounded = max_width > 0 && max_width < 1e20f;
        const bool want_sel = selection && out_sel_rects && selection->start < selection->end;
        std::vector<char32_t> chars;
        std::vector<std::size_t> char_bytes;
        if (want_sel) {
            chars.reserve(text.content.size());
            char_bytes.reserve(text.content.size() + 1);
            const std::string_view sv = text.content;
            for (std::size_t i = 0; i < sv.size();) {
                char_bytes.push_back(i);
                const auto b0 = static_cast<unsigned char>(sv[i]);
                char32_t cp = 0xFFFD;
                std::size_t len = 1;
                if (b0 < 0x80) {
                    cp = b0;
                } else if ((b0 & 0xE0) == 0xC0 && i + 1 < sv.size()) {
                    cp = ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(sv[i + 1]) & 0x3Fu);
                    len = 2;
                } else if ((b0 & 0xF0) == 0xE0 && i + 2 < sv.size()) {
                    cp = ((b0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(sv[i + 1]) & 0x3Fu) << 6)
                       | (static_cast<unsigned char>(sv[i + 2]) & 0x3Fu);
                    len = 3;
                } else if ((b0 & 0xF8) == 0xF0 && i + 3 < sv.size()) {
                    cp = ((b0 & 0x07u) << 18) | ((static_cast<unsigned char>(sv[i + 1]) & 0x3Fu) << 12)
                       | ((static_cast<unsigned char>(sv[i + 2]) & 0x3Fu) << 6)
                       | (static_cast<unsigned char>(sv[i + 3]) & 0x3Fu);
                    len = 4;
                }
                chars.push_back(cp);
                i += len;
            }
            char_bytes.push_back(sv.size());
        } else {
            chars = ave0::GlyphPool::decode_utf8(text.content);
        }
        std::vector<ave0::ResolvedGlyph> glyphs;
        glyphs.reserve(chars.size());
        for (auto cp : chars)
            glyphs.push_back(cp == U'\n' ? ave0::ResolvedGlyph{} : pool.resolve(font_id, cp, px));

        if (out_glyphs) out_glyphs->clear();
        if (spans) spans->clear();
        if (out_sel_rects) out_sel_rects->clear();
        std::size_t start = 0, lines = 0, space = 0;
        float width = 0, widest = 0, before_space = 0;
        auto finish = [&](std::size_t end, float line_width, bool had_newline) {
            widest = std::max(widest, line_width);
            if (out_glyphs || spans || want_sel) {
                const float extra = bounded ? max_width - line_width : 0.f;
                float pen = text.align == TextAlign::End ? extra : text.align == TextAlign::Center ? extra / 2 : 0;
                const float line_start_x = pen;
                const float baseline = lines * step + px * .85f;
                if (spans) spans->push_back({pen, baseline, line_width});
                float sel_x0 = -1.f, sel_x1 = -1.f;
                const std::size_t line_b0 = want_sel ? char_bytes[start] : 0;
                const std::size_t line_b1 = want_sel ? char_bytes[had_newline ? end + 1 : end] : 0;
                const bool overlaps = want_sel && selection->start < line_b1 && selection->end > line_b0;
                if (overlaps && selection->start <= line_b0) sel_x0 = line_start_x;
                for (auto j = start; j < end; ++j) {
                    if (overlaps) {
                        if (sel_x0 < 0.f && char_bytes[j] >= selection->start) sel_x0 = pen;
                        if (sel_x1 < 0.f && char_bytes[j] >= selection->end) sel_x1 = pen;
                    }
                    const auto& g = glyphs[j];
                    if (out_glyphs && g.drawable) out_glyphs->push_back({g, pen + g.bearing_x, baseline - g.bearing_y});
                    pen += g.advance;
                }
                if (overlaps) {
                    if (sel_x0 < 0.f) sel_x0 = pen;
                    if (sel_x1 < 0.f) sel_x1 = pen + (had_newline && selection->end > char_bytes[end] ? px * 0.35f : 0.f);
                    if (sel_x1 > sel_x0) out_sel_rects->push_back({sel_x0, lines * step, sel_x1 - sel_x0, step});
                }
            }
            ++lines;
            width = 0;
        };
        for (std::size_t i = 0; i < chars.size();) {
            const auto cp = chars[i];
            if (cp == U'\n') {
                finish(i, width, true);
                start = ++i;
                continue;
            }
            if (cp == U' ') {
                space = i;
                before_space = width;
            }
            if (text.wrap && bounded && i > start && width + glyphs[i].advance > max_width) {
                if (cp < 0x2E80 && space > start) {
                    finish(space, before_space, false);
                    i = space + 1;
                } else {
                    finish(i, width, false);
                }
                start = i;
                continue;
            }
            width += glyphs[i++].advance;
        }
        finish(chars.size(), width, false);
        return {widest, lines * step};
    }

    ave0::GraphicsPassDesc layer_desc(const ave0::OffscreenTarget& target, ave0::u32 push_size) {
        ave0::GraphicsPassDesc desc {};
        desc.color_format = target.color_format();
        desc.render_pass = target.render_pass();
        desc.cull_mode = ave0::to_vk(ave0::CullMode::None);
        desc.depth_test = desc.depth_write = false;
        desc.blend_enable = true;
        desc.push_constants = {{ave0::to_vk(ave0::ShaderStage::Vertex | ave0::ShaderStage::Fragment), 0, push_size}};
        return desc;
    }

    bool create_pass(ave0::GraphicsPass& pass, ave0::Device& device, std::span<const std::byte> vert_spv,
                     std::span<const std::byte> frag_spv, const ave0::GraphicsPassDesc& desc, alib0::Reporter rep) {
        auto vert_io = alib0::load_entry_from_memory_view(vert_spv, "aui0:vert.spv").open();
        auto frag_io = alib0::load_entry_from_memory_view(frag_spv, "aui0:frag.spv").open();
        return pass.create(device, vert_io, frag_io, desc, rep);
    }
}

bool UIRenderer::init(ave0::RenderProfile& profile, Context& ctx, UIRendererConfig cfg, alib0::Reporter rep) {
    shutdown();
    m_profile = &profile;
    m_ctx = &ctx;
    m_clear_color = cfg.clear_color;
    auto fail = [this] { shutdown(); return false; };
    if (cfg.external_glyph_pool) {
        m_pool = cfg.external_glyph_pool;
        m_font_id = cfg.external_font_id;
    } else {
        m_owns_pool = true;
        if (!m_owned_pool.init(profile, cfg.text_backend, rep)) return fail();
        for (auto path : {cfg.font_path.c_str(), "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                          "/usr/share/fonts/noto/NotoSans-Regular.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf"}) {
            if (*path && m_owned_pool.add_font("default", alib0::load_entry(path), alib0::Reporter::silent())) {
                m_pool = &m_owned_pool;
                m_font_id = m_owned_pool.find_font("default");
                break;
            }
        }
        if (!m_pool) {
            rep.report(ave0::ErrorAve::InvalidArgument, "UIRenderer: no usable font; specify font_path");
            return fail();
        }
    }
    m_has_cjk = m_pool->resolve(m_font_id, U'中', 16.f).valid;
    auto& device = profile.device();
    if (!m_sampler.create(device, {}, rep) ||
        !m_descriptors.create(device, {.max_sets = 4, .pool_sizes = {{ave0::to_vk(ave0::DescriptorType::CombinedImageSampler), 4}}}, rep) ||
        !rebuild_composite_pass(rep)) return fail();
    m_composite_set = m_descriptors.allocate(m_composite_pass.descriptor_set_layout(), rep);
    if (!m_composite_set ||
        !m_rect_arena.create(device, std::max<std::size_t>(512 * 1024, cfg.max_rects * sizeof(RectInstance)), ave0::BufferUsage::Vertex, rep) ||
        !m_poly_arena.create(device, cfg.max_poly_vertices * sizeof(PolyVertex), ave0::BufferUsage::Vertex, rep) ||
        !m_text_arena.create(device, cfg.max_glyphs * sizeof(ave0::DefaultGlyphInstance), ave0::BufferUsage::Vertex, rep))
        return fail();
    bind_measurer();
    m_dirty = true;
    return true;
}

void UIRenderer::shutdown() noexcept {
    if (m_ctx) m_ctx->set_text_measurer({});
    if (m_profile) (void)m_profile->device().wait_idle();
    m_text_pass.destroy();
    m_rect_pass.destroy();
    m_poly_pass.destroy();
    cancel_transition();
    m_transition_set = {};
    m_transition_pass.destroy();
    m_prev_target.destroy();
    m_target.destroy();
    m_text_arena.destroy();
    m_rect_arena.destroy();
    m_poly_arena.destroy();
    m_composite_set = {};
    m_descriptors.destroy();
    m_composite_pass.destroy();
    m_sampler.destroy();
    if (m_owns_pool) m_owned_pool.shutdown();
    m_pool = nullptr;
    m_profile = nullptr;
    m_ctx = nullptr;
    m_font_id = 0;
    m_owns_pool = m_has_cjk = m_redrawn = false;
    m_partial_redrawn = false;
    m_prev_flash_rects.clear();
    m_repaint_gen = 0;
    m_dirty = true;
    m_last_debug = {};
    m_last_rects = m_last_glyphs = m_last_draws = 0;
}

Kind UIRenderer::text_backend() const noexcept {
    return m_pool ? m_pool->backend_kind() : Kind::GpuVectorCurves;
}

std::string_view UIRenderer::text_backend_id() const noexcept {
    return ave0::glyph_backend_id(text_backend()).view();
}

bool UIRenderer::switch_text_backend(Kind kind, alib0::Reporter rep) {
    if (!valid() || m_profile->device().wait_idle() != VK_SUCCESS || !m_pool->switch_backend(kind, rep)) return false;
    m_dirty = true;
    bind_measurer();
    return !m_target.valid() || create_text_pass(rep);
}

void UIRenderer::bind_measurer() {
    m_ctx->set_text_measurer({this, [](void* data, const Text& text, float width) noexcept -> Size {
        auto& renderer = *static_cast<UIRenderer*>(data);
        try {
            return layout_text_glyphs(*renderer.m_pool, renderer.m_font_id, text, width);
        } catch (...) { return {}; }
    }});
}

bool UIRenderer::rebuild_composite_pass(alib0::Reporter rep) {
    if (!m_profile) return false;
    ave0::GraphicsPassDesc desc {};
    desc.depth_test = desc.depth_write = false;
    desc.blend_enable = true;
    desc.cull_mode = ave0::to_vk(ave0::CullMode::None);
    desc.bindings = {ave0::DescriptorBinding::combined_image_sampler(0)};
    if (m_profile->headless()) {
        const auto& target = m_profile->offscreen_target();
        desc.color_format = target.color_format();
        desc.depth_format = target.depth_format();
        desc.render_pass = target.render_pass();
    } else {
        desc.color_format = m_profile->swapchain().format();
        desc.depth_format = m_profile->depth_image().format();
        desc.render_pass = m_profile->device().using_dynamic_rendering() ? VK_NULL_HANDLE : m_profile->render_pass().handle();
    }
    m_composite_pass.destroy();
    m_transition_pass.destroy();
    if (!create_pass(m_composite_pass, m_profile->device(), fullscreen_vert_spv(), composite_frag_spv(), desc, rep))
        return false;
    desc.bindings.push_back(ave0::DescriptorBinding::combined_image_sampler(1));
    desc.push_constants = {{ave0::to_vk(ave0::ShaderStage::Fragment), 0, sizeof(TransitionPushConstants)}};
    if (!create_pass(m_transition_pass, m_profile->device(), fullscreen_vert_spv(), transition_frag_spv(), desc, rep))
        return false;
    m_composite_signature = m_profile->present_rendering_signature();
    return true;
}

bool UIRenderer::create_layer_passes(alib0::Reporter rep) {
    if (!m_rect_pass.valid()) {
        auto desc = layer_desc(m_target, sizeof(RectPushConstants));
        desc.vertex_input = ave0::vertex_layout<RectInstance>().as_instance().build(rep);
        if (!create_pass(m_rect_pass, m_profile->device(), rect_vert_spv(), rect_frag_spv(), desc, rep)) return false;
    }
    if (!m_poly_pass.valid()) {
        auto desc = layer_desc(m_target, sizeof(RectPushConstants));
        desc.vertex_input = ave0::vertex_layout<PolyVertex>().build(rep);
        if (!create_pass(m_poly_pass, m_profile->device(), poly_vert_spv(), poly_frag_spv(), desc, rep)) return false;
    }
    return m_text_pass.valid() || create_text_pass(rep);
}

bool UIRenderer::create_text_pass(alib0::Reporter rep) {
    m_text_pass.destroy();
    auto desc = layer_desc(m_target, sizeof(TextPushConstants));
    desc.vertex_input = ave0::vertex_layout<ave0::DefaultGlyphInstance>().as_instance().build(rep);
    using Binding = ave0::DescriptorBinding;
    if (m_pool->backend_kind() == Kind::GpuVectorCurves) {
        constexpr auto fragment = ave0::to_vk(ave0::ShaderStage::Fragment);
        desc.bindings = {Binding::ssbo(0, fragment), Binding::ssbo(1, fragment), Binding::ssbo(2, fragment)};
    } else {
        desc.bindings = {Binding::combined_image_sampler(0)};
    }
    return create_pass(m_text_pass, m_profile->device(), text_vert_spv(), text_frag_spv(text_backend()), desc, rep);
}

bool UIRenderer::update(VkExtent2D size, const DebugOptions& debug, bool wait_before_redraw, alib0::Reporter rep) {
    return update_impl(VK_NULL_HANDLE, size, debug, wait_before_redraw, rep);
}

bool UIRenderer::record_update(VkCommandBuffer cmd, VkExtent2D size, const DebugOptions& debug, alib0::Reporter rep) {
    if (cmd == VK_NULL_HANDLE) {
        rep.report(ave0::ErrorAve::InvalidArgument, "UIRenderer::record_update requires a valid VkCommandBuffer");
        return false;
    }
    return update_impl(cmd, size, debug, false, rep);
}

bool UIRenderer::update_impl(VkCommandBuffer external_cmd, VkExtent2D size, const DebugOptions& debug,
                             bool wait_before_redraw, alib0::Reporter rep) {
    m_redrawn = false;
    m_partial_redrawn = false;
    if (!valid() || !size.width || !size.height) return false;
    if (m_profile->present_rendering_signature() != m_composite_signature) {
        if (!rebuild_composite_pass(rep)) return false;
    }
    const auto old = m_target.extent();
    const bool resized = !m_target.valid() || old.width != size.width || old.height != size.height;
    m_pool->begin_frame(); // Layout measurement can resolve glyphs too.
    if (!m_ctx->update({float(size.width), float(size.height)})) return false;
    const bool full_redraw = resized || m_dirty || debug != m_last_debug;
    if (!full_redraw && m_ctx->layout().damage().empty()) return true;
    if (full_redraw) m_prev_flash_rects.clear();
    m_dirty = true; // Retry even if layout damage has been consumed on failure.
    auto& device = m_profile->device();
    if (wait_before_redraw && device.wait_idle() != VK_SUCCESS) return false;
    if (resized) {
        cancel_transition();
        if (!m_target.create(device, layer_info(size), rep)) return false;
        m_composite_set.updater().image(0, m_sampler, m_target.color_image()).commit();
    }
    if (!create_layer_passes(rep)) return false;
    m_dirty = full_redraw;
    if (!redraw_layer(external_cmd, size, debug, rep)) {
        m_dirty = true;
        return false;
    }
    m_last_debug = debug;
    m_dirty = false;
    m_redrawn = true;
    return true;
}

bool UIRenderer::start_transition(TransitionDesc desc, alib0::Reporter rep) {
    if (!valid() || !m_target.valid() || !m_transition_pass.valid() || !(desc.duration > 0.0)) return false;
    const auto& src = m_target.color_image();
    if (src.layout() == ave0::to_vk(ave0::ImageLayout::Undefined)) return false;
    auto& device = m_profile->device();
    // A previous transition may still be sampling the snapshot and its descriptor set.
    if (device.wait_idle() != VK_SUCCESS) return false;
    cancel_transition();
    const auto size = m_target.extent();
    const auto old = m_prev_target.extent();
    if (!m_prev_target.valid() || old.width != size.width || old.height != size.height) {
        if (!m_prev_target.create(device, layer_info(size), rep)) return false;
    }
    auto& dst = m_prev_target.color_image();
    if (!m_profile->upload_context().copy_sampled_image(src, dst, rep)) return false;
    if (!m_transition_set) {
        m_transition_set = m_descriptors.allocate(m_transition_pass.descriptor_set_layout(), rep);
        if (!m_transition_set) return false;
    }
    m_transition_set.updater().image(0, m_sampler, dst).image(1, m_sampler, src).commit();
    m_transition = desc;
    m_transition_elapsed = 0.0;
    m_transition_active = true;
    return true;
}

bool UIRenderer::advance_transition(double dt_sec) noexcept {
    if (!m_transition_active) return false;
    m_transition_elapsed += std::max(0.0, dt_sec);
    if (m_transition_elapsed >= m_transition.duration) cancel_transition();
    return m_transition_active;
}

void UIRenderer::draw(VkCommandBuffer cmd) const noexcept {
    if (!m_composite_pass.valid() || !m_target.valid()) return;
    const ave0::GraphicsContext graphics(m_profile->device(), cmd);
    if (m_transition_active && m_prev_target.valid() && m_transition_set.valid()) {
        const auto& pass = m_transition.custom_pass ? *m_transition.custom_pass : m_transition_pass;
        const auto size = m_target.extent();
        const float t = float(std::clamp(m_transition_elapsed / m_transition.duration, 0.0, 1.0));
        const TransitionPushConstants pc{
            std::clamp(m_transition.easing.eval(t), 0.f, 1.f), float(size.width) / size.height,
            {std::clamp(m_transition.origin_x, 0.f, 1.f), std::clamp(m_transition.origin_y, 0.f, 1.f)},
            m_transition.softness, static_cast<std::uint32_t>(m_transition.kind)};
        pass.bind(cmd);
        pass.bind_descriptor_set(cmd, m_transition_set.handle(), 0);
        pass.push_constant(cmd, pc, ave0::to_vk(ave0::ShaderStage::Fragment));
    } else {
        m_composite_pass.bind(cmd);
        m_composite_pass.bind_descriptor_set(cmd, m_composite_set.handle(), 0);
    }
    graphics.draw(3);
}

bool UIRenderer::redraw_layer(VkCommandBuffer external_cmd, VkExtent2D size, const DebugOptions& debug, alib0::Reporter rep) {
    const Rect viewport{0, 0, float(size.width), float(size.height)};
    std::vector<Rect> new_damage;
    float area = 0;
    for (const Rect r : m_ctx->layout().damage()) {
        if (r.empty()) continue;
        const float x = std::max(0.f, std::floor(r.x)-1), y = std::max(0.f, std::floor(r.y)-1);
        const float right = std::min(viewport.width, std::ceil(r.x+r.width)+1);
        const float bottom = std::min(viewport.height, std::ceil(r.y+r.height)+1);
        if (right <= x || bottom <= y) continue;
        area += (right-x)*(bottom-y);
        add_region(new_damage, {x, y, right-x, bottom-y});
    }
    const float limit = viewport.width * viewport.height * .85f;
    bool full_redraw = m_dirty || new_damage.empty() || area >= limit;
    std::vector<Rect> dirty_regions;
    if (!full_redraw) {
        dirty_regions = new_damage;
        if (debug.show_damage)
            for (Rect old : m_prev_flash_rects) add_region(dirty_regions, old);
        area = 0;
        for (Rect r : dirty_regions) area += r.width*r.height;
        full_redraw = area >= limit;
    }
    if (full_redraw) dirty_regions = {viewport};
    std::vector<VkClearRect> clear_rects;
    std::vector<RectInstance> rects;
    std::vector<PolyVertex> polys;
    std::vector<ave0::DefaultGlyphInstance> letters;
    std::vector<GlyphPlacement> glyphs;
    std::vector<LineSpan> spans;
    std::vector<Rect> sel_rects;
    std::vector<DrawRun> runs;
    auto emit_node = [&](UINode* node, Rect region) {
        const auto [sx, sy] = node->world_scale;
        const auto* visual = m_ctx->get<Visual>(node);
        const auto clip = visual && visual->shadow && node->parent ? node->parent->clip : node->ink;
        if (clip.empty() || node->box.empty()) return true;
        const auto x = static_cast<int>(std::max(region.x, std::floor(clip.x)));
        const auto y = static_cast<int>(std::max(region.y, std::floor(clip.y)));
        const auto right = std::min(region.x+region.width, std::ceil(clip.x + clip.width));
        const auto bottom = std::min(region.y+region.height, std::ceil(clip.y + clip.height));
        if (right <= x || bottom <= y) return true;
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
        const float w = node->box.width, h = node->box.height;
        const auto pad = node->style.padding;
        const auto pivot = node->style.pivot;
        auto map = [&](float x, float y) {
            return node->world.map({w*pivot.x + (x-w*pivot.x)*sx, h*pivot.y + (y-h*pivot.y)*sy});
        };
        auto linear = [&](Color c) {
            auto rgba = srgb_to_linear(c);
            rgba.a *= node->world_opacity;
            return rgba;
        };
        const float angle = glm::radians(node->angle);
        auto rect = [&](const Visual& v, Edges inset = {}) {
            const auto center = map((w + inset.left - inset.right)/2, (h + inset.top - inset.bottom)/2);
            const auto bw = v.border_width;
            append(RunKind::Rect, rects.size(), 1);
            rects.push_back({{center.x, center.y}, {(w-inset.horizontal())*sx, (h-inset.vertical())*sy},
                linear(v.background), v.background_to.a ? linear(v.background_to) : glm::vec4(0.f), linear(v.border),
                {bw.top, bw.right, bw.bottom, bw.left}, {angle, v.radius, 0.f, glm::radians(v.gradient_angle_deg)}});
        };
        if (visual && visual->shadow) {
            const auto& s = visual->shadow;
            const auto c = map(w/2, h/2);
            const auto& t = node->world;
            const glm::vec2 center{c.x + t.c*s.offset_x - t.s*s.offset_y, c.y + t.s*s.offset_x + t.c*s.offset_y};
            const glm::vec2 extent{w*sx + 2*s.spread, h*sy + 2*s.spread};
            if (extent.x > 0 && extent.y > 0) {
                append(RunKind::Rect, rects.size(), 1);
                rects.push_back({center, extent, linear(s.color), {}, {}, {},
                    {angle, std::max(0.f, visual->radius+s.spread), std::max(1.f, s.blur*.6f), 0.f}});
            }
        }
        if (visual && (visual->background.a || visual->background_to.a || (visual->border.a && visual->border_width)))
            rect(*visual);
        if (const auto* canvas = m_ctx->get<VectorCanvas>(node); canvas && !canvas->commands.empty()) {
            const auto first = polys.size();
            auto content = [&](float u, float v) { return map(pad.left + u, pad.top + v); };
            if (!tessellate(*canvas, std::max(0.f, w-pad.horizontal()), std::max(0.f, h-pad.vertical()),
                            content, linear, polys, m_poly_arena.capacity()/sizeof(PolyVertex))) {
                rep.report(ave0::ErrorAve::InvalidArgument, "UI polygon vertex capacity exceeded");
                return false;
            }
            append(RunKind::Poly, first, polys.size()-first);
        }
        if (auto* cd = m_ctx->get<CustomDraw>(node); cd && cd->draw)
            runs.push_back({RunKind::Custom, scissor, mask, 0, 0, node, cd});
        if (auto* text = m_ctx->get<Text>(node); text && text->color.a && !text->content.empty()) {
            const bool decorated = text->underline || text->strikethrough;
            const auto* sel = m_ctx->get<TextSelection>(node);
            const bool has_sel = sel && sel->start < sel->end && sel->color.a > 0;
            layout_text_glyphs(*m_pool, m_font_id, *text, std::max(0.f, w-pad.horizontal()),
                               &glyphs, decorated ? &spans : nullptr,
                               has_sel ? sel : nullptr, has_sel ? &sel_rects : nullptr);
            if (has_sel && !sel_rects.empty()) {
                const auto sel_col = linear(sel->color);
                for (const auto& sr : sel_rects) {
                    const auto p = map(pad.left + sr.x + sr.width * .5f, pad.top + sr.y + sr.height * .5f);
                    append(RunKind::Rect, rects.size(), 1);
                    rects.push_back({{p.x, p.y}, {sr.width * sx, sr.height * sy}, sel_col, {}, {}, {}, {angle, 0, 0, 0}});
                }
            }
            const auto color = linear(text->color);
            append(RunKind::Text, letters.size(), glyphs.size());
            for (const auto& [g, gx, gy] : glyphs) {
                const auto sc = map(pad.left + gx + g.width / 2, pad.top + gy + g.height / 2);
                letters.push_back({.pos = {sc.x - g.width*sx / 2, sc.y - g.height*sy / 2},
                    .size = {g.width*sx, g.height*sy}, .uv_or_em = g.uv_or_em, .color = color,
                    .rotation_rad = angle, .resource_id = g.resource_id});
            }
            if (decorated) {
                const float px = font_size_px(*text);
                const float thickness = std::max(1.f, px * .07f);
                for (const auto& span : spans) {
                    if (span.width <= 0) continue;
                    auto line = [&](float dy) {
                        const auto p = map(pad.left + span.x + span.width * .5f, pad.top + span.y_baseline + dy);
                        append(RunKind::Rect, rects.size(), 1);
                        rects.push_back({{p.x, p.y}, {span.width*sx, thickness*sy}, color, {}, {}, {}, {angle, 0, 0, 0}});
                    };
                    if (text->underline) line(std::max(2.f, px * .14f));
                    if (text->strikethrough) line(-px * .30f);
                }
            }
        }
        if (debug.show_borders && node != m_ctx->scene_root()) {
            const auto color = angle != 0 ? debug.rotated_color :
                node->next_layer.empty() ? debug.leaf_color : debug.container_color;
            rect({.border = color, .border_width = debug.border_width});
        }
        if (debug.show_padding && pad && w > pad.horizontal() && h > pad.vertical())
            rect({.border = debug.padding_color, .border_width = debug.border_width}, pad);
        return true;
    };
    // Engine::repaint() covers only original damage. Replay in the same paint
    // order for padded edges, merged gaps and previous flashes as well.
    std::vector<UINode*> stack, ordered;
    for (Rect region : dirty_regions) {
        if (!full_redraw) clear_rects.push_back({pixel_rect(region), 0, 1});
        stack.push_back(m_ctx->scene_root());
        while (!stack.empty()) {
            auto* node = stack.back();
            stack.pop_back();
            const auto [sx, sy] = node->world_scale;
            if (!node->placed || node->style.hidden || node->world_opacity <= .001f || sx <= .001f || sy <= .001f) continue;
            auto intersects = [&](Rect r) {
                return !r.empty() && r.x < region.x+region.width && r.y < region.y+region.height &&
                       r.x+r.width > region.x && r.y+r.height > region.y;
            };
            // Ink includes the style outset; a shadow's parent clip alone can span the whole UI.
            if ((full_redraw || intersects(node->ink)) && !emit_node(node, region)) return false;
            if (full_redraw || intersects(node->clip)) {
                if (!node->has_z_children) {
                    stack.insert(stack.end(), node->next_layer.rbegin(), node->next_layer.rend());
                } else {
                    ordered.assign(node->next_layer.begin(), node->next_layer.end());
                    std::stable_sort(ordered.begin(), ordered.end(), [](auto* a, auto* b) noexcept {
                        return a->style.z_order < b->style.z_order;
                    });
                    stack.insert(stack.end(), ordered.rbegin(), ordered.rend());
                }
            }
        }
    }
    ++m_repaint_gen;
    if (debug.show_damage) {
        if (new_damage.empty()) new_damage.push_back(viewport);
        constexpr Color fills[]{Color::rgba(255,50,70,56), Color::rgba(255,40,140,56), Color::rgba(255,95,45,56)};
        constexpr Color borders[]{Color::rgba(255,70,90,220), Color::rgba(255,70,165,220), Color::rgba(255,115,65,220)};
        const auto tone = m_repaint_gen % 3;
        for (Rect r : new_damage) {
            runs.push_back({RunKind::Rect, pixel_rect(r), nullptr, ave0::u32(rects.size()), 1});
            rects.push_back({{r.x+r.width/2, r.y+r.height/2}, {r.width, r.height},
                srgb_to_linear(fills[tone]), {}, srgb_to_linear(borders[tone]), {2, 2, 2, 2}, {}});
        }
    }
    m_pool->flush_uploads();
    auto upload = []<class T>(ave0::MappedLinearArena& arena, const std::vector<T>& instances) {
        arena.reset();
        if (instances.empty()) return true;
        const auto slice = arena.allocate_n<T>(instances.size());
        if (!slice.valid()) return false;
        std::memcpy(slice.cpu, instances.data(), instances.size() * sizeof(T));
        return true;
    };
    if (!upload(m_rect_arena, rects) || !upload(m_poly_arena, polys) || !upload(m_text_arena, letters)) {
        rep.report(ave0::ErrorAve::InvalidArgument, "UI instance capacity exceeded: {} rectangles, {} glyphs",
                   rects.size(), letters.size());
        return false;
    }

    const glm::vec2 inv{1.f / size.width, 1.f / size.height};
    const auto record = [&](VkCommandBuffer cmd) {
        const ave0::GraphicsContext graphics(m_profile->device(), cmd);
        const auto& c = m_clear_color;
        m_target.begin(cmd, c[0], c[1], c[2], c[3], 1.f, 0, !full_redraw);
        if (!full_redraw) graphics.clear_color_attachment(clear_rects, c);
        for (const auto& run : runs) {
            graphics.set_scissor(run.scissor);
            if (run.kind == RunKind::Custom) {
                const DrawContext dc{cmd, run.node, run.scissor, size, run.mask,
                                     run.node->world_opacity, run.node->world_scale};
                run.custom->draw(dc);
                graphics.set_viewport(size);
                continue;
            }
            const bool is_rect = run.kind == RunKind::Rect;
            const bool is_poly = run.kind == RunKind::Poly;
            const auto& arena = is_rect ? m_rect_arena : is_poly ? m_poly_arena : m_text_arena;
            graphics.bind_vertex_buffer(arena.buffer());
            if (is_rect || is_poly) {
                auto& pass = is_poly ? m_poly_pass : m_rect_pass;
                pass.bind(cmd);
                RectPushConstants pc{.inv_viewport = inv};
                apply_mask(pc, run.mask);
                pass.push_constant(cmd, pc);
            } else {
                m_text_pass.bind(cmd);
                m_text_pass.bind_descriptor_set(cmd, m_pool->descriptor_set(), 0);
                TextPushConstants pc{.inv_viewport = inv};
                const auto backend = text_backend();
                if (backend == Kind::GpuVectorCurves) pc.param1 = 1.f;
                else if (backend == Kind::FastEdtSdf || backend == Kind::FreeTypeSdf) pc.param0 = 0.55f;
                apply_mask(pc, run.mask);
                m_text_pass.push_constant(cmd, pc);
            }
            if (is_poly) graphics.draw(run.count, 1, run.first);
            else graphics.draw(6, run.count, 0, run.first);
        }
        m_target.end(cmd);
    };
    if (external_cmd != VK_NULL_HANDLE) {
        record(external_cmd);
    } else if (!m_profile->upload_context().submit_immediate(record, rep)) {
        return false;
    }
    m_partial_redrawn = !full_redraw;
    if (debug.show_damage) m_prev_flash_rects = std::move(new_damage);
    else m_prev_flash_rects.clear();
    m_last_rects = rects.size();
    m_last_glyphs = letters.size();
    m_last_draws = runs.size();
    return true;
}

} // namespace aui0::render

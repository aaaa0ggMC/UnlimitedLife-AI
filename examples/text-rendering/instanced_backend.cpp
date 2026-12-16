#include "instanced_backend.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <numbers>

namespace text_playground {

    namespace {
        constexpr ave0::f32 kRadToDeg = 180.0f / std::numbers::pi_v<ave0::f32>;

        std::string resolve_default_font_path() {
            static constexpr const char* kCandidates[] = {
                "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
                "/usr/share/fonts/noto/NotoSans-Regular.ttf",
                "/usr/share/fonts/TTF/DejaVuSans.ttf"
            };
            for (const char* p : kCandidates) {
                if (std::filesystem::exists(p)) return p;
            }
            return "/usr/share/fonts/TTF/DejaVuSans.ttf";
        }
    } // namespace

    auto InstancedTextBackend::setup(ave0::RenderProfile& profile, bool enable_imgui_preview, alib0::Reporter rep) -> bool {
        m_profile = &profile;
        m_show_rich_demo = enable_imgui_preview;

        if (!m_pool.init(profile, m_kind, rep)) return false;

        const std::string font_path = resolve_default_font_path();
        if (!m_pool.add_font("default", alib0::load_entry(font_path, rep), rep)) return false;
        if (std::filesystem::exists("/usr/share/fonts/TTF/DejaVuSansMono.ttf")) {
            (void)m_pool.add_font("mono", alib0::load_entry("/usr/share/fonts/TTF/DejaVuSansMono.ttf", alib0::Reporter::silent()), alib0::Reporter::silent());
        }

        if (!m_instance_arena.create(profile.device(), 32768u * sizeof(ave0::DefaultGlyphInstance),
                                     ave0::BufferUsage::Vertex, rep)) {
            return false;
        }

        return rebuild_pass(rep);
    }

    bool InstancedTextBackend::rebuild_pass(alib0::Reporter rep) {
        if (!m_profile) return false;
        auto& dev = m_profile->device();
        (void)dev.wait_idle();
        m_pass.destroy();

        const auto vertex_input = ave0::vertex_layout<ave0::DefaultGlyphInstance>().as_instance().build(rep);
        const auto push_layout = ave0::constant_layout<ave0::DefaultTextPushConstants>().build();

        ave0::GraphicsPassDesc desc {};
        desc.vertex_input = vertex_input;
        if (m_pool.backend_kind() == ave0::GlyphBackendKind::GpuVectorCurves) {
            desc.bindings = ave0::parse_descriptor_bindings(
                R"([["ssbo", 0, "fragment"], ["ssbo", 1, "fragment"], ["ssbo", 2, "fragment"]])",
                VK_SHADER_STAGE_FRAGMENT_BIT, rep);
        } else {
            desc.bindings = ave0::parse_descriptor_bindings(
                R"([["sampler", 0, "fragment"]])",
                VK_SHADER_STAGE_FRAGMENT_BIT, rep);
        }
        desc.push_constants = {
            VkPushConstantRange {
                .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                .offset = 0,
                .size = static_cast<ave0::u32>(push_layout.total_size)
            }
        };
        desc.cull_mode = VK_CULL_MODE_NONE;
        desc.depth_test = false;
        desc.depth_write = false;
        desc.blend_enable = true;

        if (m_profile->headless() && m_profile->has_offscreen_target()) {
            const auto& target = m_profile->offscreen_target();
            if (dev.using_dynamic_rendering()) {
                desc.color_format = target.color_format();
                if (target.has_depth()) desc.depth_format = target.depth_format();
            } else {
                desc.render_pass = target.render_pass();
            }
        } else {
            if (dev.using_dynamic_rendering()) {
                desc.color_format = m_profile->swapchain().format();
            } else {
                desc.render_pass = m_profile->render_pass().handle();
            }
        }

        const auto shaders = m_pool.default_shaders();
        auto vert_io = alib0::load_entry(shaders.vert_spv.view(), rep).open();
        auto frag_io = alib0::load_entry(shaders.frag_spv.view(), rep).open();
        return m_pass.create(dev, vert_io, frag_io, desc, rep);
    }

    void InstancedTextBackend::rebuild_rich_demo() {
        m_rich_demo = m_pool.load("UnlimitedLife-AI 富文本逐字演示: 中文 A B 2026!", ave0::TextStyle {
            .font_size = 36.0f,
            .font_name = "default",
            .color     = { 0.92f, 0.95f, 1.0f, 1.0f }
        });
        m_rich_demo.set_position({ 48.0f, 760.0f });
        m_rich_demo_initialized = true;
    }

    auto InstancedTextBackend::shutdown() -> void {
        if (m_profile && m_profile->device().valid()) {
            (void)m_profile->device().wait_idle();
        }
        m_slots.clear();
        m_batch.clear();
        m_instance_arena.destroy();
        m_pass.destroy();
        m_pool.shutdown();
        m_profile = nullptr;
    }

    auto InstancedTextBackend::reset_for_benchmark() -> void {
        m_slots.clear();
        m_batch.clear();
        m_pool.reset_cache();
        m_last_layout_ms = 0.0;
        m_total_layout_ms = 0.0;
        m_layout_frames = 0;
        m_last_quads = 0;
    }

    auto InstancedTextBackend::collect_metrics() const -> BackendPerfMetrics {
        const auto sm = m_pool.metrics();
        BackendPerfMetrics m {};
        m.cached_glyphs = sm.cached_glyphs;
        m.cache_hits = sm.cache_hits;
        m.cache_misses = sm.cache_misses;
        m.repacks = sm.repacks;
        m.evicted_glyphs = sm.evicted_glyphs;
        m.total_repack_ms = sm.total_repack_ms;
        m.last_layout_ms = m_last_layout_ms;
        m.avg_layout_ms = m_layout_frames > 0 ? (m_total_layout_ms / static_cast<ave0::f64>(m_layout_frames)) : 0.0;
        m.last_quads = m_last_quads;
        m.vram_bytes = sm.vram_bytes;
        return m;
    }

    auto InstancedTextBackend::pre_render(const TextRenderContext& ctx) -> bool {
        if (!m_profile || !m_pass.valid()) return false;

        const auto t0 = std::chrono::steady_clock::now();
        m_pool.begin_frame();
        m_instance_arena.reset();
        m_batch.clear();

        if (m_slots.size() < ctx.items.size()) {
            m_slots.resize(ctx.items.size());
        }

        for (std::size_t i = 0; i < ctx.items.size(); ++i) {
            const auto& item = ctx.items[i];
            if (item.text.empty()) continue;

            auto& slot = m_slots[i];
            const glm::vec4 col(item.color[0], item.color[1], item.color[2], item.color[3]);
            const bool text_changed = (slot.text.empty() && !item.text.empty())
                                   || (slot.last_utf8 != item.text)
                                   || (std::abs(slot.last_font_size - item.font_size_px) > 0.01f);

            if (text_changed) {
                slot.last_utf8.assign(item.text);
                slot.last_font_size = item.font_size_px;
                slot.last_color = col;
                slot.text = m_pool.load(item.text, ave0::TextStyle {
                    .font_size = item.font_size_px,
                    .font_name = "default",
                    .color     = col
                });
                if (item.rich_per_char) {
                    const std::size_t n = slot.text.size();
                    for (std::size_t ci = 0; ci < n; ++ci) {
                        const ave0::f32 t = n > 1
                            ? (static_cast<ave0::f32>(ci) / static_cast<ave0::f32>(n - 1))
                            : 0.0f;
                        // 彩虹色相渐变
                        const ave0::f32 h = t * 6.2831853f;
                        slot.text[ci].color = glm::vec4(
                            0.55f + 0.45f * std::sin(h),
                            0.55f + 0.45f * std::sin(h + 2.0943951f),
                            0.55f + 0.45f * std::sin(h + 4.1887902f),
                            1.0f
                        );
                        // 逐字交替旋转（-18° ~ +18°）
                        slot.text[ci].rotation = 18.0f * std::sin(static_cast<ave0::f32>(ci) * 0.95f);
                        // 逐字差异化斜体、字号、字距与粗细
                        const std::size_t mode = ci % 4;
                        if (mode == 0) {
                            slot.text[ci].size = item.font_size_px * 1.24f;
                            slot.text[ci].bold = 0.06f;
                            slot.text[ci].padding = 3.0f;
                        } else if (mode == 1) {
                            slot.text[ci].italic = 0.28f;
                            slot.text[ci].size = item.font_size_px * 0.92f;
                            slot.text[ci].padding = 5.0f;
                        } else if (mode == 2) {
                            slot.text[ci].italic = -0.16f;
                            slot.text[ci].size = item.font_size_px * 1.08f;
                            slot.text[ci].padding = 2.0f;
                        } else {
                            slot.text[ci].size = item.font_size_px * 0.86f;
                            slot.text[ci].padding = 6.0f;
                        }
                    }
                }
            } else if (!item.rich_per_char && slot.last_color != col) {
                slot.last_color = col;
                for (std::size_t ci = 0; ci < slot.text.size(); ++ci) {
                    slot.text[ci].color = col;
                }
            }

            slot.text.set_position({ item.pos.x, item.pos.y + item.font_size_px });
            slot.text.set_rotation(item.rotation_rad * kRadToDeg);
            m_batch.push(slot.text);
        }

        if (m_show_rich_demo && !ctx.headless_bench) {
            if (!m_rich_demo_initialized) rebuild_rich_demo();
            if (m_rich_demo.size() >= 10) {
                m_rich_demo[0].color = glm::vec4(1.0f, 0.35f, 0.35f, 1.0f);
                m_rich_demo[0].size = m_demo_char_size;
                m_rich_demo[1].italic = m_demo_char_italic;
                m_rich_demo[1].color = glm::vec4(0.35f, 0.90f, 1.0f, 1.0f);
                m_rich_demo[2].rotation = m_demo_char_rot;
                m_rich_demo[2].color = glm::vec4(1.0f, 0.82f, 0.25f, 1.0f);
                m_rich_demo[3].padding = m_demo_char_pad;
                m_rich_demo[4].bold = m_demo_char_bold;
                m_rich_demo[4].color = glm::vec4(0.55f, 1.0f, 0.55f, 1.0f);
            }
            m_batch.push(m_rich_demo);
        }

        m_pool.flush_uploads();
        m_frame_instances = m_batch.instance_count();
        m_frame_slice = m_batch.upload(m_instance_arena);

        const auto t1 = std::chrono::steady_clock::now();
        m_last_layout_ms = std::chrono::duration<ave0::f64, std::milli>(t1 - t0).count();
        m_total_layout_ms += m_last_layout_ms;
        ++m_layout_frames;
        m_last_quads = m_frame_instances;
        return false;
    }

    auto InstancedTextBackend::render(const TextRenderContext& ctx) -> void {
        if (!m_profile || !m_pass.valid() || !m_frame_slice.valid() || m_frame_instances == 0) return;
        if (ctx.viewport_width == 0 || ctx.viewport_height == 0) return;

        m_pass.bind(ctx.cmd);
        m_pass.bind_descriptor_set(ctx.cmd, m_pool.descriptor_set(), 0);

        ave0::DefaultTextPushConstants pc {};
        pc.inv_viewport = {
            1.0f / static_cast<ave0::f32>(ctx.viewport_width),
            1.0f / static_cast<ave0::f32>(ctx.viewport_height)
        };
        pc.offset = { ctx.pan_x, ctx.pan_y };
        pc.zoom = ctx.zoom;

        const auto kind = m_pool.backend_kind();
        if (kind == ave0::GlyphBackendKind::BitmapAtlas) {
            pc.param0 = m_alpha_gamma;
        } else if (kind == ave0::GlyphBackendKind::GpuVectorCurves) {
            pc.param0 = m_alpha_gamma;
            pc.param1 = m_curve_dual_axis ? 1.0f : 0.0f;
        } else {
            pc.param0 = m_sdf_softness;
            pc.param1 = m_sdf_outline;
            pc.param2 = 0.90f;
        }
        m_pass.push_constant(ctx.cmd, pc);

        const VkBuffer vb = m_frame_slice.gpu.buffer;
        const VkDeviceSize off = m_frame_slice.gpu.offset;
        vkCmdBindVertexBuffers(ctx.cmd, 0, 1, &vb, &off);
        vkCmdDraw(ctx.cmd, 6u, m_frame_instances, 0u, 0u);
    }

    auto InstancedTextBackend::on_ui() -> void {
        ImGui::SeparatorText("ave0::GlyphPool + InstancedDraw");

        const char* kind_names[] = { "Bitmap Atlas", "FreeType SDF", "Fast EDT SDF", "GPU Vector Curves" };
        int cur_kind = static_cast<int>(m_pool.backend_kind());
        if (ImGui::Combo("Storage Backend", &cur_kind, kind_names, 4)) {
            const auto next = static_cast<ave0::GlyphBackendKind>(cur_kind);
            if (m_pool.switch_backend(next, alib0::Reporter::silent())) {
                m_kind = next;
                (void)rebuild_pass(alib0::Reporter::silent());
            }
        }

        if (m_kind == ave0::GlyphBackendKind::BitmapAtlas) {
            ImGui::SliderFloat("Alpha Gamma", &m_alpha_gamma, 0.35f, 2.2f, "%.2f");
        } else if (m_kind == ave0::GlyphBackendKind::GpuVectorCurves) {
            ImGui::Checkbox("Dual-Axis AA", &m_curve_dual_axis);
            ImGui::SliderFloat("Alpha Gamma", &m_alpha_gamma, 0.35f, 2.2f, "%.2f");
        } else {
            ImGui::SliderFloat("SDF Softness", &m_sdf_softness, 0.4f, 2.0f, "%.2f");
            ImGui::SliderFloat("SDF Outline", &m_sdf_outline, 0.0f, 0.25f, "%.3f");
        }

        ImGui::SeparatorText("Per-Char Editable ave0::Text Demo");
        ImGui::Checkbox("Show Rich Text Demo", &m_show_rich_demo);
        if (m_show_rich_demo) {
            ImGui::SliderFloat("text[0].size", &m_demo_char_size, 18.0f, 96.0f, "%.0f px");
            ImGui::SliderFloat("text[1].italic", &m_demo_char_italic, -0.35f, 0.45f, "%.2f");
            ImGui::SliderFloat("text[2].rotation", &m_demo_char_rot, -180.0f, 180.0f, "%.0f deg");
            ImGui::SliderFloat("text[3].padding", &m_demo_char_pad, -8.0f, 40.0f, "%.1f px");
            ImGui::SliderFloat("text[4].bold (SDF)", &m_demo_char_bold, -0.15f, 0.20f, "%.2f");
        }

        const auto m = collect_metrics();
        ImGui::SeparatorText("GlyphPool Stats");
        ImGui::Text("Cached: %llu | Instances: %u (%.1f KiB)",
                    static_cast<unsigned long long>(m.cached_glyphs),
                    m.last_quads,
                    static_cast<double>(m.last_quads * sizeof(ave0::DefaultGlyphInstance)) / 1024.0);
        ImGui::Text("Hit: %.2f%% | Repacks: %llu | VRAM: %.2f MiB",
                    m.hit_rate_pct(),
                    static_cast<unsigned long long>(m.repacks),
                    static_cast<double>(m.vram_bytes) / (1024.0 * 1024.0));
        ImGui::Text("Sync + Batch: %.3f ms", m.last_layout_ms);
    }

    auto create_all_backends() -> std::vector<std::unique_ptr<ITextRenderer>> {
        std::vector<std::unique_ptr<ITextRenderer>> out;
        out.push_back(std::make_unique<InstancedTextBackend>(ave0::GlyphBackendKind::FastEdtSdf));
        out.push_back(std::make_unique<InstancedTextBackend>(ave0::GlyphBackendKind::GpuVectorCurves));
        out.push_back(std::make_unique<InstancedTextBackend>(ave0::GlyphBackendKind::BitmapAtlas));
        out.push_back(std::make_unique<InstancedTextBackend>(ave0::GlyphBackendKind::FreeTypeSdf));
        out.push_back(std::make_unique<NullTextRenderer>());
        return out;
    }

} // namespace text_playground

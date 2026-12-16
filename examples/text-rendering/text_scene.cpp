#include "text_scene.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace text_playground {

    namespace {

        constexpr std::array<SceneCaseInfo, static_cast<std::size_t>(SceneCaseId::Count)> kCases {{
            {
                SceneCaseId::StaticShowcase,
                "static_showcase",
                "1. Static Multi-Size Showcase",
                "Multiple static ECS entities across 14px..72px (ASCII + CJK + symbols). Tests steady-state hit rate and crispness."
            },
            {
                SceneCaseId::ScrollingLongText,
                "scrolling_long_text",
                "2. Scrolling Long Article",
                "Long bilingual article (~900+ chars, rich CJK set) scrolling continuously. Tests vertex batching and multi-page stacking."
            },
            {
                SceneCaseId::RandomDynamicStream,
                "random_dynamic_stream",
                "3. Random Dynamic Stream",
                "6 ECS streams mutating into random CJK + ASCII at configurable Hz. Stress-tests cache misses, eviction, and heat repack."
            },
            {
                SceneCaseId::ZoomSizeChurn,
                "zoom_size_churn",
                "4. Continuous Size Churn",
                "10 ECS entities smoothly oscillating between 14px and 68px. Exposes bitmap atlas size churn vs vector/MSDF."
            },
            {
                SceneCaseId::DenseHudEntities,
                "dense_spatial_scatter",
                "5. Spatial Scatter & Multi-Form (120 Entities)",
                "120 ECS entities scattered in 2D space with rotations, orbital drift, wave baselines, and live numbers."
            }
        }};

        constexpr std::array<TextPresetSnippet, 6> kSnippets {{
            {
                "中英混排基准 (Pangram + CJK)",
                "The quick brown fox jumps over the lazy dog. 0123456789\n"
                "天地玄黄，宇宙洪荒。文字渲染试验场 —— Glyph / Atlas / MSDF / Slug"
            },
            {
                "千字文节选 (丰富汉字)",
                "天地玄黄，宇宙洪荒。日月盈昃，辰宿列张。\n"
                "寒来暑往，秋收冬藏。闰余成岁，律吕调阳。\n"
                "云腾致雨，露结为霜。金生丽水，玉出昆冈。"
            },
            {
                "代码与标点 (Monospace / Symbols)",
                "auto render(const TextRenderContext& ctx) -> void {\n"
                "    for (auto&& [e, tr, tc] : em.view<Transform, Content>()) {}\n"
                "} // != >= <= -> :: && || [] {} ()"
            },
            {
                "游戏战斗日志 (RPG Combat Log)",
                "[00:12.45] 勇者 释放了「星陨斩」，对 暗影巨龙 造成 4,892 点暴击伤害！\n"
                "[00:12.88] 暗影巨龙 进入狂暴状态 (HP: 12,450 / 80,000) [DPS: 3,420]"
            },
            {
                "字距与细微笔画 (Kerning & Dense Strokes)",
                "AVATAR Wave Toffee fi fl ffi | 鬱 爨 齉 龘 矗 鑫 森 焱 淼 垚\n"
                "微小的笔画在低字号下最考验 Hinting 与 Gamma 混合！"
            },
            {
                "数字仪表盘 (Telemetry HUD)",
                "FPS: 144.0 | Frame: 6.94 ms | DrawCalls: 1 | Quads: 2,048\n"
                "Pos: (128.45, -64.12, 309.88) | Vel: 12.50 m/s"
            }
        }};

        constexpr std::string_view kLongArticleText =
            "【UnlimitedLife-AI · 文字渲染综合试验场 — 长文滚动压测】\n"
            "\n"
            "文字渲染看似只是在屏幕上画出几行字符，实则是实时图形学中最具深度的子系统之一。\n"
            "从字体文件解析（TrueType 二次贝塞尔曲线、OpenType CFF 三次曲线、可变字体轴与彩色字形），\n"
            "到文本塑形与排版（Unicode 分段、双向文本 BiDi、复杂脚本连字、多语言断行与字体回退），\n"
            "再到最终的 GPU 光栅化与抗锯齿（位图图集、多通道有向距离场 MSDF、GPU 曲线直接求值 Slug），\n"
            "每一层都需要在画质、显存占用、吞吐量与动态更新延迟之间做出精密权衡。\n"
            "\n"
            "1. 动态多页位图图集（Multi-Page Texture2DArray Atlas）：\n"
            "   采用固定单页尺寸堆叠 Array Layer，而非对单张大纹理做翻倍扩容，彻底消除翻倍拷贝卡顿。\n"
            "   配合 stb_rect_pack Skyline 装箱算法，不同字号与不等宽字形紧密混排，大幅提升显存利用率。\n"
            "   当全部页塞满时，按近期活跃度与访问频次计算综合热度，将常用字顶回 Page 0 沉淀，冷字自然淘汰。\n"
            "\n"
            "2. 千字文与多字符集压力段落：\n"
            "   天地玄黄，宇宙洪荒。日月盈昃，辰宿列张。寒来暑往，秋收冬藏。闰余成岁，律吕调阳。\n"
            "   云腾致雨，露结为霜。金生丽水，玉出昆冈。剑号巨阙，珠称夜光。果珍李柰，菜重芥姜。\n"
            "   海咸河淡，鳞潜羽翔。龙师火帝，鸟官人皇。始制文字，乃服衣裳。推位让国，有虞陶唐。\n"
            "   吊民伐罪，周发殷汤。坐朝问道，垂拱平章。爱育黎首，臣伏戎羌。遐迩一体，率宾归王。\n"
            "   鸣凤在竹，白驹食场。化被草木，赖及万方。盖此身发，四大五常。恭惟鞠养，岂敢毁伤。\n"
            "\n"
            "3. English Typography & Code Readability Benchmark:\n"
            "   Sphinx of black quartz, judge my vow. Pack my box with five dozen liquor jugs.\n"
            "   Vulkan 1.3 Dynamic Rendering + VMA + C++26 Reflection: zero-copy batching at 60-1000+ FPS.\n"
            "   Symbols: !@#$%^&*()_+-=[]{}|;':\",./<>? 0123456789 ~ ` \\\n";

        inline ave0::u64 xorshift64(ave0::u64& state) noexcept {
            if (state == 0) state = 0x9E3779B97F4A7C15ULL;
            ave0::u64 x = state;
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            state = x;
            return x;
        }

        inline void append_utf8(std::string& out, ave0::u32 cp) {
            if (cp < 0x80u) {
                out.push_back(static_cast<char>(cp));
            } else if (cp < 0x800u) {
                out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            } else if (cp < 0x10000u) {
                out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            } else {
                out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            }
        }

    } // namespace

    auto TextScene::all_cases() noexcept -> std::span<const SceneCaseInfo> {
        return kCases;
    }

    auto TextScene::preset_snippets() noexcept -> std::span<const TextPresetSnippet> {
        return kSnippets;
    }

    auto TextScene::clear() -> void {
        for (const auto e : m_entities) {
            m_em.destroy_entity(e);
        }
        m_entities.clear();
    }

    auto TextScene::add_entity(
        std::string name,
        std::string text,
        glm::vec2 pos,
        ave0::f32 font_size_px,
        std::array<ave0::f32, 4> color,
        TextAnimation anim,
        ave0::f32 rotation_rad
    ) -> alib0::ecs::Entity {
        auto e = m_em.create_entity();
        m_em.add_component<TextTag>(e, TextTag { std::move(name) });
        m_em.add_component<TextTransform>(e, TextTransform { pos, { 0.0f, 0.0f }, pos, rotation_rad, anim.wave_amp_px, anim.phase });
        m_em.add_component<TextContent>(e, TextContent { std::move(text), font_size_px, color, true });
        m_em.add_component<TextAnimation>(e, anim);
        m_entities.push_back(e);
        return e;
    }

    auto TextScene::remove_entity(alib0::ecs::Entity e) -> void {
        m_em.destroy_entity(e);
        std::erase_if(m_entities, [&](const alib0::ecs::Entity& item) {
            return item.id == e.id && item.version == e.version;
        });
    }

    auto TextScene::generate_random_text(ave0::u64& rng_state, ave0::u32 chars) -> std::string {
        std::string out;
        out.reserve(chars * 3u);
        for (ave0::u32 i = 0; i < chars; ++i) {
            const ave0::u64 r = xorshift64(rng_state);
            const ave0::u64 kind = r % 10u;
            if (kind < 6u) {
                // 60% 随机常用汉字（覆盖 2048 个 CJK 码位，能稳定压测图集堆叠与热度淘汰）
                const ave0::u32 cp = 0x4E00u + static_cast<ave0::u32>((r >> 8) % 2048u);
                append_utf8(out, cp);
            } else if (kind < 9u) {
                // 30% ASCII 字母与数字
                constexpr std::string_view kAscii = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
                out.push_back(kAscii[(r >> 8) % kAscii.size()]);
            } else {
                out.push_back(' ');
            }
        }
        return out;
    }

    auto TextScene::load_case(SceneCaseId id, ave0::f32 origin_x) -> void {
        clear();
        m_current_case = id;
        m_origin_x = origin_x;

        switch (id) {
        case SceneCaseId::StaticShowcase: {
            add_entity("Title 64px", "AVE0 文字渲染试验场", { origin_x, 36.0f }, 64.0f, { 0.98f, 0.92f, 0.72f, 1.0f });
            add_entity("Subtitle 34px", "Multi-Page Texture2DArray · Skyline + Heat Repack", { origin_x, 126.0f }, 34.0f, { 0.56f, 0.85f, 0.98f, 1.0f });
            add_entity("Body 24px", std::string(kSnippets[0].content), { origin_x, 186.0f }, 24.0f, { 0.92f, 0.95f, 0.98f, 1.0f });
            add_entity("Poetry 22px", std::string(kSnippets[1].content), { origin_x, 276.0f }, 22.0f, { 0.82f, 0.96f, 0.84f, 1.0f });
            add_entity("Dense Strokes 18px", std::string(kSnippets[4].content), { origin_x, 404.0f }, 18.0f, { 0.98f, 0.78f, 0.78f, 1.0f });
            add_entity("Small Caption 14px", std::string(kSnippets[2].content), { origin_x, 480.0f }, 14.0f, { 0.76f, 0.80f, 0.88f, 1.0f });
            // 空间多形态示例：波浪文字 + 旋转斜排印章
            TextAnimation wave_anim {};
            wave_anim.wave_amp_px = 7.0f;
            add_entity("Wave Ribbon 26px", "波浪形态排布 · Wavy Baseline Typography 0123456789", { origin_x, 595.0f }, 26.0f, { 0.72f, 0.95f, 0.92f, 1.0f }, wave_anim);
            add_entity("Tilted Stamp 30px", "【斜排旋转测试 · -14°】", { origin_x + 480.0f, 430.0f }, 30.0f, { 1.0f, 0.68f, 0.45f, 0.92f }, {}, -0.244f);
            // 逐字多形态演示：每个字独立颜色、旋转角、斜体错切、字号、字距与粗细
            {
                auto e = add_entity(
                    "Rich Per-Char 34px",
                    "彩虹逐字多形态演示 · Rainbow Tilt Italic Size 2026!",
                    { origin_x, 668.0f },
                    34.0f,
                    { 1.0f, 1.0f, 1.0f, 1.0f }
                );
                if (auto tc = m_em.get_component<TextContent>(e)) {
                    (*tc)->rich_per_char = true;
                }
            }
            break;
        }
        case SceneCaseId::ScrollingLongText: {
            TextAnimation anim {};
            anim.scroll_vertical = true;
            anim.scroll_speed = 55.0f;
            anim.scroll_wrap_height = 1050.0f;
            add_entity("Scrolling Article", std::string(kLongArticleText), { origin_x, 40.0f }, 24.0f, { 0.93f, 0.95f, 0.98f, 1.0f }, anim);

            // 顶部常驻标题（用于观察热度重排时高频静态字沉淀到 Page 0）
            add_entity("Pinned Header", "【常驻标题】滚动长文压力测试 · Persistent Hot Glyphs", { origin_x, 12.0f }, 28.0f, { 1.0f, 0.86f, 0.45f, 1.0f });
            break;
        }
        case SceneCaseId::RandomDynamicStream: {
            add_entity("Pinned Anchor", "常驻锚点文本：ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789 天地玄黄", { origin_x, 28.0f }, 24.0f, { 1.0f, 0.88f, 0.50f, 1.0f });

            constexpr std::array<ave0::f32, 6> kSizes { 18.0f, 22.0f, 26.0f, 30.0f, 20.0f, 24.0f };
            constexpr std::array<std::array<ave0::f32, 4>, 6> kColors {{
                { 0.92f, 0.96f, 1.00f, 1.0f },
                { 0.72f, 0.95f, 0.82f, 1.0f },
                { 0.98f, 0.82f, 0.65f, 1.0f },
                { 0.85f, 0.78f, 1.00f, 1.0f },
                { 0.98f, 0.72f, 0.76f, 1.0f },
                { 0.68f, 0.88f, 0.98f, 1.0f }
            }};
            ave0::f32 y = 92.0f;
            for (std::size_t i = 0; i < 6; ++i) {
                TextAnimation anim {};
                anim.random_stream = true;
                anim.update_hz = stream_rate_hz;
                anim.stream_chars = 36;
                anim.rng_state = 0x123456789ABCDEF0ULL ^ (static_cast<ave0::u64>(i + 1) * 0x9E3779B97F4A7C15ULL);
                std::string init_txt = generate_random_text(anim.rng_state, anim.stream_chars);
                add_entity(std::format("Stream #{}", i + 1), std::move(init_txt), { origin_x, y }, kSizes[i], kColors[i], anim);
                y += 92.0f;
            }
            break;
        }
        case SceneCaseId::ZoomSizeChurn: {
            constexpr std::array<std::string_view, 8> kLines {
                "平滑缩放字号压测 · Zoom & Size Churn",
                "Bitmap Atlas vs MSDF vs GPU Curves",
                "天地玄黄，宇宙洪荒，日月盈昃",
                "0123456789 · FPS / P99 / VRAM",
                "Vulkan Dynamic Rendering + FreeType2",
                "微小的字号变化会持续产生新字形缓存",
                "The quick brown fox jumps over the lazy dog",
                "鬱 爨 齉 龘 矗 鑫 森 焱 淼 垚"
            };
            ave0::f32 y = 40.0f;
            for (std::size_t i = 0; i < kLines.size(); ++i) {
                TextAnimation anim {};
                anim.size_pulse = true;
                anim.min_size_px = 14.0f;
                anim.max_size_px = 64.0f;
                anim.pulse_hz = 0.35f + 0.06f * static_cast<ave0::f32>(i);
                anim.phase = static_cast<ave0::f32>(i) * 0.75f;
                add_entity(
                    std::format("Pulse #{}", i + 1),
                    std::string(kLines[i]),
                    { origin_x, y },
                    28.0f,
                    { 0.78f + 0.025f * static_cast<ave0::f32>(i), 0.90f, 0.98f - 0.03f * static_cast<ave0::f32>(i), 1.0f },
                    anim
                );
                y += 82.0f;
            }
            break;
        }
        case SceneCaseId::DenseHudEntities: {
            ave0::u64 seed = 0xC0FFEE123456789ULL;
            constexpr std::array<std::string_view, 6> kPrefixes { "暴击 ", "治疗 +", "格挡 ", "连击 x", "护盾 ", "经验 +" };
            const glm::vec2 center { origin_x + 380.0f, 360.0f };
            for (int i = 0; i < 120; ++i) {
                const ave0::f32 t = static_cast<ave0::f32>(i) / 120.0f;
                const ave0::f32 golden_angle = static_cast<ave0::f32>(i) * 2.39996323f;
                const ave0::f32 radius = 45.0f + std::sqrt(t) * 330.0f;
                const glm::vec2 pos {
                    center.x + std::cos(golden_angle) * radius * 1.15f,
                    center.y + std::sin(golden_angle) * radius * 0.92f
                };

                TextAnimation anim {};
                anim.jitter_pos = true;
                anim.orbit_motion = (i % 3 == 0);
                anim.orbit_radius = 12.0f + static_cast<ave0::f32>(i % 7) * 3.5f;
                anim.orbit_speed = (i % 2 == 0 ? 1.0f : -1.0f) * (0.45f + 0.08f * static_cast<ave0::f32>(i % 5));
                anim.spin_speed = (i % 5 == 0) ? 0.35f : 0.0f;
                anim.wave_amp_px = (i % 4 == 0) ? 4.0f : 0.0f;
                anim.phase = golden_angle;
                anim.rng_state = xorshift64(seed);
                anim.update_hz = 12.0f;

                const ave0::f32 init_rot = (i % 4 == 1) ? (std::sin(golden_angle) * 0.32f) : 0.0f;
                const ave0::u32 val = static_cast<ave0::u32>(100 + (anim.rng_state % 9900));
                std::string label = std::format("{}{}", kPrefixes[i % kPrefixes.size()], val);
                const bool crit = (i % 6 == 0);
                add_entity(
                    std::format("Spatial #{}", i + 1),
                    std::move(label),
                    pos,
                    crit ? 23.0f : (14.0f + static_cast<ave0::f32>(i % 4) * 3.0f),
                    crit ? std::array<ave0::f32, 4>{ 1.0f, 0.44f, 0.36f, 1.0f }
                         : std::array<ave0::f32, 4>{ 0.72f + 0.25f * t, 0.92f - 0.15f * t, 0.98f, 0.95f },
                    anim,
                    init_rot
                );
            }
            break;
        }
        case SceneCaseId::Count:
            break;
        }
    }

    auto TextScene::update(double dt_sec, double elapsed_sec) -> void {
        const double eff_dt = dt_sec * static_cast<double>(std::max(0.0f, anim_speed));
        if (eff_dt <= 0.0) return;

        for (auto&& [entity, tr, content, anim] : m_em.view<TextTransform, TextContent, TextAnimation>()) {
            if (!content.visible) continue;

            if (anim.scroll_vertical) {
                tr.pos.y -= static_cast<ave0::f32>(eff_dt) * anim.scroll_speed;
                if (tr.pos.y < -anim.scroll_wrap_height) {
                    tr.pos.y = tr.base_pos.y + 680.0f;
                }
            }

            if (anim.size_pulse) {
                const double s = 0.5 + 0.5 * std::sin(elapsed_sec * anim.pulse_hz * 2.0 * std::numbers::pi + anim.phase);
                content.font_size_px = anim.min_size_px + static_cast<ave0::f32>(s) * (anim.max_size_px - anim.min_size_px);
            }

            if (anim.random_stream) {
                const ave0::f32 hz = std::max(0.1f, stream_rate_hz);
                const double interval = 1.0 / static_cast<double>(hz);
                anim.accum_sec += eff_dt;
                if (anim.accum_sec >= interval) {
                    anim.accum_sec = std::fmod(anim.accum_sec, interval);
                    content.text = generate_random_text(anim.rng_state, anim.stream_chars);
                }
            }

            if (anim.orbit_motion) {
                const ave0::f32 ang = static_cast<ave0::f32>(elapsed_sec) * anim.orbit_speed + anim.phase;
                tr.pos.x = tr.base_pos.x + std::cos(ang) * anim.orbit_radius;
                tr.pos.y = tr.base_pos.y + std::sin(ang) * anim.orbit_radius;
            } else if (anim.jitter_pos) {
                tr.pos.x = tr.base_pos.x + 8.0f * std::sin(static_cast<ave0::f32>(elapsed_sec) * 2.5f + anim.phase);
                tr.pos.y = tr.base_pos.y + 5.0f * std::cos(static_cast<ave0::f32>(elapsed_sec) * 3.1f + anim.phase);
            }

            if (std::abs(anim.spin_speed) > 1e-5f) {
                tr.rotation_rad = std::sin(static_cast<ave0::f32>(elapsed_sec) * anim.spin_speed + anim.phase) * 0.45f;
            }
            if (anim.wave_amp_px > 0.0f) {
                tr.wave_amp_px = anim.wave_amp_px;
                tr.wave_phase = static_cast<ave0::f32>(elapsed_sec) * 3.2f + anim.phase;
            }

            if (anim.jitter_pos) {
                anim.accum_sec += eff_dt;
                if (anim.accum_sec >= 0.25) {
                    anim.accum_sec = 0.0;
                    const ave0::u32 val = static_cast<ave0::u32>(100 + (xorshift64(anim.rng_state) % 9900));
                    const auto pos = content.text.find_first_of("0123456789");
                    if (pos != std::string::npos) {
                        content.text.resize(pos);
                        content.text += std::to_string(val);
                    }
                }
            }
        }
    }

    auto TextScene::collect_draw_items(
        std::vector<TextDrawItem>& out,
        ave0::f32 global_font_scale
    ) -> void {
        out.clear();
        out.reserve(m_entities.size());
        for (auto&& [entity, tr, content] : m_em.view<TextTransform, TextContent>()) {
            if (!content.visible || content.text.empty()) continue;
            out.push_back(TextDrawItem {
                .text = content.text,
                .pos = tr.pos,
                .font_size_px = std::clamp(content.font_size_px * global_font_scale, 8.0f, 192.0f),
                .rotation_rad = tr.rotation_rad,
                .wave_amp_px = tr.wave_amp_px,
                .wave_phase = tr.wave_phase,
                .color = content.color,
                .rich_per_char = content.rich_per_char
            });
        }
    }

} // namespace text_playground

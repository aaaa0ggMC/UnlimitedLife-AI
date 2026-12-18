#include "app.h"

#include <array>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <span>
#include <thread>
#include <aui0/ui/anim.h>
#include <aui0/ui/canvas.h>
#include <cmath>

namespace aui_admin {
using namespace aui0::layout;
using namespace aui0::ui;
using L = Length;

namespace {
    using Kind = ave0::GlyphBackendKind;
    constexpr unsigned char overview[] = {
#embed "overview.aui"
    };
    constexpr unsigned char sidebar[] = {
#embed "sidebar.aui"
    };
    constexpr auto ease = Easing::cubic_bezier(.16f, 1.f, .3f, 1.f);
    constexpr std::array ranges{"24h", "7d", "30d"};
    constexpr std::array heat_colors{"--neutral-bg", "--heat-1", "--heat-2", "--heat-3", "--heat-4"};
    struct Snapshot {
        const char *values[4], *deltas[4], *period, *tokens, *ticks, *cost_peak, *request_peak;
        int cents, requests;
    };
    constexpr Snapshot data[] = {
        {{"$142.86", "48,290", "128.4M", "23"}, {"-12.4%", "+18.2%", "+9.6%", "+2"},
         "近 24 小时", "入 96.2M · 缓存 64.8%", "00:00 - 23:00", "$14.20", "4,120", 14286, 48290},
        {{"$921.32", "309,801", "852.7M", "112"}, {"-6.7%", "+12.1%", "+8.4%", "+9"},
         "近 7 天", "入 642M · 缓存 61.2%", "12/21 - 12/27", "$169.85", "54,823", 92132, 309801},
        {{"$3,712.54", "1,314,206", "3.52B", "467"}, {"-4.3%", "+8.7%", "+6.2%", "+34"},
         "近 30 天", "入 2.6B · 缓存 59.1%", "11/28 - 12/27", "$186.24", "61,217", 371254, 1314206}
    };

    std::string grouped(int count) {
        auto s = std::to_string(count);
        for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(i, 1, ',');
        return s;
    }
    constexpr Style split{.mode = Mode::Row, .align = Align::Center, .justify = Justify::SpaceBetween};
    constexpr std::array backends{Kind::FastEdtSdf, Kind::BitmapAtlas, Kind::FreeTypeSdf, Kind::GpuVectorCurves};

    std::string entity_id(alib0::ecs::Entity e) {
        return e.is_valid() ? std::to_string(e.id) : "-";
    }
}

bool Application::build_ui() {
    m_ui.register_mount("sidebar", {reinterpret_cast<const char*>(sidebar), sizeof sidebar});
    m_ui.set_var("crumb", "工作台 / 概览");
    if (!m_ui.load(alib0::load_entry_from_memory_view(std::as_bytes(std::span(overview)), "overview.aui").open(),
                   m_ui.root(), "dark", m_err)) {
        return fail("Load overview.aui");
    }
    auto* content = m_ui.get<ScrollViewState>(m_ui.find("main-scroll"))->content;
    auto style = content->style;
    style.align = Align::Center;
    style.width = L::fill();
    m_ui.set_style(content, style);
    m_ui.bind_action("theme", [this](Node*) { toggle_theme(); });
    m_ui.bind_action("toggle", [this](Node*) { toggle_nav(); });
    m_ui.bind_action("refresh", [this](Node*) { refresh(true); });
    for (int i = 0; i < 12; ++i)
        m_ui.bind_action(std::format("nav{}", i), [this, i](Node*) { navigate(i); });
    for (int i = 0; i < 3; ++i)
        m_ui.bind_action(ranges[i], [this, i](Node*) { m_range = i; refresh(true); });
    for (int i = 0; i < 4; ++i)
        m_ui.bind_action(std::format("metric{}", i), [this, i](Node*) { m_metric = i; heatmap(); });

    build_heatmap();
    constexpr std::array names{"openai-primary", "anthropic-eu", "gemini-direct", "deepseek-api", "openrouter-fallback",
                               "gpt-5.2", "claude-sonnet-4", "gemini-2.5-pro", "deepseek-r1", "gpt-5-mini"};
    for (int i = 0; i < 10; ++i) {
        auto* item = m_ui.create(m_ui.find(i < 5 ? "rank0" : "rank1"), {.mode = Mode::Column, .gap = 7});
        auto* line = m_ui.create(item, split);
        m_labels[i] = m_ui.create_text(line, names[i], {}, {.scale = 1.75f});
        m_amounts[i] = m_ui.create_text(line, "", {}, {.scale = 1.625f});
        auto* track = m_ui.create_panel(item, {.height = L::px(8)}, {.radius = 4});
        m_bars[i] = m_ui.create_panel(track, {.height = L::fill(), .pivot = {0, .5f}}, {.radius = 4});
    }
    refresh(true);
    return true;
}

void Application::sync_scroll(VkExtent2D size) {
    m_ui.update({float(size.width), float(size.height)});
    auto* scroll = m_ui.find("main-scroll");
    set_scroll_y(m_ui, scroll, scroll_y(m_ui, scroll));
    m_ui_renderer.mark_dirty();
    m_scroll_dirty = false;
}

void Application::navigate(int index) {
    m_nav = index;
    for (int i = 0; i < 12; ++i) {
        for (auto prefix : {"nav", "marker", "icon"})
            m_ui.set_class(std::format("{}{}", prefix, i), "is-active", i == index);
        m_ui.set_visible(m_ui.find(std::format("label{}", i)), !m_compact);
    }
    for (int i : {2, 4, 6, 10}) m_ui.set_visible(m_ui.find(std::format("group{}", i)), !m_compact);
    for (auto id : {"brand-label", "user-name", "logout"}) m_ui.set_visible(m_ui.find(id), !m_compact);
    m_ui.set_var("crumb", "工作台 / " + m_ui.get<Text>(m_ui.find(std::format("label{}", index)))->content);
}

void Application::toggle_nav() {
    m_compact = !m_compact;
    navigate(m_nav);
    anim::to(m_ui, m_ui.find("sidebar"), AnimProp::Width, m_compact ? 64.f : 218.f, .22, ease);
}

void Application::toggle_theme() {
    if (!m_profile.headless()) {
        float ox = .96f, oy = .03f;
        const auto size = m_ui_renderer.layer_target().extent();
        if (auto* button = m_ui.find("btn-theme"); button && size.width && size.height) {
            if (auto* bounds = m_ui.get<UIRect>(button); bounds && !bounds->rect.empty()) {
                const auto r = bounds->rect;
                ox = std::clamp((r.x + .5f*r.width) / size.width, 0.f, 1.f);
                oy = std::clamp((r.y + .5f*r.height) / size.height, 0.f, 1.f);
            }
        }
        (void)m_ui_renderer.start_transition({.kind = aui0::render::TransitionKind::CircleRipple,
            .duration = .45, .origin_x = ox, .origin_y = oy, .softness = .025f}, m_err);
    }
    // DSL restyling restores declared text and widths; reapply the current snapshot.
    anim::stop(m_ui, m_ui.find("sidebar"));
    m_ui.set_style_theme(m_ui.style_theme() == "dark" ? "light" : "dark");
    auto* sidebar = m_ui.find("sidebar");
    auto style = sidebar->style;
    style.width = L::px(m_compact ? 64.f : 218.f);
    m_ui.set_style(sidebar, style);
    refresh(false);
}

void Application::build_heatmap() {
    auto* grid = m_ui.find("heatmap-grid");
    const Style line{.mode = Mode::Row, .height = L::px(20), .gap = 4, .align = Align::Center};
    auto* months = m_ui.create(grid, line);
    (void)m_ui.create(months, {.width = L::px(20)});
    for (int i = 9; i <= 12; ++i)
        (void)m_ui.create_text(months, std::format("{}月", i), {.width = L::px(92)}, {.scale = 1.5f});
    constexpr std::array days{"一", "", "三", "", "五", "", ""};
    for (int d = 0; d < 7; ++d) {
        auto* week = m_ui.create(grid, line);
        (void)m_ui.create_text(week, days[d], {.width = L::px(20)}, {.scale = 1.5f});
        for (int w = 0; w < 16; ++w) {
            const int i = w * 7 + d;
            auto* cell = m_ui.create_panel(week, {.width = L::px(20), .height = L::px(20)}, {.radius = 4});
            m_cells[i] = cell;
            m_ui.attach<CanHover>(cell, CanHover{[this, i](Entity, bool hovered) {
                if (!hovered || m_hover_day == i) return;
                m_hover_day = i;
                heatmap();
            }});
            m_ui.attach<CanClick>(cell, CanClick{[this, i](Entity, aui0::layout::Point) {
                m_day = i;
                heatmap();
            }});
        }
    }
}

void Application::heatmap() {
    for (int i = 0; i < 4; ++i) m_ui.set_class(std::format("metric{}", i), "is-active", i == m_metric);
    // Eight quiet days; use the same deterministic daily samples for color and detail.
    auto sample = [](int i, int metric) {
        if (i % 14 == 0) return 0;
        int n = i * 73 + i * i * 13 + 41;
        int count = i == 83 ? 64120 : 4581 + n % 20900 + (i == 111 ? 80 : 0);
        switch (metric) {
            case 0: return count;
            case 1: return count * (1700 + n % 2100);
            case 2: return count * (14 + n % 28) / 100;
            default: return 320 + n % 580;
        }
    };
    constexpr int steps[]{6500, 17000000, 1800, 225};
    const int shown = m_hover_day >= 0 ? m_hover_day : m_day;
    for (int i = 0; i < 112; ++i) {
        const int v = sample(i, m_metric);
        const int level = v ? std::min(4, 1 + v / steps[m_metric]) : 0;
        const bool is_hover = i == m_hover_day;
        const bool is_selected = m_hover_day < 0 && i == m_day;
        m_ui.set_visual(m_cells[i], {.background = m_ui.token_color(heat_colors[level]),
            .border = m_ui.token_color(is_hover ? "--accent" : "--text"),
            .border_width = is_hover ? 2.f : is_selected ? 1.f : 0.f, .radius = 4});
    }
    const auto date = std::chrono::year_month_day{std::chrono::sys_days{std::chrono::year{2026}/9/7} + std::chrono::days{shown}};
    m_ui.set_text(m_ui.find("date"), std::format("{}月{}日", unsigned(date.month()), unsigned(date.day())));
    m_ui.set_text(m_ui.find("detail0"), grouped(sample(shown, 0)) + " 次");
    m_ui.set_text(m_ui.find("detail1"), std::format("{:.2f}M", sample(shown, 1) / 1e6));
    m_ui.set_text(m_ui.find("detail2"), std::format("${:.2f}", sample(shown, 2) / 100.));
    m_ui.set_text(m_ui.find("detail3"), std::format("{:.1f}%", sample(shown, 3) / 10.));
}

void Application::plot(Node* canvas, int series, bool spark) {
    using enum CanvasCmdKind;
    auto& commands = m_ui.get<VectorCanvas>(canvas)->commands;
    commands.clear();
    const auto ink = m_ui.token_color(series == 3 ? "--warning" : "--accent");
    if (!spark) {
        for (float y : {.05f, .51f})
            commands.push_back({.kind = Line, .points = {{0, y}, {1, y}}, .color = m_ui.token_color("--border"),
                                .width = 1, .dash = 4});
        commands.push_back({.kind = Line, .points = {{0, .98f}, {1, .98f}},
                            .color = m_ui.token_color("--border-strong"), .width = 1});
    }
    const int buckets = std::array{24, 7, 30}[m_range];
    const auto sample = [&](int i) {
        const float t = i + series * 4.3f + m_range * 3.7f;
        return .64f - .26f * i / (buckets - 1) + .17f * std::sin(.72f * t)
               + .09f * std::cos(1.86f * t) + .06f * std::sin(2.71f * t);
    };
    std::vector<Point> points;
    // Smooth interpolation with horizontal tangents at the bucket centers.
    for (int k = 0; k <= (buckets - 1) * 8; ++k) {
        const int i = k / 8;
        const float u = (k % 8) / 8.f;
        points.push_back({.015f + .97f * k / ((buckets - 1) * 8),
                          std::lerp(sample(i), sample(i + 1), u * u * (3 - 2 * u))});
    }
    auto top = ink, bottom = ink;
    top.a = 60;
    bottom.a = 2;
    commands.push_back({.kind = Area, .points = points, .color = top, .color_bottom = bottom, .baseline_y = .98f});
    commands.push_back({.kind = Polyline, .points = points, .color = ink, .width = spark ? 1.6f : 2.4f});
    if (!spark) commands.push_back({.kind = Circle, .points = {points.back()}, .color = ink, .width = 4.5f,
                                    .stroke = m_ui.token_color("--surface"), .stroke_width = 2});
    m_ui.invalidate_paint(canvas);
}

void Application::refresh(bool animate) {
    navigate(m_nav);
    heatmap();
    auto tint = [&](Node* n, const char* token) {
        auto text = *m_ui.get<Text>(n);
        text.color = m_ui.token_color(token);
        m_ui.set_text_props(n, std::move(text));
    };
    for (auto* line : m_ui.find("heatmap-grid")->next_layer)
        for (auto* child : line->next_layer)
            if (m_ui.get<Text>(child)) tint(child, "--text-muted");
    const auto& scroll = *m_ui.get<ScrollViewState>(m_ui.find("main-scroll"));
    m_ui.set_visual(scroll.scrollbar, {.background = m_ui.token_color("--surface"), .radius = 3});
    m_ui.set_visual(scroll.thumb, {.background = m_ui.token_color("--border-strong"), .radius = 3});
    m_ui.set_class("icon-theme", "light", m_ui.style_theme() == "light");
    const auto& snap = data[m_range];
    for (int i = 0; i < 3; ++i)
        m_ui.set_class(std::format("range-{}", ranges[i]), "is-active", i == m_range);
    for (int i = 0; i < 4; ++i) {
        m_ui.set_var(std::format("kpi{}_val", i), snap.values[i]);
        m_ui.set_text(m_ui.find(std::format("delta{}", i)), snap.deltas[i]);
        plot(m_ui.find(std::format("spark{}", i)), i, true);
        if (animate) {
            auto* card = m_ui.find(std::format("stat{}", i));
            anim::from_to(m_ui, card, AnimProp::Opacity, 0, 1, .24, ease, .035 * i);
            anim::from_to(m_ui, card, AnimProp::OffsetY, 8, 0, .24, ease, .035 * i);
        }
    }
    m_ui.set_text(m_ui.find("sub1"), snap.period);
    m_ui.set_text(m_ui.find("sub2"), snap.tokens);
    m_ui.set_text(m_ui.find("summary0"), std::format("合计 {} · 峰值 {} (USD)", snap.values[0], snap.cost_peak));
    m_ui.set_text(m_ui.find("summary1"), std::format("合计 {} · 峰值 {} (次)", snap.values[1], snap.request_peak));
    for (int i = 0; i < 2; ++i) {
        m_ui.set_text(m_ui.find(std::format("ticks{}", i)), snap.ticks);
        plot(m_ui.find(std::format("chart{}", i)), i, false);
    }

    // Allocate the remainder to the last row so both rankings match the totals.
    constexpr int weights[][10] = {
        {6240, 3512, 2416, 1420, 698, 5170, 3988, 2580, 1680, 868},
        {39, 27, 16, 11, 7, 42, 21, 17, 13, 7},
        {34, 29, 18, 12, 7, 37, 29, 15, 11, 8}
    };
    constexpr int counts[]{18420, 12350, 8572, 5510, 3438, 16320, 12980, 9380, 5600, 4010};
    for (int start : {0, 5}) {
        int left = snap.cents, remaining = snap.requests;
        const auto& w = weights[m_range];
        for (int i = start; i < start + 5; ++i) {
            auto* bar = m_bars[i];
            auto style = bar->style;
            style.width = L::percent(100.f * w[i] / w[start]);
            m_ui.set_style(bar, style);
            m_ui.set_visual(bar->parent, {.background = m_ui.token_color("--surface-active"), .radius = 4});
            m_ui.set_visual(bar, {.background = m_ui.token_color("--accent"), .radius = 4});
            tint(m_labels[i], "--text");
            tint(m_amounts[i], "--text-secondary");
            const int cost = i == start + 4 ? left : m_range ? snap.cents * w[i] / 100 : w[i];
            const int count = i == start + 4 ? remaining : m_range ? snap.requests * w[i] / 100 : counts[i];
            left -= cost;
            remaining -= count;
            m_ui.set_text(m_amounts[i], std::format("${:.2f} · {} 次", cost / 100., grouped(count)));
            if (animate) anim::from_to(m_ui, bar, AnimProp::ScaleX, 0, 1, .36, ease);
        }
    }
    m_scroll_dirty = true;
}

bool Application::fail(std::string_view step) {
    m_log.error("{}: {}", step, alib0::format_error_summary(m_err));
    return false;
}

Point Application::mouse_px() const {
    if (m_window_size.empty()) return {};
    const auto size = m_window.framebuffer_size();
    const auto mouse = m_input.mouse_pos();
    return {mouse.x * size.width / m_window_size.width, mouse.y * size.height / m_window_size.height};
}

void Application::handle_key(const ave0::KeyEvent& ev) {
    using Code = ave0::KeyCode;
    if (!ev.pressed && !ev.repeat) return;
    // Both sets of key codes and the low four modifier bits follow GLFW.
    const auto mods = static_cast<Modifiers>(static_cast<unsigned>(ev.mods) & 0xf);
    if (m_ui.dispatch_key(static_cast<Key>(ev.key), mods) != EventResult::Pass) return;
    if (ev.key == Code::Escape) m_quit = true;
    if (ev.repeat) return;
    if (ev.key == Code::D) m_debug.show_borders = !m_debug.show_borders;
    if (ev.key == Code::R) {
        m_debug.show_damage = !m_debug.show_damage;
        m_log.info("Damage highlight = {}", m_debug.show_damage);
    }
    if (ev.key == Code::T) toggle_theme();
    const auto code = static_cast<int>(ev.key);
    if (code == '[') toggle_nav();
    if (code >= '1' && code <= '3') {
        m_range = code - '1';
        refresh(true);
    }
    if (ev.key == Code::B) {
        const auto current = std::ranges::find(backends, m_ui_renderer.text_backend());
        const auto next = (current - backends.begin() + 1) % backends.size();
        if (!m_ui_renderer.switch_text_backend(backends[next], m_err)) m_failed = true;
    }
}

bool Application::setup() {
    if (!m_cfg.headless) {
        if (!m_window.create({.ctx = &m_context, .title = "AgentGateway",
                              .width = m_cfg.width, .height = m_cfg.height}, m_err)) return fail("Window");
        m_window.bind_input(m_input);
        m_window.on<ave0::WindowResizeEvent>([this](const auto& ev) { m_window_size = {ev.width, ev.height}; });
        m_window.on<ave0::KeyEvent>([this](const auto& ev) { handle_key(ev); });
        m_window.on<ave0::CharEvent>([this](const auto& ev) {
            (void)m_ui.dispatch_char(ev.codepoint);
        });
        m_window.on<ave0::MouseScrollEvent>([this](const auto& ev) {
            (void)m_ui.dispatch_scroll(mouse_px(), float(ev.dx), float(ev.dy));
        });
        m_window.on<ave0::WindowFocusEvent>([this](const auto& ev) {
            if (!ev.focused) {
                m_ui.clear_capture();
                m_ui.clear_hover();
            }
        });
        m_debug.show_borders = m_cfg.debug;
    }
    auto spec = m_cfg.headless
        ? ave0::WithProfile::offscreen(m_cfg.width, m_cfg.height, ave0::Format::R8G8B8A8Srgb, &m_context, m_cfg.validation)
        : ave0::WithProfile::windowed(m_window, &m_context, m_cfg.validation);
    spec.instance.app_name = "aui0-admin";
    if (!m_profile.build(spec, m_err)) return fail("RenderProfile");
    m_renderer = ave0::Renderer(m_profile);
    if (!m_ui_renderer.init(m_profile, m_ui, {.font_path = m_cfg.font}, m_err)) return fail("UI renderer");
    return build_ui();
}

bool Application::render_offscreen() {
    std::error_code ec;
    std::filesystem::create_directories("build/aui0-admin", ec);
    if (ec) {
        m_log.error("Output directory: {}", ec.message());
        return false;
    }
    auto& target = m_profile.offscreen_target();
    auto& upload = m_profile.upload_context();
    auto render = [&](int index, const char* path) {
        if (m_scroll_dirty) sync_scroll(target.extent());
        if (!m_ui_renderer.update(target.extent(), m_debug, false, m_err)) return fail("UI update");
        if (!upload.submit_immediate([&](VkCommandBuffer cmd) {
            target.begin(cmd);
            m_ui_renderer.draw(cmd);
            target.end(cmd);
        }, m_err)) return fail("Offscreen render");
        const auto stats = m_ui.layout().stats();
        m_log.info("Frame {}: nodes = {}, measured = {}, arranged = {}, committed = {}, focused = {}, "
                   "hovered = {}, damage = {}, rects = {}, glyphs = {}, draws = {}, redrawn = {}, partial = {}",
            index, m_ui.layout().node_count(), stats.measured, stats.arranged, stats.committed,
            entity_id(m_ui.focused()), entity_id(m_ui.hovered()), m_ui.layout().damage().size(),
            m_ui_renderer.last_rect_count(), m_ui_renderer.last_glyph_count(), m_ui_renderer.last_draw_calls(),
            m_ui_renderer.redrawn(), m_ui_renderer.partial_redrawn());
        if (index == 5 || index == 9) return !m_ui_renderer.redrawn() && m_ui.layout().damage().empty();
        if (index == 6 && (!m_ui_renderer.redrawn() || m_ui_renderer.partial_redrawn())) return false;
        if ((index == 7 || index == 8) && (!m_ui_renderer.partial_redrawn() || m_ui_renderer.last_rect_count() >= 80)) {
            m_log.error("Expected a partial heatmap redraw with fewer than 80 rectangles");
            return false;
        }
        if (!path) return true;
        auto out = alib0::load_entry(path, m_err).open(alib0::OpenMode::Write, alib0::native::Sync{}, m_err);
        if (!out.is_open() || !target.color_image().save(upload, out, ave0::ImageFileFormat::Png, 90, m_err))
            return fail("Save PNG");
        m_log.info("Saved {} ({}x{})", path, m_cfg.width, m_cfg.height);
        return true;
    };
    // Animator clamps deltas to 100 ms and uses the first tick as its origin.
    for (int i = 1; i <= 50; ++i) m_ui.tick(i / 50.);
    if (!render(1, "build/aui0-admin/admin_dark_top.png")) return false;
    toggle_theme();
    if (!render(2, "build/aui0-admin/admin_light_top.png")) return false;
    toggle_theme();
    auto center = [&](const char* id) {
        const auto r = m_ui.get<UIRect>(m_ui.find(id))->rect;
        return Point{r.x + r.width / 2, r.y + r.height / 2};
    };
    const auto p = center("main-scroll");
    if (m_ui.dispatch_scroll(p, 0, -480) != EventResult::Consume) return false;
    if (!render(3, "build/aui0-admin/admin_dark_scrolled.png")) return false;
    (void)m_ui.dispatch_scroll(p, 0, 480);
    m_ui.update({float(m_cfg.width), float(m_cfg.height)});
    for (auto id : {"range-7d", "btn-toggle-nav"}) {
        const auto pos = center(id);
        m_ui.dispatch_pointer_move(pos);
        m_ui.dispatch_pointer_down(pos);
        m_ui.dispatch_pointer_up(pos);
    }
    if (!m_compact || m_range != 1) return false;
    m_ui.tick(1.0);
    m_ui.tick(1.08);
    if (!render(4, "build/aui0-admin/admin_dark_anim.png")) return false;
    for (int i = 55; i <= 150; ++i) m_ui.tick(i / 50.);
    if (!render(0, nullptr) || !render(5, nullptr)) return false;
    m_debug.show_damage = true;
    // Give the full debug transition a local flash, not a viewport-sized one to erase on frame 7.
    if (!m_ui.invalidate_paint(m_cells[m_day]) || !render(6, nullptr)) return false;
    auto move_pointer = [&](aui0::layout::Point pt) {
        m_ui.dispatch_pointer_move(pt);
        if (m_hover_day >= 0) {
            if (auto* g = m_ui.find("heatmap-grid")) {
                const auto r = m_ui.get<UIRect>(g)->rect;
                if (pt.x < r.x || pt.y < r.y || pt.x >= r.x + r.width || pt.y >= r.y + r.height) {
                    m_hover_day = -1;
                    heatmap();
                }
            }
        }
    };
    auto hover = [&](int day) {
        const auto r = m_ui.get<UIRect>(m_cells[day])->rect;
        move_pointer({r.x + r.width/2, r.y + r.height/2});
        return m_hover_day == day;
    };
    if (!hover(0) || !render(7, "build/aui0-admin/admin_partial_damage.png")) return false;
    move_pointer({-1, -1});
    if (m_hover_day != -1) return false;
    if (!hover(40) || !render(8, nullptr)) return false;
    m_debug.show_damage = false;
    if (!render(0, nullptr) || !m_ui_renderer.redrawn() || m_ui_renderer.partial_redrawn() || !render(9, nullptr))
        return false;
    if (!m_ui_renderer.start_transition({.kind = aui0::render::TransitionKind::CircleRipple,
            .duration = .45, .origin_x = .96f, .origin_y = .03f, .softness = .025f}, m_err))
        return fail("Theme transition");
    toggle_theme();
    const bool saved = m_ui_renderer.advance_transition(.18) &&
        render(10, "build/aui0-admin/admin_transition_ripple.png");
    m_ui_renderer.cancel_transition();
    return saved;
}

bool Application::run_windowed() {
    using Clock = std::chrono::steady_clock;
    Point last{-1, -1};
    auto previous = Clock::now();
    while (!m_window.should_close()) {
        const auto now = Clock::now();
        m_ui_renderer.advance_transition(std::chrono::duration<double>(now - previous).count());
        previous = now;
        m_window.poll_events();
        if (m_failed) return fail("Switch glyph backend");
        if (m_window.should_close() || m_quit) break;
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
            if (format != m_profile.swapchain().format() && !m_ui_renderer.rebuild_composite_pass(m_err))
                return fail("UI composite pass");
            m_scroll_dirty = true;
        }
        const auto size = m_profile.swapchain().extent();
        const auto p = mouse_px();
        if (p.x != last.x || p.y != last.y) {
            m_ui.dispatch_pointer_move(p);
            if (m_hover_day >= 0) {
                if (auto* g = m_ui.find("heatmap-grid")) {
                    const auto r = m_ui.get<UIRect>(g)->rect;
                    if (p.x < r.x || p.y < r.y || p.x >= r.x + r.width || p.y >= r.y + r.height) {
                        m_hover_day = -1;
                        heatmap();
                    }
                }
            }
            last = p;
        }
        if (m_input.is_mouse_just_pressed(ave0::MouseButton::Left)) {
            m_ui.dispatch_pointer_down(p);
        }
        if (m_input.is_mouse_just_released(ave0::MouseButton::Left)) {
            m_ui.dispatch_pointer_up(p);
        }
        m_input.end_frame();
        m_ui.tick(std::chrono::duration<double>(Clock::now().time_since_epoch()).count());
        if (m_scroll_dirty) sync_scroll(size);
        if (!m_ui_renderer.update(size, m_debug, true, m_err)) return fail("UI update");
        auto frame = m_renderer.acquire_frame();
        if (!frame) {
            const auto status = m_renderer.last_acquire_result();
            if (m_renderer.swapchain_dirty() || status == VK_TIMEOUT || status == VK_NOT_READY) continue;
            m_log.error("Frame acquisition failed: {}", static_cast<int>(status));
            return false;
        }
        frame.begin(0, 0, 0, 1);
        m_ui_renderer.draw(frame.cmd());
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
} // namespace aui_admin

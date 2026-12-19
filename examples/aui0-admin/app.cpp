#include "app.h"

#include <array>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <span>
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

    struct Rank {
        const char* name;
        int requests;
        int weights[3]; // 24h cents, 7d and 30d shares in percent
    };
    constexpr Rank channels[]{
        {"openai-primary", 18420, {6240, 39, 34}}, {"anthropic-eu", 12350, {3512, 27, 29}},
        {"gemini-direct", 8572, {2416, 16, 18}}, {"deepseek-api", 5510, {1420, 11, 12}},
        {"openrouter-fallback", 3438, {698, 7, 7}}
    };
    constexpr Rank models[]{
        {"gpt-5.2", 16320, {5170, 42, 37}}, {"claude-sonnet-4", 12980, {3988, 21, 29}},
        {"gemini-2.5-pro", 9380, {2580, 17, 15}}, {"deepseek-r1", 5600, {1680, 13, 11}},
        {"gpt-5-mini", 4010, {868, 7, 8}}
    };

    auto rankings(alib0::lua::State& lua, int range) {
        const auto& snap = data[range];
        auto groups = lua.create_table();
        int group = 0;
        for (auto rows : {std::span<const Rank>(channels), std::span<const Rank>(models)}) {
            auto list = lua.create_table();
            int left = snap.cents, remaining = snap.requests, index = 0;
            for (const auto& row : rows) {
                const int weight = row.weights[range];
                // Allocate the remainder to the last row so both rankings match the totals.
                const bool last = &row == &rows.back();
                const int cost = last ? left : range ? snap.cents * weight / 100 : weight;
                const int count = last ? remaining : range ? snap.requests * weight / 100 : row.requests;
                left -= cost;
                remaining -= count;
                auto item = lua.create_table();
                item.set("name", std::string_view(row.name));
                item.set("cost", std::format("${:.2f}", cost / 100.));
                item.set("requests", grouped(count));
                item.set("percent", 100.f * weight / rows.front().weights[range]);
                list.set(++index, item);
            }
            groups.set(++group, list);
        }
        return groups;
    }
    constexpr std::array backends{Kind::FastEdtSdf, Kind::BitmapAtlas, Kind::FreeTypeSdf, Kind::GpuVectorCurves};

    std::string entity_id(alib0::ecs::Entity e) {
        return e.is_valid() ? std::to_string(e.id) : "-";
    }
}

bool Application::build_ui() {
    if (!m_lua.attach(m_ui, nullptr, m_err)) return fail("Attach Lua");
    m_lua.set_reporter(m_err);
    if (!m_lua.register_system_libraries({.dom = true, .vars = false, .events = false, .theme = false, .animation = false}, m_err))
        return fail("Register Lua UI libs");
    m_lua.register_library("", {
        {"toggle_theme", [this] { toggle_theme(); }},
        {"toggle_nav",   [this] { toggle_nav(); }},
        {"refresh",      [this] { refresh(true); }},
        {"navigate",     [this](int i) { if (i >= 0 && i < 12) navigate(i); }},
        {"set_range",    [this](int i) { if (i >= 0 && i < 3) { m_range = i; refresh(true); } }},
        {"rankings", [this] { return rankings(*m_lua.state(), m_range); }},
        {"animate_bar", [this](std::string_view id) { anim::from_to(m_ui, m_ui[id], AnimProp::ScaleX, 0, 1, .36, ease); }},
        {"heatmap_days", [] { return day_count; }},
        {"bind_cell", [this](int i, std::string_view id) {
            if (i < 0 || i >= day_count) return false;
            m_cells[i] = m_ui[id];
            return bool(m_cells[i]);
        }},
        {"set_metric", [this](int i) { if (i >= 0 && i < 4 && i != m_metric) { m_metric = i; refresh_heatmap_all(); } }},
        {"hover_cell", [this](int i) { if (i >= 0 && i < day_count) hover_cell(i); }},
        {"select_cell", [this](int i) { if (i >= 0 && i < day_count) select_cell(i); }},
        {"leave_heatmap", [this] { hover_cell(-1); }},
    }, m_err);
    m_ui.register_mount("sidebar", {reinterpret_cast<const char*>(sidebar), sizeof sidebar});
    m_ui.set_var("crumb", "工作台 / 概览");
    if (!m_ui.load(alib0::load_entry_from_memory_view(std::as_bytes(std::span(overview)), "overview.aui").open(),
                   "dark", m_err) || !m_err.empty()) {
        return fail("Load overview.aui");
    }

    m_ui["main-scroll"].as<ScrollView>().content().edit_style([](Style& s) {
        s.align = Align::Center;
        s.width = L::fill();
    });
    refresh_heatmap_all();
    refresh(true);
    return !m_failed;
}

void Application::navigate(int index) {
    m_nav = index;
    for (int i = 0; i < 12; ++i) {
        for (auto prefix : {"nav", "marker", "icon"})
            m_ui[std::format("{}{}", prefix, i)].set_class("is-active", i == index);
        m_ui[std::format("label{}", i)].set_visible(!m_compact);
    }
    for (int i : {2, 4, 6, 10}) m_ui[std::format("group{}", i)].set_visible(!m_compact);
    for (auto id : {"brand-label", "user-name", "logout"}) m_ui[id].set_visible(!m_compact);
    m_ui.set_var("crumb", "工作台 / " + m_ui[std::format("label{}", index)].get<Text>()->content);
}

void Application::toggle_nav() {
    m_compact = !m_compact;
    navigate(m_nav);
    auto sb = m_ui["sidebar"];
    float from = 0.f;
    const float to = m_compact ? 64.f : 218.f;
    sb.edit_style([&](Style& s) {
        from = s.width.value;
        s.width = L::px(to);
    });
    anim::from_to(m_ui, sb, AnimProp::Width, from, to, .22, ease);
}

void Application::toggle_theme() {
    if (!m_host.headless()) {
        float ox = .96f, oy = .03f;
        const auto size = m_host.ui_renderer().layer_target().extent();
        if (auto button = m_ui["btn-theme"]; button && size.width && size.height) {
            if (auto* bounds = button.get<UIRect>(); bounds && !bounds->rect.empty()) {
                const auto r = bounds->rect;
                ox = std::clamp((r.x + .5f*r.width) / size.width, 0.f, 1.f);
                oy = std::clamp((r.y + .5f*r.height) / size.height, 0.f, 1.f);
            }
        }
        (void)m_host.ui_renderer().start_transition({.kind = aui0::render::TransitionKind::CircleRipple,
            .duration = .45, .origin_x = ox, .origin_y = oy, .softness = .025f}, m_err);
    }
    // 主题切换会保留运行时覆盖（如 sidebar 宽度、文本与可见性）；仅重绘依赖主题 token 的命令式图表与热力图色块。
    m_ui.set_style_theme(m_ui.style_theme() == "dark" ? "light" : "dark");
    refresh_heatmap_all();
    refresh(false);
}

namespace {
    // Eight quiet days; use the same deterministic daily samples for color and detail.
    int sample(int i, int metric) {
        if (i % 14 == 0) return 0;
        int n = i * 73 + i * i * 13 + 41;
        int count = i == 83 ? 64120 : 4581 + n % 20900 + (i == 111 ? 80 : 0);
        switch (metric) {
            case 0: return count;
            case 1: return count * (1700 + n % 2100);
            case 2: return count * (14 + n % 28) / 100;
            default: return 320 + n % 580;
        }
    }
}

void Application::hover_cell(int day) {
    if (day == m_hover_day) return;
    // Hover temporarily replaces the selection outline, including on entry/exit.
    const int old = m_hover_day >= 0 ? m_hover_day : m_day;
    m_hover_day = day;
    const int shown = day >= 0 ? day : m_day;
    update_heatmap_cell(old);
    if (shown != old) update_heatmap_cell(shown);
    update_heatmap_detail();
}

void Application::select_cell(int day) {
    if (day == m_day) return;
    const int old = m_day;
    m_day = day;
    if (m_hover_day >= 0) return; // Selection stays hidden until leave.
    update_heatmap_cell(old);
    update_heatmap_cell(day);
    update_heatmap_detail();
}

void Application::refresh_heatmap_all() {
    for (int i = 0; i < 4; ++i) m_ui[std::format("metric{}", i)].set_class("is-active", i == m_metric);
    for (int i = 0; i < day_count; ++i) update_heatmap_cell(i);
    update_heatmap_detail();
}

void Application::update_heatmap_cell(int i) {
    constexpr int steps[]{6500, 17000000, 1800, 225};
    const int v = sample(i, m_metric);
    const int level = v ? std::min(4, 1 + v / steps[m_metric]) : 0;
    const bool is_hover = i == m_hover_day;
    const bool is_selected = m_hover_day < 0 && i == m_day;
    m_cells[i].set_visual({.background = m_ui.token_color(heat_colors[level]),
        .border = m_ui.token_color(is_hover ? "--accent" : "--text"),
        .border_width = is_hover ? 2.f : is_selected ? 1.f : 0.f, .radius = 4});
}

void Application::update_heatmap_detail() {
    const int shown = m_hover_day >= 0 ? m_hover_day : m_day;
    const auto date = std::chrono::year_month_day{std::chrono::sys_days{std::chrono::year{2026}/9/7} + std::chrono::days{shown}};
    m_ui["date"].set_text(std::format("{}月{}日", unsigned(date.month()), unsigned(date.day())));
    m_ui["detail0"].set_text(grouped(sample(shown, 0)) + " 次");
    m_ui["detail1"].set_text(std::format("{:.2f}M", sample(shown, 1) / 1e6));
    m_ui["detail2"].set_text(std::format("${:.2f}", sample(shown, 2) / 100.));
    m_ui["detail3"].set_text(std::format("{:.1f}%", sample(shown, 3) / 10.));
}

void Application::plot(UIHandle canvas, int series, bool spark) {
    using enum CanvasCmdKind;
    auto& commands = canvas.get<VectorCanvas>()->commands;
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
    canvas.invalidate_paint();
}

void Application::refresh(bool animate) {
    navigate(m_nav);
    m_ui["main-scroll"].as<ScrollView>().set_scrollbar_style({
        .track = m_ui.token_color("--surface"),
        .thumb = m_ui.token_color("--border-strong"),
        .radius = 3.f,
        .radius_hover = 4.f,
        .track_radius = 3.f,
    });
    m_ui["icon-theme"].set_class("light", m_ui.style_theme() == "light");
    const auto& snap = data[m_range];
    for (int i = 0; i < 3; ++i)
        m_ui[std::format("range-{}", ranges[i])].set_class("is-active", i == m_range);
    for (int i = 0; i < 4; ++i) {
        m_ui.set_var(std::format("kpi{}_val", i), snap.values[i]);
        m_ui[std::format("delta{}", i)].set_text(snap.deltas[i]);
        plot(m_ui[std::format("spark{}", i)], i, true);
        if (animate) {
            auto card = m_ui[std::format("stat{}", i)];
            anim::from_to(m_ui, card, AnimProp::Opacity, 0, 1, .24, ease, .035 * i);
            anim::from_to(m_ui, card, AnimProp::OffsetY, 8, 0, .24, ease, .035 * i);
        }
    }
    m_ui["sub1"].set_text(snap.period);
    m_ui["sub2"].set_text(snap.tokens);
    m_ui["summary0"].set_text(std::format("合计 {} · 峰值 {} (USD)", snap.values[0], snap.cost_peak));
    m_ui["summary1"].set_text(std::format("合计 {} · 峰值 {} (次)", snap.values[1], snap.request_peak));
    for (int i = 0; i < 2; ++i) {
        m_ui[std::format("ticks{}", i)].set_text(snap.ticks);
        plot(m_ui[std::format("chart{}", i)], i, false);
    }

    if (!m_lua.exec(animate ? "refresh_ranks(true)" : "refresh_ranks(false)", "overview:ranks", m_err))
        m_failed = true;
}

bool Application::fail(std::string_view step) {
    m_log.error("{}: {}", step, alib0::format_error_summary(m_err));
    return false;
}

void Application::handle_key(const ave0::KeyEvent& ev) {
    using Code = ave0::KeyCode;
    if (!ev.pressed && !ev.repeat) return;
    if (ev.key == Code::Escape) m_host.request_close();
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
        auto& r = m_host.ui_renderer();
        const auto current = std::ranges::find(backends, r.text_backend());
        const auto next = (current - backends.begin() + 1) % backends.size();
        if (!r.switch_text_backend(backends[next], m_err)) m_failed = true;
    }
}

bool Application::setup() {
    if (!m_host.init(m_ui, {
            .title = "AgentGateway",
            .app_name = "aui0-admin",
            .width = m_cfg.width,
            .height = m_cfg.height,
            .headless = m_cfg.headless,
            .validation = m_cfg.validation,
            .renderer = {.font_path = m_cfg.font},
        }, m_err)) {
        return fail("UIHost");
    }
    m_host.on<ave0::KeyEvent>([this](const auto& ev) { handle_key(ev); });
    if (!m_host.headless()) m_debug.show_borders = m_cfg.debug;
    return build_ui();
}

bool Application::render_offscreen() {
    std::error_code ec;
    std::filesystem::create_directories("build/aui0-admin", ec);
    if (ec) {
        m_log.error("Output directory: {}", ec.message());
        return false;
    }
    auto& target = m_host.profile().offscreen_target();
    auto& upload = m_host.profile().upload_context();
    auto& ui_r = m_host.ui_renderer();
    auto render = [&](int index, const char* path) {
        if (!m_host.render_offscreen(m_debug, m_err)) return fail("Offscreen render");
        const auto stats = m_ui.layout().stats();
        m_log.info("Frame {}: nodes = {}, measured = {}, arranged = {}, committed = {}, focused = {}, "
                   "hovered = {}, damage = {}, rects = {}, glyphs = {}, draws = {}, redrawn = {}, partial = {}",
            index, m_ui.layout().node_count(), stats.measured, stats.arranged, stats.committed,
            entity_id(m_ui.focused()), entity_id(m_ui.hovered()), m_ui.layout().damage().size(),
            ui_r.last_rect_count(), ui_r.last_glyph_count(), ui_r.last_draw_calls(),
            ui_r.redrawn(), ui_r.partial_redrawn());
        if (index == 5 || index == 9) return !ui_r.redrawn() && m_ui.layout().damage().empty();
        if (index == 6 && (!ui_r.redrawn() || ui_r.partial_redrawn())) return false;
        if ((index == 7 || index == 8) && (!ui_r.partial_redrawn() || ui_r.last_rect_count() >= 80)) {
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
        const auto r = m_ui[id].rect();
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
    auto hover = [&](int day) {
        const auto r = m_cells[day].rect();
        m_ui.dispatch_pointer_move({r.x + r.width/2, r.y + r.height/2});
        return m_hover_day == day;
    };
    if (!hover(0) || !render(7, "build/aui0-admin/admin_partial_damage.png")) return false;
    m_ui.dispatch_pointer_move({-1, -1});
    if (m_hover_day != -1) return false;
    if (!hover(40) || !render(8, nullptr)) return false;
    m_debug.show_damage = false;
    if (!render(0, nullptr) || !ui_r.redrawn() || ui_r.partial_redrawn() || !render(9, nullptr))
        return false;
    if (!ui_r.start_transition({.kind = aui0::render::TransitionKind::CircleRipple,
            .duration = .45, .origin_x = .96f, .origin_y = .03f, .softness = .025f}, m_err))
        return fail("Theme transition");
    toggle_theme();
    const bool saved = ui_r.advance_transition(.18) &&
        render(10, "build/aui0-admin/admin_transition_ripple.png");
    ui_r.cancel_transition();
    return saved;
}

int Application::run() {
    if (m_cfg.headless) return !render_offscreen();
    const bool ok = m_host.run(m_debug, [this] {
        return !m_failed || fail("Switch glyph backend");
    }, m_err);
    if (!ok && !m_failed) (void)fail("Run");
    return !ok || m_failed;
}
} // namespace aui_admin

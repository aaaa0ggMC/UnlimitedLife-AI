#include "app.h"

#include <array>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <thread>

namespace aui_window {
using namespace aui0::layout;
using namespace aui0::ui;
using L = Length;

namespace {
    using Kind = ave0::GlyphBackendKind;
    struct PulseBadge { bool on = true; };
    constexpr Style row{.mode = Mode::Row, .gap = 8, .align = Align::Center};
    constexpr Style split{.mode = Mode::Row, .align = Align::Center, .justify = Justify::SpaceBetween};
    constexpr std::size_t initial_rows = 12;
    constexpr std::array backends{Kind::FastEdtSdf, Kind::BitmapAtlas, Kind::FreeTypeSdf, Kind::GpuVectorCurves};
    constexpr std::array names{"FastEdtSdf", "BitmapAtlas", "FreeTypeSdf", "GpuVectorCurves"};

    std::string entity_id(alib0::ecs::Entity e) {
        return e.is_valid() ? std::to_string(e.id) : "-";
    }
}

void Application::heading(Node* parent, const char* title) {
    const auto& t = m_ui.theme();
    (void)m_ui.create_text(parent, title, {}, {.color = t.accent, .scale = t.scale_heading});
}

void Application::build_ui() {
    const auto& t = m_ui.theme();
    auto* root = m_ui.root();
    m_ui.set_style(root, {.mode = Mode::Column, .padding = 20, .gap = 14});
    auto band = split;
    band.padding = 16;
    auto* top = make_card(m_ui, root, band);
    auto* title = m_ui.create(top, {.mode = Mode::Column, .gap = 4});
    (void)m_ui.create_text(title, m_cjk ? "AUI0 - ECS UI 综合展厅" : "AUI0 - ECS UI Gallery", {},
                           {.scale = t.scale_title});
    (void)m_ui.create_text(title, m_cjk ? "[D] 边框  [P] 内边距  [B] 切换文字后端  [Tab] 焦点  [Esc] 退出"
                                      : "[D] Borders  [P] Padding  [B] Text backend  [Tab] Focus  [Esc] Quit",
                           {}, {.color = t.text_muted, .scale = t.scale_small});
    auto* tags = m_ui.create(top, row);
    const auto current = std::ranges::find(backends, m_ui_renderer.text_backend());
    const auto idx = current - backends.begin();
    m_backend = make_badge(m_ui, tags, current == backends.end() ? "Unknown" : names[idx], t.accent)->next_layer.front();
    (void)make_badge(m_ui, tags, "Pure GPU", t.gold);

    using Labels = std::array<std::string_view, 3>;
    const auto labels = m_cjk ? Labels{"基础控件", "数值与旋转", "布局与滚动"}
                              : Labels{"Basics", "Values & Rotate", "Layout & Scroll"};
    auto tabs = make_tabs(m_ui, root, labels, {.style = {.height = L::fill()},
        .on_change = [this](std::size_t i) { m_scroll_dirty = i == 2; }});
    m_tabs = tabs.root;
    for (auto* page : tabs.pages) {
        auto style = page->style; // Keep the inactive pages hidden.
        style.mode = Mode::Row;
        style.gap = 16;
        m_ui.set_style(page, style);
    }
    build_basics(tabs.pages[0]);
    build_values(tabs.pages[1]);
    build_layout(tabs.pages[2]);

    band.padding = 12;
    auto* bottom = make_card(m_ui, root, band);
    m_status = m_ui.create_text(bottom, "", {}, {.color = t.text_muted, .scale = t.scale_small, .wrap = false});
    m_interaction = m_ui.create_text(bottom, "", {}, {.color = t.text_muted, .scale = t.scale_small, .wrap = false});
    update_status();
}

void Application::build_basics(Node* page) {
    const auto& t = m_ui.theme();
    auto* left = make_card(m_ui, page, {.mode = Mode::Column, .width = L::percent(50), .padding = 18, .gap = 12});
    heading(left, m_cjk ? "按钮变体 (Button)" : "Button variants");
    auto* buttons = m_ui.create(left, row);
    m_primary = make_button(m_ui, buttons, m_cjk ? "主要操作 (0)" : "Primary (0)", {
        .variant = ButtonVariant::Primary, .on_click = [this] {
            set_button_label(m_ui, m_primary, std::format("{} ({})", m_cjk ? "主要操作" : "Primary", ++m_clicks));
        }});
    (void)make_button(m_ui, buttons, m_cjk ? "次要按钮" : "Secondary");
    (void)make_button(m_ui, buttons, m_cjk ? "幽灵" : "Ghost", {.variant = ButtonVariant::Ghost});
    (void)make_button(m_ui, buttons, m_cjk ? "危险" : "Danger", {.variant = ButtonVariant::Danger});
    (void)make_button(m_ui, left, m_cjk ? "已禁用" : "Disabled", {.disabled = true});
    (void)make_separator(m_ui, left);
    heading(left, m_cjk ? "选择与开关 (Checkbox / Switch)" : "Checkbox / Switch");
    (void)make_checkbox(m_ui, left, m_cjk ? "启用自动保存" : "Enable autosave", {.checked = true});
    m_grid = make_checkbox(m_ui, left, m_cjk ? "显示网格辅助线" : "Show grid guides", {
        .checked = m_debug.show_borders, .on_change = [this](bool on) { m_debug.show_borders = on; }});
    (void)make_switch(m_ui, left, m_cjk ? "平滑动画开关" : "Smooth animations", {.on = true});
    (void)make_switch(m_ui, left, m_cjk ? "静音模式" : "Mute");

    auto* right = make_card(m_ui, page, {.mode = Mode::Column, .width = L::fill(), .padding = 18, .gap = 12});
    heading(right, m_cjk ? "文本输入 (TextInput · UTF-8)" : "TextInput / UTF-8");
    const char* initial = m_cjk ? "你好 AUI0" : "Hello AUI0";
    const char* prefix = m_cjk ? "实时预览：" : "Preview: ";
    m_first = make_text_input(m_ui, right, {.value = initial,
        .placeholder = m_cjk ? "输入中英文后按 Enter..." : "Type and press Enter...",
        .on_change = [this, prefix](std::string_view s) { m_ui.set_text(m_preview, std::format("{}{}", prefix, s)); },
        .on_submit = [this](std::string_view s) {
            m_ui.set_text(m_log_line, std::format("{}{}", m_cjk ? "最近提交：" : "Submitted: ", s));
        }});
    m_second = make_text_input(m_ui, right, {.placeholder = m_cjk ? "第二输入框（支持 Tab 切换）" : "Second input (Tab to switch)"});
    m_preview = m_ui.create_text(right, std::format("{}{}", prefix, initial), {}, {.scale = t.scale_body, .wrap = false});
    m_log_line = m_ui.create_text(right, m_cjk ? "最近提交：-" : "Submitted: -", {},
                                  {.color = t.text_muted, .scale = t.scale_body, .wrap = false});
    (void)make_separator(m_ui, right);
    heading(right, m_cjk ? "文字装饰与自定义徽标 (Badge / Text)" : "Badges & text decoration");
    auto* tags = m_ui.create(right, row);
    (void)make_badge(m_ui, tags, "ECS", t.accent);
    (void)make_badge(m_ui, tags, "Hive", t.primary_hover);
    (void)make_badge(m_ui, tags, "Zero-RTTI", t.gold);
    (void)make_badge(m_ui, tags, "#embed", t.danger_hover);
    const char* prompt = m_cjk ? "点击这段纯文本 Text" : "Click this plain Text";
    auto* link = m_ui.create_text(right, prompt, {}, {.color = t.primary_hover, .underline = true});
    m_ui.attach<CanClick>(link, CanClick{.on_click = [this, link, prompt](Entity, Point) {
        auto text = *m_ui.get<Text>(link);
        const bool active = text.content == prompt;
        text.content = active ? (m_cjk ? "纯文本也能响应点击！" : "Text handles clicks!") : prompt;
        text.color = active ? m_ui.theme().gold : m_ui.theme().primary_hover;
        m_ui.set_text_props(link, std::move(text));
    }});
    (void)m_ui.create_text(right, m_cjk ? "旧版 SoftwareRenderer 已移除" : "SoftwareRenderer removed", {},
                           {.color = t.text_muted, .scale = t.scale_body, .strikethrough = true});
    auto* pulse = m_ui.create(right, row);
    auto* dot = m_ui.create_panel(pulse, {.width = L::px(12), .height = L::px(12)}, {.background = t.accent, .radius = 6});
    (void)m_ui.create_text(pulse, "PulseBadge  /  CanTick every 0.5s", {}, {.color = t.text_muted, .scale = t.scale_small});
    m_ui.attach<PulseBadge>(dot);
    m_ui.attach<CanTick>(dot, CanTick{.interval_sec = .5, .on_tick = [this, dot](Entity, double) {
        auto& state = *m_ui.get<PulseBadge>(dot);
        state.on = !state.on;
        m_ui.get<Visual>(dot)->background = state.on ? m_ui.theme().accent : m_ui.theme().control_border;
        m_ui.invalidate_rect(dot, {0, 0, 12, 12});
        return true;
    }});
}

void Application::build_values(Node* page) {
    const auto& t = m_ui.theme();
    auto* left = make_card(m_ui, page, {.mode = Mode::Column, .width = L::percent(48), .padding = 18, .gap = 14});
    heading(left, m_cjk ? "滑块 (Slider)" : "Sliders");
    auto caption = [&](Node* parent, const char* name, std::string value, Color color) {
        auto* line = m_ui.create(parent, split);
        (void)m_ui.create_text(line, name, {}, {.scale = t.scale_body});
        return m_ui.create_text(line, std::move(value), {}, {.color = color, .scale = t.scale_body});
    };
    const Style group{.mode = Mode::Column, .gap = 6};
    auto* angle = m_ui.create(left, group);
    const char* unit = m_cjk ? "°" : " deg";
    auto* degrees = caption(angle, m_cjk ? "旋转角度" : "Rotation", std::format("12{}", unit), t.gold);
    m_angle = make_slider(m_ui, angle, {.min = -45, .max = 45, .value = 12, .step = 1,
        .on_change = [this, degrees, unit](float value) {
            auto style = m_rotated->style;
            style.rotation = value;
            m_ui.set_style(m_rotated, style);
            m_ui.set_text(degrees, std::format("{:.0f}{}", value, unit));
        }});
    auto* smooth = m_ui.create(left, group);
    auto* stepped = m_ui.create(left, group);
    (void)make_separator(m_ui, left);
    heading(left, m_cjk ? "进度条 (ProgressBar)" : "Progress bars");
    auto progress = [&](Node* slot, const char* title, float value, float step, Color color) -> Node* {
        auto* line = m_ui.create(left, row);
        auto* bar = make_progress_bar(m_ui, line, {.value = value / 100, .accent = color});
        auto percent = std::format("{:.0f}%", value);
        auto* label = m_ui.create_text(line, percent, {.width = L::px(48)},
                                       {.scale = t.scale_body, .align = TextAlign::End});
        if (!slot) return nullptr;
        auto* number = caption(slot, title, percent, step ? t.accent : t.primary_hover);
        return make_slider(m_ui, slot, {.max = 100, .value = value, .step = step, .accent = color,
            .on_change = [this, bar, label, number](float v) {
                set_progress(m_ui, bar, v / 100);
                auto s = std::format("{:.0f}%", v);
                m_ui.set_text(label, s);
                m_ui.set_text(number, s);
            }});
    };
    m_progress = progress(smooth, m_cjk ? "连续进度" : "Continuous", 65, 0, t.primary);
    progress(stepped, m_cjk ? "步进进度 (5%)" : "Steps of 5%", 35, 5, t.accent);
    progress(nullptr, "", 100, 0, t.success);

    auto* right = make_card(m_ui, page, {.mode = Mode::Column, .width = L::fill(), .padding = 18, .gap = 12});
    heading(right, m_cjk ? "实时旋转与斜边裁剪" : "Live rotation & clipping");
    auto* stage = m_ui.create_panel(right, {.height = L::fill(), .align = Align::Center},
                                    {.background = t.surface, .radius = 10});
    m_rotated = m_ui.create_panel(stage, {.width = L::percent(68), .height = L::px(144),
                                         .align = Align::Center, .rotation = 12},
                                  {Color::hex(0x464098), Color::hex(0xa99eff), 2, 12});
    (void)m_ui.create_panel(m_rotated, {.width = L::px(68), .height = L::px(68), .x = 114, .y = 28,
                                        .rotation = 22}, {Color::hex(0x7863de), t.gold, 3, 8});
    (void)m_ui.create_text(m_rotated, m_cjk ? "Rotated & Clipped GPU Text — 超出斜边自动精确裁剪！"
                                            : "Rotated & Clipped GPU Text - clipped at the tilted edge!",
                           {.width = L::percent(94), .y = -32}, {.scale = 2.25f, .wrap = false});
    (void)make_slider(m_ui, m_rotated, {.value = .55f, .accent = t.accent,
                                       .style = {.width = L::percent(55), .x = -50, .y = 26}});
    (void)m_ui.create_text(right, m_cjk ? "拖动左侧「旋转角度」滑块，或直接拖动紫色卡片内的旋转滑块"
                                       : "Drag Rotation or try the tilted slider inside the purple card.",
                           {}, {.color = t.text_muted, .scale = t.scale_small});
}

Application::Node* Application::add_item(std::size_t index) {
    const auto& t = m_ui.theme();
    auto style = row;
    style.padding = 10;
    auto* item = m_ui.create_panel(m_scroll.content, style, {.background = t.control_active, .radius = t.radius_md});
    (void)make_badge(m_ui, item, std::format(" {:02} ", index), t.primary_hover);
    auto* text = m_ui.create(item, {.mode = Mode::Column, .width = L::fill(), .gap = 3});
    (void)m_ui.create_text(text, std::format("{} {:02}", m_cjk ? "布局节点" : "Layout node", index), {}, {.scale = t.scale_body});
    (void)m_ui.create_text(text, m_cjk ? "滚轮浏览 · 视口裁剪与增量布局" : "Wheel scrolling / viewport clipping", {},
                           {.color = t.text_muted, .scale = t.scale_small});
    const bool added = index > initial_rows;
    (void)make_badge(m_ui, item, added ? "NEW" : index % 3 ? "READY" : "CACHED",
                     added ? t.gold : index % 3 ? t.success : t.primary_hover);
    return item;
}

void Application::build_layout(Node* page) {
    const auto& t = m_ui.theme();
    auto* left = make_card(m_ui, page, {.mode = Mode::Column, .width = L::percent(55), .padding = 18, .gap = 12});
    auto* top = m_ui.create(left, split);
    heading(top, m_cjk ? "滚动视图 (ScrollView)" : "ScrollView");
    auto* actions = m_ui.create(top, row);
    (void)make_button(m_ui, actions, m_cjk ? "添加项" : "Add item", {.variant = ButtonVariant::Primary,
        .on_click = [this] {
            add_item(m_scroll.content->next_layer.size() + 1);
            m_scroll_dirty = true;
        }});
    (void)make_button(m_ui, actions, m_cjk ? "清空新增" : "Clear added", {.variant = ButtonVariant::Ghost,
        .on_click = [this] {
            const auto& items = m_scroll.content->next_layer;
            while (items.size() > initial_rows && m_ui.remove(items.back())) {}
            m_scroll_dirty = true;
        }});
    m_scroll = make_scroll_view(m_ui, left, {.height = L::fill()}, {.content_padding = 4, .content_gap = 8});
    for (std::size_t i = 1; i <= initial_rows; ++i) add_item(i);

    auto* right = make_card(m_ui, page, {.mode = Mode::Column, .width = L::fill(), .padding = 18, .gap = 12});
    heading(right, m_cjk ? "自动换行与动态扩容" : "Wrapping & auto sizing");
    (void)m_ui.create_text(right, m_cjk ? "调整窗口宽度，观察文字如何根据可用空间自动换行。下方容器没有固定高度，内容改变时，布局会重新计算锚点的位置。"
        : "Resize the window to wrap this paragraph. The group below has no fixed height. Its content determines the position of the anchor card.",
        {.padding = 8}, {.color = t.text_muted, .scale = t.scale_body, .line_height = 1.5f});
    (void)make_separator(m_ui, right);
    auto* group = m_ui.create(right, {.mode = Mode::Column, .gap = 12});
    const char* brief = m_cjk ? "01  自动高度：一行文本" : "01  Auto height: one line";
    auto* text = m_ui.create_text(group, brief, {}, {.scale = t.scale_body});
    (void)make_button(m_ui, group, m_cjk ? "切换长短文本" : "Toggle text length", {.on_click = [this, text, brief] {
        const char* full = m_cjk ? "01  更新文本\n02  测量内容\n03  扩展容器\n04  移动锚点"
                                 : "01  Update text\n02  Measure content\n03  Grow container\n04  Move anchor";
        m_ui.set_text(text, m_ui.get<Text>(text)->content == brief ? full : brief);
    }});
    auto* anchor = m_ui.create_panel(right, {.padding = 14}, {t.control, t.control_border, 1, t.radius_md});
    (void)m_ui.create_text(anchor, m_cjk ? "跟随下移的锚点卡片" : "Anchor card follows the group", {}, {.color = t.gold});
    (void)make_badge(m_ui, right, m_cjk ? "当前容器：Hive<Node<UIWrapper>> + 局部增量" : "Hive<Node<UIWrapper>> + incremental layout", t.accent);
}

void Application::sync_scroll(VkExtent2D size, float offset) {
    // set_scroll_y clamps against measured bounds, unavailable while the page is hidden.
    m_ui.update({float(size.width), float(size.height)});
    set_scroll_y(m_ui, m_scroll.root, offset);
    m_ui_renderer.mark_dirty();
    m_scroll_dirty = false;
}

void Application::update_status() {
    // Snapshot the last render on interaction; an idle frame must not dirty itself.
    m_ui.set_text(m_status, std::format("{} | nodes {} | rects {} | glyphs {} | draws {}",
        m_ui_renderer.text_backend_id(), m_ui.layout().node_count(), m_ui_renderer.last_rect_count(),
        m_ui_renderer.last_glyph_count(), m_ui_renderer.last_draw_calls()));
    m_ui.set_text(m_interaction, std::format("focused {} | hovered {} | redrawn {}",
        entity_id(m_ui.focused()), entity_id(m_ui.hovered()), m_ui_renderer.redrawn() ? "yes" : "no"));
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
    m_status_dirty = true;
    // Both sets of key codes and the low four modifier bits follow GLFW.
    const auto mods = static_cast<Modifiers>(static_cast<unsigned>(ev.mods) & 0xf);
    if (m_ui.dispatch_key(static_cast<Key>(ev.key), mods) != EventResult::Pass) return;
    if (ev.key == Code::Escape) m_quit = true;
    if (ev.repeat || m_ui.focused() == m_first->data.get_entity() || m_ui.focused() == m_second->data.get_entity()) return;
    if (ev.key == Code::D) set_checked(m_ui, m_grid, !m_debug.show_borders, true);
    if (ev.key == Code::P) m_debug.show_padding = !m_debug.show_padding;
    if (ev.key == Code::R) {
        m_debug.show_damage = !m_debug.show_damage;
        m_log.info("Damage highlight = {}", m_debug.show_damage);
    }
    if (ev.key == Code::B) {
        const auto current = std::ranges::find(backends, m_ui_renderer.text_backend());
        const auto next = (current - backends.begin() + 1) % backends.size();
        if (!m_ui_renderer.switch_text_backend(backends[next], m_err)) m_failed = true;
        else m_ui.set_text(m_backend, names[next]);
    }
}

bool Application::setup() {
    if (!m_cfg.headless) {
        if (!m_window.create({.ctx = &m_context, .title = "AUI0 - ECS UI Gallery",
                              .width = m_cfg.width, .height = m_cfg.height}, m_err)) return fail("Window");
        m_window.bind_input(m_input);
        m_window.on<ave0::WindowResizeEvent>([this](const auto& ev) { m_window_size = {ev.width, ev.height}; });
        m_window.on<ave0::KeyEvent>([this](const auto& ev) { handle_key(ev); });
        m_window.on<ave0::CharEvent>([this](const auto& ev) {
            if (m_ui.dispatch_char(ev.codepoint) == EventResult::Consume) m_status_dirty = true;
        });
        m_window.on<ave0::MouseScrollEvent>([this](const auto& ev) {
            if (m_ui.dispatch_scroll(mouse_px(), float(ev.dx), float(ev.dy)) == EventResult::Consume) m_status_dirty = true;
        });
        m_window.on<ave0::WindowFocusEvent>([this](const auto& ev) {
            if (!ev.focused) {
                m_ui.clear_capture();
                m_ui.clear_hover();
                m_status_dirty = true;
            }
        });
        m_debug.show_borders = m_cfg.debug;
    }
    auto spec = m_cfg.headless
        ? ave0::WithProfile::offscreen(m_cfg.width, m_cfg.height, ave0::Format::R8G8B8A8Srgb, &m_context, m_cfg.validation)
        : ave0::WithProfile::windowed(m_window, &m_context, m_cfg.validation);
    spec.instance.app_name = "aui0-window";
    if (!m_profile.build(spec, m_err)) return fail("RenderProfile");
    m_renderer = ave0::Renderer(m_profile);
    if (!m_ui_renderer.init(m_profile, m_ui, {.font_path = m_cfg.font, .clear_color = {.010f, .015f, .026f, 1.f}}, m_err))
        return fail("UI renderer");
    m_cjk = m_ui_renderer.has_cjk_font();
    build_ui();
    return true;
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
        if (!m_ui_renderer.update(target.extent(), m_debug, false, m_err)) return fail("UI update");
        if (path) {
            update_status();
            if (!m_ui_renderer.update(target.extent(), m_debug, false, m_err)) return fail("Status update");
        }
        if (!upload.submit_immediate([&](VkCommandBuffer cmd) {
            target.begin(cmd);
            m_ui_renderer.draw(cmd);
            target.end(cmd);
        }, m_err)) return fail("Offscreen render");
        const auto stats = m_ui.layout().stats();
        m_log.info("Frame {}: nodes = {}, measured = {}, arranged = {}, committed = {}, clicks = {}, focused = {}, "
                   "hovered = {}, damage = {}, rects = {}, glyphs = {}, draws = {}, redrawn = {}",
            index, m_ui.layout().node_count(), stats.measured, stats.arranged, stats.committed, m_clicks,
            entity_id(m_ui.focused()), entity_id(m_ui.hovered()), m_ui.layout().damage().size(),
            m_ui_renderer.last_rect_count(), m_ui_renderer.last_glyph_count(), m_ui_renderer.last_draw_calls(),
            m_ui_renderer.redrawn());
        if (!path) return !m_ui_renderer.redrawn() && m_ui.layout().damage().empty();
        auto out = alib0::load_entry(path, m_err).open(alib0::OpenMode::Write, alib0::native::Sync{}, m_err);
        if (!out.is_open() || !target.color_image().save(upload, out, ave0::ImageFileFormat::Png, 90, m_err))
            return fail("Save PNG");
        m_log.info("Saved {} ({}x{})", path, m_cfg.width, m_cfg.height);
        return true;
    };
    if (!render(1, "build/aui0-window/tab0_basics.png")) return false;
    const auto r = m_ui.get<UIRect>(m_primary)->rect;
    const Point pointer{r.x + r.width / 2, r.y + r.height / 2};
    m_ui.dispatch_pointer_move(pointer);
    m_ui.dispatch_pointer_down(pointer);
    m_ui.dispatch_pointer_up(pointer);
    set_checked(m_ui, m_grid, true, true);
    m_debug.show_padding = true;
    m_ui.set_focus(m_first->data.get_entity());
    if (m_ui.dispatch_char(U'!') != EventResult::Consume || m_clicks != 1) {
        m_log.error("Headless button or text input dispatch failed");
        return false;
    }
    if (!render(2, "build/aui0-window/tab0_debug.png")) return false;
    set_checked(m_ui, m_grid, false, true);
    m_debug.show_padding = false;
    set_active_tab(m_ui, m_tabs, 1);
    set_slider_value(m_ui, m_angle, 18, true);
    set_slider_value(m_ui, m_progress, 78, true);
    if (!render(3, "build/aui0-window/tab1_values.png")) return false;
    set_active_tab(m_ui, m_tabs, 2);
    sync_scroll(target.extent(), 120.f);
    return render(4, "build/aui0-window/tab2_layout.png") && render(5, nullptr);
}

bool Application::run_windowed() {
    using Clock = std::chrono::steady_clock;
    Point last{-1, -1};
    while (!m_window.should_close()) {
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
            m_scroll_dirty = active_tab(m_ui, m_tabs) == 2;
        }
        const auto size = m_profile.swapchain().extent();
        const auto p = mouse_px();
        if (p.x != last.x || p.y != last.y) {
            const auto previous = m_ui.hovered();
            if (m_ui.dispatch_pointer_move(p) != previous) m_status_dirty = true;
            last = p;
        }
        if (m_input.is_mouse_just_pressed(ave0::MouseButton::Left)) {
            m_ui.dispatch_pointer_down(p);
            m_status_dirty = true;
        }
        if (m_input.is_mouse_just_released(ave0::MouseButton::Left)) {
            m_ui.dispatch_pointer_up(p);
            m_status_dirty = true;
        }
        m_input.end_frame();
        m_ui.tick(std::chrono::duration<double>(Clock::now().time_since_epoch()).count());
        if (m_scroll_dirty) sync_scroll(size, scroll_y(m_ui, m_scroll.root));
        if (m_status_dirty || !m_ui_renderer.last_draw_calls()) {
            update_status();
            m_status_dirty = !m_ui_renderer.last_draw_calls();
        }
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
} // namespace aui_window

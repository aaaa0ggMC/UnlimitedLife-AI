#include "app.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <numbers>
#include <span>
#include <vector>

namespace aui_window {
using namespace aui0::layout;
using namespace aui0::ui;
using L = Length;

namespace {
    using Kind = ave0::GlyphBackendKind;
    using TKind = aui0::render::TransitionKind;

    constexpr unsigned char sandbox_aui[] = {
#embed "sandbox.aui"
    };

    struct PulseBadge { bool on = true; };

    constexpr Style row{.mode = Mode::Row, .gap = 8, .align = Align::Center};
    constexpr Style split{.mode = Mode::Row, .align = Align::Center, .justify = Justify::SpaceBetween};
    constexpr std::size_t initial_rows = 12;
    constexpr std::array backends{Kind::FastEdtSdf, Kind::BitmapAtlas, Kind::FreeTypeSdf, Kind::GpuVectorCurves};
    constexpr std::array names{"FastEdtSdf", "BitmapAtlas", "FreeTypeSdf", "GpuVectorCurves"};
    constexpr std::array clear_rgba{.010f, .015f, .026f, 1.f};

    constexpr std::array<Color, 4> accent_palette{
        Color::hex(0x2563eb),
        Color::hex(0x0d9488),
        Color::hex(0x7c3aed),
        Color::hex(0xd97706),
    };
    constexpr std::array<const char*, 4> accent_names{
        "Ocean Blue", "Teal Mint", "Royal Violet", "Amber Gold"
    };

    constexpr std::array<std::string_view, 5> svg_icons{
        // Sun
        "M12 8a4 4 0 1 0 0 8a4 4 0 1 0 0-8zM12 2v3m0 14v3M2 12h3m14 0h3M4.9 4.9l2.1 2.1m10 10 2.1 2.1M4.9 19.1l2.1-2.1m10-10 2.1-2.1",
        // Bolt
        "M13 2L3 14h8l-1 8 10-12h-8l1-8z",
        // Layers
        "M12 2L2 7l10 5 10-5-10-5zM2 12l10 5 10-5M2 17l10 5 10-5",
        // Code
        "M8 6l-6 6 6 6M16 6l6 6-6 6M14 4l-4 16",
        // Sliders
        "M4 6h16M4 12h16M4 18h16M9 3v6M15 9v6M11 15v6",
    };

    std::string entity_id(alib0::ecs::Entity e) {
        return e.is_valid() ? std::to_string(e.id) : "-";
    }
}

void Application::heading(Node* parent, const char* title) {
    const auto& t = m_ui.theme();
    (void)m_ui.create_text(parent, title, {}, {.color = t.accent, .scale = t.scale_heading});
}

bool Application::build_ui() {
    const auto& t = m_ui.theme();
    auto* root = m_ui.root();
    m_ui.set_style(root, {.mode = Mode::Column, .padding = 20, .gap = 14});

    auto band = split;
    band.padding = 16;
    auto* top = make_card(m_ui, root, band);
    auto* title = m_ui.create(top, {.mode = Mode::Column, .gap = 4});
    auto* title_row = m_ui.create(title, row);
    (void)m_ui.create_text(title_row, m_cjk ? "AUI0 - ECS UI 综合展厅" : "AUI0 - ECS UI Gallery", {},
                           {.scale = t.scale_title});
    (void)m_ui.create_text(title, m_cjk ? "[D] 边框  [P] 内边距  [R] 脏区高亮  [B] 切换文字后端  [Tab] 焦点  [Esc] 退出"
                                      : "[D] Borders  [P] Padding  [R] Damage  [B] Text backend  [Tab] Focus  [Esc] Quit",
                           {}, {.color = t.text_muted, .scale = t.scale_small});
    auto* tags = m_ui.create(top, row);
    const auto current = std::ranges::find(backends, m_host.ui_renderer().text_backend());
    const auto idx = current - backends.begin();
    m_backend = m_ui.handle(make_badge(m_ui, tags, current == backends.end() ? "Unknown" : names[idx], t.accent));
    (void)make_badge(m_ui, tags, "UIHost", t.primary_hover);
    (void)make_badge(m_ui, tags, "Pure GPU", t.gold);

    using Labels = std::array<std::string_view, 6>;
    const auto labels = m_cjk ? Labels{"基础控件", "数值与旋转", "布局与滚动", "表单与浮层", "特效与脚本", "ImGui 控件"}
                              : Labels{"Basics", "Values & Rotate", "Layout & Scroll", "Forms & Overlay", "Effects & Script", "ImGui Widgets"};
    std::vector<MenuSpec> menus;
    auto& pages = menus.emplace_back(m_cjk ? "页面" : "Pages");
    for (std::size_t i = 0; i < labels.size(); ++i) {
        pages.items.push_back({.label = std::string(labels[i]),
            .on_click = [this, i] { set_active_tab(m_ui, m_tabs.raw(), i, true); }});
    }
    auto& view = menus.emplace_back(m_cjk ? "视图" : "View");
    view.items.push_back({.label = m_cjk ? "切换边框" : "Toggle borders", .shortcut = "D",
        .on_click = [this] { set_checked(m_ui, m_grid.raw(), !m_debug.show_borders, true); }});
    view.items.push_back({.label = m_cjk ? "切换内边距" : "Toggle padding", .shortcut = "P",
        .on_click = [this] { m_debug.show_padding = !m_debug.show_padding; }});
    view.items.push_back({.separator = true});
    view.items.push_back({.label = m_cjk ? "显示后端徽标" : "Backend badges", .checkable = true, .checked = true,
        .on_toggle = [badges = m_ui.handle(tags)](bool show) { badges.set_visible(show); }});
    (void)make_menu_bar(m_ui, title_row, std::move(menus), {.style = {.width = L::px(168)}});
    auto tabs = make_tabs(m_ui, root, labels, {.style = {.height = L::fill()},
        .on_change = [this](std::size_t i) {
            m_status_dirty = true;
            if (i == 4) replay_easings();
        }});
    m_tabs = m_ui.handle(tabs.root);
    for (auto* page : tabs.pages) {
        m_ui.handle(page).edit_style([](Style& s) {
            s.mode = Mode::Row;
            s.gap = 16;
        });
    }

    build_basics(tabs.pages[0]);
    build_values(tabs.pages[1]);
    build_layout(tabs.pages[2]);
    build_forms(tabs.pages[3]);
    if (!build_effects(tabs.pages[4])) return false;
    build_imgui(tabs.pages[5]);

    band.padding = 12;
    auto* bottom = make_card(m_ui, root, band);
    m_status = m_ui.handle(m_ui.create_text(bottom, "", {}, {.color = t.text_muted, .scale = t.scale_small, .wrap = false}));
    m_interaction = m_ui.handle(m_ui.create_text(bottom, "", {}, {.color = t.text_muted, .scale = t.scale_small, .wrap = false}));

    // 全局模态 Dialog（经由 OverlayKind::Modal 自动挂载到顶层 scene_root，不依赖 root 为 Stack）
    auto* dlg = make_dialog(m_ui, root, {
        .title = m_cjk ? "模态对话框 (<dialog>)" : "Modal Dialog (<dialog>)",
        .open = false,
        .width = 420.f,
    });
    m_dialog = m_ui.handle(dlg).as<Dialog>();
    auto* dlg_body = m_dialog.content().raw();
    (void)m_ui.create_text(dlg_body, m_cjk ? "这是一个挂载在根 Stack 上的模态弹窗。点击遮罩层、右上角 × 或按 Esc 均可关闭。"
                                           : "A modal dialog mounted on the root Stack. Click backdrop, ×, or press Esc to close.",
                           {}, {.color = t.text_muted, .scale = t.scale_body, .line_height = 1.5f});
    auto* dlg_actions = m_ui.create(dlg_body, {.mode = Mode::Row, .width = L::fill(), .gap = 8, .justify = Justify::End});
    (void)make_button(m_ui, dlg_actions, m_cjk ? "知道了" : "Got it", {
        .variant = ButtonVariant::Primary,
        .on_click = [this] { m_dialog.set_open(false, true); },
    });

    update_status();
    return true;
}

void Application::build_basics(Node* page) {
    const auto& t = m_ui.theme();
    auto* left = make_card(m_ui, page, {.mode = Mode::Column, .width = L::percent(50), .padding = 18, .gap = 12});
    heading(left, m_cjk ? "按钮变体 (Button)" : "Button variants");
    auto* buttons = m_ui.create(left, row);
    m_primary = m_ui.handle(make_button(m_ui, buttons, m_cjk ? "主要操作 (0)" : "Primary (0)", {
        .variant = ButtonVariant::Primary, .on_click = [this] {
            m_primary.set_text(std::format("{} ({})", m_cjk ? "主要操作" : "Primary", ++m_clicks));
        }}));
    (void)make_button(m_ui, buttons, m_cjk ? "次要按钮" : "Secondary");
    (void)make_button(m_ui, buttons, m_cjk ? "幽灵" : "Ghost", {.variant = ButtonVariant::Ghost});
    (void)make_button(m_ui, buttons, m_cjk ? "危险" : "Danger", {.variant = ButtonVariant::Danger});
    (void)make_button(m_ui, left, m_cjk ? "已禁用" : "Disabled", {.disabled = true});
    (void)make_separator(m_ui, left);
    heading(left, m_cjk ? "选择与开关 (Checkbox / Switch)" : "Checkbox / Switch");
    (void)make_checkbox(m_ui, left, m_cjk ? "启用自动保存" : "Enable autosave", {.checked = true});
    m_grid = m_ui.handle(make_checkbox(m_ui, left, m_cjk ? "显示网格辅助线" : "Show grid guides", {
        .checked = m_debug.show_borders, .on_change = [this](bool on) { m_debug.show_borders = on; }}));
    (void)make_switch(m_ui, left, m_cjk ? "平滑动画开关" : "Smooth animations", {.on = true});
    (void)make_switch(m_ui, left, m_cjk ? "静音模式" : "Mute");

    auto* right = make_card(m_ui, page, {.mode = Mode::Column, .width = L::fill(), .padding = 18, .gap = 12});
    heading(right, m_cjk ? "文本输入 (TextInput · UTF-8)" : "TextInput / UTF-8");
    const char* initial = m_cjk ? "你好 AUI0" : "Hello AUI0";
    const char* prefix = m_cjk ? "实时预览：" : "Preview: ";
    m_first = m_ui.handle(make_text_input(m_ui, right, {.value = initial,
        .placeholder = m_cjk ? "输入中英文后按 Enter..." : "Type and press Enter...",
        .on_change = [this, prefix](std::string_view s) { m_preview.set_text(std::format("{}{}", prefix, s)); },
        .on_submit = [this](std::string_view s) {
            m_log_line.set_text(std::format("{}{}", m_cjk ? "最近提交：" : "Submitted: ", s));
        }}));
    m_second = m_ui.handle(make_text_input(m_ui, right, {
        .placeholder = m_cjk ? "第二输入框（支持 Tab 切换）" : "Second input (Tab to switch)"}));
    m_preview = m_ui.handle(m_ui.create_text(right, std::format("{}{}", prefix, initial), {}, {.scale = t.scale_body, .wrap = false}));
    m_log_line = m_ui.handle(m_ui.create_text(right, m_cjk ? "最近提交：-" : "Submitted: -", {},
                                              {.color = t.text_muted, .scale = t.scale_body, .wrap = false}));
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
        return m_ui.handle(m_ui.create_text(line, std::move(value), {}, {.color = color, .scale = t.scale_body}));
    };
    const Style group{.mode = Mode::Column, .gap = 6};
    auto* angle = m_ui.create(left, group);
    const char* unit = m_cjk ? "°" : " deg";
    auto degrees = caption(angle, m_cjk ? "旋转角度" : "Rotation", std::format("12{}", unit), t.gold);
    m_angle = m_ui.handle(make_slider(m_ui, angle, {.min = -45, .max = 45, .value = 12, .step = 1,
        .on_change = [this, degrees, unit](float value) {
            m_rotated.edit_style([value](Style& s) { s.rotation = value; });
            degrees.set_text(std::format("{:.0f}{}", value, unit));
        }}));
    auto* smooth = m_ui.create(left, group);
    auto* stepped = m_ui.create(left, group);
    (void)make_separator(m_ui, left);
    heading(left, m_cjk ? "进度条 (ProgressBar)" : "Progress bars");
    auto progress = [&](Node* slot, const char* title, float value, float step, Color color) -> Handle {
        auto* line = m_ui.create(left, row);
        auto* bar = make_progress_bar(m_ui, line, {.value = value / 100, .accent = color});
        auto percent = std::format("{:.0f}%", value);
        auto label = m_ui.handle(m_ui.create_text(line, percent, {.width = L::px(48)},
                                                  {.scale = t.scale_body, .align = TextAlign::End}));
        if (!slot) return {};
        auto number = caption(slot, title, percent, step ? t.accent : t.primary_hover);
        return m_ui.handle(make_slider(m_ui, slot, {.max = 100, .value = value, .step = step, .accent = color,
            .on_change = [this, bar, label, number](float v) {
                set_progress(m_ui, bar, v / 100);
                auto s = std::format("{:.0f}%", v);
                label.set_text(s);
                number.set_text(s);
            }}));
    };
    m_progress = progress(smooth, m_cjk ? "连续进度" : "Continuous", 65, 0, t.primary);
    (void)progress(stepped, m_cjk ? "步进进度 (5%)" : "Steps of 5%", 35, 5, t.accent);
    (void)progress(nullptr, "", 100, 0, t.success);

    auto* right = make_card(m_ui, page, {.mode = Mode::Column, .width = L::fill(), .padding = 18, .gap = 12});
    heading(right, m_cjk ? "实时旋转与斜边裁剪" : "Live rotation & clipping");
    auto* stage = m_ui.create_panel(right, {.height = L::fill(), .align = Align::Center},
                                    {.background = t.surface, .radius = 10});
    auto* rotated = m_ui.create_panel(stage, {.width = L::percent(68), .height = L::px(144),
                                              .align = Align::Center, .rotation = 12},
                                      {Color::hex(0x464098), Color::hex(0xa99eff), 2, 12});
    m_rotated = m_ui.handle(rotated);
    (void)m_ui.create_panel(rotated, {.width = L::px(68), .height = L::px(68), .x = 114, .y = 28,
                                      .rotation = 22}, {Color::hex(0x7863de), t.gold, 3, 8});
    (void)m_ui.create_text(rotated, m_cjk ? "Rotated & Clipped GPU Text — 超出斜边自动精确裁剪！"
                                          : "Rotated & Clipped GPU Text - clipped at the tilted edge!",
                           {.width = L::percent(94), .y = -32}, {.scale = 2.25f, .wrap = false});
    (void)make_slider(m_ui, rotated, {.value = .55f, .accent = t.accent,
                                      .style = {.width = L::percent(55), .x = -50, .y = 26}});
    (void)m_ui.create_text(right, m_cjk ? "拖动左侧「旋转角度」滑块，或直接拖动紫色卡片内的旋转滑块"
                                       : "Drag Rotation or try the tilted slider inside the purple card.",
                           {}, {.color = t.text_muted, .scale = t.scale_small});
}

Application::Node* Application::add_item(std::size_t index) {
    const auto& t = m_ui.theme();
    auto style = row;
    style.padding = 10;
    auto* item = m_ui.create_panel(m_scroll.content().raw(), style, {.background = t.control_active, .radius = t.radius_md});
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
            if (auto* c = m_scroll.content().raw()) add_item(c->next_layer.size() + 1);
        }});
    (void)make_button(m_ui, actions, m_cjk ? "清空新增" : "Clear added", {.variant = ButtonVariant::Ghost,
        .on_click = [this] {
            if (auto* c = m_scroll.content().raw()) {
                while (c->next_layer.size() > initial_rows && m_ui.remove(c->next_layer.back())) {}
            }
        }});
    auto sv = make_scroll_view(m_ui, left, {.height = L::fill()}, {.content_padding = 4, .content_gap = 8});
    m_scroll = m_ui.handle(sv.root).as<ScrollView>();
    m_scroll.set_scrollbar_style({
        .thumb = t.control_border,
        .thumb_hover = t.accent,
        .thumb_drag = t.primary_hover,
        .radius = 3.f,
        .radius_hover = 4.f,
    });
    for (std::size_t i = 1; i <= initial_rows; ++i) add_item(i);

    auto* right = make_card(m_ui, page, {.mode = Mode::Column, .width = L::fill(), .padding = 18, .gap = 12});
    heading(right, m_cjk ? "自动换行与动态扩容" : "Wrapping & auto sizing");
    (void)m_ui.create_text(right, m_cjk ? "调整窗口宽度，观察文字如何根据可用空间自动换行。下方容器没有固定高度，内容改变时，布局会重新计算锚点的位置。"
        : "Resize the window to wrap this paragraph. The group below has no fixed height. Its content determines the position of the anchor card.",
        {.padding = 8}, {.color = t.text_muted, .scale = t.scale_body, .line_height = 1.5f});
    (void)make_separator(m_ui, right);
    auto* group = m_ui.create(right, {.mode = Mode::Column, .gap = 12});
    const char* brief = m_cjk ? "01  自动高度：一行文本" : "01  Auto height: one line";
    auto text = m_ui.handle(m_ui.create_text(group, brief, {}, {.scale = t.scale_body}));
    (void)make_button(m_ui, group, m_cjk ? "切换长短文本" : "Toggle text length", {.on_click = [this, text, brief] {
        const char* full = m_cjk ? "01  更新文本\n02  测量内容\n03  扩展容器\n04  移动锚点"
                                 : "01  Update text\n02  Measure content\n03  Grow container\n04  Move anchor";
        const auto* cur = text.get<Text>();
        text.set_text(cur && cur->content == brief ? full : brief);
    }});
    auto* anchor = m_ui.create_panel(right, {.padding = 14}, {t.control, t.control_border, 1, t.radius_md});
    (void)m_ui.create_text(anchor, m_cjk ? "跟随下移的锚点卡片" : "Anchor card follows the group", {}, {.color = t.gold});
    (void)make_badge(m_ui, right, m_cjk ? "当前容器：Hive<Node<UIWrapper>> + 局部增量" : "Hive<Node<UIWrapper>> + incremental layout", t.accent);
}

void Application::build_forms(Node* page) {
    const auto& t = m_ui.theme();
    auto* left = make_card(m_ui, page, {.mode = Mode::Column, .width = L::percent(52), .padding = 16, .gap = 10});
    auto* ta_hdr = m_ui.create(left, split);
    heading(ta_hdr, m_cjk ? "多行文本框 (TextArea · 选区与缩放)" : "TextArea (Selection & Resize)");
    auto ta_meta = m_ui.handle(m_ui.create_text(ta_hdr, "", {}, {.color = t.text_muted, .scale = t.scale_small, .wrap = false}));

    const std::string init_text = m_cjk
        ? "支持多行编辑、Left/Right/Up/Down、Ctrl+A 全选、Shift+方向选区与 Ctrl+C/X/V 剪贴板。\n"
          "右下角支持拖拽调整大小（可在下方开关禁用）。\n"
          "内容超出最大高度后会自动启用滚轮滚动与滚动条：\n"
          "第 4 行 — AUI0 TextSelection 高亮复用 64B Instanced Rect 管线\n"
          "第 5 行 — 支持自动换行与旋转文本选区\n"
          "第 6 行 — 零平台依赖，剪贴板由 UIHost 自动注入"
        : "Multiline editor: Left/Right/Up/Down, Ctrl+A, Shift+Arrows, Ctrl+C/X/V.\n"
          "Drag the bottom-right grip to resize (toggleable below).\n"
          "Overflowing max-height automatically enables scrolling:\n"
          "Line 4 - TextSelection reuses the 64B Instanced Rect pipeline\n"
          "Line 5 - Works with wrapping and rotated text\n"
          "Line 6 - Platform-agnostic clipboard wired by UIHost";

    auto update_meta = [ta_meta](std::string_view v) {
        const auto lines = 1u + static_cast<std::size_t>(std::ranges::count(v, '\n'));
        ta_meta.set_text(std::format("{} lines · {} bytes", lines, v.size()));
    };

    auto* ta = make_text_area(m_ui, left, {
        .value = init_text,
        .placeholder = m_cjk ? "输入多行内容..." : "Type multiline text...",
        .resize = ResizeMode::Both,
        .min_width = 240.f,
        .min_height = 100.f,
        .max_width = 500.f,
        .max_height = 220.f,
        .style = {.width = L::fill(), .height = L::px(150)},
        .on_change = [update_meta](std::string_view v) { update_meta(v); },
    });
    m_textarea = m_ui.handle(ta).as<TextArea>();
    update_meta(init_text);

    (void)make_checkbox(m_ui, left, m_cjk ? "允许右下角拖拽调整大小 (ResizeMode::Both)" : "Allow bottom-right resize grip", {
        .checked = true,
        .on_change = [this](bool on) { m_textarea.set_resize(on ? ResizeMode::Both : ResizeMode::None); },
    });

    (void)make_separator(m_ui, left);
    auto* dt = make_details(m_ui, left, m_cjk ? "折叠面板 (<details> / <summary>)" : "Collapsible Details (<details>)", {.open = true});
    auto* dt_body = details_content(m_ui, dt);
    (void)m_ui.create_text(dt_body, m_cjk ? "通过 ContentSlot 挂载子内容，点击标题栏可平滑折叠与展开。"
                                          : "Mounts children via ContentSlot; click summary header to toggle.",
                           {}, {.color = t.text_muted, .scale = t.scale_small, .line_height = 1.4f});

    auto* right = make_card(m_ui, page, {.mode = Mode::Column, .width = L::fill(), .padding = 16, .gap = 12});
    heading(right, m_cjk ? "下拉选择与单选 (Select / RadioGroup)" : "Select & RadioGroup");
    auto sel_readout = m_ui.handle(m_ui.create_text(right, m_cjk ? "当前图形后端：Vulkan 1.4" : "Backend: Vulkan 1.4",
                                                    {}, {.color = t.text_muted, .scale = t.scale_small, .wrap = false}));
    constexpr std::array<std::string_view, 10> api_opts{
        "Vulkan 1.4", "Metal 3", "Direct3D 12", "WebGPU", "OpenGL 4.6",
        "Vulkan (Wayland)", "Vulkan (X11)", "Vulkan (Android)", "Vulkan (Headless)", "Software Fallback"
    };
    auto* select_row = m_ui.create(right, row);
    auto* sel_node = make_select(m_ui, select_row, api_opts, {
        .selected = 0,
        .max_display_items = 5,
        .style = {.width = L::px(240)},
        .on_change = [this, sel_readout](std::size_t, std::string_view v) {
            sel_readout.set_text(std::format("{}{}", m_cjk ? "当前图形后端：" : "Backend: ", v));
        },
    });
    m_select = m_ui.handle(sel_node).as<Select>();
    (void)m_ui.create_text(select_row, m_cjk ? "打开后直接打字快速定位" : "Open and type to jump",
                           {.width = L::fill()}, {.color = t.text_muted, .scale = t.scale_small});

    constexpr std::array<std::string_view, 3> quality_opts{"Low", "Balanced", "Ultra"};
    (void)make_radio_group(m_ui, right, quality_opts, {.selected = 1, .horizontal = true});

    (void)make_separator(m_ui, right);
    heading(right, m_cjk ? "数值步进与浮层 (NumberInput / Dialog / Tooltip)" : "NumberInput, Dialog & Tooltip");
    auto* num_row = m_ui.create(right, row);
    (void)m_ui.create_text(num_row, m_cjk ? "目标帧率 (FPS)：" : "Target FPS:", {}, {.scale = t.scale_body, .wrap = false});
    (void)make_number_input(m_ui, num_row, {.value = 60, .min = 15, .max = 240, .step = 15});

    auto* modal_row = m_ui.create(right, row);
    auto* open_btn = make_button(m_ui, modal_row, m_cjk ? "打开模态弹窗 (<dialog>)" : "Open Modal Dialog", {
        .variant = ButtonVariant::Primary,
        .on_click = [this] { m_dialog.set_open(true); },
    });
    m_tip_btn = m_ui.handle(open_btn);
    (void)attach_tooltip(m_ui, open_btn, m_cjk ? "点击弹出模态遮罩，按 Esc 关闭" : "Opens modal dialog (Esc to close)");
}

void Application::trigger_transition(TKind kind, const char* label) {
    (void)m_host.ui_renderer().start_transition({
        .kind = kind,
        .duration = 0.45,
        .easing = Easing::cubic_bezier(0.22f, 1.f, 0.36f, 1.f),
        .origin_x = 0.25f,
        .origin_y = 0.28f,
    }, m_err);
    m_accent_idx = (m_accent_idx + 1) % accent_palette.size();
    const Color accent = accent_palette[m_accent_idx];
    if (auto* v = m_banner.get<Visual>()) {
        Visual next = *v;
        next.background = accent;
        next.border = Color::white().with_alpha(0.35f);
        m_banner.set_visual(next);
    }
    m_banner_text.set_text(std::format("{}  ·  {}", label, accent_names[m_accent_idx]));
    m_status_dirty = true;
}

void Application::replay_easings() {
    constexpr std::array<Easing, 4> curves{
        Easing::linear(),
        Easing::ease_out(),
        Easing::cubic_bezier(0.34f, 1.56f, 0.64f, 1.0f),
        Easing::ease_in_out(),
    };
    for (std::size_t i = 0; i < m_anim_pills.size(); ++i) {
        auto* n = m_anim_pills[i].raw();
        if (!n) continue;
        anim::stop(m_ui, n);
        anim::from_to(m_ui, n, AnimProp::OffsetX, 0.f, 280.f, i == 3 ? 1.1 : 0.85,
                      curves[i], 0.0, i == 3, i == 3);
    }
}

void Application::update_wave(double phase) {
    auto* n = m_wave.raw();
    auto* vc = m_wave.get<VectorCanvas>();
    if (!n || !vc) return;
    const auto& t = m_ui.theme();
    constexpr int samples = 36;
    std::vector<Point> wave_a;
    std::vector<Point> wave_b;
    wave_a.reserve(samples);
    wave_b.reserve(samples);
    for (int i = 0; i < samples; ++i) {
        const float x = float(i) / float(samples - 1);
        const float a = float(phase + x * std::numbers::pi * 3.0);
        const float ya = 0.52f - 0.30f * std::sin(a);
        const float yb = 0.56f - 0.24f * std::cos(a * 1.25f + 0.6f);
        wave_a.push_back({x, ya});
        wave_b.push_back({x, yb});
    }
    vc->commands.clear();
    vc->commands.push_back(CanvasCmd{
        .kind = CanvasCmdKind::Area,
        .points = wave_a,
        .color = t.accent.with_alpha(0.32f),
        .color_bottom = t.accent.with_alpha(0.02f),
        .baseline_y = 0.96f,
    });
    vc->commands.push_back(CanvasCmd{
        .kind = CanvasCmdKind::Polyline,
        .points = wave_a,
        .color = t.accent,
        .width = 2.2f,
    });
    vc->commands.push_back(CanvasCmd{
        .kind = CanvasCmdKind::Polyline,
        .points = wave_b,
        .color = t.gold,
        .width = 1.8f,
    });
    vc->commands.push_back(CanvasCmd{
        .kind = CanvasCmdKind::Circle,
        .points = {wave_a[samples - 1]},
        .color = Color::white(),
        .width = 4.0f,
        .stroke = t.accent,
        .stroke_width = 2.0f,
    });
    m_ui.invalidate_paint(n);
}

bool Application::build_effects(Node* page) {
    const auto& t = m_ui.theme();
    auto* left = make_card(m_ui, page, {.mode = Mode::Column, .width = L::percent(49), .padding = 14, .gap = 8});

    // 1. View Transitions
    heading(left, m_cjk ? "视图转场 (View Transitions)" : "View Transitions");
    auto* trans_row = m_ui.create(left, row);
    (void)make_button(m_ui, trans_row, "Fade", {.variant = ButtonVariant::Secondary,
        .on_click = [this] { trigger_transition(TKind::Fade, "Fade"); }});
    (void)make_button(m_ui, trans_row, "Ripple", {.variant = ButtonVariant::Primary,
        .on_click = [this] { trigger_transition(TKind::CircleRipple, "CircleRipple"); }});
    (void)make_button(m_ui, trans_row, "Slide L", {.variant = ButtonVariant::Ghost,
        .on_click = [this] { trigger_transition(TKind::SlideLeft, "SlideLeft"); }});
    (void)make_button(m_ui, trans_row, "Slide R", {.variant = ButtonVariant::Ghost,
        .on_click = [this] { trigger_transition(TKind::SlideRight, "SlideRight"); }});

    auto* banner = m_ui.create_panel(left, {.padding = 10, .align = Align::Center},
                                     {.background = accent_palette[0], .border = Color::white().with_alpha(0.35f),
                                      .border_width = 1, .radius = t.radius_md});
    m_banner = m_ui.handle(banner);
    m_banner_text = m_ui.handle(m_ui.create_text(banner, std::format("CircleRipple  ·  {}", accent_names[0]), {},
                                                 {.color = Color::white(), .scale = t.scale_body, .wrap = false}));

    (void)make_separator(m_ui, left);

    // 2. Animator Easing Curves Lab
    auto* anim_hdr = m_ui.create(left, split);
    heading(anim_hdr, m_cjk ? "补间缓动曲线 (Animator)" : "Animator Easing Lab");
    (void)make_button(m_ui, anim_hdr, m_cjk ? "重播" : "Replay", {
        .variant = ButtonVariant::Ghost, .on_click = [this] { replay_easings(); }});

    constexpr std::array<const char*, 4> ease_labels{"Linear", "EaseOut", "Overshoot", "PingPong"};
    const std::array<Color, 4> ease_colors{t.primary_hover, t.accent, t.gold, t.success};
    for (std::size_t i = 0; i < 4; ++i) {
        auto* line = m_ui.create(left, row);
        (void)m_ui.create_text(line, ease_labels[i], {.width = L::px(76)},
                               {.color = t.text_muted, .scale = t.scale_small, .wrap = false});
        auto* track = m_ui.create_panel(line, {.mode = Mode::Row, .width = L::fill(), .height = L::px(16), .padding = 2, .align = Align::Center},
                                        {.background = t.surface, .border = t.control_border, .border_width = 1, .radius = 8});
        auto* pill = m_ui.create_panel(track, {.width = L::px(36), .height = L::px(10)},
                                       {.background = ease_colors[i], .radius = 5});
        m_anim_pills[i] = m_ui.handle(pill);
    }

    (void)make_separator(m_ui, left);

    // 3. VectorCanvas & SVG Icons
    heading(left, m_cjk ? "矢量画布与 SVG 图标 (VectorCanvas / SVG)" : "VectorCanvas & SVG Icons");
    auto* icon_row = m_ui.create(left, row);
    const std::array<Color, 5> icon_colors{t.gold, t.accent, t.primary_hover, t.success, t.danger_hover};
    for (std::size_t i = 0; i < svg_icons.size(); ++i) {
        auto* chip = m_ui.create_panel(icon_row, {.width = L::px(30), .height = L::px(30), .padding = 5, .align = Align::Center},
                                       {.background = t.surface, .border = t.control_border, .border_width = 1, .radius = 7});
        auto* icon = m_ui.create(chip, {.width = L::px(20), .height = L::px(20)});
        m_ui.attach<VectorCanvas>(icon, svg::from_path(svg_icons[i], {
            .color = icon_colors[i], .stroke_width = 1.9f, .target_size = 20.f
        }));
    }
    auto* wave_box = m_ui.create_panel(left, {.width = L::fill(), .height = L::fill(), .padding = 8},
                                       {.background = t.surface, .border = t.control_border, .border_width = 1, .radius = 10});
    auto* wave = m_ui.create(wave_box, {.width = L::fill(), .height = L::fill()});
    m_ui.attach<VectorCanvas>(wave);
    m_wave = m_ui.handle(wave);
    update_wave(0.0);
    m_ui.attach<CanTick>(wave, CanTick{.interval_sec = 1.0 / 30.0, .on_tick = [this](Entity, double) {
        m_wave_phase += 0.08;
        update_wave(m_wave_phase);
        return true;
    }});

    // 4. Right column: Live .aui DSL + Lua Sandbox
    auto* right = make_card(m_ui, page, {.mode = Mode::Column, .width = L::fill(), .padding = 16, .gap = 10});
    if (!m_lua.attach(m_ui, nullptr, m_err)) return fail("Attach Lua");
    m_lua.set_reporter(m_err);
    if (!m_lua.register_system_libraries({}, m_err)) return fail("Register Lua UI libs");
    m_lua.register_library("", {
        {"sb_notify_host", [this](std::string_view msg) {
            m_log.debug("Lua sandbox event: {}", msg);
            m_status_dirty = true;
        }},
    }, m_err);

    m_ui.set_var("lua_title", m_cjk ? "DSL + Lua 实时沙箱 (:Script / ui.replace)" : "DSL + Lua Sandbox (:Script / ui.replace)");
    m_ui.set_var("lua_hint", m_cjk ? "下方卡片由 #embed sandbox.aui 的 :Script 动态生成，悬停与点击均在 Lua 中完成"
                                   : "Cards below are mounted by :Script via ui.replace(); hover & click run in Lua.");
    m_ui.set_var("btn_shuffle", m_cjk ? "轮换顺序" : "Rotate");
    m_ui.set_var("btn_add", m_cjk ? "+ 添加卡片" : "+ Add Card");
    m_ui.set_var("btn_reset", m_cjk ? "重置" : "Reset");
    m_ui.set_var("btn_view", m_cjk ? "标准 / 紧凑" : "Standard / Compact");
    m_ui.set_var("lua_status", m_cjk ? "悬停或点击卡片体验 Lua + 响应式变量 {{var}}" : "Hover or click a card to test Lua + {{var}}");

    const std::string_view src{reinterpret_cast<const char*>(sandbox_aui), sizeof(sandbox_aui)};
    if (!m_ui.replace_children(right, src, "dark", m_err) || !m_err.empty()) {
        return fail("Mount sandbox.aui");
    }
    return true;
}

void Application::build_imgui(Node* page) {
    const auto& t = m_ui.theme();
    auto column = [&] {
        auto* card = make_card(m_ui, page, {.mode = Mode::Column, .width = L::fill(), .height = L::fill(), .padding = 12});
        return make_scroll_view(m_ui, card, {.width = L::fill(), .height = L::fill()},
                                {.content_padding = 2, .content_gap = 8}).content;
    };
    auto* left = column();
    auto* right = column();
    auto field = [&](const char* name) {
        auto* line = m_ui.create(left, row);
        (void)m_ui.create_text(line, name, {.width = L::px(80)}, {.color = t.text_muted, .scale = t.scale_small});
        return line;
    };
    (void)make_separator(m_ui, left, {.label = m_cjk ? "数值拖拽与滑块 (AData)" : "Drag & Slider (AData)"});
    const auto refresh = [this](auto) { update_imgui_values(); };
    m_distance = make_drag<float>(m_ui, field("Distance"), {
        .value = 2.5f, .speed = .01, .format = "{:.2f} m", .on_change = refresh});
    m_count = make_drag<int>(m_ui, field("Count"), {.value = 32, .min = 0, .max = 100, .on_change = refresh});
    m_position = make_drag_n<float, 3>(m_ui, field("Position"), {
        .value = {1.f, 2.5f, -3.f}, .speed = .05, .format = "{:.2f}", .on_change = refresh});
    m_samples = make_slider<int>(m_ui, field("Samples"), {
        .min = 1, .max = 64, .value = 16, .step = 1, .on_change = refresh});
    m_scale = make_slider_n<float, 3>(m_ui, field("Scale"), {
        .min = .1f, .max = 3.f, .value = {1.f, 1.5f, 2.f}, .step = .05f, .on_change = refresh});
    m_numeric_text = m_ui.handle(m_ui.create_text(left, "", {}, {.color = t.accent, .scale = t.scale_small}));

    (void)make_separator(m_ui, left, {.label = m_cjk ? "可编辑下拉与颜色" : "Editable combo & color"});
    (void)make_combo_box(m_ui, field("Shader"), ComboBoxOptions{
        .placeholder = m_cjk ? "输入名称或筛选着色器" : "Enter a name or filter shaders",
        .options = {"PBR/Metal", "PBR/Glass", "PBR/Fabric", "Unlit/Color", "Unlit/Texture", "Sky/Clouds", "Sky/Sunset"},
        .max_display_items = 4, .style = {.width = L::fill()}});
    m_color = make_color_edit(m_ui, field("Hex"), {.alpha = true, .on_change = refresh});
    m_color_text = m_ui.handle(m_ui.create_text(left, "", {}, {.color = t.accent, .scale = t.scale_small}));
    update_imgui_values();

    (void)make_separator(m_ui, right, {.label = m_cjk ? "层级树与列表" : "Scene tree & list"});
    auto* browser = m_ui.create(right, {.mode = Mode::Row, .gap = 10});
    auto scene = make_tree_node(m_ui, browser, "Scene", {.open = true, .style = {.width = L::fill()}});
    auto rig = make_tree_node(m_ui, scene.content(), "Studio", {.open = true});
    (void)make_tree_node(m_ui, rig.content(), "Camera", {.leaf = true});
    (void)make_tree_node(m_ui, rig.content(), "Key Light", {.leaf = true});
    (void)make_tree_node(m_ui, scene.content(), "Helmet", {.leaf = true});
    auto* assets = m_ui.create(browser, {.mode = Mode::Column, .width = L::fill(), .gap = 6});
    auto selected = m_ui.handle(m_ui.create_text(assets, "Mesh: Helmet", {}, {.color = t.accent, .scale = t.scale_small}));
    constexpr std::array<std::string_view, 8> meshes{"Helmet", "Visor", "Strap", "Buckle", "Floor", "Stand", "Wall", "Backdrop"};
    (void)make_list_box(m_ui, assets, meshes, {.selected = 0, .height = 112,
        .on_change = [selected](std::size_t, std::string_view name) { selected.set_text(std::format("Mesh: {}", name)); }});

    (void)make_separator(m_ui, right, {.label = m_cjk ? "可排序表格（右键弹出菜单）" : "Sortable table (right-click for menu)"});
    auto table = make_table(m_ui, right, {{m_cjk ? "节点" : "Node"}, {m_cjk ? "类型" : "Type"},
        {m_cjk ? "耗时 ms" : "Time ms"}, {m_cjk ? "状态" : "Status"}});
    auto reset = [table] {
        using Cells = std::array<std::string_view, 4>;
        table.clear_rows();
        table.add_row(Cells{"Camera", "View", "0.12", "Active"});
        table.add_row(Cells{"Helmet", "Mesh", "2.45", "Ready"});
        table.add_row(Cells{"Key Light", "Light", "1.08", "Active"});
        table.add_row(Cells{"Visor", "Mesh", "0.36", "Ready"});
        table.add_row(Cells{"Backdrop", "Mesh", "0.00", "Hidden"});
    };
    reset();
    std::vector<MenuItemSpec> actions;
    actions.push_back({.label = m_cjk ? "清空行" : "Clear rows", .on_click = [table] { table.clear_rows(); }});
    actions.push_back({.label = m_cjk ? "重置行" : "Reset rows", .on_click = reset});
    attach_context_menu(m_ui, table.raw(), std::move(actions));
}

void Application::update_imgui_values() {
    auto array_text = [](Handle h) {
        auto* data = h.data();
        auto* values = data ? data->try_array() : nullptr;
        if (!values) return std::string("-");
        std::string text = "[";
        for (const auto& v : *values) {
            if (text.size() > 1) text += ", ";
            text += std::format("{:.2f}", v.try_to<float>().value_or(0.f));
        }
        return text + "]";
    };
    m_numeric_text.set_text(std::format("Distance {:.2f} m   |   Count {}   |   Samples {}\nPosition {}   Scale {}",
        m_distance.try_value<float>().value_or(0.f), m_count.try_value<int>().value_or(0),
        m_samples.try_value<int>().value_or(0), array_text(m_position), array_text(m_scale)));
    m_color_text.set_text(std::format("AData RGBA {}", array_text(m_color)));
}

void Application::update_status() {
    const auto& r = m_host.ui_renderer();
    m_status.set_text(std::format("{} | nodes {} | rects {} | glyphs {} | draws {}",
        r.text_backend_id(), m_ui.layout().node_count(), r.last_rect_count(),
        r.last_glyph_count(), r.last_draw_calls()));
    m_interaction.set_text(std::format("focused {} | hovered {} | redrawn {}",
        entity_id(m_ui.focused()), entity_id(m_ui.hovered()), r.redrawn() ? "yes" : "no"));
}

bool Application::fail(std::string_view step) {
    m_log.error("{}: {}", step, alib0::format_error_summary(m_err));
    return false;
}

void Application::handle_key(const ave0::KeyEvent& ev) {
    using Code = ave0::KeyCode;
    if (!ev.pressed && !ev.repeat) return;
    m_status_dirty = true;
    if (ev.key == Code::Escape) {
        m_host.request_close();
        return;
    }
    const auto focus = m_ui.handle(m_ui.focused());
    const auto* select = m_select.get<SelectState>();
    if (ev.repeat || focus.get<TextInputState>() || focus.get<TextAreaState>() || (select && select->open)) return;
    if (ev.key == Code::D) set_checked(m_ui, m_grid.raw(), !m_debug.show_borders, true);
    if (ev.key == Code::P) m_debug.show_padding = !m_debug.show_padding;
    if (ev.key == Code::R) {
        m_debug.show_damage = !m_debug.show_damage;
        m_log.info("Damage highlight = {}", m_debug.show_damage);
    }
    if (ev.key == Code::B) {
        auto& r = m_host.ui_renderer();
        const auto current = std::ranges::find(backends, r.text_backend());
        const auto next = (current - backends.begin() + 1) % backends.size();
        if (!r.switch_text_backend(backends[next], m_err)) m_failed = true;
        else m_backend.set_text(names[next]);
    }
}

bool Application::setup() {
    if (!m_cfg.headless) m_debug.show_borders = m_cfg.debug;
    m_host.on<ave0::KeyEvent>([this](const auto& ev) { handle_key(ev); });
    if (!m_host.init(m_ui, {
        .title = "AUI0 - ECS UI Gallery",
        .app_name = "aui0-window",
        .width = m_cfg.width,
        .height = m_cfg.height,
        .headless = m_cfg.headless,
        .validation = m_cfg.validation,
        .clear_color = clear_rgba,
        .renderer = {.font_path = m_cfg.font, .clear_color = clear_rgba},
        .binding = {.on_consumed = [this] { m_status_dirty = true; }},
    }, m_err)) {
        return fail("UIHost");
    }
    m_cjk = m_host.ui_renderer().has_cjk_font();
    return build_ui();
}

bool Application::render_offscreen() {
    std::error_code ec;
    std::filesystem::create_directories("build/aui0-window", ec);
    if (ec) {
        m_log.error("Output directory: {}", ec.message());
        return false;
    }
    auto& target = m_host.profile().offscreen_target();
    auto& upload = m_host.profile().upload_context();
    auto& ui_renderer = m_host.ui_renderer();
    auto render = [&](int index, const char* path) {
        if (!m_host.render_offscreen(m_debug, m_err)) return fail("Offscreen render");
        if (path) {
            update_status();
            if (!m_host.render_offscreen(m_debug, m_err)) return fail("Status render");
        }
        const auto stats = m_ui.layout().stats();
        m_log.info("Frame {}: nodes = {}, measured = {}, arranged = {}, committed = {}, clicks = {}, focused = {}, "
                   "hovered = {}, damage = {}, rects = {}, glyphs = {}, draws = {}, redrawn = {}",
            index, m_ui.layout().node_count(), stats.measured, stats.arranged, stats.committed, m_clicks,
            entity_id(m_ui.focused()), entity_id(m_ui.hovered()), m_ui.layout().damage().size(),
            ui_renderer.last_rect_count(), ui_renderer.last_glyph_count(), ui_renderer.last_draw_calls(),
            ui_renderer.redrawn());
        if (!path) return !ui_renderer.redrawn() && m_ui.layout().damage().empty();
        auto out = alib0::load_entry(path, m_err).open(alib0::OpenMode::Write, alib0::native::Sync{}, m_err);
        if (!out.is_open() || !target.color_image().save(upload, out, ave0::ImageFileFormat::Png, 90, m_err))
            return fail("Save PNG");
        m_log.info("Saved {} ({}x{})", path, m_cfg.width, m_cfg.height);
        return true;
    };

    if (!render(1, "build/aui0-window/tab0_basics.png")) return false;
    const auto r = m_primary.get<UIRect>()->rect;
    const Point pointer{r.x + r.width / 2, r.y + r.height / 2};
    m_ui.dispatch_pointer_move(pointer);
    m_ui.dispatch_pointer_down(pointer);
    m_ui.dispatch_pointer_up(pointer);
    set_checked(m_ui, m_grid.raw(), true, true);
    m_debug.show_padding = true;
    m_ui.set_focus(m_first.entity());
    if (m_ui.dispatch_char(U'!') != EventResult::Consume || m_clicks != 1) {
        m_log.error("Headless button or text input dispatch failed");
        return false;
    }
    if (!render(2, "build/aui0-window/tab0_debug.png")) return false;

    set_checked(m_ui, m_grid.raw(), false, true);
    m_debug.show_padding = false;
    set_active_tab(m_ui, m_tabs.raw(), 1);
    set_slider_value(m_ui, m_angle.raw(), 18, true);
    set_slider_value(m_ui, m_progress.raw(), 78, true);
    if (!render(3, "build/aui0-window/tab1_values.png")) return false;

    set_active_tab(m_ui, m_tabs.raw(), 2);
    if (!m_host.render_offscreen(m_debug, m_err)) return fail("Layout tab pre-render");
    m_scroll.set_y(120.f);
    if (!render(4, "build/aui0-window/tab2_layout.png")) return false;

    set_active_tab(m_ui, m_tabs.raw(), 3);
    m_ui.set_focus(m_textarea.entity());
    (void)m_ui.dispatch_key(Key::A, Modifiers::Control);
    if (!render(5, "build/aui0-window/tab3_forms.png")) return false;

    // 展开 Select 浮层并悬停 Tooltip 按钮（推进延迟计时），验证不挤动 RadioGroup 且不撑大按钮
    m_select.set_open(true);
    if (auto* tb = m_tip_btn.raw()) {
        const auto tr = tb->world.map({tb->box.width * 0.5f, tb->box.height * 0.5f});
        m_ui.dispatch_pointer_move(tr);
        m_ui.tick(1.0);
        m_ui.tick(1.6);
    }
    if (!render(6, "build/aui0-window/tab3_overlays.png")) return false;
    m_select.set_open(false);
    m_ui.clear_hover();

    set_active_tab(m_ui, m_tabs.raw(), 4);
    if (!m_lua.exec("sb_add(); sb_pick(3)", "headless-test", m_err)) return fail("Lua sandbox test");
    if (!m_ui["sb-card-5"].valid()) {
        m_log.error("Lua ui.replace() did not mount sb-card-5");
        return false;
    }
    if (!render(7, "build/aui0-window/tab4_effects.png")) return false;
    if (!m_lua.exec("sb_view()", "headless-view", m_err)) return fail("Lua template swap");
    if (!render(8, "build/aui0-window/tab4_compact.png")) return false;
    set_active_tab(m_ui, m_tabs.raw(), 5);
    if (!render(9, "build/aui0-window/tab5_imgui.png")) return false;
    return render(10, nullptr);
}

int Application::run() {
    if (m_cfg.headless) return !render_offscreen();
    const bool ok = m_host.run(m_debug, [this] {
        if (m_failed) return false;
        if (m_status_dirty || !m_host.ui_renderer().last_draw_calls()) {
            update_status();
            m_status_dirty = !m_host.ui_renderer().last_draw_calls();
        }
        return true;
    }, m_err);
    if (m_failed) return !fail("Switch glyph backend");
    return !ok;
}
} // namespace aui_window

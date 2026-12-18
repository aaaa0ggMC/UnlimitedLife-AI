#include "app.h"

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
    (void)m_ui.create_text(m_rotated, m_cjk ? "Rotated & Clipped GPU Text — 超出斜边自动精确裁剪！"
                                            : "Rotated & Clipped GPU Text — clipped at the tilted edge!",
                           {.y = -16}, {.scale = 2.f, .wrap = false});
    (void)m_ui.create_text(right, "[R] Cycle 12 / 0 / -15 degrees", {}, {.color = muted, .scale = 1.75f});
    const auto prompt = m_cjk ? "点击这段纯文本 Text" : "Click this plain Text";
    auto* link = m_ui.create_text(right, prompt, {.padding = 5},
                                  {.color = mint, .align = TextAlign::Center, .underline = true});
    (void)m_ui.create_text(right, m_cjk ? "已废弃的旧功能（删除线演示）" : "Deprecated (strikethrough)",
                           {}, {.color = muted, .align = TextAlign::Center, .strikethrough = true});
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
        m_ui_renderer.text_backend_id(), m_ui.layout().node_count(),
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
    if (!m_ui_renderer.init(m_profile, m_ui, {.font_path = m_cfg.font}, m_err)) return fail("UI renderer");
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
        if (!upload.submit_immediate([&](VkCommandBuffer cmd) {
            target.begin(cmd);
            m_ui_renderer.draw(cmd);
            target.end(cmd);
        }, m_err)) return fail("Offscreen render");
        const auto stats = m_ui.layout().stats();
        m_log.info("Frame {}: nodes = {}, measured = {}, arranged = {}, committed = {}, clicks = {}, focused = {}, "
                   "hovered = {}, damage = {}, rects = {}, glyphs = {}, draws = {}, redrawn = {}",
            index, m_ui.layout().node_count(), stats.measured, stats.arranged, stats.committed, m_clicks,
            entity_id(m_focused), entity_id(m_ui.hovered()), m_ui.layout().damage().size(),
            m_ui_renderer.last_rect_count(), m_ui_renderer.last_glyph_count(), m_ui_renderer.last_draw_calls(),
            m_ui_renderer.redrawn());
        if (!path) return !m_ui_renderer.redrawn() && m_ui.layout().damage().empty();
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
        const auto kind = m_ui_renderer.text_backend();
        const auto next = kind == Kind::FastEdtSdf ? Kind::BitmapAtlas : kind == Kind::BitmapAtlas ? Kind::FreeTypeSdf :
                          kind == Kind::FreeTypeSdf ? Kind::GpuVectorCurves : Kind::FastEdtSdf;
        if (!m_ui_renderer.switch_text_backend(next, m_err)) return fail("Switch glyph backend");
    }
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
            if (format != m_profile.swapchain().format() && !m_ui_renderer.rebuild_composite_pass(m_err))
                return fail("UI composite pass");
        }
        const auto size = m_profile.swapchain().extent();
        if (!handle_input(size)) return false;
        m_ui.tick(std::chrono::duration<double>(Clock::now().time_since_epoch()).count());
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

#include <aui0/render.h>
#include <aui0/ui/widgets.h>
#include <gtest/gtest.h>

namespace {
    namespace ui = aui0::ui;
    using namespace aui0::render;
    using L = aui0::layout::Length;

    struct ShaderCard {
        struct Props { float glow{}; bool operator==(const Props&) const = default; };
    };

    TEST(Aui0Render, NativeBackendReadsLatestProps) {
        ui::Context ctx;
        float observed{};
        ui::ComponentDesc<ShaderCard> desc;
        desc.install_backend = [&](ui::UIHandle h,alib0::Reporter){
            h.attach<CustomDraw>(CustomDraw{.draw=[&,h](const DrawContext& dc){
                EXPECT_EQ(dc.node,h.raw());
                if (auto* p = h.props<ShaderCard>()) observed = p->glow;
            }});
            return h.get<CustomDraw>() != nullptr;
        };
        ASSERT_TRUE(ctx.register_component<ShaderCard>("ShaderCard",std::move(desc)));
        auto h = ctx.create_component<ShaderCard>(ctx.handle(ctx.root()),{}, {.width=L::px(80),.height=L::px(40)});
        ASSERT_TRUE(h.set_prop("glow",.75));
        ASSERT_TRUE(ctx.update({160,80}));
        // Exercise the renderer's ECS collection boundary without a GPU command buffer.
        auto* custom = ctx.get<CustomDraw>(h.raw());
        ASSERT_TRUE(custom && custom->draw);
        custom->draw(DrawContext{.node=h.raw(),.viewport={160,80}});
        EXPECT_EQ(observed,.75f);
    }

    TEST(Aui0Render, SubWindowLocalInputAndFocusTransfer) {
        ave0::HeadlessWindow win(320, 160);
        ui::Context ctx;
        ctx.set_style(ctx.root(), {.mode = aui0::layout::Mode::Row});
        auto* a = ctx.create(ctx.root(), {.width = L::px(160), .height = L::px(160)});
        auto* b = ctx.create(ctx.root(), {.width = L::px(160), .height = L::px(160), .scale = {.5f, .5f}});
        ASSERT_TRUE(ctx.update({320, 160}));
        ave0::Input first, second, game;
        int releases = 0, chars = 0, moves = 0;
        WindowBinding binding;
        binding.bind(win, ctx);
        binding.bind_input(game);
        binding.on<ave0::MouseMoveEvent>([&](auto&) { ++moves; });
        VulkanSubWindow left, right;
        ASSERT_TRUE(left.attach(binding, ctx, ctx.handle(a)));
        ASSERT_TRUE(right.attach(binding, ctx, ctx.handle(b)));
        left.bind_input(first);
        right.bind_input(second);
        left.on<ave0::KeyEvent>([&](auto& e) { if (!e.pressed) ++releases; });
        right.on<ave0::CharEvent>([&](auto& e) { if (e.codepoint == 'a') ++chars; });
        right.on<ave0::MouseMoveEvent>([](auto& e) {
            EXPECT_EQ(e.x, 40);
            EXPECT_EQ(e.y, 60);
        });
        EXPECT_EQ(right.viewport_rect(), (aui0::layout::Rect{200, 40, 80, 80}));
        auto send = [&](auto e) { win.dispatch_event(e); EXPECT_TRUE(e.handled); };
        send(ave0::MouseMoveEvent{.x = 30, .y = 20});
        EXPECT_EQ(first.mouse_pos().x, 30);
        EXPECT_EQ(first.mouse_pos().y, 20);
        send(ave0::MouseButtonEvent{.pressed = true});
        send(ave0::MouseButtonEvent{});
        send(ave0::KeyEvent{.key = ave0::KeyCode::W, .pressed = true});
        EXPECT_TRUE(first.is_key_down(ave0::KeyCode::W));
        send(ave0::MouseMoveEvent{.x = 220, .y = 70});
        EXPECT_TRUE(left.focused());
        EXPECT_FALSE(left.hovered());
        EXPECT_TRUE(right.hovered());
        EXPECT_EQ(second.mouse_pos().x, 40);
        EXPECT_EQ(second.mouse_pos().y, 60);
        send(ave0::MouseScrollEvent{.dy = 2});
        EXPECT_EQ(second.scroll_delta().y, 2);
        send(ave0::MouseButtonEvent{.pressed = true});
        EXPECT_FALSE(left.focused());
        EXPECT_TRUE(right.focused());
        EXPECT_FALSE(first.is_key_down(ave0::KeyCode::W));
        EXPECT_EQ(releases, 1);
        send(ave0::KeyEvent{.key = ave0::KeyCode::W});
        send(ave0::CharEvent{.codepoint = 'a'});
        EXPECT_EQ(chars, 1);
        EXPECT_EQ(moves, 0);
        EXPECT_FALSE(game.is_key_down(ave0::KeyCode::W));
        EXPECT_TRUE(second.is_mouse_down(ave0::MouseButton::Left));
        binding.unbind();
        EXPECT_FALSE(second.is_mouse_down(ave0::MouseButton::Left));
    }

    TEST(Aui0Render, SubWindowModalAndDeletedHost) {
        ave0::HeadlessWindow win(800, 600);
        ui::Context ctx;
        auto* node = ctx.create(ctx.root(), {.width = L::px(300), .height = L::px(200)});
        auto* dialog = ui::make_dialog(ctx, ctx.root(), {.open = false});
        ASSERT_TRUE(ctx.update({800, 600}));
        ave0::Input input;
        WindowBinding binding;
        binding.bind(win, ctx);
        SubWindow view;
        ASSERT_TRUE(view.attach(binding, ctx, ctx.handle(node)));
        view.bind_input(&input);
        auto send = [&](auto e) { win.dispatch_event(e); };
        send(ave0::MouseMoveEvent{.x = 10, .y = 20});
        send(ave0::MouseButtonEvent{.pressed = true});
        send(ave0::MouseButtonEvent{});
        ASSERT_TRUE(view.focused());
        ASSERT_TRUE(ui::set_dialog_open(ctx, dialog, true));
        ASSERT_TRUE(ctx.update({800, 600}));
        ASSERT_TRUE(ctx.modal_active());
        send(ave0::MouseMoveEvent{.x = 50, .y = 40});
        send(ave0::KeyEvent{.key = ave0::KeyCode::W, .pressed = true});
        EXPECT_EQ(input.mouse_pos().x, 10);
        EXPECT_FALSE(input.is_key_down(ave0::KeyCode::W));
        EXPECT_FALSE(view.hovered());
        ASSERT_TRUE(ui::set_dialog_open(ctx, dialog, false));
        ASSERT_TRUE(ctx.update({800, 600}));
        send(ave0::KeyEvent{.key = ave0::KeyCode::W});
        send(ave0::MouseButtonEvent{.pressed = true});
        ASSERT_TRUE(view.focused());
        ASSERT_TRUE(ctx.remove(node));
        EXPECT_TRUE(view.viewport_rect().empty());
        EXPECT_FALSE(view.focused());
        ASSERT_NE(ctx.create(ctx.root(), {.width = L::px(300), .height = L::px(200)}), nullptr);
        ASSERT_TRUE(ctx.update({800, 600}));
        send(ave0::MouseMoveEvent{.x = 80, .y = 60});
        EXPECT_FALSE(view.hovered());
        EXPECT_FALSE(input.is_mouse_down(ave0::MouseButton::Left));
    }

    TEST(Aui0Render, ModalConsumesPressPairAndClearsGameRelease) {
        ave0::HeadlessWindow win(320, 240);
        ui::Context ctx;
        ave0::Input game;
        WindowBinding binding;
        int keys = 0, buttons = 0, moves = 0;
        binding.bind_input(game);
        binding.on<ave0::KeyEvent>([&](const auto&) { ++keys; });
        binding.on<ave0::MouseButtonEvent>([&](const auto&) { ++buttons; });
        binding.on<ave0::MouseMoveEvent>([&](const auto&) { ++moves; });
        binding.bind(win, ctx);
        ave0::KeyEvent down{.key = ave0::KeyCode::W, .pressed = true};
        win.dispatch_event(down);
        ASSERT_TRUE(game.is_key_down(ave0::KeyCode::W));
        auto* modal = ctx.create_overlay(ctx.root(), {.kind = ui::OverlayKind::Modal, .side = ui::OverlaySide::Viewport});
        ASSERT_TRUE(ctx.set_overlay_open(modal->data.get_entity(), true));
        ave0::KeyEvent up{.key = ave0::KeyCode::W};
        win.dispatch_event(up);
        EXPECT_FALSE(game.is_key_down(ave0::KeyCode::W));
        ave0::MouseMoveEvent move{.x = 22, .y = 45};
        win.dispatch_event(move);
        ave0::MouseButtonEvent press{.button = ave0::MouseButton::Right, .pressed = true};
        win.dispatch_event(press);
        ave0::KeyEvent blocked{.key = ave0::KeyCode::W, .pressed = true};
        win.dispatch_event(blocked);
        ASSERT_TRUE(ctx.set_overlay_open(modal->data.get_entity(), false));
        ave0::MouseButtonEvent release{.button = ave0::MouseButton::Right};
        win.dispatch_event(release);
        ave0::KeyEvent paired{.key = ave0::KeyCode::W};
        win.dispatch_event(paired);
        EXPECT_EQ(keys, 1);
        EXPECT_EQ(buttons, 0);
        EXPECT_EQ(moves, 0);
    }

    TEST(Aui0Render, WindowBindingEventsDragOnlyCaptureAndUnbindCleanup) {
        ave0::HeadlessWindow win(200, 100);
        ui::Context ctx;
        auto* drag_only = ctx.create(ctx.root(), {.width = L::px(80), .height = L::px(80)});
        ASSERT_NE(drag_only, nullptr);
        int drag_moves = 0;
        ctx.attach<ui::CanDrag>(drag_only, ui::CanDrag{[&](alib0::ecs::Entity, aui0::layout::Point, bool active, bool) {
            if (active) ++drag_moves;
        }});
        ASSERT_TRUE(ctx.update({200, 100}));

        WindowBinding binding;
        ave0::Input game_input;
        int close_events = 0, fb_resizes = 0, game_moves = 0;
        binding.bind_input(game_input);
        binding.on<ave0::WindowCloseEvent>([&](const auto&) { ++close_events; });
        binding.on<ave0::WindowFramebufferResizeEvent>([&](const auto&) { ++fb_resizes; });
        binding.on<ave0::MouseMoveEvent>([&](const auto&) { ++game_moves; });
        binding.bind(win, ctx);

        ave0::WindowCloseEvent close_ev {};
        win.dispatch_event(close_ev);
        EXPECT_EQ(close_events, 1);

        win.resize(300, 150);
        EXPECT_EQ(fb_resizes, 1);

        // Press on drag-only node (no CanHover) -> pointer moves must be consumed, not leaked to game.
        ave0::MouseMoveEvent mv1 {.x = 20.0, .y = 20.0};
        win.dispatch_event(mv1);
        ave0::MouseButtonEvent down {.button = ave0::MouseButton::Left, .pressed = true};
        win.dispatch_event(down);
        ASSERT_TRUE(ctx.captured().is_valid());
        const int moves_before = game_moves;
        ave0::MouseMoveEvent mv2 {.x = 40.0, .y = 40.0};
        win.dispatch_event(mv2);
        EXPECT_EQ(game_moves, moves_before);
        EXPECT_GE(drag_moves, 1);

        // Hold a game key, then unbind mid-drag -> both UI capture and downstream key must clear.
        ave0::KeyEvent key_down {.key = ave0::KeyCode::W, .pressed = true};
        win.dispatch_event(key_down);
        EXPECT_TRUE(game_input.is_key_down(ave0::KeyCode::W));

        binding.unbind();
        EXPECT_FALSE(ctx.captured().is_valid());
        EXPECT_FALSE(game_input.is_key_down(ave0::KeyCode::W));
    }

    TEST(Aui0Render, UIHostPreRegisteredListenerAndHeadlessFromWindow) {
        ave0::Context ave_ctx;
        ave0::HeadlessWindow win(1920, 1080);
        ui::Context ui_ctx;
        UIHost host;

        int pre_keys = 0, post_keys = 0;
        const auto pre_id = host.on<ave0::KeyEvent>([&](const auto&) { ++pre_keys; });
        ASSERT_NE(pre_id, 0u);

        alib0::Error err;
        ASSERT_TRUE(host.from_window(ave_ctx, win, ui_ctx, {}, err));
        EXPECT_TRUE(host.valid());
        EXPECT_TRUE(host.headless());
        EXPECT_TRUE(host.profile().headless());
        EXPECT_TRUE(host.profile().has_offscreen_target());
        EXPECT_EQ(host.profile().offscreen_target().extent().width, 1920u);
        EXPECT_EQ(host.profile().offscreen_target().extent().height, 1080u);

        const auto post_id = host.on<ave0::KeyEvent>([&](const auto&) { ++post_keys; });
        EXPECT_NE(post_id, pre_id);

        ave0::KeyEvent key {.key = ave0::KeyCode::A, .pressed = true};
        win.dispatch_event(key);
        EXPECT_EQ(pre_keys, 1);
        EXPECT_EQ(post_keys, 1);
        EXPECT_TRUE(host.off(pre_id));
        EXPECT_TRUE(host.off(post_id));

        ave0::MouseMoveEvent mv {.x = 960.0, .y = 540.0};
        win.dispatch_event(mv);
        EXPECT_FLOAT_EQ(host.binding().pointer_px().x, 960.f);
        EXPECT_FLOAT_EQ(host.binding().pointer_px().y, 540.f);

        EXPECT_TRUE(host.render_offscreen({}, err));
    }
} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

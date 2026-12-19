#include <aui0/render.h>
#include <gtest/gtest.h>

namespace {
    namespace ui = aui0::ui;
    using namespace aui0::render;
    using L = aui0::layout::Length;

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

#include <aui0/lua.h>
#include <gtest/gtest.h>

#include <utility>

namespace {
    namespace ui = aui0::ui;
    using aui0::lua::Bridge;

    TEST(Aui0Lua, ScriptTagVarsActionsAndAnimate) {
        ui::Context ctx;
        Bridge bridge;
        ASSERT_TRUE(bridge.attach(ctx));
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Col width=200 height=100 {
                :Text id=lbl '{{msg}}' height=24
                :Button 'Go' id=btn on-click=go width=100 height=40
                :Script """
                    ui.set_var("msg", "hello")
                    ui.on("go", function(action)
                        assert(action == "go")
                        ui.set_var("msg", "clicked")
                        ui.set_class("lbl", "active", true)
                        ui.animate("lbl", "opacity", 0.5, 0.2)
                    end)
                """
            }
        )aui"));
        auto* lbl = ctx.find("lbl");
        auto* btn = ctx.find("btn");
        ASSERT_NE(lbl, nullptr);
        ASSERT_NE(btn, nullptr);
        ASSERT_NE(ctx.get<ui::Text>(lbl), nullptr);
        EXPECT_EQ(ctx.get<ui::Text>(lbl)->content, "hello");
        ASSERT_TRUE(ctx.update({200, 100}));
        ASSERT_TRUE(ctx.dispatch_click(btn->world.map({5, 5})));
        EXPECT_EQ(ctx.get<ui::Text>(lbl)->content, "clicked");
        EXPECT_TRUE(ctx.has_class(lbl, "active"));
        EXPECT_TRUE(ui::anim::is_running(ctx, lbl));
        ctx.tick(1.0);
        // Animator caps each frame's elapsed time at 0.1 seconds.
        ctx.tick(1.15);
        ctx.tick(1.3);
        EXPECT_FALSE(ui::anim::is_running(ctx, lbl));
        EXPECT_FLOAT_EQ(lbl->style.opacity, 0.5f);
    }

    TEST(Aui0Lua, BridgeDetachAndLifetimeSafety) {
        ui::Context ctx;
        ASSERT_TRUE(ctx.load_text(":Button 'Go' id=btn on-click=go width=100 height=40"));
        ASSERT_TRUE(ctx.update({200, 100}));
        {
            Bridge bridge;
            ASSERT_TRUE(bridge.attach(ctx));
            ASSERT_TRUE(bridge.exec(R"lua(
                ui.on("go", function(action) ui.set_var("action", action) end)
                ui.watch("k", function(value) ui.set_var("observed", value) end)
            )lua"));
            Bridge moved(std::move(bridge));
            EXPECT_FALSE(bridge.valid());
            ASSERT_TRUE(moved.valid());
            ASSERT_TRUE(ctx.dispatch_click({10, 10}));
            ctx.set_var("k", "v1");
            EXPECT_EQ(ctx.var("action"), "go");
            EXPECT_EQ(ctx.var("observed"), "v1");
        }
        ctx.set_var("action", "detached");
        EXPECT_TRUE(ctx.dispatch_click({10, 10}));
        ctx.set_var("k", "v2");
        EXPECT_EQ(ctx.var("action"), "detached");
        EXPECT_EQ(ctx.var("observed"), "v1");
    }
} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

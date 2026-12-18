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
        ASSERT_TRUE(bridge.register_system_libraries());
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

    TEST(Aui0Lua, InlineActionAndRegisterOnNode) {
        ui::Context ctx;
        int total = 0, bare = 0, saves = 0;
        Bridge bridge;
        ASSERT_TRUE(bridge.attach(ctx));
        ASSERT_TRUE(bridge.register_system_libraries());
        ASSERT_TRUE(bridge.register_fn("inc", [&](int value) { total += value; }));
        ASSERT_TRUE(bridge.register_fn("bare_cb", [&] { ++bare; }));
        ASSERT_TRUE(bridge.register_on("c", "save", [&] { ++saves; }));
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Col width=200 height=150 {
                :Button 'A' id=a on-click='inc(3); ui.set_var("v", "done")' width=100 height=40
                :Button 'B' id=b on-click='bare_cb' width=100 height=40
                :Button 'C' id=c on-click='self.save(); self:set_class("saved", true)' width=100 height=40
            }
        )aui"));
        ASSERT_TRUE(ctx.update({200, 150}));
        auto* a = ctx.find("a");
        auto* b = ctx.find("b");
        auto* c = ctx.find("c");
        ASSERT_NE(a, nullptr);
        ASSERT_NE(b, nullptr);
        ASSERT_NE(c, nullptr);
        ASSERT_TRUE(ctx.dispatch_click(a->world.map({5, 5})));
        EXPECT_EQ(total, 3);
        EXPECT_EQ(ctx.var("v"), "done");
        ASSERT_TRUE(ctx.dispatch_click(b->world.map({5, 5})));
        EXPECT_EQ(bare, 1);
        ASSERT_TRUE(ctx.dispatch_click(c->world.map({5, 5})));
        EXPECT_EQ(saves, 1);
        EXPECT_TRUE(ctx.has_class(c, "saved"));
        ASSERT_TRUE(bridge.exec(R"lua(
            assert(ui.find("missing") == nil and ui.find("a").save == nil)
            assert(ui.find("c"):id() == "c")
            assert(ui.find("c"):exists() and ui.find("c"):has_class("saved"))
            assert(ui.find("c"):set_text("OK"))
        )lua"));
        ASSERT_FALSE(c->next_layer.empty());
        auto* label = ctx.get<ui::Text>(c->next_layer.front());
        ASSERT_NE(label, nullptr);
        EXPECT_EQ(label->content, "OK");

        alib0::Error err;
        (void)ctx.load_text(":Script 'invalid lua ('", nullptr, "dark", err);
        EXPECT_FALSE(err.empty());

        int sum = 0;
        ASSERT_TRUE(bridge.register_library("mathx", {
            {"add", [&](int x, int y) { return x + y; }},
            {"acc", [&](int x) { sum += x; }},
        }));
        ASSERT_TRUE(bridge.register_library("", {
            {"ping", [&] { sum += 10; }},
        }));
        ASSERT_TRUE(bridge.exec("assert(mathx.add(2, 5) == 7); mathx.acc(3); ping()"));
        EXPECT_EQ(sum, 13);
    }

    TEST(Aui0Lua, BridgeDetachAndLifetimeSafety) {
        ui::Context ctx;
        ASSERT_TRUE(ctx.load_text(":Button 'Go' id=btn on-click=go width=100 height=40"));
        ASSERT_TRUE(ctx.update({200, 100}));
        {
            Bridge bridge;
            ASSERT_TRUE(bridge.attach(ctx));
            ASSERT_TRUE(bridge.register_system_libraries());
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

    TEST(Aui0Lua, SystemLibrariesSelectiveRegistration) {
        ui::Context ctx;
        Bridge bridge;
        alib0::Error err;
        EXPECT_FALSE(bridge.register_system_libraries({}, err));
        EXPECT_FALSE(err.empty());

        std::string seen_id;
        ASSERT_TRUE(bridge.attach(ctx));
        ASSERT_TRUE(bridge.register_on("btn", "probe", [&](std::string id) { seen_id = std::move(id); }));
        ASSERT_TRUE(ctx.load_text(":Button 'Go' id=btn on-click='assert(ui == nil); self.probe(self:id())' width=80 height=30"));
        ASSERT_TRUE(ctx.update({100, 50}));
        ASSERT_TRUE(bridge.exec("assert(ui == nil)"));
        ASSERT_TRUE(ctx.dispatch_click({10, 10}));
        EXPECT_EQ(seen_id, "btn");

        ASSERT_TRUE(bridge.register_system_libraries({ .dom = false, .animation = false }));
        ASSERT_TRUE(bridge.exec(R"lua(
            assert(ui ~= nil)
            assert(ui.var ~= nil and ui.set_var ~= nil and ui.watch ~= nil)
            assert(ui.on ~= nil and ui.theme ~= nil and ui.set_theme ~= nil)
            assert(ui.find == nil and ui.exists == nil and ui.set_text == nil)
            assert(ui.set_class == nil and ui.has_class == nil and ui.set_visible == nil)
            assert(ui.animate == nil)
            ui.set_var("k", "ok")
            assert(ui.var("k") == "ok")
        )lua"));

        ASSERT_TRUE(bridge.register_system_libraries());
        ASSERT_TRUE(bridge.exec(R"lua(
            local n = ui.find("btn")
            assert(n ~= nil and n:id() == "btn" and n:exists() and n.set_text ~= nil and n.animate ~= nil)
        )lua"));

        ASSERT_TRUE(bridge.register_system_libraries({
            .dom = false, .vars = false, .events = false, .theme = false, .animation = false,
        }));
        ASSERT_TRUE(bridge.exec("assert(ui == nil)"));
        ASSERT_TRUE(ctx.dispatch_click({10, 10}));
        EXPECT_EQ(seen_id, "btn");
    }

    TEST(Aui0Lua, DynamicMountReplaceClearAndHoverEvents) {
        ui::Context ctx;
        Bridge bridge;
        int entered = -1, left = -1;
        ASSERT_TRUE(bridge.attach(ctx));
        ASSERT_TRUE(bridge.register_system_libraries({.dom = true, .vars = false, .events = false, .theme = false, .animation = false}));
        ASSERT_TRUE(bridge.register_library("", {
            {"on_in",  [&](int i) { entered = i; }},
            {"on_out", [&](int i) { left = i; }},
        }));
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Col width=200 height=100 {
                :Row id=list gap=4px
                :Script """
                    local buf = {}
                    for i = 0, 2 do
                        buf[#buf + 1] = string.format(":Box id=it%d width=20px height=20px on-enter='on_in(%d)' on-leave='on_out(%d)'", i, i, i)
                    end
                    assert(ui.replace("list", table.concat(buf, "\n")))
                """
            }
        )aui"));
        ASSERT_TRUE(ctx.update({200, 100}));
        ASSERT_NE(ctx.find("it0"), nullptr);
        ASSERT_NE(ctx.find("it2"), nullptr);
        const auto r1 = ctx["it1"].rect();
        ctx.dispatch_pointer_move({r1.x + r1.width * 0.5f, r1.y + r1.height * 0.5f});
        EXPECT_EQ(entered, 1);
        ctx.dispatch_pointer_move({190.f, 90.f});
        EXPECT_EQ(left, 1);

        ASSERT_TRUE(bridge.exec(R"lua(
            assert(ui.mount("list", ":Box id=it3 width=20px height=20px"))
            assert(ui.exists("it3"))
            assert(ui.replace("list", ":Box id=only width=20px height=20px"))
            assert(not ui.exists("it0") and not ui.exists("it3") and ui.exists("only"))
            assert(ui.remove("only"))
            assert(not ui.exists("only"))
            assert(ui.mount("list", ":Box id=tmp width=20px height=20px"))
            assert(ui.clear("list"))
            assert(not ui.exists("tmp"))
        )lua"));

        // Atomic replace rollback: failed replace keeps old child intact and leaves no partial new child.
        ASSERT_TRUE(bridge.exec(R"lua(
            assert(ui.mount("list", ":Box id=keep width=20px height=20px"))
            assert(not ui.replace("list", ":Box id=partial width=20px height=20px\n:NoSuchTag"))
            assert(ui.exists("keep") and not ui.exists("partial"))
        )lua"));

        // C++ / Lua parity for ScrollView::clear and Button::set_text.
        ASSERT_TRUE(ctx.load_text(":Button 'Go' id=btn\n:Scroll id=sv width=100 height=100 { :Text 'A' id=item }"));
        ASSERT_TRUE(ctx.set_text(ctx.find("btn"), "cpp-label"));
        EXPECT_EQ(ctx.get<ui::Text>(ctx.text_node(ctx.find("btn")))->content, "cpp-label");
        ASSERT_TRUE(bridge.exec(R"lua(assert(ui.set_text("btn", "lua-label")))lua"));
        EXPECT_EQ(ctx.get<ui::Text>(ctx.text_node(ctx.find("btn")))->content, "lua-label");

        auto sv = ctx["sv"].as<ui::ScrollView>();
        auto content = sv.content(), bar = sv.scrollbar();
        sv.clear();
        EXPECT_TRUE(sv);
        EXPECT_TRUE(content);
        EXPECT_TRUE(bar);
        EXPECT_FALSE(ctx["item"]);
        ASSERT_TRUE(ctx.load_text(":Text 'B' id=item2", sv));
        EXPECT_TRUE(ctx["item2"]);
        ASSERT_TRUE(bridge.exec(R"lua(assert(ui.clear("sv")))lua"));
        EXPECT_TRUE(sv);
        EXPECT_TRUE(content);
        EXPECT_TRUE(bar);
        EXPECT_FALSE(ctx["item2"]);
    }
} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

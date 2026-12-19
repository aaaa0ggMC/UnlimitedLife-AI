#include <aui0/lua.h>
#include <gtest/gtest.h>

#include <utility>

namespace {
    namespace ui = aui0::ui;
    using aui0::lua::Bridge;

    struct LuaCard {
        struct Props {
            float glow{};
            ui::Color color{};
            std::uint8_t radius{};
            bool operator==(const Props&) const = default;
        };
    };

    TEST(Aui0Lua, ReactiveDataDrivesDirectives) {
        ui::Context ctx;
        alib0::lua::State vm(alib0::lua::Lib::Safe);
        Bridge bridge;
        ASSERT_TRUE(bridge.attach(ctx,&vm));
        ASSERT_TRUE(bridge.register_system_libraries());
        ASSERT_TRUE(ctx.load_text(R"(
            :Template name='Search' { :Col {
                :Text 'ready' part=status a-if='data.ready'
                :TextInput part=filter a-model='data.filter' a-show='data.ready'
                :Col part=list { :Text '{{item.name}}' a-for='item in data.items' a-key='item.id' }
            } }
            :Use template=Search id=search
        )"));
        ASSERT_TRUE(bridge.exec(R"lua(
            local host=ui.find('search')
            local editor=host:part('filter')
            assert(not editor:is_visible())
            assert(host:set_data({ready=true,filter='cpu',items={{id=1,name='a'},{id=2,name='b'}}}))
            assert(host:part('status') and editor:is_visible())
            local list=host:part('list')
            local first=list:children()[1]
            assert(host:set_data('items',{{id=2,name='B'},{id=1,name='A'}}))
            assert(list:children()[2]==first)
            assert(host:set_data('ready',false))
            assert(not host:part('status') and not editor:is_visible())
            assert(host:set_data('filter','gpu'))
        )lua"));
        auto h=ctx["search"];
        EXPECT_EQ(ui::input_text(ctx,h.part("filter").raw()),"gpu");
        ASSERT_TRUE(ui::set_input_text(ctx,h.part("filter").raw(),"canvas",true));
        ASSERT_TRUE(bridge.exec("assert(ui.find('search'):get_data('filter')=='canvas')"));
    }

    TEST(Aui0Lua, TemplateMountSwapAndBinding) {
        ui::Context ctx;
        alib0::lua::State vm(alib0::lua::Lib::Safe);
        Bridge bridge;
        ASSERT_TRUE(bridge.attach(ctx,&vm));
        ASSERT_TRUE(bridge.register_system_libraries());
        ctx.set_var("mode","A");
        ASSERT_TRUE(ctx.load_text(R"(
            :Template name='A' props='title:string' { :Col {
                :Text '{{title}}' part='label'
                :Slot
            } }
            :Template name='B' props='title:string' { :Slot name='other' part='target' }
            :Box id='parent'
            :Use id='dynamic' template='{{mode}}' title='initial'
        )"));
        ASSERT_TRUE(bridge.exec(R"lua(
            local parent=ui.find('parent')
            local h=parent:mount_template('A',{title='local'})
            assert(h:slot():valid())
            local before=h:part('label')
            assert(h:swap_template('B',{props={title='other'},migrate_data=true})=='Applied')
            assert(not before:valid() and h:slot('other'):valid())
            assert(ui.mount_template(parent,'A',{title='global'}):valid())
            local bound=ui.find('dynamic')
            local old=bound:part('label')
            ui.set_var('mode','B')
            assert(not old:valid() and bound:part('target'):valid())
        )lua"));
    }

    TEST(Aui0Lua, ReflectedComponents) {
        ui::Context ctx;
        ASSERT_TRUE(ctx.register_component<LuaCard>("LuaCard",{}));
        alib0::lua::State vm(alib0::lua::Lib::Safe);
        Bridge bridge;
        ASSERT_TRUE(bridge.attach(ctx,&vm));
        ASSERT_TRUE(bridge.register_system_libraries());
        ASSERT_TRUE(ctx.load_text(":Box id=host"));
        ASSERT_TRUE(bridge.exec(R"lua(
            local host=ui.find('host')
            local n=ui.create_component(host,'LuaCard',{glow=0.5,color='#5eead4'})
            assert(n:get_prop('color')=='#5EEAD4FF')
            assert(n:set_prop('glow',0.75))
            local snapshot=n:props()
            assert(not pcall(function() snapshot.glow=1 end))
            assert(n:set_props({glow=0.25,radius=10}))
            assert(snapshot.glow==0.75 and n:props().glow==0.25)
            assert(not n:set_props({glow=1,radius=256}))
            assert(not n:set_prop('radius',2.5))
            assert(n:get_prop('glow')==0.25 and n:get_prop('radius')==10)
            assert(not ui.create_component(host,'LuaCard',{unknown=true}))
        )lua"));
    }

    TEST(Aui0Lua, EntityNodeRefHooksAndDetach) {
        ui::Context ctx;
        alib0::lua::State vm(alib0::lua::Lib::Safe);
        Bridge bridge;
        ASSERT_TRUE(bridge.attach(ctx,&vm));
        ASSERT_TRUE(bridge.register_system_libraries());
        int calls = 0;
        ASSERT_TRUE(bridge.register_on("host","save",[&]{ ++calls; }));
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Col id=host width=120 height=100 {
                :Box part=cell class=item width=80 height=60
            }
        )aui"));
        ASSERT_TRUE(ctx.update({150,150}));
        ASSERT_TRUE(bridge.exec(R"lua(
            host = ui.find('host')
            assert(type(host)=='userdata' and ui.query('#host')==host)
            host.save()
            saved = host.save
            child = host:children()[1]
            assert(child:valid() and child:id()=='' and child:parent()==host)
            assert(child==host:part('cell') and child:part_name()=='cell')
            assert(child==ui.query_all('.item')[1] and child:closest('#host')==host)
            changes = 0
            token = child:on('change',function(self,ev)
                assert(self==child and ev.target==self and ev.kind=='change')
                changes=changes+1
                last=ev
            end)
            assert(child:set_data({items={{score=3},{score=7}}}))
            local copy=child:data()
            copy.items[2].score=8
            assert(child:get_data('items[1].score')==7)
            assert(child:set_data('items[1].score',9))
            assert(last.old==7 and last.value==9 and last.path=='items[1].score')
            local loop={}; loop.self=loop
            assert(not child:set_data(loop) and not child:set_data({[3]=1}))
            assert(child:off(token) and not child:off(token))
            assert(child:erase_data('items[1]') and changes==2)
            assert(child:focus())
            child:on('key',function(self,ev) key=ev.key; return true end)
            child:on('click',function(self,ev) clicked=ev; return true end)
        )lua"));
        EXPECT_EQ(ctx.dispatch_key(ui::Key::Escape),ui::EventResult::Consume);
        EXPECT_TRUE(ctx.dispatch_click({6,6}));
        ASSERT_TRUE(bridge.exec(R"lua(
            assert(key=='Escape' and clicked.target==child and clicked.pos.x==6)
            assert(host:remove() and not child:valid() and child:id()==nil)
            assert(not saved())
        )lua"));
        ASSERT_TRUE(ctx.load_text(":Box id=host"));
        ASSERT_TRUE(bridge.exec(R"lua(
            fresh=ui.find('host')
            assert(host~=fresh and not host:valid() and not host:set_visible(false))
            fresh.save()
        )lua"));
        EXPECT_EQ(calls,2);
        bridge.detach();
        ASSERT_TRUE(vm.exec<void>("assert(not fresh:valid() and fresh:id()==nil and not fresh:remove())"));
    }

    TEST(Aui0Lua, EscapedLiteralAndControlledStyles) {
        ui::Context ctx;
        Bridge bridge;
        ASSERT_TRUE(bridge.attach(ctx));
        ASSERT_TRUE(bridge.register_system_libraries());
        ASSERT_TRUE(ctx.load_text(":Col id=pool { :Box id=bar radius=4px }"));
        ASSERT_TRUE(bridge.exec(R"lua(
            local name = "O'Reilly\\docs\n\"quoted\""
            assert(ui.mount('pool', ':Text ' .. ui.escape(name) .. ' id=label'))
            assert(ui.set_width_percent('bar', 25))
            assert(ui.find('bar'):set_width_percent(62.5))
            assert(not ui.set_width_percent('bar', 101))
            assert(not ui.set_width_percent('missing', 50))
            assert(ui.set_bg('bar', '#123456'))
            assert(not ui.find('bar'):set_bg('invalid'))
        )lua"));
        auto* label = ctx.get<ui::Text>("label");
        ASSERT_NE(label, nullptr);
        EXPECT_EQ(label->content, "O'Reilly\\docs\n\"quoted\"");
        EXPECT_EQ(ctx.find("bar")->style.width, aui0::layout::Length::percent(62.5f));
        auto* visual = ctx.get<ui::Visual>("bar");
        ASSERT_NE(visual, nullptr);
        EXPECT_EQ(visual->background.r, 0x12);
        EXPECT_EQ(visual->radius, 4);
    }

    TEST(Aui0Lua, SetOpenAndPortalCleanupOnReplace) {
        ui::Context ctx;
        Bridge bridge;
        ASSERT_TRUE(bridge.attach(ctx));
        ASSERT_TRUE(bridge.register_system_libraries());
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Col id=pool {
                :Details 'More' id=details
                :Select id=sel options='one,two'
                :Dialog 'Title' id=dlg
                :Overlay id=layer open=false side=viewport { :Box id=inner tooltip='hint' }
            }
        )aui"));
        ASSERT_TRUE(ctx.update({600,400}));
        auto* surface = ctx.content_node(ctx.find("layer"));
        ASSERT_NE(surface,nullptr);
        EXPECT_TRUE(surface->style.hidden);
        ASSERT_TRUE(bridge.exec(R"lua(
            assert(not ui.set_open('missing',true) and not ui.set_open('pool',true))
            assert(ui.set_open('details',true))
            assert(ui.find('layer'):set_open(true))
            assert(ui.set_open('sel',true))
        )lua"));
        EXPECT_TRUE(ctx.get<ui::DetailsState>("details")->open);
        EXPECT_TRUE(ctx.get<ui::SelectState>("sel")->open);
        EXPECT_FALSE(surface->style.hidden);
        ASSERT_TRUE(bridge.exec("assert(ui.find('sel'):set_open(false) and ui.set_open('dlg',true))"));
        EXPECT_TRUE(ctx.modal_active());
        ASSERT_TRUE(bridge.exec(R"lua(
            assert(ui.find('dlg'):set_open(false))
            assert(ui.replace('pool',':Box id=new'))
            assert(not ui.set_open('layer',true))
        )lua"));
        EXPECT_FALSE(ctx.modal_active());
        EXPECT_EQ(ctx.scene_root()->next_layer.size(),1u);
    }

    TEST(Aui0Lua, ScriptReadyOrderAndDocumentGlobals) {
        ui::Context ctx;
        Bridge bridge;
        ASSERT_TRUE(bridge.attach(ctx));
        ASSERT_TRUE(bridge.register_system_libraries());
        ctx.register_mount("blank","");
        ctx.register_mount("leaf", R"aui(
            :Text 'nested' id=leaf
            :Script 'append("C")'
        )aui");
        ctx.register_mount("panel", R"aui(
            :Script 'append("B")'
            :Mount leaf
            :Box id=last
            :Script 'append("D")'
        )aui");
        alib0::Error err;
        ASSERT_TRUE(ctx.load_text(R"aui(
            :ScriptNow """
                order = ""
                function append(s) order = order .. s end
                assert(ui.find("end") == nil)
            """
            :Script """
                assert(ui.find("end") and ui.find("leaf"))
                local prefix = "A"
                function later() append(prefix) end
                later()
            """
            :Col id=host {
                :Box id=start
                :Mount panel
                :Mount blank
                :Box id=end
            }
            :Script code='assert(prefix == nil) append("E")'
        )aui",nullptr,"dark",err));
        EXPECT_TRUE(err.empty());
        ASSERT_TRUE(bridge.exec("assert(order == 'ABCDE')"));
        auto* host = ctx.find("host");
        ASSERT_NE(host,nullptr);
        ASSERT_EQ(host->next_layer.size(),4u);
        EXPECT_EQ(host->next_layer[0],ctx.find("start"));
        EXPECT_EQ(host->next_layer[1],ctx.find("leaf"));
        EXPECT_EQ(host->next_layer[2],ctx.find("last"));
        EXPECT_EQ(host->next_layer[3],ctx.find("end"));
        ASSERT_TRUE(ctx.replace_children(host,R"aui(
            :Script 'assert(not ui.find("leaf") and ui.find("new")) later()'
            :Box id=new
        )aui"));
        ASSERT_TRUE(bridge.exec("assert(order == 'ABCDEA')"));
    }

    TEST(Aui0Lua, FailedLoadOnlyRunsImmediateScripts) {
        ui::Context ctx;
        Bridge bridge;
        ASSERT_TRUE(bridge.attach(ctx));
        ASSERT_TRUE(bridge.exec("n = 0"));
        ASSERT_TRUE(ctx.load_text(":Box id=old"));
        EXPECT_FALSE(ctx.replace_children(ctx.root(),R"aui(
            :Script 'n = n + 100'
            :ScriptNow 'n = n + 1'
            :Box id=temp {
        )aui"));
        ASSERT_TRUE(bridge.exec("assert(n == 1)"));
        EXPECT_NE(ctx.find("old"),nullptr);
        EXPECT_EQ(ctx.find("temp"),nullptr);
        ctx.register_mount("bad",":Script 'n = n + 10'\n:Unknown");
        EXPECT_FALSE(ctx.load_text(":Script 'n = n + 100'\n:Mount bad"));
        EXPECT_EQ(ctx.root()->next_layer.size(),1u);
        ASSERT_TRUE(bridge.exec("assert(n == 1)"));
    }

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

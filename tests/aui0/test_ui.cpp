#include <aui0/layout.h>
namespace aui0::ui { using layout::UINode; }
#include <aui0/ui.h>
#include <aui0/dsl.h>
#include <alib0/perf.h>
#include <alib0/io.h>
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <print>
#include <vector>

namespace {
    using namespace aui0::layout;
    using namespace aui0::ui;
    using alib0::ecs::Entity;
    using L = Length;

    struct MyShaderCard {
        struct Props {
            float glow{.5f};
            Color color{Color::white()};
            float radius{12}, extent{96};
            bool operator==(const Props&) const = default;
        };
    };

    TEST(Aui0UI, ReactiveShortCircuitAndBranchReplacement) {
        Context ctx;
        auto doc=ctx.handle(ctx.root());
        ctx.set_var("mode","auto");
        ASSERT_TRUE(doc.set_data("enabled",false));
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Text '{{mode == "auto" && self.data.enabled ? (data.n - 1) / 2 : "off"}}' id=result
            :Text '{{data.enabled || data.n >= 10 ? "yes" : "no"}}' id=other
        )aui"));
        auto result=ctx["result"].get<Text>();
        ASSERT_NE(result,nullptr);
        EXPECT_EQ(result->content,"off");
        auto start=aui0::ui::internal::dsl_refresh_count(ctx);
        ASSERT_TRUE(doc.set_data("n",11));
        EXPECT_EQ(aui0::ui::internal::dsl_refresh_count(ctx)-start,1u);
        EXPECT_EQ(ctx["other"].get<Text>()->content,"yes");
        ASSERT_TRUE(doc.set_data("enabled",true));
        EXPECT_EQ(result->content,"5");
        ctx.set_var("mode","manual");
        EXPECT_EQ(result->content,"off");
        start=aui0::ui::internal::dsl_refresh_count(ctx);
        ASSERT_TRUE(doc.set_data("n",13));
        EXPECT_EQ(aui0::ui::internal::dsl_refresh_count(ctx),start);
        EXPECT_FALSE(ctx.load_text(":Box a-if='run()'"));
        EXPECT_FALSE(ctx.load_text(":TextInput a-model='data.filter + 1'"));
        EXPECT_FALSE(ctx.load_text(":Text a-model='data.filter'"));
    }

    TEST(Aui0UI, ReactiveLifetimeAndDeclarationOrder) {
        Context ctx;
        auto doc=ctx.handle(ctx.root());
        ASSERT_TRUE(ctx.load_text(R"(
            :Box id=before
            :Col id=conditional a-if='data.enabled && !data.blocked' {
                :Text 'CPU: {{data.power * 2 + 1}}%' id=caption
            }
            :TextInput id=editor a-show='data.enabled'
            :Box id=after
        )"));
        auto editor=ctx["editor"];
        ASSERT_TRUE(editor);
        ASSERT_TRUE(editor.set_data("cursor",7));
        EXPECT_FALSE(ctx.is_visible(editor.raw()));
        ASSERT_TRUE(doc.set_data("power",21));
        ASSERT_TRUE(doc.set_data("enabled",true));
        auto old=ctx["conditional"];
        ASSERT_TRUE(old);
        ASSERT_TRUE(ctx["caption"].get<Text>());
        EXPECT_EQ(ctx["caption"].get<Text>()->content,"CPU: 43%");
        EXPECT_TRUE(ctx.is_visible(editor.raw()));
        ASSERT_TRUE(set_input_text(ctx,editor.raw(),"draft"));
        ASSERT_TRUE(doc.erase_data("enabled"));
        EXPECT_FALSE(old);
        EXPECT_FALSE(ctx["caption"]);
        EXPECT_EQ(editor,ctx["editor"]);
        EXPECT_FALSE(ctx.is_visible(editor.raw()));
        ASSERT_TRUE(doc.set_data("enabled",true));
        EXPECT_NE(old.entity(),ctx["conditional"].entity());
        ASSERT_EQ(doc.children().size(),4u);
        EXPECT_EQ(doc.children()[1],ctx["conditional"]);
        EXPECT_EQ(editor.get_data("cursor"),alib0::Data(7));
        EXPECT_EQ(input_text(ctx,editor.raw()),"draft");
        editor.set_visible(false);
        ASSERT_TRUE(doc.set_data("enabled",false));
        ASSERT_TRUE(doc.set_data("enabled",true));
        EXPECT_FALSE(ctx.is_visible(editor.raw()));
    }

    alib0::Data rows(std::initializer_list<int> keys) {
        alib0::Data result;
        result.set_array().resize(keys.size());
        int i=0;
        for (int key:keys) {
            result[i]["id"]=key;
            result[i++]["power"]=key*.125;
        }
        return result;
    }

    TEST(Aui0UI, ReactiveKeyedNativeRows) {
        Context ctx;
        ASSERT_TRUE(ctx.register_component<MyShaderCard>("MyShaderCard",{}));
        auto doc=ctx.handle(ctx.root());
        ASSERT_TRUE(doc.set_data("items",rows({1,2,3})));
        EXPECT_FALSE(ctx.load_text(":Box a-for='item in data.items'"));
        int mounts=0,unmounts=0;
        ctx.bind_action("mounted",[&](UINode*){++mounts;});
        ctx.bind_action("removed",[&](UINode*){++unmounts;});
        ASSERT_TRUE(ctx.load_text(R"(
            :Col a-for='item, idx in data.items' a-key='item.id' on-mount=mounted on-unmount=removed {
                :Text '{{idx}}: {{item.id}}'
                :MyShaderCard a-bind-glow='item.power'
                :MyShaderCard glow='{{item.power}}'
            }
        )"));
        auto old=doc.children();
        ASSERT_EQ(old.size(),3u);
        EXPECT_EQ(mounts,3);
        ASSERT_TRUE(doc.set_data("items",rows({3,2,1})));
        auto now=doc.children();
        ASSERT_EQ(now.size(),3u);
        for (int i=0;i<3;++i) EXPECT_EQ(now[i].entity(),old[2-i].entity());
        EXPECT_EQ(mounts,3);
        EXPECT_EQ(unmounts,0);
        EXPECT_FALSE(doc.set_data("items",rows({3,3,1})));
        EXPECT_EQ(doc.children(),now);
        EXPECT_EQ(doc.get_data("items[1].id"),alib0::Data(2));
        ASSERT_TRUE(doc.set_data("items[0].power",.75));
        auto children=old[2].children();
        ASSERT_EQ(children.size(),3u);
        EXPECT_EQ(children[0].get<Text>()->content,"0: 3");
        for (int i:{1,2}) {
            ASSERT_TRUE(children[i].props<MyShaderCard>());
            EXPECT_FLOAT_EQ(children[i].props<MyShaderCard>()->glow,.75f);
        }
        ASSERT_TRUE(doc.set_data("items",rows({2,4,1})));
        EXPECT_FALSE(old[2]);
        EXPECT_EQ(doc.children()[0],old[1]);
        EXPECT_EQ(mounts,4);
        EXPECT_EQ(unmounts,1);
    }

    TEST(Aui0UI, ReactiveControlCommitsAreSilentInReverse) {
        Context ctx;
        auto doc=ctx.handle(ctx.root());
        ASSERT_TRUE(ctx.load_text(R"(
            :TextInput id=filter a-model='data.filter'
            :Checkbox id=check a-model='data.check'
            :Slider id=level a-model='data.level'
            :Drag id=drag a-model='data.level'
        )"));
        int controls=0,writes=0;
        for (auto h:doc.children()) h.on(EventKind::Change,[&](UIHandle,const Event&){
            ++controls; return EventResult::Pass;
        });
        doc.on(EventKind::Change,[&](UIHandle,const Event&){++writes; return EventResult::Pass;});
        ASSERT_TRUE(doc.set_data("filter","old"));
        ASSERT_TRUE(doc.set_data("check",true));
        ASSERT_TRUE(doc.set_data("level",.25));
        EXPECT_EQ(input_text(ctx,ctx.find("filter")),"old");
        EXPECT_TRUE(is_checked(ctx,ctx.find("check")));
        EXPECT_EQ(ctx["level"].get<SliderState>()->value,.25f);
        EXPECT_EQ(drag_value_double(ctx,ctx.find("drag")),.25);
        EXPECT_EQ(controls,0);
        ASSERT_TRUE(set_input_text(ctx,ctx.find("filter"),"new",true));
        ASSERT_TRUE(set_checked(ctx,ctx.find("check"),false,true));
        ASSERT_TRUE(set_slider_value(ctx,ctx.find("level"),.5f,true));
        EXPECT_EQ(drag_value_double(ctx,ctx.find("drag")),.5);
        ASSERT_TRUE(set_drag_value(ctx,ctx.find("drag"),.75,true));
        EXPECT_EQ(ctx["level"].get<SliderState>()->value,.75f);
        EXPECT_EQ(doc.get_data("filter"),alib0::Data("new"));
        EXPECT_EQ(doc.get_data("check"),alib0::Data(false));
        EXPECT_EQ(doc.get_data("level"),alib0::Data(.75));
        EXPECT_EQ(writes,7);
        EXPECT_EQ(controls,4);
    }

    TEST(Aui0UI, ReactiveRowModelFollowsKeyAndClearsSubscriptions) {
        Context ctx;
        auto doc=ctx.handle(ctx.root());
        ASSERT_TRUE(ctx.load_text(R"(
            :Drag a-for='item in data.items' a-key='item.id' a-model='item.power'
        )"));
        ASSERT_TRUE(doc.set_data("items",rows({1,2})));
        ASSERT_EQ(doc.children().size(),2u);
        auto first=doc.children().front();
        ASSERT_TRUE(doc.set_data("items",rows({2,1})));
        ASSERT_TRUE(set_drag_value(ctx,first.raw(),.75,true));
        EXPECT_EQ(doc.get_data("items[1].power"),alib0::Data(.75));
        EXPECT_EQ(doc.get_data("items[0].power"),alib0::Data(.25));
        EXPECT_FALSE(doc.set_data("items[1].id",""));
        EXPECT_FALSE(doc.set_data("items[1].id",true));
        EXPECT_FALSE(doc.set_data("items[1].id",2));
        ASSERT_TRUE(doc.set_data("items[1].id","2"));
        EXPECT_FALSE(first);
        ASSERT_TRUE(doc.erase_data("items"));
        EXPECT_TRUE(doc.children().empty());
        ASSERT_TRUE(ctx.replace_children(ctx.root(),""));
        ASSERT_TRUE(doc.set_data("items",rows({2,1})));
        EXPECT_TRUE(doc.children().empty());
    }

    TEST(Aui0UI, ReactiveSingleFieldLatency) {
        Context ctx;
        auto doc=ctx.handle(ctx.root());
        alib0::Data list;
        list.set_array().resize(1000);
        for (int i=0;i<1000;++i) { list[i]["id"]=i; list[i]["power"]=0; }
        ASSERT_TRUE(doc.set_data("items",std::move(list)));
        ASSERT_TRUE(ctx.load_text(":Text '{{item.power}}' a-for='item in data.items' a-key='item.id'"));
        auto before=doc.children();
        ASSERT_EQ(before.size(),1000u);
        int value=0;
        const auto refreshes=aui0::ui::internal::dsl_refresh_count(ctx);
        auto stats=alib0::bench("1000 rows: one field",100,3,[&]{
            EXPECT_TRUE(doc.set_data("items[421].power",++value));
        },3).calculate();
        std::println("[AUI] 1000 rows: {:.3f} us/update",stats.global_aver*1000);
        EXPECT_EQ(before,doc.children());
        EXPECT_EQ(aui0::ui::internal::dsl_refresh_count(ctx)-refreshes,std::size_t(value));
        EXPECT_EQ(before[421].get<Text>()->content,std::to_string(value));
        EXPECT_EQ(before[420].get<Text>()->content,"0");
    }

    TEST(Aui0UI, TemplateScopesAndCycles) {
        Context ctx;
        ctx.set_var("title","global");
        ASSERT_TRUE(ctx.load_text(R"(
            :Template name='Outer' props='title:string' {
                :Col {
                    :Text '{{title}}' part='heading'
                    :Use template='Inner' part='child'
                    :Slot name='tools' { :Text 'fallback' part='fallback' }
                    :Slot
                }
            }
            :Template name='Inner' { :Text '{{title}}' part='inside' }
        )"));
        EXPECT_EQ(aui0::ui::internal::dsl_live_record_count(ctx),0u);
        EXPECT_TRUE(ctx.root()->next_layer.empty());
        alib0::Data props;
        props.set_object()["title"]="local";
        auto h=ctx.handle(ctx.root()).mount_template("Outer",props);
        ASSERT_TRUE(h);
        ASSERT_TRUE(h.part("heading").get<Text>());
        EXPECT_EQ(h.part("heading").get<Text>()->content,"local");
        EXPECT_FALSE(h.part("inside"));
        auto nested=h.part("child").part("inside");
        ASSERT_TRUE(nested.get<Text>());
        EXPECT_EQ(nested.get<Text>()->content,"global");
        EXPECT_EQ(h.part("fallback").parent().entity(),h.slot("tools").entity());
        ASSERT_TRUE(h.slot());
        EXPECT_FALSE(ctx.load_text(":Template name='Bad' { :Box id='global' }"));
        EXPECT_FALSE(ctx.load_text(R"(
            :Template name='A' { :Use template='B' }
            :Template name='B' { :Use template='A' }
        )"));
        ctx.set_var("dynamic","Loop");
        EXPECT_FALSE(ctx.load_text(R"(
            :Template name='Loop' { :Use template='{{dynamic}}' }
            :Use template='Loop'
        )"));
        EXPECT_TRUE(h.valid());
    }

    TEST(Aui0UI, TemplateSwapRollbackAndReuse) {
        Context ctx;
        ASSERT_TRUE(ctx.register_component<MyShaderCard>("CardFace",{}));
        ctx.set_var("mode","Wide");
        ASSERT_TRUE(ctx.load_text(R"(
            :Template name='Wide' { :Row {
                :Text 'wide' part='heading'
                :Slot name='tools' { :Text 'unused' part='fallback' }
                :Slot
            } }
            :Template name='Small' { :Col {
                :Slot
                :Text 'small' part='heading'
                :Slot name='tools'
            } }
            :Template name='MissingSlot' { :Slot }
            :Template name='Broken' { :Col {
                :Slot
                :Slot name='tools'
                :CardFace glow='invalid'
            } }
            :Use id='preview' template='{{mode}}' {
                :Button 'click' slot='tools' id='tool'
                :Text 'default' id='body'
            }
        )"));
        auto h=ctx.handle("preview"), first=h.part("heading"), tool=ctx.handle("tool"), body=ctx.handle("body");
        ASSERT_TRUE(first);
        ASSERT_TRUE(tool);
        ASSERT_TRUE(body);
        EXPECT_FALSE(h.part("fallback"));
        ASSERT_TRUE(first.set_data("",alib0::Data(42)));
        auto count=[&]{return aui0::ui::internal::dsl_live_record_count(ctx);};
        auto capacity=[&]{return aui0::ui::internal::dsl_record_capacity(ctx);};
        const auto baseline=count();
        for (auto target : {"unknown","MissingSlot","Broken"}) {
            EXPECT_EQ(h.swap_template(target),MutationResult::Failed);
            EXPECT_EQ(count(),baseline);
            EXPECT_EQ(first.entity(),h.part("heading").entity());
            EXPECT_EQ(first.try_value<int>(),42);
            EXPECT_EQ(tool.parent().entity(),h.slot("tools").entity());
        }
        ASSERT_EQ(h.swap_template("Small",alib0::Data{},{.migrate_data=true}),MutationResult::Applied);
        EXPECT_FALSE(first.valid());
        EXPECT_EQ(h.part("heading").try_value<int>(),42);
        EXPECT_EQ(h.swap_template("Small"),MutationResult::Unchanged);
        ctx.set_var("mode","Small");
        ctx.set_var("mode","Wide");
        ASSERT_TRUE(h.part("heading").get<Text>());
        EXPECT_EQ(h.part("heading").get<Text>()->content,"wide");
        const auto high=capacity();
        for (int i=0;i<50;++i) {
            ASSERT_EQ(h.swap_template(i%2 ? "Wide" : "Small"),MutationResult::Applied);
            EXPECT_EQ(count(),baseline);
            EXPECT_EQ(capacity(),high);
            ASSERT_EQ(h.slot("tools").children().size(),1u);
            ASSERT_EQ(h.slot().children().size(),1u);
            EXPECT_EQ(h.slot("tools").children().front().entity(),tool.entity());
            EXPECT_EQ(h.slot().children().front().entity(),body.entity());
        }
    }

    TEST(Aui0UI, TemplateLatency) {
        Context ctx;
        ASSERT_TRUE(ctx.load_text(":Template name='A' { :Text 'a' }\n:Template name='B' { :Text 'b' }"));
        auto root=ctx.handle(ctx.root());
        auto h=root.mount_template("A");
        ASSERT_TRUE(h);
        bool alternate=false;
        auto measure=[](const char* label,auto fn) {
            auto stats=alib0::bench(label,50,3,std::move(fn),3).calculate();
            std::println("[AUI] {}: {:.3f} us/op",label,stats.global_aver*1000);
            EXPECT_GT(stats.global_aver,0);
        };
        measure("mount_template",[&]{ EXPECT_TRUE(root.mount_template("A")); });
        measure("swap_template",[&]{
            alternate=!alternate;
            EXPECT_EQ(h.swap_template(alternate ? "B" : "A"),MutationResult::Applied);
        });
    }

    TEST(Aui0UI, NativeComponentTransactionsAndBinding) {
        using Card = MyShaderCard;
        using P = Card::Props;
        Context ctx;
        ComponentDesc<Card> desc{
            .validate = [](const P& p,alib0::Reporter){ return p.glow>=0 && p.glow<=1 && p.radius>=0 && p.extent>0; },
            .measure = [](const P& p,float w) noexcept { return Size{std::min(w,p.extent*2),p.extent}; },
            .draw = [](const P& p,PaintOutput& out){
                out.visual.background = p.color;
                out.visual.radius = p.radius;
                out.canvas.commands.push_back({.kind=CanvasCmdKind::Circle,.points={{.5f,.5f}},.width=1+p.glow*4});
                if (p.radius==999) throw 1;
            },
            .on_props_changed = [](const P& a,const P& b) noexcept {
                return a.extent==b.extent ? Dirty::Paint : Dirty::Measure;
            }};
        EXPECT_FALSE(ctx.register_component<Card>("Box",{}));
        ASSERT_TRUE(ctx.register_component<Card>("MyShaderCard",std::move(desc)));
        EXPECT_FALSE(ctx.register_component<Card>("Other",{}));
        auto h = ctx.create_component<Card>(ctx.handle(ctx.root()),{.glow=.8f});
        ASSERT_NE(h.props<Card>(),nullptr);
        EXPECT_FLOAT_EQ(h.props<Card>()->glow,.8f);
        ASSERT_TRUE(ctx.update({400,400}));
        ASSERT_TRUE(h.edit_props<Card>([&](P& p){
            EXPECT_FALSE(h.set_prop("extent",123));
            p.glow=.25f;
        }));
        ASSERT_TRUE(ctx.update({400,400}));
        EXPECT_EQ(ctx.layout().stats().measured,0u);
        ASSERT_TRUE(h.set_prop("extent",120));
        ASSERT_TRUE(ctx.update({400,400}));
        EXPECT_GT(ctx.layout().stats().measured,0u);
        auto before = *h.props<Card>();
        alib0::Data patch;
        patch["extent"] = 50;
        patch["glow"] = 2;
        EXPECT_FALSE(h.set_props(patch));
        EXPECT_FALSE(h.set_prop("radius",999));
        EXPECT_EQ(*h.props<Card>(),before);
        EXPECT_EQ(h.get<Visual>()->radius,12);
        EXPECT_EQ(h.get<VectorCanvas>()->commands.front().width,2);
        ctx.set_var("intensity","0.3");
        ASSERT_TRUE(ctx.load_text(R"(
            :MyShaderCard id=card glow=0.8 color='#5eead4' radius=12 on-click='pulse'
            :MyShaderCard id=live glow='{{intensity}}' style-border-color='#ffffff'
        )"));
        ASSERT_NE(ctx["card"].props<Card>(),nullptr);
        EXPECT_FLOAT_EQ(ctx["card"].props<Card>()->glow,.8f);
        EXPECT_EQ(ctx["card"].get_prop("color")->try_to<std::string>(),"#5EEAD4FF");
        auto live = ctx["live"];
        ASSERT_NE(live.props<Card>(),nullptr);
        EXPECT_FLOAT_EQ(live.props<Card>()->glow,.3f);
        ctx.set_var("intensity","0.9");
        EXPECT_FLOAT_EQ(live.props<Card>()->glow,.9f);
        EXPECT_EQ(live.get<Visual>()->border,Color::white());
        EXPECT_FALSE(ctx.load_text(":MyShaderCard typo=1"));
    }

    struct ValueComponent {
        enum class Mode { Idle, Active };
        struct Props {
            Mode mode{};
            std::string label;
            bool selected{};
            alib0::Data payload{};
            bool operator==(const Props&) const = default;
        };
    };

    TEST(Aui0UI, NativeValueCodecAndRegistration) {
        Context ctx;
        ctx.register_tag("Taken",[](Context&,const Context::TagCreateInfo&){ return Context::TagCreateResult{}; });
        EXPECT_FALSE(ctx.register_component<ValueComponent>("Taken",{}));
        ASSERT_TRUE(ctx.register_component<ValueComponent>("Value",{}));
        ctx.register_tag("Value",[](Context&,const Context::TagCreateInfo&){ return Context::TagCreateResult{}; });
        ASSERT_TRUE(ctx.load_text(":Value id=v mode=Active selected=true label='ok'"));
        auto h = ctx["v"];
        ASSERT_NE(h.props<ValueComponent>(),nullptr);
        EXPECT_EQ(h.props<ValueComponent>()->mode,ValueComponent::Mode::Active);
        EXPECT_TRUE(h.props<ValueComponent>()->selected);
        EXPECT_EQ(h.props<ValueComponent>()->label,"ok");
        EXPECT_FALSE(h.set_prop("mode","unknown"));
        EXPECT_FALSE(h.set_prop("selected",1));
        alib0::Data nested;
        nested["value"] = 42;
        EXPECT_TRUE(h.set_prop("payload",nested));
        EXPECT_EQ(h.get_prop("payload"),nested);
    }

    TEST(Aui0UI, NativeComponentBenchmark) {
        Context ctx;
        ASSERT_TRUE(ctx.register_component<MyShaderCard>("Card",{}));
        auto h = ctx.create_component<MyShaderCard>(ctx.handle(ctx.root()));
        ASSERT_TRUE(h);
        volatile float sink{};
        int i{};
        alib0::Data patch;
        auto run = [](std::string_view name,auto fn){
            std::println("{}",alib0::bench(name,100,5,std::move(fn),5));
        };
        run("typed props",[&]{ sink = h.props<MyShaderCard>()->glow; });
        run("set_prop",[&]{ h.set_prop("radius",++i); });
        run("set_props",[&]{ patch["radius"]=++i; patch["extent"]=i; h.set_props(patch); });
        EXPECT_EQ(sink,.5f);
    }

    TEST(Aui0UI, EntityLogicalTreeAndDataBarrier) {
        Context ctx;
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Scroll id=host width=200 height=100 {
                :Col id=row class=item {
                    :Text 'name' part=label class=item
                }
            }
        )aui"));
        auto host = ctx["host"], row = ctx["row"];
        ASSERT_TRUE(host && row);
        auto label = host.part("label");
        ASSERT_TRUE(label);
        EXPECT_EQ(host.children(),std::vector<UIHandle>{row});
        EXPECT_EQ(row.parent(),host);
        EXPECT_EQ(label.closest("#row"),row);
        EXPECT_EQ(label.closest(".item"),label);
        EXPECT_EQ(host.query_all(".item"),(std::vector<UIHandle>{row,label}));
        EXPECT_EQ(host.query("[part=label]"),label);
        EXPECT_EQ(host.query("Text"),label);
        EXPECT_FALSE(row.query("#row"));
        EXPECT_FALSE(row.query("#host"));
        auto extra = row.create().set_part("extra");
        EXPECT_EQ(row.part("extra"),extra);
        EXPECT_TRUE(extra.reparent(host));
        EXPECT_EQ(extra.parent(),host);
        EXPECT_FALSE(row.part("extra"));

        std::vector<ChangeEvent> changes;
        auto id = label.on(EventKind::Change,[&](UIHandle self,const Event& ev) {
            EXPECT_EQ(self,label);
            changes.push_back(std::get<ChangeEvent>(ev.payload));
            return EventResult::Consume;
        });
        ASSERT_TRUE(label.set_data("rows[0].value",42));
        ASSERT_TRUE(label.set_data("rows[0].value",42));
        EXPECT_FALSE(label.set_data("rows[-1]",0));
        EXPECT_FALSE(label.set_data("rows[0].value.bad",0));
        ASSERT_EQ(changes.size(),1u);
        EXPECT_FALSE(changes.front().old);
        EXPECT_EQ(changes.front().path,"rows[0].value");
        auto snapshot = label.get_data();
        ASSERT_TRUE(snapshot);
        EXPECT_TRUE(label.edit_data([](alib0::Data& d){ d["rows"][0]["value"] = 9; }));
        EXPECT_EQ((*snapshot)["rows"][0]["value"].try_to<int>(),42);
        EXPECT_TRUE(label.erase_data("rows[0].value"));
        EXPECT_FALSE(label.get_data("rows[0].value"));
        ASSERT_EQ(changes.size(),3u);
        ASSERT_TRUE(changes.back().old);
        EXPECT_EQ(changes.back().old->try_to<int>(),9);
        EXPECT_FALSE(changes.back().value);
        EXPECT_TRUE(label.off(id));
        EXPECT_TRUE(label.erase_data(""));
        EXPECT_FALSE(label.get_data());
        EXPECT_EQ(changes.size(),3u);
    }

    TEST(Aui0UI, FifteenEventRoutesAndLifetime) {
        Context ctx;
        std::array<int,15> seen {};
        auto record = [&](UIHandle self,const Event& ev) {
            EXPECT_TRUE(self);
            ++seen[std::size_t(ev.kind)];
            return EventResult::Consume;
        };
        ctx.bind_event("observe",record);
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Box id=box width=100 height=80 on-mount=observe on-unmount=observe
        )aui"));
        auto h = ctx["box"];
        ASSERT_TRUE(h);
        for (auto k : {EventKind::Enter,EventKind::Leave,EventKind::Focus,EventKind::Blur,EventKind::Scroll,
                       EventKind::Char,EventKind::Key,EventKind::Click,EventKind::ContextMenu,EventKind::Change})
            ASSERT_NE(h.on(k,record),0u);
        ASSERT_TRUE(ctx.update({200,120}));
        ctx.dispatch_pointer_move({8,8});
        ctx.clear_hover();
        ASSERT_TRUE(h.focus());
        EXPECT_EQ(ctx.dispatch_key(Key::Tab),EventResult::Consume);
        EXPECT_TRUE(h.focused());
        EXPECT_EQ(ctx.dispatch_char(U'z'),EventResult::Consume);
        EXPECT_TRUE(h.blur());
        EXPECT_EQ(ctx.dispatch_scroll({8,8},1,2),EventResult::Consume);
        EXPECT_TRUE(ctx.dispatch_context_menu({8,8}).consumed);
        EXPECT_EQ(ctx.dispatch_pointer_down({8,8}),EventResult::Consume);
        EXPECT_EQ(ctx.dispatch_pointer_up({8,8}),EventResult::Consume);
        EXPECT_EQ(seen[std::size_t(EventKind::Click)],1);
        auto drag = h.on(EventKind::Drag,record);
        ctx.dispatch_pointer_down({8,8});
        ctx.dispatch_pointer_move({150,110});
        ctx.clear_capture();
        EXPECT_EQ(seen[std::size_t(EventKind::Drag)],3);
        EXPECT_TRUE(h.off(drag));
        EXPECT_TRUE(h.set_data("active",true));
        auto tick = h.on(EventKind::Tick,record);
        EXPECT_TRUE(ctx.tick(1.).wants_frame);
        h.set_visible(false);
        (void)ctx.tick(2.);
        EXPECT_EQ(seen[std::size_t(EventKind::Tick)],1);
        EXPECT_TRUE(h.off(tick));
        EXPECT_TRUE(h.remove());
        auto input = ctx.handle(make_text_input(ctx,ctx.root(),{}));
        ASSERT_TRUE(input);
        input.on(EventKind::Submit,record);
        ASSERT_TRUE(input.focus());
        ctx.dispatch_key(Key::Enter);
        for (std::size_t i=0; i<seen.size(); ++i) EXPECT_GT(seen[i],0) << event_descriptors[i].name;
    }

    TEST(Aui0UI, AnonymousHookBubblingAndSnapshotOff) {
        Context ctx;
        auto parent = ctx.handle(ctx.root()).create({.width=L::px(80),.height=L::px(80)});
        auto child = parent.create({.width=L::px(60),.height=L::px(60)});
        ASSERT_TRUE(ctx.update({100,100}));
        int count = 0;
        HookId later {};
        child.on(EventKind::Click,[&](UIHandle self,const Event&) {
            if (later) { EXPECT_TRUE(self.off(std::exchange(later,0))); }
            self.on(EventKind::Click,[&](UIHandle node,const Event&) {
                ++count;
                EXPECT_TRUE(node.remove());
                return EventResult::Consume;
            });
            return EventResult::Pass;
        });
        later = child.on(EventKind::Click,[](UIHandle,const Event&) {
            ADD_FAILURE() << "removed subscription";
            return EventResult::Pass;
        });
        parent.on(EventKind::Click,[&](UIHandle,const Event& ev) {
            EXPECT_EQ(ev.target,child.entity());
            ++count;
            return EventResult::Consume;
        });
        EXPECT_TRUE(ctx.dispatch_click({4,4}));
        EXPECT_EQ(count,1);
        EXPECT_TRUE(ctx.dispatch_click({4,4}));
        EXPECT_EQ(count,2);
        EXPECT_FALSE(child);
    }

    TEST(Aui0UI, EntityLookupAndDispatchBenchmark) {
        Context ctx;
        ASSERT_TRUE(ctx.load_text(":Box id=target width=80 height=80"));
        ASSERT_TRUE(ctx.update({100,100}));
        auto h = ctx["target"];
        auto measure = [&](const char* name, auto fn) {
            auto stats = alib0::bench(name,100,5,std::move(fn),5).calculate();
            RecordProperty(name,std::to_string(stats.global_aver*1000));
        };
        std::size_t hits = 0;
        measure("entity_us",[&]{ hits += h.raw() != nullptr; });
        measure("find_us",[&]{ hits += ctx.find("target") != nullptr; });
        measure("no_hooks_us",[&]{ hits += ctx.dispatch_click({5,5}); });
        h.on(EventKind::Click,[](UIHandle,const Event&){ return EventResult::Pass; });
        measure("one_hook_us",[&]{ hits += ctx.dispatch_click({5,5}); });
        EXPECT_GT(hits,0u);
    }

    TEST(Aui0UI, DslLocalZOrderTooltipAndOverlay) {
        Context ctx;
        ctx.set_var("tip", "first");
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Style '.card:hover' z-order=10
            :Col id=pool width=300 height=300 {
                :Box width=160 height=60 {
                    :Box id=a class=card width=80 height=60
                    :Box id=b x=40 width=80 height=60 z-order='2px'
                }
                :Box id=hint width=80 height=40 tooltip='{{tip}}' clip=true z-order='2147483648'
                :Select id=sel options='one,two' z-order=8
                :Overlay id=high width=80 height=60 z-order=20 padding=4
                :Overlay id=low width=80 height=60 z-order=-1
            }
        )aui"));
        ASSERT_TRUE(ctx.update({600,400}));
        auto* host = ctx.find("high");
        ASSERT_NE(host,nullptr);
        EXPECT_TRUE(host->style.hidden);
        auto* surface = ctx.content_node(host);
        ASSERT_NE(surface,nullptr);
        EXPECT_EQ(surface->parent,ctx.scene_root());
        EXPECT_EQ(ctx.hit_test({300,200}),surface);
        EXPECT_FLOAT_EQ(surface->box.width,80);
        auto* a = ctx.find("a");
        auto* b = ctx.find("b");
        ASSERT_NE(a,nullptr);
        ASSERT_NE(b,nullptr);
        EXPECT_EQ(b->style.z_order,0);
        const auto overlap = a->world.map({50,20});
        EXPECT_EQ(ctx.hit_test(overlap),b);
        ctx.dispatch_pointer_move(a->world.map({10,20}));
        ASSERT_TRUE(ctx.update({600,400}));
        EXPECT_EQ(a->style.z_order,10);
        EXPECT_EQ(ctx.layout().stats().measured,0u);
        EXPECT_EQ(ctx.layout().stats().arranged,0u);
        EXPECT_EQ(ctx.hit_test(overlap),a);
        auto paint = ctx.layout().repaint();
        auto index = [&](auto* n) {
            return std::ranges::find_if(paint,[&](const auto& item){ return item.node == n; });
        };
        ASSERT_NE(index(a),paint.end());
        EXPECT_LT(index(b),index(a));

        auto* hint = ctx.find("hint");
        ASSERT_NE(ctx.get<TooltipState>(hint),nullptr);
        const auto tip = *ctx.get<TooltipState>(hint);
        EXPECT_EQ(hint->style.z_order,0);
        const auto box = hint->box;
        ctx.dispatch_pointer_move(hint->world.map({10,10}));
        EXPECT_FALSE(ctx.overlay_open(tip.bubble));
        ctx.tick(1.0);
        ctx.tick(1.5);
        EXPECT_TRUE(ctx.overlay_open(tip.bubble));
        ctx.set_var("tip","updated");
        ASSERT_TRUE(ctx.update({600,400}));
        EXPECT_EQ(ctx.get<Text>(ctx.resolve(tip.label))->content,"updated");
        EXPECT_EQ(hint->box,box);
        EXPECT_TRUE(hint->style.clip_children);
        ctx.set_var("tip","");
        EXPECT_FALSE(ctx.overlay_open(tip.bubble));
        ctx.clear_hover();
        ctx.dispatch_pointer_move(hint->world.map({10,10}));
        EXPECT_FALSE(ctx.overlay_open(tip.bubble));
        auto* sel = ctx.find("sel");
        ASSERT_TRUE(set_select_open(ctx,sel,true));
        EXPECT_EQ(sel->style.z_order,8);
        auto* other = ctx.create_overlay(sel,{.kind=OverlayKind::Popup,.z_order=7});
        ASSERT_NE(other,nullptr);
        ASSERT_TRUE(ctx.set_overlay_open(other->data.get_entity(),true));
        const auto& order = ctx.scene_root()->next_layer;
        EXPECT_LT(std::ranges::find(order,other),std::ranges::find(order,ctx.resolve(ctx.get<SelectState>(sel)->popup)));
        const auto layers = ctx.scene_root()->next_layer.size();
        EXPECT_FALSE(ctx.replace_children(ctx.find("pool"),":Overlay id=temp\n:Unknown"));
        EXPECT_EQ(ctx.scene_root()->next_layer.size(),layers);
        ASSERT_TRUE(ctx.replace_children(ctx.find("pool"),":Box"));
        EXPECT_EQ(ctx.scene_root()->next_layer.size(),1u);
    }

    TEST(Aui0UI, OverlayAndLocalZOrderBenchmark) {
        auto measure = [](const char* name, auto fn) {
            const auto stats = alib0::bench(name,100,5,std::move(fn),5).calculate();
            const double us = stats.global_aver * 1000;
            std::println("[AUI] {}: {:.3f} us/op",name,us);
            EXPECT_TRUE(std::isfinite(us));
            EXPECT_GT(us,0);
        };
        Context ctx;
        const Style size{.width=L::px(80),.height=L::px(60)};
        auto* first = ctx.create(ctx.root(),size);
        for (int i=1; i<64; ++i) ASSERT_NE(ctx.create(ctx.root(),size),nullptr);
        ASSERT_TRUE(ctx.update({600,400}));
        bool ok = true;
        auto frame = [&] {
            ctx.invalidate_paint(first);
            ok &= ctx.update({600,400});
        };
        measure("plain tree",frame);
        auto hit = [&] { return ctx.layout().hit_test({10,10}); };
        EXPECT_FALSE(ctx.root()->has_z_children);
        EXPECT_NE(hit(),first);
        measure("local z fast",hit);
        auto elevated = size;
        elevated.z_order = 1;
        ASSERT_TRUE(ctx.set_style(first,elevated));
        ASSERT_TRUE(ctx.update({600,400}));
        EXPECT_TRUE(ctx.root()->has_z_children);
        EXPECT_EQ(ctx.layout().stats().arranged,0u);
        EXPECT_EQ(hit(),first);
        measure("local z sorted",hit);
        ASSERT_TRUE(ctx.set_style(first,size));
        for (int i=0; i<200; ++i) ASSERT_NE(ctx.create_overlay(ctx.root(),{}),nullptr);
        ASSERT_TRUE(ctx.update({600,400}));
        measure("200 closed portals",frame);
        EXPECT_EQ(ctx.layout().stats().measured,0u);
        EXPECT_EQ(ctx.layout().stats().arranged,0u);
        EXPECT_EQ(ctx.scene_root()->next_layer.size(),201u);

        Context active;
        auto scroll = make_scroll_view(active,active.root(),{.width=L::px(240),.height=L::px(200)});
        auto* anchor = active.create(scroll.content,size);
        ASSERT_NE(active.create(scroll.content,{.height=L::px(500)}),nullptr);
        auto* popup = active.create_overlay(anchor,{.kind=OverlayKind::Popup,.anchor=anchor->data.get_entity(),
            .side=OverlaySide::BelowStart},size);
        ASSERT_NE(popup,nullptr);
        ASSERT_TRUE(active.set_overlay_open(popup->data.get_entity(),true));
        ASSERT_TRUE(active.update({600,400}));
        unsigned step = 0;
        measure("scroll active portal",[&] {
            const float before = popup->box.y;
            ok &= set_scroll_y(active,scroll.root,++step % 32);
            ok &= active.update({600,400});
            ok &= popup->box.y != before;
        });
        EXPECT_TRUE(ok);
        EXPECT_TRUE(active.overlay_open(popup->data.get_entity()));
    }

    TEST(Aui0UI, OverlayLayersAndTransparentTooltip) {
        Context ctx;
        ASSERT_TRUE(ctx.set_style(ctx.root(), {.mode = Mode::Column, .padding = 50}));
        auto* button = make_button(ctx, ctx.root(), "target", {.style = {.width = L::px(100)}});
        ASSERT_TRUE(ctx.update({400, 300}));
        const auto box = button->box;
        const auto clip = button->style.clip_children;
        ASSERT_TRUE(attach_tooltip(ctx, button, "hint"));
        ASSERT_TRUE(attach_tooltip(ctx, button, "longer hint"));
        ASSERT_EQ(ctx.scene_root()->next_layer.size(), 2u);
        ASSERT_TRUE(ctx.update({400, 300}));
        ctx.dispatch_pointer_move(button->world.map({10, 10}));
        EXPECT_FALSE(ctx.overlay_open(ctx.get<TooltipState>(button)->bubble));
        ctx.tick(1.0);
        ctx.tick(1.5);
        ASSERT_TRUE(ctx.update({400, 300}));
        auto* tip = ctx.resolve(ctx.get<TooltipState>(button)->bubble);
        ASSERT_FALSE(tip->style.hidden);
        EXPECT_EQ(button->box, box);
        EXPECT_EQ(button->style.clip_children, clip);
        EXPECT_EQ(ctx.hit_test(tip->world.map({tip->box.width / 2, tip->box.height / 2})), ctx.root());
        ASSERT_TRUE(ctx.remove(button));
        EXPECT_EQ(ctx.scene_root()->next_layer.size(), 1u);

        const Style size{.width = L::px(80), .height = L::px(80)};
        auto* a = ctx.create_overlay(ctx.root(), {}, size);
        auto* b = ctx.create_overlay(ctx.root(), {}, size);
        ASSERT_TRUE(ctx.set_overlay_open(a->data.get_entity(), true));
        ASSERT_TRUE(ctx.set_overlay_open(b->data.get_entity(), true));
        ASSERT_TRUE(ctx.update({400, 300}));
        EXPECT_EQ(ctx.hit_test({200, 150}), b);
        ASSERT_TRUE(ctx.set_overlay_z(a->data.get_entity(), 1));
        ASSERT_TRUE(ctx.update({400, 300}));
        EXPECT_EQ(ctx.hit_test({200, 150}), a);
    }

    TEST(Aui0UI, PopupEscapesScrollAndConsumesOutsidePair) {
        Context ctx;
        ctx.set_style(ctx.root(), {.mode = Mode::Column});
        auto scroll = make_scroll_view(ctx, ctx.root(), {.width = L::px(260), .height = L::px(40)});
        const std::string_view items[]{"A", "B", "C"};
        auto* sel = make_select(ctx, scroll.content, items);
        auto* sibling = ctx.create(scroll.content, {.height = L::px(150)});
        int clicks = 0;
        auto* outside = ctx.create(ctx.root(), {.height = L::px(180)});
        ctx.attach<CanClick>(outside, CanClick{[&](Entity, Point) { ++clicks; }});
        ASSERT_TRUE(ctx.update({400, 300}));
        const auto before = sibling->box;
        ASSERT_TRUE(set_select_open(ctx, sel, true));
        ASSERT_TRUE(ctx.update({400, 300}));
        EXPECT_EQ(sibling->box, before);
        auto* state = ctx.get<SelectState>(sel);
        auto* popup = ctx.resolve(state->popup);
        EXPECT_FLOAT_EQ(popup->box.width, ctx.resolve(state->trigger)->box.width);
        auto* hit = ctx.hit_test(popup->world.map({10, popup->box.height - 10}));
        while (hit && hit != popup) hit = hit->parent;
        EXPECT_EQ(hit, popup);
        EXPECT_EQ(ctx.dispatch_pointer_down({350, 100}), EventResult::Consume);
        EXPECT_FALSE(state->open);
        EXPECT_EQ(ctx.dispatch_pointer_up({350, 100}), EventResult::Consume);
        EXPECT_EQ(clicks, 0);
        ASSERT_TRUE(set_select_open(ctx, sel, true));
        EXPECT_EQ(ctx.dispatch_key(Key::Escape), EventResult::Consume);
        EXPECT_FALSE(state->open);
        ASSERT_TRUE(set_select_open(ctx, sel, true));
        ASSERT_TRUE(ctx.update({400, 300}));
        set_scroll_y(ctx, scroll.root, 100);
        ASSERT_TRUE(ctx.update({400, 300}));
        EXPECT_FALSE(state->open);
        ASSERT_TRUE(ctx.clear_children(scroll.root));
        EXPECT_EQ(ctx.scene_root()->next_layer.size(), 1u);
    }

    TEST(Aui0UI, AnchorFlipDamageAndIndependentOwner) {
        Context ctx;
        auto* anchor = ctx.create(ctx.root(), {.width = L::px(40), .height = L::px(20), .x = 100, .y = 170});
        auto* popup = ctx.create_overlay(ctx.root(), {.kind = OverlayKind::Popup, .anchor = anchor->data.get_entity(),
            .side = OverlaySide::BelowStart}, {.width = L::px(80), .height = L::px(50)});
        const auto id = popup->data.get_entity();
        ASSERT_TRUE(ctx.set_overlay_open(id, true));
        ASSERT_TRUE(ctx.update({300, 200}));
        EXPECT_FLOAT_EQ(popup->box.y, 116);
        auto style = anchor->style;
        style.y = 10;
        ASSERT_TRUE(ctx.set_style(anchor, style));
        ASSERT_TRUE(ctx.update({300, 200}));
        EXPECT_FLOAT_EQ(popup->box.y, 34);
        EXPECT_TRUE(std::ranges::any_of(ctx.layout().damage(), [](Rect r) {
            return r.x <= 110 && r.x + r.width > 110 && r.y <= 180 && r.y + r.height > 180;
        }));
        ASSERT_TRUE(ctx.remove(anchor));
        EXPECT_EQ(ctx.resolve(id), nullptr);
        EXPECT_EQ(ctx.scene_root()->next_layer.size(), 1u);
    }

    TEST(Aui0UI, ModalScopeTabAndNestedEscape) {
        Context ctx;
        ctx.set_style(ctx.root(), {.mode = Mode::Column, .padding = 20});
        int leaks = 0;
        auto* under = make_button(ctx, ctx.root(), "under", {.on_click = [&] { ++leaks; }});
        ctx.attach<CanScroll>(ctx.root(), CanScroll{[&](Entity, float, float) { ++leaks; return true; }});
        auto* host = make_dialog(ctx, ctx.root(), {.open = true, .close_on_backdrop = false});
        auto* surface = dialog_surface(ctx, host);
        const std::string_view items[]{"one", "two"};
        auto* sel = make_select(ctx, dialog_content(ctx, host), items);
        ASSERT_TRUE(ctx.update({800, 600}));
        ASSERT_TRUE(ctx.modal_active());
        EXPECT_TRUE(host->style.hidden);
        EXPECT_EQ(surface->box, (Rect{0, 0, 800, 600}));
        const auto card = ctx.resolve(ctx.get<DialogState>(host)->card)->box;
        EXPECT_FLOAT_EQ(card.x + card.width / 2, 400);
        EXPECT_FLOAT_EQ(card.y + card.height / 2, 300);
        EXPECT_TRUE(ctx.dispatch_click({30, 30}));
        EXPECT_EQ(ctx.dispatch_scroll({30, 30}, 0, 1), EventResult::Consume);
        EXPECT_EQ(leaks, 0);
        ctx.set_focus(under->data.get_entity());
        EXPECT_NE(ctx.focused(), under->data.get_entity());
        const auto first = ctx.next_tab(), last = ctx.next_tab({}, true);
        ASSERT_TRUE(first.is_valid());
        ctx.set_focus(last);
        ctx.dispatch_key(Key::Tab);
        EXPECT_EQ(ctx.focused(), first);
        ctx.dispatch_key(Key::Tab, Modifiers::Shift);
        EXPECT_EQ(ctx.focused(), last);
        ASSERT_TRUE(set_select_open(ctx, sel, true));
        EXPECT_EQ(ctx.dispatch_key(Key::Escape), EventResult::Consume);
        EXPECT_FALSE(ctx.get<SelectState>(sel)->open);
        EXPECT_TRUE(is_dialog_open(ctx, host));
        EXPECT_EQ(ctx.dispatch_key(Key::Escape), EventResult::Consume);
        EXPECT_FALSE(ctx.modal_active());
        ASSERT_TRUE(ctx.clear_physical_children(ctx.root()));
        EXPECT_EQ(ctx.scene_root()->next_layer.size(), 1u);
    }

    TEST(Aui0UI, PortalDslRollbackAndReplacement) {
        Context ctx;
        auto* host = ctx.create(ctx.root());
        ASSERT_FALSE(ctx.replace_children(host, ":Dialog 'bad' open=true\n:Select options='a,b'\n:Unknown"));
        EXPECT_EQ(ctx.scene_root()->next_layer.size(), 1u);
        EXPECT_FALSE(ctx.modal_active());
        ASSERT_TRUE(ctx.replace_children(host, ":Dialog 'ok' id=dlg hidden=false {\n:Select options='a,b'\n}"));
        ASSERT_NE(ctx.find("dlg"), nullptr);
        EXPECT_TRUE(ctx.find("dlg")->style.hidden);
        EXPECT_EQ(ctx.scene_root()->next_layer.size(), 3u);
        ASSERT_TRUE(ctx.replace_children(host, ":Box"));
        EXPECT_EQ(ctx.scene_root()->next_layer.size(), 1u);
    }

    TEST(Aui0UI, SvgPathAndDslIcon) {
        const auto curves = svg::from_path("M0 0L1 1H2V4Q4 0 6 4T10 4C11 4 12 0 13 4S15 8 16 4Z");
        ASSERT_FALSE(curves.commands.empty());
        const auto& line = curves.commands.front();
        EXPECT_EQ(line.kind,CanvasCmdKind::Polyline);
        EXPECT_TRUE(line.normalized);
        ASSERT_GE(line.points.size(),37u);
        EXPECT_EQ(line.points.front().x,line.points.back().x);
        EXPECT_EQ(line.points.front().y,line.points.back().y);
        EXPECT_TRUE(std::ranges::any_of(line.points,[](Point p){ return p.x<10.f/24 && p.y>5.f/24; }));

        const auto arc = svg::from_path("M5 8a2 2 0 010-4h13v4",{.round_caps=false});
        ASSERT_EQ(arc.commands.size(),1u);
        const auto& pts = arc.commands.front().points;
        ASSERT_GE(pts.size(),11u);
        EXPECT_FLOAT_EQ(pts.back().x,.75f);
        EXPECT_FLOAT_EQ(pts.back().y,8.f/24);
        EXPECT_NEAR(std::ranges::min(pts,{},&Point::x).x,3.f/24,1e-5f);
        const auto dot = svg::from_path("M16 8h.1",{.stroke_width=2});
        EXPECT_TRUE(std::ranges::any_of(dot.commands,[](const CanvasCmd& c){
            return c.kind==CanvasCmdKind::Circle && c.width==1.2f && c.points.front().x==16.f/24;
        }));

        const auto xml = svg::from_svg(R"(<svg viewBox='2 3 20 20' stroke="currentColor" stroke-width='2'>
            <rect x='2' y='3' width='12' height='8' rx='1'/><circle cx='8' cy='8' r='4'/>
            <line x1='2' y1='3' x2='12' y2='13'/><path d="M2 3 12 13" stroke='#123'/>
            <ellipse cx='8' cy='8' rx='2' ry='3'/><polyline points='2,3 12,13'/><polygon points='2,3 12,13 2,13'/>
        </svg>)",Color::hex(0xabcdef),30);
        ASSERT_EQ(std::ranges::count(xml.commands,CanvasCmdKind::Polyline,&CanvasCmd::kind),7);
        EXPECT_EQ(xml.commands.front().color,Color::hex(0xabcdef));
        EXPECT_EQ(xml.commands.front().width,3);
        EXPECT_EQ(xml.commands.front().points.front().y,0);
        EXPECT_TRUE(std::ranges::contains(xml.commands,Color::hex(0x112233),&CanvasCmd::color));

        Context ctx;
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Theme dark --ink='#fff'
            :Theme light --ink='#123'
            :Style '.glyph' width=24px height=16px view-box='16 16' stroke-width=2 color='var(--ink)'
            :Style '.glyph.is-active' color='#f00'
            :Style '.glyph:hover' color='#0f0'
            :Icon 'M0 0L8 8' id=icon class=glyph
            :Icon id=inline class=glyph svg="""
                <svg><path d='M0 0h12'/></svg>
                """
        )aui"));
        auto* icon = ctx.find("icon");
        ASSERT_NE(icon,nullptr);
        auto check = [&](UINode* node, Color color) {
            const auto* canvas = ctx.get<VectorCanvas>(node);
            ASSERT_NE(canvas,nullptr);
            ASSERT_FALSE(canvas->commands.empty());
            EXPECT_FLOAT_EQ(canvas->commands.front().points.back().x,.5f);
            for (const auto& cmd : canvas->commands) EXPECT_EQ(cmd.color,color);
        };
        check(icon,Color::white());
        ctx.set_style_theme("light");
        check(icon,Color::hex(0x112233));
        check(ctx.find("inline"),Color::hex(0x112233));
        ctx.set_class("icon","is-active",true);
        check(icon,Color::hex(0xff0000));
        ASSERT_NE(ctx.get<CanHover>(icon),nullptr);
        ctx.get<CanHover>(icon)->on_hover(icon->data.get_entity(),true);
        check(icon,Color::hex(0x00ff00));
    }

    TEST(Aui0UI, DslParseColorAndLoadTree) {
        Color color;
        auto check = [&](std::string_view value, Color expected) {
            ASSERT_TRUE(aui0::dsl::parse_color(value,color)) << value;
            EXPECT_EQ(color,expected) << value;
        };
        check("#abc",Color::hex(0xaabbcc));
        check("#abc8",Color::hex(0xaabbcc,136));
        check("#123456",Color::hex(0x123456));
        check("#12345678",Color::hex(0x123456,120));
        check("rgba(1, 2, 3, .5)",Color::rgba(1,2,3,128));
        check("rgb(255 255 255 / 12%)",Color::white().with_alpha(31));
        check("transparent",Color::transparent());
        EXPECT_FALSE(aui0::dsl::parse_color("#ggg",color));
        EXPECT_FALSE(aui0::dsl::parse_color("rgb(1 2)",color));

        Context ctx;
        UINode* clicked = nullptr;
        ctx.bind_action("open",[&](UINode* n){ clicked = n; });
        alib0::Error error;
        ASSERT_TRUE(ctx.load_text(R"aui(
            :comment 'Theme declarations merge in order.'
            :Theme dark --base='#fff' --accent='var(--base)'
            :Theme dark { :Var --base '#123' }
            :Theme light --accent='#fed'
            :Style '.nav:hover' bg='#f00'
            :Style '.nav.is-active' bg='#0f0'
            :Style '.nav' bg='var(--accent)' border-top='2px solid var(--accent)'
            :Col id=body {
                :comment { :Unknown { :Text id=ignored } }
                :Row id=row background='linear-gradient(120deg, var(--accent), rgb(2, 3, 4))'
                    shadow='0 2px 10px rgba(0, 0, 0, 0.2)' {
                    :Button "Go;\"\n" id=go class='item nav' on-click=open
                    :Text 'fallback' id=more text='More' on-click=other
                }
                :Scroll id=list content-gap=7 content-padding='2 4' max-height=80 { :Canvas id=chart }
            }
            :Box id=second
        )aui",nullptr,"dark",error));
        auto* row = ctx.find("row");
        EXPECT_EQ(ctx.find("ignored"),nullptr);
        auto* go = ctx.find("#go");
        auto* more = ctx.find("more");
        ASSERT_NE(ctx.get<Text>(more),nullptr);
        EXPECT_EQ(ctx.get<Text>(more)->content,"More");
        auto* list = ctx.find("list");
        auto* chart = ctx.find("chart");
        ASSERT_NE(row,nullptr);
        EXPECT_EQ(row->parent,ctx.find("body"));
        EXPECT_EQ(row->style.mode,Mode::Row);
        ASSERT_NE(ctx.get<Visual>(row),nullptr);
        EXPECT_EQ(ctx.get<Visual>(row)->background_to,Color::rgb(2,3,4));
        EXPECT_EQ(ctx.get<Visual>(row)->gradient_angle_deg,120);
        EXPECT_EQ(ctx.get<Visual>(row)->shadow.color.a,51);
        ASSERT_NE(ctx.get<VectorCanvas>(chart),nullptr);
        ASSERT_NE(ctx.get<ScrollViewState>(list),nullptr);
        EXPECT_EQ(chart->parent,ctx.content_node(list));
        EXPECT_EQ(chart->parent->style.gap,7);
        EXPECT_EQ(chart->parent->style.padding,Edges(2,4));
        EXPECT_EQ(list->style.max.height,80);
        EXPECT_NE(ctx.find("second"),nullptr);
        ASSERT_NE(ctx.get<Visual>(go),nullptr);
        ASSERT_FALSE(go->next_layer.empty());
        ASSERT_NE(ctx.get<Text>(go->next_layer.front()),nullptr);
        EXPECT_EQ(ctx.get<Text>(go->next_layer.front())->content,"Go;\"\n");
        EXPECT_EQ(ctx.get<Visual>(go)->border_width,Edges(2,0,0,0));
        EXPECT_EQ(ctx.token_color("--accent"),Color::hex(0x112233));
        EXPECT_EQ(ctx.get<Visual>(go)->background,Color::hex(0x112233));
        ctx.set_style_theme("light");
        EXPECT_EQ(ctx.find("go"),go);
        EXPECT_EQ(ctx.get<Visual>(row)->background,Color::hex(0xffeedd));
        ctx.set_class("go","is-active",true);
        EXPECT_TRUE(ctx.has_class(go,"is-active"));
        EXPECT_EQ(ctx.get<Visual>(go)->background,Color::rgb(0,255,0));
        ASSERT_NE(ctx.get<CanHover>(go),nullptr);
        ctx.get<CanHover>(go)->on_hover(go->data.get_entity(),true);
        EXPECT_EQ(ctx.get<Visual>(go)->background,Color::rgb(255,0,0));
        ctx.get<CanHover>(go)->on_hover(go->data.get_entity(),false);
        ctx.set_class(go,"is-active",false);
        EXPECT_EQ(ctx.get<Visual>(go)->background,Color::hex(0xffeedd));
        ASSERT_NE(ctx.get<CanClick>(go),nullptr);
        ctx.get<CanClick>(go)->on_click(go->data.get_entity(),{});
        EXPECT_EQ(clicked,go);
        ctx.set_default_action([&](std::string_view name,UINode* n){ EXPECT_EQ(name,"other"); clicked=n; });
        ASSERT_NE(ctx.get<CanClick>(more),nullptr);
        ctx.get<CanClick>(more)->on_click(more->data.get_entity(),{});
        EXPECT_EQ(clicked,more);
        ASSERT_TRUE(ctx.remove(more));
        EXPECT_EQ(ctx.find("more"),nullptr);
        ctx.set_style_theme("dark");
        EXPECT_FALSE(ctx.load_text(":Box width=",nullptr,"dark",error));
        ASSERT_TRUE(error.has_error());
        EXPECT_FALSE(ctx.load_text(":Unknown",nullptr,"dark",error));
        EXPECT_TRUE(error.records.back().message.contains(":Unknown"));
        std::string deep;
        for (int i=0; i<60; ++i) deep += ":Box {";
        deep += ":Text id=leaf";
        deep.append(60,'}');
        ASSERT_TRUE(ctx.load_text(deep));
        EXPECT_NE(ctx.find("leaf"),nullptr);
        EXPECT_EQ(ctx.find("go"),go);
    }

    TEST(Aui0UI, DslIncrementalLoadAndOptionalData) {
        Context ctx;
        ASSERT_TRUE(ctx.load_text(R"(
            :Theme dark --ink='#123' --base='#abc'
            :Style '.item' bg='var(--ink)'
            :Col id=host { :Button id=go class=item on-click=open }
            :Box id=slot
        )"));
        auto* host = ctx.find("host");
        auto* go = ctx.find("go");
        auto* slot = ctx.find("slot");
        ASSERT_NE(host,nullptr);
        ASSERT_NE(go,nullptr);
        ASSERT_NE(slot,nullptr);
        EXPECT_EQ(host->parent,ctx.root());
        EXPECT_EQ(ctx.get<DataComponent>(go),nullptr);
        ctx.attach<DataComponent>(go);
        ASSERT_NE(ctx.get<DataComponent>(go),nullptr);
        ctx.get<DataComponent>(go)->data["count"] = 42;
        UINode* clicked = nullptr;
        ctx.bind_action("open",[&](UINode* n){ clicked = n; });
        ASSERT_TRUE(ctx.load_text(":Theme dark --ink='#456'\n:Box id=slot class=item",host));
        EXPECT_EQ(ctx.find("go"),go);
        ASSERT_NE(ctx.find("slot"),nullptr);
        EXPECT_NE(ctx.find("slot"),slot);
        EXPECT_EQ(ctx.find("slot")->parent,host);
        EXPECT_EQ(ctx.token_raw("--base"),"#abc");
        ASSERT_NE(ctx.get<Visual>(go),nullptr);
        EXPECT_EQ(ctx.get<Visual>(go)->background,Color::hex(0x445566));
        ASSERT_NE(ctx.get<DataComponent>(go),nullptr);
        EXPECT_EQ(ctx.get<DataComponent>(go)->data["count"].to<int>(),42);
        ASSERT_NE(ctx.get<CanClick>(go),nullptr);
        ctx.get<CanClick>(go)->on_click(go->data.get_entity(),{});
        EXPECT_EQ(clicked,go);
    }

    TEST(Aui0UI, DslMountReactiveVarsAndCustomTag) {
        Context ctx;
        int resolved = 0, meta = 0, changes = 0;
        UINode* slot = nullptr;
        ctx.set_var("tone","ink");
        ctx.register_mount("panel",R"(
            :Theme dark { :Var --ink '#123' }
            :Style '.badge' width='{{size}}px' bg='var(--{{tone}})'
            :BadgeEx id=badge class=badge height=30 on-click=open {
                :Var tone ignored
                :Mount src='body'
            }
        )");
        ctx.set_mount_resolver([&](std::string_view name, alib0::Reporter) -> std::optional<std::string> {
            ++resolved;
            EXPECT_EQ(name,"body");
            return ":Meta { :Box id=skipped }\n:Text 'Hi {{ who }}{{suffix}}' id=msg";
        });
        ctx.register_tag("BadgeEx",[&](Context& ui, const Context::TagCreateInfo& info) {
            EXPECT_EQ(info.tag,"BadgeEx");
            EXPECT_EQ(info.property("id").raw(),"badge");
            auto* outer = ui.create(info.parent);
            slot = ui.create(outer);
            return Context::TagCreateResult{outer,slot};
        });
        ctx.register_tag("Meta",[&](Context&, const Context::TagCreateInfo&) {
            ++meta;
            return Context::TagCreateResult{};
        });
        ASSERT_TRUE(ctx.load_text(R"(
            :Var who 'Ada'
            :Var size '80'
            :Col id=host {
                :Mount 'panel'
                :Text 'sibling' id=other
            }
        )"));
        EXPECT_EQ(resolved,1);
        EXPECT_EQ(meta,1);
        EXPECT_EQ(ctx.find("skipped"),nullptr);
        EXPECT_EQ(ctx.var("tone"),"ink");
        EXPECT_EQ(ctx.var("suffix","missing"),"missing");
        auto* badge = ctx.find("badge");
        auto* msg = ctx.find("msg");
        auto* other = ctx.find("other");
        ASSERT_NE(badge,nullptr);
        ASSERT_NE(msg,nullptr);
        ASSERT_NE(other,nullptr);
        EXPECT_EQ(badge->parent,ctx.find("host"));
        EXPECT_EQ(msg->parent,slot);
        ASSERT_NE(ctx.get<CanClick>(badge),nullptr);
        ASSERT_NE(ctx.get<Visual>(badge),nullptr);
        EXPECT_EQ(ctx.get<Visual>(badge)->background,Color::hex(0x112233));
        EXPECT_EQ(badge->style.width.value,80);
        ctx.set_var("size","96");
        EXPECT_EQ(badge->style.width.value,96);
        ASSERT_NE(ctx.get<Text>(msg),nullptr);
        EXPECT_EQ(ctx.get<Text>(msg)->content,"Hi Ada");
        ctx.watch_var("who",[&](std::string_view value) {
            ++changes;
            EXPECT_EQ(value,"Bob");
            EXPECT_EQ(ctx.get<Text>(msg)->content,"Hi Bob");
        });
        // A full DSL refresh would overwrite this imperative edit.
        ctx.set_text(other,"manual");
        ASSERT_TRUE(ctx.update({300,120}));
        ctx.set_var("who","Bob");
        EXPECT_EQ(other->dirty,0);
        EXPECT_EQ(ctx.get<Text>(other)->content,"manual");
        ASSERT_TRUE(ctx.update({300,120}));
        ctx.set_var("who","Bob");
        EXPECT_EQ(changes,1);
        ASSERT_TRUE(ctx.update({300,120}));
        EXPECT_TRUE(ctx.layout().damage().empty());

        ctx.register_mount("a",":Mount path='b'");
        ctx.register_mount("b",":Mount 'a'");
        alib0::Error error;
        EXPECT_FALSE(ctx.load_text(":Mount 'a'",nullptr,"dark",error));
        ASSERT_FALSE(error.empty());
        EXPECT_EQ(error[0].code,static_cast<std::int64_t>(alib0::ErrorDsl::Syntax));
    }

    TEST(Aui0UI, DslDocumentLifetimeSafety) {
        int clicks = 0;
        Entity button;
        CanClick click;
        CanHover hover;
        {
            Context ctx;
            ASSERT_TRUE(ctx.load(alib0::load_entry_from_memory_view(R"(
                :Button id=btn class=btn width=100 height=40 on-click=click
                :Style '.btn:hover' background='#aaa'
            )","button.aui").open()));
            ctx.bind_action("click",[&](UINode*){ ++clicks; });
            auto* btn = ctx.find("btn");
            ASSERT_NE(btn,nullptr);
            button = btn->data.get_entity();
            ctx.update({100,40});
            EXPECT_EQ(ctx.dispatch_pointer_move({10,10}),button);
            EXPECT_TRUE(ctx.dispatch_click({10,10}));
            EXPECT_EQ(clicks,1);
            ASSERT_NE(ctx.get<CanClick>(btn),nullptr);
            ASSERT_NE(ctx.get<CanHover>(btn),nullptr);
            click = std::move(*ctx.get<CanClick>(btn));
            hover = std::move(*ctx.get<CanHover>(btn));
        }
        hover.on_hover(button,false);
        click.on_click(button,{});
        EXPECT_EQ(clicks,1);
    }

    TEST(Aui0UI, AnimCustomCallback) {
        Context ctx;
        auto* n = ctx.create_panel(ctx.root(), {}, {.background=Color::black()});
        ASSERT_NE(n, nullptr);
        const auto id = n->data.get_entity();
        constexpr double step = .0625;
        float first = -1, delayed = -1;
        int completed = 0;
        auto complete = [&](Entity e) { EXPECT_EQ(e, id); ++completed; };
        anim::custom(ctx, n, 2*step, Easing::linear(),
            [&](Entity e, float t) { EXPECT_EQ(e, id); first = t; }, 0, false, false, complete);
        anim::custom(ctx, n, 2*step, Easing::ease_in(),
            [&](Entity e, float t) { EXPECT_EQ(e, id); delayed = t; }, step, false, false, complete);
        EXPECT_TRUE(ctx.tick(1).wants_frame);
        EXPECT_EQ(first, 0);
        EXPECT_EQ(delayed, -1);
        EXPECT_TRUE(ctx.tick(1+step).wants_frame);
        EXPECT_EQ(first, .5f);
        EXPECT_EQ(delayed, 0);
        EXPECT_TRUE(ctx.tick(1+2*step).wants_frame);
        EXPECT_EQ(first, 1);
        EXPECT_EQ(delayed, .25f);
        EXPECT_EQ(completed, 1);
        EXPECT_FALSE(ctx.tick(1+3*step).wants_frame);
        EXPECT_EQ(delayed, 1);
        EXPECT_EQ(completed, 2);
        EXPECT_EQ(ctx.get<Animator>(n), nullptr);

        anim::custom(ctx, n, 1, Easing::linear(), [&](Entity, float) { anim::stop(ctx, n); });
        EXPECT_FALSE(ctx.tick(2).wants_frame);
        EXPECT_EQ(ctx.get<Animator>(n), nullptr);
    }

    TEST(Aui0UI, EasingAndAnimatorLifecycle) {
        auto curve = Easing::cubic_bezier(.16f,1,.3f,1);
        EXPECT_EQ(curve.eval(0),0);
        EXPECT_EQ(curve.eval(1),1);
        for (int i = 1; i <= 100; ++i) EXPECT_GE(curve.eval(i/100.f),curve.eval((i-1)/100.f));

        Context ctx;
        auto* n = ctx.create_panel(ctx.root(), {}, {.background=Color::black()});
        ASSERT_NE(n,nullptr);
        int calls = 0;
        ctx.attach<CanTick>(n, CanTick{.on_tick=[&](Entity,double) { return ++calls < 2; }});
        constexpr auto linear = Easing::linear();
        constexpr double step = .0625;
        anim::from_to(ctx,n,AnimProp::Opacity,0,1,2*step,linear,step);
        EXPECT_EQ(n->style.opacity,0);
        anim::to(ctx,n,AnimProp::OffsetX,30,2*step,linear,step);
        anim::color_to(ctx,n,AnimProp::Background,Color::white(),2*step,linear,step);
        EXPECT_TRUE(ctx.tick(1).wants_frame);
        auto s = n->style;
        s.x = 10;
        ASSERT_TRUE(ctx.set_style(n,s));
        EXPECT_TRUE(ctx.tick(1+step).wants_frame);
        EXPECT_EQ(calls,2);
        EXPECT_TRUE(ctx.tick(1+2*step).wants_frame);
        EXPECT_EQ(n->style.opacity,.5f);
        EXPECT_EQ(n->style.x,20);
        EXPECT_EQ(ctx.get<Visual>(n)->background,Color::rgb(128,128,128));
        EXPECT_FALSE(ctx.tick(1+3*step).wants_frame);
        EXPECT_EQ(ctx.get<Animator>(n),nullptr);

        anim::from_to(ctx,n,AnimProp::ScaleX,1,2,step,linear,0,true,true);
        anim::to(ctx,n,AnimProp::Rotation,90,1);
        anim::stop_prop(ctx,n,AnimProp::Rotation);
        ASSERT_TRUE(anim::is_running(ctx,n));
        ctx.tick(2);
        ctx.tick(2+step);
        EXPECT_EQ(n->style.scale.x,2);
        ctx.tick(2+2*step);
        EXPECT_EQ(n->style.scale.x,1);
        EXPECT_EQ(n->style.rotation,0);
        anim::stop(ctx,n);
        auto id = n->data.get_entity();
        anim::to(ctx,n,AnimProp::Opacity,0,step,linear,0,[&](Entity e) {
            EXPECT_EQ(e,id);
            EXPECT_FALSE(anim::is_running(ctx,n));
            EXPECT_TRUE(ctx.remove(n));
        });
        EXPECT_TRUE(ctx.tick(3).wants_frame);
        EXPECT_FALSE(ctx.tick(3+step).wants_frame);
        EXPECT_FALSE(ctx.ecs().is_valid(id));
    }

    TEST(Aui0UI, VisibilityAndHiddenLayout) {
        Context ctx;
        ASSERT_TRUE(ctx.set_style(ctx.root(), {.mode = Mode::Column, .gap = 7}));
        auto* first = make_button(ctx, ctx.root(), "A", {.style = {.height = L::px(40)}});
        auto* group = make_card(ctx, ctx.root(), {.height = L::px(50)});
        auto* middle = make_button(ctx, group, "B");
        auto* last = make_button(ctx, ctx.root(), "C", {.style = {.height = L::px(40)}});
        ASSERT_TRUE(ctx.update({200, 160}));
        EXPECT_EQ(last->box.y, 104);
        EXPECT_EQ(ctx.next_tab(first->data.get_entity()), middle->data.get_entity());
        const Point p{2, 50};
        EXPECT_EQ(ctx.hit_test(p), middle);
        ctx.dispatch_pointer_move(p);
        ctx.dispatch_pointer_down(p);
        ASSERT_TRUE(ctx.set_visible(group, false));
        EXPECT_FALSE(ctx.is_visible(middle));
        EXPECT_FALSE(ctx.focused().is_valid());
        EXPECT_FALSE(ctx.hovered().is_valid());
        EXPECT_EQ(ctx.dispatch_pointer_up(p), EventResult::Pass);
        EXPECT_EQ(ctx.next_tab(first->data.get_entity()), last->data.get_entity());
        ASSERT_TRUE(ctx.update({200, 160}));
        EXPECT_EQ(last->box.y, 47);
        EXPECT_EQ(ctx.hit_test(p), last);
        ASSERT_TRUE(ctx.set_visible(group, true));
        ASSERT_TRUE(ctx.update({200, 160}));
        EXPECT_EQ(last->box.y, 104);
        EXPECT_EQ(ctx.hit_test(p), middle);
    }

    TEST(Aui0UI, InputFocusDragScrollAndKeyboard) {
        Context ctx;
        auto* row = ctx.create(ctx.root(), {.mode = Mode::Row});
        auto* drag = ctx.create(row, {.width = L::px(60)});
        auto* click = ctx.create(row, {.width = L::px(60)});
        int moves = 0, ends = 0, clicks = 0, scrolls = 0;
        ctx.attach<CanDrag>(drag, CanDrag{[&](Entity, Point, bool active, bool ended) {
            moves += active;
            ends += ended;
        }});
        ctx.attach<CanTab>(drag);
        ctx.attach<CanTab>(click);
        ctx.attach<CanFocus>(click);
        ctx.attach<CanHover>(drag);
        ctx.attach<CanClick>(click, CanClick{[&](Entity, Point) { ++clicks; }});
        ctx.attach<CanScroll>(click, CanScroll{[&](Entity, float, float) { ++scrolls; return false; }});
        ctx.attach<CanScroll>(row, CanScroll{[](Entity, float dx, float dy) { return dx == 1 && dy == -2; }});
        ctx.attach<CanKey>(row, CanKey{[](Entity, Key k, Modifiers) { return k == Key::Home; },
                                     [](Entity, char32_t cp) { return cp == U'中'; }});
        ASSERT_TRUE(ctx.update({120, 50}));
        const Point a{5, 5}, b{80, 5};
        ctx.dispatch_pointer_move(a);
        EXPECT_EQ(ctx.dispatch_pointer_down(a), EventResult::Consume);
        EXPECT_EQ(ctx.captured(), drag->data.get_entity());
        EXPECT_EQ(ctx.dispatch_pointer_move({-50, 90}), drag->data.get_entity());
        EXPECT_EQ(ctx.dispatch_pointer_up(b), EventResult::Consume);
        EXPECT_EQ(moves, 2);
        EXPECT_EQ(ends, 1);
        EXPECT_FALSE(ctx.captured().is_valid());
        EXPECT_EQ(ctx.dispatch_pointer_down(b), EventResult::Consume);
        EXPECT_EQ(ctx.dispatch_pointer_up(a), EventResult::Pass);
        ctx.dispatch_pointer_down(b);
        EXPECT_EQ(ctx.dispatch_pointer_up(b), EventResult::Consume);
        EXPECT_EQ(clicks, 1);
        EXPECT_TRUE(ctx.get<CanFocus>(click)->focused);
        EXPECT_EQ(ctx.dispatch_scroll(b, 1, -2), EventResult::Consume);
        EXPECT_EQ(scrolls, 1);
        EXPECT_EQ(ctx.dispatch_key(Key::Home), EventResult::Consume);
        EXPECT_EQ(ctx.dispatch_char(U'中'), EventResult::Consume);
        EXPECT_EQ(ctx.dispatch_char(U'\n'), EventResult::Pass);
        EXPECT_EQ(ctx.dispatch_key(Key::Tab), EventResult::Consume);
        EXPECT_EQ(ctx.focused(), drag->data.get_entity());
        ctx.dispatch_key(Key::Tab, Modifiers::Shift);
        EXPECT_EQ(ctx.focused(), click->data.get_entity());
        ctx.dispatch_pointer_down(a);
        ctx.set_visible(row, false);
        EXPECT_FALSE(ctx.captured().is_valid());
        EXPECT_FALSE(ctx.get<CanDrag>(drag)->dragging);
        EXPECT_EQ(ends, 2);
    }

    TEST(Aui0UI, WidgetsButtonCheckboxSwitch) {
        Context ctx;
        int clicks = 0, changes = 0;
        auto* col = ctx.create(ctx.root(), {.mode = Mode::Column});
        auto* button = make_button(ctx, col, "OK", {.on_click = [&] { ++clicks; }});
        auto* box = make_checkbox(ctx, col, "Check", {.on_change = [&](bool v) { changes += v ? 1 : -1; }});
        auto* sw = make_switch(ctx, col, "Switch");
        ASSERT_TRUE(ctx.update({220, 180}));
        ctx.dispatch_pointer_down({5, 5});
        ctx.dispatch_pointer_up({5, 5});
        ctx.dispatch_key(Key::Enter);
        ctx.dispatch_key(Key::Space);
        EXPECT_EQ(clicks, 3);
        ASSERT_TRUE(set_button_disabled(ctx, button, true));
        EXPECT_FALSE(ctx.dispatch_click({5, 5}));
        ctx.dispatch_key(Key::Enter);
        EXPECT_EQ(clicks, 3);
        EXPECT_EQ(ctx.focus_next(), box->data.get_entity());
        ctx.dispatch_key(Key::Space);
        EXPECT_TRUE(is_checked(ctx, box));
        EXPECT_EQ(changes, 1);
        EXPECT_TRUE(ctx.dispatch_click(box->world.map({4, 4})));
        EXPECT_FALSE(is_checked(ctx, box));
        EXPECT_EQ(changes, 0);
        EXPECT_TRUE(ctx.dispatch_click(sw->world.map({4, 4})));
        EXPECT_TRUE(is_switched(ctx, sw));
        EXPECT_TRUE(ctx.tick(1).wants_frame);
        ctx.tick(1.05);
        EXPECT_NEAR(ctx.get<SwitchState>(sw)->anim, .5f, .001f);
        EXPECT_FALSE(ctx.tick(1.2).wants_frame);
        EXPECT_EQ(ctx.get<SwitchState>(sw)->anim, 1);
        EXPECT_EQ(ctx.get<CanTick>(sw), nullptr);
    }

    TEST(Aui0UI, WidgetsSliderAndProgressBar) {
        for (float angle : {0.f, 90.f}) {
            Context ctx;
            auto* slider = make_slider(ctx, ctx.root(), {.max = 100, .step = 10,
                .style = {.width = L::px(216), .x = 30, .y = 120, .rotation = angle}});
            auto* bar = make_progress_bar(ctx, ctx.root(), {.value = 2});
            ASSERT_TRUE(ctx.update({300, 300}));
            auto* track = ctx.get<SliderState>(slider)->track;
            ASSERT_FLOAT_EQ(track->box.width, 200);
            const auto start = track->world.map({43, 3}), end = track->world.map({148, 3});
            EXPECT_EQ(ctx.dispatch_pointer_down(start), EventResult::Consume);
            EXPECT_FLOAT_EQ(slider_value(ctx, slider), 20);
            ctx.dispatch_pointer_move(end);
            ctx.dispatch_pointer_up(end);
            EXPECT_FLOAT_EQ(slider_value(ctx, slider), 70);
            ctx.dispatch_key(Key::Left);
            EXPECT_FLOAT_EQ(slider_value(ctx, slider), 60);
            ctx.dispatch_key(Key::Right);
            EXPECT_FLOAT_EQ(slider_value(ctx, slider), 70);
            EXPECT_FLOAT_EQ(progress_value(ctx, bar), 1);
            ASSERT_TRUE(set_progress(ctx, bar, -1));
            EXPECT_FLOAT_EQ(progress_value(ctx, bar), 0);
        }
    }

    TEST(Aui0UI, WidgetsTextInputUtf8Editing) {
        Context ctx;
        std::string submitted, changed;
        auto* input = make_text_input(ctx, ctx.root(), {.placeholder = "Type",
            .on_change = [&](std::string_view v) { changed = v; },
            .on_submit = [&](std::string_view v) { submitted = v; }});
        auto* s = ctx.get<TextInputState>(input);
        EXPECT_EQ(ctx.get<Text>(s->text_node)->content, "Type");
        ctx.update({300, 100});
        const float h_idle = input->box.height;
        ctx.set_focus(input->data.get_entity());
        ASSERT_NE(ctx.get<CanTick>(input), nullptr);
        ctx.update({300, 100});
        EXPECT_FLOAT_EQ(input->box.height, h_idle);
        ctx.tick(1);
        ctx.tick(1.5);
        EXPECT_FLOAT_EQ(s->caret_node->style.opacity, 0.f);
        ctx.update({300, 100});
        EXPECT_FLOAT_EQ(input->box.height, h_idle);
        for (auto cp : std::u32string_view(U"A中文😀")) EXPECT_EQ(ctx.dispatch_char(cp), EventResult::Consume);
        EXPECT_EQ(changed, "A中文😀");
        EXPECT_FLOAT_EQ(s->caret_node->style.opacity, 1.f);
        ctx.update({300, 100});
        const float x = input->style.padding.left + 16.f * ctx.theme().scale_body;
        ASSERT_TRUE(ctx.dispatch_click(input->world.map({x, 15})));
        EXPECT_EQ(s->caret, std::string_view("A中").size());
        EXPECT_FLOAT_EQ(s->caret_node->style.opacity, 1.f);
        ctx.dispatch_key(Key::End);
        ctx.dispatch_key(Key::Left);
        ctx.dispatch_key(Key::Backspace);
        EXPECT_EQ(input_text(ctx, input), "A中😀");
        ctx.dispatch_key(Key::Home);
        ctx.dispatch_key(Key::Right);
        ctx.dispatch_key(Key::Delete);
        EXPECT_EQ(input_text(ctx, input), "A😀");
        ctx.dispatch_key(Key::End);
        ctx.dispatch_key(Key::Backspace);
        EXPECT_EQ(changed, "A");
        ctx.dispatch_key(Key::Enter);
        EXPECT_EQ(submitted, "A");
        ctx.clear_focus();
        EXPECT_EQ(ctx.get<CanTick>(input), nullptr);
        EXPECT_FLOAT_EQ(s->caret_node->style.opacity, 0.f);
    }

    TEST(Aui0UI, WidgetsTabsAndScrollView) {
        Context ctx;
        constexpr std::array<std::string_view, 2> labels{"First", "More"};
        auto tabs = make_tabs(ctx, ctx.root(), labels, {.style = {.height = L::fill()}});
        auto* first = make_button(ctx, tabs.pages[0], "First page");
        auto scroll = make_scroll_view(ctx, tabs.pages[1], {.height = L::px(100)});
        ASSERT_NE(ctx.create(scroll.content, {.height = L::px(300)}), nullptr);
        ASSERT_TRUE(ctx.update({300, 240}));
        EXPECT_TRUE(ctx.is_visible(first));
        EXPECT_FALSE(ctx.is_visible(scroll.content));
        auto* second = ctx.get<TabsState>(tabs.root)->buttons[1];
        EXPECT_TRUE(ctx.dispatch_click(second->world.map({5, 5})));
        EXPECT_EQ(active_tab(ctx, tabs.root), 1u);
        EXPECT_FALSE(ctx.is_visible(first));
        EXPECT_TRUE(ctx.is_visible(scroll.content));
        ASSERT_TRUE(ctx.update({300, 240}));
        const Point p = scroll.root->world.map({10, 10});
        EXPECT_EQ(ctx.dispatch_scroll(p, 0, -1), EventResult::Consume);
        EXPECT_FLOAT_EQ(scroll_y(ctx, scroll.root), 36);
        EXPECT_FLOAT_EQ(scroll.content->style.y, -36);
        EXPECT_EQ(ctx.dispatch_scroll(p, 0, -20), EventResult::Consume);
        EXPECT_FLOAT_EQ(scroll_y(ctx, scroll.root), 200);
        EXPECT_EQ(ctx.dispatch_scroll(p, 0, -1), EventResult::Pass);
        EXPECT_EQ(ctx.dispatch_scroll(p, 0, 20), EventResult::Consume);
        EXPECT_FLOAT_EQ(scroll.content->style.y, 0);
    }

    TEST(Aui0UI, ScrollViewDragAndHover) {
        Context ctx;
        auto scroll = make_scroll_view(ctx, ctx.root(), {.width = L::px(200), .height = L::px(100)});
        ASSERT_NE(ctx.create(scroll.content, {.height = L::px(10000)}), nullptr);
        ASSERT_TRUE(ctx.update({300, 200}));
        auto* s = ctx.get<ScrollViewState>(scroll.root);
        auto sv = ctx.handle(scroll.root).as<ScrollView>();
        const float width = sv.viewport().raw()->box.width;
        auto point = [&](float y) { return sv.scrollbar().raw()->world.map({6, y}); };
        ctx.dispatch_pointer_move(point(9));
        ctx.tick(1);
        ctx.tick(1.08);
        EXPECT_GT(sv.thumb().raw()->style.width.value, 4.f);
        ctx.tick(1.16);
        ASSERT_TRUE(ctx.update({300, 200}));
        EXPECT_FLOAT_EQ(sv.viewport().raw()->box.width, width);
        EXPECT_GE(sv.thumb().raw()->box.height, 28.f);
        ASSERT_EQ(ctx.dispatch_pointer_down(point(9)), EventResult::Consume);
        EXPECT_FLOAT_EQ(scroll_y(ctx, scroll.root), 0.f);
        ctx.dispatch_pointer_move(point(43));
        EXPECT_NEAR(scroll_y(ctx, scroll.root), 4950.f, .01f);
        ctx.dispatch_pointer_up(point(43));
        EXPECT_FALSE(s->bar_dragging);
        ASSERT_EQ(ctx.dispatch_pointer_down(point(97)), EventResult::Consume);
        EXPECT_FLOAT_EQ(scroll_y(ctx, scroll.root), 9900.f);
        ctx.dispatch_pointer_up(point(97));
        EXPECT_FLOAT_EQ(sv.thumb().raw()->style.width.value, 8.f);
        ctx.dispatch_pointer_move(sv.viewport().raw()->world.map({10, 10}));
        ctx.tick(2);
        ctx.tick(2.08);
        ctx.tick(2.16);
        EXPECT_FLOAT_EQ(sv.thumb().raw()->style.width.value, 4.f);
        EXPECT_EQ(ctx.dispatch_key(Key::Home), EventResult::Consume);
        EXPECT_EQ(ctx.dispatch_key(Key::PageDown), EventResult::Consume);
        EXPECT_FLOAT_EQ(scroll_y(ctx, scroll.root), 85.f);
    }

    TEST(Aui0UI, ScrollViewAutoSyncOopAndOverride) {
        Context ctx;
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Col width=200 height=100 {
                :Col id=sv overflow=auto grow=1 width=fill {
                    :Box id=tall height=300
                }
            }
        )aui"));
        auto sv = ctx["sv"].as<ScrollView>();
        ASSERT_TRUE(sv);
        EXPECT_TRUE(sv.show_scrollbar());
        // Single update automatically shows the scrollbar thumb on overflow (no manual set_scroll_y).
        ASSERT_TRUE(ctx.update({200, 100}));
        EXPECT_GT(sv.thumb().raw()->box.height, 0.f);
        EXPECT_FLOAT_EQ(sv.thumb().raw()->style.opacity, 1.f);
        EXPECT_FLOAT_EQ(sv.max_y(), 200.f);

        // Shrink content below viewport -> thumb hides automatically.
        ctx["tall"].set_style({.height = L::px(40)});
        ASSERT_TRUE(ctx.update({200, 100}));
        EXPECT_FLOAT_EQ(sv.thumb().raw()->style.opacity, 0.f);
        EXPECT_FLOAT_EQ(sv.max_y(), 0.f);

        // Grow back & test OOP API + on_scroll callback.
        ctx["tall"].set_style({.height = L::px(300)});
        ASSERT_TRUE(ctx.update({200, 100}));
        float last_y = -1.f;
        sv.on_scroll([&](float y) { last_y = y; }).set_y(50.f);
        EXPECT_FLOAT_EQ(sv.y(), 50.f);
        EXPECT_FLOAT_EQ(last_y, -1.f);
        sv.scroll_by(25.f, true);
        EXPECT_FLOAT_EQ(sv.y(), 75.f);
        EXPECT_FLOAT_EQ(last_y, 75.f);

        // Disable scrollbar explicitly (CSS scrollbar-width: none equivalent).
        sv.set_show_scrollbar(false);
        ASSERT_TRUE(ctx.update({200, 100}));
        EXPECT_FALSE(sv.is_visible() && sv.scrollbar().is_visible());

        // Override default wheel handler via set<CanScroll>.
        int custom_calls = 0;
        sv.set<CanScroll>(CanScroll{[&](Entity, float, float) {
            ++custom_calls;
            return true;
        }});
        EXPECT_EQ(ctx.dispatch_scroll(sv.raw()->world.map({10, 10}), 0, -1), EventResult::Consume);
        EXPECT_EQ(custom_calls, 1);
        EXPECT_FLOAT_EQ(sv.y(), 75.f);

        // Destroying internal ScrollView nodes manually must not cause UB on update().
        ASSERT_TRUE(ctx.clear_physical_children(sv.raw()));
        EXPECT_FALSE(sv.content());
        EXPECT_FALSE(sv.scrollbar());
        EXPECT_TRUE(ctx.update({200, 100}));
    }

    TEST(Aui0UI, DslBorrowedValuesSurviveMountReplacementAndRollback) {
        Context ctx;
        ctx.set_var("key", "a");
        ctx.register_mount("inner", R"aui(
            :Text "line\n{{key}}" id='label-{{key}}' class='base emph'
            :Text "a\tb" id=tab
        )aui");
        ctx.register_mount("outer", ":Mount inner");
        std::string source = R"aui(
            :Style '.base' width=41px
            :Col id=host {
                :Mount outer
                :Text 'a long string retained after the input is gone' id=tail
            }
        )aui";
        ASSERT_TRUE(ctx.load_text(source));
        source.assign(source.size(), 'x');
        ctx.register_mount("inner", ":Box");
        auto* label = ctx.find("label-a");
        ASSERT_NE(label, nullptr);
        EXPECT_EQ(label->style.width, L::px(41));
        ctx.set_class(label, "emph", false);
        ctx.set_var("key", "b");
        ctx.set_style_theme("light");
        EXPECT_EQ(ctx.find("label-a"), nullptr);
        EXPECT_EQ(ctx.find("label-b"), label);
        EXPECT_FALSE(ctx.has_class(label, "emph"));
        EXPECT_EQ(ctx.get<Text>(label)->content, "line\nb");
        EXPECT_EQ(ctx.get<Text>("tab")->content, "a\tb");
        EXPECT_EQ(ctx.get<Text>("tail")->content, "a long string retained after the input is gone");

        auto* tail = ctx.find("tail");
        EXPECT_FALSE(ctx.replace_children(ctx.find("host"),
            ":Box id=tail\n:Box id=tail\n:Box id=new\n:Box id=new\n:Unknown"));
        EXPECT_EQ(ctx.find("tail"), tail);
        EXPECT_EQ(ctx.find("new"), nullptr);
        EXPECT_EQ(ctx.find("label-b"), label);
    }

    TEST(Aui0UI, DslRetainsTemplatesAfterFilePageReuse) {
        const auto path = std::filesystem::temp_directory_path() /
            std::format("aui0-dsl-{}.aui", std::chrono::steady_clock::now().time_since_epoch().count());
        std::string text = ":Col id=host { :Text \"first\\n{{key}}\" id='label-{{key}}' ";
        text.resize(alib0::io_default_page_size - 2, ' ');
        text += "width=41px :comment '" + std::string(2 * alib0::io_default_page_size, 'x') + "' :Text tail id=end }";
        ASSERT_TRUE(std::ofstream(path, std::ios::binary) << text);
        Context ctx;
        ctx.set_var("key", "a");
        auto file = alib0::load_entry(path.string()).open(alib0::OpenMode::Read, alib0::IOBackend::Std);
        const bool loaded = ctx.load(file);
        file.close();
        std::filesystem::remove(path);
        ASSERT_TRUE(loaded);
        ASSERT_NE(ctx.find("label-a"), nullptr);
        ctx.set_var("key", "b");
        ASSERT_NE(ctx.find("label-b"), nullptr);
        EXPECT_EQ(ctx.find("label-b")->style.width, L::px(41));
        EXPECT_EQ(ctx.get<Text>("label-b")->content, "first\nb");
        ASSERT_NE(ctx.get<Text>("end"), nullptr);
        EXPECT_EQ(ctx.get<Text>("end")->content, "tail");
    }

    TEST(Aui0UI, DslLoadTextBenchmark) {
        std::string source = ":Style '.title' width=80px\n:Col {\n";
        for (int i = 0; i < 64; ++i)
            source += ":Text 'title with a long literal' class=title id=t" + std::to_string(i) + "\n";
        source += "}";
        Context check;
        ASSERT_TRUE(check.load_text(source));
        ASSERT_NE(check.find("t63"), nullptr);
        const auto stats = alib0::bench("AUI DSL 64 labels", 40, 5, [&] {
            Context ctx;
            return ctx.load_text(source);
        }, 5).calculate();
        RecordProperty("dsl_64_labels_us", std::to_string(stats.global_aver * 1000));
    }

    TEST(Aui0UI, DslRuntimeOverridesAndRecordGc) {
        Context ctx;
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Col id=root width=200 height=100 {
                :Text 'initial' id=t width=80 height=20
                :Col id=pool
            }
        )aui"));
        ctx["t"].set_text("runtime").set_visible(false);
        ctx.set_style_theme("light");
        EXPECT_EQ(ctx.get<Text>(ctx.find("t"))->content, "runtime");
        EXPECT_FALSE(ctx.is_visible(ctx.find("t")));

        // Repeated replace_children must recycle DSL records instead of growing unboundedly.
        for (int i = 0; i < 200; ++i) {
            ASSERT_TRUE(ctx.replace_children(ctx.find("pool"), ":Box id=x\n:Box id=y"));
        }
        EXPECT_LE(aui0::ui::internal::dsl_record_capacity(ctx), 16u);
        EXPECT_EQ(aui0::ui::internal::dsl_live_record_count(ctx), 5u);
    }

    TEST(Aui0UI, MeasureTextAndWrapping) {
        Context ctx;
        auto measure_text = [&](const char* content, float scale, float lh, bool wrap, float width) {
            auto* node = ctx.create_text(ctx.root(), content, {}, {.scale = scale, .wrap = wrap, .line_height = lh});
            return node->data.measure(width);
        };
        EXPECT_EQ(measure_text("", 1, 1, true, 16), Size{});
        EXPECT_EQ(measure_text("abc", 1, 1, false, 16), (Size{24, 8}));
        EXPECT_EQ(measure_text("ab\nc\n", 1, 1, true, 0), (Size{16, 24}));
        EXPECT_EQ(measure_text("ab cd", 1, 1, true, 32), (Size{16, 16}));
        EXPECT_EQ(measure_text("abcde", 1, 1, true, 16), (Size{16, 24}));
        EXPECT_EQ(measure_text("abc", 2, 1.25f, true, 32), (Size{32, 40}));
        EXPECT_EQ(measure_text("a", 1, -1, true, 1), (Size{8, 8}));
        EXPECT_EQ(measure_text("a", std::numeric_limits<float>::infinity(), 1, false, 0), Size{});
        EXPECT_EQ(measure_text("中文", 1, 1, true, 8), (Size{8, 16}));
    }

    TEST(Aui0UI, ContextUIRectSyncAndCascadeDestroy) {
        Context ctx(nullptr);
        auto* panel = ctx.create_panel(ctx.root(), {.width = L::px(60), .height = L::px(30), .rotation = 30});
        auto* text = ctx.create_text(panel, "Hi", {.rotation = -15});
        ASSERT_NE(text, nullptr);
        ASSERT_TRUE(ctx.update({100, 80}));
        for (auto* n : {ctx.root(), panel, text}) {
            ASSERT_NE(ctx.get<UIRect>(n), nullptr);
            EXPECT_EQ(ctx.get<UIRect>(n)->rect, ctx.layout().bounds(n));
        }
        const auto a = panel->data.get_entity(), b = text->data.get_entity();
        ASSERT_TRUE(ctx.remove(panel));
        EXPECT_FALSE(ctx.ecs().is_valid(a));
        EXPECT_FALSE(ctx.ecs().is_valid(b));
        EXPECT_EQ(ctx.layout().node_count(), 2u); // scene_root + document root
        EXPECT_NE(ctx.create_text(ctx.root(), "remaining"), nullptr);
    }

    TEST(Aui0UI, TextReflowOnSetText) {
        Context ctx;
        ASSERT_TRUE(ctx.set_style(ctx.root(), {.mode = Mode::Column}));
        auto* text = ctx.create_text(ctx.root(), "x");
        auto* sibling = ctx.create(ctx.root(), {.height = L::px(8)});
        ASSERT_NE(sibling, nullptr);
        constexpr Size viewport{32, 100};
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(sibling->box.y, 20);
        ASSERT_TRUE(ctx.set_text(text, "abcde"));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(sibling->box.y, 60);
        ASSERT_TRUE(ctx.set_text(text, "abcde"));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(ctx.layout().stats().measured, 0u);
        EXPECT_TRUE(ctx.layout().damage().empty());
        ASSERT_TRUE(ctx.set_text(text, "a"));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(sibling->box.y, 20);
        auto props = *ctx.get<Text>(text);
        props.align = TextAlign::End;
        ASSERT_TRUE(ctx.set_text_props(text, props));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(ctx.layout().stats().measured, 0u);
        EXPECT_FALSE(ctx.layout().damage().empty());
        props.scale = 1;
        ASSERT_TRUE(ctx.set_text_props(text, props));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(sibling->box.y, 10);
    }

    TEST(Aui0UI, CustomTextMeasurerAndSwap) {
        Context ctx;
        ctx.set_style(ctx.root(), {.mode = Mode::Column, .align = Align::Start});
        auto* text = ctx.create_text(ctx.root(), "abc", {}, {.scale = 1, .line_height = 1});
        constexpr Size viewport{200, 100};
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(text->box, (Rect{0, 0, 24, 8}));
        int calls = 0;
        ctx.set_text_measurer({&calls, [](void* data, const Text& t, float width) noexcept {
            ++*static_cast<int*>(data);
            return Size{std::min(width, 15.f * t.content.size()), 19};
        }});
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_GT(calls, 0);
        EXPECT_EQ(text->box, (Rect{0, 0, 45, 19}));
        ctx.set_text_measurer({});
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_GT(ctx.layout().stats().measured, 0u);
        EXPECT_EQ(text->box, (Rect{0, 0, 24, 8}));
    }

    TEST(Aui0UI, InvalidateRectSubRegionAndRotated) {
        for (float angle : {0.f, 30.f}) {
            Context ctx;
            constexpr Size viewport{320, 240};
            auto* text = ctx.create_text(ctx.root(), "region", {.width = L::px(120), .height = L::px(48),
                                                              .x = 90, .y = 90, .rotation = angle});
            ASSERT_TRUE(ctx.update(viewport));
            ASSERT_TRUE(ctx.invalidate_rect(text, {4, 2, 2, 10}));
            ASSERT_TRUE(ctx.update(viewport));
            const auto stats = ctx.layout().stats();
            EXPECT_EQ(stats.measured, 0u);
            EXPECT_EQ(stats.arranged, 0u);
            EXPECT_EQ(stats.committed, 0u);
            ASSERT_EQ(ctx.layout().damage().size(), 1u);
            const auto d = ctx.layout().damage().front();
            EXPECT_LT(d.width * d.height, text->box.width * text->box.height / 40);
            const auto center = text->world.map({5, 7});
            // Damage expands to whole pixels after clipping.
            EXPECT_NEAR(d.x + d.width / 2, center.x, .5f);
            EXPECT_NEAR(d.y + d.height / 2, center.y, .5f);
            ASSERT_TRUE(ctx.invalidate_rect(text, {-100, -100, 400, 400}));
            ASSERT_TRUE(ctx.update(viewport));
            ASSERT_EQ(ctx.layout().damage().size(), 1u);
            const auto clipped = ctx.layout().damage().front();
            const auto clip = text->clip;
            EXPECT_EQ(clipped.x, std::floor(clip.x));
            EXPECT_EQ(clipped.y, std::floor(clip.y));
            EXPECT_EQ(clipped.x + clipped.width, std::ceil(clip.x + clip.width));
            EXPECT_EQ(clipped.y + clipped.height, std::ceil(clip.y + clip.height));
        }
    }

    TEST(Aui0UI, CanTickScheduleAndSelfRemoval) {
        Context ctx;
        auto* frame = ctx.create(ctx.root());
        auto* timer = ctx.create(ctx.root());
        std::vector<double> frames, ticks;
        ctx.attach<CanTick>(frame, CanTick{.on_tick = [&](Entity, double dt) {
            frames.push_back(dt);
            return frames.size() < 2;
        }});
        ctx.attach<CanTick>(timer, CanTick{.interval_sec = .5, .on_tick = [&](Entity, double dt) {
            ticks.push_back(dt);
            return true;
        }});
        EXPECT_EQ(ctx.tick(1), (TickSchedule{1.5, true}));
        EXPECT_TRUE(ticks.empty());
        EXPECT_EQ(ctx.tick(1.5), (TickSchedule{2, false}));
        EXPECT_EQ(ctx.get<CanTick>(frame), nullptr);
        EXPECT_EQ(frames, (std::vector<double>{0, .5}));
        EXPECT_EQ(ctx.tick(100.25), (TickSchedule{100.5, false}));
        EXPECT_EQ(ticks, (std::vector<double>{.5, 98.75}));
        auto* self = ctx.create(ctx.root());
        const auto id = self->data.get_entity();
        ctx.attach<CanTick>(self, CanTick{.on_tick = [&](Entity, double) {
            EXPECT_TRUE(ctx.remove(self));
            ctx.attach<CanTick>(frame, CanTick{.on_tick = [](Entity, double) { return false; }});
            return false;
        }});
        EXPECT_TRUE(ctx.tick(100.3).wants_frame);
        EXPECT_FALSE(ctx.ecs().is_valid(id));
        EXPECT_FALSE(ctx.tick(100.4).wants_frame);
    }

    TEST(Aui0UI, CanTabNavigationOrder) {
        Context ctx;
        auto add = [&](float x, float y, int order = 0, bool enabled = true) {
            auto* n = ctx.create(ctx.root(), {.width = L::px(8), .height = L::px(8), .x = x, .y = y});
            ctx.attach<CanTab>(n, CanTab{order, enabled});
            return n->data.get_entity();
        };
        const auto right = add(30, 10), left = add(10, 10.5f);
        const auto bottom = add(5, 30), priority = add(40, 50, -1);
        add(0, 0, -2, false);
        EXPECT_EQ(ctx.next_tab(), Entity::null());
        ASSERT_TRUE(ctx.update({64, 64}));
        const std::array order{priority, left, right, bottom};
        EXPECT_EQ(ctx.next_tab(), order.front());
        EXPECT_EQ(ctx.next_tab({}, true), order.back());
        for (std::size_t i = 0; i < order.size(); ++i) {
            auto next = order[(i + 1) % order.size()];
            EXPECT_EQ(ctx.next_tab(order[i]), next);
            EXPECT_EQ(ctx.next_tab(next, true), order[i]);
        }
        EXPECT_EQ(ctx.next_tab(priority, false, 0), right);
    }

    TEST(Aui0UI, DebugOptionsAndPaintInvalidation) {
        Context ctx;
        constexpr Size viewport{96, 80};
        Style style{.width = L::px(36), .height = L::px(24), .x = 30, .y = 28, .rotation = 33};
        auto* panel = ctx.create_panel(ctx.root(), style);
        ASSERT_TRUE(ctx.update(viewport));
        const DebugOptions debug{.show_borders = true, .show_padding = true};
        EXPECT_NE(debug, DebugOptions{});
        const Visual visual{.border = debug.rotated_color, .border_width = debug.border_width};
        ASSERT_TRUE(ctx.set_visual(panel, visual));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(*ctx.get<Visual>(panel), visual);
        EXPECT_FALSE(ctx.layout().damage().empty());
        ASSERT_TRUE(ctx.set_visual(panel, visual));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_TRUE(ctx.layout().damage().empty());
        ASSERT_TRUE(ctx.invalidate_paint(panel));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_FALSE(ctx.layout().damage().empty());
        EXPECT_EQ(ctx.layout().stats().measured, 0u);
        EXPECT_EQ(ctx.layout().stats().arranged, 0u);
    }

    TEST(Aui0UI, CanClickAndCanHoverDispatch) {
        Context ctx;
        constexpr Size viewport{100, 100};
        auto* panel = ctx.create_panel(ctx.root(), {.width = L::px(40), .height = L::px(20),
                                                     .x = 30, .y = 40, .rotation = 45});
        auto* text = ctx.create_text(panel, "click", {.width = L::px(80), .height = L::px(20)});
        ASSERT_NE(text, nullptr);
        const auto entity = text->data.get_entity();
        int clicks = 0;
        std::vector<bool> events;
        ctx.attach<CanClick>(text, CanClick{.on_click = [&](Entity e, Point) {
            EXPECT_EQ(e, entity);
            ++clicks;
        }});
        ctx.attach<CanHover>(text, CanHover{.on_hover = [&](Entity e, bool value) {
            EXPECT_EQ(e, entity);
            events.push_back(value);
        }});
        ASSERT_TRUE(ctx.update(viewport));
        const auto center = panel->world.map({20, 10});
        const auto clipped = panel->world.map({45, 10});
        EXPECT_TRUE(ctx.dispatch_click(center));
        EXPECT_FALSE(ctx.dispatch_click({1, 1}));
        EXPECT_FALSE(ctx.dispatch_click(clipped));
        auto* overlay = ctx.create_panel(ctx.root());
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_FALSE(ctx.dispatch_click(center));
        EXPECT_EQ(clicks, 1);
        ASSERT_TRUE(ctx.remove(overlay));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(ctx.dispatch_pointer_move(center), entity);
        EXPECT_TRUE(ctx.get<CanHover>(text)->hovered);
        EXPECT_EQ(ctx.dispatch_pointer_move(panel->world.map({21, 10})), entity);
        EXPECT_EQ(ctx.dispatch_pointer_move(clipped), Entity::null());
        EXPECT_FALSE(ctx.get<CanHover>(text)->hovered);
        EXPECT_EQ(ctx.dispatch_pointer_move(center), entity);
        ctx.clear_hover();
        EXPECT_EQ(ctx.hovered(), Entity::null());
        EXPECT_EQ(events, (std::vector<bool>{true, false, true, false}));
        EXPECT_EQ(ctx.dispatch_pointer_move(center), entity);
        int bubbled = 0;
        ctx.attach<CanClick>(panel, CanClick{.on_click = [&](Entity, Point) { ++bubbled; }});
        auto* click = ctx.get<CanClick>(text);
        click->blocks_pointer = false;
        click->on_click = [&](Entity, Point) { EXPECT_TRUE(ctx.remove(text)); };
        EXPECT_TRUE(ctx.dispatch_click(center));
        EXPECT_EQ(bubbled, 1);
        EXPECT_FALSE(ctx.ecs().is_valid(entity));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(ctx.dispatch_pointer_move(center), Entity::null());
    }

    TEST(Aui0UI, UIHandleZeroOverheadAndSafety) {
        static_assert(sizeof(UIHandle) == sizeof(Context*) + sizeof(Entity));
        static_assert(std::is_trivially_copyable_v<UIHandle>);
        Context ctx;
        ASSERT_TRUE(ctx.load_text(":Style '.on' opacity=0.5 :Text 'init' id=t width=80 height=20"));
        UIHandle h = ctx["t"];
        ASSERT_TRUE(h.valid());
        EXPECT_EQ(h.id(), "t");
        h.set_class("on", true).set_text("hello").set_visible(true);
        EXPECT_EQ(h.get<Text>()->content, "hello");
        EXPECT_TRUE(h.has_class("on"));
        EXPECT_FLOAT_EQ(h.raw()->style.opacity, 0.5f);
        EXPECT_FALSE(ctx["missing"].valid());
        ctx["missing"].set_text("noop").set_visible(false);
        EXPECT_TRUE(h.remove());
        EXPECT_FALSE(h.valid());
        EXPECT_EQ(h.raw(), nullptr);
        h.set_text("safe_after_remove").set_class("on", false);
    }

    TEST(Aui0UI, HoverChainEnterLeave) {
        Context ctx;
        std::vector<std::string> log;
        ctx.bind_action("p_in",  [&](UINode*) { log.emplace_back("p+"); });
        ctx.bind_action("p_out", [&](UINode*) { log.emplace_back("p-"); });
        ctx.bind_action("a_in",  [&](UINode*) { log.emplace_back("a+"); });
        ctx.bind_action("a_out", [&](UINode*) { log.emplace_back("a-"); });
        ctx.bind_action("b_in",  [&](UINode*) { log.emplace_back("b+"); });
        ctx.bind_action("b_out", [&](UINode*) { log.emplace_back("b-"); });
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Row id=p width=100 height=40 on-enter=p_in on-leave=p_out {
                :Box id=a width=40 height=40 on-enter=a_in on-leave=a_out
                :Box id=b width=40 height=40 on-enter=b_in on-leave=b_out
            }
        )aui"));
        ASSERT_TRUE(ctx.update({200, 100}));
        ctx.dispatch_pointer_move({10, 10}); // enter p then a
        ctx.dispatch_pointer_move({50, 10}); // leave a, stay inside p, enter b
        ctx.dispatch_pointer_move({90, 10}); // leave b, still in p
        ctx.dispatch_pointer_move({150, 10}); // leave p
        const std::vector<std::string> expected{"p+", "a+", "a-", "b+", "b-", "p-"};
        EXPECT_EQ(log, expected);
    }

    TEST(Aui0UI, EditStyleScrollHoverRehitAndScrollbarStyle) {
        Context ctx;
        int leaves = 0;
        ctx.bind_action("item_leave", [&](UINode*) { ++leaves; });
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Scroll id=sv width=200 height=100 content-gap=0 {
                :Box id=top width=fill height=50 on-leave=item_leave
                :Box id=bot width=fill height=300
            }
        )aui"));
        auto sv = ctx["sv"].as<ScrollView>();
        ASSERT_TRUE(sv);
        // edit_style on valid and null handles.
        ctx["top"].edit_style([](Style& s) { s.opacity = 0.75f; });
        EXPECT_FLOAT_EQ(ctx["top"].raw()->style.opacity, 0.75f);
        ctx["missing"].edit_style([](Style& s) { s.opacity = 0.2f; });

        // Custom scrollbar style survives hover enter + leave.
        const Color custom_thumb = Color::rgb(12, 34, 56);
        sv.set_scrollbar_style({.track = Color::rgb(1, 2, 3), .thumb = custom_thumb, .radius = 3.f, .radius_hover = 4.f});
        ASSERT_TRUE(ctx.update({200, 100}));
        EXPECT_FLOAT_EQ(sv.thumb().get<Visual>()->radius, 3.f);
        EXPECT_EQ(sv.thumb().get<Visual>()->background, custom_thumb);
        const auto bar_pt = sv.scrollbar().raw()->world.map({6, 10});
        ctx.dispatch_pointer_move(bar_pt);
        EXPECT_FLOAT_EQ(sv.thumb().get<Visual>()->radius, 4.f);
        ctx.dispatch_pointer_move({10, 10});
        EXPECT_FLOAT_EQ(sv.thumb().get<Visual>()->radius, 3.f);

        // Hover top box, then scroll it out from under the cursor without moving pointer -> on-leave fires on update.
        EXPECT_EQ(ctx.hovered(), ctx["top"].entity());
        EXPECT_EQ(ctx.dispatch_scroll({10, 10}, 0, -4), EventResult::Consume);
        ASSERT_TRUE(ctx.update({200, 100}));
        EXPECT_EQ(leaves, 1);
        EXPECT_NE(ctx.hovered(), ctx["top"].entity());

        // Invalidating a node inside a hidden ancestor must NOT emit phantom damage.
        auto* page = ctx.create(ctx.root(), {.width = L::px(60), .height = L::px(60)});
        auto* badge = ctx.create_panel(page, {.width = L::px(12), .height = L::px(12)}, {.background = Color::white()});
        ASSERT_TRUE(ctx.update({200, 100}));
        ASSERT_TRUE(ctx.set_visible(page, false));
        ASSERT_TRUE(ctx.update({200, 100}));
        ASSERT_TRUE(ctx.invalidate_paint(badge));
        ASSERT_TRUE(ctx.invalidate_rect(badge, {0, 0, 12, 12}));
        ASSERT_TRUE(ctx.update({200, 100}));
        EXPECT_TRUE(ctx.layout().damage().empty());
    }

    TEST(Aui0UI, TextEditingSelectionClipboardAndTextArea) {
        Context ctx;
        std::string fake_clip;
        ctx.set_clipboard({
            .userdata = &fake_clip,
            .get_text = [](void* ud) { return *static_cast<std::string*>(ud); },
            .set_text = [](void* ud, std::string_view sv) { *static_cast<std::string*>(ud) = std::string(sv); },
        });

        // 1. Single-line TextInput: Shift+Left, Ctrl+A, Ctrl+C/X/V, selection highlight synced to TextSelection.
        auto* inp = make_text_input(ctx, ctx.root(), {.value = "hello world"});
        ASSERT_NE(inp, nullptr);
        ASSERT_TRUE(ctx.update({400, 300}));
        ctx.set_focus(inp->data.get_entity());

        EXPECT_EQ(ctx.dispatch_key(Key::A, Modifiers::Control), EventResult::Consume);
        EXPECT_EQ(input_selection(ctx, inp), (std::pair<std::size_t, std::size_t>{0, 11}));
        auto* inp_text = ctx.get<TextInputState>(inp)->text_node;
        ASSERT_NE(ctx.get<TextSelection>(inp_text), nullptr);
        EXPECT_EQ(ctx.get<TextSelection>(inp_text)->start, 0u);
        EXPECT_EQ(ctx.get<TextSelection>(inp_text)->end, 11u);

        EXPECT_EQ(ctx.dispatch_key(Key::C, Modifiers::Control), EventResult::Consume);
        EXPECT_EQ(fake_clip, "hello world");

        // Left without Shift collapses selection to start (0); Ctrl+Right jumps past "hello".
        EXPECT_EQ(ctx.dispatch_key(Key::Left), EventResult::Consume);
        EXPECT_EQ(input_selection(ctx, inp), (std::pair<std::size_t, std::size_t>{0, 0}));
        EXPECT_EQ(ctx.dispatch_key(Key::Right, Modifiers::Control | Modifiers::Shift), EventResult::Consume);
        EXPECT_EQ(input_selection(ctx, inp), (std::pair<std::size_t, std::size_t>{0, 5}));
        EXPECT_EQ(ctx.dispatch_key(Key::X, Modifiers::Control), EventResult::Consume);
        EXPECT_EQ(fake_clip, "hello");
        EXPECT_EQ(input_text(ctx, inp), " world");

        fake_clip = "hi\nthere";
        EXPECT_EQ(ctx.dispatch_key(Key::V, Modifiers::Control), EventResult::Consume);
        EXPECT_EQ(input_text(ctx, inp), "hi there world");

        // 2. Multi-line TextArea: Enter, Up/Down, Ctrl+A, resize handle, auto-scroll when exceeding max_height.
        auto* ta_node = make_text_area(ctx, ctx.root(), {
            .value = "line1\nline2\nline3\nline4\nline5\nline6\nline7\nline8",
            .resize = ResizeMode::Both,
            .min_width = 180.f,
            .min_height = 80.f,
            .max_width = 360.f,
            .max_height = 140.f,
            .style = {.width = L::px(220), .height = L::px(90)},
        });
        ASSERT_NE(ta_node, nullptr);
        auto ta = ctx.handle(ta_node).as<TextArea>();
        ASSERT_TRUE(ta.valid());
        ASSERT_TRUE(ctx.update({400, 300}));
        ctx.set_focus(ta.entity());

        EXPECT_EQ(ctx.dispatch_key(Key::Enter), EventResult::Consume);
        EXPECT_EQ(ctx.dispatch_char(U'Z'), EventResult::Consume);
        EXPECT_TRUE(ta.value().ends_with("\nZ"));

        EXPECT_EQ(ctx.dispatch_key(Key::A, Modifiers::Control), EventResult::Consume);
        EXPECT_EQ(ta.selection(), (std::pair<std::size_t, std::size_t>{0, ta.value().size()}));
        EXPECT_EQ(ctx.dispatch_key(Key::Up), EventResult::Consume);
        EXPECT_EQ(ta.selection().first, ta.selection().second);

        // Drag bottom-right resize grip by (+40, +30) -> width 260, height 120.
        auto* grip = ctx.resolve(ta.get<TextAreaState>()->grip_entity);
        ASSERT_NE(grip, nullptr);
        const Point g0 = grip->world.map({8, 8});
        ctx.dispatch_pointer_move(g0);
        EXPECT_EQ(ctx.dispatch_pointer_down(g0), EventResult::Consume);
        ctx.dispatch_pointer_move({g0.x + 40.f, g0.y + 30.f});
        EXPECT_EQ(ctx.dispatch_pointer_up({g0.x + 40.f, g0.y + 30.f}), EventResult::Consume);
        ASSERT_TRUE(ctx.update({400, 300}));
        EXPECT_NEAR(ta_node->box.width, 260.f, 1.f);
        EXPECT_NEAR(ta_node->box.height, 120.f, 1.f);

        // Disabling resize hides grip and stops resize.
        ta.set_resize(ResizeMode::None);
        EXPECT_TRUE(grip->style.hidden);
    }

    TEST(Aui0UI, HtmlWidgetsAndDslTags) {
        Context ctx;
        const auto dsl = R"(
            :Col width=400px height=500px gap=8px {
                :TextArea 'hello' id=ta placeholder='note' resize=vertical
                :RadioGroup id=rg options='Low,Mid,High' selected=1 horizontal=true
                :Details 'More Info' id=dt open=false {
                    :Text 'Hidden body' id=dt-body
                }
                :NumberInput id=ni value=10 min=0 max=20 step=2
                :Select id=sel options='Vulkan,Metal,DX12' selected=0
                :Dialog 'Confirm' id=dlg open=false {
                    :Text 'Are you sure?' id=dlg-body
                }
            }
        )";
        ASSERT_TRUE(ctx.load_text(dsl));
        ASSERT_TRUE(ctx.update({400, 500}));

        // TextArea via DSL
        auto ta = ctx["ta"].as<TextArea>();
        ASSERT_TRUE(ta.valid());
        EXPECT_EQ(ta.value(), "hello");

        // RadioGroup via DSL
        auto rg = ctx["rg"].as<RadioGroup>();
        ASSERT_TRUE(rg.valid());
        EXPECT_EQ(rg.index(), 1u);
        rg.set_index(2);
        EXPECT_EQ(rg.index(), 2u);

        // Details via DSL + ContentSlot
        auto dt = ctx["dt"].as<Details>();
        ASSERT_TRUE(dt.valid());
        EXPECT_FALSE(dt.is_open());
        EXPECT_TRUE(ctx["dt-body"].valid());
        dt.toggle(false);
        EXPECT_TRUE(dt.is_open());
        EXPECT_FALSE(dt.content().raw()->style.hidden);

        // NumberInput via DSL + clamping + keyboard Up/Down
        auto ni = ctx["ni"].as<NumberInput>();
        ASSERT_TRUE(ni.valid());
        EXPECT_DOUBLE_EQ(ni.value(), 10.0);
        ctx.set_focus(ni.entity());
        EXPECT_EQ(ctx.dispatch_key(Key::Up), EventResult::Consume);
        EXPECT_DOUBLE_EQ(ni.value(), 12.0);
        ni.set_value(999.0);
        EXPECT_DOUBLE_EQ(ni.value(), 20.0);

        // Select via DSL + open + keyboard Down + Escape
        auto sel = ctx["sel"].as<Select>();
        ASSERT_TRUE(sel.valid());
        EXPECT_EQ(sel.value(), "Vulkan");
        auto* trigger = ctx.resolve(sel.get<SelectState>()->trigger);
        ASSERT_NE(trigger, nullptr);
        ctx.set_focus(trigger->data.get_entity());
        EXPECT_EQ(ctx.dispatch_key(Key::Space), EventResult::Consume);
        EXPECT_TRUE(sel.get<SelectState>()->open);
        EXPECT_EQ(ctx.dispatch_key(Key::Down), EventResult::Consume);
        EXPECT_EQ(sel.value(), "Metal");
        EXPECT_EQ(ctx.dispatch_key(Key::Escape), EventResult::Consume);
        EXPECT_FALSE(sel.get<SelectState>()->open);

        // Dialog via DSL + open + Escape to close
        auto dlg = ctx["dlg"].as<Dialog>();
        ASSERT_TRUE(dlg.valid());
        EXPECT_FALSE(dlg.is_open());
        EXPECT_TRUE(ctx["dlg-body"].valid());
        dlg.set_open(true);
        EXPECT_TRUE(dlg.is_open());
        EXPECT_EQ(ctx.dispatch_key(Key::Escape), EventResult::Consume);
        EXPECT_FALSE(dlg.is_open());

        // Tooltip hover show/hide
        auto* btn = make_button(ctx, ctx.root(), "TipTarget", {.style = {.width = L::px(100), .height = L::px(32)}});
        ASSERT_TRUE(attach_tooltip(ctx, btn, "Helpful hint"));
        ASSERT_TRUE(ctx.update({400, 500}));
        auto* bubble = ctx.resolve(ctx.get<TooltipState>(btn)->bubble);
        ASSERT_NE(bubble, nullptr);
        EXPECT_TRUE(bubble->style.hidden);
        const Point bp = btn->world.map({btn->box.width * 0.5f, btn->box.height * 0.5f});
        ctx.dispatch_pointer_move(bp);
        EXPECT_TRUE(bubble->style.hidden); // 尚未到延迟时间不立即显示
        ctx.tick(1.0);
        ctx.tick(1.2);
        EXPECT_TRUE(bubble->style.hidden); // 0.2s < 0.45s 仍隐藏
        ctx.tick(1.5);
        EXPECT_FALSE(bubble->style.hidden);
        ctx.dispatch_pointer_move({399, 499});
        EXPECT_TRUE(bubble->style.hidden);
    }

    TEST(Aui0UI, TooltipDeadlineStartsAtZero) {
        Context ctx;
        auto* button = make_button(ctx, ctx.root(), "Hover");
        ASSERT_TRUE(attach_tooltip(ctx, button, "hint", {.delay_sec = .5}));
        ASSERT_TRUE(ctx.update({300, 200}));
        const auto bubble = ctx.get<TooltipState>(button)->bubble;
        ctx.dispatch_pointer_move(button->world.map({5, 5}));
        ctx.tick(0.0);
        ctx.tick(.25);
        EXPECT_FALSE(ctx.overlay_open(bubble));
        ctx.tick(.50);
        EXPECT_TRUE(ctx.overlay_open(bubble));
    }

    TEST(Aui0UI, OverlayFollowsVisibleAnchorEdgeButKeepsWidth) {
        Context ctx;
        auto sv = make_scroll_view(ctx, ctx.root(), {.width = L::px(160), .height = L::px(40)},
                                   {.content_padding = 0, .show_scrollbar = false});
        auto* anchor = ctx.create(sv.content, {.width = L::px(200), .height = L::px(80)});
        auto* popup = ctx.create_overlay(anchor, {.kind = OverlayKind::Popup, .anchor = anchor->data.get_entity(),
            .side = OverlaySide::BelowStart, .match_anchor_width = true}, {.height = L::px(24)});
        ASSERT_NE(popup, nullptr);
        ASSERT_TRUE(ctx.update({400, 300}));
        ASSERT_TRUE(ctx.set_overlay_open(popup->data.get_entity(), true));
        ASSERT_TRUE(ctx.update({400, 300}));
        EXPECT_FLOAT_EQ(popup->world.map({0, 0}).y, sv.root->world.map({0, 40}).y + OverlaySpec{}.gap);
        EXPECT_FLOAT_EQ(popup->box.width, 200.f);
    }

    TEST(Aui0UI, SelectChangesLimitInPlaceAndRejectsEmptyPopup) {
        Context ctx;
        ctx.set_style(ctx.root(), {.mode = Mode::Column});
        const std::string_view items[]{"one", "two", "three", "four"};
        auto* n = make_select(ctx, ctx.root(), items, {.selected = 3});
        auto* empty = make_select(ctx, ctx.root(), {});
        ASSERT_TRUE(ctx.update({400, 500}));
        auto* state = ctx.get<SelectState>(n);
        auto sv = ctx.handle(ctx.resolve(state->scroll_root)).as<ScrollView>();
        ASSERT_TRUE(sv);
        ASSERT_TRUE(set_select_open(ctx, n, true));
        ASSERT_TRUE(ctx.update({400, 500}));
        auto* popup = ctx.resolve(state->popup);
        const float natural = popup->box.height;
        EXPECT_FALSE(sv.show_scrollbar());
        EXPECT_FLOAT_EQ(natural, sv.content().raw()->box.height + popup->style.padding.vertical());
        ctx.handle(n).as<Select>().set_max_display_items(2);
        ASSERT_TRUE(ctx.update({400, 500}));
        EXPECT_TRUE(sv.show_scrollbar());
        EXPECT_LT(popup->box.height, natural);
        EXPECT_GT(scroll_y(ctx, sv.raw()), 0.f);
        ASSERT_TRUE(set_select_max_display_items(ctx, n, 0));
        ASSERT_TRUE(ctx.update({400, 500}));
        EXPECT_FALSE(sv.show_scrollbar());
        EXPECT_FLOAT_EQ(popup->box.height, natural);
        EXPECT_FLOAT_EQ(scroll_y(ctx, sv.raw()), 0.f);
        ASSERT_TRUE(set_select_open(ctx, n, false));
        ASSERT_TRUE(ctx.update({400, 500}));
        auto* blank = ctx.get<SelectState>(empty);
        const Point p = ctx.resolve(blank->trigger)->world.map({5, 5});
        ctx.dispatch_pointer_down(p);
        ctx.dispatch_pointer_up(p);
        EXPECT_EQ(ctx.focused(), blank->trigger);
        EXPECT_FALSE(ctx.overlay_open(blank->popup));
        ctx.dispatch_key(Key::Enter);
        EXPECT_FALSE(ctx.overlay_open(blank->popup));
        EXPECT_FALSE(set_select_open(ctx, empty, true));
    }

    TEST(Aui0UI, ShortScrollbarRetainsTravelOrFallsBackToWheel) {
        Context ctx;
        auto scroll = make_scroll_view(ctx, ctx.root(), {.width = L::px(180), .height = L::px(32)});
        ASSERT_NE(ctx.create(scroll.content, {.height = L::px(500)}), nullptr);
        ASSERT_TRUE(ctx.update({200, 120}));
        auto sv = ctx.handle(scroll.root).as<ScrollView>();
        auto* bar = sv.scrollbar().raw();
        auto* thumb = sv.thumb().raw();
        EXPECT_GE(thumb->box.height, 6.f);
        EXPECT_LE(thumb->box.height, 24.f);
        ctx.dispatch_pointer_down(bar->world.map({6, 4}));
        ctx.dispatch_pointer_move(bar->world.map({6, 28}));
        ctx.dispatch_pointer_up(bar->world.map({6, 28}));
        EXPECT_GT(scroll_y(ctx, scroll.root), 0.f);
        auto style = scroll.root->style;
        style.height = L::px(12);
        ctx.set_style(scroll.root, style);
        set_scroll_y(ctx, scroll.root, 0);
        ASSERT_TRUE(ctx.update({200, 120}));
        EXPECT_FLOAT_EQ(thumb->style.opacity, 0.f);
        EXPECT_FALSE(ctx.get<CanDrag>(bar)->enabled);
        ctx.dispatch_scroll(scroll.root->world.map({5, 5}), 0, -1);
        EXPECT_GT(scroll_y(ctx, scroll.root), 0.f);
    }

    TEST(Aui0UI, LongLineHitTestsUseLogarithmicUtf8Measurements) {
        int calls = 0;
        Context ctx;
        ctx.set_text_measurer({&calls, [](void* data, const Text& t, float) noexcept {
            ++*static_cast<int*>(data);
            return Size{float(t.content.size()) / 16.f, 16.f};
        }});
        auto* input = make_text_input(ctx, ctx.root(), {.value = std::string(4096, 'a') + "中b"});
        ASSERT_TRUE(ctx.update({500, 100}));
        ctx.set_focus(input->data.get_entity());
        calls = 0;
        const auto point = input->world.map({input->style.padding.left + 4098.f / 16.f, 10});
        ctx.dispatch_pointer_down(point);
        ctx.dispatch_pointer_up(point);
        EXPECT_EQ(ctx.get<TextInputState>(input)->caret, 4099u);
        EXPECT_LT(calls, 80);
    }

    TEST(Aui0UI, TextAreaScrollbarAvoidsEnabledGrip) {
        Context ctx;
        auto* area = make_text_area(ctx, ctx.root(), {.value = std::string(40, '\n')});
        ASSERT_TRUE(ctx.update({300, 200}));
        auto* state = ctx.get<TextAreaState>(area);
        auto sv = ctx.handle(ctx.resolve(state->scroll_root)).as<ScrollView>();
        auto* bar = sv.scrollbar().raw();
        auto* grip = ctx.resolve(state->grip_entity);
        EXPECT_FLOAT_EQ(bar->world.map({0, bar->box.height}).y, grip->world.map({0, 0}).y);
        ASSERT_TRUE(set_text_area_resize(ctx, area, ResizeMode::None));
        ASSERT_TRUE(ctx.update({300, 200}));
        EXPECT_FLOAT_EQ(bar->box.height, sv.raw()->box.height);
        ASSERT_TRUE(set_text_area_resize(ctx, area, ResizeMode::Vertical));
        ASSERT_TRUE(ctx.update({300, 200}));
        EXPECT_FLOAT_EQ(bar->box.height, sv.raw()->box.height - 16.f);
    }

    TEST(Aui0UI, EdgeCaseAuditRegressions) {
        Context ctx;

        // P0-01: Ctrl+X without clipboard writer and Ctrl+V with empty clipboard must NOT delete selection.
        auto* inp = make_text_input(ctx, ctx.root(), {.value = "keep me"});
        ASSERT_TRUE(ctx.update({400, 300}));
        ctx.set_focus(inp->data.get_entity());
        EXPECT_EQ(ctx.dispatch_key(Key::A, Modifiers::Control), EventResult::Consume);
        EXPECT_EQ(ctx.dispatch_key(Key::X, Modifiers::Control), EventResult::Consume);
        EXPECT_EQ(input_text(ctx, inp), "keep me");
        ctx.set_clipboard({.get_text = [](void*) { return std::string{}; }});
        EXPECT_EQ(ctx.dispatch_key(Key::V, Modifiers::Control), EventResult::Consume);
        EXPECT_EQ(input_text(ctx, inp), "keep me");

        // P0-02: ScrollView deleting itself inside on_scroll must not UAF.
        UINode* sv_root = nullptr;
        auto sv = make_scroll_view(ctx, ctx.root(), {.width = L::px(120), .height = L::px(60)},
                                   {.on_scroll = [&](float) { if (sv_root) ctx.remove(sv_root); }});
        sv_root = sv.root;
        for (int i = 0; i < 10; ++i) (void)ctx.create(sv.content, {.height = L::px(30)});
        ASSERT_TRUE(ctx.update({400, 300}));
        const Point sp = sv.root->world.map({20, 20});
        EXPECT_EQ(ctx.dispatch_scroll(sp, 0.f, -2.f), EventResult::Consume);

        // P1-02 + P1-03 + P1-04 + P1-05 + P1-10: Select with max_display_items=3, zero-viewport pause,
        // overscroll consume, and exception-safe on_change restoration.
        int changes = 0;
        bool should_throw = true;
        constexpr std::array<std::string_view, 8> opts{"0", "1", "2", "3", "4", "5", "6", "7"};
        auto* sel = make_select(ctx, ctx.root(), opts, {
            .selected = 6,
            .max_display_items = 3,
            .on_change = [&](std::size_t, std::string_view) {
                ++changes;
                if (should_throw) throw std::runtime_error("boom");
            },
        });
        ASSERT_TRUE(ctx.update({400, 300}));
        ASSERT_TRUE(set_select_open(ctx, sel, true));
        ASSERT_TRUE(ctx.update({400, 300}));
        // Zero viewport pauses positioning without closing the Select overlay.
        ASSERT_TRUE(ctx.update({0, 0}));
        EXPECT_TRUE(ctx.get<SelectState>(sel)->open);
        ASSERT_TRUE(ctx.update({400, 300}));
        EXPECT_TRUE(ctx.get<SelectState>(sel)->open);
        // Overscroll inside Select popup is consumed (does not leak Pass to host).
        auto* popup = ctx.resolve(ctx.get<SelectState>(sel)->popup);
        ASSERT_NE(popup, nullptr);
        EXPECT_EQ(ctx.dispatch_scroll(popup->world.map({10, 10}), 0.f, 100.f), EventResult::Consume);
        // Throwing in on_change still restores callback for subsequent changes.
        EXPECT_THROW((void)set_select_index(ctx, sel, 2, true), std::runtime_error);
        should_throw = false;
        EXPECT_TRUE(set_select_index(ctx, sel, 3, true));
        EXPECT_EQ(changes, 2);
        ASSERT_TRUE(set_select_open(ctx, sel, false));

        // P1-06: Clearing tooltip text immediately closes an open tooltip.
        auto* tip_btn = make_button(ctx, ctx.root(), "T", {.style = {.width = L::px(60), .height = L::px(28)}});
        ASSERT_TRUE(attach_tooltip(ctx, tip_btn, "hi", {.delay_sec = 0.0}));
        ASSERT_TRUE(ctx.update({400, 300}));
        ctx.dispatch_pointer_move(tip_btn->world.map({10, 10}));
        EXPECT_TRUE(ctx.overlay_open(ctx.get<TooltipState>(tip_btn)->bubble));
        ASSERT_TRUE(attach_tooltip(ctx, tip_btn, "", {.delay_sec = 0.0}));
        EXPECT_FALSE(ctx.overlay_open(ctx.get<TooltipState>(tip_btn)->bubble));

        // P1-07 + P1-09: TextArea visual-line Home/End and mid-drag ResizeMode::None reset.
        auto* ta = make_text_area(ctx, ctx.root(), {
            .value = "aaaa bbbb cccc dddd eeee ffff",
            .style = {.width = L::px(120), .height = L::px(90)},
        });
        ASSERT_TRUE(ctx.update({400, 300}));
        ctx.set_focus(ta->data.get_entity());
        // Caret at end of wrapped text; Home jumps to start of LAST visual line (> 0), not 0!
        EXPECT_EQ(ctx.dispatch_key(Key::Home), EventResult::Consume);
        EXPECT_GT(ctx.get<TextAreaState>(ta)->caret, 0u);
        auto* grip = ctx.resolve(ctx.get<TextAreaState>(ta)->grip_entity);
        ctx.dispatch_pointer_down(grip->world.map({8, 8}));
        EXPECT_TRUE(ctx.get<TextAreaState>(ta)->dragging_resize);
        ASSERT_TRUE(set_text_area_resize(ctx, ta, ResizeMode::None));
        EXPECT_FALSE(ctx.get<TextAreaState>(ta)->dragging_resize);
    }

    TEST(Aui0UI, SelectTypeAheadAndCycling) {
        Context ctx;
        constexpr std::array<std::string_view, 4> items{"OpenGL", "Vulkan 1.4", "VSync", "Metal"};
        Select sel = ctx.handle(make_select(ctx, ctx.root(), items));
        ASSERT_TRUE(ctx.update({400, 300}));
        auto* state = sel.get<SelectState>();
        ASSERT_NE(state, nullptr);
        ctx.set_focus(state->trigger);
        ctx.tick(1);
        ctx.dispatch_char('v');
        EXPECT_EQ(sel.value(), "Vulkan 1.4");
        ctx.dispatch_char('V');
        EXPECT_EQ(sel.value(), "VSync");
        ctx.dispatch_char('v');
        EXPECT_EQ(sel.index(), 1u);
        ctx.dispatch_char('u');
        EXPECT_EQ(state->typeahead_query, "vu");
        EXPECT_EQ(sel.value(), "Vulkan 1.4");
        ctx.dispatch_key(Key::Backspace);
        EXPECT_EQ(state->typeahead_query, "v");
        ctx.dispatch_key(Key::Escape);
        EXPECT_TRUE(state->typeahead_query.empty());
        ctx.dispatch_char('g');
        ctx.dispatch_char('l');
        EXPECT_EQ(sel.value(), "OpenGL");
        ctx.tick(1.71);
        ctx.dispatch_char('m');
        EXPECT_EQ(state->typeahead_query, "m");
        EXPECT_EQ(sel.value(), "Metal");
    }

    TEST(Aui0UI, ComboBoxFreeInputAndFilter) {
        Context ctx;
        std::string changed, submitted;
        constexpr std::array<std::string_view, 3> items{"Alpha", "Beta", "Alpine"};
        auto combo = make_combo_box(ctx, ctx.root(), items, {
            .on_change = [&](std::string_view v) { changed = v; },
            .on_submit = [&](std::string_view v) { submitted = v; }});
        auto prefix = make_combo_box(ctx, ctx.root(), items, {.filter = ComboBoxFilterMode::Prefix});
        auto unfiltered = make_combo_box(ctx, ctx.root(), items, {.filter = ComboBoxFilterMode::None});
        ASSERT_TRUE(ctx.update({500, 500}));
        auto* s = combo.get<ComboBoxState>();
        ASSERT_NE(s, nullptr);
        ctx.set_focus(s->input.entity());
        ctx.dispatch_char('a');
        EXPECT_EQ(changed, "a");
        ASSERT_NE(combo.get<DataComponent>(), nullptr);
        EXPECT_EQ(combo.get<DataComponent>()->data.to<std::string_view>(), "a");
        EXPECT_EQ(s->filtered, (std::vector<std::size_t>{0, 1, 2}));
        ctx.dispatch_char('l');
        EXPECT_EQ(s->filtered, (std::vector<std::size_t>{0, 2}));
        EXPECT_TRUE(s->open);
        ctx.dispatch_key(Key::Escape);
        EXPECT_FALSE(s->open);
        EXPECT_EQ(combo.value(), "al");
        EXPECT_EQ(input_text(ctx, s->input), "al");
        EXPECT_TRUE(submitted.empty());
        ctx.set_focus(s->input.entity());
        ctx.dispatch_key(Key::Down);
        EXPECT_EQ(s->highlighted, 0u);
        ctx.dispatch_key(Key::Down);
        EXPECT_EQ(s->highlighted, 1u);
        ctx.dispatch_key(Key::Up);
        EXPECT_EQ(s->highlighted, 0u);
        ctx.dispatch_key(Key::Down);
        ctx.dispatch_key(Key::Enter);
        EXPECT_EQ(combo.value(), "Alpine");
        EXPECT_EQ(changed, "Alpine");
        EXPECT_FALSE(s->open);
        ctx.set_focus(s->input.entity());
        ctx.dispatch_key(Key::A, Modifiers::Control);
        ctx.dispatch_char('z');
        EXPECT_TRUE(s->filtered.empty());
        ctx.dispatch_key(Key::Enter);
        EXPECT_EQ(submitted, "z");
        EXPECT_EQ(combo.value(), "z");
        for (auto box : {prefix, unfiltered}) {
            ASSERT_NE(box.get<ComboBoxState>(), nullptr);
            ctx.set_focus(box.get<ComboBoxState>()->input.entity());
            ctx.dispatch_char('a');
            EXPECT_EQ(box.value(), "a");
            ctx.dispatch_char('l');
            EXPECT_EQ(box.value(), "al");
            box.set_open(false);
        }
        EXPECT_EQ(prefix.get<ComboBoxState>()->filtered, (std::vector<std::size_t>{0, 2}));
        EXPECT_EQ(unfiltered.get<ComboBoxState>()->filtered, (std::vector<std::size_t>{0, 1, 2}));
    }

    void expect_numeric_array(UIHandle h, std::initializer_list<float> expected) {
        ASSERT_NE(h.data(), nullptr);
        auto* values = h.data()->try_array();
        ASSERT_NE(values, nullptr);
        ASSERT_EQ(values->size(), expected.size());
        std::size_t i = 0;
        for (float value : expected) EXPECT_FLOAT_EQ((*values)[i++].to<float>(), value);
    }

    TEST(Aui0UI, ADataBackedDragAndSlider) {
        Context ctx;
        ctx.set_style(ctx.root(), {.mode = Mode::Column});
        std::vector<int> submits;
        auto drag = make_drag<int>(ctx, ctx.root(), {.min = -5, .max = 25,
            .on_submit = [&](int v) { submits.push_back(v); }});
        auto f = make_drag<float>(ctx, ctx.root(), {.value = 1.5f, .speed = .25});
        auto d = make_drag<double>(ctx, ctx.root(), {.value = 1.000000001});
        auto xyz = make_drag_n<float, 3>(ctx, ctx.root(), {.value = {1, 2, 3}});
        auto si = make_slider<int>(ctx, ctx.root(), {.max = 10, .value = 3});
        auto sf = make_slider<float>(ctx, ctx.root(), {.value = .25f});
        auto rgb = make_slider_n<float, 3>(ctx, ctx.root(), {.value = {0, .5f, 1}});
        ASSERT_TRUE(ctx.update({640, 600}));
        ASSERT_NE(drag.get<DragState>(), nullptr);
        auto move = [&](UIHandle h, float dx, Modifiers mods = Modifiers::None) {
            ctx.set_modifiers(mods);
            auto start = h.raw()->world.map({20, 10});
            Point end{start.x + dx, start.y};
            ctx.dispatch_pointer_down(start);
            ctx.dispatch_pointer_move(end);
            ctx.dispatch_pointer_up(end);
            ctx.set_modifiers(Modifiers::None);
        };
        // Bounded Drag: 普通拖拽直接跟随光标位置，Shift/Ctrl 切入相对精调/粗调
        {
            const float w = drag.raw()->box.width;
            auto start = drag.raw()->world.map({20, 10});
            auto mid = drag.raw()->world.map({w * 0.5f, 10});
            ctx.dispatch_pointer_down(start);
            ctx.dispatch_pointer_move(mid);
            ctx.dispatch_pointer_up(mid);
            EXPECT_EQ(drag.try_value<int>(), 10); // -5 + 0.5 * 30 = 10
        }
        move(drag, 10, Modifiers::Shift);
        EXPECT_EQ(drag.value(), 11);
        move(drag, 10, Modifiers::Control);
        EXPECT_EQ(drag.value(), 25);
        {
            auto start = drag.raw()->world.map({20, 10});
            auto left = drag.raw()->world.map({-20, 10});
            ctx.dispatch_pointer_down(start);
            ctx.dispatch_pointer_move(left);
            ctx.dispatch_pointer_up(left);
            EXPECT_EQ(drag.value(), -5);
        }
        ctx.dispatch_scroll(drag.raw()->world.map({10, 10}), 0, 1);
        EXPECT_EQ(drag.value(), -4);
        ctx.set_focus(drag.entity());
        ctx.dispatch_key(Key::Right);
        EXPECT_EQ(drag.value(), -3);
        ctx.dispatch_key(Key::Left);
        EXPECT_EQ(drag.value(), -4);
        move(f, 8);
        EXPECT_EQ(f.try_value<float>(), 3.5f);
        move(f, 8, Modifiers::Control);
        EXPECT_EQ(f.try_value<float>(), 23.5f);
        EXPECT_EQ(d.try_value<double>(), 1.000000001);
        d.set_value(-2.125);
        EXPECT_EQ(d.try_value<double>(), -2.125);

        auto edit = [&](std::string_view text, Key finish) {
            auto* s = drag.get<DragState>();
            ASSERT_TRUE(s->editing);
            for (char ch : text) ctx.dispatch_char(ch);
            EXPECT_EQ(input_text(ctx, s->input), text);
            ctx.dispatch_key(finish);
            EXPECT_FALSE(s->editing);
            EXPECT_EQ(drag.try_value<int>(), 17);
        };
        auto point = drag.raw()->world.map({12, 10});
        ctx.dispatch_click(point);
        ctx.dispatch_click(point);
        edit("17", Key::Enter);
        ctx.dispatch_key(Key::Enter);
        edit("9x", Key::Enter);
        ctx.dispatch_key(Key::Enter);
        edit("8", Key::Escape);
        EXPECT_EQ(submits, (std::vector<int>{17}));

        expect_numeric_array(xyz, {1, 2, 3});
        ASSERT_NE(xyz.get<DragNState>(), nullptr);
        xyz.get<DragNState>()->channels[1].as<Drag<float>>().set_value(-.5f, true);
        expect_numeric_array(xyz, {1, -.5f, 3});
        xyz.set_value({4, 5, 6});
        expect_numeric_array(xyz, {4, 5, 6});
        EXPECT_EQ(si.try_value<int>(), 3);
        EXPECT_EQ(sf.try_value<float>(), .25f);
        si.set_value(8);
        sf.set_value(.75f);
        EXPECT_EQ(si.try_value<int>(), 8);
        EXPECT_EQ(sf.try_value<float>(), .75f);
        expect_numeric_array(rgb, {0, .5f, 1});
        ASSERT_NE(rgb.get<SliderNState>(), nullptr);
        rgb.get<SliderNState>()->channels[2].as<Slider<float>>().set_value(.25f, true);
        expect_numeric_array(rgb, {0, .5f, .25f});
        rgb.set_value({1, 0, .5f});
        expect_numeric_array(rgb, {1, 0, .5f});
    }

    TEST(Aui0UI, ImGuiWidgetsCore) {
        Context ctx;
        ctx.set_style(ctx.root(), {.mode = Mode::Column});
        auto* root = ctx.root();
        auto* line = make_separator(ctx, root, {.thickness = 2});
        auto* vertical = make_separator(ctx, root, {.orientation = SeparatorOrientation::Vertical,
            .thickness = 3, .style = {.height = L::px(32)}});
        auto* titled = make_separator(ctx, root, {.label = "Settings"});
        constexpr std::array<std::string_view, 3> items{"A", "B", "C"};
        auto list = make_list_box(ctx, root, items, {.selected = 0});
        auto multi = make_list_box(ctx, root, items, {.multi_select = true});
        auto tree = make_tree_node(ctx, root, "Parent");
        ASSERT_NE(tree.get<ContentSlot>(), nullptr);
        auto leaf = make_tree_node(ctx, ctx.content_node(tree), "Child", {.leaf = true});
        ASSERT_TRUE(leaf.valid());
        EXPECT_EQ(leaf.raw()->parent, tree.content().raw());
        auto color = make_color_edit(ctx, root);
        int clicks = 0;
        bool checked = false;
        std::vector<MenuSpec> menus(1);
        menus.front().title = "File";
        menus.front().items.push_back({.label = "Grid", .checkable = true,
            .on_click = [&] { ++clicks; }, .on_toggle = [&](bool v) { checked = v; }});
        auto bar = make_menu_bar(ctx, root, std::move(menus));
        auto target = ctx.handle(ctx.create_panel(root, {.width = L::px(180), .height = L::px(32)}));
        std::vector<MenuItemSpec> context_items;
        context_items.push_back({.label = "Copy", .on_click = [&] { ++clicks; }});
        ASSERT_TRUE(attach_context_menu(ctx, target, std::move(context_items)));
        std::vector<std::pair<std::size_t, bool>> sorts;
        auto table = make_table(ctx, root, {{"Name"}, {"Count"}}, {
            .on_sort = [&](std::size_t col, bool asc) { sorts.emplace_back(col, asc); }});
        table.add_row(std::array<std::string_view, 2>{"A", "10"});
        table.add_row(std::array<std::string_view, 2>{"B", "2"});
        auto update = [&] { return ctx.update({800, 1100}); };
        ASSERT_TRUE(update());
        ASSERT_NE(line, nullptr);
        ASSERT_NE(vertical, nullptr);
        ASSERT_NE(titled, nullptr);
        EXPECT_FLOAT_EQ(line->box.height, 2);
        EXPECT_GT(line->box.width, line->box.height);
        EXPECT_FLOAT_EQ(vertical->box.width, 3);
        EXPECT_GT(vertical->box.height, vertical->box.width);
        EXPECT_GT(titled->box.width, 16);
        EXPECT_GT(titled->box.height, line->box.height);

        ctx.set_focus(list.entity());
        auto navigate = [&](Key key, std::size_t index) {
            EXPECT_EQ(ctx.dispatch_key(key), EventResult::Consume);
            EXPECT_EQ(list.selected(), index);
            EXPECT_EQ(list.try_value<int>(), int(index));
        };
        navigate(Key::Down, 1);
        navigate(Key::Up, 0);
        navigate(Key::End, 2);
        navigate(Key::Home, 0);
        auto* ms = multi.get<ListBoxState>();
        ASSERT_NE(ms, nullptr);
        ASSERT_EQ(ms->rows.size(), 3u);
        auto click = [&](UIHandle h) { ctx.dispatch_click(h.raw()->world.map({10, 10})); };
        click(ms->rows[2]);
        ctx.set_modifiers(Modifiers::Control);
        click(ms->rows[0]);
        ASSERT_EQ(multi.selected_indices().size(), 2u);
        EXPECT_EQ(multi.selected_indices()[0], 0u);
        EXPECT_EQ(multi.selected_indices()[1], 2u);
        expect_numeric_array(multi, {0, 2});
        click(ms->rows[2]);
        ctx.set_modifiers(Modifiers::None);
        expect_numeric_array(multi, {0});

        ctx.set_focus(tree.entity());
        EXPECT_FALSE(tree.open());
        ctx.dispatch_key(Key::Right);
        EXPECT_TRUE(tree.open());
        EXPECT_TRUE(tree.content().is_visible());
        ASSERT_TRUE(update());
        ctx.set_focus(leaf.entity());
        ctx.dispatch_key(Key::Enter);
        EXPECT_TRUE(leaf.selected());
        EXPECT_FALSE(leaf.open());
        auto header = leaf.get<TreeNodeState>()->header;
        ASSERT_NE(header.get<Visual>(), nullptr);
        EXPECT_EQ(header.get<Visual>()->background, ctx.theme().primary_active);
        ctx.set_focus(tree.entity());
        ctx.dispatch_key(Key::Left);
        EXPECT_FALSE(tree.open());
        EXPECT_FALSE(tree.content().is_visible());
        ASSERT_TRUE(update());

        auto* cs = color.get<ColorEditState>();
        ASSERT_NE(cs, nullptr);
        color.set_value(Color::rgba(0, 0, 255, 255));
        EXPECT_EQ(input_text(ctx, cs->input), "#0000FFFF");
        ctx.set_focus(cs->input.entity());
        ctx.dispatch_key(Key::A, Modifiers::Control);
        for (char ch : std::string_view("#FF000080")) ctx.dispatch_char(ch);
        ctx.dispatch_key(Key::Enter);
        EXPECT_EQ(color.value(), Color::rgba(255, 0, 0, 128));
        expect_numeric_array(color, {1, 0, 0, 128.f / 255});
        color.set_open(true);
        ASSERT_TRUE(color.open());
        cs->sliders[0].as<Slider<float>>().set_value(1.f / 3, true);
        EXPECT_EQ(color.value(), Color::rgba(0, 255, 0, 128));
        EXPECT_EQ(cs->drags[1].try_value<int>(), 255);
        cs->drags[0].as<Drag<int>>().set_value(255, true);
        EXPECT_NEAR(cs->sliders[0].as<Slider<float>>().value(), 1.f / 6, .001f);
        expect_numeric_array(color, {1, 1, 0, 128.f / 255});
        color.set_open(false);

        auto* bs = bar.get<MenuBarState>();
        ASSERT_NE(bs, nullptr);
        ASSERT_EQ(bs->popups.size(), 1u);
        auto panel = bs->popups.front();
        for (int i = 1; i <= 2; ++i) {
            ASSERT_TRUE(update());
            click(bar);
            ASSERT_TRUE(ctx.overlay_open(panel.entity()));
            ASSERT_TRUE(update());
            click(panel);
            EXPECT_FALSE(ctx.overlay_open(panel.entity()));
            EXPECT_EQ(clicks, i);
            EXPECT_EQ(checked, i == 1);
        }
        const auto anchor = target.raw()->world.map({10, 10});
        const Point item{anchor.x + 20, anchor.y + 16};
        auto result = ctx.dispatch_context_menu(anchor);
        EXPECT_TRUE(result.consumed);
        EXPECT_EQ(result.entity, target.entity());
        ASSERT_TRUE(update());
        auto* surface = ctx.hit_test(item);
        while (surface && !ctx.overlay_open(surface->data.get_entity())) surface = surface->parent;
        ASSERT_NE(surface, nullptr);
        const auto popup = surface->data.get_entity();
        ctx.dispatch_click(item);
        EXPECT_EQ(clicks, 3);
        EXPECT_FALSE(ctx.overlay_open(popup));
        ASSERT_TRUE(ctx.dispatch_context_menu(anchor).consumed);
        ASSERT_TRUE(update());
        ASSERT_TRUE(ctx.overlay_open(popup));
        ctx.dispatch_click({750, 1000});
        EXPECT_FALSE(ctx.overlay_open(popup));
        EXPECT_EQ(clicks, 3);

        auto* ts = table.get<TableState>();
        ASSERT_NE(ts, nullptr);
        ASSERT_EQ(ts->headers.size(), 2u);
        ASSERT_EQ(ts->rows.size(), 2u);
        click(ts->headers[1]);
        EXPECT_EQ(ts->rows.front()[0], "B");
        ASSERT_TRUE(update());
        click(ts->headers[1]);
        EXPECT_EQ(ts->rows.front()[0], "A");
        EXPECT_EQ(sorts, (std::vector<std::pair<std::size_t, bool>>{{1, true}, {1, false}}));
        table.clear_rows();
        EXPECT_TRUE(ts->rows.empty());
    }

    TEST(Aui0UI, ImGuiAndNumericDslTags) {
        Context ctx;
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Col width=480 {
                :ComboBox id=combo options='Metal,Vulkan' value=Metal
                :Drag id=drag integer=true value=12 min=0 max=20
                :Slider id=slider value=0.25
                :Separator id=sep label=Settings
                :ListBox id=list items='A,B,C' selected=1
                :TreeNode id=tree label=Root open=true {
                    :TreeNode id=child label=Child leaf=true
                }
                :ColorEdit id=color value='#00FF0080'
                :MenuBar id=bar menus='File:Open=open,Save=save'
                :Table id=table columns='Name,Count' rows='A,2;B,1'
            }
        )aui"));
        ASSERT_TRUE(ctx.update({640, 1000}));
        for (auto id : {"combo", "drag", "slider", "sep", "list", "tree", "child", "color", "bar", "table"})
            ASSERT_NE(ctx.find(id), nullptr) << id;
        EXPECT_EQ(ctx["combo"].try_value<std::string_view>(), "Metal");
        EXPECT_EQ(ctx["drag"].try_value<int>(), 12);
        EXPECT_EQ(ctx["slider"].try_value<float>(), .25f);
        EXPECT_EQ(ctx["list"].try_value<int>(), 1);
        EXPECT_TRUE(ctx["tree"].as<TreeNode>().open());
        EXPECT_EQ(ctx.find("child")->parent, ctx["tree"].as<TreeNode>().content().raw());
        expect_numeric_array(ctx["color"], {0, 1, 0, 128.f / 255});
        ASSERT_NE(ctx["bar"].get<MenuBarState>(), nullptr);
        EXPECT_EQ(ctx["bar"].get<MenuBarState>()->popups.size(), 1u);
        ASSERT_NE(ctx["table"].get<TableState>(), nullptr);
        EXPECT_EQ(ctx["table"].get<TableState>()->rows.size(), 2u);
    }

    TEST(Aui0UI, WidgetPartHandlesAndDslPartStyling) {
        Context ctx;
        ctx.set_style(ctx.root(), {.mode = Mode::Column});
        ASSERT_TRUE(ctx.load_text(R"aui(
            :Style '.aui-drag-badge' background='#ff00aa'
        )aui"));
        auto group = make_drag_n<float, 3>(ctx, ctx.root(), {.min = 0.f, .max = 10.f});
        ASSERT_TRUE(group.valid());
        auto lane0 = group.lane(0);
        ASSERT_TRUE(lane0.valid());
        EXPECT_TRUE(lane0.has_class("aui-drag"));
        EXPECT_TRUE(lane0.accent_bar().valid());
        EXPECT_TRUE(lane0.badge().valid());
        EXPECT_TRUE(lane0.badge().has_class("aui-drag-badge"));
        EXPECT_TRUE(lane0.fill().valid());
        EXPECT_TRUE(lane0.label().valid());
        EXPECT_TRUE(lane0.input().valid());
        // DSL 样式表仅覆写命中的 .aui-drag-badge 背景，不破坏 C++ 默认布局尺寸
        ASSERT_NE(lane0.badge().get<Visual>(), nullptr);
        EXPECT_EQ(lane0.badge().get<Visual>()->background, Color::hex(0xff00aa));
        EXPECT_FLOAT_EQ(lane0.badge().raw()->style.width.value, 22.f);

        auto slider_g = make_slider_n<float, 2>(ctx, ctx.root());
        ASSERT_TRUE(slider_g.lane(0).track().valid());
        ASSERT_TRUE(slider_g.lane(0).fill().valid());
        ASSERT_TRUE(slider_g.lane(0).thumb().valid());

        constexpr std::array<std::string_view, 2> opts{"A", "B"};
        auto combo = make_combo_box(ctx, ctx.root(), opts);
        EXPECT_TRUE(combo.input().valid());
        EXPECT_TRUE(combo.button().valid());
        EXPECT_TRUE(combo.popup().valid());

        auto color = make_color_edit(ctx, ctx.root());
        EXPECT_TRUE(color.swatch().valid());
        EXPECT_TRUE(color.hex_input().valid());
        EXPECT_TRUE(color.popup().valid());

        auto tree = make_tree_node(ctx, ctx.root(), "Node");
        EXPECT_TRUE(tree.header().valid());
        EXPECT_TRUE(tree.arrow().valid());
        EXPECT_TRUE(tree.label().valid());
        EXPECT_TRUE(tree.content().valid());

        auto list = make_list_box(ctx, ctx.root(), opts);
        EXPECT_TRUE(list.scroll().valid());
        EXPECT_TRUE(list.row(0).valid());
        EXPECT_FALSE(list.row(9).valid());

        auto table = make_table(ctx, ctx.root(), {{"Col0"}});
        EXPECT_TRUE(table.header(0).valid());
        EXPECT_FALSE(table.header(5).valid());
        EXPECT_TRUE(table.scroll().valid());
    }

    TEST(Aui0UI, HeadlessBehaviorsDragSliderToggle) {
        Context ctx;
        ctx.set_style(ctx.root(), {.mode = Mode::Column, .gap = 8});
        auto drag_node = ctx.handle(ctx.create_panel(ctx.root(), {.width = L::px(200), .height = L::px(24)}));
        auto slider_node = ctx.handle(ctx.create_panel(ctx.root(), {.width = L::px(200), .height = L::px(24)}));
        auto toggle_node = ctx.handle(ctx.create_panel(ctx.root(), {.width = L::px(120), .height = L::px(24)}));

        double drag_val = 0.0;
        int drag_syncs = 0;
        ASSERT_TRUE(attach_drag_behavior(ctx, drag_node, {
            .value = 10.0, .min = 0.0, .max = 100.0, .speed = 1.0,
            .on_change = [&](const alib0::Data& d) { drag_val = d.try_to<double>().value_or(-1.0); },
            .on_visual_sync = [&](UIHandle, const alib0::Data&, bool, bool) { ++drag_syncs; }
        }));
        EXPECT_TRUE(drag_node.raw()->next_layer.empty());

        float slider_ratio = -1.f;
        ASSERT_TRUE(attach_slider_behavior(ctx, slider_node, {
            .min = 0.0, .max = 10.0, .value = 2.0, .step = 1.0,
            .on_visual_sync = [&](UIHandle, const alib0::Data&, float r) { slider_ratio = r; }
        }));
        EXPECT_TRUE(slider_node.raw()->next_layer.empty());
        EXPECT_NEAR(slider_ratio, 0.2f, 1e-4f);

        bool toggle_val = false;
        int toggle_syncs = 0;
        ASSERT_TRUE(attach_toggle_behavior(ctx, toggle_node, {
            .value = false,
            .on_change = [&](bool v) { toggle_val = v; },
            .on_visual_sync = [&](UIHandle, bool, bool) { ++toggle_syncs; }
        }));
        EXPECT_TRUE(toggle_node.raw()->next_layer.empty());

        ASSERT_TRUE(ctx.update({400, 300}));

        // Drag behavior: pointer drag with Shift (0.1x)
        auto dp = drag_node.raw()->world.map({20, 12});
        ctx.set_modifiers(Modifiers::Shift);
        ctx.dispatch_pointer_down(dp);
        ctx.dispatch_pointer_move({dp.x + 50.f, dp.y});
        ctx.dispatch_pointer_up({dp.x + 50.f, dp.y});
        ctx.set_modifiers(Modifiers::None);
        EXPECT_NEAR(drag_val, 15.0, 1e-4);
        EXPECT_NEAR(drag_node.value_or<double>(0.0), 15.0, 1e-4);
        EXPECT_GT(drag_syncs, 0);

        // Slider behavior: click at 50% width
        auto sp = slider_node.raw()->world.map({100, 12});
        ctx.dispatch_pointer_down(sp);
        ctx.dispatch_pointer_up(sp);
        EXPECT_NEAR(slider_node.value_or<double>(0.0), 5.0, 1e-4);
        EXPECT_NEAR(slider_ratio, 0.5f, 1e-4f);

        // Toggle behavior: click + Space key
        ctx.dispatch_click(toggle_node.raw()->world.map({10, 12}));
        EXPECT_TRUE(toggle_val);
        EXPECT_EQ(toggle_node.try_value<bool>(), true);
        ctx.set_focus(toggle_node.entity());
        EXPECT_EQ(ctx.dispatch_key(Key::Space), EventResult::Consume);
        EXPECT_FALSE(toggle_val);
        EXPECT_EQ(toggle_node.try_value<bool>(), false);
        EXPECT_GT(toggle_syncs, 1);
    }

    TEST(Aui0UI, ImGuiWidgetsPerfBenchmark) {
        auto measure = [](const char* name, auto fn) {
            const auto stats = alib0::bench(name, 100, 5, std::move(fn), 5).calculate();
            const double us = stats.global_aver * 1000;
            std::println("[AUI] {}: {:.3f} us/op", name, us);
            EXPECT_TRUE(std::isfinite(us));
            EXPECT_GT(us, 0);
        };
        Context ctx;
        ctx.set_style(ctx.root(), {.mode = Mode::Column});
        auto drag = make_drag<float>(ctx, ctx.root());
        constexpr std::array<std::string_view, 6> items{"OpenGL", "Metal", "Vulkan", "VSync", "DirectX", "WebGPU"};
        auto combo = make_combo_box(ctx, ctx.root(), items);
        Select select = ctx.handle(make_select(ctx, ctx.root(), items));
        auto table = make_table(ctx, ctx.root(), {{"Name"}});
        for (auto item : items) table.add_row(std::array{item});
        ASSERT_TRUE(ctx.update({640, 600}));
        auto start = drag.raw()->world.map({10, 10});
        ctx.dispatch_pointer_down(start);
        bool alternate = false;
        measure("Drag pointer update", [&] {
            alternate = !alternate;
            ctx.dispatch_pointer_move({start.x + (alternate ? 10 : 20), start.y});
        });
        ctx.dispatch_pointer_up({start.x + 10, start.y});
        EXPECT_FLOAT_EQ(drag.value(), 10);
        measure("ComboBox filter", [&] {
            alternate = !alternate;
            combo.set_value(alternate ? "v" : "e");
        });
        ctx.set_focus(select.get<SelectState>()->trigger);
        measure("Select type-ahead", [&] { ctx.dispatch_char('v'); });
        EXPECT_TRUE(select.index() == 2 || select.index() == 3);
        measure("Table sort", [&] {
            alternate = !alternate;
            table.sort_by(0, alternate);
        });
    }
} // namespace

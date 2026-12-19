#include <aui0/lua.h>
#include <aui0/dsl.h>

#include <format>
#include <atomic>
#include <cmath>
#include <unordered_set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aui0::lua {
namespace {
    using View = std::string_view;
    using alib0::Reporter;
    using alib0::lua::Function;
    using alib0::lua::Table;
    using ui::Context;

    struct State;
    namespace stack = alib0::internal::lua;
    using alib0::lua::Object;
    using alib0::lua::StackGuard;
    using ui::UIHandle;
    struct NodeRef {
        std::weak_ptr<State> bridge;
        std::uint64_t attachment;
        alib0::ecs::Entity entity;
    };
    struct Subscription {
        std::weak_ptr<State> bridge;
        ui::HookId id {};
        ~Subscription();
    };
    std::atomic<std::uint64_t> generation {};
    struct CallbackSlot {
        std::weak_ptr<State> owner;
        Function fn;
        std::string name;
    };

    struct StringHash {
        using is_transparent = void;
        size_t operator()(View key) const noexcept { return std::hash<View>{}(key); }
    };
    template<class T> using Index = std::unordered_map<std::string, T, StringHash, std::equal_to<>>;

    struct State {
        Context* ctx {};
        std::weak_ptr<void> lifetime;
        std::uint64_t attachment = ++generation;
        SystemLibraryOptions opts {false,false,false,false,false};
        bool live() const { return ctx && !lifetime.expired(); }
        alib0::lua::State* lua {};
        std::unique_ptr<alib0::lua::State> owned_state;
        Reporter rep { Reporter::silent() };
        std::vector<std::shared_ptr<CallbackSlot>> callbacks;
        Index<Table> node_tables;
        Index<Function> compiled_actions;
        std::optional<Table> node_mt;
        std::map<ui::HookId,std::pair<UIHandle,Function>> hooks;
        std::optional<Table> ui_table;

        std::optional<Table> ensure_node_table(View id, Reporter reporter) {
            if (!lua || !node_mt || id.empty()) return std::nullopt;
            if (auto it = node_tables.find(id); it != node_tables.end()) return it->second;
            auto table = lua->create_table(0, 2);
            table.set("_id", id, reporter);
            node_tables.emplace(std::string(id), table);
            return table;
        }

        static std::weak_ptr<CallbackSlot> bind(const std::shared_ptr<State>& root, View name, Function fn) {
            auto slot = std::make_shared<CallbackSlot>();
            slot->owner = root;
            slot->name = name;
            slot->fn = std::move(fn);
            root->callbacks.push_back(slot);
            return slot;
        }

        static void invoke(std::weak_ptr<CallbackSlot> weak, const View* value = nullptr) {
            // Release the slot's Function before the VM even if Lua detaches the bridge.
            std::shared_ptr<State> root;
            auto slot = weak.lock();
            if (!slot) return;
            root = slot->owner.lock();
            if (!root || !root->live() || !(value ? root->opts.vars : root->opts.events)) return;
            (void)slot->fn.call<void>(root->rep, value ? *value : View(slot->name));
        }
    };

    Subscription::~Subscription() {
        if (auto s = bridge.lock(); s && s->attachment) s->hooks.erase(id);
    }

    std::shared_ptr<State> lock(NodeRef* ref) {
        auto s = ref ? ref->bridge.lock() : nullptr;
        return s && s->attachment == ref->attachment && s->live() ? s : nullptr;
    }
    void push_node(lua_State* L, const std::shared_ptr<State>& s, UIHandle h) {
        if (!h.raw() || !stack::push_owned_userdata<NodeRef>(L,NodeRef{s,s->attachment,h.entity()})) lua_pushnil(L);
    }
    Object object(const std::shared_ptr<State>& s, UIHandle h) {
        auto* L = s->lua->lua_state();
        StackGuard guard(L);
        push_node(L,s,h);
        return Object::from_stack(L,-1);
    }
    View key_name(ui::Key key) {
        using enum ui::Key;
        switch (key) {
#define AUI_KEY(k) case k: return #k
            AUI_KEY(Space); AUI_KEY(A); AUI_KEY(C); AUI_KEY(V); AUI_KEY(X); AUI_KEY(Y); AUI_KEY(Z);
            AUI_KEY(Escape); AUI_KEY(Enter); AUI_KEY(Tab); AUI_KEY(Backspace); AUI_KEY(Insert); AUI_KEY(Delete);
            AUI_KEY(Right); AUI_KEY(Left); AUI_KEY(Down); AUI_KEY(Up); AUI_KEY(PageUp); AUI_KEY(PageDown);
            AUI_KEY(Home); AUI_KEY(End);
#undef AUI_KEY
            default: return "Unknown";
        }
    }
    ui::EventResult invoke_hook(const std::shared_ptr<State>& s, Function fn, UIHandle h, const ui::Event& ev) {
        using namespace ui;
        auto t = s->lua->create_table();
        t.set("kind",event_descriptors[std::size_t(ev.kind)].name);
        t.set("time",ev.time);
        t.set("mods",int(ev.mods));
        t.set("target",object(s,s->ctx->handle(ev.target)));
        auto point = [&](View name, layout::Point p) {
            auto pos = s->lua->create_table();
            pos.set("x",p.x); pos.set("y",p.y);
            t.set(name,pos);
        };
        std::visit([&]<class T>(const T& p) {
            if constexpr (requires { p.pos; }) point("pos",p.pos);
            if constexpr (std::same_as<T,RelatedEvent>) t.set("related",object(s,s->ctx->handle(p.related)));
            else if constexpr (std::same_as<T,DragEvent>) {
                point("layer_pos",p.layer_pos); t.set("active",p.active);
                t.set("ended",p.ended); t.set("cancelled",p.cancelled);
            } else if constexpr (std::same_as<T,ScrollEvent>) { t.set("dx",p.dx); t.set("dy",p.dy); }
            else if constexpr (std::same_as<T,KeyEvent>) t.set("key",key_name(p.key));
            else if constexpr (std::same_as<T,CharEvent>) t.set("codepoint",int(p.codepoint));
            else if constexpr (std::same_as<T,ChangeEvent>) {
                if (p.old) t.set("old",*p.old);
                if (p.value) t.set("value",*p.value);
                t.set("origin",p.origin); t.set("path",p.path);
            } else if constexpr (std::same_as<T,SubmitEvent>) t.set("value",p.value);
            else if constexpr (std::same_as<T,LifecycleEvent>) {
                t.set("reason",p.reason); t.set("instance",object(s,s->ctx->handle(p.instance)));
            } else if constexpr (std::same_as<T,TickEvent>) { t.set("dt",p.dt); t.set("now",p.now); }
        },ev.payload);
        auto result = fn.call<Object>(s->rep,object(s,h),t);
        return result && result->is_boolean() && result->as_or(false) ? EventResult::Consume : EventResult::Pass;
    }

    // Validate before invoking the iterative codec: reject sparse/mixed keys, cycles and expansion bombs.
    bool representable(lua_State* L, int index) {
        StackGuard guard(L);
        std::unordered_set<const void*> active;
        std::size_t budget = 65536;
        struct Frame { int table; std::size_t length, count; };
        std::vector<Frame> frames;
        auto visit = [&](int i) {
            if (!budget-- || !lua_checkstack(L,4)) return false;
            switch (lua_type(L,i)) {
                case LUA_TBOOLEAN: case LUA_TSTRING: case LUA_TNIL: return true;
                case LUA_TNUMBER: return std::isfinite(lua_tonumber(L,i));
                case LUA_TTABLE:
                    if (frames.size() >= 64 || !active.insert(lua_topointer(L,i)).second) return false;
                    frames.push_back({stack::abs_index(L,i),stack::raw_len(L,i),0});
                    lua_pushnil(L);
                    return true;
                default: return false;
            }
        };
        if (!visit(index)) return false;
        while (!frames.empty()) {
            auto& f = frames.back();
            if (!lua_next(L,f.table)) {
                if (f.length && f.length != f.count) return false;
                active.erase(lua_topointer(L,f.table));
                frames.pop_back();
                if (!frames.empty()) lua_pop(L,1);
                continue;
            }
            ++f.count;
            if (f.length) {
                if (!stack::is_integer(L,-2) || lua_tointeger(L,-2) < 1 ||
                    std::size_t(lua_tointeger(L,-2)) > f.length) return false;
            } else if (lua_type(L,-2) != LUA_TSTRING) return false;
            const bool table = lua_istable(L,-1);
            if (!visit(-1)) return false;
            if (!table) lua_pop(L,1);
        }
        return true;
    }

    constexpr View methods[] = {"find","valid","exists","id","part_name","parent","children","part","query","query_all",
        "closest","data","get_data","set_data","erase_data","focus","blur","focused","toggle_class","remove","clear",
        "mount","replace","set_text","set_class","has_class","set_visible","is_visible","set_open","set_width_percent",
        "set_bg","animate","on","off","reparent","create_component","get_prop","set_prop","set_props","props",
        "mount_template","swap_template","slot"};

    bool enabled(const State& s, View op) {
        if (op == "id" || op == "valid") return true;
        if (op == "animate") return s.opts.animation;
        if (op == "on" || op == "off") return s.opts.events;
        return s.opts.dom;
    }
    int operation(lua_State* L) {
        auto* ref = stack::try_get_userdata<NodeRef>(L,lua_upvalueindex(1));
        const auto op = stack::to_string_view(L,lua_upvalueindex(2));
        auto s = lock(ref);
        auto boolean = [&](bool v) { lua_pushboolean(L,v); return 1; };
        auto nil = [&] { lua_pushnil(L); return 1; };
        auto text = [&](int i) { return lua_type(L,i) == LUA_TSTRING ? stack::to_string_view(L,i) : View{}; };
        auto read = op == "id" || op == "part_name" || op == "parent" || op == "children" || op == "part" ||
            op == "find" || op == "query" || op == "query_all" || op == "closest" || op == "data" || op == "get_data" ||
            op == "create_component" || op == "get_prop" || op == "props" || op == "mount_template" || op == "slot";
        auto invalid = [&] {
            if (read) return nil();
            lua_pushboolean(L,false);
            if (op == "valid" || op == "exists" || op == "focused") return 1;
            lua_pushliteral(L,"invalid or disabled node");
            return 2;
        };
        if (!s || !enabled(*s,op)) return invalid();
        auto& ctx = *s->ctx;
        const bool global = !ref->entity.is_valid();
        const bool query = op == "query" || op == "query_all";
        auto receiver = [&](int i) -> UIHandle {
            auto* node = stack::try_get_userdata<NodeRef>(L,i);
            if (node && lock(node) == s) return ctx.handle(node->entity);
            if (!text(i).empty()) return ctx.handle(text(i));
            return {};
        };
        auto h = global && query ? ctx.handle(ctx.root()) : receiver(1);
        if (!global && h.entity() != ref->entity) return invalid();
        if (!h.raw()) return invalid();
        if (op == "valid" || op == "exists") return boolean(true);
        auto node = [&](UIHandle child) { push_node(L,s,child); return 1; };
        if (op == "find") return node(h);
        if (op == "id" || op == "part_name") {
            View value = op == "id" ? h.id() : h.part_of();
            lua_pushlstring(L,value.empty() ? "" : value.data(),value.size());
            return 1;
        }
        auto arg = text(global && query ? 1 : 2);
        if (op == "parent") return node(h.parent());
        if (op == "closest") return node(h.closest(arg));
        if (op == "part") return node(h.part(arg));
        if (op == "slot") return node(h.slot(lua_isnoneornil(L,2) ? View("default") : arg));
        if (op == "mount_template" || op == "swap_template") {
            const bool mount = op=="mount_template";
            ui::SwapOptions options;
            alib0::Data data;
            if (!lua_isnoneornil(L,3)) {
                if (!lua_istable(L,3) || !representable(L,3) ||
                    !s->lua->lua_to_data(Object::from_stack(L,3),data,s->rep)) return nil();
                if (data.is_array() && data.try_array()->empty()) data.set_object();
                auto* obj = data.try_object();
                if (!obj) return nil();
                if (!mount && (obj->at_ptr("props") || obj->at_ptr("migrate_data") ||
                               obj->at_ptr("preserve_slots") || obj->at_ptr("force"))) {
                    for (auto [key,value] : *obj) {
                        if (key=="props") continue;
                        auto flag = value.try_to<bool>();
                        if (!flag) return nil();
                        if (key=="force") options.force=*flag;
                        else if (key=="migrate_data") options.migrate_data=*flag;
                        else if (key=="preserve_slots") options.preserve_slots=*flag;
                        else return nil();
                    }
                    auto* props = obj->at_ptr("props");
                    auto inputs = props ? *props : alib0::Data{};
                    if (inputs.is_array() && inputs.try_array()->empty()) inputs.set_object();
                    data = std::move(inputs);
                }
            }
            if (mount) return node(h.mount_template(arg,data,s->rep));
            constexpr const char* results[]{"Applied","Unchanged","Queued","Failed"};
            lua_pushstring(L,results[std::size_t(h.swap_template(arg,data,options,s->rep))]);
            return 1;
        }
        if (op == "query") return node(h.query(arg));
        if (op == "children" || op == "query_all") {
            auto children = query ? h.query_all(arg) : h.children();
            lua_createtable(L,int(children.size()),0);
            int i = 0;
            for (auto child : children) { push_node(L,s,child); lua_rawseti(L,-2,++i); }
            return 1;
        }
        if (op == "get_data" || op == "data" || op == "get_prop" || op == "props") {
            auto value = op == "props" ? h.props_snapshot() : op == "get_prop" ? h.get_prop(arg) : h.get_data(arg);
            if (!value) return nil();
            auto obj = s->lua->data_to_lua(*value,s->rep);
            if (!obj.valid()) return nil();
            obj.push();
            if (op == "props") {
                // A detached backing table; normal writes to the proxy are rejected.
                lua_newtable(L);
                lua_newtable(L);
                lua_pushvalue(L,-3);
                lua_setfield(L,-2,"__index");
                lua_pushcfunction(L,[](lua_State* vm){ return luaL_error(vm,"read-only component snapshot"); });
                lua_setfield(L,-2,"__newindex");
                lua_pushvalue(L,-3);
                lua_pushcclosure(L,[](lua_State* vm){
                    lua_pushvalue(vm,lua_upvalueindex(1));
                    lua_pushcclosure(vm,[](lua_State* iter){
                        lua_settop(iter,2);
                        return lua_next(iter,lua_upvalueindex(1)) ? 2 : 0;
                    },1);
                    lua_pushnil(vm);
                    lua_pushnil(vm);
                    return 3;
                },1);
                lua_setfield(L,-2,"__pairs");
                lua_pushboolean(L,false);
                lua_setfield(L,-2,"__metatable");
                lua_setmetatable(L,-2);
            }
            return 1;
        }
        if (op == "focused") return boolean(h.focused());
        if (op == "is_visible") return boolean(h.is_visible());
        if (op == "has_class") return boolean(h.has_class(arg));
        if (ctx.retiring(h.entity())) return invalid();
        if (op == "create_component" || op == "set_props" || op == "set_prop") {
            const bool create = op == "create_component";
            const int index = op == "set_props" ? 2 : 3;
            const bool table = op != "set_prop";
            auto reject = [&]{ return create ? nil() : boolean(false); };
            if (index == 3 && arg.empty()) return reject();
            alib0::Data d;
            if (!(create && lua_isnoneornil(L,index))) {
                if (lua_gettop(L)!=index || (table && !lua_istable(L,index)) || !representable(L,index) ||
                    !s->lua->lua_to_data(Object::from_stack(L,index),d,s->rep)) return reject();
                if (table && d.is_array() && d.try_array()->empty()) d.set_object();
            }
            if (create) return node(ctx.create_component(h,arg,d,{},s->rep));
            return boolean(table ? h.set_props(d,s->rep) : h.set_prop(arg,d,s->rep));
        }
        if (op == "set_data") {
            const int top = lua_gettop(L);
            if ((top != 2 && top != 3) || (top == 3 && lua_type(L,2) != LUA_TSTRING) || !representable(L,top))
                return boolean(false);
            alib0::Data d;
            if (!s->lua->lua_to_data(Object::from_stack(L,top),d,s->rep)) return boolean(false);
            return boolean(h.set_data(top == 3 ? arg : View{},std::move(d)));
        }
        if (op == "erase_data") return boolean(lua_type(L,2) == LUA_TSTRING && h.erase_data(arg));
        if (op == "on") {
            auto k = ui::event_kind(arg);
            if (!k || !lua_isfunction(L,3)) return nil();
            auto token = std::make_shared<Subscription>();
            token->bridge = ref->bridge;
            token->id = h.on(*k,[token](UIHandle self,const ui::Event& ev) {
                if (auto root = token->bridge.lock(); root && root->live() && root->opts.events) {
                    auto it = root->hooks.find(token->id);
                    if (it != root->hooks.end()) return invoke_hook(root,it->second.second,self,ev);
                }
                return ui::EventResult::Pass;
            });
            if (!token->id) return nil();
            s->hooks.emplace(token->id,std::pair{h,Function::from_stack(L,3)});
            lua_pushinteger(L,lua_Integer(token->id));
            return 1;
        }
        if (op == "off") {
            auto id = ui::HookId(lua_tointeger(L,2));
            auto it = s->hooks.find(id);
            if (it == s->hooks.end() || it->second.first != h) return boolean(false);
            s->hooks.erase(it);
            return boolean(h.off(id));
        }
        if (op == "focus") return boolean(h.focus());
        if (op == "blur") return boolean(h.blur());
        if (op == "toggle_class") { h.toggle_class(arg); return boolean(true); }
        if (op == "set_class") { h.set_class(arg,lua_toboolean(L,3)); return boolean(true); }
        if (op == "reparent") return boolean(h.reparent(receiver(2)));
        auto* n = h.raw();
        if (op == "remove") return boolean(h.remove());
        if (op == "clear") return boolean(ctx.clear_children(n));
        if (op == "set_text") return boolean(ctx.set_text(n,std::string(arg)));
        if (op == "set_visible") return boolean(ctx.set_visible(n,lua_toboolean(L,2)));
        if (op == "mount") {
            auto theme = std::string(ctx.style_theme());
            return boolean(ctx.load_text(arg,n,theme.empty() ? View("dark") : View(theme),s->rep));
        }
        if (op == "replace") return boolean(ctx.replace_children(n,arg,"",s->rep));
        if (op == "set_width_percent") {
            double pct = lua_tonumber(L,2);
            if (!lua_isnumber(L,2) || !(pct >= 0 && pct <= 100)) return boolean(false);
            h.edit_style([pct](layout::Style& style) { style.width = layout::Length::percent(float(pct)); });
            return boolean(true);
        }
        if (op == "set_bg") {
            ui::Color color;
            if (!dsl::parse_color(arg,color)) return boolean(false);
            auto* current = h.get<ui::Visual>();
            auto visual = current ? *current : ui::Visual{};
            visual.background = color;
            return boolean(ctx.set_visual(n,visual));
        }
        if (op == "set_open") {
            const bool open = lua_toboolean(L,2);
            if (h.get<ui::DialogState>()) return boolean(ui::set_dialog_open(ctx,n,open));
            if (h.get<ui::SelectState>()) return boolean(ui::set_select_open(ctx,n,open));
            if (h.get<ui::DetailsState>()) return boolean(ui::set_details_open(ctx,n,open));
            auto* slot = h.get<ui::ContentSlot>();
            return boolean(slot && ctx.set_overlay_open(slot->content,open));
        }
        if (op == "animate") {
            using P = ui::AnimProp;
            static constexpr std::pair<View,P> props[] = {
                {"opacity",P::Opacity},{"x",P::OffsetX},{"y",P::OffsetY},{"scale_x",P::ScaleX},
                {"scale_y",P::ScaleY},{"rotation",P::Rotation},{"width",P::Width},{"height",P::Height}
            };
            auto target = float(lua_tonumber(L,3));
            auto duration = lua_tonumber(L,4);
            if (!lua_isnumber(L,3) || !lua_isnumber(L,4) || !std::isfinite(target) ||
                !std::isfinite(duration) || duration < 0) return boolean(false);
            for (auto [name,p] : props) if (arg == name) { h.animate(p,target,duration); return boolean(true); }
        }
        return boolean(false);
    }

    int bound_method(lua_State* L) {
        auto* ref = stack::try_get_userdata<NodeRef>(L,lua_upvalueindex(1));
        auto s = lock(ref);
        if (!s || !s->ctx->resolve(ref->entity) || s->ctx->retiring(ref->entity)) {
            lua_pushboolean(L,false); return 1;
        }
        if (auto* receiver = stack::try_get_userdata<NodeRef>(L,1); receiver &&
            lock(receiver) == s && receiver->entity == ref->entity) {
            auto id = s->ctx->handle(ref->entity).id();
            auto it = s->node_tables.find(id);
            if (it == s->node_tables.end()) { lua_pushboolean(L,false); return 1; }
            it->second.push();
            lua_replace(L,1);
        }
        lua_pushvalue(L,lua_upvalueindex(2));
        lua_insert(L,1);
        if (lua_pcall(L,lua_gettop(L)-1,LUA_MULTRET,0) != 0) {
            s->rep.report(alib0::ErrorLua::InvalidArgument,"Node method failed");
            lua_pushboolean(L,false);
            return 1;
        }
        return lua_gettop(L);
    }
    int node_index(lua_State* L) {
        auto* ref = stack::try_get_userdata<NodeRef>(L,1);
        auto s = lock(ref);
        if (lua_type(L,2) != LUA_TSTRING) return 0;
        auto key = stack::to_string_view(L,2);
        if (s && s->ctx->resolve(ref->entity)) {
            auto it = s->node_tables.find(s->ctx->handle(ref->entity).id());
            if (it != s->node_tables.end()) {
                it->second.push();
                lua_pushvalue(L,2);
                lua_rawget(L,-2);
                if (lua_isfunction(L,-1)) {
                    lua_pushvalue(L,1);
                    lua_insert(L,-2);
                    lua_pushcclosure(L,bound_method,2);
                    return 1;
                }
                lua_pop(L,2);
            }
        }
        if (!std::ranges::contains(methods,key) || (s && !enabled(*s,key))) return 0;
        lua_pushvalue(L,1); lua_pushvalue(L,2);
        lua_pushcclosure(L,operation,2);
        return 1;
    }
    void init_bridge_hooks(const std::shared_ptr<State>& root, Reporter rep) {
        std::weak_ptr<State> weak = root;
        auto* L = root->lua->lua_state();
        StackGuard guard(L);
        if (!stack::push_metatable(L,stack::type_tag<NodeRef>())) {
            lua_newtable(L);
            lua_pushcfunction(L,node_index); lua_setfield(L,-2,"__index");
            lua_pushboolean(L,false); lua_setfield(L,-2,"__metatable");
            lua_pushcfunction(L,[](lua_State* vm) {
                static_cast<stack::UserdataBox<NodeRef>*>(lua_touserdata(vm,1))->destroy();
                return 0;
            }); lua_setfield(L,-2,"__gc");
            lua_pushcfunction(L,[](lua_State* vm) {
                auto* a = stack::try_get_userdata<NodeRef>(vm,1);
                auto* b = stack::try_get_userdata<NodeRef>(vm,2);
                lua_pushboolean(vm,a && b && a->attachment == b->attachment && a->entity == b->entity &&
                    !a->bridge.owner_before(b->bridge) && !b->bridge.owner_before(a->bridge));
                return 1;
            }); lua_setfield(L,-2,"__eq");
            lua_pushlightuserdata(L,const_cast<void*>(stack::type_tag<NodeRef>()));
            lua_pushvalue(L,-2);
            lua_rawset(L,LUA_REGISTRYINDEX);
        }
        root->node_mt = Table::from_stack(L,-1);
        (void)rep;
        auto script = [weak](Context&, const Context::TagCreateInfo& info) {
            auto arg = info.positional();
            if (!arg) arg = info.property("code");
            if (!arg) return Context::TagCreateResult{};
            auto run = [weak, code = arg.to<std::string>(info.rep), rep = info.rep] {
                if (auto s = weak.lock(); s && s->lua && !code.empty())
                    (void)s->lua->exec<void>(code, "inline.aui.lua", rep);
            };
            if (info.tag == "ScriptNow") {
                run();
                return Context::TagCreateResult{};
            }
            return Context::TagCreateResult{.on_ready = std::move(run)};
        };
        root->ctx->register_tag("Script", script);
        root->ctx->register_tag("ScriptNow", std::move(script));
        root->ctx->set_event_fallback([weak](View action, UIHandle self, const ui::Event& ev) {
            auto s = weak.lock();
            if (!s || !s->live() || !s->lua || !s->lua->valid() || action.empty()) return ui::EventResult::Pass;

            // Keep a local reference in case the callback detaches the bridge.
            Function fn;
            if (auto it = s->compiled_actions.find(action); it != s->compiled_actions.end()) {
                fn = it->second;
            } else {
                constexpr View chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_0123456789";
                if ((action.front() < '0' || action.front() > '9') && action.find_first_not_of(chars) == View::npos) {
                    if (auto global = s->lua->get<Function>(action)) fn = std::move(*global);
                }
                if (!fn.valid()) {
                    auto wrapped = std::format("return function(self,ev)\n{}\nend", action);
                    auto compiled = s->lua->exec<Function>(wrapped, "aui:action", s->rep);
                    if (!compiled || !s->live()) return ui::EventResult::Pass;
                    fn = std::move(*compiled);
                    if (s->compiled_actions.size() >= 256) s->compiled_actions.erase(s->compiled_actions.begin());
                    s->compiled_actions.emplace(std::string(action), fn);
                }
            }
            return invoke_hook(s,std::move(fn),self,ev);
        });
    }

    void apply_system_libraries(const std::shared_ptr<State>& root, SystemLibraryOptions opts, Reporter rep) {
        root->opts = opts;
        const bool any = opts.dom || opts.vars || opts.events || opts.theme || opts.animation;
        if (!any) {
            if (root->ui_table) {
                root->lua->set("ui", nullptr, rep);
                root->ui_table.reset();
            }
            return;
        }

        std::weak_ptr<State> weak = root;
        const bool created = !root->ui_table;
        if (created) root->ui_table = root->lua->create_table(0, 13);
        auto& api = *root->ui_table;
        auto* L = root->lua->lua_state();
        StackGuard guard(L);
        api.push();
        for (auto name : methods) {
            if (name == "on") continue;
            if (enabled(*root,name) && (opts.dom || name == "animate" || name == "off") &&
                stack::push_owned_userdata<NodeRef>(L,NodeRef{weak,root->attachment,{}})) {
                lua_pushlstring(L,name.data(),name.size());
                lua_pushcclosure(L,operation,2);
            } else lua_pushnil(L);
            lua_setfield(L,-2,name.data());
        }

        if (opts.dom) {
            // Single-quoted DSL strings are raw. Return a complete double-quoted literal.
            api.set_function("escape", [](View text) {
                std::string literal = "\"";
                for (char c : text) {
                    switch (c) {
                        case '"': case '\\': literal += '\\'; literal += c; break;
                        case '\n': literal += "\\n"; break;
                        case '\r': literal += "\\r"; break;
                        default: literal += c;
                    }
                }
                literal += '"';
                return literal;
            }, rep);
        } else if (!created) {
            api.set("escape", nullptr, rep);
        }

        if (opts.vars) {
            api.set_function("set_var", [weak](View name, std::string value) {
                if (auto s = weak.lock(); s && s->live() && s->opts.vars) s->ctx->set_var(name, std::move(value));
            }, rep);
            api.set_function("var", [weak](View name) {
                auto s = weak.lock();
                return s && s->live() && s->opts.vars ? std::string(s->ctx->var(name)) : std::string{};
            }, rep);
            api.set_function("watch", [weak](View name, Function fn) {
                auto s = weak.lock();
                if (!s || !s->live() || !s->opts.vars) return;
                s->ctx->watch_var(name, [slot = State::bind(s, name, std::move(fn))](View value) {
                    State::invoke(slot, &value);
                });
            }, rep);
        } else if (!created) {
            for (View key : {"set_var", "var", "watch"}) api.set(key, nullptr, rep);
        }

        if (opts.events) {
            api.set_function("on", [weak](View name, Function fn) {
                auto s = weak.lock();
                if (!s || !s->live() || !s->opts.events) return;
                s->ctx->bind_action(name, [slot = State::bind(s, name, std::move(fn))](ui::UINode*) {
                    State::invoke(slot);
                });
            }, rep);
        } else if (!created) {
            api.set("on", nullptr, rep);
        }

        if (opts.theme) {
            api.set_function("set_theme", [weak](View name) {
                if (auto s = weak.lock(); s && s->live() && s->opts.theme) s->ctx->set_style_theme(name);
            }, rep);
            api.set_function("theme", [weak] {
                auto s = weak.lock();
                return s && s->live() && s->opts.theme ? std::string(s->ctx->style_theme()) : std::string{};
            }, rep);
        } else if (!created) {
            api.set("set_theme", nullptr, rep);
            api.set("theme", nullptr, rep);
        }

        if (created) root->lua->set("ui", api, rep);
    }
} // namespace

struct Bridge::Impl {
    std::shared_ptr<State> state;
};

Bridge::Bridge() = default;
Bridge::~Bridge() noexcept { detach(); }
Bridge::Bridge(Bridge&&) noexcept = default;
Bridge& Bridge::operator=(Bridge&& other) noexcept {
    if (this != &other) {
        detach();
        m_impl = std::move(other.m_impl);
    }
    return *this;
}

bool Bridge::attach(Context& ctx, alib0::lua::State* external_state, Reporter rep) {
    detach();
    auto s = std::make_shared<State>();
    s->ctx = &ctx;
    s->lifetime = ctx.lifetime();
    if (!external_state) s->owned_state = std::make_unique<alib0::lua::State>(alib0::lua::Lib::Safe);
    s->lua = external_state ? external_state : s->owned_state.get();
    if (!s->lua->valid()) {
        rep.report(alib0::ErrorLua::InvalidArgument, "Cannot attach an invalid Lua state");
        return false;
    }
    s->rep = rep;
    init_bridge_hooks(s, rep);
    m_impl = std::make_unique<Impl>();
    m_impl->state = std::move(s);
    return true;
}

void Bridge::detach() noexcept {
    if (!m_impl) return;
    auto s = std::move(m_impl->state);
    m_impl.reset();
    s->attachment = 0;
    if (s->live()) for (auto& [id,entry] : s->hooks) entry.first.off(id);
    s->hooks.clear();
    s->callbacks.clear();
    s->node_tables.clear();
    s->compiled_actions.clear();
    s->node_mt.reset();
    s->ui_table.reset();
    s->ctx = nullptr;
    s->lua = nullptr;
    // In-flight calls keep the VM alive until their Lua stack guards unwind.
}

bool Bridge::register_system_libraries(SystemLibraryOptions options, Reporter rep) {
    if (!valid()) {
        rep.report(alib0::ErrorLua::InvalidArgument, "Lua bridge is not attached");
        return false;
    }
    apply_system_libraries(m_impl->state, options, rep);
    return true;
}

std::optional<Table> Bridge::ensure_node_table(View id, Reporter rep) {
    if (!valid()) return std::nullopt;
    return m_impl->state->ensure_node_table(id, rep);
}

void Bridge::set_reporter(Reporter rep) noexcept {
    if (m_impl) m_impl->state->rep = rep;
}

bool Bridge::valid() const noexcept {
    return m_impl && m_impl->state->live() && m_impl->state->lua && m_impl->state->lua->valid();
}

alib0::lua::State* Bridge::state() noexcept {
    return m_impl ? m_impl->state->lua : nullptr;
}

bool Bridge::exec(View code, View chunk_name, Reporter rep) {
    if (!valid()) {
        rep.report(alib0::ErrorLua::InvalidArgument, "Lua bridge is not attached ({})", chunk_name);
        return false;
    }
    auto s = m_impl->state;
    return s->lua->exec<void>(code, chunk_name, rep);
}

bool Bridge::exec(alib0::IOContext& io, View chunk_name, Reporter rep) {
    auto text = io.read_all_text(rep);
    return text && exec(*text, chunk_name, rep);
}
} // namespace aui0::lua

#include <aui0/lua.h>

#include <format>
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
        alib0::lua::State* lua {};
        std::unique_ptr<alib0::lua::State> owned_state;
        Reporter rep { Reporter::silent() };
        std::vector<std::shared_ptr<CallbackSlot>> callbacks;
        Index<Table> node_tables;
        Index<Function> compiled_actions;
        std::optional<Table> node_mt;
        std::optional<Table> node_proto;
        std::optional<Table> ui_table;

        std::optional<Table> ensure_node_table(View id, Reporter reporter) {
            if (!lua || !node_mt || id.empty()) return std::nullopt;
            if (auto it = node_tables.find(id); it != node_tables.end()) return it->second;
            auto table = lua->create_table(0, 2);
            table.set("_id", id, reporter);
            auto* L = table.lua_state();
            alib0::lua::StackGuard guard(L);
            table.push();
            node_mt->push();
            lua_setmetatable(L, -2);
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
            if (!root || !root->ctx) return;
            (void)slot->fn.call<void>(root->rep, value ? *value : View(slot->name));
        }
    };

    std::string node_id(Table self) {
        return self.get_or<std::string>("_id", {});
    }

    // Expose the same operation as ui.method(id, ...) and node:method(...).
    template<class... Args, class Fn>
    void bind_node(const Table& api, const Table& proto, View name, Fn fn, Reporter rep) {
        api.set_function(name, fn, rep);
        proto.set_function(name, [fn = std::move(fn)](Table self, Args... args) {
            return fn(node_id(std::move(self)), std::move(args)...);
        }, rep);
    }

    void clear_node(const Table& api, const Table& proto, View name, Reporter rep) {
        api.set(name, nullptr, rep);
        proto.set(name, nullptr, rep);
    }

    void init_bridge_hooks(const std::shared_ptr<State>& root, Reporter rep) {
        std::weak_ptr<State> weak = root;
        root->node_proto = root->lua->create_table(0, 7);
        root->node_proto->set_function("id", &node_id, rep);
        root->node_mt = root->lua->create_table(0, 1);
        root->node_mt->set("__index", *root->node_proto, rep);
        root->ctx->register_tag("Script", [weak](Context&, const Context::TagCreateInfo& info) {
            if (auto s = weak.lock(); s && s->lua && info.doc && info.dsl_node) {
                auto arg = info.doc->positional(*info.dsl_node, 0);
                if (!arg) arg = info.doc->property(*info.dsl_node, "code");
                if (arg) {
                    auto code = arg.to<std::string>();
                    if (!code.empty()) (void)s->lua->exec<void>(code, "inline.aui.lua", info.rep);
                }
            }
            return Context::TagCreateResult{nullptr, nullptr};
        });
        root->ctx->set_default_action([weak](View action, ui::UINode* node) {
            auto s = weak.lock();
            if (!s || !s->ctx || !s->lua || !s->lua->valid() || action.empty()) return;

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
                    auto wrapped = std::format("return function(self)\n{}\nend", action);
                    auto compiled = s->lua->exec<Function>(wrapped, "aui:action", s->rep);
                    if (!compiled || !s->ctx) return;
                    fn = std::move(*compiled);
                    s->compiled_actions.emplace(std::string(action), fn);
                }
            }
            auto self = s->ensure_node_table(s->ctx->id_of(node), s->rep);
            (void)fn.call<void>(s->rep, self);
        });
    }

    void apply_system_libraries(const std::shared_ptr<State>& root, SystemLibraryOptions opts, Reporter rep) {
        auto& proto = *root->node_proto;
        const bool any = opts.dom || opts.vars || opts.events || opts.theme || opts.animation;
        if (!any) {
            for (View key : {"set_text", "set_class", "has_class", "set_visible", "exists",
                             "mount", "replace", "clear", "remove", "animate"}) {
                proto.set(key, nullptr, rep);
            }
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

        auto resolve_container = [](Context& ctx, ui::UINode* n) -> ui::UINode* {
            if (!n) return nullptr;
            if (auto* sv = ctx.get<ui::ScrollViewState>(n); sv && sv->content) return sv->content;
            return n;
        };

        if (opts.dom) {
            api.set_function("find", [weak](View id) -> std::optional<Table> {
                auto s = weak.lock();
                if (!s || !s->ctx) return std::nullopt;
                auto* node = s->ctx->find(id);
                if (!node) return std::nullopt;
                return s->ensure_node_table(s->ctx->id_of(node), s->rep);
            }, rep);
            bind_node<std::string>(api, proto, "set_text", [weak](View id, std::string text) {
                auto s = weak.lock();
                auto* n = s && s->ctx ? s->ctx->find(id) : nullptr;
                // DSL buttons keep their label in the first child.
                if (n && !s->ctx->get<ui::Text>(n) && s->ctx->get<ui::CanClick>(n) &&
                    !n->next_layer.empty() && s->ctx->id_of(n->next_layer.front()).empty()) {
                    n = n->next_layer.front();
                }
                return n && s->ctx->set_text(n, std::move(text));
            }, rep);
            bind_node<View, bool>(api, proto, "set_class", [weak](View id, View cls, bool enabled) {
                if (auto s = weak.lock(); s && s->ctx) s->ctx->set_class(id, cls, enabled);
            }, rep);
            bind_node<View>(api, proto, "has_class", [weak](View id, View cls) {
                auto s = weak.lock();
                auto* n = s && s->ctx ? s->ctx->find(id) : nullptr;
                return n && s->ctx->has_class(n, cls);
            }, rep);
            bind_node<bool>(api, proto, "set_visible", [weak](View id, bool visible) {
                auto s = weak.lock();
                auto* n = s && s->ctx ? s->ctx->find(id) : nullptr;
                return n && s->ctx->set_visible(n, visible);
            }, rep);
            bind_node(api, proto, "exists", [weak](View id) {
                auto s = weak.lock();
                return s && s->ctx && s->ctx->find(id) != nullptr;
            }, rep);
            bind_node<std::string>(api, proto, "mount", [weak, resolve_container](View id, std::string dsl) {
                auto s = weak.lock();
                auto* n = s && s->ctx ? resolve_container(*s->ctx, s->ctx->find(id)) : nullptr;
                if (!n) return false;
                auto theme = std::string(s->ctx->style_theme());
                return s->ctx->load_text(dsl, n, theme.empty() ? View("dark") : View(theme), s->rep);
            }, rep);
            bind_node<std::string>(api, proto, "replace", [weak, resolve_container](View id, std::string dsl) {
                auto s = weak.lock();
                auto* n = s && s->ctx ? resolve_container(*s->ctx, s->ctx->find(id)) : nullptr;
                if (!n) return false;
                if (!s->ctx->clear_children(n)) return false;
                if (dsl.empty()) return true;
                auto theme = std::string(s->ctx->style_theme());
                return s->ctx->load_text(dsl, n, theme.empty() ? View("dark") : View(theme), s->rep);
            }, rep);
            bind_node(api, proto, "clear", [weak, resolve_container](View id) {
                auto s = weak.lock();
                auto* n = s && s->ctx ? resolve_container(*s->ctx, s->ctx->find(id)) : nullptr;
                return n && s->ctx->clear_children(n);
            }, rep);
            bind_node(api, proto, "remove", [weak](View id) {
                auto s = weak.lock();
                auto* n = s && s->ctx ? s->ctx->find(id) : nullptr;
                if (!n) return false;
                if (auto it = s->node_tables.find(id); it != s->node_tables.end()) s->node_tables.erase(it);
                return s->ctx->remove(n);
            }, rep);
        } else if (!created) {
            api.set("find", nullptr, rep);
            for (View key : {"set_text", "set_class", "has_class", "set_visible", "exists",
                             "mount", "replace", "clear", "remove"}) {
                clear_node(api, proto, key, rep);
            }
        }

        if (opts.vars) {
            api.set_function("set_var", [weak](View name, std::string value) {
                if (auto s = weak.lock(); s && s->ctx) s->ctx->set_var(name, std::move(value));
            }, rep);
            api.set_function("var", [weak](View name) {
                auto s = weak.lock();
                return s && s->ctx ? std::string(s->ctx->var(name)) : std::string{};
            }, rep);
            api.set_function("watch", [weak](View name, Function fn) {
                auto s = weak.lock();
                if (!s || !s->ctx) return;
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
                if (!s || !s->ctx) return;
                s->ctx->bind_action(name, [slot = State::bind(s, name, std::move(fn))](ui::UINode*) {
                    State::invoke(slot);
                });
            }, rep);
        } else if (!created) {
            api.set("on", nullptr, rep);
        }

        if (opts.theme) {
            api.set_function("set_theme", [weak](View name) {
                if (auto s = weak.lock(); s && s->ctx) s->ctx->set_style_theme(name);
            }, rep);
            api.set_function("theme", [weak] {
                auto s = weak.lock();
                return s && s->ctx ? std::string(s->ctx->style_theme()) : std::string{};
            }, rep);
        } else if (!created) {
            api.set("set_theme", nullptr, rep);
            api.set("theme", nullptr, rep);
        }

        if (opts.animation) {
            bind_node<View, float, double>(api, proto, "animate", [weak](View id, View prop, float target, double duration) {
                using P = ui::AnimProp;
                static constexpr std::pair<View, P> props[] = {
                    {"opacity", P::Opacity}, {"x", P::OffsetX}, {"y", P::OffsetY},
                    {"scale_x", P::ScaleX}, {"scale_y", P::ScaleY}, {"rotation", P::Rotation},
                    {"width", P::Width}, {"height", P::Height}
                };
                auto s = weak.lock();
                auto* n = s && s->ctx ? s->ctx->find(id) : nullptr;
                if (!n) return false;
                for (auto [key, p] : props) {
                    if (key != prop) continue;
                    ui::anim::to(*s->ctx, n, p, target, duration);
                    return true;
                }
                return false;
            }, rep);
        } else if (!created) {
            clear_node(api, proto, "animate", rep);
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
    s->callbacks.clear();
    s->node_tables.clear();
    s->compiled_actions.clear();
    s->node_mt.reset();
    s->node_proto.reset();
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
    return m_impl && m_impl->state->lua && m_impl->state->lua->valid();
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

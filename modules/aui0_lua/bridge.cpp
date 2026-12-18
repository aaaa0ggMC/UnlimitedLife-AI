#include <aui0/lua.h>

#include <string>
#include <utility>
#include <vector>

namespace aui0::lua {
namespace {
    using View = std::string_view;
    using alib0::Reporter;
    using alib0::lua::Function;
    using ui::Context;

    struct State {
        Context* ctx {};
        alib0::lua::State* lua {};
        std::unique_ptr<alib0::lua::State> owned_state;
        std::vector<std::shared_ptr<State>> callbacks;

        // Each registration gets its own weak handle, including multiple watches on one key.
        std::weak_ptr<State> owner;
        Function fn;
        std::string name;

        static std::weak_ptr<State> bind(const std::shared_ptr<State>& root, View name, Function fn) {
            auto slot = std::make_shared<State>();
            slot->owner = root;
            slot->name = name;
            slot->fn = std::move(fn);
            root->callbacks.push_back(slot);
            return slot;
        }

        static void invoke(std::weak_ptr<State> weak, const View* value = nullptr) {
            // Release the slot's Function before the VM even if Lua detaches the bridge.
            std::shared_ptr<State> root;
            auto slot = weak.lock();
            if (!slot) return;
            root = slot->owner.lock();
            if (!root || !root->ctx) return;
            (void)slot->fn.call<void>(Reporter::silent(), value ? *value : View(slot->name));
        }
    };

    void register_ui(const std::shared_ptr<State>& root, Reporter rep) {
        std::weak_ptr<State> weak = root;
        auto api = root->lua->create_table(0, 12);
        api.set_function("set_var", [weak](View name, std::string value) {
            if (auto s = weak.lock(); s && s->ctx) s->ctx->set_var(name, std::move(value));
        }, rep);
        api.set_function("var", [weak](View name) {
            auto s = weak.lock();
            return s && s->ctx ? std::string(s->ctx->var(name)) : std::string{};
        }, rep);
        api.set_function("set_text", [weak](View id, std::string text) {
            auto s = weak.lock();
            auto* n = s && s->ctx ? s->ctx->find(id) : nullptr;
            return n && s->ctx->set_text(n, std::move(text));
        }, rep);
        api.set_function("set_class", [weak](View id, View cls, bool enabled) {
            if (auto s = weak.lock(); s && s->ctx) s->ctx->set_class(id, cls, enabled);
        }, rep);
        api.set_function("has_class", [weak](View id, View cls) {
            auto s = weak.lock();
            auto* n = s && s->ctx ? s->ctx->find(id) : nullptr;
            return n && s->ctx->has_class(n, cls);
        }, rep);
        api.set_function("set_visible", [weak](View id, bool visible) {
            auto s = weak.lock();
            auto* n = s && s->ctx ? s->ctx->find(id) : nullptr;
            return n && s->ctx->set_visible(n, visible);
        }, rep);
        api.set_function("set_theme", [weak](View name) {
            if (auto s = weak.lock(); s && s->ctx) s->ctx->set_style_theme(name);
        }, rep);
        api.set_function("theme", [weak] {
            auto s = weak.lock();
            return s && s->ctx ? std::string(s->ctx->style_theme()) : std::string{};
        }, rep);
        api.set_function("exists", [weak](View id) {
            auto s = weak.lock();
            return s && s->ctx && s->ctx->find(id) != nullptr;
        }, rep);
        api.set_function("on", [weak](View name, Function fn) {
            auto s = weak.lock();
            if (!s || !s->ctx) return;
            s->ctx->bind_action(name, [slot = State::bind(s, name, std::move(fn))](ui::UINode*) {
                State::invoke(slot);
            });
        }, rep);
        api.set_function("watch", [weak](View name, Function fn) {
            auto s = weak.lock();
            if (!s || !s->ctx) return;
            s->ctx->watch_var(name, [slot = State::bind(s, name, std::move(fn))](View value) {
                State::invoke(slot, &value);
            });
        }, rep);
        api.set_function("animate", [weak](View id, View prop, float target, double duration) {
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
        root->lua->set("ui", api, rep);
        root->ctx->register_tag("Script", [weak](Context&, const Context::TagCreateInfo& info) {
            if (auto s = weak.lock(); s && s->lua && info.doc && info.dsl_node) {
                auto arg = info.doc->positional(*info.dsl_node, 0);
                if (!arg) arg = info.doc->property(*info.dsl_node, "code");
                if (arg) {
                    auto code = arg.to<std::string>();
                    if (!code.empty()) (void)s->lua->exec<void>(code, "inline.aui.lua", Reporter::silent());
                }
            }
            return Context::TagCreateResult{nullptr, nullptr};
        });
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
    register_ui(s, rep);
    m_impl = std::make_unique<Impl>();
    m_impl->state = std::move(s);
    return true;
}

void Bridge::detach() noexcept {
    if (!m_impl) return;
    auto s = std::move(m_impl->state);
    m_impl.reset();
    s->callbacks.clear();
    s->ctx = nullptr;
    s->lua = nullptr;
    // In-flight calls keep the VM alive until their Lua stack guards unwind.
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

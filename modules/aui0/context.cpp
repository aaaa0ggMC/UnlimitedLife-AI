#include <aui0/ui/context.h>
#include <aui0/ui/handle.h>
#include <aui0/ui/component.h>
#include <charconv>
#include <experimental/scope>
#include <aui0/ui/widgets.h>
#include <aui0/layout/kernel_impl.h>

#include <algorithm>
#include <cmath>
#include <ranges>
#include <set>
#include <tuple>
#include <type_traits>
#include <vector>

namespace aui0::ui {
    namespace internal {
        bool tick_animators(Context&, double);
        bool sync_scroll_views(Context&);
        void mark_dsl_override(Context&, const layout::UINode*, std::uint16_t) noexcept;
        bool data_changed(UIHandle,std::string_view);
        bool explicit_visibility(Context&,layout::UINode*,bool);
        void forget_blocks(Context&,alib0::ecs::Entity);
    }
    using alib0::ecs::Entity;
    using alib0::ecs::EntityManager;
    using alib0::ecs::EntityWrapper;
    using layout::UINode;

    UIHandle UIHandle::parent() const noexcept {
        auto* n = raw();
        auto* p = n ? n->parent : nullptr;
        if (!p || p == m_ctx->scene_root()) return {};
        auto* surface = p;
        for (auto* a = p->parent; a && a != m_ctx->scene_root(); a = a->parent) {
            if (m_ctx->content_node(a) == p) return m_ctx->handle(a);
            surface = a;
        }
        if (auto it = m_ctx->m_portals.find(surface->data.get_entity()); it != m_ctx->m_portals.end()) {
            auto owner = m_ctx->handle(it->second.owner);
            if (m_ctx->content_node(owner.raw()) == p) return owner;
        }
        return m_ctx->handle(p);
    }

    std::vector<UIHandle> UIHandle::children() const {
        std::vector<UIHandle> out;
        auto* n = raw();
        if (!n || n == m_ctx->scene_root()) return out;
        if (auto* body = m_ctx->content_node(n)) {
            out.reserve(body->next_layer.size());
            for (auto* child : body->next_layer) out.emplace_back(m_ctx, child);
        }
        return out;
    }

    void Context::set_part(UINode* n, std::string_view name) {
        if (!n) return;
        auto e = n->data.get_entity();
        if (name.empty()) m_parts.erase(e);
        else m_parts[e] = name;
    }

    std::string_view Context::part_of(const UINode* n) const noexcept {
        if (n) if (auto it = m_parts.find(n->data.get_entity()); it != m_parts.end()) return it->second;
        return {};
    }

    namespace {
        struct Selector {
            char type {};
            std::string_view name;
            explicit Selector(std::string_view s) : name(s) {
                if (s.starts_with('#') || s.starts_with('.')) { type = s.front(); name.remove_prefix(1); }
                else if (s.starts_with("[part=") && s.ends_with(']')) { type = '['; name = s.substr(6,s.size()-7); }
                if (name.find_first_of(" \t\n\r#.[]=,>+~") != name.npos) name = {};
            }
            bool matches(UIHandle h) const {
                if (name.empty()) return false;
                switch (type) {
                case '#': return h.id() == name;
                case '.': return h.has_class(name);
                case '[': return h.part_of() == name;
                default: return h.context()->tag_of(h.raw()) == name;
                }
            }
        };

        std::vector<UIHandle> search(UIHandle root, Selector sel, bool first, bool local = false) {
            std::vector<UIHandle> stack, out;
            if (!root || sel.name.empty() || root.raw() == root.context()->scene_root()) return out;
            if (sel.type == '#') {
                auto found = root.context()->handle(sel.name);
                if (!found || found == root) return out;
                auto* body = root.context()->content_node(root.raw());
                for (auto* p = found.raw()->parent; p; p = p->parent)
                    if (p == body) { out.push_back(found); break; }
                return out;
            }
            auto append = [&](UIHandle h) {
                if (auto* body = h.context()->content_node(h.raw()))
                    for (auto* child : body->next_layer | std::views::reverse) stack.emplace_back(h.context(),child);
            };
            append(root);
            while (!stack.empty()) {
                auto h = stack.back();
                stack.pop_back();
                if (sel.matches(h)) {
                    out.push_back(h);
                    if (first) break;
                }
                auto* body = h.context()->content_node(h.raw());
                if (body && body != h.raw()) {
                    auto* p = body;
                    while (p && p != h.raw()) p = p->parent;
                    if (!p) continue; // Portal content is searchable from its own surface only.
                }
                if (!local || h.context()->tag_of(h.raw()) != "Template") append(h);
            }
            return out;
        }

        using Data = alib0::Data;
        struct Segment { std::string_view key; std::ptrdiff_t index = -1; };
        bool parse_path(std::string_view path, std::vector<Segment>& out) {
            while (!path.empty()) {
                if (out.size() >= 128) return false;
                if (path.front() == '[') {
                    auto end = path.find(']');
                    if (end == path.npos || end == 1) return false;
                    std::ptrdiff_t i;
                    auto [p, ec] = std::from_chars(path.data()+1, path.data()+end, i);
                    if (ec != std::errc{} || p != path.data()+end || i < 0 || i > 65535) return false;
                    out.push_back({{}, i});
                    path.remove_prefix(end+1);
                } else {
                    auto key = path.substr(0,path.find_first_of(".["));
                    if (key.empty() || (key.front() >= '0' && key.front() <= '9') ||
                        key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != key.npos)
                        return false;
                    out.push_back({key});
                    path.remove_prefix(key.size());
                }
                if (path.empty() || path.front() == '[') continue;
                if (path.front() != '.' || path.size() == 1 || path[1] == '[') return false;
                path.remove_prefix(1);
            }
            return true;
        }

        bool write_data(UIHandle h, std::string_view path, std::optional<Data> value) {
            if (!h || h.context()->retiring(h.entity())) return false;
            std::vector<Segment> parts;
            if (!parse_path(path,parts)) return false;
            auto old = h.get_data(path);
            if (old == value) return value.has_value();
            ChangeEvent change{std::move(old),value,"data",std::string(path)};
            std::string affected;
            for (const auto& part:parts) {
                if (part.index>=0) affected+=std::format("[{}]",part.index);
                else {
                    if (!affected.empty()) affected+='.';
                    affected+=part.key;
                }
            }
            if (!parts.empty() && parts.back().index>=0 && !value) affected.resize(affected.rfind('['));
            const bool existed=h.data()!=nullptr;
            if (!parts.empty() && value && change.old) {
                // Existing leaves can be replaced without copying the document or array.
                auto* cur=h.data();
                for (auto& part:parts) cur=part.index<0 ? &(*cur)[part.key] : &(*cur)[part.index];
                *cur=std::move(*value);
                if (!internal::data_changed(h,affected)) {
                    *cur=std::move(*change.old);
                    return false;
                }
            } else {
                auto candidate = parts.empty() ? Data{} : h.get_data().value_or(Data{});
                auto* cur = &candidate;
                std::size_t budget = 65536;
                for (const auto& part : parts) {
                    const bool erase = !value && &part == &parts.back();
                    if (part.index >= 0) {
                        if (cur->is_null()) cur->set_array();
                        if (!cur->is_array()) return false;
                        if (erase) { cur->try_array()->erase(part.index); break; }
                        const auto need = std::size_t(part.index)+1;
                        if (need > cur->size()) {
                            if (auto pos=affected.find('['); pos!=affected.npos) affected.resize(pos);
                            if (need-cur->size() > budget) return false;
                            budget -= need-cur->size();
                            cur->try_array()->resize(need);
                        }
                        cur = &(*cur)[part.index];
                    } else {
                        if (!cur->is_null() && !cur->is_object()) return false;
                        if (erase) { cur->try_object()->remove(part.key); break; }
                        cur = &(*cur)[part.key];
                    }
                }
                if (value) *cur = std::move(*value);
                auto* dst = h.ensure_data();
                if (!dst) return false;
                std::swap(*dst,candidate);
                if (!internal::data_changed(h,affected)) {
                    if (existed) std::swap(*dst,candidate);
                    else h.context()->ecs().remove_component<DataComponent>(h.entity());
                    return false;
                }
                if (parts.empty() && !value && h && h.data() && h.data()->is_null())
                    h.context()->ecs().remove_component<DataComponent>(h.entity());
            }
            h.context()->emit_event(h.entity(),EventKind::Change,std::move(change));
            return true;
        }
    }

    bool internal::valid_data_path(std::string_view path) {
        std::vector<Segment> parts;
        return !path.empty() && parse_path(path,parts);
    }

    UIHandle UIHandle::part(std::string_view name) const {
        if (auto local = instance_part(name)) return *local;
        Selector sel(name);
        if (sel.type) return {};
        sel.type = '[';
        auto out = search(*this,sel,true,true);
        return out.empty() ? UIHandle{} : out.front();
    }
    UIHandle UIHandle::query(std::string_view s) const {
        auto out = search(*this,Selector(s),true);
        return out.empty() ? UIHandle{} : out.front();
    }
    std::vector<UIHandle> UIHandle::query_all(std::string_view s) const { return search(*this,Selector(s),false); }
    UIHandle UIHandle::closest(std::string_view s) const {
        Selector sel(s);
        for (auto h = *this; h; h = h.parent()) if (sel.matches(h)) return h;
        return {};
    }
    std::optional<alib0::Data> UIHandle::get_data(std::string_view path) const {
        const auto* d = data();
        std::vector<Segment> parts;
        if (!d || !parse_path(path,parts)) return {};
        for (auto part : parts) {
            if (part.index >= 0) {
                if (!d->is_array() || std::size_t(part.index) >= d->size()) return {};
                d = &(*d)[part.index];
            } else {
                if (!d->contains(part.key)) return {};
                d = &(*d)[part.key];
            }
        }
        return *d;
    }
    bool UIHandle::set_data(std::string_view path, alib0::Data value) const { return write_data(*this,path,std::move(value)); }
    bool UIHandle::erase_data(std::string_view path) const { return write_data(*this,path,{}); }

    HookId UIHandle::on(EventKind k, Hook fn) const {
        if (!fn || !valid() || m_ctx->retiring(m_entity) || std::size_t(k) >= std::size(event_descriptors)) return 0;
        auto id = ++m_ctx->m_generation;
        m_ctx->m_channels[{m_entity,k}].hooks.emplace(id,std::make_shared<Hook>(std::move(fn)));
        m_ctx->update_channel(m_entity,k);
        return id;
    }
    bool UIHandle::off(HookId id) const {
        if (!id || !valid()) return false;
        auto& channels = m_ctx->m_channels;
        for (auto it = channels.lower_bound({m_entity,{}}); it != channels.end() && it->first.first == m_entity; ++it) {
            if (!it->second.hooks.erase(id)) continue;
            m_ctx->update_channel(m_entity,it->first.second);
            return true;
        }
        return false;
    }
    void Context::update_channel(Entity e, EventKind k) {
        auto it = m_channels.find({e,k});
        if (it->second.hooks.empty() && it->second.action.empty()) {
            m_channels.erase(it);
            if (k == EventKind::Tick) m_ticks.erase(e);
            if (k == EventKind::Mount) m_mounts.erase(e);
        } else if (k == EventKind::Tick) m_ticks.try_emplace(e);
        else if (k == EventKind::Mount && resolve(e) && !resolve(e)->placed) m_mounts.insert(e);
        else if (k == EventKind::Change || k == EventKind::Submit) watch_control(e);
    }
    void Context::set_event_action(Entity e, EventKind k, std::string_view name) {
        if (name.empty() && !interested(e,k)) return;
        m_channels[{e,k}].action = name;
        update_channel(e,k);
    }
    bool Context::interested(Entity e, EventKind k) const {
        return !m_channels.empty() && m_channels.contains({e,k});
    }
    void Context::bind_event(std::string_view name, Hook fn) {
        if (fn) m_actions[std::string(name)] = std::make_shared<Hook>(std::move(fn));
        else m_actions.erase(name);
    }
    void Context::set_event_fallback(EventFallback fn) { m_fallback = std::make_shared<EventFallback>(std::move(fn)); }

    EventResult Context::invoke_action(std::string_view action, Entity e, const Event& ev) {
        if (action.empty() || !resolve(e)) return EventResult::Pass;
        if (auto a = m_actions.find(action); a != m_actions.end()) {
            auto fn = a->second;
            return (*fn)(handle(e),ev);
        }
        if (!legacy_action(action,resolve(e))) {
            if (auto fn = m_fallback; fn && *fn) return (*fn)(action,handle(e),ev);
        }
        return EventResult::Pass;
    }

    void Context::commit_mount(Entity e, std::string_view reason) {
        if (m_mounts.erase(e)) emit_event(e,EventKind::Mount,LifecycleEvent{std::string(reason)});
    }

    void Context::drain() {
        if (m_draining || m_delivering) return;
        m_draining = true;
        std::experimental::scope_exit reset([&]{ m_draining = false; });
        while (!m_deferred.empty()) {
            auto task = std::move(m_deferred.front());
            m_deferred.pop_front();
            task();
        }
    }
    bool Context::emit_event(Entity e, EventKind k, EventPayload payload, Entity target) {
        if (!interested(e,k) || std::size_t(k) >= std::size(event_descriptors) ||
            payload.index() != event_descriptors[std::size_t(k)].payload) return false;
        Event ev{k,target.is_valid() ? target : e,m_time,m_modifiers,std::move(payload)};
        if (m_delivering) {
            m_deferred.emplace_back([this,e,ev=std::move(ev)] { deliver(e,ev); });
            return false;
        }
        auto consumed = deliver(e,ev);
        drain();
        return consumed;
    }
    bool Context::deliver(Entity e, const Event& ev) {
        auto it = m_channels.find({e,ev.kind});
        if (!resolve(e) || it == m_channels.end()) return false;
        m_delivering = true;
        std::experimental::scope_exit reset([&]{ m_delivering = false; });
        auto action = it->second.action;
        std::vector<HookId> ids;
        for (auto& [id,_] : it->second.hooks) ids.push_back(id);
        const auto cancel = event_descriptors[std::size_t(ev.kind)].cancellable;
        auto safe_call = [&](auto&& call) {
            try { return call(); }
            catch (...) {
                try { m_event_reporter.report(alib0::ErrorDsl::Syntax,"UI callback failed: {}",event_descriptors[std::size_t(ev.kind)].name); }
                catch (...) {} // Notification cleanup must still run with a throwing reporter.
                return EventResult::Pass;
            }
        };
        if (!action.empty()) {
            auto result = safe_call([&] { return invoke_action(action,e,ev); });
            if (cancel && result == EventResult::Consume) return true;
        }
        for (auto id : ids) {
            if (!resolve(e)) break;
            if (!m_pending_remove.empty() && !retiring(e)) {
                bool pending = false;
                for (auto* n = resolve(e); n; n = n->parent)
                    if (m_pending_remove.contains(n->data.get_entity())) { pending = true; break; }
                if (pending) break;
            }
            it = m_channels.find({e,ev.kind});
            if (it == m_channels.end()) break;
            auto h = it->second.hooks.find(id);
            if (h == it->second.hooks.end()) continue;
            auto fn = h->second;
            if (safe_call([&]{ return (*fn)(handle(e),ev); }) == EventResult::Consume && cancel) return true;
        }
        return false;
    }

    namespace {
        struct MeasurerRef { const TextMeasurer* ptr { nullptr }; };

        layout::Size measure_fallback(const Text& t, float max_width) noexcept {
            const float cell_w = 8.f * t.scale;
            if (t.content.empty() || !std::isfinite(cell_w) || cell_w <= 0) return {};
            const float lh = std::isfinite(t.line_height) && t.line_height > 0 ? t.line_height : 1.f;
            const float line_h = cell_w * lh;
            std::size_t columns = 0, widest = 0, lines = 1, space = 0;
            for (unsigned char c : t.content) {
                if ((c & 0xc0) == 0x80) continue;
                if (c == '\n') {
                    widest = std::max(widest, columns);
                    columns = space = 0;
                    ++lines;
                    continue;
                }
                if (t.wrap && max_width > 0 && columns && (columns + 1) * cell_w > max_width) {
                    const auto split = c == ' ' ? columns : space;
                    widest = std::max(widest, split ? split : columns);
                    columns = split && split < columns ? columns - split - 1 : 0;
                    space = 0;
                    ++lines;
                    if (c == ' ') continue;
                }
                if (c == ' ') space = columns;
                ++columns;
            }
            return {std::max(widest, columns) * cell_w, lines * line_h};
        }

        double tick_interval(double seconds) noexcept {
            return std::isfinite(seconds) && seconds > 0.0 ? seconds : 0.0;
        }
    }

    Context::Context(std::pmr::memory_resource* mr)
        : m_ecs(0, 0, mr ? mr : std::pmr::get_default_resource())
        , m_layout(UIWrapper(m_ecs), mr ? mr : std::pmr::get_default_resource()) {
        if (scene_root()) {
            attach<UIRect>(scene_root());
            bind_node_callbacks(scene_root());
            m_layout.set_style(scene_root(), {.mode = layout::Mode::Stack, .align = layout::Align::Start});
            m_document = create_physical(scene_root(), {.width = layout::Length::percent(100),
                                                .height = layout::Length::percent(100)});
        }
    }

    void Context::bind_node_callbacks(UINode* node) noexcept {
        auto* b = node->data.base();
        b->on_layout_fn = [](EntityWrapper w, const layout::UIChange& c) noexcept {
            if (auto* r = w.get_raw<UIRect>()) {
                r->rect = layout::internal::enclosing(c.after_transform, {c.after.width, c.after.height});
            }
        };
        b->on_destroy_fn = [](EntityWrapper w) noexcept { w.destroy(); };
    }

    UINode* Context::create(UINode* parent, layout::Style style) {
        if (auto* link = get<internal::NativeLink>(parent); link && link->schema->measured) return nullptr;
        return !parent || parent == scene_root() || retiring(parent->data.get_entity()) ? nullptr : create_physical(parent, style);
    }

    UINode* Context::create_physical(UINode* parent, layout::Style style) {
        if (!parent) return nullptr;
        UIWrapper w(m_ecs);
        UINode* n = nullptr;
        try {
            n = m_layout.add(parent, style, w);
            if (!n) {
                w.destroy();
                return nullptr;
            }
            attach<UIRect>(n);
            bind_node_callbacks(n);
            return n;
        } catch (...) {
            if (n) m_layout.remove(n);
            w.destroy();
            throw;
        }
    }

    UINode* Context::create_text(UINode* parent, std::string content, layout::Style style, Text props) {
        auto* n = create(parent, style);
        if (!n) return nullptr;
        props.content = std::move(content);
        try {
            attach<Text>(n, std::move(props));
            attach<MeasurerRef>(n, MeasurerRef{&m_text_measurer});
        } catch (...) {
            remove(n);
            throw;
        }
        n->data.base()->measure_fn = [](EntityWrapper w, float width) noexcept {
            auto* t = w.get_raw<Text>();
            if (!t) return layout::Size{};
            auto* ref = w.get_raw<MeasurerRef>();
            if (ref && ref->ptr && ref->ptr->measure)
                return ref->ptr->measure(ref->ptr->userdata, *t, width);
            return measure_fallback(*t, width);
        };
        return n;
    }

    UINode* Context::create_panel(UINode* parent, layout::Style style, Visual visual) {
        auto* n = create(parent, style);
        if (n && visual != Visual{}) {
            try {
                attach<Visual>(n, visual);
            } catch (...) {
                remove(n);
                throw;
            }
        }
        return n;
    }

    UINode* Context::resolve(Entity entity) noexcept {
        if (!entity.is_valid() || !m_ecs.is_valid(entity)) return nullptr;
        auto* b = m_ecs.get_component_raw<BaseComponent>(entity);
        return b ? b->node : nullptr;
    }

    UINode* Context::content_node(UINode* n) noexcept {
        if (!n) return nullptr;
        if (auto* slot = get<ContentSlot>(n)) return resolve(slot->content);
        return n;
    }

    UINode* Context::text_node(UINode* n) noexcept {
        if (!n) return nullptr;
        if (auto* slot = get<TextSlot>(n)) return resolve(slot->label);
        return n;
    }

    bool Context::set_text(UINode* n, std::string content) {
        UINode* owner = n;
        n = text_node(n);
        auto* t = get<Text>(n);
        if (!t) return false;
        internal::mark_dsl_override(*this, owner, 1u << 0);
        if (n != owner) internal::mark_dsl_override(*this, n, 1u << 0);
        if (t->content == content) return true;
        t->content = std::move(content);
        return invalidate_measure(n);
    }

    bool Context::set_text_props(UINode* n, Text props) {
        n = text_node(n);
        auto* t = get<Text>(n);
        if (!t) return false;
        if (*t == props) return true;
        const bool measure = t->content != props.content || t->scale != props.scale ||
                             t->wrap != props.wrap || t->line_height != props.line_height;
        *t = std::move(props);
        return measure ? invalidate_measure(n) : invalidate_paint(n);
    }

    bool internal::Schema::decode_patch(void* draft,const Data& patch,bool initial,Reporter rep) const {
        auto* obj = patch.try_object();
        if (!obj && !(initial && patch.is_null())) {
            rep.report(alib0::ErrorDsl::Syntax,"component props must be an object");
            return false;
        }
        if (initial) for (auto& f : fields) if (f.required && (!obj || !obj->at_ptr(f.name))) {
            rep.report(alib0::ErrorDsl::MissingValue,"missing component field '{}'",f.name);
            return false;
        }
        if (obj) for (auto [key,value] : *obj) {
            auto* f = find(key);
            if (!f || !f->decode_into(draft,value,rep)) {
                rep.report(alib0::ErrorDsl::Syntax,"invalid component field '{}'",key);
                return false;
            }
        }
        return true;
    }

    UIHandle Context::create_component(UIHandle parent,std::string_view tag,const alib0::Data& obj,
                                       layout::Style style,alib0::Reporter rep) {
        auto it = m_components.find(tag);
        if (it == m_components.end()) {
            rep.report(alib0::ErrorDsl::Syntax,"unknown component '{}'",tag);
            return {};
        }
        try { return it->second->create(*this,parent,obj,style,rep); }
        catch (...) {
            rep.report(alib0::ErrorDsl::Syntax,"cannot decode component '{}'",tag);
            return {};
        }
    }

    std::optional<alib0::Data> UIHandle::get_prop(std::string_view key) const {
        auto* link = get<internal::NativeLink>();
        if (!link) return {};
        auto* f = link->schema->find(key);
        auto* p = link->schema->read(*this);
        if (!f || !p) return {};
        return f->read(p);
    }

    std::optional<alib0::Data> UIHandle::props_snapshot() const {
        auto* link = get<internal::NativeLink>();
        if (!link) return {};
        auto* p = link->schema->read(*this);
        if (!p) return {};
        alib0::Data out;
        auto& obj = out.set_object();
        for (auto& f : link->schema->fields) obj[f.name] = f.read(p);
        return out;
    }

    bool UIHandle::set_prop(std::string_view key,const alib0::Data& value,alib0::Reporter rep) const {
        if (auto* link = get<internal::NativeLink>())
            if (auto* f = link->schema->find(key)) return link->schema->patch(*this,f,value,rep);
        rep.report(alib0::ErrorDsl::Syntax,"unknown component field '{}'",key);
        return false;
    }

    bool UIHandle::set_props(const alib0::Data& patch,alib0::Reporter rep) const {
        auto* link = get<internal::NativeLink>();
        return link && link->schema->patch(*this,nullptr,patch,rep);
    }

    Visual internal::NativeLink::compose() const noexcept {
        if (override_visual) return *override_visual;
        Visual result = base;
        if (owns.background) result.background = painted.background;
        if (owns.border) result.border = painted.border;
        if (owns.border_width) result.border_width = painted.border_width;
        if (owns.radius) result.radius = painted.radius;
        if (owns.background_to) result.background_to = painted.background_to;
        if (owns.gradient_angle_deg) result.gradient_angle_deg = painted.gradient_angle_deg;
        if (owns.shadow) result.shadow = painted.shadow;
        return result;
    }

    void internal::NativeLink::publish(UIHandle h,PaintOutput& out) noexcept {
        painted = out.visual;
        const Visual defaults{};
        owns.background |= out.owns.background || painted.background != defaults.background;
        owns.border |= out.owns.border || painted.border != defaults.border;
        owns.border_width |= out.owns.border_width || painted.border_width != defaults.border_width;
        owns.radius |= out.owns.radius || painted.radius != defaults.radius;
        owns.background_to |= out.owns.background_to || painted.background_to != defaults.background_to;
        owns.gradient_angle_deg |= out.owns.gradient_angle_deg || painted.gradient_angle_deg != defaults.gradient_angle_deg;
        owns.shadow |= out.owns.shadow || painted.shadow != defaults.shadow;
        *h.get<Visual>() = compose();
        h.get<VectorCanvas>()->commands.swap(out.canvas.commands);
    }

    bool Context::set_visual(UINode* n, Visual visual) {
        if (!n) return false;
        if (auto* link = get<internal::NativeLink>(n)) link->override_visual = visual;
        if (auto* v = get<Visual>(n)) {
            if (*v == visual) return true;
            *v = visual;
        } else {
            attach<Visual>(n, visual);
        }
        return invalidate_paint(n);
    }

    UINode* Context::create_overlay(UINode* owner, OverlaySpec spec, layout::Style style) {
        if (!owner || owner == scene_root() || resolve(owner->data.get_entity()) != owner ||
            (spec.anchor && !resolve(spec.anchor))) return nullptr;
        style.hidden = true;
        style.z_order = 0;
        if (spec.side == OverlaySide::Viewport) {
            style.width = style.height = layout::Length::percent(100);
            style.x = style.y = 0;
        }
        auto* surface = create_physical(scene_root(), style);
        if (!surface) return nullptr;
        const auto e = surface->data.get_entity(), id = owner->data.get_entity();
        try {
            m_portals.emplace(e, Portal{spec, id});
            m_links.emplace(id, e);
            if (spec.anchor && spec.anchor != id) m_links.emplace(spec.anchor, e);
        } catch (...) {
            unlink_portal(e);
            m_layout.remove(surface);
            throw;
        }
        return surface;
    }

    void Context::unlink_portal(Entity e) {
        auto it = m_portals.find(e);
        if (it == m_portals.end()) return;
        for (auto key : {it->second.owner, it->second.spec.anchor}) {
            auto [pos, end] = m_links.equal_range(key);
            while (pos != end) {
                if (pos->second == e) pos = m_links.erase(pos);
                else ++pos;
            }
        }
        m_portals.erase(it);
    }

    void Context::refresh_scope() noexcept {
        m_scope = 0;
        for (const auto& [e, p] : m_portals)
            if (p.open && p.spec.kind == OverlayKind::Modal) m_scope = std::max(m_scope, p.scope);
    }

    bool Context::overlay_open(Entity e) const noexcept {
        auto it = m_portals.find(e);
        return it != m_portals.end() && it->second.open;
    }

    void Context::set_overlay_on_close(Entity e, OverlayCloseCallback cb) noexcept {
        if (auto it = m_portals.find(e); it != m_portals.end()) it->second.close = cb;
    }

    bool Context::reorder(UINode* n, const Portal& p) {
        auto key = [](const Portal& v) {
            const int band = v.spec.kind == OverlayKind::Modal ? -1 : static_cast<int>(v.spec.kind);
            return std::tuple{v.scope, band, v.spec.z_order, v.serial};
        };
        // reparent 的插入点基于删除前的下标；关闭的表面不影响可见顺序。
        const auto& layers = scene_root()->next_layer;
        std::size_t dst = 1, src = layers.size(), end = layers.size();
        for (std::size_t i = 1; i < layers.size(); ++i) {
            if (layers[i] == n) { src = i; continue; }
            auto it = m_portals.find(layers[i]->data.get_entity());
            if (it == m_portals.end() || !it->second.open) continue;
            if (key(it->second) > key(p)) end = std::min(end, i);
            else dst = i + 1;
        }
        if (dst <= src && src < end) return true;
        return m_layout.reparent(n, scene_root(), dst);
    }

    bool Context::set_overlay_z(Entity e, std::int32_t z) {
        auto it = m_portals.find(e);
        if (it == m_portals.end()) return false;
        auto next = it->second;
        if (next.spec.z_order == z) return true;
        next.spec.z_order = z;
        if (next.open && !reorder(resolve(e), next)) return false;
        it->second = next;
        return true;
    }

    bool Context::set_overlay_open(Entity e, bool open, CloseReason reason) {
        auto it = m_portals.find(e);
        auto* n = resolve(e);
        if (!n || it == m_portals.end()) return false;
        auto p = it->second;
        if (p.open == open) return true;
        const bool modal = p.spec.kind == OverlayKind::Modal;
        p.open = open;
        if (open) {
            auto style = n->style;
            style.hidden = false;
            // Surface 的逻辑宿主永久隐藏；其父容器决定可交互域。
            auto* owner = resolve(p.owner);
            if (owner && p.spec.kind == OverlayKind::Surface && content_node(owner) == n)
                owner = owner->parent;
            if (!modal && (!interactive(owner) || (p.spec.anchor && !interactive(resolve(p.spec.anchor)))))
                return false;
            p.serial = ++m_serial;
            p.scope = modal ? p.serial : m_scope;
            p.restore = m_focused;
            if (!m_layout.reserve_pending(2) || !reorder(n, p) || !m_layout.set_style(n, style)) return false;
            it->second = p;
            if (modal) {
                m_scope = p.scope;
                clear_capture();
                if (overlay_open(e)) set_focus(e);
            }
            return true;
        }

        // 一次提交整个模态域；回调可能销毁宿主，因此只保留带版本的快照。
        std::vector<std::pair<Entity, Portal>> closing;
        if (modal) {
            for (const auto& [id, child] : m_portals)
                if (child.open && child.scope == p.scope && id != e) closing.emplace_back(id, child);
        }
        closing.emplace_back(e, p);
        if (!m_layout.reserve_pending(closing.size())) return false;
        const bool restore = modal && m_scope == p.scope;
        for (const auto& [id, old] : closing) {
            auto* surface = resolve(id);
            auto hidden = surface->style;
            hidden.hidden = true;
            m_layout.set_style(surface, hidden);
            m_portals.at(id).open = false;
        }
        if (modal) refresh_scope();
        if (m_pressed && !interactive(resolve(m_pressed))) m_pressed = {};
        if (m_captured && !interactive(resolve(m_captured))) clear_capture();
        if (m_focused && !interactive(resolve(m_focused))) clear_focus();
        if (restore && !m_focused && interactive(resolve(p.restore))) set_focus(p.restore);
        for (const auto& [id, old] : closing) {
            if (old.close && resolve(old.owner) && resolve(id) && !overlay_open(id))
                old.close(*this, old.owner, id, id == e ? reason : CloseReason::ScopeExit);
        }
        return true;
    }

    void Context::forget_node(NodeId e) noexcept {
        internal::forget_blocks(*this,e);
        m_parts.erase(e);
        m_mounts.erase(e);
        m_watched.erase(e);
        m_ticks.erase(e);
        auto it = m_channels.lower_bound({e,{}});
        while (it != m_channels.end() && it->first.first == e) it = m_channels.erase(it);
    }

    void Context::discard_stage(UINode* stage) noexcept {
        // No traversal allocation, lifecycle notifications or portal close callbacks.
        // The hidden parent was never placed. Layout destroys children in postorder.
        auto* n = stage;
        for (;;) {
            forget_node(n->data.get_entity());
            if (!n->next_layer.empty()) {
                n=n->next_layer.front();
                continue;
            }
            while (n!=stage && n->parent->next_layer.back()==n) n=n->parent;
            if (n==stage) break;
            auto& siblings=n->parent->next_layer;
            n=*std::next(std::ranges::find(siblings,n));
        }
        (void)m_layout.remove(stage);
    }

    bool Context::remove_forest(std::span<UINode* const> roots) {
        std::vector<UINode*> stack(roots.begin(), roots.end()), portals, hosts;
        for (auto* n : roots) {
            if (!n || n == root() || n == scene_root() || resolve(n->data.get_entity()) != n) return false;
            if (n->parent != scene_root()) hosts.push_back(n);
        }
        if (m_delivering || !m_retiring.empty()) {
            for (auto* n : roots) {
                auto id = n->data.get_entity();
                if (!retiring(id) && m_pending_remove.insert(id).second)
                    m_deferred.emplace_back([this,id] {
                        m_pending_remove.erase(id);
                        if (auto* node = resolve(id)) remove(node);
                    });
            }
            return true;
        }
        std::set<Entity> doomed;
        while (!stack.empty()) {
            auto* n = stack.back();
            stack.pop_back();
            if (!n || n == root() || n == scene_root()) return false;
            const auto e = n->data.get_entity();
            if (!doomed.insert(e).second) continue;
            if (m_portals.contains(e)) portals.push_back(n);
            stack.insert(stack.end(), n->next_layer.begin(), n->next_layer.end());
            auto [it, end] = m_links.equal_range(e);
            for (; it != end; ++it) stack.push_back(resolve(it->second));
        }
        // 宿主被移入其自有浮层时，不能再单独删除已包含在浮层中的根。
        if (!portals.empty()) std::erase_if(hosts, [&](UINode* n) {
            return doomed.contains(n->parent->data.get_entity());
        });
        std::vector<std::pair<Entity, Portal>> orphaned;
        for (auto* surface : portals) {
            auto id = surface->data.get_entity();
            const auto& p = m_portals.at(id);
            if (p.open && p.close && !doomed.contains(p.owner)) orphaned.emplace_back(id, p);
        }
        if (!m_layout.reserve_pending(portals.size() + hosts.size())) return false;
        m_retiring = doomed;
        const auto draining = std::exchange(m_draining,true);
        if (doomed.contains(m_captured)) {
            auto captured = std::exchange(m_captured,{});
            emit_event(captured,EventKind::Drag,DragEvent{{},false,true,true});
        }
        if (doomed.contains(m_focused)) {
            auto focused = std::exchange(m_focused,{});
            emit_event(focused,EventKind::Blur,RelatedEvent{});
        }
        const auto hover = m_hover_chain;
        for (auto id : hover | std::views::reverse)
            if (doomed.contains(id)) emit_event(id,EventKind::Leave,RelatedEvent{});
        for (auto e : doomed) {
            if (interested(e,EventKind::Unmount)) emit_event(e,EventKind::Unmount,LifecycleEvent{"remove"});
            forget_node(e);
        }
        if (doomed.contains(m_pressed)) m_pressed = {};
        std::erase_if(m_hover_chain, [&](Entity e) { return doomed.contains(e); });
        m_hovered = m_hover_chain.empty() ? Entity{} : m_hover_chain.back();
        for (auto* n : portals) unlink_portal(n->data.get_entity());
        if (!portals.empty()) refresh_scope();
        for (auto* n : portals | std::views::reverse) m_layout.remove(n);
        for (auto* n : hosts | std::views::reverse) m_layout.remove(n);
        m_retiring.clear();
        m_draining = draining;
        for (const auto& [id, p] : orphaned)
            if (resolve(p.owner)) p.close(*this, p.owner, id, CloseReason::OwnerGone);
        drain();
        return true;
    }

    bool Context::remove(UINode* n) { return remove_forest({&n, 1}); }
    bool Context::clear_physical_children(UINode* n) {
        if (!n || n == scene_root()) return false;
        auto id=n->data.get_entity();
        if (!remove_forest(n->next_layer)) return false;
        internal::forget_blocks(*this,id);
        return true;
    }
    bool Context::clear_children(UINode* n) {
        return clear_physical_children(content_node(n));
    }
    bool Context::reparent(UINode* n, UINode* parent, std::size_t index) {
        if (auto* link = get<internal::NativeLink>(parent); link && link->schema->measured) return false;
        if (n && parent && (retiring(n->data.get_entity()) || retiring(parent->data.get_entity()))) return false;
        if (n && parent && m_delivering) {
            m_deferred.emplace_back([this,e=n->data.get_entity(),p=parent->data.get_entity(),index] {
                reparent(resolve(e),resolve(p),index);
            });
            return true;
        }
        return n && parent && parent != scene_root() && n != scene_root() && n->parent != scene_root() &&
               m_layout.reparent(n, parent, index);
    }
    bool Context::set_style(UINode* n, layout::Style s) {
        if (!n || n == scene_root()) return false;
        if (!s.hidden && n->style.hidden) {
            auto* content = content_node(n);
            if (get<DialogState>(n) || (content && content != n && content->parent == scene_root() && content != root()))
                s.hidden = true;
        }
        if (n == root()) {
            if (s.width == layout::Length{}) s.width = layout::Length::percent(100);
            if (s.height == layout::Length{}) s.height = layout::Length::percent(100);
        }
        if (n->parent == scene_root()) {
            s.z_order = 0;
            if (n != root()) s.hidden = !overlay_open(n->data.get_entity());
        }
        if (m_dsl) {
            const auto& old = n->style;
            std::uint16_t mask = 0;
            if (old.hidden != s.hidden) mask |= 1u << 1;
            if (old.width.unit != s.width.unit || old.width.value != s.width.value) mask |= 1u << 2;
            if (old.height.unit != s.height.unit || old.height.value != s.height.value) mask |= 1u << 3;
            if (old.opacity != s.opacity) mask |= 1u << 4;
            if (old.x != s.x) mask |= 1u << 5;
            if (old.y != s.y) mask |= 1u << 6;
            if (old.scale.x != s.scale.x || old.scale.y != s.scale.y) mask |= 1u << 7;
            if (old.rotation != s.rotation) mask |= 1u << 8;
            if (mask) internal::mark_dsl_override(*this, n, mask);
        }
        return m_layout.set_style(n, s);
    }
    bool Context::invalidate_paint(UINode* n) { return n && m_layout.invalidate_paint(n); }
    bool Context::invalidate_rect(UINode* n, layout::Rect local_rect) {
        return m_layout.invalidate_rect(n, local_rect);
    }

    void Context::set_text_measurer(TextMeasurer measurer) {
        m_text_measurer = measurer;
        for (auto [e, text] : m_ecs.view<Text>()) {
            if (!m_ecs.is_valid(e)) continue;
            if (auto* b = m_ecs.get_component_raw<BaseComponent>(e); b && b->node)
                m_layout.invalidate_measure(b->node);
        }
    }

    bool Context::invalidate_measure(UINode* n) { return n && m_layout.invalidate_measure(n); }
    bool Context::open_popup_at(Entity id, layout::Point point) {
        auto it = m_portals.find(id);
        if (it == m_portals.end() || it->second.spec.kind != OverlayKind::Popup) return false;
        it->second.point = point;
        return set_overlay_open(id, true);
    }

    bool Context::position_overlays(layout::Size viewport) {
        if (viewport.width <= 0.f || viewport.height <= 0.f) return false;
        bool changed = false;
        std::vector<Entity> hidden;
        for (const auto& [id, p] : m_portals) {
            if (!p.open) continue;
            const auto& spec = p.spec;
            layout::Rect a{0, 0, viewport.width, viewport.height};
            float anchor_width = a.width;
            if (spec.anchor) {
                auto* anchor = resolve(spec.anchor);
                auto bounds = m_layout.bounds(anchor);
                if (!bounds || !is_visible(anchor) || !anchor->world_opacity) {
                    hidden.push_back(id);
                    continue;
                }
                anchor_width = bounds->width;
                a = layout::internal::intersect(*bounds, anchor->clip);
                if (a.empty()) {
                    hidden.push_back(id);
                    continue;
                }
            }
            if (p.point) a = {p.point->x, p.point->y, 0, 0};
            if (spec.side == OverlaySide::Viewport) continue;
            auto* n = resolve(id);
            auto style = n->style;
            const float inset = std::max(0.f, spec.inset);
            const float max_vw = std::max(0.f, viewport.width - inset * 2.f);
            const float max_vh = std::max(0.f, viewport.height - inset * 2.f);
            if (spec.match_anchor_width) style.width = layout::Length::px(std::min(anchor_width, max_vw));
            style.max.width = max_vw;
            const float w = std::min(spec.match_anchor_width ? anchor_width : n->box.width, max_vw);
            float h = n->box.height;
            float x = a.x + (a.width - w) / 2, y = a.y + (a.height - h) / 2;
            float cap_h = max_vh;
            if (spec.side != OverlaySide::Center) {
                bool above = spec.side == OverlaySide::AboveCenter;
                if (!above) x = a.x;
                const float top = std::max(0.f, a.y - spec.gap - inset);
                const float bottom = std::max(0.f, viewport.height - inset - a.y - a.height - spec.gap);
                if (spec.flip && (above ? top : bottom) < h) above = top > bottom;
                const float side_h = above ? top : bottom;
                if (side_h >= 40.f) cap_h = std::min(max_vh, side_h);
                h = std::min(h, cap_h);
                y = above ? a.y - spec.gap - h : a.y + a.height + spec.gap;
            } else {
                h = std::min(h, cap_h);
            }
            style.max.height = cap_h;
            const auto clamp_axis = [inset](float pos, float room) {
                const float edge = std::min(inset, std::max(0.f, room * .5f));
                return std::clamp(pos, edge, std::max(edge, room - edge));
            };
            style.x = clamp_axis(x, viewport.width - w) - style.margin.left;
            style.y = clamp_axis(y, viewport.height - h) - style.margin.top;
            if (style != n->style) changed |= m_layout.set_style(n, style);
        }
        for (auto id : hidden) changed |= set_overlay_open(id, false, CloseReason::AnchorHidden);
        return changed;
    }

    bool Context::update(layout::Size viewport, bool discard) {
        if (!m_mounts.empty()) {
            std::vector<Entity> pending(m_mounts.begin(),m_mounts.end());
            for (auto e : pending) commit_mount(e,"create");
        }
        for (unsigned pass = 0; pass < 8; ++pass) {
            if (!m_layout.update(viewport, discard)) return false;
            if (pass == 7) break;
            if (!internal::sync_scroll_views(*this) && !position_overlays(viewport)) break;
            const auto prev = m_layout.damage();
            m_damage.assign(prev.begin(), prev.end());
            for (auto r : m_damage) m_layout.invalidate_screen_rect(r);
        }
        if (!m_captured && m_last_pointer) (void)dispatch_pointer_move(*m_last_pointer);
        return true;
    }
    bool Context::active_layer(const UINode* n) const noexcept {
        if (n == root()) return !modal_active();
        auto it = m_portals.find(n->data.get_entity());
        return it != m_portals.end() && it->second.open && it->second.scope == m_scope &&
               it->second.spec.kind != OverlayKind::Tooltip;
    }

    bool Context::interactive(const UINode* n) const noexcept {
        for (; n; n = n->parent) {
            if (n->style.hidden) return false;
            if (n->parent == scene_root()) return active_layer(n);
        }
        return false;
    }

    UINode* Context::hit_test(layout::Point p, bool (*accept)(const UINode&) noexcept) const {
        return m_layout.hit_test_if(p,
            [this](const UINode& n) { return n.parent != scene_root() || active_layer(&n); },
            [this, accept](const UINode& n) { return &n != scene_root() && (!accept || accept(n)); });
    }

    bool Context::dismiss(CloseReason reason, const UINode* hit) {
        for (auto* n : scene_root()->next_layer | std::views::reverse) {
            const auto id = n->data.get_entity();
            auto it = m_portals.find(id);
            if (it == m_portals.end() || !active_layer(n)) continue;
            const auto spec = it->second.spec;
            if (reason == CloseReason::Escape) {
                if (!spec.escape || (spec.kind != OverlayKind::Modal && spec.kind != OverlayKind::Popup)) continue;
            } else {
                if (spec.kind != OverlayKind::Popup || !spec.light_dismiss) continue;
                for (auto* at = hit; at; at = at->parent)
                    if (at == n || at->data.get_entity() == spec.anchor) return false;
            }
            return set_overlay_open(id, false, reason);
        }
        return false;
    }

    namespace {
        // 回调可删除实体、移动组件或替换自身，调用后必须重新查找槽位。
        template<class C, class F, class... Args>
        bool invoke_handler(EntityManager& em, Entity e, C& component, F C::*slot, Args... args) {
            auto fn = std::move(component.*slot);
            if (!fn) return false;
            auto restore = [&] {
                if (!em.is_valid(e)) return;
                if (auto* c = em.get_component_raw<C>(e); c && !(c->*slot)) c->*slot = std::move(fn);
            };
            bool keep = true;
            try {
                if constexpr (std::is_same_v<C, CanContextMenu>) fn(args...);
                else if constexpr (std::is_void_v<std::invoke_result_t<F&, Entity, Args...>>) fn(e, args...);
                else keep = fn(e, args...);
            } catch (...) {
                restore();
                throw;
            }
            restore();
            return keep;
        }

        UINode* node_of(EntityManager& em, Entity e) {
            auto* b = em.is_valid(e) ? em.get_component_raw<BaseComponent>(e) : nullptr;
            return b ? b->node : nullptr;
        }

        std::vector<Entity> route(UINode* n) {
            std::vector<Entity> path;
            for (; n; n = n->parent) path.push_back(n->data.get_entity());
            return path;
        }

        template<class C, class F, class... Args>
        bool bubble(Context& ctx, UINode* n, EventKind k, EventPayload payload, F C::*slot, Args... args) {
            auto& em = ctx.ecs();
            if (!n) return false;
            auto target = n->data.get_entity();
            for (auto e : route(n)) {
                if (!em.is_valid(e)) continue;
                auto* c = em.get_component_raw<C>(e);
                if (c && !c->enabled) continue;
                if (ctx.interested(e,k) && ctx.emit_event(e,k,payload,target)) return true;
                c = ctx.get<C>(ctx.resolve(e));
                if (c && c->enabled && invoke_handler(em, e, *c, slot, args...)) return true;
            }
            return false;
        }

        void notify_focus(EntityManager& em, Entity e, bool value) {
            if (!em.is_valid(e)) return;
            if (auto* f = em.get_component_raw<CanFocus>(e)) {
                f->focused = value;
                invoke_handler(em, e, *f, &CanFocus::on_focus, value);
            }
        }

        void end_drag(EntityManager& em, Entity e, layout::Point p) {
            if (!em.is_valid(e)) return;
            if (auto* d = em.get_component_raw<CanDrag>(e)) {
                d->dragging = false;
                invoke_handler(em, e, *d, &CanDrag::on_drag, p, false, true);
            }
        }

        void notify_hover(EntityManager& em, Entity e, bool value) {
            if (!em.is_valid(e)) return;
            if (auto* h = em.get_component_raw<CanHover>(e)) {
                h->hovered = value;
                invoke_handler(em, e, *h, &CanHover::on_hover, value);
            }
        }
    }

    TickSchedule Context::tick(double now_sec) {
        m_time = now_sec;
        std::vector<Entity> pending;
        for (auto [e, ct] : m_ecs.view<CanTick>()) pending.push_back(e);
        for (Entity e : pending) {
            if (!m_ecs.is_valid(e)) continue;
            auto* ct = m_ecs.get_component_raw<CanTick>(e);
            if (!ct) continue;
            const double interval = tick_interval(ct->interval_sec);
            if (interval > 0.0) {
                if (ct->next_due_sec <= 0.0) {
                    ct->last_tick_sec = now_sec;
                    ct->next_due_sec = now_sec + interval;
                }
                if (!(now_sec >= ct->next_due_sec)) continue;
                const double missed = std::floor((now_sec - ct->next_due_sec) / interval);
                ct->next_due_sec += (missed + 1.0) * interval;
            }
            const double dt = ct->last_tick_sec > 0.0 && now_sec >= ct->last_tick_sec
                ? now_sec - ct->last_tick_sec : interval;
            ct->last_tick_sec = now_sec;
            if (!invoke_handler(m_ecs, e, *ct, &CanTick::on_tick, dt) && m_ecs.is_valid(e))
                m_ecs.remove_component<CanTick>(e);
        }

        TickSchedule schedule;
        if (!m_ticks.empty()) {
            pending.clear();
            for (auto& [id,_] : m_ticks) pending.push_back(id);
            for (auto id : pending) {
                auto it = m_ticks.find(id);
                if (it == m_ticks.end()) continue;
                if (!is_visible(resolve(id))) { it->second.reset(); continue; }
                double dt = std::max(0.,now_sec-it->second.value_or(now_sec));
                it->second = now_sec;
                emit_event(id,EventKind::Tick,TickEvent{dt,now_sec});
            }
            schedule.wants_frame = std::ranges::any_of(m_ticks,[&](const auto& entry) {
                return is_visible(resolve(entry.first));
            });
        }
        schedule.wants_frame |= internal::tick_animators(*this, now_sec);
        for (auto [e, ct] : m_ecs.view<CanTick>()) {
            const double interval = tick_interval(ct.interval_sec);
            if (interval == 0.0) {
                schedule.wants_frame = true;
                continue;
            }
            const double due = ct.next_due_sec > 0.0 ? ct.next_due_sec : now_sec + interval;
            if (!schedule.next_deadline || due < *schedule.next_deadline) schedule.next_deadline = due;
        }
        return schedule;
    }

    bool Context::is_visible(const UINode* n) const noexcept {
        if (!n) return false;
        for (; n; n = n->parent) if (n->style.hidden) return false;
        return true;
    }

    bool Context::set_visible(UINode* n, bool visible) {
        if (!n) return false;
        if (!internal::explicit_visibility(*this,n,visible)) return true;
        if (get<DialogState>(n)) return set_dialog_open(*this, n, visible);
        if (n->parent == scene_root() && n != root()) return set_overlay_open(n->data.get_entity(), visible);
        auto s = n->style;
        if (s.hidden == !visible) return true;
        s.hidden = !visible;
        if (!set_style(n, s)) return false;
        if (!visible) {
            auto hidden = [&](Entity e) { return e.is_valid() && !is_visible(node_of(m_ecs, e)); };
            if (hidden(m_pressed)) m_pressed = Entity::null();
            if (hidden(m_captured)) clear_capture();
            if (!m_hover_chain.empty()) {
                std::size_t keep = 0;
                while (keep < m_hover_chain.size() && !hidden(m_hover_chain[keep])) ++keep;
                if (keep < m_hover_chain.size()) {
                    std::vector<Entity> leaving(m_hover_chain.begin() + static_cast<std::ptrdiff_t>(keep),
                                                m_hover_chain.end());
                    m_hover_chain.resize(keep);
                    m_hovered = m_hover_chain.empty() ? Entity::null() : m_hover_chain.back();
                    for (auto it = leaving.rbegin(); it != leaving.rend(); ++it) {
                        hover_event(*it, false, m_hovered);
                    }
                }
            }
            if (hidden(m_focused)) clear_focus();
        }
        return true;
    }

    void Context::set_focus(Entity e) {
        if (m_delivering) {
            m_deferred.emplace_back([this,e]{ if (!e || resolve(e)) set_focus(e); });
            return;
        }
        if (retiring(e)) return;
        if (!m_ecs.is_valid(e)) e = Entity::null();
        if (e == m_focused) return;
        if (e.is_valid()) {
            if (auto* f = m_ecs.get_component_raw<CanFocus>(e); f && !f->enabled) return;
            if (!interactive(resolve(e))) return;
        }
        const auto prev = std::exchange(m_focused, e);
        emit_event(prev,EventKind::Blur,RelatedEvent{e});
        notify_focus(m_ecs, prev, false);
        if (m_focused == e) emit_event(e,EventKind::Focus,RelatedEvent{prev});
        if (m_focused == e) notify_focus(m_ecs, e, true);
        if (!m_ecs.is_valid(m_focused)) m_focused = Entity::null();
    }

    void Context::clear_focus() { set_focus(Entity::null()); }

    Entity Context::focus_next(bool reverse) {
        set_focus(next_tab(m_focused, reverse));
        return m_focused;
    }

    void Context::clear_capture() {
        m_swallow_up = false;
        m_pressed = Entity::null();
        if (auto* drag = get<DragState>(resolve(m_captured))) drag->pressed = false;
        auto id = std::exchange(m_captured, Entity::null());
        emit_event(id,EventKind::Drag,DragEvent{{},false,true,true});
        end_drag(m_ecs,id,{});
    }

    EventResult Context::dispatch_pointer_down(layout::Point p) {
        clear_capture();
        m_last_pointer = p;
        auto* hit = hit_test(p);
        m_swallow_up = dismiss(CloseReason::Outside, hit);
        if (m_swallow_up) return EventResult::Consume;
        const auto path = route(hit);
        Entity target = Entity::null();
        for (auto e : path) {
            if (!m_ecs.is_valid(e)) continue;
            auto* f = m_ecs.get_component_raw<CanFocus>(e);
            auto* tab = m_ecs.get_component_raw<CanTab>(e);
            if (f ? f->enabled : (tab && tab->enabled) || interested(e,EventKind::Focus) ||
                interested(e,EventKind::Key) || interested(e,EventKind::Char)) {
                target = e;
                break;
            }
        }
        m_focus_before_press = m_focused;
        set_focus(target);
        for (auto e : path) {
            auto* d = get<CanDrag>(node_of(m_ecs, e));
            if ((d ? !d->enabled : !interested(e,EventKind::Drag)) || !interactive(resolve(e))) continue;
            m_captured = e;
            if (d) d->dragging = true;
            emit_event(e,EventKind::Drag,DragEvent{p,true,false,false});
            if (m_captured == e && (d = get<CanDrag>(resolve(e))))
                invoke_handler(m_ecs, e, *d, &CanDrag::on_drag, p, true, false);
            if (!m_ecs.is_valid(m_captured)) m_captured = Entity::null();
            return EventResult::Consume;
        }
        for (auto e : path) {
            auto* n = node_of(m_ecs, e);
            auto* c = get<CanClick>(n);
            if ((c ? !c->enabled : !interested(e,EventKind::Click)) || !interactive(n)) continue;
            m_pressed = e;
            return EventResult::Consume;
        }
        return target.is_valid() || modal_active() ? EventResult::Consume : EventResult::Pass;
    }

    EventResult Context::dispatch_pointer_up(layout::Point p) {
        m_last_pointer = p;
        if (std::exchange(m_swallow_up, false)) return EventResult::Consume;
        if (m_captured.is_valid()) {
            m_pressed = Entity::null();
            auto id = std::exchange(m_captured, Entity::null());
            emit_event(id,EventKind::Drag,DragEvent{p,false,true,false});
            end_drag(m_ecs,id,p);
            return EventResult::Consume;
        }
        const auto pressed = std::exchange(m_pressed, Entity::null());
        if (!m_ecs.is_valid(pressed)) return modal_active() ? EventResult::Consume : EventResult::Pass;
        for (auto* n = hit_test(p); n; n = n->parent) {
            if (n->data.get_entity() != pressed) continue;
            auto* c = get<CanClick>(n);
            if (c ? !c->enabled : !interested(pressed,EventKind::Click)) break;
            click_route(n,p);
            return EventResult::Consume;
        }
        return modal_active() ? EventResult::Consume : EventResult::Pass;
    }

    EventResult Context::dispatch_scroll(layout::Point p, float dx, float dy) {
        m_last_pointer = p;
        const bool blocked = modal_active();
        auto* hit = hit_test(p);
        bool visited = false;
        if (m_focused) for (auto* n = hit; n; n = n->parent)
            if (n->data.get_entity() == m_focused) { visited = true; break; }
        if (bubble(*this, hit, EventKind::Scroll, ScrollEvent{p,dx,dy}, &CanScroll::on_scroll, dx, dy)) return EventResult::Consume;
        auto* focus = resolve(m_focused);
        if (interactive(focus) && get<DragState>(focus) && !visited &&
            bubble(*this, focus, EventKind::Scroll, ScrollEvent{p,dx,dy}, &CanScroll::on_scroll, dx, dy))
            return EventResult::Consume;
        return blocked ? EventResult::Consume : EventResult::Pass;
    }

    EventResult Context::dispatch_key(Key key, Modifiers mods) {
        set_modifiers(mods);
        if (key == Key::Escape && dismiss(CloseReason::Escape)) return EventResult::Consume;
        auto* focus = resolve(m_focused);
        if (interactive(focus) && bubble(*this, focus, EventKind::Key, KeyEvent{key}, &CanKey::on_key, key, mods)) return EventResult::Consume;
        if (key != Key::Tab) return modal_active() ? EventResult::Consume : EventResult::Pass;
        dismiss(CloseReason::Tab);
        focus_next(has_mod(mods, Modifiers::Shift));
        return EventResult::Consume;
    }

    EventResult Context::dispatch_char(char32_t cp) {
        auto* focus = resolve(m_focused);
        if (cp >= 32 && cp <= 0x10ffff && !(cp >= 0xd800 && cp <= 0xdfff) && interactive(focus) &&
            bubble(*this, focus, EventKind::Char, CharEvent{cp}, &CanKey::on_char, cp)) return EventResult::Consume;
        return modal_active() ? EventResult::Consume : EventResult::Pass;
    }

    DispatchResult Context::dispatch_context_menu(layout::Point p) {
        dismiss(CloseReason::Outside, hit_test(p));
        auto path = route(hit_test(p));
        for (auto e : path) {
            auto* n = resolve(e);
            if (!n || !n->world_opacity || !interactive(n)) continue;
            if (auto* click = get<CanClick>(n); click && !click->enabled) continue;
            if (auto* focus = get<CanFocus>(n); focus && !focus->enabled) continue;
            if (auto* tab = get<CanTab>(n); tab && !tab->enabled) continue;
            if (emit_event(e,EventKind::ContextMenu,PointerEvent{p},path.front())) return {e,true};
            auto* menu = get<CanContextMenu>(resolve(e));
            if (!menu || !menu->on_context_menu) continue;
            invoke_handler(m_ecs, e, *menu, &CanContextMenu::on_context_menu, p);
            return {e, true};
        }
        return {Entity::null(), false};
    }

    bool Context::dispatch_click(layout::Point p) {
        auto* hit = hit_test(p);
        if (dismiss(CloseReason::Outside, hit)) return true;
        return click_route(hit,p);
    }
    bool Context::click_route(UINode* hit, layout::Point p) {
        const bool blocked = modal_active();
        auto path = route(hit);
        for (Entity e : path) {
            if (!interactive(resolve(e))) continue;
            auto* c = m_ecs.get_component_raw<CanClick>(e);
            if (c && !c->enabled) continue;
            if (emit_event(e,EventKind::Click,PointerEvent{p},path.front())) return true;
            c = get<CanClick>(resolve(e));
            if (!c || !c->enabled) continue;
            const bool blocks = c->blocks_pointer;
            const auto prev = std::exchange(m_native_adapter,true);
            std::experimental::scope_exit reset([&]{ m_native_adapter = prev; });
            invoke_handler(m_ecs, e, *c, &CanClick::on_click, p);
            if (blocks) return true;
        }
        return blocked;
    }

    Entity Context::dispatch_pointer_move(layout::Point p) {
        m_last_pointer = p;
        if (m_captured.is_valid()) {
            auto* d = get<CanDrag>(node_of(m_ecs, m_captured));
            if (d ? d->enabled : interested(m_captured,EventKind::Drag)) {
                auto id = m_captured;
                emit_event(id,EventKind::Drag,DragEvent{p,true,false,false});
                if (m_captured == id && (d = get<CanDrag>(resolve(id))))
                    invoke_handler(m_ecs, id, *d, &CanDrag::on_drag, p, true, false);
                if (!m_ecs.is_valid(m_captured)) m_captured = Entity::null();
                return m_hovered;
            }
            clear_capture();
        }
        std::vector<Entity> next_chain;
        for (auto* n = hit_test(p); n; n = n->parent) {
            auto id = n->data.get_entity();
            if (auto* h = get<CanHover>(n); h ? h->enabled : interested(id,EventKind::Enter) || interested(id,EventKind::Leave)) {
                next_chain.push_back(n->data.get_entity());
            }
        }
        std::reverse(next_chain.begin(), next_chain.end()); // root-to-leaf
        std::size_t common = 0;
        const std::size_t limit = std::min(m_hover_chain.size(), next_chain.size());
        while (common < limit && m_hover_chain[common] == next_chain[common]) ++common;
        if (common == m_hover_chain.size() && common == next_chain.size()) return m_hovered;

        std::vector<Entity> leaving(m_hover_chain.begin() + static_cast<std::ptrdiff_t>(common),
                                    m_hover_chain.end());
        std::vector<Entity> entering(next_chain.begin() + static_cast<std::ptrdiff_t>(common),
                                     next_chain.end());
        auto previous = m_hovered;
        m_hover_chain = std::move(next_chain);
        m_hovered = m_hover_chain.empty() ? Entity::null() : m_hover_chain.back();

        // 标准 DOM/CSS mouseleave(叶->根) / mouseenter(根->叶) 语义。
        for (auto it = leaving.rbegin(); it != leaving.rend(); ++it) {
            hover_event(*it, false, m_hovered);
        }
        for (Entity e : entering) {
            if (std::ranges::contains(m_hover_chain, e)) {
                hover_event(e,true,previous);
            }
        }
        if (!m_ecs.is_valid(m_hovered)) m_hovered = Entity::null();
        return m_hovered;
    }

    void Context::hover_event(Entity id, bool value, Entity related) {
        emit_event(id,value ? EventKind::Enter : EventKind::Leave,RelatedEvent{related});
        const auto prev = std::exchange(m_native_adapter,true);
        std::experimental::scope_exit reset([&]{ m_native_adapter = prev; });
        notify_hover(m_ecs,id,value);
    }
    void Context::clear_hover() {
        m_last_pointer.reset();
        if (m_hover_chain.empty()) {
            m_hovered = Entity::null();
            return;
        }
        auto leaving = std::exchange(m_hover_chain, {});
        m_hovered = Entity::null();
        for (auto it = leaving.rbegin(); it != leaving.rend(); ++it) {
            hover_event(*it,false);
        }
    }

    Entity Context::next_tab(Entity current, bool reverse, float row_tolerance) {
        const double tol = std::max(0.f, row_tolerance);
        struct Candidate {
            Entity entity = Entity::null();
            int order {};
            double row {};
            float x {};
            bool operator<(const Candidate& b) const {
                return std::tie(order, row, x, entity.id) < std::tie(b.order, b.row, b.x, b.entity.id);
            }
        };
        auto candidate = [&](Entity e, const CanTab& tab, const UIRect& bounds) -> Candidate {
            if (!tab.enabled || bounds.rect.empty()) return {};
            auto* b = m_ecs.get_component_raw<BaseComponent>(e);
            if (!b || !b->node || !b->node->placed || !interactive(b->node)) return {};
            if (auto* f = m_ecs.get_component_raw<CanFocus>(e); f && !f->enabled) return {};
            const auto [x, y, width, height] = bounds.rect;
            if (!std::isfinite(x) || !std::isfinite(y)) return {};
            return {e, tab.order, tol > 0 ? std::floor(y / tol) : y, x};
        };
        Candidate cur, first, last, next, prev;
        if (m_ecs.is_valid(current)) {
            auto* tab = m_ecs.get_component_raw<CanTab>(current);
            auto* bounds = m_ecs.get_component_raw<UIRect>(current);
            if (tab && bounds) cur = candidate(current, *tab, *bounds);
        }
        for (auto [e, tab, bounds] : m_ecs.view<CanTab, UIRect>()) {
            const auto c = candidate(e, tab, bounds);
            if (!c.entity.is_valid()) continue;
            if (!first.entity.is_valid() || c < first) first = c;
            if (!last.entity.is_valid() || last < c) last = c;
            if (!cur.entity.is_valid()) continue;
            if (cur < c && (!next.entity.is_valid() || c < next)) next = c;
            if (c < cur && (!prev.entity.is_valid() || prev < c)) prev = c;
        }
        if (reverse) return prev.entity.is_valid() ? prev.entity : last.entity;
        return next.entity.is_valid() ? next.entity : first.entity;
    }
} // namespace aui0::ui

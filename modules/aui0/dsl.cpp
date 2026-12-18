#include <aui0/dsl.h>
#include <aui0/ui.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <list>
#include <map>
#include <ranges>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aui0::dsl {
using namespace layout;
using namespace ui;
using alib0::ecs::Entity;
using View = std::string_view;

namespace {
    constexpr View spaces = " \r\t\n\f\v";
    View trim(View v) {
        auto start = v.find_first_not_of(spaces);
        return start == View::npos ? View{} : v.substr(start, v.find_last_not_of(spaces)-start+1);
    }

    bool number(View& v, float& value) {
        if (v.empty()) return false;
        auto [end, ec] = std::from_chars(v.data(), v.data()+v.size(), value);
        if (ec != std::errc{} || !std::isfinite(value)) return false;
        v.remove_prefix(end-v.data());
        return true;
    }
}

bool parse_color(View v, Color& out) noexcept {
    v = trim(v);
    if (v == "transparent") {
        out = Color::transparent();
        return true;
    }
    std::uint8_t channels[4]{0,0,0,255};
    if (v.starts_with('#')) {
        v.remove_prefix(1);
        if (v.size()!=3 && v.size()!=4 && v.size()!=6 && v.size()!=8) return false;
        const int step = v.size() <= 4 ? 1 : 2;
        for (unsigned i=0; !v.empty(); ++i, v.remove_prefix(step)) {
            unsigned n;
            const auto [p, ec] = std::from_chars(v.data(), v.data()+step, n, 16);
            if (ec != std::errc{} || p != v.data()+step) return false;
            channels[i] = n * (step == 1 ? 17 : 1);
        }
    } else {
        const bool rgba = v.starts_with("rgba(");
        if ((!rgba && !v.starts_with("rgb(")) || !v.ends_with(')')) return false;
        v.remove_suffix(1);
        v.remove_prefix(rgba ? 5 : 4);
        const bool commas = v.contains(',');
        for (int i=0; i<3; ++i) {
            v = trim(v);
            float c;
            if (!number(v,c) || c<0 || c>255) return false;
            channels[i] = std::lround(c);
            if (i==2) break;
            if (commas) {
                v = trim(v);
                if (!v.starts_with(',')) return false;
                v.remove_prefix(1);
            } else if (v.empty() || !spaces.contains(v.front())) return false;
        }
        v = trim(v);
        if (rgba || !v.empty()) {
            if (!v.starts_with(commas ? ',' : '/')) return false;
            v = trim(v.substr(1));
            float alpha;
            if (!number(v,alpha)) return false;
            if (v=="%") alpha /= 100;
            else if (!v.empty()) return false;
            if (alpha<0 || alpha>1) return false;
            channels[3] = std::lround(alpha*255);
        }
    }
    out = {channels[0],channels[1],channels[2],channels[3]};
    return true;
}

namespace internal {
    struct StringHash {
        using is_transparent = void;
        std::size_t operator()(View key) const noexcept { return std::hash<View>{}(key); }
    };
    template<class T> using Index = std::unordered_map<std::string,T,StringHash,std::equal_to<>>;
    template<class T> using Names = std::map<std::string,T,std::less<>>;
    using Classes = std::vector<std::string>;
    using Props = std::vector<std::pair<std::string,std::string>>;
    struct Rule {
        Classes classes;
        Props props;
    };
    enum DslOverride : std::uint16_t {
        OvNone     = 0,
        OvText     = 1u << 0,
        OvHidden   = 1u << 1,
        OvWidth    = 1u << 2,
        OvHeight   = 1u << 3,
        OvOpacity  = 1u << 4,
        OvOffsetX  = 1u << 5,
        OvOffsetY  = 1u << 6,
        OvScale    = 1u << 7,
        OvRotation = 1u << 8,
    };

    // 每份挂载文档只保存一份源码。转义值单独解码，list 保证短字符串地址也稳定。
    struct Source {
        explicit Source(std::string text) : bytes(std::move(text)) {}
        const std::string bytes;
        std::list<std::string> decoded;

        View view(alib0::dsl::Value value) {
            if (auto contiguous = value.try_to<View>()) return *contiguous;
            auto& text = decoded.emplace_back();
            value.decode_to(text);
            return text;
        }
    };

    struct Record {
        std::shared_ptr<const Source> source;
        View tag, id_template, class_template;
        std::string action, hover_enter, hover_leave;
        std::string id, class_value;
        Classes deps;
        Classes classes;
        std::vector<std::pair<View,View>> props;
        Entity entity{}, label{}, content{};
        const UINode* raw_node{};
        Style base{};
        std::uint16_t overrides{};
        bool alive{}, hovered{}, has_hover_style{}, transitioning{}, owns_hover{}, owns_click{}, is_icon{};
    };
    struct Sheet {
        Names<Names<std::string>> themes;
        // Iteration order is (hover, specificity, source order).
        std::map<std::pair<bool,std::size_t>,std::vector<Rule>> rules;
        Index<std::size_t> ids;
        std::vector<Record> records;
    };

    // Split only at the outer level, preserving rgb(... / ...) as one field.
    View field(View& v, char delimiter = ' ') {
        v = trim(v);
        int depth = 0;
        for (std::size_t i=0; i<v.size(); ++i) {
            if (v[i]=='(') ++depth;
            else if (v[i]==')') --depth;
            else if (!depth && (delimiter==' ' ? spaces.contains(v[i]) : v[i]==delimiter)) {
                auto token = trim(v.substr(0,i));
                v = trim(v.substr(i+1));
                return token;
            }
        }
        return std::exchange(v,{});
    }
    float scalar(View v) {
        float n;
        return number(v,n) ? n : 0;
    }
    Length length(View v) {
        if (v=="auto") return {};
        if (v=="fill") return Length::fill();
        return v.ends_with('%') ? Length::percent(scalar(v)) : Length::px(scalar(v));
    }
    Edges edges(View v) {
        const float a = scalar(field(v));
        if (v.empty()) return a;
        const float b = scalar(field(v));
        if (v.empty()) return {a,b};
        const float c = scalar(field(v));
        return {a,b,c,scalar(v)};
    }
    void background(Visual& vis, View v) {
        if (v.starts_with("linear-gradient(") && v.ends_with(')')) {
            v.remove_prefix(View("linear-gradient(").size());
            v.remove_suffix(1);
            const auto angle = scalar(field(v,','));
            Color a,b;
            if (parse_color(field(v,','),a) && parse_color(v,b)) {
                vis.background = a;
                vis.background_to = b;
                vis.gradient_angle_deg = angle;
            }
        } else if (parse_color(v,vis.background)) vis.background_to = Color::transparent();
    }
    void border(Visual& vis, View key, View v) {
        float width = 0;
        if (v!="none") {
            width = scalar(field(v));
            if (v.starts_with("solid")) field(v);
            if (!parse_color(v,vis.border)) return;
        }
        auto& e = vis.border_width;
        if (key=="border") e = width;
        else if (key=="border-top") e.top = width;
        else if (key=="border-right") e.right = width;
        else if (key=="border-bottom") e.bottom = width;
        else if (key=="border-left") e.left = width;
    }
    void shadow(Visual& vis, View v) {
        if (v=="none") { vis.shadow = {}; return; }
        Shadow s;
        s.offset_x = scalar(field(v));
        s.offset_y = scalar(field(v));
        s.blur = scalar(field(v));
        auto color = field(v);
        if (!v.empty()) {
            s.spread = scalar(color);
            color = v;
        }
        if (parse_color(color,s.color)) vis.shadow = s;
    }

    // Style::min/max store pixels only. Before layout, use a declared pixel
    // dimension if the parent's content box is not available yet.
    float bound(View v, bool maximum, float available) {
        const auto n = length(v);
        if (n.unit==Length::Unit::Pixel) return n.value;
        if (available>0 && n.unit==Length::Unit::Percent) return available*n.value/100;
        if (available>0 && n.unit==Length::Unit::Fill) return available;
        return maximum ? std::numeric_limits<float>::max() : 0;
    }

    struct Computed {
        Style style;
        Size available;
        Visual visual{};
        Text text{};
        Edges padding{};
        float gap = ScrollOptions{}.content_gap;
        float wheel_step = ScrollOptions{}.wheel_step;
        bool show_scrollbar = ScrollOptions{}.show_scrollbar;
        double duration{};
        std::string action{}, hover_enter{}, hover_leave{};
        std::string path{}, xml{};
        SvgIconOptions icon{};

        void apply(View key, View v) {
            auto& s = style;
            if (key=="width") s.width = length(v);
            else if (key=="height") s.height = length(v);
            else if (key=="min-width") s.min.width = bound(v,false,available.width);
            else if (key=="min-height") s.min.height = bound(v,false,available.height);
            else if (key=="max-width") s.max.width = bound(v,true,available.width);
            else if (key=="max-height") s.max.height = bound(v,true,available.height);
            else if (key=="padding") s.padding = edges(v);
            else if (key=="margin") s.margin = edges(v);
            else if (key=="gap") s.gap = scalar(v);
            else if (key=="grow") s.grow = scalar(v);
            else if (key=="shrink") s.shrink = scalar(v);
            else if (key=="x") s.x = scalar(v);
            else if (key=="y") s.y = scalar(v);
            else if (key=="outset") s.outset = scalar(v);
            else if (key=="rotation") s.rotation = scalar(v);
            else if (key=="opacity") s.opacity = scalar(v);
            else if (key=="scale" || key=="pivot") {
                const auto a = scalar(field(v));
                (key=="scale" ? s.scale : s.pivot) = Point{a, v.empty() ? a : scalar(v)};
            } else if (key=="align") s.align = v=="start" ? Align::Start : v=="center" ? Align::Center :
                v=="end" ? Align::End : Align::Stretch;
            else if (key=="justify") s.justify = v=="center" ? Justify::Center : v=="end" ? Justify::End :
                v=="space-between" ? Justify::SpaceBetween : Justify::Start;
            else if (key=="clip" || key=="overflow") s.clip_children = v=="true" || v=="hidden" || v=="scroll" || v=="auto";
            else if (key=="hidden" || key=="display") s.hidden = v=="true" || v=="none";
            else if (key=="background" || key=="bg") background(visual,v);
            else if (key=="border-width") visual.border_width = edges(v);
            else if (key=="border-color") (void)parse_color(v,visual.border);
            else if (key=="radius" || key=="border-radius") visual.radius = scalar(v);
            else if (key=="border" || key.starts_with("border-")) border(visual,key,v);
            else if (key=="shadow" || key=="box-shadow") shadow(visual,v);
            else if (key=="text") text.content = v;
            else if (key=="path") path = v;
            else if (key=="svg") xml = v;
            else if (key=="stroke-width") icon.stroke_width = scalar(v);
            else if (key=="view-box") {
                View box = trim(v);
                float a,b,w,h;
                if (!number(box,a) || !number(box=trim(box),b)) return;
                if (trim(box).empty()) { w=a; h=b; a=b=0; }
                else if (!number(box=trim(box),w) || !number(box=trim(box),h) || !trim(box).empty()) return;
                if (w>0 && h>0) {
                    icon.view_x=a; icon.view_y=b; icon.view_w=w; icon.view_h=h;
                }
            }
            else if (key=="color") (void)parse_color(v,text.color);
            else if (key=="font-size") text.scale = scalar(v)/8;
            else if (key=="text-align") text.align = v=="center" ? TextAlign::Center :
                v=="right" || v=="end" ? TextAlign::End : TextAlign::Start;
            else if (key=="wrap") text.wrap = v=="true";
            else if (key=="underline") text.underline = v=="true";
            else if (key=="strikethrough") text.strikethrough = v=="true";
            else if (key=="line-height") text.line_height = scalar(v);
            else if (key=="content-padding") padding = edges(v);
            else if (key=="content-gap") gap = scalar(v);
            else if (key=="scrollbar") show_scrollbar = !(v=="false" || v=="none" || v=="hidden");
            else if (key=="wheel-step") wheel_step = scalar(v);
            else if (key=="on-click") action = v;
            else if (key=="on-enter") hover_enter = v;
            else if (key=="on-leave") hover_leave = v;
            else if (key=="transition") duration = scalar(v)*(v.ends_with('s') && !v.ends_with("ms") ? 1. : .001);
        }
    };

    struct Actions {
        using Action = std::move_only_function<void(UINode*)>;
        using Default = std::move_only_function<void(View,UINode*)>;
        Names<std::shared_ptr<Action>> named;
        std::shared_ptr<Default> fallback;
    };

    struct Runtime : Sheet, std::enable_shared_from_this<Runtime> {
        Context& ctx;
        Actions actions;
        Index<std::string> mounts, vars;
        Context::MountResolver mount_resolver;
        Index<Context::TagFactory> custom_tags;
        Index<std::vector<Entity>> var_deps;
        Index<std::vector<std::move_only_function<void(View)>>> var_watchers;
        std::string theme;
        std::unordered_map<const UINode*,std::size_t> nodes;
        std::vector<std::size_t> free_list;
        std::uint32_t applying_depth{};

        struct RecordGuard {
            std::weak_ptr<Runtime> runtime;
            std::size_t index { static_cast<std::size_t>(-1) };
            RecordGuard() = default;
            RecordGuard(std::weak_ptr<Runtime> rt, std::size_t idx) noexcept : runtime(std::move(rt)), index(idx) {}
            RecordGuard(const RecordGuard&) = delete;
            RecordGuard& operator=(const RecordGuard&) = delete;
            RecordGuard(RecordGuard&& o) noexcept : runtime(std::move(o.runtime)), index(std::exchange(o.index, static_cast<std::size_t>(-1))) {}
            RecordGuard& operator=(RecordGuard&& o) noexcept {
                if (this != &o) {
                    reset();
                    runtime = std::move(o.runtime);
                    index = std::exchange(o.index, static_cast<std::size_t>(-1));
                }
                return *this;
            }
            ~RecordGuard() { reset(); }
            void reset() noexcept {
                if (index != static_cast<std::size_t>(-1)) {
                    const auto idx = std::exchange(index, static_cast<std::size_t>(-1));
                    if (auto rt = runtime.lock()) rt->release(idx);
                }
            }
        };

        explicit Runtime(Context& c) : ctx(c) {}

        std::size_t alloc_record() {
            if (!free_list.empty()) {
                const auto idx = free_list.back();
                free_list.pop_back();
                records[idx] = Record{};
                records[idx].alive = true;
                return idx;
            }
            records.emplace_back().alive = true;
            return records.size() - 1;
        }

        void release(std::size_t idx) noexcept {
            if (idx >= records.size() || !records[idx].alive) return;
            auto& r = records[idx];
            if (!r.id.empty()) {
                if (auto it = ids.find(r.id); it != ids.end() && it->second == idx) ids.erase(it);
            }
            if (r.raw_node) {
                if (auto it = nodes.find(r.raw_node); it != nodes.end() && it->second == idx) nodes.erase(it);
            }
            for (const auto& name : r.deps) {
                if (auto it = var_deps.find(name); it != var_deps.end()) {
                    std::erase(it->second, r.entity);
                    if (it->second.empty()) var_deps.erase(it);
                }
            }
            r = Record{};
            r.alive = false;
            try { free_list.push_back(idx); } catch (...) {}
        }

        void bind_node(std::size_t idx, UINode* n) {
            auto& r = records[idx];
            r.entity = n->data.get_entity();
            r.raw_node = n;
            r.base = n->style;
            nodes.insert_or_assign(n, idx);
            ctx.attach<RecordGuard>(n, weak_from_this(), idx);
        }

        UINode* node(Entity e) const {
            auto* base = ctx.ecs().is_valid(e) ? ctx.ecs().get_component_raw<BaseComponent>(e) : nullptr;
            return base ? base->node : nullptr;
        }
        Record* lookup(const UINode* n) {
            auto it = nodes.find(n);
            if (it==nodes.end()) return nullptr;
            auto& rec = records[it->second];
            return rec.alive && node(rec.entity)==n ? &rec : nullptr;
        }
        View token(View name) const {
            auto t = themes.find(theme);
            if (t==themes.end()) return {};
            auto it = t->second.find(name);
            return it==t->second.end() ? View{} : View(it->second);
        }
        static bool dynamic_value(View raw) {
            return raw.contains("{{") || raw.contains("var(--");
        }

        std::string resolve_value(View raw, Classes* deps = nullptr) const {
            std::string current;
            while (true) {
                const auto begin = raw.find("{{");
                if (begin==View::npos) break;
                const auto end = raw.find("}}",begin+2);
                if (end==View::npos) break;
                current += raw.substr(0,begin);
                const auto name = trim(raw.substr(begin+2,end-begin-2));
                if (deps && !std::ranges::contains(*deps,name)) deps->emplace_back(name);
                if (auto it = vars.find(name); it!=vars.end()) current += it->second;
                raw.remove_prefix(end+2);
            }
            current += raw;
            for (int depth=0; depth<8 && current.contains("var(--"); ++depth) {
                View rest = current;
                std::string next;
                while (true) {
                    auto pos = rest.find("var(--");
                    if (pos==View::npos) break;
                    next += rest.substr(0,pos);
                    rest.remove_prefix(pos+4);
                    auto end = rest.find(')');
                    if (end==View::npos) return {};
                    const auto val = token(trim(rest.substr(0,end)));
                    if (val.empty() || next.size()+val.size()>1024*1024) return {};
                    next += val;
                    rest.remove_prefix(end+1);
                }
                next += rest;
                current = std::move(next);
            }
            return current.contains("var(--") ? std::string{} : current;
        }

        void dispatch(Entity e, std::string action) {
            auto* n = node(e);
            if (!n || action.empty()) return;
            // Keep a running callback alive even if it rebinds itself or reloads the document.
            auto it = actions.named.find(action);
            if (it!=actions.named.end() && *it->second) {
                auto fn = it->second;
                (*fn)(n);
            } else if (auto fn = actions.fallback; fn && *fn) {
                (*fn)(action,n);
            }
        }
        void click(Entity e) {
            if (auto* rec = lookup(node(e))) dispatch(e, rec->action);
        }
        void events(Record& rec, UINode* n, bool hover_style) {
            const bool button = rec.tag=="Button";
            const bool click = button || !rec.action.empty();
            rec.has_hover_style = hover_style || button;
            const bool hover = rec.has_hover_style || !rec.hover_enter.empty() || !rec.hover_leave.empty();
            if (auto* h = ctx.get<CanHover>(n); h && rec.owns_hover) {
                h->enabled = hover;
                if (!hover) h->hovered = rec.hovered = false;
            } else if (hover) {
                rec.owns_hover = true;
                ctx.attach<CanHover>(n, CanHover{[weak=weak_from_this(),e=rec.entity](Entity,bool value) {
                    if (auto state = weak.lock()) {
                        std::string act;
                        if (auto* r = state->lookup(state->node(e))) {
                            r->hovered = value;
                            act = value ? r->hover_enter : r->hover_leave;
                            if (r->has_hover_style) state->refresh(*r,true);
                        }
                        if (!act.empty()) state->dispatch(e, std::move(act));
                    }
                }});
            }
            if (auto* c = ctx.get<CanClick>(n); c && rec.owns_click) c->enabled = c->blocks_pointer = click;
            else if (click) {
                rec.owns_click = true;
                ctx.attach<CanClick>(n, CanClick{[weak=weak_from_this(),e=rec.entity](Entity,Point) {
                    if (auto state = weak.lock()) state->click(e);
                }});
            }
        }
        void refresh(Record& rec, bool animate = false) {
            if (!rec.alive) return;
            auto* n = node(rec.entity);
            if (!n) return;
            struct ApplyGuard {
                std::uint32_t& d;
                explicit ApplyGuard(std::uint32_t& depth) noexcept : d(depth) { ++d; }
                ~ApplyGuard() noexcept { --d; }
            } guard{applying_depth};
            Classes deps;
            if (!rec.id_template.empty()) {
                auto id = resolve_value(rec.id_template,&deps);
                if (rec.id!=id) {
                    const auto index = nodes.at(n);
                    if (auto it = ids.find(rec.id); it!=ids.end() && it->second==index) ids.erase(it);
                    rec.id = std::move(id);
                    if (!rec.id.empty()) ids[rec.id] = index;
                }
            }
            if (!rec.class_template.empty()) {
                const bool dynamic = dynamic_value(rec.class_template);
                auto value = dynamic ? resolve_value(rec.class_template,&deps) : std::string{};
                if (!dynamic || value != rec.class_value) {
                    if (dynamic) rec.class_value = std::move(value);
                    View names = trim(dynamic ? View(rec.class_value) : rec.class_template);
                    // 静态 class 只拆分一次，后续保留 set_class 的运行时修改。
                    if (!dynamic) rec.class_template = {};
                    rec.classes.clear();
                    while (!names.empty()) {
                        auto cls = names.substr(0,names.find_first_of(spaces));
                        if (!std::ranges::contains(rec.classes,cls)) rec.classes.emplace_back(cls);
                        names = trim(names.substr(cls.size()));
                    }
                }
            }
            Computed result{rec.base,{}};
            if (auto* p = n->parent) {
                const auto& s = p->style;
                result.available = {(s.width.unit==Length::Unit::Pixel ? s.width.value : p->box.width)-s.padding.horizontal(),
                                    (s.height.unit==Length::Unit::Pixel ? s.height.value : p->box.height)-s.padding.vertical()};
            }
            auto apply = [&](const auto& props) {
                for (const auto& [key,raw] : props) {
                    if (key=="on-click" || key=="on-enter" || key=="on-leave" ||
                        !dynamic_value(raw)) result.apply(key,raw);
                    else {
                        auto value = resolve_value(raw,&deps);
                        if (raw.contains("{{")) result.apply(key,value);
                        else if (!value.empty()) result.apply(key,trim(value));
                    }
                }
            };
            bool hover = false;
            for (const auto& [priority,group] : rules) {
                if (rec.classes.empty()) break;
                for (const auto& rule : group) {
                    if (!std::ranges::all_of(rule.classes,[&](const auto& c){ return std::ranges::contains(rec.classes,c); })) continue;
                    hover |= priority.first;
                    if (!priority.first || rec.hovered) apply(rule.props);
                }
            }
            apply(rec.props);
            for (const auto& name : rec.deps)
                if (!std::ranges::contains(deps,name)) std::erase(var_deps[name],rec.entity);
            for (const auto& name : deps)
                if (!std::ranges::contains(rec.deps,name)) var_deps[name].push_back(rec.entity);
            rec.deps = std::move(deps);
            rec.action = std::move(result.action);
            rec.hover_enter = std::move(result.hover_enter);
            rec.hover_leave = std::move(result.hover_leave);
            events(rec,n,hover);
            if (auto* content = node(rec.content)) {
                auto style = content->style;
                style.padding = result.padding;
                style.gap = result.gap;
                ctx.set_style(content,style);
                ctx.handle(n).as<ScrollView>().set_show_scrollbar(result.show_scrollbar).set_wheel_step(result.wheel_step);
            }
            auto* label = node(rec.label);
            const auto* vis = ctx.get<Visual>(n);
            const auto* text = ctx.get<Text>(label);
            const auto old = n->style;
            const auto previous = vis ? *vis : Visual{};
            const auto color = text ? text->color : Color::white();
            if (rec.transitioning) {
                for (auto p : {AnimProp::Background,AnimProp::BorderColor,AnimProp::Opacity,AnimProp::OffsetY})
                    anim::stop_prop(ctx,n,p);
                if (label) anim::stop_prop(ctx,label,AnimProp::TextColor);
            }
            if (rec.overrides) {
                if (rec.overrides & OvHidden) result.style.hidden = old.hidden;
                if (rec.overrides & OvWidth) result.style.width = old.width;
                if (rec.overrides & OvHeight) result.style.height = old.height;
                if (rec.overrides & OvOpacity) result.style.opacity = old.opacity;
                if (rec.overrides & OvOffsetX) result.style.x = old.x;
                if (rec.overrides & OvOffsetY) result.style.y = old.y;
                if (rec.overrides & OvScale) result.style.scale = old.scale;
                if (rec.overrides & OvRotation) result.style.rotation = old.rotation;
                if ((rec.overrides & OvText) && text) result.text.content = text->content;
            }
            ctx.set_style(n,result.style);
            if (rec.is_icon) {
                auto& o = result.icon;
                const auto pixels = [](Length l) { return l.unit==Length::Unit::Pixel ? l.value : 0.f; };
                o.target_size = std::max(pixels(result.style.width),pixels(result.style.height));
                o.color = result.text.color;
                if (auto* canvas = ctx.ecs().get_component_raw<VectorCanvas>(rec.entity)) {
                    *canvas = result.xml.empty() ? svg::from_path(result.path,o) : svg::from_svg(result.xml,o.color,o.target_size);
                    ctx.invalidate_paint(n);
                }
            }
            if (vis || result.visual!=Visual{} || result.duration>0) ctx.set_visual(n,result.visual);
            if (label) ctx.set_text_props(label,std::move(result.text));
            const double dt = result.duration;
            rec.transitioning = animate && dt>0;
            if (!rec.transitioning) return;
            const auto& v = result.visual;
            if (previous.background!=v.background) anim::color_from_to(ctx,n,AnimProp::Background,previous.background,v.background,dt);
            if (previous.border!=v.border) anim::color_from_to(ctx,n,AnimProp::BorderColor,previous.border,v.border,dt);
            if (old.opacity!=result.style.opacity) anim::from_to(ctx,n,AnimProp::Opacity,old.opacity,result.style.opacity,dt);
            if (old.y!=result.style.y) anim::from_to(ctx,n,AnimProp::OffsetY,old.y,result.style.y,dt);
            if (auto* t = ctx.get<Text>(label); t && t->color!=color) anim::color_from_to(ctx,label,AnimProp::TextColor,color,t->color,dt);
        }

        static bool is_scrollable_record(const Record& r) {
            if (r.tag=="Scroll") return true;
            if (r.tag!="Col" && r.tag!="Row" && r.tag!="Box" && r.tag!="Stack") return false;
            for (const auto& [k, v] : r.props) {
                if (k=="scrollable" && v=="true") return true;
                if (k=="overflow" && (v=="auto" || v=="scroll")) return true;
            }
            return false;
        }

        UINode* mount(std::size_t idx, UINode* p) {
            if (!p) return nullptr;
            auto& r = records[idx];
            UINode* n;
            const bool scrollable = is_scrollable_record(r);
            if (scrollable) {
                auto view = make_scroll_view(ctx,p);
                if (!view.content) return nullptr;
                if (r.tag=="Row" || r.tag=="Stack" || r.tag=="Box") {
                    auto cs = view.content->style;
                    cs.mode = r.tag=="Row" ? Mode::Row : Mode::Stack;
                    ctx.set_style(view.content, cs);
                }
                r.content = view.content->data.get_entity();
                n = view.root;
            } else if (r.tag=="Text") n = ctx.create_text(p,"");
            else if (r.tag=="Button") n = ctx.create(p,{.mode=Mode::Row,.align=Align::Center,.justify=Justify::Center});
            else n = ctx.create(p,{.mode=r.tag=="Row" ? Mode::Row : r.tag=="Col" ? Mode::Column : Mode::Stack});
            if (!n) return nullptr;
            bind_node(idx, n);
            if (r.tag=="Text") r.label = r.entity;
            if (r.tag=="Button") {
                auto* label = ctx.create_text(n,"");
                if (!label) return nullptr;
                r.label = label->data.get_entity();
                ctx.attach<TextSlot>(n, TextSlot{r.label});
            }
            r.is_icon = r.tag=="Icon";
            if (r.tag=="Canvas" || r.is_icon) ctx.attach<VectorCanvas>(n);
            return scrollable ? node(r.content) : n;
        }

        bool instantiate(UINode* parent, std::string source, alib0::Reporter rep) {
            struct MountFrame { std::uint32_t subtree_end; UINode* mount_parent; };
            struct DocFrame {
                std::string name;
                std::shared_ptr<Source> source;
                alib0::dsl::Document parsed;
                std::size_t index{};
                std::vector<MountFrame> node_stack;
                Names<std::string>* tokens{};
            };
            bool restyle = false;
            std::vector<std::size_t> created_indices;
            std::vector<Entity> created_roots;
            std::vector<std::pair<std::string, std::size_t>> prev_ids;
            struct Rollback {
                Runtime& rt;
                std::vector<std::size_t>& indices;
                std::vector<Entity>& roots;
                std::vector<std::pair<std::string, std::size_t>>& ids_log;
                bool committed { false };
                ~Rollback() noexcept {
                    if (committed) return;
                    for (auto it = roots.rbegin(); it != roots.rend(); ++it) {
                        if (auto* n = rt.node(*it)) (void)rt.ctx.remove(n);
                    }
                    for (auto it = indices.rbegin(); it != indices.rend(); ++it) rt.release(*it);
                    for (auto it = ids_log.rbegin(); it != ids_log.rend(); ++it) {
                        if (it->second < rt.records.size() && rt.records[it->second].alive)
                            rt.ids[it->first] = it->second;
                    }
                }
            } rollback{*this, created_indices, created_roots, prev_ids};
            constexpr std::size_t max_depth = 32;
            std::vector<DocFrame> doc_stack;

            auto push = [&](std::string name, std::string text, UINode* target) {
                auto& frame = doc_stack.emplace_back();
                frame.name = std::move(name);
                frame.source = std::make_shared<Source>(std::move(text));
                if (!frame.parsed.parse_borrowed<true>(frame.source->bytes,rep)) return false;
                frame.node_stack.push_back({std::uint32_t(frame.parsed.nodes().size()),target});
                return true;
            };
            if (!push({},std::move(source),parent)) return false;
            // 首次加载时按可挂载节点预留空间；跳过整个注释子树。
            if (records.empty()) {
                const auto tree = doc_stack.front().parsed.nodes();
                std::size_t count = 0;
                for (std::size_t i = 0; i < tree.size(); ++i) {
                    const auto& entry = tree[i];
                    if (entry.name == "comment") i = entry.subtree_end - 1;
                    else if (entry.name != "Style" && entry.name != "Theme" &&
                             entry.name != "Var" && entry.name != "Mount") ++count;
                }
                records.reserve(count);
                created_indices.reserve(count);
                nodes.reserve(count);
            }
            while (!doc_stack.empty()) {
                auto& doc = doc_stack.back();
                const auto& parsed = doc.parsed;
                const auto tree = parsed.nodes();
                if (doc.index>=tree.size()) {
                    doc_stack.pop_back();
                    continue;
                }
                auto& stack = doc.node_stack;
                auto& tokens = doc.tokens;
                const auto i = doc.index++;
                while (stack.size()>1 && i>=stack.back().subtree_end) stack.pop_back();
                const auto& entry = tree[i];
                const auto tag = entry.name;
                if (tag=="comment") {
                    doc.index = entry.subtree_end;
                    continue;
                }
                const auto args = parsed.arguments(entry);
                const auto first = parsed.positional(entry,0);
                const bool children = entry.subtree_end>i+1;
                auto fail = [&](View reason) {
                    rep.report(alib0::ErrorDsl::Syntax,"{} ':{}'",reason,tag);
                    return false;
                };
                if (!entry.depth) tokens = nullptr;
                if (tokens) {
                    if (tag!="Var" || children) return fail("expected :Var under :Theme, got");
                    const auto value = parsed.positional(entry,1);
                    if (args.size()!=2 || !value || !first.raw().starts_with("--")) return fail("invalid token in");
                    (*tokens)[first.to<std::string>(rep)] = value.to<std::string>(rep);
                } else if (tag=="Var") {
                    const auto value = parsed.positional(entry,1);
                    if (children || args.size()!=2 || !first || !value) return fail("invalid variable in");
                    vars.try_emplace(first.to<std::string>(rep),value.to<std::string>(rep));
                } else if (tag=="Mount") {
                    if (children) return fail(":Mount cannot have children");
                    auto path = first;
                    if (!path) path = parsed.property(entry,"src");
                    if (!path) path = parsed.property(entry,"path");
                    if (!path) return fail("missing path in");
                    auto name = resolve_value(path.to<std::string>(rep));
                    if (doc_stack.size()>=max_depth || std::ranges::contains(doc_stack,name,&DocFrame::name)) {
                        rep.report(alib0::ErrorDsl::Syntax,"cyclic :Mount '{}'",name);
                        return false;
                    }
                    std::optional<std::string> text;
                    if (auto it = mounts.find(name); it!=mounts.end()) text = it->second;
                    else if (mount_resolver) text = mount_resolver(name,rep);
                    if (!text) {
                        rep.report(alib0::ErrorDsl::MissingValue,"unknown mount '{}'",name);
                        return false;
                    }
                    if (!push(std::move(name),std::move(*text),stack.back().mount_parent)) return false;
                } else if (!entry.depth && tag=="Theme") {
                    restyle = true;
                    if (!first || parsed.positional(entry,1)) return fail("expected one theme name in");
                    tokens = &themes[first.to<std::string>(rep)];
                    for (const auto& [key,value] : args) {
                        if (key.empty()) continue;
                        if (!key.starts_with("--")) return fail("expected --token in");
                        (*tokens)[std::string(key)] = value.to<std::string>(rep);
                    }
                } else if (!entry.depth && tag=="Style") {
                    restyle = true;
                    if (!first || children || parsed.positional(entry,1)) return fail("expected one selector in");
                    View rest = doc.source->view(first);
                    const bool hover = rest.ends_with(":hover");
                    if (hover) rest.remove_suffix(6);
                    Rule rule;
                    if (!rest.starts_with('.') || rest.find_first_of(spaces)!=View::npos || rest.contains(':'))
                        return fail("invalid class selector in");
                    for (auto cls : rest.substr(1) | std::views::split('.')) {
                        if (cls.empty()) return fail("empty class in");
                        rule.classes.emplace_back(cls.begin(),cls.end());
                    }
                    if (rule.classes.empty()) return fail("missing class in");
                    rule.props.reserve(args.size() - 1);
                    for (const auto& [key,value] : args)
                        if (!key.empty()) rule.props.emplace_back(key,value.to<std::string>(rep));
                    rules[{hover,rule.classes.size()}].push_back(std::move(rule));
                } else {
                    Context::TagCreateResult custom;
                    if (auto it = custom_tags.find(tag); it!=custom_tags.end() && it->second) {
                        custom = it->second(ctx,{stack.back().mount_parent,tag,&parsed,&entry,rep});
                        if (!custom.node) {
                            doc.index = entry.subtree_end;
                            continue;
                        }
                    } else if (tag!="Box" && tag!="Row" && tag!="Col" && tag!="Text" && tag!="Button" &&
                        tag!="Scroll" && tag!="Canvas" && tag!="Icon") return fail("unknown AUI tag");
                    const std::size_t idx = alloc_record();
                    created_indices.push_back(idx);
                    auto& r = records[idx];
                    r.source = doc.source;
                    r.tag = tag;
                    const auto prop_count = std::ranges::count_if(args, [](const auto& arg) {
                        return arg.key != "id" && arg.key != "class";
                    });
                    r.props.reserve(prop_count);
                    if (first && (!custom.node || ctx.get<Text>(custom.node))) {
                        if (!custom.node && ((tag!="Text" && tag!="Button" && tag!="Icon") || parsed.positional(entry,1)))
                            return fail("unexpected positional argument in");
                        const View key = tag=="Icon" ? "path" : "text";
                        if (!parsed.property(entry,key)) r.props.emplace_back(key,doc.source->view(first));
                    }
                    for (const auto& [key,value] : args) {
                        if (key.empty()) continue;
                        const View text = doc.source->view(value);
                        if (key=="id") r.id_template = text;
                        else if (key=="class") r.class_template = text;
                        else r.props.emplace_back(key,text);
                    }
                    UINode* target;
                    if (auto* n = custom.node) {
                        bind_node(idx, n);
                        if (ctx.get<Text>(n)) r.label = r.entity;
                        target = custom.mount_parent ? custom.mount_parent : n;
                    } else target = mount(idx, stack.back().mount_parent);
                    if (!target) return fail("cannot create UI node");
                    if (stack.back().mount_parent == parent) {
                        created_roots.push_back(records[idx].entity);
                    }
                    auto& record = records[idx];
                    if (!record.id_template.empty() && !dynamic_value(record.id_template)) {
                        record.id = record.id_template;
                        record.id_template = {};
                        auto [it, inserted] = ids.try_emplace(record.id, idx);
                        // 新 ID 由 release 清理，只有覆盖已有 ID 时才需保存旧映射。
                        if (!inserted) {
                            prev_ids.emplace_back(record.id, it->second);
                            it->second = idx;
                        }
                    }
                    if (children) stack.push_back({entry.subtree_end,target});
                }
            }
            rollback.committed = true;
            // Later theme and style declarations also apply to earlier elements.
            if (restyle) {
                for (std::size_t i = 0; i < records.size(); ++i) refresh(records[i]);
            } else {
                for (std::size_t idx : created_indices) {
                    if (idx < records.size()) refresh(records[idx]);
                }
            }
            return true;
        }
    };
} // namespace internal
} // namespace aui0::dsl

namespace aui0::ui {
namespace internal {
    void mark_dsl_override(Context& ctx, const layout::UINode* n, std::uint16_t mask) noexcept {
        if (!n || !mask) return;
        auto& rt = ctx.dsl_runtime();
        if (!rt || rt->applying_depth > 0) return;
        if (auto* rec = rt->lookup(n)) rec->overrides |= mask;
    }
    void dsl_apply_enter(Context& ctx) noexcept {
        if (auto& rt = ctx.dsl_runtime()) ++rt->applying_depth;
    }
    void dsl_apply_leave(Context& ctx) noexcept {
        if (auto& rt = ctx.dsl_runtime(); rt && rt->applying_depth > 0) --rt->applying_depth;
    }
    std::size_t dsl_live_record_count(const Context& ctx) noexcept {
        auto& rt = const_cast<Context&>(ctx).dsl_runtime();
        if (!rt) return 0;
        std::size_t count = 0;
        for (const auto& r : rt->records) if (r.alive) ++count;
        return count;
    }
    std::size_t dsl_record_capacity(const Context& ctx) noexcept {
        auto& rt = const_cast<Context&>(ctx).dsl_runtime();
        return rt ? rt->records.size() : 0;
    }
} // namespace internal
using layout::UINode;
using dsl::View;
using dsl::internal::Actions;
using dsl::internal::Runtime;

Context::~Context() noexcept = default;

static Runtime& ensure_dsl(Context& ctx, std::shared_ptr<Runtime>& runtime) {
    if (!runtime) runtime = std::make_shared<Runtime>(ctx);
    return *runtime;
}

bool Context::load(alib0::IOContext& io, UINode* parent, View theme, alib0::Reporter rep) {
    auto text = io.read_all_text(rep);
    if (!text) return false;
    auto& state = ensure_dsl(*this,m_dsl);
    state.theme = theme;
    auto* target = parent ? content_node(parent) : root();
    if (!target) {
        rep.report(alib0::ErrorDsl::MissingValue, "target mount parent is invalid");
        return false;
    }
    return state.instantiate(target,std::string(std::move(*text)),rep);
}

bool Context::load_text(View source, UINode* parent, View theme, alib0::Reporter rep) {
    auto io = alib0::load_entry_from_memory_view(std::as_bytes(std::span(source)),"inline.aui")
                  .open(alib0::OpenMode::Read,rep);
    return load(io,parent,theme,rep);
}

bool Context::replace_children(UINode* parent, View source, View theme, alib0::Reporter rep) {
    auto* target = parent ? content_node(parent) : root();
    if (!target) {
        rep.report(alib0::ErrorDsl::MissingValue, "target mount parent is invalid");
        return false;
    }
    std::vector<alib0::ecs::Entity> old_children;
    old_children.reserve(target->next_layer.size());
    for (auto* child : target->next_layer) old_children.push_back(child->data.get_entity());
    if (!source.empty()) {
        auto& state = ensure_dsl(*this, m_dsl);
        const std::string resolved_theme = !theme.empty() ? std::string(theme)
            : !state.theme.empty() ? state.theme : std::string("dark");
        state.theme = resolved_theme;
        if (!state.instantiate(target, std::string(source), rep)) return false;
    }
    for (auto it = old_children.rbegin(); it != old_children.rend(); ++it) {
        if (auto* child = resolve(*it)) (void)remove(child);
    }
    return true;
}

void Context::register_mount(View name, std::string source) {
    ensure_dsl(*this,m_dsl).mounts.insert_or_assign(std::string(name),std::move(source));
}
void Context::set_mount_resolver(MountResolver resolver) {
    ensure_dsl(*this,m_dsl).mount_resolver = std::move(resolver);
}
void Context::register_tag(View tag, TagFactory factory) {
    ensure_dsl(*this,m_dsl).custom_tags.insert_or_assign(std::string(tag),std::move(factory));
}
View Context::var(View name, View fallback) const noexcept {
    if (!m_dsl) return fallback;
    auto it = m_dsl->vars.find(name);
    return it==m_dsl->vars.end() ? fallback : View(it->second);
}
void Context::watch_var(View name, std::move_only_function<void(View)> fn) {
    if (!fn) return;
    // A callback can append another watcher, relocating the vector during dispatch.
    auto shared = std::make_shared<decltype(fn)>(std::move(fn));
    ensure_dsl(*this,m_dsl).var_watchers[std::string(name)].emplace_back([shared](View value) {
        auto keep = shared;
        (*keep)(value);
    });
}
void Context::set_var(View name, std::string value) {
    auto& state = ensure_dsl(*this,m_dsl);
    auto it = state.vars.find(name);
    if (it!=state.vars.end() && it->second==value) return;
    if (it==state.vars.end()) it = state.vars.try_emplace(std::string(name)).first;
    const auto& key = it->first;
    auto& stored = it->second;
    stored = std::move(value);
    if (auto found = state.var_deps.find(key); found!=state.var_deps.end()) {
        auto& deps = found->second;
        std::erase_if(deps,[&](auto e){ return !state.node(e); });
        const auto snapshot = deps;
        for (auto e : snapshot)
            if (auto* rec = state.lookup(state.node(e))) state.refresh(*rec,false);
    }
    if (auto found = state.var_watchers.find(key); found!=state.var_watchers.end()) {
        auto& watchers = found->second;
        const auto snapshot = stored;
        for (std::size_t i=0, count=watchers.size(); i<count; ++i) watchers[i](snapshot);
    }
}

void Context::set_style_theme(View name) {
    auto& state = ensure_dsl(*this,m_dsl);
    state.theme = name;
    for (auto& rec : state.records) state.refresh(rec);
}
View Context::style_theme() const noexcept {
    return m_dsl ? View(m_dsl->theme) : View{};
}
void Context::set_class(UINode* n, View cls, bool enabled) {
    auto& state = ensure_dsl(*this,m_dsl);
    auto* rec = state.lookup(n);
    if (!rec) return;
    auto it = std::ranges::find(rec->classes,cls);
    if ((it!=rec->classes.end())==enabled) return;
    if (enabled) rec->classes.emplace_back(cls);
    else rec->classes.erase(it);
    state.refresh(*rec);
}
void Context::set_class(View id, View cls, bool enabled) {
    set_class(find(id),cls,enabled);
}
bool Context::has_class(const UINode* n, View cls) const noexcept {
    auto* rec = m_dsl ? m_dsl->lookup(n) : nullptr;
    return rec && std::ranges::contains(rec->classes,cls);
}
UINode* Context::find(View id) noexcept {
    if (!m_dsl) return nullptr;
    auto& state = *m_dsl;
    if (id.starts_with('#')) id.remove_prefix(1);
    auto it = state.ids.find(id);
    return it==state.ids.end() ? nullptr : state.node(state.records[it->second].entity);
}
View Context::id_of(const UINode* node) const noexcept {
    auto* rec = node && m_dsl ? m_dsl->lookup(node) : nullptr;
    return rec ? View(rec->id) : View{};
}
void Context::bind_action(View name, Actions::Action fn) {
    auto& actions = ensure_dsl(*this,m_dsl).actions;
    actions.named[std::string(name)] = std::make_shared<Actions::Action>(std::move(fn));
}
void Context::set_default_action(Actions::Default fn) {
    ensure_dsl(*this,m_dsl).actions.fallback = std::make_shared<Actions::Default>(std::move(fn));
}
View Context::token_raw(View name) const noexcept {
    return m_dsl ? m_dsl->token(name) : View{};
}
Color Context::token_color(View name, Color fallback) const noexcept {
    auto value = token_raw(name);
    for (int depth=0; depth<8 && value.starts_with("var(") && value.ends_with(')'); ++depth)
        value = token_raw(dsl::trim(value.substr(4,value.size()-5)));
    Color c;
    return dsl::parse_color(value,c) ? c : fallback;
}

} // namespace aui0::ui

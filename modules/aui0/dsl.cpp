#include <aui0/dsl.h>
#include <aui0/ui.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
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

bool Document::parse_color(View v, Color& out) noexcept {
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

namespace {
    template<class T> using Names = std::map<std::string,T,std::less<>>;
    using Classes = std::vector<std::string>;
    using Props = std::vector<std::pair<std::string,std::string>>;
    struct Rule {
        Classes classes;
        Props props;
    };
    struct Record {
        std::string tag, action;
        std::size_t parent = View::npos;
        Classes classes;
        Props props;
        Entity entity{}, label{}, content{};
        Style base{};
        bool hovered{}, transitioning{}, owns_hover{}, owns_click{}, is_icon{};
    };
    struct Sheet {
        Names<Names<std::string>> themes;
        // Iteration order is (hover, specificity, source order).
        std::map<std::pair<bool,std::size_t>,std::vector<Rule>> rules;
        Names<std::size_t> ids;
        std::vector<Record> records;
    };

    struct SyntaxError { const char* message; };
    struct Parser {
        View rest;
        int line = 1;
        char peek() const { return rest.empty() ? '\0' : rest.front(); }
        char take() {
            if (rest.empty()) throw SyntaxError{"unexpected end of input"};
            const char c = rest.front();
            rest.remove_prefix(1);
            line += c=='\n';
            return c;
        }
        void skip() {
            for (;;) {
                if (spaces.contains(peek())) take();
                else if (rest.starts_with("//")) {
                    while (!rest.empty() && take()!='\n') {}
                } else if (rest.starts_with("/*")) {
                    rest.remove_prefix(2);
                    while (!rest.starts_with("*/")) take();
                    rest.remove_prefix(2);
                } else return;
            }
        }
        bool eat(char c) {
            skip();
            if (peek()!=c) return false;
            take();
            return true;
        }
        std::string name() {
            skip();
            std::string s;
            while (!rest.empty()) {
                const char c = peek();
                if (!(c>='a' && c<='z') && !(c>='A' && c<='Z') && !(c>='0' && c<='9') && c!='-' && c!='_') break;
                s += take();
            }
            if (s.empty()) throw SyntaxError{"expected identifier"};
            return s;
        }
        std::string value() {
            if (!eat(':')) throw SyntaxError{"expected ':'"};
            std::string raw;
            bool quoted = false;
            while (!rest.empty()) {
                if (!quoted && (rest.starts_with("//") || rest.starts_with("/*"))) {
                    skip();
                    raw += ' ';
                    continue;
                }
                if (!quoted && (peek()=='}' || peek()=='{' || peek()==':')) break;
                const char c = take();
                if (!quoted && c==';') {
                    if (trim(raw).empty()) throw SyntaxError{"empty value"};
                    return std::string(trim(raw));
                }
                raw += c;
                if (quoted && c=='\\') raw += take();
                else if (c=='"') quoted = !quoted;
            }
            throw SyntaxError{quoted ? "unterminated string" : "expected ';'"};
        }
        void declaration(Props& props) {
            auto key = name();
            props.emplace_back(std::move(key),value());
        }
        void parse(Sheet& sheet) {
            std::vector<std::size_t> stack;
            for (;;) {
                skip();
                if (rest.empty()) break;
                if (eat('}')) {
                    if (stack.empty()) throw SyntaxError{"unexpected '}'"};
                    stack.pop_back();
                } else if (stack.empty() && eat('@')) {
                    if (name()!="theme") throw SyntaxError{"expected @theme"};
                    auto& tokens = sheet.themes[name()];
                    if (!eat('{')) throw SyntaxError{"expected '{'"};
                    while (!eat('}')) {
                        auto key = name();
                        if (!key.starts_with("--")) throw SyntaxError{"expected --token"};
                        tokens[key] = value();
                    }
                } else if (stack.empty() && peek()=='.') {
                    Rule rule;
                    while (eat('.')) rule.classes.push_back(name());
                    const bool hover = eat(':');
                    if (hover && name()!="hover") throw SyntaxError{"expected :hover"};
                    if (!eat('{')) throw SyntaxError{"expected '{'"};
                    while (!eat('}')) declaration(rule.props);
                    sheet.rules[{hover,rule.classes.size()}].push_back(std::move(rule));
                } else if (peek()>='A' && peek()<='Z') {
                    const auto index = sheet.records.size();
                    auto& rec = sheet.records.emplace_back();
                    if (!stack.empty()) rec.parent = stack.back();
                    rec.tag = name();
                    const auto& t = rec.tag;
                    if (t!="Box" && t!="Row" && t!="Col" && t!="Text" && t!="Button" && t!="Scroll" && t!="Canvas" && t!="Icon")
                        throw SyntaxError{"unknown tag"};
                    if (eat('#')) sheet.ids[name()] = index;
                    while (eat('.')) rec.classes.push_back(name());
                    if (!eat('{')) throw SyntaxError{"expected '{'"};
                    stack.push_back(index);
                } else if (!stack.empty()) declaration(sheet.records[stack.back()].props);
                else throw SyntaxError{"expected theme, selector or element"};
            }
            if (!stack.empty()) throw SyntaxError{"expected '}'"};
        }
    };

    std::string unquote(View v) {
        if (v.size()<2 || !v.starts_with('"') || !v.ends_with('"')) return std::string(v);
        std::string result;
        for (std::size_t i=1; i+1<v.size(); ++i) {
            if (v[i]!='\\') result += v[i];
            else {
                const auto c = v[++i];
                result += c=='n' ? '\n' : c=='t' ? '\t' : c;
            }
        }
        return result;
    }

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
            if (Document::parse_color(field(v,','),a) && Document::parse_color(v,b)) {
                vis.background = a;
                vis.background_to = b;
                vis.gradient_angle_deg = angle;
            }
        } else if (Document::parse_color(v,vis.background)) vis.background_to = Color::transparent();
    }
    void border(Visual& vis, View key, View v) {
        float width = 0;
        if (v!="none") {
            width = scalar(field(v));
            if (v.starts_with("solid")) field(v);
            if (!Document::parse_color(v,vis.border)) return;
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
        if (Document::parse_color(color,s.color)) vis.shadow = s;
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
        double duration{};
        std::string action{};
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
            else if (key=="clip" || key=="overflow") s.clip_children = v=="true" || v=="hidden";
            else if (key=="hidden" || key=="display") s.hidden = v=="true" || v=="none";
            else if (key=="background" || key=="bg") background(visual,v);
            else if (key=="border-width") visual.border_width = edges(v);
            else if (key=="border-color") (void)Document::parse_color(v,visual.border);
            else if (key=="radius" || key=="border-radius") visual.radius = scalar(v);
            else if (key=="border" || key.starts_with("border-")) border(visual,key,v);
            else if (key=="shadow" || key=="box-shadow") shadow(visual,v);
            else if (key=="text") text.content = unquote(v);
            else if (key=="path") path = unquote(v);
            else if (key=="svg") xml = unquote(v);
            else if (key=="stroke-width") icon.stroke_width = scalar(v);
            else if (key=="view-box") {
                const auto raw = unquote(v);
                View box = trim(raw);
                float a,b,w,h;
                if (!number(box,a) || !number(box=trim(box),b)) return;
                if (trim(box).empty()) { w=a; h=b; a=b=0; }
                else if (!number(box=trim(box),w) || !number(box=trim(box),h) || !trim(box).empty()) return;
                if (w>0 && h>0) {
                    icon.view_x=a; icon.view_y=b; icon.view_w=w; icon.view_h=h;
                }
            }
            else if (key=="color") (void)Document::parse_color(v,text.color);
            else if (key=="font-size") text.scale = scalar(v)/8;
            else if (key=="text-align") text.align = v=="center" ? TextAlign::Center :
                v=="right" || v=="end" ? TextAlign::End : TextAlign::Start;
            else if (key=="wrap") text.wrap = v=="true";
            else if (key=="underline") text.underline = v=="true";
            else if (key=="strikethrough") text.strikethrough = v=="true";
            else if (key=="line-height") text.line_height = scalar(v);
            else if (key=="content-padding") padding = edges(v);
            else if (key=="content-gap") gap = scalar(v);
            else if (key=="on-click") action = unquote(v);
            else if (key=="transition") duration = scalar(v)*(v.ends_with('s') && !v.ends_with("ms") ? 1. : .001);
        }
    };

    struct Actions {
        using Action = std::move_only_function<void(UINode*)>;
        using Default = std::move_only_function<void(View,UINode*)>;
        Names<std::shared_ptr<Action>> named;
        std::shared_ptr<Default> fallback;
    };

    struct State : Sheet, std::enable_shared_from_this<State> {
        Context& ctx;
        std::shared_ptr<Actions> actions;
        std::string theme;
        std::unordered_map<UINode*,std::size_t> nodes;

        State(Context& c, std::shared_ptr<Actions> a, View t) : ctx(c), actions(std::move(a)), theme(t) {}

        UINode* node(Entity e) const {
            auto* base = ctx.ecs().is_valid(e) ? ctx.ecs().get_component_raw<BaseComponent>(e) : nullptr;
            return base ? base->node : nullptr;
        }
        Record* lookup(UINode* n) {
            auto it = nodes.find(n);
            if (it==nodes.end()) return nullptr;
            auto& rec = records[it->second];
            return node(rec.entity)==n ? &rec : nullptr;
        }
        View token(View name) const {
            auto t = themes.find(theme);
            if (t==themes.end()) return {};
            auto it = t->second.find(name);
            return it==t->second.end() ? View{} : View(it->second);
        }
        std::string expand(View raw) const {
            std::string current(raw);
            for (int depth=0; depth<8 && current.contains("var("); ++depth) {
                View rest = current;
                std::string next;
                while (true) {
                    auto pos = rest.find("var(");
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
            return current.contains("var(") ? std::string{} : current;
        }

        void click(Entity e) {
            auto* n = node(e);
            auto* rec = lookup(n);
            if (!rec || rec->action.empty()) return;
            // Keep a running callback alive even if it rebinds itself or reloads the document.
            auto it = actions->named.find(rec->action);
            if (it!=actions->named.end() && *it->second) {
                auto fn = it->second;
                (*fn)(n);
            } else if (auto fn = actions->fallback; fn && *fn) {
                const auto action = rec->action;
                (*fn)(action,n);
            }
        }
        void events(Record& rec, UINode* n, bool hover) {
            const bool button = rec.tag=="Button";
            const bool click = button || !rec.action.empty();
            hover |= button;
            if (auto* h = ctx.get<CanHover>(n); h && rec.owns_hover) {
                h->enabled = hover;
                if (!hover) h->hovered = rec.hovered = false;
            } else if (hover) {
                rec.owns_hover = true;
                ctx.attach<CanHover>(n, CanHover{[weak=weak_from_this(),e=rec.entity](Entity,bool value) {
                    if (auto state = weak.lock()) {
                        if (auto* r = state->lookup(state->node(e))) {
                            r->hovered = value;
                            state->refresh(*r,true);
                        }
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
            auto* n = node(rec.entity);
            if (!n) return;
            Computed result{rec.base,{}};
            if (auto* p = n->parent) {
                const auto& s = p->style;
                result.available = {(s.width.unit==Length::Unit::Pixel ? s.width.value : p->box.width)-s.padding.horizontal(),
                                    (s.height.unit==Length::Unit::Pixel ? s.height.value : p->box.height)-s.padding.vertical()};
            }
            auto apply = [&](const Props& props) {
                for (const auto& [key,raw] : props) {
                    if (!raw.contains("var(")) result.apply(key,raw);
                    else if (auto value = expand(raw); !value.empty()) result.apply(key,trim(value));
                }
            };
            bool hover = false;
            for (const auto& [priority,group] : rules) {
                for (const auto& rule : group) {
                    if (!std::ranges::all_of(rule.classes,[&](const auto& c){ return std::ranges::contains(rec.classes,c); })) continue;
                    hover |= priority.first;
                    if (!priority.first || rec.hovered) apply(rule.props);
                }
            }
            apply(rec.props);
            rec.action = std::move(result.action);
            events(rec,n,hover);
            if (auto* content = node(rec.content)) {
                auto style = content->style;
                style.padding = result.padding;
                style.gap = result.gap;
                ctx.set_style(content,style);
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

        bool instantiate(UINode* parent) {
            for (std::size_t i=0; i<records.size(); ++i) {
                auto& r = records[i];
                auto* p = parent;
                if (r.parent!=View::npos) {
                    const auto& owner = records[r.parent];
                    p = node(owner.tag=="Scroll" ? owner.content : owner.entity);
                }
                if (!p) return false;
                UINode* n;
                if (r.tag=="Scroll") {
                    auto view = make_scroll_view(ctx,p);
                    if (!view.content) return false;
                    r.content = view.content->data.get_entity();
                    n = view.root;
                } else if (r.tag=="Text") n = ctx.create_text(p,"");
                else if (r.tag=="Button") n = ctx.create(p,{.mode=Mode::Row,.align=Align::Center,.justify=Justify::Center});
                else n = ctx.create(p,{.mode=r.tag=="Row" ? Mode::Row : r.tag=="Col" ? Mode::Column : Mode::Stack});
                if (!n) return false;
                r.entity = n->data.get_entity();
                r.base = n->style;
                nodes.emplace(n,i);
                if (r.tag=="Text") r.label = r.entity;
                if (r.tag=="Button") {
                    auto* label = ctx.create_text(n,"");
                    if (!label) return false;
                    r.label = label->data.get_entity();
                }
                r.is_icon = r.tag=="Icon";
                if (r.tag=="Canvas" || r.is_icon) ctx.attach<VectorCanvas>(n);
                refresh(r);
            }
            return true;
        }
    };
} // namespace

struct Document::Impl {
    std::shared_ptr<Actions> actions = std::make_shared<Actions>();
    std::shared_ptr<State> state;
};

Document::Document() : m_impl(std::make_unique<Impl>()) {}
Document::~Document() noexcept = default;
Document::Document(Document&&) noexcept = default;
Document& Document::operator=(Document&&) noexcept = default;

bool Document::load(Context& ctx, UINode* parent, View source, View theme, std::string* error) {
    if (!m_impl) m_impl = std::make_unique<Impl>();
    auto state = std::make_shared<State>(ctx,m_impl->actions,theme);
    m_impl->state.reset();
    Parser parser{source};
    try {
        parser.parse(*state);
        if (!state->instantiate(parent)) throw SyntaxError{"cannot create UI node"};
    } catch (SyntaxError e) {
        if (error) *error = "line " + std::to_string(parser.line) + ": " + e.message;
        return false;
    }
    if (error) error->clear();
    m_impl->state = std::move(state);
    return true;
}

void Document::set_theme(Context& ctx, View name) {
    if (!m_impl || !m_impl->state || &m_impl->state->ctx!=&ctx) return;
    auto& state = *m_impl->state;
    state.theme = name;
    for (auto& rec : state.records) state.refresh(rec);
}
View Document::theme() const noexcept {
    return m_impl && m_impl->state ? View(m_impl->state->theme) : View{};
}
void Document::set_class(Context& ctx, UINode* n, View cls, bool enabled) {
    if (!m_impl || !m_impl->state || &m_impl->state->ctx!=&ctx) return;
    auto& state = *m_impl->state;
    auto* rec = state.lookup(n);
    if (!rec) return;
    auto it = std::ranges::find(rec->classes,cls);
    if ((it!=rec->classes.end())==enabled) return;
    if (enabled) rec->classes.emplace_back(cls);
    else rec->classes.erase(it);
    state.refresh(*rec);
}
void Document::set_class(Context& ctx, View id, View cls, bool enabled) {
    set_class(ctx,find(ctx,id),cls,enabled);
}
bool Document::has_class(const Context& ctx, UINode* n, View cls) const noexcept {
    if (!m_impl || !m_impl->state || &m_impl->state->ctx!=&ctx) return false;
    auto* rec = m_impl->state->lookup(n);
    return rec && std::ranges::contains(rec->classes,cls);
}
UINode* Document::find(Context& ctx, View id) const noexcept {
    if (!m_impl || !m_impl->state || &m_impl->state->ctx!=&ctx) return nullptr;
    auto& state = *m_impl->state;
    if (id.starts_with('#')) id.remove_prefix(1);
    auto it = state.ids.find(id);
    return it==state.ids.end() ? nullptr : state.node(state.records[it->second].entity);
}
void Document::bind_action(View name, Actions::Action fn) {
    if (!m_impl) m_impl = std::make_unique<Impl>();
    m_impl->actions->named[std::string(name)] = std::make_shared<Actions::Action>(std::move(fn));
}
void Document::set_default_action(Actions::Default fn) {
    if (!m_impl) m_impl = std::make_unique<Impl>();
    m_impl->actions->fallback = std::make_shared<Actions::Default>(std::move(fn));
}
View Document::token_raw(View name) const noexcept {
    return m_impl && m_impl->state ? m_impl->state->token(name) : View{};
}
Color Document::token_color(View name, Color fallback) const noexcept {
    auto value = token_raw(name);
    for (int depth=0; depth<8 && value.starts_with("var(") && value.ends_with(')'); ++depth)
        value = token_raw(trim(value.substr(4,value.size()-5)));
    Color c;
    return parse_color(value,c) ? c : fallback;
}

} // namespace aui0::dsl

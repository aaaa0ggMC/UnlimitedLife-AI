#include <aui0/dsl.h>
#include <aui0/ui.h>
#include <alib0/storage/string_pool.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <deque>
#include <experimental/scope>
#include <format>
#include <list>
#include <map>
#include <ranges>
#include <span>
#include <stdexcept>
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

    bool structural(View key) {
        static constexpr View keys[]{"id","class","part","slot","width","height","padding","margin",
            "min-width","min-height","max-width","max-height","gap","grow","shrink","z-order","tooltip",
            "x","y","outset","rotation","opacity","scale","pivot","align","justify","clip","overflow",
            "hidden","display","transition"};
        return key.starts_with("on-") || key.starts_with("a-") || key.starts_with("style-") ||
            std::ranges::contains(keys,key);
    }
    using Datum = alib0::Data;
    bool numeric(const Datum& d) {
        auto v=d.try_value();
        return v && (v->is_int() || v->is_float());
    }
    double magnitude(const Datum& d) {
        auto v=d.try_value();
        if (!v) return 0;
        if (v->is_int()) return double(v->raw_int());
        if (v->is_float()) return v->raw_float();
        return v->is_bool() && v->raw_bool();
    }
    bool truth(const Datum& d) {
        if (auto v=d.try_value(); v && v->is_string()) {
            auto s=v->as_string_view();
            return !s.empty() && s!="false" && s!="0";
        }
        return d.is_array() || d.is_object() || magnitude(d)!=0;
    }
    std::string display(const Datum& d) {
        auto v=d.try_value();
        if (!v) return {};
        if (v->is_float()) return std::format("{}",v->raw_float());
        return std::string(v->as_string_view());
    }

    // Flat program: the operator stack reduces to indices, never owning subtrees.
    // The execution stack visits only the selected branch of ?:, && and ||.
    Datum evaluate(View src, std::function_ref<Datum(View)> read, bool syntax_only=false) {
        struct Expr { View op; int a=-1,b=-1,c=-1; };
        std::vector<Expr> code;
        std::vector<int> values;
        std::vector<View> ops;
        auto precedence=[](View op) {
            if (op=="!" || op=="neg") return 8;
            if (op=="*" || op=="/") return 7;
            if (op=="+" || op=="-") return 6;
            if (op=="<" || op==">" || op=="<=" || op==">=") return 5;
            if (op=="==" || op=="!=") return 4;
            if (op=="&&") return 3;
            if (op=="||") return 2;
            return int(op=="?:");
        };
        auto reduce=[&] {
            auto op=ops.back(); ops.pop_back();
            auto count=op=="?:" ? 3u : precedence(op)==8 ? 1u : 2u;
            if (!precedence(op) || values.size()<count) return false;
            auto i=values.size()-count;
            code.push_back({op,values[i],count>1 ? values[i+1] : -1,count>2 ? values[i+2] : -1});
            values.resize(i+1); values[i]=int(code.size()-1);
            return true;
        };
        bool operand=true;
        while (!(src=trim(src)).empty()) {
            if (ops.size()+code.size()>4096) return Datum{};
            auto ch=src.front();
            if (operand) {
                if (ch=='(' || ch=='!' || ch=='-') {
                    ops.push_back(ch=='-' ? View("neg") : src.substr(0,1)); src.remove_prefix(1); continue;
                }
                std::size_t len{};
                if (ch=='\'' || ch=='"') {
                    len=src.find(ch,1);
                    if (len==src.npos) return Datum{};
                    ++len;
                } else if ((ch>='0' && ch<='9') || ch=='.') {
                    double n{};
                    auto [end,ec]=std::from_chars(src.data(),src.data()+src.size(),n);
                    if (ec!=std::errc{} || !std::isfinite(n)) return Datum{};
                    len=end-src.data();
                } else len=std::min(src.size(),src.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789.[]"));
                if (!len) return Datum{};
                if (ch!='\'' && ch!='"' && ch!='.' && !(ch>='0' && ch<='9') &&
                    !ui::internal::valid_data_path(src.substr(0,len))) return Datum{};
                values.push_back(int(code.size())); code.push_back({src.substr(0,len)});
                src.remove_prefix(len); operand=false; continue;
            }
            auto op=src.substr(0,2);
            if (!precedence(op) || op=="?:") op=src.substr(0,1);
            src.remove_prefix(op.size());
            if (op==")" || op==":") {
                while (!ops.empty() && precedence(ops.back())) if (!reduce()) return Datum{};
                if (ops.empty() || ops.back()!=(op==")" ? "(" : "?")) return Datum{};
                ops.pop_back();
                if (op==":") { ops.push_back("?:"); operand=true; }
                continue;
            }
            int level=op=="?" ? 2 : precedence(op);
            if (!level || level==8) return Datum{};
            while (!ops.empty() && precedence(ops.back())>=level) if (!reduce()) return Datum{};
            ops.push_back(op); operand=true;
        }
        if (operand) return Datum{};
        while (!ops.empty()) if (!reduce()) return Datum{};
        if (values.size()!=1) return Datum{};
        if (syntax_only) return Datum(true);
        std::vector<std::pair<int,int>> work{{values.back(),0}};
        std::vector<Datum> stack;
        while (!work.empty()) {
            auto [i,state]=work.back(); work.pop_back();
            auto [op,a,b,c]=code[i];
            if (a<0) {
                if (op.front()=='\'' || op.front()=='"') stack.emplace_back(op.substr(1,op.size()-2));
                else if (op=="true" || op=="false") stack.emplace_back(op=="true");
                else if ((op.front()>='0' && op.front()<='9') || op.front()=='.') stack.push_back(ui::internal::literal<double>(op));
                else stack.push_back(read(op));
            } else if (!state) {
                work.emplace_back(i,1); work.emplace_back(a,0);
            } else if (state==1) {
                auto& x=stack.back();
                if (op=="!") x=!truth(x);
                else if (op=="neg") {
                    if (!numeric(x)) return Datum{};
                    if (x.value().is_int() && x.value().raw_int()!=INT64_MIN) x=-x.value().raw_int();
                    else x=-magnitude(x);
                }
                else if (c>=0) { work.emplace_back(truth(x) ? b : c,0); stack.pop_back(); }
                else if ((op=="&&" && !truth(x)) || (op=="||" && truth(x))) x=truth(x);
                else { work.emplace_back(i,2); work.emplace_back(b,0); }
            } else {
                auto y=std::move(stack.back()); stack.pop_back();
                auto& x=stack.back();
                const auto l=magnitude(x), r=magnitude(y);
                bool nums=numeric(x) && numeric(y);
                if (op=="&&" || op=="||") x=truth(y);
                else if (op=="==" || op=="!=") x=(op=="==")== (nums ? l==r : x==y);
                else if (op=="<") x=nums ? l<r : display(x)<display(y);
                else if (op==">") x=nums ? l>r : display(x)>display(y);
                else if (op=="<=") x=nums ? l<=r : display(x)<=display(y);
                else if (op==">=") x=nums ? l>=r : display(x)>=display(y);
                else if (op=="+" && !nums) x=display(x)+display(y);
                else if (!nums || (op=="/" && r==0)) return Datum{};
                else {
                    double result=op=="+" ? l+r : op=="-" ? l-r : op=="*" ? l*r : l/r;
                    if (!std::isfinite(result)) return Datum{};
                    if (op!="/" && x.value().is_int() && y.value().is_int() && std::abs(result)<0x1p53) x=std::int64_t(result);
                    else x=result;
                }
            }
        }
        return std::move(stack.back());
    }
    bool valid_expression(View source) {
        return truth(evaluate(source,[](View) { return Datum{}; },true));
    }
    struct PropBinding {
        const ui::internal::Field* field;
        View raw;
        Datum last;
    };
    struct Op {
        View tag;
        std::vector<alib0::dsl::Argument> args{};
        std::size_t end{};
        std::string attr(View key, View fallback = {}) const {
            for (auto& a : args) if (a.key==key) return a.value.to<std::string>();
            return std::string(fallback);
        }
    };
    using PropSchema = Names<std::string>;
    struct Prototype {
        alib0::StringPool strings;
        std::vector<Op> ops;
        PropSchema inputs;
        Classes references;
        std::string name;
    };
    using Code = std::shared_ptr<const Prototype>;
    struct Instance {
        Entity host{},root{};
        Code proto;
        Names<std::string> props;
        Names<std::string> inputs;
        Index<Entity> parts,slots;
        std::set<std::string> projected;
        Code caller;
        std::size_t call_site{};
        Entity caller_host{};
        std::string binding;
        Classes dependencies;
        std::uint64_t epoch{};
    };
    struct Request {
        std::string name;
        Names<std::string> props;
        std::set<std::string> projected;
        Entity result{};
        bool staging{};
        Entity previous{};
        bool replay{};
        Index<std::size_t> staged_ids;
        std::vector<Entity> mounts;
    };
    struct Row {
        std::string path;
        std::size_t index{};
        Entity root{},domain{};
    };
    struct Env {
        Entity domain{};
        std::weak_ptr<Instance> local;
        Names<std::pair<std::shared_ptr<Row>,bool>> aliases;
    };
    using Edge=std::pair<Entity,std::string>;
    using EdgesRead=std::set<Edge>;
    struct Block {
        std::size_t order{},pc{};
        Entity parent{};
        Code code;
        Env env;
        Index<std::shared_ptr<Row>> rows;
        EdgesRead edges;
    };
    struct Record {
        Env env;
        std::size_t order{};
        EdgesRead edges;
        View model,show,control;
        bool show_hidden{},style_hidden{},writing_model{};
        std::optional<bool> explicit_visible;
        std::shared_ptr<Instance> instance;
        std::shared_ptr<const alib0::StringPool> strings;
        View tag, id_template, class_template;
        std::string action, hover_enter, hover_leave;
        std::string id, class_value;
        Classes classes;
        std::vector<std::pair<View,View>> props;
        std::vector<PropBinding> bindings;
        Entity entity{}, label{}, content{};
        UINode* raw_node{};
        Style base{};
        bool cpp_part{}, chained_hover{};
        std::size_t intrinsic_classes{};
        std::uint16_t overrides{};
        bool alive{}, hovered{}, has_hover_style{}, transitioning{}, owns_hover{}, owns_click{}, is_icon{};
    };
    struct Sheet {
        Names<Names<std::string>> themes;
        // Iteration order is (hover, specificity, source order).
        std::map<std::pair<bool,std::size_t>,std::vector<Rule>> rules;
        Index<std::size_t> ids;
        // Widget factories register parts while mount() holds its root record.
        std::deque<Record> records;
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
        std::array<std::string,std::size(event_descriptors)> actions{};
        std::optional<std::string> part {};
        std::string path{}, xml{}, tooltip{};
        SvgIconOptions icon{};

        void apply(View key, View v) {
            // 比较固定长度的属性名，便于编译器按长度合并分支并内联短字面量比较。
            auto is = [key]<std::size_t N>(const char (&name)[N]) {
                return key.size() == N - 1 && std::char_traits<char>::compare(key.data(),name,N - 1) == 0;
            };
            auto& s = style;
            if (is("z-order")) {
                if (v.empty()) return;
                std::int32_t z{};
                const auto [end, ec] = std::from_chars(v.data(), v.data()+v.size(), z);
                if (ec == std::errc{} && end == v.data()+v.size()) s.z_order = z;
            }
            else if (is("tooltip")) tooltip = v;
            else if (is("width")) s.width = length(v);
            else if (is("height")) s.height = length(v);
            else if (is("min-width")) s.min.width = bound(v,false,available.width);
            else if (is("min-height")) s.min.height = bound(v,false,available.height);
            else if (is("max-width")) s.max.width = bound(v,true,available.width);
            else if (is("max-height")) s.max.height = bound(v,true,available.height);
            else if (is("padding")) s.padding = edges(v);
            else if (is("margin")) s.margin = edges(v);
            else if (is("gap")) s.gap = scalar(v);
            else if (is("grow")) s.grow = scalar(v);
            else if (is("shrink")) s.shrink = scalar(v);
            else if (is("x")) s.x = scalar(v);
            else if (is("y")) s.y = scalar(v);
            else if (is("outset")) s.outset = scalar(v);
            else if (is("rotation")) s.rotation = scalar(v);
            else if (is("opacity")) s.opacity = scalar(v);
            else if (is("scale") || is("pivot")) {
                const auto a = scalar(field(v));
                (is("scale") ? s.scale : s.pivot) = Point{a, v.empty() ? a : scalar(v)};
            } else if (is("align")) s.align = v=="start" ? Align::Start : v=="center" ? Align::Center :
                v=="end" ? Align::End : Align::Stretch;
            else if (is("justify")) s.justify = v=="center" ? Justify::Center : v=="end" ? Justify::End :
                v=="space-between" ? Justify::SpaceBetween : Justify::Start;
            else if (is("clip") || is("overflow")) s.clip_children = v=="true" || v=="hidden" || v=="scroll" || v=="auto";
            else if (is("hidden") || is("display")) s.hidden = v=="true" || v=="none";
            else if (is("background") || is("bg")) background(visual,v);
            else if (is("border-width")) visual.border_width = edges(v);
            else if (is("border-color")) (void)parse_color(v,visual.border);
            else if (is("radius") || is("border-radius")) visual.radius = scalar(v);
            else if (is("border") || key.starts_with("border-")) border(visual,key,v);
            else if (is("shadow") || is("box-shadow")) shadow(visual,v);
            else if (is("text")) text.content = v;
            else if (is("path")) path = v;
            else if (is("svg")) xml = v;
            else if (is("stroke-width")) icon.stroke_width = scalar(v);
            else if (is("view-box")) {
                View box = trim(v);
                float a,b,w,h;
                if (!number(box,a) || !number(box=trim(box),b)) return;
                if (trim(box).empty()) { w=a; h=b; a=b=0; }
                else if (!number(box=trim(box),w) || !number(box=trim(box),h) || !trim(box).empty()) return;
                if (w>0 && h>0) {
                    icon.view_x=a; icon.view_y=b; icon.view_w=w; icon.view_h=h;
                }
            }
            else if (is("color")) (void)parse_color(v,text.color);
            else if (is("font-size")) text.scale = scalar(v)/8;
            else if (is("text-align")) text.align = v=="center" ? TextAlign::Center :
                v=="right" || v=="end" ? TextAlign::End : TextAlign::Start;
            else if (is("wrap")) text.wrap = v=="true";
            else if (is("underline")) text.underline = v=="true";
            else if (is("strikethrough")) text.strikethrough = v=="true";
            else if (is("line-height")) text.line_height = scalar(v);
            else if (is("content-padding")) padding = edges(v);
            else if (is("content-gap")) gap = scalar(v);
            else if (is("scrollbar")) show_scrollbar = !(v=="false" || v=="none" || v=="hidden");
            else if (is("wheel-step")) wheel_step = scalar(v);
            else if (is("part")) part = v;
            else if (key.starts_with("on-")) {
                if (auto k = event_kind(key.substr(3))) actions[std::size_t(*k)] = v;
            }
            else if (is("transition")) duration = scalar(v)*(v.ends_with('s') && !v.ends_with("ms") ? 1. : .001);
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
        Names<Code> templates;
        std::shared_ptr<Instance> instance(Entity e) {
            auto* r = lookup(node(e));
            return r ? r->instance : nullptr;
        }
        Actions actions;
        Index<std::string> mounts, vars;
        Context::MountResolver mount_resolver;
        Index<Context::TagFactory> custom_tags;
        Index<std::vector<Entity>> template_deps;
        Index<std::vector<std::move_only_function<void(View)>>> var_watchers;
        std::string theme;
        std::unordered_map<const UINode*,std::size_t> nodes;
        std::vector<std::size_t> free_list;
        std::uint32_t applying_depth{};
        std::size_t serial{},refresh_count{};
        std::map<std::size_t,std::shared_ptr<Block>> blocks;
        std::map<Entity,std::set<std::size_t>> owned;
        struct Subscribers {
            std::set<Entity> records;
            std::set<std::size_t> blocks;
        };
        std::map<Edge,Subscribers> reverse;
        Subscribers pending;
        bool processing{};

        template<class Id> void subscribe(EdgesRead& old, EdgesRead next, Id id) {
            auto members=[](Subscribers& s) -> auto& {
                if constexpr (std::same_as<Id,Entity>) return s.records;
                else return s.blocks;
            };
            for (auto& e : old) if (!next.contains(e)) {
                auto i=reverse.find(e);
                if (i==reverse.end()) continue;
                members(i->second).erase(id);
                if (i->second.records.empty() && i->second.blocks.empty()) reverse.erase(i);
            }
            for (auto& e : next) if (!old.contains(e)) members(reverse[e]).insert(id);
            old=std::move(next);
        }
        void forget(std::size_t id) {
            auto i=blocks.find(id);
            if (i==blocks.end()) return;
            auto& b=*i->second;
            subscribe(b.edges,{},id);
            auto it=owned.find(b.parent);
            if (it!=owned.end()) {
                it->second.erase(id);
                if (it->second.empty()) owned.erase(it);
            }
            blocks.erase(i);
        }
        void forget_children(Entity parent) {
            while (owned.contains(parent)) forget(*owned.at(parent).begin());
        }
        static Entity domain_of(const Env& env,View name) {
            auto i=env.aliases.find(name.substr(0,name.find_first_of(".[")));
            return i==env.aliases.end() ? env.domain : i->second.first->domain;
        }
        static std::optional<std::string> path_of(const Env& env, View name) {
            if (name.starts_with("self.data.")) name.remove_prefix(5);
            if (name.starts_with("data.")) return std::string(name.substr(5));
            auto head=name.substr(0,name.find_first_of(".["));
            if (auto i=env.aliases.find(head); i!=env.aliases.end() && !i->second.second)
                return i->second.first->path+std::string(name.substr(head.size()));
            return {};
        }
        Datum eval(View expr,const Env& env,EdgesRead* edges=nullptr) const {
            return evaluate(expr,[&](View name) -> Datum {
                if (auto path=path_of(env,name)) {
                    auto domain=domain_of(env,name);
                    if (edges) edges->emplace(domain,*path);
                    return ctx.handle(domain).get_data(*path).value_or(Datum{});
                }
                if (auto i=env.aliases.find(name); i!=env.aliases.end()) return Datum(std::int64_t(i->second.first->index));
                if (auto local=env.local.lock()) {
                    auto key=name.starts_with("props.") ? name.substr(6) : name;
                    if (auto p=local->props.find(key); p!=local->props.end()) {
                        if (edges) edges->emplace(local->host,"@props."+p->first);
                        auto& type=local->proto->inputs.at(p->first);
                        if (type=="bool") return ui::internal::literal<bool>(p->second);
                        if (type!="string") return ui::internal::literal<double>(p->second);
                        return Datum(p->second);
                    }
                }
                if (edges) edges->emplace(Entity{},name);
                auto it=vars.find(name);
                return it==vars.end() ? Datum{} : Datum(it->second);
            });
        }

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
            subscribe(r.edges,{},r.entity);
            forget_children(r.entity);
            if (r.instance && r.instance->host==r.entity) {
                for (auto& dep : r.instance->dependencies) {
                    if (auto it=template_deps.find(dep); it!=template_deps.end()) {
                        std::erase(it->second,r.entity);
                        if (it->second.empty()) template_deps.erase(it);
                    }
                }
            }
            if (!r.id.empty()) {
                if (auto it = ids.find(r.id); it != ids.end() && it->second == idx) ids.erase(it);
            }
            if (r.raw_node) {
                if (auto it = nodes.find(r.raw_node); it != nodes.end() && it->second == idx) nodes.erase(it);
            }
            r = Record{};
            r.alive = false;
            try { free_list.push_back(idx); } catch (...) {}
        }

        void bind_node(std::size_t idx, UINode* n) {
            auto& r = records[idx];
            if (auto* part = lookup(n); part && part->cpp_part) {
                r.classes = std::move(part->classes);
                r.intrinsic_classes = r.classes.size();
                r.owns_hover = part->owns_hover;
                r.chained_hover = part->chained_hover;
                auto* guard = ctx.get<RecordGuard>(n);
                release(std::exchange(guard->index, idx));
                r.entity = n->data.get_entity();
                r.raw_node = n;
                r.base = n->style;
                nodes.emplace(n, idx);
                return;
            }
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

        std::string resolve_value(View raw, Classes* deps = nullptr, const Env* env=nullptr, EdgesRead* reads=nullptr) const {
            std::string current;
            while (true) {
                const auto begin = raw.find("{{");
                if (begin==View::npos) break;
                const auto end = raw.find("}}",begin+2);
                if (end==View::npos) break;
                current += raw.substr(0,begin);
                const auto name = trim(raw.substr(begin+2,end-begin-2));
                if (env) current+=display(eval(name,*env,reads));
                else {
                    if (deps && !std::ranges::contains(*deps,name)) deps->emplace_back(name);
                    if (auto it = vars.find(name); it!=vars.end()) current += it->second;
                }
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

        bool dispatch(Entity e, std::string action) {
            auto* n = node(e);
            if (!n || action.empty()) return false;
            // Keep a running callback alive even if it rebinds itself or reloads the document.
            auto it = actions.named.find(action);
            if (it!=actions.named.end() && *it->second) {
                auto fn = it->second;
                (*fn)(n);
            } else if (auto fn = actions.fallback; fn && *fn) {
                (*fn)(action,n);
            } else return false;
            return true;
        }
        void events(Record& rec, UINode* n, bool hover_style, bool tooltip) {
            const bool button = rec.tag=="Button";
            const bool click = button || !rec.action.empty();
            rec.has_hover_style = hover_style || button;
            const bool hover = tooltip || rec.has_hover_style || !rec.hover_enter.empty() || !rec.hover_leave.empty();
            if (auto* h = ctx.get<CanHover>(n); h && rec.owns_hover) {
                if (!rec.chained_hover) {
                    h->enabled = hover;
                    if (!hover) h->hovered = rec.hovered = false;
                }
            } else if (hover) {
                rec.owns_hover = true;
                rec.chained_hover = h != nullptr;
                if (!h) {
                    ctx.attach<CanHover>(n);
                    h = ctx.get<CanHover>(n);
                }
                h->on_hover = [weak=weak_from_this(),e=rec.entity,base=std::move(h->on_hover)](Entity id,bool value) mutable {
                    if (base) base(id,value);
                    if (auto state = weak.lock()) {
                        if (!state->ctx.in_native_adapter())
                            state->ctx.emit_event(e,value ? EventKind::Enter : EventKind::Leave,RelatedEvent{});
                        if (auto* r = state->lookup(state->node(e))) {
                            r->hovered = value;
                            if (r->has_hover_style) state->refresh(*r,true);
                        }
                    }
                };
            }
            if (auto* c = ctx.get<CanClick>(n); c && rec.owns_click) c->enabled = c->blocks_pointer = click;
            else if (click && !c) {
                rec.owns_click = true;
                ctx.attach<CanClick>(n, CanClick{[weak=weak_from_this(),e=rec.entity](Entity,Point p) {
                    if (auto state = weak.lock(); state && !state->ctx.in_native_adapter())
                        state->ctx.emit_event(e,EventKind::Click,PointerEvent{p});
                }});
            }
        }
        Datum bound(const ui::internal::Field& f,View raw,const Env& env,EdgesRead* reads=nullptr) const {
            if (raw.starts_with("{{") && raw.find("}}") == raw.size()-2) {
                auto d=eval(raw.substr(2,raw.size()-4),env,reads);
                if (auto v=d.try_value(); v && v->is_string()) return f.literal(v->as_string_view());
                return d;
            }
            return f.literal(resolve_value(raw,nullptr,&env,reads));
        }
        void sync_control(Record& rec, const Datum& d) {
            auto* v=d.try_value();
            auto* n=node(rec.entity);
            if (!v || !n) return;
            if (v->is_string()) {
                auto s=v->as_string_view();
                if (auto* t=ctx.get<TextInputState>(n); t && t->value!=s) set_input_text(ctx,n,std::string(s));
                if (auto* t=ctx.get<TextAreaState>(n); t && t->value!=s) set_text_area_value(ctx,n,std::string(s));
                if (auto* t=ctx.get<ComboBoxState>(n); t && t->value!=s) set_combo_box_value(ctx,n,std::string(s));
            } else if (v->is_bool()) {
                if (auto* t=ctx.get<CheckboxState>(n); t && t->checked!=truth(d)) set_checked(ctx,n,truth(d));
                if (auto* t=ctx.get<SwitchState>(n); t && t->on!=truth(d)) set_switched(ctx,n,truth(d),false,false);
            } else if (numeric(d)) {
                auto x=magnitude(d);
                if (auto* t=ctx.get<SliderState>(n); t && t->value!=float(x)) set_slider_value(ctx,n,float(x));
                if (ctx.get<DragState>(n) && drag_value_double(ctx,n)!=x) set_drag_value(ctx,n,x);
                if (auto* t=ctx.get<NumberInputState>(n); t && t->value!=x) set_number_value(ctx,n,x);
            }
        }
        void refresh(Record& rec, bool animate = false, Request* stage = nullptr) {
            if (!rec.alive) return;
            auto* n = node(rec.entity);
            if (!n) return;
            struct ApplyGuard {
                std::uint32_t& d;
                explicit ApplyGuard(std::uint32_t& depth) noexcept : d(depth) { ++d; }
                ~ApplyGuard() noexcept { --d; }
            } guard{applying_depth};
            ++refresh_count;
            EdgesRead reads;
            auto resolve=[&](View raw){ return resolve_value(raw,nullptr,&rec.env,&reads); };
            if (auto use=rec.instance; use && !use->inputs.empty()) {
                auto props=use->props;
                for (auto& [key,raw]:use->inputs) props[key]=resolve(raw);
                if (props!=use->props) {
                    use->props.swap(props);
                    if (!valid_inputs(*use)) use->props.swap(props);
                    else for (auto& [name,value]:use->props) if (props.at(name)!=value)
                        enqueue_props(use->host,name);
                }
            }
            if (!rec.control.empty()) {
                auto raw=rec.control;
                if (raw.starts_with("{{") && raw.find("}}") == raw.size()-2)
                    sync_control(rec,eval(raw.substr(2,raw.size()-4),rec.env,&reads));
                else sync_control(rec,Datum(resolve(raw)));
            } else if (!rec.model.empty()) {
                auto value=eval(rec.model,rec.env,&reads);
                if (!rec.writing_model) sync_control(rec,value);
                ctx.watch_control(rec.entity);
            }
            rec.show_hidden=!rec.show.empty() && !truth(eval(rec.show,rec.env,&reads));
            if (!rec.id_template.empty()) {
                auto id = resolve(rec.id_template);
                if (rec.id!=id) {
                    const auto index = nodes.at(n);
                    if (auto it = ids.find(rec.id); it!=ids.end() && it->second==index) ids.erase(it);
                    rec.id = std::move(id);
                    if (!rec.id.empty()) (stage ? stage->staged_ids : ids)[rec.id] = index;
                }
            }
            if (!rec.class_template.empty()) {
                const bool dynamic = dynamic_value(rec.class_template);
                auto value = dynamic ? resolve(rec.class_template) : std::string{};
                if (!dynamic || value != rec.class_value) {
                    if (dynamic) rec.class_value = std::move(value);
                    View names = trim(dynamic ? View(rec.class_value) : rec.class_template);
                    // 静态 class 只拆分一次，后续保留 set_class 的运行时修改。
                    if (!dynamic) rec.class_template = {};
                    rec.classes.resize(rec.intrinsic_classes);
                    while (!names.empty()) {
                        auto cls = names.substr(0,names.find_first_of(spaces));
                        if (!std::ranges::contains(rec.classes,cls)) rec.classes.emplace_back(cls);
                        names = trim(names.substr(cls.size()));
                    }
                }
            }
            if (rec.tag == "Overlay") {
                n = node(rec.content);
                if (!n) return;
            }
            if (rec.cpp_part && rules.empty()) return;
            Computed result{rec.cpp_part ? n->style : rec.base,{}};
            if (rec.cpp_part) {
                if (auto* v = ctx.get<Visual>(n)) result.visual = *v;
                if (auto* t = ctx.get<Text>(n)) result.text = *t;
            }
            if (rec.tag=="TextInput" || rec.tag=="Checkbox" || rec.tag=="Switch" ||
                rec.tag=="TextArea" || rec.tag=="Details" || rec.tag=="NumberInput" ||
                rec.tag=="Select" || rec.tag=="RadioGroup" || rec.tag=="Dialog" ||
                rec.tag=="ComboBox" || rec.tag=="Drag" || rec.tag=="Slider" || rec.tag=="Separator" ||
                rec.tag=="ListBox" || rec.tag=="MenuBar" || rec.tag=="Table") {
                if (const auto* base_v = ctx.get<Visual>(n)) result.visual = *base_v;
            }
            if (auto* p = n->parent) {
                const auto& s = p->style;
                result.available = {(s.width.unit==Length::Unit::Pixel ? s.width.value : p->box.width)-s.padding.horizontal(),
                                    (s.height.unit==Length::Unit::Pixel ? s.height.value : p->box.height)-s.padding.vertical()};
            }
            auto apply = [&](const auto& props) {
                for (const auto& [key,raw] : props) {
                    if (key.starts_with("on-") ||
                        !dynamic_value(raw)) result.apply(key,raw);
                    else {
                        auto value = resolve(raw);
                        if (raw.contains("{{")) result.apply(key,value);
                        else if (!value.empty()) result.apply(key,trim(value));
                    }
                }
            };
            bool hover = false, matched = false;
            for (const auto& [priority,group] : rules) {
                if (rec.classes.empty()) break;
                for (const auto& rule : group) {
                    if (!std::ranges::all_of(rule.classes,[&](const auto& c){ return std::ranges::contains(rec.classes,c); })) continue;
                    hover |= priority.first;
                    if (!priority.first || rec.hovered) {
                        matched = true;
                        apply(rule.props);
                    }
                }
            }
            apply(rec.props);
            if (!rec.bindings.empty()) {
                Datum patch;
                for (auto& binding : rec.bindings) {
                    auto value=bound(*binding.field,binding.raw,rec.env,&reads);
                    if (value!=binding.last) patch[binding.field->name]=std::move(value);
                }
                if (!patch.is_null()) {
                    auto h=ctx.handle(rec.entity);
                    if (!h.set_props(patch,ctx.m_event_reporter) || !h.raw()) return;
                    for (auto& binding:rec.bindings) if (auto d=patch.try_object()->at_ptr(binding.field->name)) binding.last=*d;
                }
            }
            subscribe(rec.edges,std::move(reads),rec.entity);
            if (rec.cpp_part && !matched) {
                if (hover || rec.owns_hover) events(rec,n,hover,false);
                return;
            }
            if (result.part) ctx.set_part(n,*result.part);
            for (std::size_t i=0; i<result.actions.size(); ++i)
                ctx.set_event_action(rec.entity,EventKind(i),result.actions[i]);
            rec.action = std::move(result.actions[std::size_t(EventKind::Click)]);
            rec.hover_enter = std::move(result.actions[std::size_t(EventKind::Enter)]);
            rec.hover_leave = std::move(result.actions[std::size_t(EventKind::Leave)]);
            events(rec,n,hover,!result.tooltip.empty());
            if (!result.tooltip.empty()) {
                if (stage) throw std::invalid_argument("tooltip requires staged portal support");
                attach_tooltip(ctx,n,std::move(result.tooltip));
                if (auto* tip = ctx.get<TooltipState>(n); tip && rec.hovered)
                    ctx.set_overlay_open(tip->bubble,true);
            } else if (auto* tip = ctx.get<TooltipState>(n); tip && !rec.cpp_part) {
                ctx.set_text(ctx.resolve(tip->label), "");
                ctx.set_overlay_open(tip->bubble,false);
            }
            if (rec.tag == "Overlay") ctx.set_overlay_z(rec.content,result.style.z_order);
            if (rec.tag == "ComboBox") {
                if (auto* box = ctx.get<ComboBoxState>(n)) ctx.set_overlay_z(box->popup, result.style.z_order);
            }
            if (rec.tag == "Select") {
                if (auto* sel = ctx.get<SelectState>(n)) ctx.set_overlay_z(sel->popup,result.style.z_order);
            }
            if (auto* content = node(rec.content); content && ctx.get<ScrollViewState>(n)) {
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
            if (rec.overrides && !rec.cpp_part) {
                if ((rec.overrides & OvHidden) && rec.show.empty()) result.style.hidden = old.hidden;
                if (rec.overrides & OvWidth) result.style.width = old.width;
                if (rec.overrides & OvHeight) result.style.height = old.height;
                if (rec.overrides & OvOpacity) result.style.opacity = old.opacity;
                if (rec.overrides & OvOffsetX) result.style.x = old.x;
                if (rec.overrides & OvOffsetY) result.style.y = old.y;
                if (rec.overrides & OvScale) result.style.scale = old.scale;
                if (rec.overrides & OvRotation) result.style.rotation = old.rotation;
                if ((rec.overrides & OvText) && text) result.text.content = text->content;
            }
            if (rec.tag == "Dialog") result.style.hidden = true;
            if (!rec.show.empty()) {
                rec.style_hidden=result.style.hidden;
                result.style.hidden=rec.show_hidden || rec.style_hidden || !rec.explicit_visible.value_or(true);
                if (result.style.hidden && !old.hidden) {
                    auto entity=rec.entity;
                    ctx.set_visible(n,false);
                    if (node(entity)!=n) return;
                }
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
            if (auto* link = ctx.get<ui::internal::NativeLink>(n)) {
                link->base = result.visual;
                result.visual = link->compose();
                if (auto* current = ctx.get<Visual>(n); current && *current != result.visual) {
                    *current = result.visual;
                    ctx.invalidate_paint(n);
                }
            } else if (vis || result.visual!=Visual{} || result.duration>0) ctx.set_visual(n,result.visual);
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

        static std::string_view prop_of(const Record& r, std::string_view key) noexcept {
            for (const auto& [k, v] : r.props)
                if (k == key) return v;
            return {};
        }

        static std::vector<std::string_view> split_csv(std::string_view sv) {
            std::vector<std::string_view> out;
            std::size_t pos = 0;
            while (pos <= sv.size()) {
                const auto comma = sv.find(',', pos);
                auto tok = sv.substr(pos, comma == std::string_view::npos ? sv.size() - pos : comma - pos);
                while (!tok.empty() && tok.front() == ' ') tok.remove_prefix(1);
                while (!tok.empty() && tok.back() == ' ') tok.remove_suffix(1);
                if (!tok.empty()) out.push_back(tok);
                if (comma == std::string_view::npos) break;
                pos = comma + 1;
            }
            return out;
        }

        UINode* mount(std::size_t idx, UINode* p) {
            if (!p) return nullptr;
            auto& r = records[idx];
            UINode* n = nullptr;
            UINode* mount_target = nullptr;
            const bool scrollable = is_scrollable_record(r);
            if (r.tag=="Overlay") {
                n = ctx.create(p,{.hidden=true});
                if (!n) return nullptr;
                const auto side = prop_of(r,"side")=="viewport" ? OverlaySide::Viewport : OverlaySide::Center;
                mount_target = ctx.create_overlay(n,{.kind=OverlayKind::Surface,.side=side});
                if (!mount_target) {
                    ctx.remove(n);
                    return nullptr;
                }
                r.content = mount_target->data.get_entity();
                ctx.attach<ContentSlot>(n, ContentSlot{r.content});
            } else if (scrollable) {
                auto view = make_scroll_view(ctx,p);
                if (!view.content) return nullptr;
                if (r.tag=="Row" || r.tag=="Stack" || r.tag=="Box") {
                    auto cs = view.content->style;
                    cs.mode = r.tag=="Row" ? Mode::Row : Mode::Stack;
                    ctx.set_style(view.content, cs);
                }
                r.content = view.content->data.get_entity();
                n = view.root;
                mount_target = view.content;
            } else if (r.tag=="Separator") {
                SeparatorOptions o;
                o.label = prop_of(r,"label");
                if (o.label.empty()) o.label = prop_of(r,"text");
                if (prop_of(r,"orientation")=="vertical" || prop_of(r,"vertical")=="true")
                    o.orientation = SeparatorOrientation::Vertical;
                if (auto v = prop_of(r,"thickness"); !v.empty()) o.thickness = scalar(v);
                (void)parse_color(prop_of(r,"color"), o.color);
                n = make_separator(ctx,p,std::move(o));
            } else if (r.tag=="ListBox") {
                ListBoxOptions o;
                o.multi_select = prop_of(r,"multi-select")=="true";
                o.disabled = prop_of(r,"disabled")=="true";
                if (auto v = prop_of(r,"selected"); !v.empty()) std::from_chars(v.data(),v.data()+v.size(),o.selected);
                if (auto v = prop_of(r,"height"); !v.empty()) o.height = scalar(v);
                auto items = prop_of(r,"items");
                if (items.empty()) items = prop_of(r,"options");
                n = make_list_box(ctx,p,split_csv(items),std::move(o));
                mount_target = ctx.content_node(n);
                if (mount_target) r.content = mount_target->data.get_entity();
            } else if (r.tag=="TreeNode") {
                TreeNodeOptions o;
                o.open = prop_of(r,"open")=="true";
                o.leaf = prop_of(r,"leaf")=="true";
                o.selected = prop_of(r,"selected")=="true";
                o.disabled = prop_of(r,"disabled")=="true";
                if (auto v = prop_of(r,"indent"); !v.empty()) o.indent = scalar(v);
                auto title = prop_of(r,"label");
                if (title.empty()) title = prop_of(r,"text");
                n = make_tree_node(ctx,p,std::string(title),std::move(o));
                mount_target = tree_node_content(ctx,n);
                if (mount_target) r.content = mount_target->data.get_entity();
            } else if (r.tag=="ColorEdit") {
                ColorEditOptions o;
                o.alpha = prop_of(r,"alpha")!="false";
                o.disabled = prop_of(r,"disabled")=="true";
                (void)parse_color(prop_of(r,"value"),o.value);
                n = make_color_edit(ctx,p,std::move(o));
            } else if (r.tag=="MenuBar") {
                // menus="File:Open=open,Save=save,-,Quit=quit;Edit:Copy=copy"
                std::vector<MenuSpec> menus;
                auto spec = prop_of(r,"menus");
                while (!spec.empty()) {
                    auto group = field(spec,';');
                    auto title = field(group,':');
                    if (title.empty()) continue;
                    auto& menu = menus.emplace_back();
                    menu.title = title;
                    for (auto entry : split_csv(group)) {
                        auto& item = menu.items.emplace_back();
                        item.label = field(entry,'=');
                        item.separator = item.label=="-";
                        if (!entry.empty()) item.on_click = [weak=weak_from_this(),idx,name=std::string(entry)] {
                            if (auto rt = weak.lock(); rt && idx < rt->records.size() && rt->records[idx].alive) {
                                const auto e = rt->records[idx].entity;
                                rt->ctx.invoke_action(name,e,{EventKind::Click,e,rt->ctx.time(),rt->ctx.modifiers(),PointerEvent{}});
                            }
                        };
                    }
                }
                n = make_menu_bar(ctx,p,std::move(menus));
            } else if (r.tag=="Table") {
                TableOptions o;
                o.striped = prop_of(r,"striped")!="false";
                o.bordered = prop_of(r,"bordered")!="false";
                if (auto v = prop_of(r,"max-height"); !v.empty()) o.max_height = scalar(v);
                std::vector<TableColumn> columns;
                for (auto col : split_csv(prop_of(r,"columns"))) {
                    auto title = field(col,':');
                    columns.push_back({std::string(title),scalar(col),prop_of(r,"sortable")!="false"});
                }
                n = make_table(ctx,p,std::move(columns),std::move(o));
                auto rows = prop_of(r,"rows");
                while (!rows.empty()) table_add_row(ctx,n,split_csv(field(rows,';')));
            } else if (r.tag=="TextInput") {
                n=make_text_input(ctx,p,{.value=std::string(prop_of(r,"value")),.placeholder=std::string(prop_of(r,"placeholder"))});
            } else if (r.tag=="Checkbox") {
                n=make_checkbox(ctx,p,std::string(prop_of(r,"text")));
            } else if (r.tag=="Switch") {
                n=make_switch(ctx,p,std::string(prop_of(r,"text")));
            } else if (r.tag=="TextArea") {
                TextAreaOptions o;
                o.value = std::string(prop_of(r, "text"));
                if (o.value.empty()) o.value = std::string(prop_of(r, "value"));
                o.placeholder = std::string(prop_of(r, "placeholder"));
                const auto rz = prop_of(r, "resize");
                if (rz == "none") o.resize = ResizeMode::None;
                else if (rz == "horizontal") o.resize = ResizeMode::Horizontal;
                else if (rz == "vertical") o.resize = ResizeMode::Vertical;
                n = make_text_area(ctx, p, std::move(o));
            } else if (r.tag=="Details") {
                DetailsOptions o;
                o.open = prop_of(r, "open") == "true";
                n = make_details(ctx, p, std::string(prop_of(r, "text")), std::move(o));
                mount_target = details_content(ctx, n);
                if (mount_target) r.content = mount_target->data.get_entity();
            } else if (r.tag=="NumberInput") {
                NumberInputOptions o;
                auto parse_d = [](std::string_view s, double fb) {
                    if (s.empty()) return fb;
                    double v = fb;
                    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
                    return ec == std::errc{} ? v : fb;
                };
                o.value = parse_d(prop_of(r, "value"), 0.0);
                o.min = parse_d(prop_of(r, "min"), -1e9);
                o.max = parse_d(prop_of(r, "max"), 1e9);
                o.step = parse_d(prop_of(r, "step"), 1.0);
                o.precision = static_cast<int>(parse_d(prop_of(r, "precision"), 0.0));
                n = make_number_input(ctx, p, std::move(o));
            } else if (r.tag=="ComboBox") {
                ComboBoxOptions o;
                o.value = prop_of(r, "value");
                o.placeholder = prop_of(r, "placeholder");
                o.disabled = prop_of(r, "disabled") == "true";
                auto filter = prop_of(r, "filter");
                if (filter == "prefix") o.filter = ComboBoxFilterMode::Prefix;
                if (filter == "none") o.filter = ComboBoxFilterMode::None;
                auto count = prop_of(r, "max-items");
                if (count.empty()) count = prop_of(r, "max-display-items");
                if (!count.empty()) std::from_chars(count.data(), count.data() + count.size(), o.max_display_items);
                const auto options = split_csv(prop_of(r, "options"));
                n = make_combo_box(ctx, p, options, std::move(o));
            } else if (r.tag=="Drag" || r.tag=="Slider") {
                auto number = [&](View name, double fallback) {
                    const auto text = prop_of(r, name);
                    if (text.empty()) return fallback;
                    double v {};
                    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
                    return ec == std::errc{} && ptr == text.data() + text.size() && std::isfinite(v) ? v : fallback;
                };
                const bool integral = prop_of(r, "integer") == "true";
                const bool disabled = prop_of(r, "disabled") == "true";
                if (r.tag=="Drag") {
                    DragOptions o;
                    o.value = number("value", 0);
                    o.speed = number("speed", number("step", 1));
                    if (!prop_of(r,"min").empty()) o.min = number("min", 0);
                    if (!prop_of(r,"max").empty()) o.max = number("max", 1);
                    o.format = prop_of(r,"format");
                    o.prefix = prop_of(r,"prefix");
                    o.is_integral = integral;
                    o.disabled = disabled;
                    n = make_drag_raw(ctx, p, std::move(o));
                } else {
                    SliderOptions o;
                    o.min = float(number("min", 0));
                    o.max = float(number("max", 1));
                    o.value = float(number("value", 0));
                    o.step = float(number("step", 0));
                    o.is_integral = integral;
                    o.disabled = disabled;
                    n = make_slider(ctx, p, std::move(o));
                }
            } else if (r.tag=="Select") {
                const auto opts = split_csv(prop_of(r, "options"));
                SelectOptions o;
                o.placeholder = std::string(prop_of(r, "placeholder"));
                const auto sel_s = prop_of(r, "selected");
                if (!sel_s.empty()) {
                    std::size_t idx_v = 0;
                    if (std::from_chars(sel_s.data(), sel_s.data() + sel_s.size(), idx_v).ec == std::errc{})
                        o.selected = idx_v;
                }
                const auto max_s = prop_of(r, "max-display-items");
                if (!max_s.empty()) {
                    std::size_t max_v = 0;
                    if (std::from_chars(max_s.data(), max_s.data() + max_s.size(), max_v).ec == std::errc{})
                        o.max_display_items = max_v;
                }
                n = make_select(ctx, p, opts, std::move(o));
            } else if (r.tag=="RadioGroup") {
                const auto opts = split_csv(prop_of(r, "options"));
                RadioGroupOptions o;
                o.horizontal = prop_of(r, "horizontal") == "true";
                const auto sel_s = prop_of(r, "selected");
                if (!sel_s.empty()) {
                    std::size_t idx_v = 0;
                    if (std::from_chars(sel_s.data(), sel_s.data() + sel_s.size(), idx_v).ec == std::errc{})
                        o.selected = idx_v;
                }
                n = make_radio_group(ctx, p, opts, std::move(o));
            } else if (r.tag=="Dialog") {
                DialogOptions o;
                o.title = std::string(prop_of(r, "text"));
                n = make_dialog(ctx, p, std::move(o));
                mount_target = dialog_content(ctx, n);
                if (mount_target) r.content = mount_target->data.get_entity();
            } else if (r.tag=="Text") n = ctx.create_text(p,"");
            else if (r.tag=="Button") n = ctx.create(p,{.mode=Mode::Row,.align=Align::Center,.justify=Justify::Center});
            else n = ctx.create(p,{.mode=r.tag=="Row" ? Mode::Row : r.tag=="Col" ? Mode::Column : Mode::Stack});
            if (!n) return nullptr;
            bind_node(idx, n);
            if (r.tag=="ComboBox" || r.tag=="Drag" || r.tag=="Slider" || r.tag=="ListBox" ||
                r.tag=="TreeNode" || r.tag=="ColorEdit" || r.tag=="Table") {
                auto action = [&](View key) {
                    return [weak = weak_from_this(), e = r.entity, name = std::string(prop_of(r,key))](auto...) {
                        if (auto rt = weak.lock())
                            rt->ctx.invoke_action(name,e,{EventKind::Change,e,rt->ctx.time(),rt->ctx.modifiers(),
                                ChangeEvent{{},{},"control",{}}});
                    };
                };
                if (auto* list = ctx.get<ListBoxState>(n)) {
                    if (!prop_of(r,"on-multi-change").empty()) list->on_multi_change = action("on-multi-change");
                } else if (auto* tree = ctx.get<TreeNodeState>(n)) {
                    tree->on_toggle = action("on-toggle");
                    tree->on_select = action("on-select");
                } else if (auto* table = ctx.get<TableState>(n)) table->on_sort = action("on-sort");
            }
            if (r.tag=="Overlay") r.base = mount_target->style;
            if (r.tag=="Text") r.label = r.entity;
            if (r.tag=="Button") {
                auto* label = ctx.create_text(n,"");
                if (!label) return nullptr;
                r.label = label->data.get_entity();
                ctx.attach<TextSlot>(n, TextSlot{r.label});
            }
            r.is_icon = r.tag=="Icon";
            if (r.tag=="Canvas" || r.is_icon) ctx.attach<VectorCanvas>(n);
            return mount_target ? mount_target : n;
        }

        static bool valid_inputs(const Instance& use) {
            if (use.props.size()!=use.proto->inputs.size()) return false;
            for (auto& [key,type] : use.proto->inputs) {
                auto it = use.props.find(key);
                if (it==use.props.end()) return false;
                View text = it->second;
                if (type=="float") {
                    float v{};
                    if (!number(text,v) || !text.empty()) return false;
                } else if (type=="int") {
                    std::int64_t v{};
                    auto [p,ec] = std::from_chars(text.begin(),text.end(),v);
                    if (ec!=std::errc{} || p!=text.end()) return false;
                } else if (type=="bool" && text!="true" && text!="false") return false;
            }
            return true;
        }

        static std::string substitute(View text, const Instance* scope) {
            std::string result;
            while (scope) {
                auto start = text.find("{{");
                if (start==View::npos) break;
                auto end = text.find("}}",start+2);
                if (end==View::npos) break;
                auto key = trim(text.substr(start+2,end-start-2));
                if (key.starts_with("props.")) key.remove_prefix(6);
                auto it = scope->props.find(key);
                if (it==scope->props.end()) result += text.substr(0,end+2);
                else {
                    result += text.substr(0,start);
                    result += it->second;
                }
                text.remove_prefix(end+2);
            }
            return result.append(text);
        }

        bool compile(Prototype& unit, alib0::IOContext& io, Classes& added, alib0::Reporter rep) {
            using Kind = alib0::dsl::EventKind;
            std::vector<std::size_t> open;
            auto& ops = unit.ops;
            auto& pool = unit.strings;
            bool ok = true;
            auto emit = [&](const alib0::dsl::Event& event) {
                if (!ok) return;
                if (event.kind==Kind::Begin) {
                    if (ops.size()>=100000 || open.size()>=512) { ok=false; return; }
                    open.push_back(ops.size());
                    ops.push_back({pool.intern(event.name)});
                } else if (event.kind==Kind::Argument) {
                    auto& [key,value] = event.argument;
                    ops.back().args.push_back({pool.intern(key),value.intern(pool)});
                } else {
                    ops[open.back()].end = ops.size();
                    open.pop_back();
                }
            };
            if (!alib0::dsl::parse<true>(io,emit,rep) || !ok) return false;
            for (auto& op:ops) {
                bool loop=false,key=false;
                for (auto& arg:op.args) {
                    if (arg.key=="a-for") {
                        if (loop || arg.value.to<std::string>().empty()) return false;
                        loop=true;
                    }
                    if (arg.key=="a-key") {
                        if (key) return false;
                        key=true;
                    }
                    if ((arg.key=="a-if" || arg.key=="a-key" || arg.key=="a-show") &&
                        !valid_expression(arg.value.to<std::string>())) return false;
                }
                if (key!=loop) return false;
            }
            for (std::size_t i=0; i<ops.size(); i=ops[i].end) {
                auto& def = ops[i];
                if (def.tag!="Template") continue;
                auto proto = std::make_shared<Prototype>();
                proto->name = def.attr("name");
                if (proto->name.empty() || dynamic_value(proto->name) || templates.contains(proto->name) ||
                    i+1==def.end || ops[i+1].end!=def.end) return false;
                auto schema = def.attr("props");
                View fields = schema;
                while (!fields.empty()) {
                    auto type = field(fields,',');
                    auto key = field(type,':');
                    if (key.empty() || (type!="string" && type!="int" && type!="float" && type!="bool") ||
                        !proto->inputs.emplace(key,type).second) return false;
                }
                std::set<std::string> parts,slots;
                auto& strings = proto->strings;
                for (auto j=i+1; j<def.end; ++j) {
                    auto& op = ops[j];
                    if (op.tag=="Template") return false;
                    auto& copy = proto->ops.emplace_back(strings.intern(op.tag),std::vector<alib0::dsl::Argument>{},op.end-i-1);
                    for (auto& [key,value] : op.args) {
                        if (key=="id") return false;
                        if (key=="part") {
                            auto part = value.to<std::string>();
                            if (part.empty() || dynamic_value(part) || !parts.insert(part).second) return false;
                        }
                        copy.args.push_back({strings.intern(key),value.intern(strings)});
                    }
                    if (op.tag=="Slot") {
                        auto name = op.attr("name","default");
                        if (name.empty() || dynamic_value(name) || !slots.insert(name).second) return false;
                    } else if (op.tag=="Use") {
                        auto name = op.attr("template");
                        if (name.empty()) return false;
                        if (!dynamic_value(name)) proto->references.push_back(name);
                    }
                }
                added.push_back(proto->name);
                templates.emplace(proto->name,proto);
            }
            Names<int> color;
            for (auto& name : added) {
                if (color[name]) continue;
                std::vector<std::pair<Code,std::size_t>> path{{templates.at(name),0}};
                while (!path.empty()) {
                    auto& [proto,pos] = path.back();
                    color[proto->name] = 1;
                    if (pos==proto->references.size()) {
                        color[proto->name] = 2;
                        path.pop_back();
                        continue;
                    }
                    auto& ref = proto->references[pos++];
                    if (!templates.contains(ref) || color[ref]==1 || path.size()>=64) return false;
                    if (!color[ref]) path.emplace_back(templates.at(ref),0);
                }
            }
            return true;
        }

        struct Plan {
            std::shared_ptr<Block> block;
            EdgesRead reads;
            Index<std::shared_ptr<Row>> next;
            std::vector<std::pair<std::shared_ptr<Row>,Env>> create;
            std::vector<std::pair<std::shared_ptr<Row>,std::shared_ptr<Row>>> keep;
            std::vector<std::shared_ptr<Row>> order;
        };
        bool prepare(Plan& plan) {
            auto& b=*plan.block;
            auto& op=b.code->ops[b.pc];
            auto loop=op.attr("a-for"),key=op.attr("a-key"),test=op.attr("a-if");
            std::string item,index,path;
            Entity domain=b.env.domain;
            std::size_t count=1;
            if (!loop.empty()) {
                auto split=loop.find(" in ");
                if (split==loop.npos || key.empty()) return false;
                auto names=trim(View(loop).substr(0,split));
                item=field(names,','); index=names;
                auto source=trim(View(loop).substr(split+4));
                auto list=path_of(b.env,source);
                domain=domain_of(b.env,source);
                auto valid=[](View name){
                    return !name.empty() && name!="data" && name!="self" && name!="props" &&
                        name.find_first_of(".[")==View::npos && ui::internal::valid_data_path(name);
                };
                if (!list || !ui::internal::valid_data_path(*list) || !valid(item) || (!index.empty() && !valid(index)) || item==index) return false;
                path=*list;
                auto d=ctx.handle(domain).get_data(path);
                if (d && !d->is_array() && !d->is_null()) return false;
                count=d && d->is_array() ? d->size() : 0;
                // A list observes sequence changes, not every leaf under it.
                plan.reads.emplace(domain,path+"[]");
            }
            Index<bool> seen;
            for (std::size_t i=0;i<count;++i) {
                Env env=b.env;
                auto row=std::make_shared<Row>();
                std::string id;
                if (!loop.empty()) {
                    row->domain=domain; row->index=i; row->path=std::format("{}[{}]",path,i);
                    env.aliases[item]={row,false};
                    if (!index.empty()) env.aliases[index]={row,true};
                    auto value=eval(key,env,&plan.reads);
                    auto v=value.try_value();
                    if (!v || (!v->is_string() && !v->is_int())) return false;
                    id=display(value);
                    if (id.empty()) return false;
                    id.insert(id.begin(),v->is_string() ? 's' : 'i');
                    if (!seen.emplace(id,true).second) return false;
                }
                if (!test.empty() && !truth(eval(test,env,&plan.reads))) continue;
                auto old=b.rows.find(id);
                if (old!=b.rows.end() && node(old->second->root)) {
                    plan.keep.emplace_back(old->second,row);
                    row=old->second;
                } else plan.create.emplace_back(row,std::move(env));
                plan.order.push_back(row);
                plan.next.emplace(id,row);
            }
            return true;
        }
        void publish(Plan& plan,bool update) {
            auto& b=*plan.block;
            subscribe(b.edges,std::move(plan.reads),b.order);
            b.rows.swap(plan.next);
            if (!update) return;
            for (auto& [old,row]:plan.keep) {
                if (old->path==row->path) continue;
                old->index=row->index;
                old->path.swap(row->path);
                std::vector<UINode*> work{node(old->root)};
                while (!work.empty()) {
                    auto* n=work.back(); work.pop_back();
                    if (!n) continue;
                    if (auto r=lookup(n)) pending.records.insert(r->entity);
                    if (auto it=owned.find(n->data.get_entity()); it!=owned.end())
                        pending.blocks.insert(it->second.begin(),it->second.end());
                    work.insert(work.end(),n->next_layer.begin(),n->next_layer.end());
                }
            }
            std::vector<UINode*> remove;
            for (auto& [key,row] : plan.next) if (!b.rows.contains(key))
                if (auto* n=node(row->root)) remove.push_back(n);
            if (!remove.empty()) ctx.remove_forest(remove);
            auto* p=node(b.parent);
            if (!p || plan.order.empty()) return;
            auto& children=p->next_layer;
            std::vector<UINode*> next;
            next.reserve(children.size());
            bool inserted=false;
            auto insert=[&]{
                for (auto& row:plan.order) if (auto* n=node(row->root); n && n->parent==p) next.push_back(n);
                inserted=true;
            };
            for (auto* child:children) {
                auto* r=lookup(child);
                if (r && r->order==b.order) continue;
                if (!inserted && r && r->order>b.order) insert();
                next.push_back(child);
            }
            if (!inserted) insert();
            if (next.size()==children.size() && !std::ranges::equal(next,children)) {
                // Invalidate engine traversal caches once, then publish the linear permutation.
                if (ctx.reparent(children.back(),p,0)) std::ranges::copy(next,children.begin());
                ctx.invalidate_measure(p);
                ctx.invalidate_paint(p);
            }
        }
        bool instantiate(UINode* parent, alib0::IOContext& io, alib0::Reporter rep,
                         std::span<const Entity> replaced = {}, Request* request = nullptr,
                         std::shared_ptr<Block> update = {}) {
            std::deque<Plan> plans;
            std::experimental::scope_exit undo_plans([&]{
                for (auto& plan:plans) if (plan.block && plan.block!=update) forget(plan.block->order);
            });
            Classes added;
            std::experimental::scope_exit undo_definitions([&]{ for (auto& key : added) templates.erase(key); });
            std::size_t budget = 100000;
            // 每次只保留当前标签的参数和祖先栈。挂载任务和就绪回调按展开次序插入同一列表。
            struct Step {
                const Step* outer{};
                Entity anchor{};
                std::string name;
                std::string text;
                std::move_only_function<void()> ready;
            };
            struct Frame {
                UINode* owner{};
                Entity entity{};
                Names<std::string>* tokens{};
                bool skip{};
            };
            std::list<Step> steps;
            steps.emplace_back();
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
                    // 已挂载节点由 RecordGuard 释放。即时脚本可能已复用原索引，
                    // 这里只回收创建中途失败、尚未绑定到节点的记录。
                    for (auto idx : indices)
                        if (!rt.records[idx].raw_node) rt.release(idx);
                    for (auto it = ids_log.rbegin(); it != ids_log.rend(); ++it) {
                        if (it->second < rt.records.size() && rt.records[it->second].alive)
                            rt.ids[it->first] = it->second;
                    }
                }
            } rollback{*this, created_indices, created_roots, prev_ids};
            constexpr std::size_t max_depth = 32;
            std::vector<Frame> stack;
            std::vector<alib0::dsl::Argument> args;
            for (auto it = steps.begin(); it != steps.end(); ++it) {
                auto& doc = *it;
                if (doc.ready) continue;
                auto mount_text = std::move(doc.text);
                auto mount_io = doc.outer ? alib0::IOContext::from_memory_view(mount_text) : alib0::IOContext{};
                auto& input = doc.outer ? mount_io : io;
                const bool paged = input.memory_span().empty();
                // 文件页随时可能复用。临时参数只活到当前标签消费完，记录单独驻留所需文本。
                alib0::StringPool temporary;
                auto strings = std::make_shared<alib0::StringPool>();
                Env env{};
                env.domain=ctx.root()->data.get_entity();
                for (auto* n=parent;n;n=n->parent) {
                    if (auto r=lookup(n); r && r->instance) { env.domain=r->entity; break; }
                }
                auto outer_env=env;
                auto retain = [&](alib0::dsl::Value value) -> View {
                    if (auto text = value.try_to<View>()) return strings->intern(*text);
                    return strings->intern(value.to<std::string>());
                };
                auto next = std::next(it);
                auto* anchor = doc.outer ? node(doc.anchor) : nullptr;
                if (doc.outer && !anchor) return false;
                auto* root = anchor ? anchor->parent : parent;
                stack.clear();
                stack.push_back({root,root->data.get_entity()});
                auto parents_alive = [&] {
                    for (const auto& ancestor : stack)
                        if (ancestor.owner && node(ancestor.entity) != ancestor.owner) return false;
                    return true;
                };
                View tag;
                Record* built{};
                auto consume = [&](bool children) -> bool {
                    const bool top = stack.size() == 1;
                    const auto frame = stack.back();
                    if (children) stack.push_back({nullptr,{},nullptr,true});
                    if (frame.skip || tag=="comment") return true;
                    auto* owner = frame.owner;
                    if (!owner) return false;
                    auto* tokens = frame.tokens;
                    const Context::TagCreateInfo info{owner,tag,args,rep};
                    const auto first = info.positional();
                    auto place = [&](UINode* n) {
                        if (owner == parent && !(request && request->staging)) created_roots.push_back(n->data.get_entity());
                        if (!top || !doc.outer) return true;
                        auto* marker = node(doc.anchor);
                        if (!marker || marker->parent != owner) return false;
                        const auto& siblings = owner->next_layer;
                        const auto pos = std::ranges::find(siblings,marker);
                        return pos != siblings.end() && ctx.reparent(n,owner,pos-siblings.begin());
                    };
                    auto fail = [&](View reason) {
                        rep.report(alib0::ErrorDsl::Syntax,"{} ':{}'",reason,tag);
                        return false;
                    };
                    if (tokens) {
                        if (tag!="Var" || children) return fail("expected :Var under :Theme, got");
                        const auto value = info.positional(1);
                        if (args.size()!=2 || !value || !first.raw().starts_with("--")) return fail("invalid token in");
                        (*tokens)[first.to<std::string>(rep)] = value.to<std::string>(rep);
                    } else if (tag=="Var") {
                        const auto value = info.positional(1);
                        if (children || args.size()!=2 || !first || !value) return fail("invalid variable in");
                        vars.try_emplace(first.to<std::string>(rep),value.to<std::string>(rep));
                    } else if (tag=="Mount") {
                        if (children) return fail(":Mount cannot have children");
                        auto path = first;
                        if (!path) path = info.property("src");
                        if (!path) path = info.property("path");
                        if (!path) return fail("missing path in");
                        auto name = resolve_value(path.to<std::string>(rep));
                        std::size_t depth = 0;
                        for (const auto* ancestor = &doc; ancestor; ancestor = ancestor->outer) {
                            if (++depth >= max_depth || ancestor->name == name) {
                                rep.report(alib0::ErrorDsl::Syntax,"cyclic or overly deep :Mount '{}'",name);
                                return false;
                            }
                        }
                        std::optional<std::string> text;
                        if (auto it = mounts.find(name); it!=mounts.end()) text = it->second;
                        else if (mount_resolver) {
                            text = mount_resolver(name,rep);
                            if (!parents_alive()) return fail("mount parent removed by");
                        }
                        if (!text) {
                            rep.report(alib0::ErrorDsl::MissingValue,"unknown mount '{}'",name);
                            return false;
                        }
                        auto* marker = ctx.create(owner);
                        if (!marker || !place(marker)) return fail("cannot place");
                        auto& task = *steps.emplace(next);
                        task.outer = &doc;
                        task.anchor = marker->data.get_entity();
                        task.name = std::move(name);
                        task.text = std::move(*text);
                    } else if (top && tag=="Theme") {
                        restyle = true;
                        if (!first || info.positional(1)) return fail("expected one theme name in");
                        tokens = &themes[first.to<std::string>(rep)];
                        if (children) stack.back() = {owner,frame.entity,tokens};
                        for (const auto& [key,value] : args) {
                            if (key.empty()) continue;
                            if (!key.starts_with("--")) return fail("expected --token in");
                            (*tokens)[std::string(key)] = value.to<std::string>(rep);
                        }
                    } else if (top && tag=="Style") {
                        restyle = true;
                        if (!first || children || info.positional(1)) return fail("expected one selector in");
                        const auto selector = first.to<std::string>(rep);
                        View rest = selector;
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
                        const ui::internal::Schema* schema{};
                        std::vector<PropBinding> bindings;
                        auto binding_name=[](View key) { return key.starts_with("a-bind-") || key.starts_with("a-bind:"); };
                        auto binding_value=[&](View key,const auto& value) -> View {
                            View raw=retain(value);
                            if (!binding_name(key)) return raw;
                            return strings->intern("{{"+std::string(raw)+"}}");
                        };
                        std::set<View> targets;
                        for (auto& arg:args) if (!arg.key.empty()) {
                            View key=arg.key;
                            if ((binding_name(key) || key=="a-show") && !valid_expression(arg.value.to<std::string>()))
                                return fail("invalid expression in");
                            if (binding_name(key)) key.remove_prefix(7);
                            if (key.empty() || !targets.insert(key).second) return fail("duplicate binding in");
                        }
                        if (auto component = ctx.m_components.find(tag); component != ctx.m_components.end()) {
                            schema = component->second.get();
                            if (children && schema->measured) return fail("measured component must be a leaf");
                            alib0::Data initial;
                            auto& obj = initial.set_object();
                            for (const auto& [original,value] : args) {
                                auto key=binding_name(original) ? original.substr(7) : original;
                                if (structural(key)) continue;
                                auto* f = schema->find(key);
                                if (!f || obj.at_ptr(key)) {
                                    rep.report(alib0::ErrorDsl::Syntax,"unknown or duplicate '{}' in ':{}'",key,tag);
                                    return false;
                                }
                                auto raw = binding_value(original,value);
                                if (dynamic_value(raw)) {
                                    auto& b = bindings.emplace_back(f,raw,bound(*f,raw,env));
                                    if (!b.last.is_null()) obj[key] = b.last;
                                } else obj[key] = f->literal(raw);
                            }
                            custom.node = ctx.create_component(ctx.handle(owner),tag,initial,{},rep).raw();
                            if (!custom.node || !parents_alive()) return fail("cannot create component");
                        } else if (auto factory = custom_tags.find(tag); factory != custom_tags.end() && factory->second) {
                            custom = factory->second(ctx,info);
                            // 自定义工厂和即时脚本可能移除正在构建的祖先。
                            if (!parents_alive()) return fail("mount parent removed by");
                            if (custom.on_ready) steps.emplace(next)->ready = std::move(custom.on_ready);
                            if (!custom.node) return true;
                        } else if (tag!="Box" && tag!="Row" && tag!="Col" && tag!="Text" && tag!="Button" &&
                            tag!="TextInput" && tag!="Checkbox" && tag!="Switch" &&
                            tag!="Scroll" && tag!="Canvas" && tag!="Icon" && tag!="TextArea" &&
                            tag!="Details" && tag!="NumberInput" && tag!="Select" &&
                            tag!="ComboBox" && tag!="Drag" && tag!="Slider" &&
                            tag!="Separator" && tag!="ListBox" && tag!="TreeNode" &&
                            tag!="ColorEdit" && tag!="MenuBar" && tag!="Table" &&
                            tag!="RadioGroup" && tag!="Dialog" && tag!="Overlay") return fail("unknown AUI tag");
                        const std::size_t idx = alloc_record();
                        created_indices.push_back(idx);
                        auto& r = records[idx];
                        r.env=env;
                        r.order=++serial;
                        r.strings = strings;
                        r.tag = strings->intern(tag);
                        r.bindings = std::move(bindings);
                        const auto prop_count = std::ranges::count_if(args, [](const auto& arg) {
                            return arg.key != "id" && arg.key != "class";
                        });
                        r.props.reserve(prop_count);
                        if (first && (!custom.node || ctx.get<Text>(custom.node))) {
                            if (!custom.node && ((tag!="Text" && tag!="Button" && tag!="Icon" &&
                                tag!="TextArea" && tag!="TextInput" && tag!="Checkbox" && tag!="Switch" && tag!="Details" && tag!="Dialog" &&
                                tag!="Separator" && tag!="TreeNode") || info.positional(1)))
                                return fail("unexpected positional argument in");
                            const View key = tag=="Icon" ? "path" : "text";
                            if (!info.property(key)) r.props.emplace_back(key,retain(first));
                        }
                        for (const auto& [original,value] : args) {
                            auto key=binding_name(original) ? original.substr(7) : original;
                            if (key.empty() || (schema && !structural(key))) continue;
                            const View text = binding_value(original,value);
                            bool adapter=tag=="TextInput" || tag=="TextArea" || tag=="ComboBox" || tag=="Checkbox" ||
                                tag=="Switch" || tag=="Slider" || tag=="Drag" || tag=="NumberInput";
                            if (key=="a-model") {
                                auto path=path_of(env,text);
                                if (!adapter || !path || !ui::internal::valid_data_path(*path) || !r.control.empty()) return fail("invalid a-model in");
                                r.model=text;
                            } else if (adapter && (key=="value" || key=="checked" || key=="on") && dynamic_value(text)) {
                                if (!r.model.empty() || !r.control.empty()) return fail("duplicate control binding in");
                                r.control=text;
                            } else if (key=="a-show") r.show=text;
                            else if (key.starts_with("a-")) continue;
                            else if (key=="id") r.id_template = text;
                            else if (key=="class") r.class_template = text;
                            else r.props.emplace_back(strings->intern(schema && key.starts_with("style-") ?
                                key.substr(6) : key),text);
                        }
                        UINode* target;
                        if (auto* n = custom.node) {
                            bind_node(idx, n);
                            if (ctx.get<Text>(n)) r.label = r.entity;
                            target = custom.mount_parent ? custom.mount_parent : n;
                        } else target = mount(idx, owner);
                        if (!target) return fail("cannot create UI node");
                        if (!place(records[idx].raw_node))
                            return fail("cannot insert");
                        auto& record = records[idx];
                        built = &record;
                        // 提交后再进入模态域，解析失败时不打断旧界面的焦点和捕获。
                        if (!custom.node && tag == "Overlay" && prop_of(record,"open") != "false") {
                            steps.emplace(next)->ready = [this, id = record.content] {
                                ctx.set_overlay_open(id,true);
                            };
                        } else if (!custom.node && tag == "Dialog" && prop_of(record, "open") == "true") {
                            steps.emplace(next)->ready = [this, id = record.entity] {
                                if (auto* host = node(id)) set_dialog_open(ctx, host, true);
                            };
                        }
                        if (!record.id_template.empty() && !dynamic_value(record.id_template)) {
                            record.id = record.id_template;
                            record.id_template = {};
                            auto& index = request && request->staging ? request->staged_ids : ids;
                            auto [it, inserted] = index.try_emplace(record.id, idx);
                            // 新 ID 由 release 清理，只有覆盖已有 ID 时才需保存旧映射。
                            if (!inserted) {
                                if (request && request->staging) return fail("duplicate staged id in");
                                prev_ids.emplace_back(record.id, it->second);
                                it->second = idx;
                            }
                        }
                        if (children) stack.back() = {target,target->data.get_entity()};
                    }
                    return true;
                };

                // Begin 的参数直到首个子节点或自身 End 才完整。
                bool ok = true;
                auto emit = [&](const alib0::dsl::Event& event) {
                    using Kind = alib0::dsl::EventKind;
                    if (!ok) return;
                    switch (event.kind) {
                    case Kind::Begin:
                        if (!tag.empty() && !consume(true)) { ok = false; return; }
                        args.clear();
                        if (paged) temporary.clear();
                        tag = paged ? temporary.intern(event.name).view() : event.name;
                        break;
                    case Kind::Argument:
                        if (stack.back().skip || tag == "comment") break;
                        if (paged) {
                            const auto& [key,value] = event.argument;
                            args.push_back({temporary.intern(key),value.intern(temporary)});
                        } else args.push_back(event.argument);
                        break;
                    case Kind::End:
                        if (tag.empty()) stack.pop_back();
                        else ok = consume(false);
                        tag = {};
                        break;
                    }
                };
                View source = input.memory_text();
                if (!update && !request && !paged && !source.contains("a-if") && !source.contains("a-for") &&
                    !source.contains("a-key") && !source.contains("Template") && !source.contains("Use") && !source.contains("Slot")) {
                    if (!alib0::dsl::parse<true>(input,emit,rep) || !ok) return false;
                } else {
                    auto document = std::make_shared<Prototype>();
                    auto& unit = *document;
                    if (update && !doc.outer) outer_env=update->env;
                    else if (request && !doc.outer) unit.ops.push_back({"Use",{},1});
                    else if (!compile(unit,input,added,rep)) {
                        rep.report(alib0::ErrorDsl::Syntax,"invalid template definition, reference, id, part or cycle");
                        return false;
                    }
                    struct Range {
                        const Prototype* code;
                        std::size_t pc,end;
                        Instance* local{};
                        Instance* exit{};
                        bool close{};
                        Env env{};
                        Row* row{};
                        std::size_t order{};
                    };
                    std::vector<Range> work{{&unit,0,unit.ops.size(),nullptr,nullptr,false,outer_env}};
                    auto schedule=[&](std::shared_ptr<Block> b){
                        auto& plan=plans.emplace_back();
                        plan.block=b;
                        if (!prepare(plan)) return false;
                        for (auto& [row,scope_env]:plan.create | std::views::reverse) {
                            work.push_back({b->code.get(),b->pc,b->code->ops[b->pc].end,scope_env.local.lock().get(),
                                            nullptr,false,scope_env,row.get(),b->order});
                        }
                        return true;
                    };
                    if (update && !doc.outer && !schedule(update)) return false;
                    std::map<Instance*,Names<std::vector<Range>>> projections;
                    std::set<const Prototype*> active;
                    auto previous = request ? instance(request->previous) : nullptr;
                    if (previous) {
                        auto* live = node(previous->host);
                        if (!live) return false;
                        for (auto* n=live->parent; n; n=n->parent)
                            if (auto r=lookup(n); r && r->instance) active.insert(r->instance->proto.get());
                    }
                    for (auto* n=root; n; n=n->parent)
                        if (auto r=lookup(n); r && r->instance) active.insert(r->instance->proto.get());
                    auto expand = [&]() -> bool {
                        while (!work.empty()) {
                            if (!budget || stack.size()>512) return false;
                            --budget;
                            auto task = work.back();
                            work.pop_back();
                            if (task.close) {
                                stack.pop_back();
                                if (auto* use=task.exit) {
                                    for (auto& name : use->projected) if (!use->slots.contains(name)) return false;
                                    if (!use->root.is_valid()) return false;
                                    active.erase(use->proto.get());
                                    projections.erase(use);
                                }
                                continue;
                            }
                            if (task.pc==task.end) continue;
                            auto& op = task.code->ops[task.pc];
                            if (op.end<task.end) work.push_back({task.code,op.end,task.end,task.local,nullptr,false,task.env});
                            if (op.tag=="Template") {
                                if (stack.size()!=1) return false;
                                continue;
                            }
                            if (op.tag=="comment" || stack.back().skip) continue;
                            if (request && request->staging && (custom_tags.contains(op.tag) || op.tag=="Mount" ||
                                op.tag=="Var" || op.tag=="Theme" || op.tag=="Style" || op.tag=="Dialog" || op.tag=="Overlay" ||
                                op.tag=="ComboBox" || op.tag=="Select" || op.tag=="MenuBar")) return false;
                            auto* local = task.local;
                            env=task.env;
                            if (!task.row && (!op.attr("a-if").empty() || !op.attr("a-for").empty())) {
                                auto b=std::make_shared<Block>();
                                b->order=++serial; b->env=env; b->pc=task.pc;
                                b->code=task.code==&unit ? Code(document) : local && task.code==local->proto.get() ? local->proto : update ? update->code : Code(document);
                                if (b->code.get()!=task.code) return false;
                                b->parent=stack.back().entity;
                                blocks.emplace(b->order,b);
                                owned[b->parent].insert(b->order);
                                if (!schedule(b)) return false;
                                continue;
                            }
                            bool use = op.tag=="Use", slot = op.tag=="Slot";
                            tag = use || slot ? View("Col") : op.tag;
                            args = op.args;
                            const bool injected = request && task.code==&unit && !doc.outer;
                            std::shared_ptr<Instance> child;
                            if (use) {
                                child = std::make_shared<Instance>();
                                auto raw = substitute(op.attr("template"),local);
                                auto name = injected ? request->name : resolve_value(raw,&child->dependencies);
                                auto found = templates.find(name);
                                if (found==templates.end() || active.size()>=64 || !active.insert(found->second.get()).second) return false;
                                child->proto = found->second;
                                if (dynamic_value(raw)) child->binding = raw;
                                if (injected) {
                                    child->props = request->props;
                                    child->projected = request->projected;
                                }
                                args.clear();
                                for (auto& a : op.args) {
                                    if (a.key=="template") continue;
                                    auto key=a.key;
                                    bool bind=key.starts_with("a-bind-") || key.starts_with("a-bind:");
                                    if (bind) key.remove_prefix(7);
                                    if (structural(key)) args.push_back(a);
                                    else {
                                        auto raw=a.value.to<std::string>();
                                        if (bind) raw="{{"+raw+"}}";
                                        if (dynamic_value(raw)) child->inputs.emplace(key,raw);
                                        if (!child->props.emplace(key,resolve_value(raw,nullptr,&env)).second) return false;
                                    }
                                }
                                if (!valid_inputs(*child)) return false;
                                if (injected && previous) {
                                    child->caller=previous->caller;
                                    child->call_site=previous->call_site;
                                    child->caller_host=previous->caller_host;
                                } else if (task.pc+1<op.end) {
                                    child->caller=local ? local->proto : document;
                                    child->call_site=task.pc;
                                    if (local) child->caller_host=local->host;
                                }
                                if (child->caller && (!injected || request->replay)) {
                                    auto& caller=child->caller->ops;
                                    auto end=caller[child->call_site].end;
                                    auto owner=instance(child->caller_host);
                                    if (child->caller_host && !owner) return false;
                                    for (auto j=child->call_site+1; j<end; j=caller[j].end) {
                                        auto& projection = caller[j];
                                        if (projection.tag=="comment") continue;
                                        auto key = projection.attr("slot","default");
                                        child->projected.insert(key);
                                        projections[child.get()][key].push_back({child->caller.get(),j,projection.end,owner.get(),nullptr,false,env});
                                    }
                                }
                            }
                            if (slot && !local) return false;
                            const bool children = use || slot || task.pc+1<op.end;
                            built = nullptr;
                            if (!consume(children)) return false;
                            if (task.row) {
                                if (!built) return false;
                                task.row->root=built->entity;
                                built->order=task.order;
                            }
                            if ((use || slot) && !built) return false;
                            if (local && built) {
                                if (!task.pc && task.code==local->proto.get()) local->root=built->entity;
                                auto part = op.attr("part");
                                if (!part.empty()) local->parts.insert_or_assign(part,built->entity);
                            }
                            if (!children) continue;
                            work.push_back({nullptr,0,0,nullptr,child.get(),true});
                            if (use) {
                                child->host = built->entity;
                                built->instance = child;
                                for (auto& dep : child->dependencies) template_deps[dep].push_back(child->host);
                                if (injected) request->result = child->host;
                                auto inner=env;
                                inner.domain=injected && previous ? previous->host : child->host;
                                inner.local=child;
                                work.push_back({child->proto.get(),0,child->proto->ops.size(),child.get(),nullptr,false,inner});
                                continue;
                            }
                            if (slot) {
                                auto key = op.attr("name","default");
                                local->slots.emplace(key,built->entity);
                                if (local->projected.contains(key)) {
                                    for (auto& item : projections[local][key] | std::views::reverse) work.push_back(item);
                                    continue;
                                }
                            }
                            work.push_back({task.code,task.pc+1,op.end,local,nullptr,false,env});
                        }
                        return true;
                    };
                    if (!expand()) {
                        rep.report(alib0::ErrorDsl::Syntax,"invalid template expansion, props, slot, cycle or budget");
                        return false;
                    }
                }

                if (doc.outer) {
                    auto* marker = node(doc.anchor);
                    if (!marker || !ctx.remove(marker)) return false;
                }
            }
            // Later theme and style declarations also apply to earlier elements.
            if (restyle) {
                for (std::size_t i = 0; i < records.size(); ++i) refresh(records[i]);
            } else {
                for (std::size_t idx : created_indices) {
                    if (idx < records.size()) refresh(records[idx],false,request && request->staging ? request : nullptr);
                }
            }
            std::vector<Entity> mounted;
            for (auto idx : created_indices)
                if (idx < records.size() && records[idx].alive) mounted.push_back(records[idx].entity);
            rollback.committed = true;
            for (auto& plan:plans) publish(plan,plan.block==update);
            undo_plans.release();
            undo_definitions.release();
            if (request && request->staging) {
                request->mounts = std::move(mounted);
                return true;
            }
            for (auto it = replaced.rbegin(); it != replaced.rend(); ++it)
                if (auto* child = node(*it)) (void)ctx.remove(child);
            for (auto& step : steps) if (step.ready) step.ready();
            for (auto e : mounted) ctx.commit_mount(e,"load");
            return true;
        }
        void flush() {
            if (processing) return;
            processing=true;
            std::experimental::scope_exit reset([&]{ processing=false; });
            std::size_t budget=200000;
            std::map<std::size_t,unsigned> rounds;
            while (!pending.blocks.empty() || !pending.records.empty()) {
                if (!budget--) {
                    pending={};
                    ctx.m_event_reporter.report(alib0::ErrorDsl::Syntax,"reactive update budget exhausted");
                    return;
                }
                if (!pending.blocks.empty()) {
                    auto id=*pending.blocks.begin(); pending.blocks.erase(id);
                    auto it=blocks.find(id);
                    if (it==blocks.end()) continue;
                    auto b=it->second;
                    auto* parent=node(b->parent);
                    if (!parent || ctx.retiring(b->parent)) { forget(id); continue; }
                    alib0::IOContext io;
                    if (++rounds[id]>64 || !instantiate(parent,io,ctx.m_event_reporter,{},nullptr,b))
                        ctx.m_event_reporter.report(alib0::ErrorDsl::Syntax,"reactive block {} rejected",id);
                } else {
                    auto e=*pending.records.begin(); pending.records.erase(e);
                    if (auto* r=lookup(node(e)); r && !ctx.retiring(e)) refresh(*r);
                }
            }
        }
        void enqueue_props(Entity host,const std::string& name) {
            if (auto i=reverse.find({host,"@props."+name});i!=reverse.end()) {
                pending.records.insert(i->second.records.begin(),i->second.records.end());
                pending.blocks.insert(i->second.blocks.begin(),i->second.blocks.end());
            }
        }
        bool changed(Entity domain,View path) {
            Subscribers hit;
            auto add=[&](const Subscribers& group){
                hit.blocks.insert(group.blocks.begin(),group.blocks.end());
                hit.records.insert(group.records.begin(),group.records.end());
            };
            auto exact=[&](View part){
                if (auto i=reverse.find({domain,std::string(part)});i!=reverse.end()) add(i->second);
            };
            exact(path);
            if (domain) {
                for (auto pos=path.find_first_of(".[");pos!=path.npos;pos=path.find_first_of(".[",pos+1)) exact(path.substr(0,pos));
                auto descend=[&](std::string prefix){
                    for (auto it=reverse.lower_bound({domain,prefix});it!=reverse.end() && it->first.first==domain &&
                         it->first.second.starts_with(prefix);++it) add(it->second);
                };
                if (path.empty()) descend({});
                else { descend(std::string(path)+"."); descend(std::string(path)+"["); }
            }
            if (hit.blocks.empty() && hit.records.empty()) return true;
            // Validate all keys before the writer releases its rollback value.
            for (auto id:hit.blocks) if (auto it=blocks.find(id);it!=blocks.end()) {
                Plan candidate;
                candidate.block=it->second;
                if (!prepare(candidate)) return false;
            }
            pending.blocks.merge(hit.blocks);
            pending.records.merge(hit.records);
            if (!processing) {
                if (ctx.m_delivering || !ctx.m_retiring.empty()) ctx.m_deferred.emplace_back([this]{flush();});
                else flush();
            }
            return true;
        }
    };
} // namespace internal
} // namespace aui0::dsl

namespace aui0::ui {
namespace internal {
    bool data_changed(UIHandle h,std::string_view path) {
        auto& rt=h.context()->dsl_runtime();
        return !rt || rt->changed(h.entity(),path);
    }
    void forget_blocks(Context& ctx,alib0::ecs::Entity e) {
        if (auto& rt=ctx.dsl_runtime()) rt->forget_children(e);
    }
    bool explicit_visibility(Context& ctx,layout::UINode* n,bool visible) {
        auto& rt=ctx.dsl_runtime();
        if (rt && !rt->applying_depth) if (auto* r=rt->lookup(n);r && !r->show.empty()) {
            r->explicit_visible=visible;
            return !visible || !(r->show_hidden || r->style_hidden);
        }
        return true;
    }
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
    std::size_t dsl_refresh_count(const Context& ctx) noexcept {
        auto& rt=const_cast<Context&>(ctx).dsl_runtime();
        return rt ? rt->refresh_count : 0;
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
using dsl::internal::Request;

std::optional<UIHandle> UIHandle::instance_part(View name) const {
    if (!valid() || !m_ctx->m_dsl) return std::nullopt;
    auto use = m_ctx->m_dsl->instance(entity());
    if (!use) return std::nullopt;
    auto it = use->parts.find(name);
    return it==use->parts.end() ? UIHandle{} : m_ctx->handle(it->second);
}
UIHandle UIHandle::slot(View name) const {
    if (!valid() || !m_ctx->m_dsl) return {};
    auto use = m_ctx->m_dsl->instance(entity());
    if (!use) return {};
    auto it = use->slots.find(name);
    return it==use->slots.end() ? UIHandle{} : m_ctx->handle(it->second);
}

static bool inputs(Request& request, const alib0::Data& props) {
    if (props.is_null()) return true;
    if (!props.is_object()) return false;
    for (auto [key,value] : *props.try_object()) {
        if (!value.is_value()) return false;
        request.props.emplace(key,value.value().as_string_view());
    }
    return true;
}

UIHandle Context::mount_template(UIHandle parent, View name, const alib0::Data& props, alib0::Reporter rep) {
    if (!m_dsl || parent.context()!=this || !parent.raw() || retiring(parent.entity())) return {};
    Request request;
    request.name = name;
    auto* target = content_node(parent.raw());
    alib0::IOContext empty;
    if (!target || !inputs(request,props) || !m_dsl->instantiate(target,empty,rep,{},&request)) return {};
    return handle(request.result);
}

MutationResult Context::swap_template(UIHandle host, View name, const alib0::Data& props,
                                      SwapOptions options, alib0::Reporter rep) {
    using enum MutationResult;
    if (!m_dsl || host.context()!=this || !host.raw() || retiring(host.entity())) return Failed;
    auto old = m_dsl->instance(host.entity());
    if (!old || !m_dsl->templates.contains(name)) return Failed;
    if (m_delivering || !m_retiring.empty()) {
        m_deferred.emplace_back([this,host,name=std::string(name),props,options,epoch=old->epoch] {
            auto current = m_dsl->instance(host.entity());
            if (current && current->epoch==epoch) swap_template(host,name,props,options);
        });
        return Queued;
    }
    bool published = false;
    try {
        Request request;
        request.name = name;
        request.staging = true;
        request.previous = host.entity();
        request.replay = !options.preserve_slots;
        if (props.is_null()) request.props = old->props;
        else if (!inputs(request,props)) return Failed;
        if (!options.force && old->proto->name==name && old->props==request.props) return Unchanged;
        auto* live = host.raw();
        if (live->next_layer.size()!=1 || live->next_layer.front()!=resolve(old->root)) return Failed;
        for (auto* p=live->parent; p; p=p->parent) {
            auto owner = m_dsl->instance(p->data.get_entity());
            if (owner && owner->proto->name==name) return Failed;
        }
        if (options.preserve_slots) request.projected = old->projected;
        if (!m_layout.reserve_pending(2)) return Failed;
        auto* staging = create_physical(scene_root(),{.hidden=true});
        if (!staging) return Failed;
        std::experimental::scope_exit discard([&]{ discard_stage(staging); });
        alib0::IOContext empty;
        if (!m_dsl->instantiate(staging,empty,rep,{},&request)) return Failed;
        auto* candidate = resolve(request.result);
        auto next = m_dsl->instance(request.result);
        if (!candidate || !next || candidate->next_layer.size()!=1 || m_dsl->instance(host.entity())!=old) return Failed;
        next->host = host.entity();
        next->epoch = old->epoch+1;
        next->binding = old->binding;
        if (props.is_null()) next->inputs=old->inputs;
        next->dependencies = old->dependencies;
        std::vector<layout::UIEngine::Exchange> pairs;
        for (auto& key : request.projected) {
            auto* from = resolve(old->slots.at(key));
            auto* to = resolve(next->slots.at(key));
            if (!from || !to || !to->next_layer.empty()) return Failed;
            auto* p = from;
            while (p && p!=live) p=p->parent;
            if (!p) return Failed;
            pairs.emplace_back(from,to);
        }
        pairs.emplace_back(live,candidate);
        if (options.migrate_data) {
            auto copy = [&](NodeId a, NodeId b) {
                if (auto* src=handle(a).data()) {
                    auto snapshot = *src;
                    auto* dest = handle(b).ensure_data();
                    if (!dest) return false;
                    *dest = std::move(snapshot);
                }
                return true;
            };
            if (!copy(old->root,next->root)) return Failed;
            for (auto& [key,id] : next->parts) {
                auto found = old->parts.find(key);
                if (found!=old->parts.end() && !copy(found->second,id)) return Failed;
            }
        }
        // Exclude the external forests from both input cancellation and lifecycle delivery.
        std::vector<UINode*> work{resolve(old->root)};
        std::vector<NodeId> order;
        std::set<NodeId> retiring_ids;
        while (!work.empty()) {
            auto* n = work.back();
            work.pop_back();
            auto e = n->data.get_entity();
            if (m_links.contains(e)) return Failed; // no staged portal transfer
            order.push_back(e);
            retiring_ids.insert(e);
            if (std::ranges::none_of(pairs,[&](auto pair){ return pair.first==n; }))
                work.insert(work.end(),n->next_layer.begin(),n->next_layer.end());
        }
        auto hover = m_hover_chain;
        auto ids = request.staged_ids.empty() ? decltype(m_dsl->ids){} : m_dsl->ids;
        for (auto& [key,idx] : request.staged_ids) {
            auto it=ids.find(key);
            if (it!=ids.end() && !retiring_ids.contains(m_dsl->records[it->second].entity)) return Failed;
            ids[key]=idx;
        }
        auto* record = m_dsl->lookup(live);
        if (!record || record->instance!=old || !m_layout.exchange_children(pairs)) return Failed;
        record->instance = std::move(next);
        if (!request.staged_ids.empty()) m_dsl->ids.swap(ids);
        m_retiring.swap(retiring_ids);
        published = true;
        const bool draining = std::exchange(m_draining,true);
        std::experimental::scope_exit reset([&]{ m_retiring.clear(); m_draining=draining; });
        auto notify = [&](NodeId id, EventKind kind, auto payload) noexcept {
            try { emit_event(id,kind,std::move(payload)); } catch (...) {}
        };
        if (retiring(m_captured)) notify(std::exchange(m_captured,{}),EventKind::Drag,DragEvent{{},false,true,true});
        if (retiring(m_focused)) notify(std::exchange(m_focused,{}),EventKind::Blur,RelatedEvent{});
        if (retiring(m_pressed)) m_pressed={};
        if (retiring(m_focus_before_press)) m_focus_before_press={};
        for (auto id : hover | std::views::reverse)
            if (retiring(id)) notify(id,EventKind::Leave,RelatedEvent{});
        std::erase_if(m_hover_chain,[&](NodeId id){return retiring(id);});
        m_hovered=m_hover_chain.empty() ? NodeId{} : m_hover_chain.back();
        for (auto id : order | std::views::reverse)
            if (interested(id,EventKind::Unmount)) notify(id,EventKind::Unmount,LifecycleEvent{"swap"});
        discard.release();
        discard_stage(staging);
        m_retiring.clear();
        for (auto e : request.mounts) if (e!=request.result) {
            try { commit_mount(e,"swap"); } catch (...) {}
        }
        m_draining=draining;
        drain();
        return Applied;
    } catch (...) { return published ? Applied : Failed; }
}

Context::~Context() noexcept { m_lifetime.reset(); }

bool Context::legacy_action(View action, UINode* n) {
    return n && m_dsl && m_dsl->dispatch(n->data.get_entity(),std::string(action));
}

View Context::tag_of(const UINode* n) const noexcept {
    if (auto* r = n && m_dsl ? m_dsl->lookup(n) : nullptr; r && !r->tag.empty()) return r->tag;
    if (!n) return {};
    if (n->data.get_raw<Text>()) return "Text";
    return n->data.get_raw<Visual>() ? "Panel" : "Box";
}

// Wrap the widget's actual commit callback, not key presses or pointer movement.
void Context::watch_control(alib0::ecs::Entity e) {
    if (!m_watched.insert(e).second) return;
    auto h = handle(e);
    auto wrap = [this,e](auto& slot, alib0::Data initial, bool submit = false) {
        slot = [this,e,base=std::move(slot),old=std::move(initial),submit](auto value, auto... rest) mutable {
            alib0::Data next;
            if constexpr (std::same_as<decltype(value),Color>) {
                next["r"] = int(value.r); next["g"] = int(value.g);
                next["b"] = int(value.b); next["a"] = int(value.a);
            } else if constexpr (std::same_as<decltype(value),std::span<const std::size_t>>) {
                auto& array = next.set_array();
                array.resize(value.size());
                for (std::size_t i = 0; i < value.size(); ++i) array[i] = std::int64_t(value[i]);
            } else if constexpr (std::same_as<decltype(value),View>) next = std::string(value);
            else if constexpr (std::same_as<decltype(value),std::size_t>) next = std::int64_t(value);
            else next = value;
            auto previous = std::exchange(old,next);
            if (!submit && m_dsl) if (auto* rec=m_dsl->lookup(resolve(e));rec && !rec->model.empty()) {
                auto path=m_dsl->path_of(rec->env,rec->model);
                auto owner=handle(m_dsl->domain_of(rec->env,rec->model));
                if (!path || !owner || retiring(e) || rec->writing_model) return;
                auto current=owner.get_data(*path);
                if (current && *current==next) return;
                if (current) previous=*current;
                rec->writing_model=true;
                std::experimental::scope_exit finish([&]{
                    if (auto* live=m_dsl->lookup(resolve(e))) live->writing_model=false;
                });
                if (!owner.set_data(*path,next)) {
                    old=previous;
                    if (auto* live=m_dsl->lookup(resolve(e))) {
                        auto h=handle(e);
                        auto restore=[&](auto* state,auto setter) {
                            auto anchor=state->anchor,caret=state->caret;
                            m_dsl->sync_control(*live,previous);
                            setter(*this,h.raw(),anchor,caret);
                        };
                        if (auto* s=h.get<TextInputState>()) restore(s,set_input_selection);
                        else if (auto* s=h.get<TextAreaState>()) restore(s,set_text_area_selection);
                        else m_dsl->sync_control(*live,previous);
                    }
                    return;
                }
                if (!resolve(e)) return;
                if (auto* live=m_dsl->lookup(resolve(e))) {
                    auto latest=m_dsl->eval(live->model,live->env);
                    if (latest!=next) m_dsl->sync_control(*live,latest);
                }
            }
            if (base) {
                if constexpr (std::same_as<decltype(value),View>) base(next.value().as_string_view(),rest...);
                else base(value,rest...);
            }
            if (submit) emit_event(e,EventKind::Submit,SubmitEvent{std::move(next)});
            else emit_event(e,EventKind::Change,ChangeEvent{std::move(previous),std::move(next),"control",{}});
        };
    };
    auto text = [&](auto* s) {
        wrap(s->on_change,s->value);
        wrap(s->on_submit,s->value,true);
    };
    if (auto* s = h.get<TextInputState>()) text(s);
    else if (auto* s = h.get<ComboBoxState>()) text(s);
    else if (auto* s = h.get<DragState>()) {
        auto value=drag_value_double(*this,h.raw());
        wrap(s->on_change,value);
        wrap(s->on_submit,value,true);
    }
    else if (auto* s = h.get<TextAreaState>()) wrap(s->on_change,s->value);
    else if (auto* s = h.get<CheckboxState>()) wrap(s->on_change,s->checked);
    else if (auto* s = h.get<SwitchState>()) wrap(s->on_change,s->on);
    else if (auto* s = h.get<SliderState>()) wrap(s->on_change,s->value);
    else if (auto* s = h.get<NumberInputState>()) wrap(s->on_change,s->value);
    else if (auto* s = h.get<RadioGroupState>()) wrap(s->on_change,std::int64_t(s->selected));
    else if (auto* s = h.get<TabsState>()) wrap(s->on_change,std::int64_t(s->active));
    else if (auto* s = h.get<SelectState>()) wrap(s->on_change,std::int64_t(s->selected));
    else if (auto* s = h.get<ColorEditState>()) wrap(s->on_change,alib0::Data{});
    else if (auto* s = h.get<ListBoxState>()) {
        wrap(s->on_change,std::int64_t(s->selected));
        if (!s->on_multi_change) wrap(s->on_multi_change,alib0::Data{});
    }
}

static Runtime& ensure_dsl(Context& ctx, std::shared_ptr<Runtime>& runtime) {
    if (!runtime) runtime = std::make_shared<Runtime>(ctx);
    return *runtime;
}

bool Context::load(alib0::IOContext& io, UINode* parent, View theme, alib0::Reporter rep) {
    auto& state = ensure_dsl(*this,m_dsl);
    state.theme = theme;
    auto* target = parent ? content_node(parent) : root();
    if (!target) {
        rep.report(alib0::ErrorDsl::MissingValue, "target mount parent is invalid");
        return false;
    }
    return state.instantiate(target,io,rep);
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
    std::set<std::size_t> old_blocks;
    if (m_dsl) if (auto it=m_dsl->owned.find(target->data.get_entity());it!=m_dsl->owned.end()) old_blocks=it->second;
    old_children.reserve(target->next_layer.size());
    for (auto* child : target->next_layer) old_children.push_back(child->data.get_entity());
    if (!source.empty()) {
        auto& state = ensure_dsl(*this, m_dsl);
        const std::string resolved_theme = !theme.empty() ? std::string(theme)
            : !state.theme.empty() ? state.theme : std::string("dark");
        state.theme = resolved_theme;
        auto io = alib0::IOContext::from_memory_view(source);
        if (!state.instantiate(target, io, rep, old_children)) return false;
    } else for (auto it = old_children.rbegin(); it != old_children.rend(); ++it) {
        if (auto* child = resolve(*it)) (void)remove(child);
    }
    for (auto id:old_blocks) m_dsl->forget(id);
    return true;
}

void Context::register_mount(View name, std::string source) {
    ensure_dsl(*this,m_dsl).mounts.insert_or_assign(std::string(name),std::move(source));
}
void Context::set_mount_resolver(MountResolver resolver) {
    ensure_dsl(*this,m_dsl).mount_resolver = std::move(resolver);
}
void Context::register_tag(View tag, TagFactory factory) {
    if (m_components.contains(tag)) return;
    ensure_dsl(*this,m_dsl).custom_tags.insert_or_assign(std::string(tag),std::move(factory));
}
bool Context::register_schema(View tag,const void* type,std::shared_ptr<internal::Schema> schema,alib0::Reporter rep) {
    static constexpr View reserved[]{"Box","Row","Col","Stack","Text","Button","Scroll","Canvas","Icon",
        "TextInput","Checkbox","Switch","TextArea","Details","NumberInput","Select","ComboBox","Drag","Slider","Separator","ListBox",
        "TreeNode","ColorEdit","MenuBar","Table","RadioGroup","Dialog","Overlay","Var","Mount","Theme",
        "Style","comment","Script","Use","Slot","Template"};
    if (tag.empty() || std::ranges::contains(reserved,tag) || m_components.contains(tag) ||
        m_component_types.contains(type) || (m_dsl && m_dsl->custom_tags.contains(tag))) {
        rep.report(alib0::ErrorDsl::Syntax,"invalid or conflicting component '{}'",tag);
        return false;
    }
    auto it = m_components.emplace(tag,std::move(schema)).first;
    try { m_component_types.emplace(type,it->second.get()); }
    catch (...) { m_components.erase(it); throw; }
    return true;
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
    state.changed({},key);
    if (auto found=state.template_deps.find(key); found!=state.template_deps.end()) {
        auto snapshot=found->second;
        for (auto id : snapshot) {
            auto apply=[this,id] {
                if (auto current=m_dsl->instance(id))
                    swap_template(handle(id),m_dsl->resolve_value(current->binding));
            };
            if (m_delivering || !m_retiring.empty()) m_deferred.emplace_back(std::move(apply));
            else apply();
        }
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
    if (!n || cls.empty() || (!m_dsl && !enabled) || handle(n).raw() != n) return;
    auto& state = ensure_dsl(*this,m_dsl);
    auto* rec = state.lookup(n);
    if (!rec) {
        if (!enabled) return;
        const auto idx = state.alloc_record();
        state.bind_node(idx,n);
        rec = &state.records[idx];
        rec->cpp_part = true;
        if (get<Text>(n)) rec->label = rec->entity;
    }
    auto it = std::ranges::find(rec->classes,cls);
    if ((it!=rec->classes.end())==enabled) return;
    if (enabled) rec->classes.emplace_back(cls);
    else {
        if (std::size_t(it - rec->classes.begin()) < rec->intrinsic_classes) --rec->intrinsic_classes;
        rec->classes.erase(it);
    }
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

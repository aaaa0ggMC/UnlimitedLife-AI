#include <aui0/ui/svg.h>
#include <aui0/dsl.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <numbers>

namespace aui0::ui::svg {
namespace {
    using layout::Point;
    using View = std::string_view;
    constexpr View spaces = " \t\r\n";

    void skip(View& s, View chars = " \t\r\n,") {
        s.remove_prefix(std::min(s.size(), s.find_first_not_of(chars)));
    }

    bool read(View& s, float& n, bool flag = false) {
        skip(s);
        if (s.empty()) return false;
        if (flag) {
            if (s.front() != '0' && s.front() != '1') return false;
            n = s.front() - '0';
            s.remove_prefix(1);
            return true;
        }
        if (s.starts_with('+')) {
            s.remove_prefix(1);
            if (s.empty() || s.starts_with('-')) return false;
        }
        const auto [end, ec] = std::from_chars(s.data(), s.data()+s.size(), n);
        if (ec != std::errc{} || !std::isfinite(n)) return false;
        s.remove_prefix(end-s.data());
        return true;
    }

    // W3C endpoint-to-center conversion in rotated unit-ellipse coordinates.
    void arc(std::vector<Point>& points, Point p, Point q, const float* args) {
        if (p.x == q.x && p.y == q.y) return;
        double rx = std::abs(args[0]), ry = std::abs(args[1]);
        if (!rx || !ry) {
            points.push_back(q);
            return;
        }
        constexpr double pi = std::numbers::pi;
        const double phi = args[2]*pi/180, c = std::cos(phi), s = std::sin(phi);
        const double dx = (double(p.x)-q.x)/2, dy = (double(p.y)-q.y)/2;
        double x = (c*dx+s*dy)/rx, y = (c*dy-s*dx)/ry;
        const double scale = std::max(1., std::hypot(x,y));
        rx *= scale;
        ry *= scale;
        x /= scale;
        y /= scale;
        const double k = (args[3] == args[4] ? -1 : 1)*std::sqrt(std::max(0., 1/(x*x+y*y)-1));
        const double cx = k*y, cy = -k*x;
        const double start = std::atan2(y-cy,x-cx);
        double sweep = std::atan2(-y-cy,-x-cx)-start;
        if (args[4] && sweep <= 0) sweep += 2*pi;
        if (!args[4] && sweep >= 0) sweep -= 2*pi;
        const int count = std::max(8, int(std::ceil(std::abs(sweep)*16/pi)));
        for (int i=1; i<count; ++i) {
            const double angle = start+sweep*i/count;
            const double u = rx*(cx+std::cos(angle)), v = ry*(cy+std::sin(angle));
            points.push_back({float(p.x-dx+c*u-s*v),float(p.y-dy+s*u+c*v)});
        }
        points.push_back(q);
    }

    void emit(VectorCanvas& canvas, std::vector<Point>& points, const SvgIconOptions& o, bool closed) {
        if (points.size()<2) return;
        const float width = std::max(1.f, o.target_size>0 ? o.stroke_width*o.target_size/std::max(o.view_w,o.view_h) : o.stroke_width);
        float length = 0;
        Point prev = points.front();
        for (auto& p : points) {
            length += std::hypot(p.x-prev.x,p.y-prev.y);
            prev = p;
            p = {(p.x-o.view_x)/o.view_w,(p.y-o.view_y)/o.view_h};
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) return;
        }
        canvas.commands.push_back({.kind=CanvasCmdKind::Polyline,.points=points,.color=o.color,.width=width,.normalized=true});
        if (!o.round_caps) return;
        auto dot = [&](Point p, float scale) {
            canvas.commands.push_back({.kind=CanvasCmdKind::Circle,.points={p},.color=o.color,.width=width*scale,.normalized=true});
        };
        if (length<.5f) dot(points.front(),.6f);
        if (closed) {
            for (std::size_t i=0; i+1<points.size(); ++i) dot(points[i],.5f);
        } else {
            dot(points.front(),.5f);
            dot(points.back(),.5f);
        }
    }
}

void append_path(VectorCanvas& canvas, View d, const SvgIconOptions& opts) {
    if (!(opts.view_w>0 && opts.view_h>0)) return;
    std::vector<Point> points;
    Point p{}, start{}, control{};
    char cmd = 0, prev = 0;
    bool relative = false;
    while (true) {
        skip(d);
        if (d.empty()) break;
        const char ch = d.front();
        if ((ch>='A' && ch<='Z') || (ch>='a' && ch<='z')) {
            relative = ch>='a';
            cmd = relative ? ch-'a'+'A' : ch;
            d.remove_prefix(1);
        }
        if (!prev && cmd!='M') break;
        if (cmd=='Z') {
            if (p.x!=start.x || p.y!=start.y) points.push_back(start);
            emit(canvas,points,opts,true);
            points.clear();
            p = start;
            prev = cmd;
            cmd = 0;
            continue;
        }
        constexpr View commands = "MLHVQTCSA";
        constexpr int arity[] = {2,2,1,1,4,2,6,4,7};
        const auto index = commands.find(cmd);
        if (index==View::npos) break;
        float a[7]{};
        int n = 0;
        while (n<arity[index] && read(d,a[n],cmd=='A' && (n==3 || n==4))) ++n;
        if (n!=arity[index]) break;
        const Point origin = relative ? p : Point{};
        auto point = [&](int i) { return Point{origin.x+a[i],origin.y+a[i+1]}; };
        const Point q = cmd=='H' ? Point{origin.x+a[0],p.y} : cmd=='V' ? Point{p.x,origin.y+a[0]} : point(n-2);
        if (!std::isfinite(q.x) || !std::isfinite(q.y)) break;
        if (cmd=='M') {
            emit(canvas,points,opts,false);
            points.clear();
            start = q;
        } else if (points.empty()) points.push_back(p);

        if (cmd=='A') arc(points,p,q,a);
        else if (cmd=='Q' || cmd=='T' || cmd=='C' || cmd=='S') {
            const bool cubic = cmd=='C' || cmd=='S';
            const bool reflect = cubic ? prev=='C' || prev=='S' : prev=='Q' || prev=='T';
            const Point b = cmd=='C' || cmd=='Q' ? point(0) :
                reflect ? Point{2*p.x-control.x,2*p.y-control.y} : p;
            control = cubic ? point(n-4) : b;
            for (int i=1; i<12; ++i) {
                const float t = i/12.f, u = 1-t;
                auto eval = [&](float x, float y, float z, float w) {
                    return cubic ? u*u*u*x+3*u*u*t*y+3*u*t*t*z+t*t*t*w : u*u*x+2*u*t*y+t*t*w;
                };
                points.push_back({eval(p.x,b.x,control.x,q.x),eval(p.y,b.y,control.y,q.y)});
            }
            points.push_back(q);
        } else points.push_back(q);
        p = q;
        prev = cmd;
        if (cmd=='M') cmd = 'L';
    }
    emit(canvas,points,opts,false);
}

VectorCanvas from_path(View d, const SvgIconOptions& opts) {
    VectorCanvas canvas;
    append_path(canvas,d,opts);
    return canvas;
}

namespace {
    struct Tag {
        View attrs;

        View get(View key) const {
            View s = attrs;
            while (!s.empty()) {
                skip(s,spaces);
                const auto end = s.find_first_of("= \t\r\n");
                if (end==View::npos) break;
                const View name = s.substr(0,end);
                s.remove_prefix(end);
                skip(s,spaces);
                if (!s.starts_with('=')) break;
                s.remove_prefix(1);
                skip(s,spaces);
                if (!s.starts_with('\'') && !s.starts_with('"')) break;
                const auto close = s.find(s.front(),1);
                if (close==View::npos) break;
                if (name==key) return s.substr(1,close-1);
                s.remove_prefix(close+1);
            }
            return {};
        }

        float num(View key, float fallback = 0) const {
            View s = get(key);
            float v;
            return read(s,v) ? v : fallback;
        }
    };
}

VectorCanvas from_svg(View xml, Color current_color, float target_size) {
    VectorCanvas canvas;
    SvgIconOptions root{.color=current_color,.target_size=target_size};
    View rootStroke;
    while (!xml.empty()) {
        const auto open = xml.find('<');
        if (open==View::npos) break;
        xml.remove_prefix(open+1);
        if (xml.starts_with("!--")) {
            const auto end = xml.find("-->");
            if (end==View::npos) break;
            xml.remove_prefix(end+3);
            continue;
        }
        const auto close = xml.find('>');
        if (close==View::npos) break;
        const View tag = xml.substr(0,close);
        xml.remove_prefix(close+1);
        const View name = tag.substr(0,tag.find_first_of(spaces));
        const Tag t{tag.substr(name.size())};
        if (name=="svg") {
            View box = t.get("viewBox");
            float x,y,w,h;
            if (read(box,x) && read(box,y) && read(box,w) && read(box,h)) {
                root.view_x=x; root.view_y=y; root.view_w=w; root.view_h=h;
            } else {
                root.view_w=t.num("width",24); root.view_h=t.num("height",24);
            }
            root.stroke_width = t.num("stroke-width",root.stroke_width);
            rootStroke = t.get("stroke");
            continue;
        }
        auto o = root;
        o.stroke_width = t.num("stroke-width",root.stroke_width);
        View stroke = t.get("stroke");
        if (stroke.empty()) stroke = rootStroke;
        if (stroke=="none" || o.stroke_width<=0) continue;
        if (stroke=="black") o.color = Color::hex(0);
        else if (stroke=="white") o.color = Color::white();
        else if (!stroke.empty() && stroke!="currentColor") (void)dsl::Document::parse_color(stroke,o.color);

        auto add = [&](View d) { append_path(canvas,d,o); };
        if (name=="path") add(t.get("d"));
        else if (name=="line") add(std::format("M{} {}L{} {}",t.num("x1"),t.num("y1"),t.num("x2"),t.num("y2")));
        else if (name=="polyline" || name=="polygon") add(std::format("M{}{}",t.get("points"),name=="polygon" ? "Z" : ""));
        else if (name=="circle" || name=="ellipse") {
            const float x=t.num("cx"), y=t.num("cy");
            const float rx=t.num(name=="circle" ? "r" : "rx"), ry=name=="circle" ? rx : t.num("ry");
            if (rx>0 && ry>0) add(std::format("M{0} {1}A{2} {3} 0 1 0 {4} {1}A{2} {3} 0 1 0 {0} {1}Z",x-rx,y,rx,ry,x+rx));
        } else if (name=="rect") {
            const float x=t.num("x"), y=t.num("y"), w=t.num("width"), h=t.num("height");
            if (w<=0 || h<=0) continue;
            const float r = std::clamp(t.num("rx"),0.f,std::min(w,h)/2);
            if (!r) add(std::format("M{} {}h{}v{}H{}Z",x,y,w,h,x));
            else add(std::format("M{0} {1}H{2}a{3} {3} 0 0 1 {3} {3}V{4}a{3} {3} 0 0 1 -{3} {3}H{0}a{3} {3} 0 0 1 -{3} -{3}V{5}a{3} {3} 0 0 1 {3} -{3}Z",
                                 x+r,y,x+w-r,r,y+h-r,y+r));
        }
    }
    return canvas;
}
} // namespace aui0::ui::svg

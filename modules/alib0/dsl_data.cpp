#include <alib0/extra/dsl_data.h>

#include <cmath>

namespace alib0::internal {
namespace {
    using View = std::string_view;

    // Document 和事件入口共用构建器。父数组追加兄弟节点前，子节点已出栈。
    struct DslDataBuilder {
        struct Frame { DataArray* args; DataArray* children; };
        Data root;
        std::pmr::vector<Frame> stack;
        std::pmr::string scratch;

        explicit DslDataBuilder(std::pmr::memory_resource* mr) : root(mr), stack(mr), scratch(mr) {
            stack.push_back({nullptr, &root.set_array()});
        }

        void begin(View name) {
            auto& node = stack.back().children->emplace_back().set_object();
            node["name"] = name;
            stack.push_back({&node["args"].set_array(), &node["children"].set_array()});
        }

        void argument(const dsl::Argument& arg) {
            auto* dest = &stack.back().args->emplace_back();
            if (!arg.key.empty()) {
                auto& pair = dest->set_array();
                pair.reserve(2);
                pair.emplace_back(arg.key);
                dest = &pair.emplace_back();
            }
            if (arg.value.kind() == dsl::ValueKind::Literal) {
                const auto s = arg.value.raw();
                if (s == "null") return;
                if (s == "true" || s == "false") {
                    *dest = (s == "true");
                    return;
                }
                if (auto i = parse_i64_exact(s)) {
                    *dest = *i;
                    return;
                }
                // 超出 int64 范围的整数字面量保持文本，不经 double 截断。
                if (s.find_first_of(".eE") != View::npos) {
                    if (auto f = parse_f64_exact(s); f && std::isfinite(*f)) {
                        *dest = *f;
                        return;
                    }
                }
            }
            if (auto direct = arg.value.try_to<View>()) *dest = *direct;
            else {
                arg.value.decode_to(scratch);
                *dest = View(scratch);
            }
        }
    };

    // 节点名前会补 ':'，属性名则不能以 ':' 开头，否则会被解析成新节点。
    View word(const Data& d) {
        const auto* v = d.try_value();
        if (!v || !v->is_string()) return {};
        const auto s = v->as_string_view();
        return s.find_first_of(" \t\r\n\v\f{};=\"'") == View::npos ? s : View{};
    }

    bool append_argument(std::pmr::string& out, const Data& arg) {
        const Data* scalar = &arg;
        if (auto* pair = arg.try_array()) {
            if (pair->size() != 2) return false;
            const auto key = word((*pair)[0]);
            if (key.empty() || key.starts_with(':')) return false;
            out.append(key);
            out += '=';
            scalar = &(*pair)[1];
        }
        if (scalar->is_null()) {
            out += "null";
            return true;
        }
        const auto* v = scalar->try_value();
        if (!v || (v->is_float() && !std::isfinite(v->raw_float()))) return false;
        const auto text = v->as_string_view();
        if (v->is_string()) append_escaped_json_str(out, text);
        else {
            out.append(text);
            if (v->is_float() && text.find_first_of(".eE") == View::npos) out += ".0";
        }
        return true;
    }

    bool append_dsl(std::pmr::string& out, const Data& root, std::size_t indent, Reporter rep) {
        auto fail = [&](View reason) {
            rep.report(ErrorData::DumpError, "DSL dump: {}", reason);
            return false;
        };
        if (!root.is_array()) return fail("expected a root array of entries");
        struct Frame { const DataArray* entries; std::size_t next; };
        std::pmr::vector<Frame> stack(out.get_allocator().resource());
        stack.push_back({root.try_array(), 0});
        while (!stack.empty()) {
            auto& frame = stack.back();
            if (frame.next == frame.entries->size()) {
                stack.pop_back();
                if (!stack.empty()) out.append((stack.size() - 1) * indent, ' ').append("}\n");
                continue;
            }
            const auto& entry = frame.entries->values[frame.next++];
            auto* obj = entry.try_object();
            if (!obj) return fail("expected an entry object");
            auto* name = obj->at_ptr("name");
            auto* args = obj->at_ptr("args");
            auto* children = obj->at_ptr("children");
            const auto id = name ? word(*name) : View{};
            if (id.empty()) return fail("missing or invalid entry name");
            if (obj->size() != 1u + (args != nullptr) + (children != nullptr)) return fail("unknown entry field");
            if (args && !args->is_array()) return fail("expected an args array");
            if (children && !children->is_array()) return fail("expected a children array");
            out.append((stack.size() - 1) * indent, ' ');
            out += ':';
            out.append(id);
            if (args) {
                for (const auto& arg : *args->try_array()) {
                    out += ' ';
                    if (!append_argument(out, arg)) return fail("expected a scalar or [key, scalar] argument");
                }
            }
            if (children && !children->empty()) {
                out += " {";
                stack.push_back({children->try_array(), 0});
            }
            out += '\n';
        }
        return true;
    }
} // namespace
} // namespace alib0::internal

namespace alib0::dsl {
    Data to_data(const Document& doc, std::pmr::memory_resource* mr) {
        internal::DslDataBuilder builder(mr);
        for (const auto& node : doc.nodes()) {
            builder.stack.resize(node.depth + 1);
            builder.begin(node.name);
            builder.stack.back().args->reserve(node.argument_count);
            for (const auto& arg : doc.arguments(node)) builder.argument(arg);
        }
        return std::move(builder.root);
    }
} // namespace alib0::dsl

namespace alib0::data {
    bool DSL::parse(std::string_view text, Data& root, Reporter rep) const {
        internal::DslDataBuilder builder(root.get_allocator());
        auto emit = [&](const dsl::Event& ev) {
            switch (ev.kind) {
            case dsl::EventKind::Begin: builder.begin(ev.name); break;
            case dsl::EventKind::Argument: builder.argument(ev.argument); break;
            case dsl::EventKind::End: builder.stack.pop_back(); break;
            }
        };
        if (!(cfg.simd ? dsl::parse<true>(text, emit, rep) : dsl::parse(text, emit, rep))) return false;
        root = std::move(builder.root);
        return true;
    }

    bool DSL::dump(std::pmr::string& out, const Data& root, Reporter rep) const {
        const auto start = out.size();
        if (internal::append_dsl(out, root, cfg.indent, rep)) return true;
        out.resize(start);
        return false;
    }

    bool DSL::dump(IOContext& ctx, const Data& root, Reporter rep) const {
        std::pmr::string out(root.get_allocator());
        return dump(out, root, rep) && ctx.write_all(std::string_view(out), rep);
    }
} // namespace alib0::data

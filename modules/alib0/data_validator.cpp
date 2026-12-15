#include <alib0/data/validator.h>
#include <alib0/data/json.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

namespace alib0 {

    namespace {

        inline bool is_ws(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n';
        }

        inline std::string to_lower_ascii(std::string_view sv) {
            std::string out(sv);
            for (char& c : out) {
                if (c >= 'A' && c <= 'Z') {
                    c = static_cast<char>(c - 'A' + 'a');
                }
            }
            return out;
        }

        inline bool iequals(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i) {
                char ca = a[i];
                char cb = b[i];
                if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
                if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
                if (ca != cb) return false;
            }
            return true;
        }

        inline std::optional<TypeConstraint> parse_type_name(std::string_view name) noexcept {
            if (iequals(name, "any") || iequals(name, "none")) return TypeConstraint::Any;
            if (iequals(name, "null"))                         return TypeConstraint::Null;
            if (iequals(name, "value"))                        return TypeConstraint::Value;
            if (iequals(name, "string") || iequals(name, "str")) return TypeConstraint::String;
            if (iequals(name, "int") || iequals(name, "integer")) return TypeConstraint::Int;
            if (iequals(name, "float") || iequals(name, "double") || iequals(name, "number")) return TypeConstraint::Float;
            if (iequals(name, "bool") || iequals(name, "boolean")) return TypeConstraint::Bool;
            if (iequals(name, "array") || iequals(name, "list")) return TypeConstraint::Array;
            if (iequals(name, "object") || iequals(name, "obj")) return TypeConstraint::Object;
            return std::nullopt;
        }

        struct DirectiveToken {
            std::string name;
            bool has_args = false;
            std::vector<std::string> args;
        };

        /// 惰性路径段（DFS 顺序存放在 path_trail 中，仅报错时复用单个 std::string 拼接）
        struct PathSegment {
            std::string_view key {};
            std::size_t index = 0;
            bool is_index = false;
        };

        std::string_view format_lazy_path(
            std::string& buf,
            std::span<const PathSegment> trail,
            const PathSegment* extra = nullptr
        ) {
            buf.clear();
            auto append_seg = [&](const PathSegment& seg) {
                buf.push_back('/');
                if (seg.is_index) {
                    char num[32];
                    const auto res = std::to_chars(num, num + sizeof(num), seg.index);
                    buf.append(num, static_cast<std::size_t>(res.ptr - num));
                } else {
                    buf.append(seg.key);
                }
            };
            for (const auto& seg : trail) {
                append_seg(seg);
            }
            if (extra != nullptr) {
                append_seg(*extra);
            }
            if (buf.empty()) {
                buf.push_back('/');
            }
            return buf;
        }

        bool parse_arg_list(
            std::string_view expr,
            std::size_t& pos,
            std::vector<std::string>& out_args,
            std::string_view path,
            Reporter& rep
        ) {
            ++pos; // consume '('
            while (pos < expr.size()) {
                while (pos < expr.size() && (is_ws(expr[pos]) || expr[pos] == ',')) {
                    ++pos;
                }
                if (pos >= expr.size()) {
                    rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': unclosed '(' in '{}'", path, expr);
                    return false;
                }
                if (expr[pos] == ')') {
                    ++pos;
                    return true;
                }

                std::string arg;
                if (expr[pos] == '"' || expr[pos] == '\'') {
                    const char quote = expr[pos++];
                    bool closed = false;
                    while (pos < expr.size()) {
                        const char c = expr[pos++];
                        if (c == quote) {
                            closed = true;
                            break;
                        }
                        if (c == '\\' && pos < expr.size()) {
                            arg.push_back(expr[pos++]);
                        } else {
                            arg.push_back(c);
                        }
                    }
                    if (!closed) {
                        rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': unclosed quote in '{}'", path, expr);
                        return false;
                    }
                } else {
                    while (pos < expr.size() && !is_ws(expr[pos]) && expr[pos] != ',' && expr[pos] != ')') {
                        arg.push_back(expr[pos++]);
                    }
                }
                out_args.push_back(std::move(arg));
            }
            rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': unclosed '(' in '{}'", path, expr);
            return false;
        }

        bool tokenize_restriction(
            std::string_view expr,
            std::vector<DirectiveToken>& out,
            std::string_view path,
            Reporter& rep
        ) {
            std::size_t pos = 0;
            while (pos < expr.size()) {
                while (pos < expr.size() && (is_ws(expr[pos]) || expr[pos] == '|')) {
                    ++pos;
                }
                if (pos >= expr.size()) {
                    break;
                }

                DirectiveToken tok;
                while (pos < expr.size() && !is_ws(expr[pos]) && expr[pos] != '|' && expr[pos] != '(') {
                    tok.name.push_back(expr[pos++]);
                }
                if (tok.name.empty()) {
                    rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': unexpected '(' at offset {}", path, pos);
                    return false;
                }
                while (pos < expr.size() && is_ws(expr[pos])) {
                    ++pos;
                }
                if (pos < expr.size() && expr[pos] == '(') {
                    tok.has_args = true;
                    if (!parse_arg_list(expr, pos, tok.args, path, rep)) {
                        return false;
                    }
                }
                out.push_back(std::move(tok));
            }
            return true;
        }

        bool apply_restriction_expr(
            std::string_view expr,
            Validator::SchemaNode& node,
            std::pmr::memory_resource* mr,
            std::string_view path,
            Reporter& rep
        ) {
            std::vector<DirectiveToken> tokens;
            if (!tokenize_restriction(expr, tokens, path, rep)) {
                return false;
            }

            for (const auto& tok : tokens) {
                const std::string lower = to_lower_ascii(tok.name);

                if (!tok.has_args) {
                    if (auto tc = parse_type_name(lower)) {
                        node.type = *tc;
                        continue;
                    }
                    if (lower == "required") {
                        node.required = true;
                        continue;
                    }
                    if (lower == "optional") {
                        node.required = false;
                        continue;
                    }
                    if (lower == "override" || lower == "override_conflict") {
                        node.override_conflict = true;
                        continue;
                    }
                    if (lower == "strict") {
                        node.strict_object = true;
                        continue;
                    }
                    rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': unknown directive '{}'", path, tok.name);
                    return false;
                }

                if (lower == "type") {
                    if (tok.args.size() != 1) {
                        rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': type() expects 1 argument", path);
                        return false;
                    }
                    auto tc = parse_type_name(tok.args[0]);
                    if (!tc.has_value()) {
                        rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': unknown type '{}'", path, tok.args[0]);
                        return false;
                    }
                    node.type = *tc;
                } else if (lower == "min") {
                    if (tok.args.size() != 1) {
                        rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': min() expects 1 numeric argument", path);
                        return false;
                    }
                    auto v = internal::parse_f64_exact(tok.args[0]);
                    if (!v.has_value()) {
                        rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': invalid min('{}')", path, tok.args[0]);
                        return false;
                    }
                    node.min_bound = *v;
                } else if (lower == "max") {
                    if (tok.args.size() != 1) {
                        rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': max() expects 1 numeric argument", path);
                        return false;
                    }
                    auto v = internal::parse_f64_exact(tok.args[0]);
                    if (!v.has_value()) {
                        rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': invalid max('{}')", path, tok.args[0]);
                        return false;
                    }
                    node.max_bound = *v;
                } else if (lower == "range") {
                    if (tok.args.size() != 2) {
                        rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': range() expects 2 numeric arguments", path);
                        return false;
                    }
                    auto lo = internal::parse_f64_exact(tok.args[0]);
                    auto hi = internal::parse_f64_exact(tok.args[1]);
                    if (!lo.has_value() || !hi.has_value()) {
                        rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': invalid range({}, {})", path, tok.args[0], tok.args[1]);
                        return false;
                    }
                    node.min_bound = *lo;
                    node.max_bound = *hi;
                } else if (lower == "enum") {
                    if (tok.args.empty()) {
                        rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': enum() requires at least 1 item", path);
                        return false;
                    }
                    if (node.type == TypeConstraint::Any || node.type == TypeConstraint::Value) {
                        node.type = TypeConstraint::String;
                    } else if (node.type != TypeConstraint::String && node.type != TypeConstraint::Int) {
                        rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': enum() incompatible with type {}", path, type_constraint_name(node.type));
                        return false;
                    }
                    for (const auto& item : tok.args) {
                        node.enums.emplace(item);
                    }
                } else if (lower == "check" || lower == "validate") {
                    if (tok.args.empty()) {
                        rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': {}() requires method name", path, tok.name);
                        return false;
                    }
                    Validator::CheckCall call(mr);
                    call.method.assign(tok.args[0]);
                    call.args.reserve(tok.args.size() - 1);
                    for (std::size_t i = 1; i < tok.args.size(); ++i) {
                        call.args.emplace_back(tok.args[i]);
                    }
                    node.checks.push_back(std::move(call));
                } else {
                    rep.report(ErrorValidator::SchemaSyntaxError, "Schema '{}': unknown directive '{}()'", path, tok.name);
                    return false;
                }
            }

            if (node.min_bound.has_value() && node.max_bound.has_value() && *node.min_bound > *node.max_bound) {
                rep.report(
                    ErrorValidator::SchemaSyntaxError,
                    "Schema '{}': min({}) > max({})",
                    path,
                    *node.min_bound,
                    *node.max_bound
                );
                return false;
            }
            return true;
        }

        bool check_type_matches(TypeConstraint tc, const Data& doc) noexcept {
            switch (tc) {
            case TypeConstraint::Any:    return true;
            case TypeConstraint::Null:   return doc.is_null();
            case TypeConstraint::Value:  return doc.is_value();
            case TypeConstraint::String: return doc.is_value() && doc.try_value()->is_string();
            case TypeConstraint::Int:    return doc.is_value() && doc.try_value()->is_int();
            case TypeConstraint::Float:  return doc.is_value() && (doc.try_value()->is_float() || doc.try_value()->is_int());
            case TypeConstraint::Bool:   return doc.is_value() && doc.try_value()->is_bool();
            case TypeConstraint::Array:  return doc.is_array();
            case TypeConstraint::Object: return doc.is_object();
            }
            return false;
        }

        std::optional<double> measure_bound_metric(const Data& doc) noexcept {
            switch (doc.kind()) {
            case DataKind::Null:
                return std::nullopt;
            case DataKind::Value: {
                const auto& v = *doc.try_value();
                switch (v.kind()) {
                case ValueKind::Int:    return static_cast<double>(v.raw_int());
                case ValueKind::Float:  return v.raw_float();
                case ValueKind::String: return static_cast<double>(v.as_string_view().size());
                case ValueKind::Bool:   return std::nullopt;
                }
                return std::nullopt;
            }
            case DataKind::Array:
                return static_cast<double>(doc.try_array()->size());
            case DataKind::Object:
                return static_cast<double>(doc.try_object()->size());
            }
            return std::nullopt;
        }

    } // namespace

    // ==================== 100% 迭代式 Schema 编译 ====================

    bool Validator::compile(std::string_view schema_json, Reporter rep) {
        Data doc(m_mr);
        if (!doc.load_from_memory(schema_json, data::JSON(), rep)) {
            return false;
        }
        return compile(doc, rep);
    }

    bool Validator::compile(const Data& schema_doc, Reporter rep) {
        m_nodes.clear();
        m_root = &(*m_nodes.emplace(m_mr));

        struct CompileJob {
            const Data* src;
            SchemaNode* out;
            std::string path;
        };

        std::vector<CompileJob> stack;
        stack.reserve(32);
        stack.push_back(CompileJob{&schema_doc, m_root, "/"});

        while (!stack.empty()) {
            CompileJob job = std::move(stack.back());
            stack.pop_back();

            const Data& src = *job.src;
            SchemaNode& out = *job.out;
            const std::string& path = job.path;
            out.reset();

            switch (src.kind()) {
            case DataKind::Null:
                break;

            case DataKind::Value: {
                if (!src.try_value()->is_string()) {
                    rep.report(ErrorValidator::InvalidSchemaNode, "Schema '{}': leaf rule must be a string", path);
                    return false;
                }
                if (!apply_restriction_expr(src.try_value()->as_string_view(), out, m_mr, path, rep)) {
                    return false;
                }
                break;
            }

            case DataKind::Array: {
                const auto& arr = *src.try_array();
                if (arr.empty() || !arr.values[0].is_value() || !arr.values[0].try_value()->is_string()) {
                    rep.report(ErrorValidator::InvalidSchemaNode, "Schema '{}': array schema must start with a string directive", path);
                    return false;
                }
                const std::string_view head = arr.values[0].try_value()->as_string_view();

                if (iequals(head, data_schema_list_key)) {
                    if (arr.size() != 2 && arr.size() != 3) {
                        rep.report(ErrorValidator::InvalidSchemaNode, "Schema '{}': $alib0_list expects [\"$alib0_list\", [rules,] elem_schema]", path);
                        return false;
                    }
                    out.type = TypeConstraint::Array;
                    out.is_tuple = false;
                    if (arr.size() == 3) {
                        if (!arr.values[1].is_value() || !arr.values[1].try_value()->is_string()) {
                            rep.report(ErrorValidator::InvalidSchemaNode, "Schema '{}': $alib0_list rules must be a string", path);
                            return false;
                        }
                        if (!apply_restriction_expr(arr.values[1].try_value()->as_string_view(), out, m_mr, path, rep)) {
                            return false;
                        }
                        out.type = TypeConstraint::Array;
                    }
                    SchemaNode* sub_node = &(*m_nodes.emplace(m_mr));
                    out.array_subs.push_back(sub_node);
                    stack.push_back(CompileJob{&arr.values.back(), sub_node, path + "/*"});
                    break;
                }

                if (iequals(head, data_schema_tuple_key)) {
                    if (arr.size() < 2) {
                        rep.report(ErrorValidator::InvalidSchemaNode, "Schema '{}': $alib0_tuple requires at least 1 element schema", path);
                        return false;
                    }
                    out.type = TypeConstraint::Array;
                    out.is_tuple = true;
                    out.array_subs.reserve(arr.size() - 1);
                    for (std::size_t i = 1; i < arr.size(); ++i) {
                        out.array_subs.push_back(&(*m_nodes.emplace(m_mr)));
                    }
                    for (std::size_t i = arr.size(); i-- > 1;) {
                        stack.push_back(CompileJob{
                            &arr.values[i],
                            out.array_subs[i - 1],
                            path + "/" + std::to_string(i - 1)
                        });
                    }
                    break;
                }

                if (arr.size() == 2) {
                    if (!apply_restriction_expr(head, out, m_mr, path, rep)) {
                        return false;
                    }
                    const Data& def = arr.values[1];
                    if (!check_type_matches(out.type, def)) {
                        rep.report(
                            ErrorValidator::InvalidSchemaNode,
                            "Schema '{}': default value does not match type {}",
                            path,
                            type_constraint_name(out.type)
                        );
                        return false;
                    }
                    if (!out.enums.empty()) {
                        if (!def.is_value() || !out.enums.contains(def.try_value()->as_string_view())) {
                            rep.report(ErrorValidator::InvalidSchemaNode, "Schema '{}': default value not in enum set", path);
                            return false;
                        }
                    }
                    out.default_value.emplace(def, m_mr);
                    break;
                }

                rep.report(ErrorValidator::InvalidSchemaNode, "Schema '{}': unsupported array schema of length {}", path, arr.size());
                return false;
            }

            case DataKind::Object: {
                out.type = TypeConstraint::Object;
                const auto& obj = *src.try_object();
                if (const Data* self_node = obj.at_ptr(data_schema_self_key)) {
                    if (!self_node->is_value() || !self_node->try_value()->is_string()) {
                        rep.report(ErrorValidator::InvalidSchemaNode, "Schema '{}': $alib0_self rule must be a string", path);
                        return false;
                    }
                    if (!apply_restriction_expr(self_node->try_value()->as_string_view(), out, m_mr, path, rep)) {
                        return false;
                    }
                    if (out.type != TypeConstraint::Any && out.type != TypeConstraint::Object) {
                        rep.report(ErrorValidator::InvalidSchemaNode, "Schema '{}': $alib0_self type must be Object or Any", path);
                        return false;
                    }
                    out.type = TypeConstraint::Object;
                }

                out.children.reserve(obj.size());
                for (auto [k, child_doc] : obj) {
                    if (std::string_view(k) == data_schema_self_key) {
                        continue;
                    }
                    SchemaNode* child_node = &(*m_nodes.emplace(m_mr));
                    out.children.emplace_back(std::string_view(k), child_node, m_mr);
                    std::string child_path = (path == "/") ? ("/" + std::string(k)) : (path + "/" + std::string(k));
                    stack.push_back(CompileJob{&child_doc, child_node, std::move(child_path)});
                }
                std::sort(out.children.begin(), out.children.end(), [](const SchemaNode::ChildEntry& a, const SchemaNode::ChildEntry& b) {
                    return std::string_view(a.key) < std::string_view(b.key);
                });
                break;
            }
            }
        }
        return true;
    }

    // ==================== 100% 迭代式校验引擎（惰性路径零热路径分配） ====================

    bool Validator::validate(Data& doc, Reporter rep, ValidateOptions opts) const {
        struct ValidateFrame {
            const SchemaNode* rule;
            Data* target;
            std::size_t path_depth;
            std::string_view seg_key {};
            std::size_t seg_index = 0;
            bool seg_is_index = false;
        };

        struct DynValidateScratch {
            std::vector<ValidateFrame> stack;
            std::vector<PathSegment> path_trail;
            std::string path_buf;
            std::vector<std::string_view> arg_views;
            bool in_use = false;

            DynValidateScratch() {
                stack.reserve(32);
                path_trail.reserve(32);
            }
        };

        static thread_local DynValidateScratch tl_scratch;
        std::optional<DynValidateScratch> fallback_scratch;
        DynValidateScratch* scratch_ptr = nullptr;
        if (!tl_scratch.in_use) [[likely]] {
            tl_scratch.in_use = true;
            scratch_ptr = &tl_scratch;
        } else {
            scratch_ptr = &fallback_scratch.emplace();
        }
        struct ScratchGuard {
            DynValidateScratch* ptr;
            bool is_tls;
            ~ScratchGuard() {
                if (is_tls) ptr->in_use = false;
            }
        } guard{scratch_ptr, scratch_ptr == &tl_scratch};

        auto& stack = scratch_ptr->stack;
        auto& path_trail = scratch_ptr->path_trail;
        auto& path_buf = scratch_ptr->path_buf;
        auto& arg_views = scratch_ptr->arg_views;
        stack.clear();
        path_trail.clear();

        auto cur_path = [&]() -> std::string_view {
            return format_lazy_path(path_buf, path_trail);
        };
        auto child_key_path = [&](std::string_view k) -> std::string_view {
            const PathSegment extra{k, 0, false};
            return format_lazy_path(path_buf, path_trail, &extra);
        };

        if (m_root == nullptr) {
            return true;
        }
        stack.push_back(ValidateFrame{m_root, &doc, 0, {}, 0, false});
        bool all_ok = true;

        while (!stack.empty()) {
            const ValidateFrame frame = stack.back();
            stack.pop_back();

            // 维护 DFS 当前路径段栈（零堆分配）
            if (frame.path_depth > 0) {
                path_trail.resize(frame.path_depth - 1);
                path_trail.push_back(PathSegment{frame.seg_key, frame.seg_index, frame.seg_is_index});
            } else {
                path_trail.clear();
            }

            const SchemaNode& rule = *frame.rule;
            Data& target = *frame.target;

            auto check_self = [&](Reporter& local_rep) -> bool {
                if (!check_type_matches(rule.type, target)) {
                    local_rep.report(
                        ErrorValidator::TypeMismatch,
                        "Path '{}': expected type {}, got {}",
                        cur_path(),
                        type_constraint_name(rule.type),
                        data_kind_name(target.kind())
                    );
                    return false;
                }

                if (rule.min_bound.has_value() || rule.max_bound.has_value()) {
                    const auto metric = measure_bound_metric(target);
                    if (metric.has_value()) {
                        if (rule.min_bound.has_value() && *metric < *rule.min_bound) {
                            local_rep.report(
                                ErrorValidator::RangeViolation,
                                "Path '{}': value/length {} < min({})",
                                cur_path(),
                                *metric,
                                *rule.min_bound
                            );
                            return false;
                        }
                        if (rule.max_bound.has_value() && *metric > *rule.max_bound) {
                            local_rep.report(
                                ErrorValidator::RangeViolation,
                                "Path '{}': value/length {} > max({})",
                                cur_path(),
                                *metric,
                                *rule.max_bound
                            );
                            return false;
                        }
                    }
                }

                if (!rule.enums.empty()) {
                    const bool in_enum = target.is_value() && rule.enums.contains(target.try_value()->as_string_view());
                    if (!in_enum) {
                        local_rep.report(
                            ErrorValidator::EnumMismatch,
                            "Path '{}': value '{}' is not in allowed enum set",
                            cur_path(),
                            target.is_value() ? target.try_value()->as_string_view() : data_kind_name(target.kind())
                        );
                        return false;
                    }
                }

                for (const auto& call : rule.checks) {
                    auto it = m_checks.find(call.method);
                    if (it == m_checks.end()) {
                        local_rep.report(
                            ErrorValidator::MissingCheckMethod,
                            "Path '{}': unregistered check method '{}'",
                            cur_path(),
                            std::string_view(call.method)
                        );
                        return false;
                    }
                    arg_views.clear();
                    for (const auto& a : call.args) {
                        arg_views.emplace_back(a);
                    }
                    if (!it->second(target, arg_views, local_rep)) {
                        local_rep.report(
                            ErrorValidator::CustomCheckFailed,
                            "Path '{}': check '{}' failed",
                            cur_path(),
                            std::string_view(call.method)
                        );
                        return false;
                    }
                }
                return true;
            };

            if (rule.override_conflict && rule.default_value.has_value()) {
                Reporter silent = Reporter::silent();
                if (!check_self(silent)) {
                    target = Data(*rule.default_value, target.get_allocator());
                    continue;
                }
            } else {
                if (!check_self(rep)) {
                    all_ok = false;
                    if (opts.stop_on_first) return false;
                    continue;
                }
            }

            const std::size_t child_depth = frame.path_depth + 1;

            if (rule.type == TypeConstraint::Object && target.is_object()) {
                auto& obj = *target.try_object();
                std::size_t matched_keys = 0;
                for (const auto& entry : rule.children) {
                    const std::string_view k(entry.key);
                    const SchemaNode& child_rule = *entry.node;
                    if (Data* child = obj.at_ptr(k)) {
                        ++matched_keys;
                        stack.push_back(ValidateFrame{entry.node, child, child_depth, k, 0, false});
                    } else if (!opts.ignore_missing) {
                        if (child_rule.default_value.has_value()) {
                            ++matched_keys;
                            obj[k] = Data(*child_rule.default_value, target.get_allocator());
                        } else if (child_rule.required) {
                            rep.report(
                                ErrorValidator::MissingRequired,
                                "Path '{}': missing required key '{}'",
                                child_key_path(k),
                                k
                            );
                            all_ok = false;
                            if (opts.stop_on_first) return false;
                        }
                    }
                }

                if (rule.strict_object && obj.size() > matched_keys) {
                    for (auto [k, _] : obj) {
                        const std::string_view kv(k);
                        std::size_t lo = 0;
                        std::size_t hi = rule.children.size();
                        bool found = false;
                        while (lo < hi) {
                            const std::size_t mid = lo + ((hi - lo) >> 1);
                            const std::string_view mk(rule.children[mid].key);
                            if (mk == kv) { found = true; break; }
                            if (mk < kv) lo = mid + 1;
                            else hi = mid;
                        }
                        if (!found) {
                            rep.report(
                                ErrorValidator::UnknownKey,
                                "Path '{}': unknown key '{}' not permitted by strict schema",
                                child_key_path(kv),
                                kv
                            );
                            all_ok = false;
                            if (opts.stop_on_first) return false;
                        }
                    }
                }
            } else if (rule.type == TypeConstraint::Array && target.is_array() && !rule.array_subs.empty()) {
                auto& arr = *target.try_array();
                if (rule.is_tuple) {
                    if (arr.size() != rule.array_subs.size()) {
                        rep.report(
                            ErrorValidator::TupleSizeMismatch,
                            "Path '{}': tuple expects {} elements, got {}",
                            cur_path(),
                            rule.array_subs.size(),
                            arr.size()
                        );
                        all_ok = false;
                        if (opts.stop_on_first) return false;
                        continue;
                    }
                    for (std::size_t i = arr.size(); i-- > 0;) {
                        const SchemaNode* sub = rule.array_subs[i];
                        if (!opts.ignore_missing && arr.values[i].is_null() &&
                            sub->default_value.has_value() && sub->type != TypeConstraint::Null) {
                            arr.values[i] = Data(*sub->default_value, target.get_allocator());
                        }
                        stack.push_back(ValidateFrame{sub, &arr.values[i], child_depth, {}, i, true});
                    }
                } else {
                    const SchemaNode* elem_rule = rule.array_subs[0];
                    for (std::size_t i = arr.size(); i-- > 0;) {
                        if (!opts.ignore_missing && arr.values[i].is_null() &&
                            elem_rule->default_value.has_value() && elem_rule->type != TypeConstraint::Null) {
                            arr.values[i] = Data(*elem_rule->default_value, target.get_allocator());
                        }
                        stack.push_back(ValidateFrame{elem_rule, &arr.values[i], child_depth, {}, i, true});
                    }
                }
            }
        }

        return all_ok;
    }

    // ==================== 100% 迭代式 StaticSchema 校验引擎（零 Schema 堆分配 / .rodata 直读） ====================

    bool Validator::validate(Data& doc, const StaticSchema& schema, Reporter rep, ValidateOptions opts) const {
        if (schema.empty()) {
            return true;
        }

        struct StaticFrame {
            const StaticSchemaNode* rule;
            Data* target;
            std::size_t path_depth;
            std::string_view seg_key {};
            std::size_t seg_index = 0;
            bool seg_is_index = false;
        };

        auto children_contains = [](StaticSlice<StaticChildEntry> children, std::string_view key) noexcept -> bool {
            std::size_t lo = 0;
            std::size_t hi = children.len;
            while (lo < hi) {
                const std::size_t mid = lo + ((hi - lo) >> 1);
                const std::string_view mk = children.ptr[mid].key.view();
                if (mk == key) return true;
                if (mk < key) lo = mid + 1;
                else hi = mid;
            }
            return false;
        };

        struct StaticValidateScratch {
            std::vector<StaticFrame> stack;
            std::vector<PathSegment> path_trail;
            std::string path_buf;
            std::vector<std::string_view> arg_views;
            bool in_use = false;

            StaticValidateScratch() {
                stack.reserve(32);
                path_trail.reserve(32);
            }
        };

        static thread_local StaticValidateScratch tl_scratch;
        std::optional<StaticValidateScratch> fallback_scratch;
        StaticValidateScratch* scratch_ptr = nullptr;
        if (!tl_scratch.in_use) [[likely]] {
            tl_scratch.in_use = true;
            scratch_ptr = &tl_scratch;
        } else {
            scratch_ptr = &fallback_scratch.emplace();
        }
        struct ScratchGuard {
            StaticValidateScratch* ptr;
            bool is_tls;
            ~ScratchGuard() {
                if (is_tls) ptr->in_use = false;
            }
        } guard{scratch_ptr, scratch_ptr == &tl_scratch};

        auto& stack = scratch_ptr->stack;
        auto& path_trail = scratch_ptr->path_trail;
        auto& path_buf = scratch_ptr->path_buf;
        auto& arg_views = scratch_ptr->arg_views;
        stack.clear();
        path_trail.clear();

        auto cur_path = [&]() -> std::string_view {
            return format_lazy_path(path_buf, path_trail);
        };
        auto child_key_path = [&](std::string_view k) -> std::string_view {
            const PathSegment extra{k, 0, false};
            return format_lazy_path(path_buf, path_trail, &extra);
        };

        const StaticSchemaNode* const nodes = schema.nodes.ptr;
        stack.push_back(StaticFrame{nodes, &doc, 0, {}, 0, false});
        bool all_ok = true;

        while (!stack.empty()) {
            const StaticFrame frame = stack.back();
            stack.pop_back();

            if (frame.path_depth > 0) {
                path_trail.resize(frame.path_depth - 1);
                path_trail.push_back(PathSegment{frame.seg_key, frame.seg_index, frame.seg_is_index});
            } else {
                path_trail.clear();
            }

            const StaticSchemaNode& rule = *frame.rule;
            Data& target = *frame.target;

            auto check_self = [&](Reporter& local_rep) -> bool {
                if (!check_type_matches(rule.type, target)) {
                    local_rep.report(
                        ErrorValidator::TypeMismatch,
                        "Path '{}': expected type {}, got {}",
                        cur_path(),
                        type_constraint_name(rule.type),
                        data_kind_name(target.kind())
                    );
                    return false;
                }

                if (rule.has_min || rule.has_max) {
                    const auto metric = measure_bound_metric(target);
                    if (metric.has_value()) {
                        if (rule.has_min && *metric < rule.min_bound) {
                            local_rep.report(
                                ErrorValidator::RangeViolation,
                                "Path '{}': value/length {} < min({})",
                                cur_path(),
                                *metric,
                                rule.min_bound
                            );
                            return false;
                        }
                        if (rule.has_max && *metric > rule.max_bound) {
                            local_rep.report(
                                ErrorValidator::RangeViolation,
                                "Path '{}': value/length {} > max({})",
                                cur_path(),
                                *metric,
                                rule.max_bound
                            );
                            return false;
                        }
                    }
                }

                if (!rule.enums.empty()) {
                    bool in_enum = false;
                    if (target.is_value()) {
                        const std::string_view sv = target.try_value()->as_string_view();
                        for (const auto& e : rule.enums.span()) {
                            if (e.view() == sv) {
                                in_enum = true;
                                break;
                            }
                        }
                    }
                    if (!in_enum) {
                        local_rep.report(
                            ErrorValidator::EnumMismatch,
                            "Path '{}': value '{}' is not in allowed enum set",
                            cur_path(),
                            target.is_value() ? target.try_value()->as_string_view() : data_kind_name(target.kind())
                        );
                        return false;
                    }
                }

                for (const auto& call : rule.checks.span()) {
                    const std::string_view method = call.method.view();
                    auto it = m_checks.find(method);
                    if (it == m_checks.end()) {
                        local_rep.report(
                            ErrorValidator::MissingCheckMethod,
                            "Path '{}': unregistered check method '{}'",
                            cur_path(),
                            method
                        );
                        return false;
                    }
                    arg_views.clear();
                    for (const auto& a : call.args.span()) {
                        arg_views.push_back(a.view());
                    }
                    if (!it->second(target, arg_views, local_rep)) {
                        local_rep.report(
                            ErrorValidator::CustomCheckFailed,
                            "Path '{}': check '{}' failed",
                            cur_path(),
                            method
                        );
                        return false;
                    }
                }
                return true;
            };

            if (rule.override_conflict && rule.default_value.has_value()) {
                Reporter silent = Reporter::silent();
                if (!check_self(silent)) {
                    rule.default_value.apply_to(target);
                    continue;
                }
            } else {
                if (!check_self(rep)) {
                    all_ok = false;
                    if (opts.stop_on_first) return false;
                    continue;
                }
            }

            const std::size_t child_depth = frame.path_depth + 1;

            if (rule.type == TypeConstraint::Object && target.is_object()) {
                auto& obj = *target.try_object();
                std::size_t matched_keys = 0;
                for (const auto& entry : rule.children.span()) {
                    const std::string_view k = entry.key.view();
                    const StaticSchemaNode* child_rule = nodes + entry.node_idx;
                    if (Data* child = obj.at_ptr(k)) {
                        ++matched_keys;
                        stack.push_back(StaticFrame{child_rule, child, child_depth, k, 0, false});
                    } else if (!opts.ignore_missing) {
                        if (child_rule->default_value.has_value()) {
                            ++matched_keys;
                            child_rule->default_value.apply_to(obj[k]);
                        } else if (child_rule->required) {
                            rep.report(
                                ErrorValidator::MissingRequired,
                                "Path '{}': missing required key '{}'",
                                child_key_path(k),
                                k
                            );
                            all_ok = false;
                            if (opts.stop_on_first) return false;
                        }
                    }
                }

                if (rule.strict_object && obj.size() > matched_keys) {
                    for (auto [k, _] : obj) {
                        if (!children_contains(rule.children, k)) {
                            rep.report(
                                ErrorValidator::UnknownKey,
                                "Path '{}': unknown key '{}' not permitted by strict schema",
                                child_key_path(k),
                                std::string_view(k)
                            );
                            all_ok = false;
                            if (opts.stop_on_first) return false;
                        }
                    }
                }
            } else if (rule.type == TypeConstraint::Array && target.is_array() && !rule.array_subs.empty()) {
                auto& arr = *target.try_array();
                const auto subs = rule.array_subs.span();
                if (rule.is_tuple) {
                    if (arr.size() != subs.size()) {
                        rep.report(
                            ErrorValidator::TupleSizeMismatch,
                            "Path '{}': tuple expects {} elements, got {}",
                            cur_path(),
                            subs.size(),
                            arr.size()
                        );
                        all_ok = false;
                        if (opts.stop_on_first) return false;
                        continue;
                    }
                    for (std::size_t i = arr.size(); i-- > 0;) {
                        const StaticSchemaNode* sub = nodes + subs[i];
                        if (!opts.ignore_missing && arr.values[i].is_null() &&
                            sub->default_value.has_value() && sub->type != TypeConstraint::Null) {
                            sub->default_value.apply_to(arr.values[i]);
                        }
                        stack.push_back(StaticFrame{sub, &arr.values[i], child_depth, {}, i, true});
                    }
                } else {
                    const StaticSchemaNode* elem_rule = nodes + subs[0];
                    for (std::size_t i = arr.size(); i-- > 0;) {
                        if (!opts.ignore_missing && arr.values[i].is_null() &&
                            elem_rule->default_value.has_value() && elem_rule->type != TypeConstraint::Null) {
                            elem_rule->default_value.apply_to(arr.values[i]);
                        }
                        stack.push_back(StaticFrame{elem_rule, &arr.values[i], child_depth, {}, i, true});
                    }
                }
            }
        }

        return all_ok;
    }

}

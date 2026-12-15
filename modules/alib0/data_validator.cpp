#include <alib0/data/validator.h>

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

        /// 惰性路径节点链表（栈帧内零堆分配，仅在真正报错时按需拼接 JSON Pointer 路径）
        struct PathSegment {
            const PathSegment* parent = nullptr;
            std::string_view key {};
            std::size_t index = 0;
            bool is_index = false;
        };

        std::string format_lazy_path(const PathSegment* seg) {
            if (seg == nullptr || seg->parent == nullptr) {
                return "/";
            }
            std::vector<const PathSegment*> chain;
            for (const PathSegment* p = seg; p != nullptr && p->parent != nullptr; p = p->parent) {
                chain.push_back(p);
            }
            std::string out;
            out.reserve(chain.size() * 12);
            for (std::size_t i = chain.size(); i-- > 0;) {
                out.push_back('/');
                if (chain[i]->is_index) {
                    out.append(std::to_string(chain[i]->index));
                } else {
                    out.append(chain[i]->key);
                }
            }
            return out;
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

    bool Validator::compile(const Data& schema_doc, Reporter rep) {
        m_root.reset();

        struct CompileJob {
            const Data* src;
            SchemaNode* out;
            std::string path;
        };

        std::vector<CompileJob> stack;
        stack.reserve(32);
        stack.push_back(CompileJob{&schema_doc, &m_root, "/"});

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
                    out.array_subs.emplace_back();
                    stack.push_back(CompileJob{&arr.values.back(), &out.array_subs.back(), path + "/*"});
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
                        out.array_subs.emplace_back();
                    }
                    for (std::size_t i = arr.size(); i-- > 1;) {
                        stack.push_back(CompileJob{
                            &arr.values[i],
                            &out.array_subs[i - 1],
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

                for (auto [k, child_doc] : obj) {
                    if (std::string_view(k) == data_schema_self_key) {
                        continue;
                    }
                    auto [it, _] = out.children.emplace(std::pmr::string(k, m_mr), SchemaNode(m_mr));
                    const std::string child_path = (path == "/") ? ("/" + std::string(k)) : (path + "/" + std::string(k));
                    stack.push_back(CompileJob{&child_doc, &it->second, child_path});
                }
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

        std::vector<ValidateFrame> stack;
        stack.reserve(32);
        std::vector<PathSegment> path_trail;
        path_trail.reserve(32);
        path_trail.push_back(PathSegment{nullptr, {}, 0, false});

        auto build_path = [&](const ValidateFrame& f) -> std::string {
            PathSegment leaf{
                f.path_depth > 0 ? &path_trail[f.path_depth - 1] : nullptr,
                f.seg_key,
                f.seg_index,
                f.seg_is_index
            };
            return format_lazy_path(&leaf);
        };

        stack.push_back(ValidateFrame{&m_root, &doc, 0, {}, 0, false});
        bool all_ok = true;

        while (!stack.empty()) {
            const ValidateFrame frame = stack.back();
            stack.pop_back();

            // 维护当前有效路径栈（零堆分配）
            if (frame.path_depth > 0) {
                path_trail.resize(frame.path_depth);
                path_trail.push_back(PathSegment{
                    &path_trail[frame.path_depth - 1],
                    frame.seg_key,
                    frame.seg_index,
                    frame.seg_is_index
                });
            } else {
                path_trail.resize(1);
            }

            const SchemaNode& rule = *frame.rule;
            Data& target = *frame.target;

            auto check_self = [&](Reporter& local_rep) -> bool {
                if (!check_type_matches(rule.type, target)) {
                    local_rep.report(
                        ErrorValidator::TypeMismatch,
                        "Path '{}': expected type {}, got {}",
                        build_path(frame),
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
                                build_path(frame),
                                *metric,
                                *rule.min_bound
                            );
                            return false;
                        }
                        if (rule.max_bound.has_value() && *metric > *rule.max_bound) {
                            local_rep.report(
                                ErrorValidator::RangeViolation,
                                "Path '{}': value/length {} > max({})",
                                build_path(frame),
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
                            build_path(frame),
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
                            build_path(frame),
                            std::string_view(call.method)
                        );
                        return false;
                    }
                    std::vector<std::string_view> arg_views;
                    arg_views.reserve(call.args.size());
                    for (const auto& a : call.args) {
                        arg_views.emplace_back(a);
                    }
                    if (!it->second(target, arg_views, local_rep)) {
                        local_rep.report(
                            ErrorValidator::CustomCheckFailed,
                            "Path '{}': check '{}' failed",
                            build_path(frame),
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
                for (const auto& [k, child_rule] : rule.children) {
                    if (Data* child = obj.at_ptr(k)) {
                        stack.push_back(ValidateFrame{&child_rule, child, child_depth, std::string_view(k), 0, false});
                    } else if (!opts.ignore_missing && child_rule.required) {
                        if (child_rule.default_value.has_value()) {
                            obj[k] = Data(*child_rule.default_value, target.get_allocator());
                        } else {
                            ValidateFrame missing_frame{&child_rule, nullptr, child_depth, std::string_view(k), 0, false};
                            rep.report(
                                ErrorValidator::MissingRequired,
                                "Path '{}': missing required key '{}'",
                                build_path(missing_frame),
                                std::string_view(k)
                            );
                            all_ok = false;
                            if (opts.stop_on_first) return false;
                        }
                    }
                }

                if (rule.strict_object) {
                    for (auto [k, _] : obj) {
                        if (!rule.children.contains(k)) {
                            ValidateFrame extra_frame{nullptr, nullptr, child_depth, std::string_view(k), 0, false};
                            rep.report(
                                ErrorValidator::UnknownKey,
                                "Path '{}': unknown key '{}' not permitted by strict schema",
                                build_path(extra_frame),
                                std::string_view(k)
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
                            build_path(frame),
                            rule.array_subs.size(),
                            arr.size()
                        );
                        all_ok = false;
                        if (opts.stop_on_first) return false;
                        continue;
                    }
                    for (std::size_t i = arr.size(); i-- > 0;) {
                        stack.push_back(ValidateFrame{&rule.array_subs[i], &arr.values[i], child_depth, {}, i, true});
                    }
                } else {
                    const auto& elem_rule = rule.array_subs[0];
                    for (std::size_t i = arr.size(); i-- > 0;) {
                        stack.push_back(ValidateFrame{&elem_rule, &arr.values[i], child_depth, {}, i, true});
                    }
                }
            }
        }

        return all_ok;
    }

}

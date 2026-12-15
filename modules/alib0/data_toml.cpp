#include <alib0/data/toml.h>
#include <alib0/internal/data_stream.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace alib0::data {

    namespace {

        using internal::BufferedDumpSink;
        using internal::ByteStreamReader;

        inline bool is_toml_hspace(char c) noexcept {
            return c == ' ' || c == '\t';
        }

        inline bool is_toml_bare_key_char(char c) noexcept {
            return (c >= 'A' && c <= 'Z') ||
                   (c >= 'a' && c <= 'z') ||
                   (c >= '0' && c <= '9') ||
                   c == '_' || c == '-';
        }

        inline void skip_hspace(ByteStreamReader& r) {
            while (!r.eof() && is_toml_hspace(r.peek())) {
                (void)r.get();
            }
        }

        inline void skip_comment_to_eol(ByteStreamReader& r) {
            if (!r.eof() && r.peek() == '#') {
                while (!r.eof() && r.peek() != '\n') {
                    (void)r.get();
                }
            }
        }

        inline void skip_ws_and_comments(ByteStreamReader& r) {
            while (!r.eof()) {
                const char c = r.peek();
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                    (void)r.get();
                } else if (c == '#') {
                    skip_comment_to_eol(r);
                } else {
                    break;
                }
            }
        }

        bool parse_basic_string(ByteStreamReader& r, std::string& out, Reporter& rep) {
            out.clear();
            (void)r.get(); // consume first '"'
            bool multiline = false;
            if (!r.eof() && r.peek() == '"') {
                (void)r.get();
                if (!r.eof() && r.peek() == '"') {
                    (void)r.get();
                    multiline = true;
                    // 多行字符串首行紧跟的换行符忽略
                    if (!r.eof() && r.peek() == '\r') (void)r.get();
                    if (!r.eof() && r.peek() == '\n') (void)r.get();
                } else {
                    return true; // 空字符串 ""
                }
            }

            while (!r.eof()) {
                const char c = r.get();
                if (c == '"') {
                    if (!multiline) {
                        return true;
                    }
                    if (!r.eof() && r.peek() == '"') {
                        (void)r.get();
                        if (!r.eof() && r.peek() == '"') {
                            (void)r.get();
                            return true;
                        }
                        out.append("\"\"");
                        continue;
                    }
                    out.push_back('"');
                    continue;
                }
                if (!multiline && (c == '\n' || c == '\r')) {
                    rep.report(ErrorData::ParseError, "Unescaped newline in TOML basic string at {}:{}", r.line(), r.col());
                    return false;
                }
                if (c == '\\') {
                    if (r.eof()) {
                        rep.report(ErrorData::ParseError, "Unterminated escape in TOML string");
                        return false;
                    }
                    const char esc = r.get();
                    switch (esc) {
                    case '"':  out.push_back('"');  break;
                    case '\\': out.push_back('\\'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    default:
                        rep.report(ErrorData::ParseError, "Unknown TOML escape '\\{}' at {}:{}", esc, r.line(), r.col());
                        return false;
                    }
                } else {
                    out.push_back(c);
                }
            }
            rep.report(ErrorData::ParseError, "Unterminated TOML basic string");
            return false;
        }

        bool parse_literal_string(ByteStreamReader& r, std::string& out, Reporter& rep) {
            out.clear();
            (void)r.get(); // consume first '\''
            bool multiline = false;
            if (!r.eof() && r.peek() == '\'') {
                (void)r.get();
                if (!r.eof() && r.peek() == '\'') {
                    (void)r.get();
                    multiline = true;
                    if (!r.eof() && r.peek() == '\r') (void)r.get();
                    if (!r.eof() && r.peek() == '\n') (void)r.get();
                } else {
                    return true; // ''
                }
            }
            while (!r.eof()) {
                const char c = r.get();
                if (c == '\'') {
                    if (!multiline) {
                        return true;
                    }
                    if (!r.eof() && r.peek() == '\'') {
                        (void)r.get();
                        if (!r.eof() && r.peek() == '\'') {
                            (void)r.get();
                            return true;
                        }
                        out.append("''");
                        continue;
                    }
                    out.push_back('\'');
                    continue;
                }
                if (!multiline && (c == '\n' || c == '\r')) {
                    rep.report(ErrorData::ParseError, "Newline in TOML literal string at {}:{}", r.line(), r.col());
                    return false;
                }
                out.push_back(c);
            }
            rep.report(ErrorData::ParseError, "Unterminated TOML literal string");
            return false;
        }

        bool parse_key_segment(ByteStreamReader& r, std::string& seg, Reporter& rep) {
            skip_hspace(r);
            if (r.eof()) {
                rep.report(ErrorData::ParseError, "Expected TOML key at {}:{}", r.line(), r.col());
                return false;
            }
            const char c = r.peek();
            if (c == '"') {
                return parse_basic_string(r, seg, rep);
            }
            if (c == '\'') {
                return parse_literal_string(r, seg, rep);
            }
            seg.clear();
            while (!r.eof() && is_toml_bare_key_char(r.peek())) {
                seg.push_back(r.get());
            }
            if (seg.empty()) {
                rep.report(ErrorData::ParseError, "Invalid TOML bare key char '{}' at {}:{}", c, r.line(), r.col());
                return false;
            }
            return true;
        }

        bool parse_dotted_key(ByteStreamReader& r, std::vector<std::string>& parts, Reporter& rep) {
            parts.clear();
            for (;;) {
                std::string seg;
                if (!parse_key_segment(r, seg, rep)) {
                    return false;
                }
                parts.push_back(std::move(seg));
                skip_hspace(r);
                if (!r.eof() && r.peek() == '.') {
                    (void)r.get();
                    continue;
                }
                break;
            }
            return true;
        }

        Data* navigate_table_path(Data& base, const std::vector<std::string>& parts, bool create_array_elem, Reporter& rep) {
            Data* cur = &base;
            for (std::size_t i = 0; i < parts.size(); ++i) {
                const bool is_last = (i + 1 == parts.size());
                if (cur->is_null()) {
                    cur->set_object();
                } else if (cur->is_array()) {
                    auto& arr = *cur->try_array();
                    if (arr.empty()) {
                        rep.report(ErrorData::ParseError, "Empty array table while navigating '{}'", parts[i]);
                        return nullptr;
                    }
                    cur = &arr.back();
                }
                if (!cur->is_object()) {
                    rep.report(ErrorData::ParseError, "TOML key '{}' conflicts with non-table node", parts[i]);
                    return nullptr;
                }
                Data* next = cur->try_object()->ensure_node(parts[i]);
                if (is_last && create_array_elem) {
                    if (next->is_null()) {
                        next->set_array();
                    }
                    if (!next->is_array()) {
                        rep.report(ErrorData::ParseError, "TOML array-of-tables '{}' conflicts with non-array", parts[i]);
                        return nullptr;
                    }
                    Data& elem = next->try_array()->emplace_back();
                    elem.set_object();
                    return &elem;
                }
                cur = next;
            }
            if (cur->is_null()) {
                cur->set_object();
            }
            return cur;
        }

        bool parse_toml_value(ByteStreamReader& r, Data& target, Reporter& rep);

        bool parse_toml_scalar_token(ByteStreamReader& r, Data& target, Reporter& rep) {
            std::string raw;
            while (!r.eof()) {
                const char c = r.peek();
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
                    c == '#' || c == ',' || c == ']' || c == '}') {
                    break;
                }
                raw.push_back(r.get());
            }
            if (raw.empty()) {
                rep.report(ErrorData::ParseError, "Expected TOML value at {}:{}", r.line(), r.col());
                return false;
            }
            if (raw == "true") { target = true; return true; }
            if (raw == "false") { target = false; return true; }
            if (raw == "inf" || raw == "+inf") { target = std::numeric_limits<double>::infinity(); return true; }
            if (raw == "-inf") { target = -std::numeric_limits<double>::infinity(); return true; }
            if (raw == "nan" || raw == "+nan" || raw == "-nan") { target = std::numeric_limits<double>::quiet_NaN(); return true; }

            // 去除数字中的 '_' 分隔符
            std::string clean;
            clean.reserve(raw.size());
            for (char c : raw) {
                if (c != '_') clean.push_back(c);
            }

            // 支持 0x / 0o / 0b 进制整数
            int base = 10;
            std::string_view sv(clean);
            if (sv.size() > 2 && sv[0] == '0') {
                if (sv[1] == 'x' || sv[1] == 'X') { base = 16; sv.remove_prefix(2); }
                else if (sv[1] == 'o' || sv[1] == 'O') { base = 8; sv.remove_prefix(2); }
                else if (sv[1] == 'b' || sv[1] == 'B') { base = 2; sv.remove_prefix(2); }
            }
            if (base != 10) {
                std::int64_t val = 0;
                const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), val, base);
                if (res.ec == std::errc{} && res.ptr == sv.data() + sv.size()) {
                    target = val;
                    return true;
                }
                rep.report(ErrorData::ParseError, "Invalid base-{} TOML integer '{}'", base, raw);
                return false;
            }

            // 跳过开头的 '+'（std::from_chars 不接受前导 '+'）
            if (!sv.empty() && sv.front() == '+') {
                sv.remove_prefix(1);
            }
            const bool looks_float = (sv.find('.') != std::string_view::npos) ||
                                     (sv.find('e') != std::string_view::npos) ||
                                     (sv.find('E') != std::string_view::npos);
            if (!looks_float) {
                if (auto i64 = internal::parse_i64_exact(sv)) {
                    target = *i64;
                    return true;
                }
            }
            if (auto f64 = internal::parse_f64_exact(sv)) {
                target = *f64;
                return true;
            }
            // 日期/时间等 TOML 扩展字面量作为字符串保留，避免丢失
            target = std::string_view(raw);
            return true;
        }

        bool parse_toml_value(ByteStreamReader& r, Data& target, Reporter& rep) {
            skip_hspace(r);
            if (r.eof()) {
                rep.report(ErrorData::ParseError, "Unexpected EOF expecting TOML value");
                return false;
            }
            const char c = r.peek();
            if (c == '"') {
                std::string s;
                if (!parse_basic_string(r, s, rep)) return false;
                target = std::string_view(s);
                return true;
            }
            if (c == '\'') {
                std::string s;
                if (!parse_literal_string(r, s, rep)) return false;
                target = std::string_view(s);
                return true;
            }
            if (c == '[') {
                (void)r.get();
                auto& arr = target.set_array();
                for (;;) {
                    skip_ws_and_comments(r);
                    if (r.eof()) {
                        rep.report(ErrorData::ParseError, "Unterminated TOML array");
                        return false;
                    }
                    if (r.peek() == ']') {
                        (void)r.get();
                        return true;
                    }
                    Data& elem = arr.emplace_back();
                    if (!parse_toml_value(r, elem, rep)) {
                        return false;
                    }
                    skip_ws_and_comments(r);
                    if (!r.eof() && r.peek() == ',') {
                        (void)r.get();
                        continue;
                    }
                    if (!r.eof() && r.peek() == ']') {
                        (void)r.get();
                        return true;
                    }
                    rep.report(ErrorData::ParseError, "Expected ',' or ']' in TOML array at {}:{}", r.line(), r.col());
                    return false;
                }
            }
            if (c == '{') {
                (void)r.get();
                target.set_object();
                for (;;) {
                    skip_hspace(r);
                    if (r.eof()) {
                        rep.report(ErrorData::ParseError, "Unterminated TOML inline table");
                        return false;
                    }
                    if (r.peek() == '}') {
                        (void)r.get();
                        return true;
                    }
                    std::vector<std::string> key_parts;
                    if (!parse_dotted_key(r, key_parts, rep)) {
                        return false;
                    }
                    skip_hspace(r);
                    if (r.eof() || r.get() != '=') {
                        rep.report(ErrorData::ParseError, "Expected '=' in TOML inline table at {}:{}", r.line(), r.col());
                        return false;
                    }
                    Data* leaf = &target;
                    for (std::size_t i = 0; i + 1 < key_parts.size(); ++i) {
                        if (leaf->is_null()) leaf->set_object();
                        leaf = leaf->try_object()->ensure_node(key_parts[i]);
                    }
                    if (leaf->is_null()) leaf->set_object();
                    Data* val_node = leaf->try_object()->ensure_node(key_parts.back());
                    if (!parse_toml_value(r, *val_node, rep)) {
                        return false;
                    }
                    skip_hspace(r);
                    if (!r.eof() && r.peek() == ',') {
                        (void)r.get();
                        continue;
                    }
                    if (!r.eof() && r.peek() == '}') {
                        (void)r.get();
                        return true;
                    }
                    rep.report(ErrorData::ParseError, "Expected ',' or '}}' in TOML inline table at {}:{}", r.line(), r.col());
                    return false;
                }
            }
            return parse_toml_scalar_token(r, target, rep);
        }

        bool parse_toml_stream(ByteStreamReader& r, Data& root, Reporter& rep) {
            root.set_object();
            Data* cur_table = &root;
            std::vector<std::string> key_parts;

            while (!r.eof()) {
                skip_ws_and_comments(r);
                if (r.eof()) {
                    break;
                }

                if (r.peek() == '[') {
                    (void)r.get();
                    bool is_array_table = false;
                    if (!r.eof() && r.peek() == '[') {
                        (void)r.get();
                        is_array_table = true;
                    }
                    if (!parse_dotted_key(r, key_parts, rep)) {
                        return false;
                    }
                    skip_hspace(r);
                    if (r.eof() || r.get() != ']') {
                        rep.report(ErrorData::ParseError, "Expected ']' closing TOML header at {}:{}", r.line(), r.col());
                        return false;
                    }
                    if (is_array_table && (r.eof() || r.get() != ']')) {
                        rep.report(ErrorData::ParseError, "Expected ']]' closing TOML array-of-tables header at {}:{}", r.line(), r.col());
                        return false;
                    }
                    cur_table = navigate_table_path(root, key_parts, is_array_table, rep);
                    if (cur_table == nullptr) {
                        return false;
                    }
                } else {
                    if (!parse_dotted_key(r, key_parts, rep)) {
                        return false;
                    }
                    skip_hspace(r);
                    if (r.eof() || r.get() != '=') {
                        rep.report(ErrorData::ParseError, "Expected '=' after TOML key at {}:{}", r.line(), r.col());
                        return false;
                    }
                    Data* target_table = cur_table;
                    for (std::size_t i = 0; i + 1 < key_parts.size(); ++i) {
                        if (target_table->is_null()) target_table->set_object();
                        if (!target_table->is_object()) {
                            rep.report(ErrorData::ParseError, "Dotted key '{}' conflicts with non-table", key_parts[i]);
                            return false;
                        }
                        target_table = target_table->try_object()->ensure_node(key_parts[i]);
                    }
                    if (target_table->is_null()) target_table->set_object();
                    Data* val_node = target_table->try_object()->ensure_node(key_parts.back());
                    if (!parse_toml_value(r, *val_node, rep)) {
                        return false;
                    }
                }

                skip_hspace(r);
                skip_comment_to_eol(r);
                if (!r.eof()) {
                    const char c = r.peek();
                    if (c == '\r') (void)r.get();
                    if (!r.eof() && r.peek() == '\n') {
                        (void)r.get();
                    } else if (!r.eof()) {
                        rep.report(ErrorData::ParseError, "Expected newline after TOML statement at {}:{}", r.line(), r.col());
                        return false;
                    }
                }
            }
            return true;
        }

        // ==================== TOML Dump ====================

        inline void write_toml_key(BufferedDumpSink& sink, std::string_view key) {
            bool bare = !key.empty();
            for (char c : key) {
                if (!is_toml_bare_key_char(c)) {
                    bare = false;
                    break;
                }
            }
            if (bare) {
                sink.append(key);
                return;
            }
            sink.push('"');
            for (char c : key) {
                switch (c) {
                case '"':  sink.append("\\\""); break;
                case '\\': sink.append("\\\\"); break;
                case '\n': sink.append("\\n");  break;
                case '\r': sink.append("\\r");  break;
                case '\t': sink.append("\\t");  break;
                default:   sink.push(c);        break;
                }
            }
            sink.push('"');
        }

        void write_toml_inline_value(BufferedDumpSink& sink, const Data& node);

        void write_toml_inline_table(BufferedDumpSink& sink, const Data::Object& obj) {
            sink.append("{ ");
            bool first = true;
            for (auto [k, v] : obj) {
                if (v.is_null()) continue;
                if (!first) sink.append(", ");
                first = false;
                write_toml_key(sink, k);
                sink.append(" = ");
                write_toml_inline_value(sink, v);
            }
            sink.append(" }");
        }

        void write_toml_inline_value(BufferedDumpSink& sink, const Data& node) {
            switch (node.kind()) {
            case DataKind::Null:
                break;
            case DataKind::Value: {
                const auto& v = *node.try_value();
                if (v.is_string()) {
                    sink.push('"');
                    for (char c : v.as_string_view()) {
                        switch (c) {
                        case '"':  sink.append("\\\""); break;
                        case '\\': sink.append("\\\\"); break;
                        case '\n': sink.append("\\n");  break;
                        case '\r': sink.append("\\r");  break;
                        case '\t': sink.append("\\t");  break;
                        default:   sink.push(c);        break;
                        }
                    }
                    sink.push('"');
                } else {
                    sink.append(v.as_string_view());
                }
                break;
            }
            case DataKind::Array: {
                sink.push('[');
                bool first = true;
                for (const auto& elem : *node.try_array()) {
                    if (elem.is_null()) continue;
                    if (!first) sink.append(", ");
                    first = false;
                    write_toml_inline_value(sink, elem);
                }
                sink.push(']');
                break;
            }
            case DataKind::Object:
                write_toml_inline_table(sink, *node.try_object());
                break;
            }
        }

        inline bool is_array_of_tables(const Data& node) noexcept {
            if (!node.is_array()) return false;
            const auto& arr = *node.try_array();
            if (arr.empty()) return false;
            for (const auto& e : arr) {
                if (!e.is_object()) return false;
            }
            return true;
        }

        void dump_toml_table(
            BufferedDumpSink& sink,
            const Data::Object& obj,
            const std::vector<std::string_view>& path,
            const TOMLConfig& cfg,
            bool& emitted_any
        ) {
            std::vector<std::pair<std::string_view, const Data*>> entries;
            entries.reserve(obj.size());
            for (auto [k, v] : obj) {
                if (!v.is_null()) {
                    entries.emplace_back(std::string_view(k), &v);
                }
            }
            if (cfg.sort_keys) {
                std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
                    return a.first < b.first;
                });
            }

            // 第一遍：输出直接键值对（标量 + 普通数组）
            for (const auto& [k, v] : entries) {
                if (v->is_object() || is_array_of_tables(*v)) {
                    continue;
                }
                write_toml_key(sink, k);
                sink.append(" = ");
                write_toml_inline_value(sink, *v);
                sink.push('\n');
                emitted_any = true;
            }

            // 第二遍：输出子表 [a.b] 与表数组 [[a.b]]
            for (const auto& [k, v] : entries) {
                if (v->is_object()) {
                    std::vector<std::string_view> sub_path = path;
                    sub_path.push_back(k);
                    if (emitted_any) sink.push('\n');
                    sink.push('[');
                    for (std::size_t i = 0; i < sub_path.size(); ++i) {
                        if (i > 0) sink.push('.');
                        write_toml_key(sink, sub_path[i]);
                    }
                    sink.append("]\n");
                    emitted_any = true;
                    dump_toml_table(sink, *v->try_object(), sub_path, cfg, emitted_any);
                } else if (is_array_of_tables(*v)) {
                    std::vector<std::string_view> sub_path = path;
                    sub_path.push_back(k);
                    for (const auto& elem : *v->try_array()) {
                        if (emitted_any) sink.push('\n');
                        sink.append("[[");
                        for (std::size_t i = 0; i < sub_path.size(); ++i) {
                            if (i > 0) sink.push('.');
                            write_toml_key(sink, sub_path[i]);
                        }
                        sink.append("]]\n");
                        emitted_any = true;
                        dump_toml_table(sink, *elem.try_object(), sub_path, cfg, emitted_any);
                    }
                }
            }
        }

    } // namespace

    bool TOML::parse(std::string_view text, Data& root, Reporter rep) const {
        ByteStreamReader reader(text);
        return parse_toml_stream(reader, root, rep);
    }

    bool TOML::parse(IOContext& ctx, Data& root, Reporter rep) const {
        if (!ctx.is_open()) {
            rep.report(ErrorIO::NotOpen, "TOML::parse called with closed IOContext");
            return false;
        }
        ByteStreamReader reader(ctx, cfg.page_size, root.get_allocator(), rep);
        return parse_toml_stream(reader, root, rep);
    }

    bool TOML::dump(std::pmr::string& out, const Data& root, Reporter rep) const {
        if (!root.is_object()) {
            rep.report(ErrorData::DumpError, "TOML::dump requires root node to be DataKind::Object");
            return false;
        }
        BufferedDumpSink sink(out);
        bool emitted = false;
        dump_toml_table(sink, *root.try_object(), {}, cfg, emitted);
        return sink.flush();
    }

    bool TOML::dump(IOContext& ctx, const Data& root, Reporter rep) const {
        if (!ctx.is_open()) {
            rep.report(ErrorIO::NotOpen, "TOML::dump called with closed IOContext");
            return false;
        }
        if (!root.is_object()) {
            rep.report(ErrorData::DumpError, "TOML::dump requires root node to be DataKind::Object");
            return false;
        }
        BufferedDumpSink sink(ctx, rep);
        bool emitted = false;
        dump_toml_table(sink, *root.try_object(), {}, cfg, emitted);
        return sink.flush();
    }

}

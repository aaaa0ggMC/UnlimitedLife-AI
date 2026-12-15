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

        inline bool append_utf8_codepoint(std::string& out, std::uint32_t cp) noexcept {
            if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
                return false;
            }
            if (cp <= 0x7Fu) {
                out.push_back(static_cast<char>(cp));
            } else if (cp <= 0x7FFu) {
                out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            } else if (cp <= 0xFFFFu) {
                out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            } else {
                out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            }
            return true;
        }

        inline bool parse_hex_codepoint(ByteStreamReader& r, std::size_t digits, std::uint32_t& cp) {
            cp = 0;
            for (std::size_t i = 0; i < digits; ++i) {
                if (r.eof()) return false;
                const char c = r.get();
                std::uint32_t d = 0;
                if (c >= '0' && c <= '9') d = static_cast<std::uint32_t>(c - '0');
                else if (c >= 'a' && c <= 'f') d = static_cast<std::uint32_t>(10 + c - 'a');
                else if (c >= 'A' && c <= 'F') d = static_cast<std::uint32_t>(10 + c - 'A');
                else return false;
                cp = (cp << 4) | d;
            }
            return true;
        }

        inline bool looks_like_toml_datetime(std::string_view sv) noexcept {
            // 合法 TOML 日期/时间形如 YYYY-MM-DD[...] 或 HH:MM:SS[...]
            auto is_digit = [](char c) noexcept { return c >= '0' && c <= '9'; };
            if (sv.size() >= 10 &&
                is_digit(sv[0]) && is_digit(sv[1]) && is_digit(sv[2]) && is_digit(sv[3]) &&
                sv[4] == '-' && is_digit(sv[5]) && is_digit(sv[6]) &&
                sv[7] == '-' && is_digit(sv[8]) && is_digit(sv[9])) {
                return true;
            }
            if (sv.size() >= 8 &&
                is_digit(sv[0]) && is_digit(sv[1]) && sv[2] == ':' &&
                is_digit(sv[3]) && is_digit(sv[4]) && sv[5] == ':' &&
                is_digit(sv[6]) && is_digit(sv[7])) {
                return true;
            }
            return false;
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
                    case 'u':
                    case 'U': {
                        const std::size_t digits = (esc == 'u') ? 4 : 8;
                        std::uint32_t cp = 0;
                        if (!parse_hex_codepoint(r, digits, cp) || !append_utf8_codepoint(out, cp)) {
                            rep.report(ErrorData::ParseError, "Invalid TOML Unicode escape '\\{}' at {}:{}", esc, r.line(), r.col());
                            return false;
                        }
                        break;
                    }
                    case ' ':
                    case '\t':
                    case '\r':
                    case '\n': {
                        if (!multiline) {
                            rep.report(ErrorData::ParseError, "Line-ending backslash only allowed in multiline TOML string at {}:{}", r.line(), r.col());
                            return false;
                        }
                        bool saw_newline = (esc == '\n');
                        if (esc == '\r') {
                            if (!r.eof() && r.peek() == '\n') { (void)r.get(); saw_newline = true; }
                        }
                        while (!r.eof()) {
                            const char nc = r.peek();
                            if (nc == ' ' || nc == '\t') {
                                (void)r.get();
                            } else if (nc == '\r') {
                                (void)r.get();
                                if (!r.eof() && r.peek() == '\n') (void)r.get();
                                saw_newline = true;
                            } else if (nc == '\n') {
                                (void)r.get();
                                saw_newline = true;
                            } else {
                                break;
                            }
                        }
                        if (!saw_newline) {
                            rep.report(ErrorData::ParseError, "Expected newline after line-ending backslash in TOML string at {}:{}", r.line(), r.col());
                            return false;
                        }
                        break;
                    }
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
            if (looks_like_toml_datetime(raw)) {
                // 日期/时间等 TOML 扩展字面量作为字符串保留，避免丢失
                target = std::string_view(raw);
                return true;
            }
            rep.report(ErrorData::ParseError, "Invalid TOML bare value '{}' at {}:{}", raw, r.line(), r.col());
            return false;
        }

        bool parse_toml_value(ByteStreamReader& r, Data& root_target, Reporter& rep) {
            enum class ValState : std::uint8_t {
                ExpectValue,
                ArrayNext,
                InlineTableNext
            };
            struct Frame {
                Data* target;
                ValState state;
                bool expect_comma = false;
            };

            std::vector<Frame> stack;
            stack.reserve(32);
            stack.push_back(Frame{&root_target, ValState::ExpectValue, false});

            while (!stack.empty()) {
                Frame& top = stack.back();

                if (top.state == ValState::ExpectValue) {
                    skip_hspace(r);
                    if (r.eof()) {
                        rep.report(ErrorData::ParseError, "Unexpected EOF expecting TOML value");
                        return false;
                    }
                    Data* target = top.target;
                    const char c = r.peek();
                    if (c == '"') {
                        std::string s;
                        if (!parse_basic_string(r, s, rep)) return false;
                        *target = std::string_view(s);
                        stack.pop_back();
                    } else if (c == '\'') {
                        std::string s;
                        if (!parse_literal_string(r, s, rep)) return false;
                        *target = std::string_view(s);
                        stack.pop_back();
                    } else if (c == '[') {
                        (void)r.get();
                        target->set_array();
                        top.state = ValState::ArrayNext;
                        top.expect_comma = false;
                    } else if (c == '{') {
                        (void)r.get();
                        target->set_object();
                        top.state = ValState::InlineTableNext;
                        top.expect_comma = false;
                    } else {
                        if (!parse_toml_scalar_token(r, *target, rep)) return false;
                        stack.pop_back();
                    }
                    continue;
                }

                if (top.state == ValState::ArrayNext) {
                    skip_ws_and_comments(r);
                    if (r.eof()) {
                        rep.report(ErrorData::ParseError, "Unterminated TOML array");
                        return false;
                    }
                    if (r.peek() == ']') {
                        (void)r.get();
                        stack.pop_back();
                        continue;
                    }
                    if (top.expect_comma) {
                        if (r.peek() != ',') {
                            rep.report(ErrorData::ParseError, "Expected ',' or ']' in TOML array at {}:{}", r.line(), r.col());
                            return false;
                        }
                        (void)r.get();
                        skip_ws_and_comments(r);
                        if (!r.eof() && r.peek() == ']') {
                            (void)r.get();
                            stack.pop_back();
                            continue;
                        }
                    } else if (r.peek() == ',') {
                        rep.report(ErrorData::ParseError, "Unexpected leading ',' in TOML array at {}:{}", r.line(), r.col());
                        return false;
                    }
                    top.expect_comma = true;
                    Data& elem = top.target->try_array()->emplace_back();
                    stack.push_back(Frame{&elem, ValState::ExpectValue, false});
                    continue;
                }

                skip_hspace(r);
                if (r.eof()) {
                    rep.report(ErrorData::ParseError, "Unterminated TOML inline table");
                    return false;
                }
                if (r.peek() == '}') {
                    (void)r.get();
                    stack.pop_back();
                    continue;
                }
                if (top.expect_comma) {
                    if (r.peek() != ',') {
                        rep.report(ErrorData::ParseError, "Expected ',' or '}}' in TOML inline table at {}:{}", r.line(), r.col());
                        return false;
                    }
                    (void)r.get();
                    skip_hspace(r);
                    if (!r.eof() && r.peek() == '}') {
                        (void)r.get();
                        stack.pop_back();
                        continue;
                    }
                } else if (r.peek() == ',') {
                    rep.report(ErrorData::ParseError, "Unexpected leading ',' in TOML inline table at {}:{}", r.line(), r.col());
                    return false;
                }
                top.expect_comma = true;
                std::vector<std::string> key_parts;
                if (!parse_dotted_key(r, key_parts, rep)) {
                    return false;
                }
                skip_hspace(r);
                if (r.eof() || r.get() != '=') {
                    rep.report(ErrorData::ParseError, "Expected '=' in TOML inline table at {}:{}", r.line(), r.col());
                    return false;
                }
                Data* leaf = top.target;
                for (std::size_t i = 0; i + 1 < key_parts.size(); ++i) {
                    if (leaf->is_null()) leaf->set_object();
                    if (!leaf->is_object()) {
                        rep.report(ErrorData::ParseError, "TOML inline table key '{}' conflicts with non-table", key_parts[i]);
                        return false;
                    }
                    leaf = leaf->try_object()->ensure_node(key_parts[i]);
                }
                if (leaf->is_null()) leaf->set_object();
                if (leaf->try_object()->at_ptr(key_parts.back()) != nullptr) {
                    rep.report(ErrorData::ParseError, "Duplicate TOML key '{}' in inline table at {}:{}", key_parts.back(), r.line(), r.col());
                    return false;
                }
                Data* val_node = leaf->try_object()->ensure_node(key_parts.back());
                stack.push_back(Frame{val_node, ValState::ExpectValue, false});
            }
            return true;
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
                    if (target_table->try_object()->at_ptr(key_parts.back()) != nullptr) {
                        rep.report(ErrorData::ParseError, "Duplicate TOML key '{}' at {}:{}", key_parts.back(), r.line(), r.col());
                        return false;
                    }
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

        void write_toml_inline_value(BufferedDumpSink& sink, const Data& root_node) {
            enum class Action : std::uint8_t {
                VisitNode,
                Literal,
                KeyEq
            };
            struct Frame {
                Action action;
                const Data* node = nullptr;
                std::string_view text {};
            };

            std::vector<Frame> stack;
            stack.reserve(32);
            stack.push_back(Frame{Action::VisitNode, &root_node, {}});

            while (!stack.empty()) {
                const Frame f = stack.back();
                stack.pop_back();

                if (f.action == Action::Literal) {
                    sink.append(f.text);
                    continue;
                }
                if (f.action == Action::KeyEq) {
                    write_toml_key(sink, f.text);
                    sink.append(" = ");
                    continue;
                }

                const Data& node = *f.node;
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
                    stack.push_back(Frame{Action::Literal, nullptr, "]"});
                    std::vector<const Data*> elems;
                    for (const auto& elem : *node.try_array()) {
                        if (!elem.is_null()) elems.push_back(&elem);
                    }
                    for (std::size_t i = elems.size(); i-- > 0;) {
                        stack.push_back(Frame{Action::VisitNode, elems[i], {}});
                        if (i > 0) stack.push_back(Frame{Action::Literal, nullptr, ", "});
                    }
                    break;
                }
                case DataKind::Object: {
                    sink.append("{ ");
                    stack.push_back(Frame{Action::Literal, nullptr, " }"});
                    std::vector<std::pair<std::string_view, const Data*>> kvs;
                    for (auto [k, v] : *node.try_object()) {
                        if (!v.is_null()) kvs.emplace_back(std::string_view(k), &v);
                    }
                    for (std::size_t i = kvs.size(); i-- > 0;) {
                        stack.push_back(Frame{Action::VisitNode, kvs[i].second, {}});
                        stack.push_back(Frame{Action::KeyEq, nullptr, kvs[i].first});
                        if (i > 0) stack.push_back(Frame{Action::Literal, nullptr, ", "});
                    }
                    break;
                }
                }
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

        void dump_toml_table_iterative(
            BufferedDumpSink& sink,
            const Data::Object& root_obj,
            const TOMLConfig& cfg
        ) {
            struct TableJob {
                const Data::Object* obj;
                std::vector<std::string_view> path;
                bool emit_header;
                bool is_array_header;
            };

            std::vector<TableJob> stack;
            stack.reserve(16);
            stack.push_back(TableJob{&root_obj, {}, false, false});
            bool emitted_any = false;

            while (!stack.empty()) {
                TableJob job = std::move(stack.back());
                stack.pop_back();

                if (job.emit_header) {
                    if (emitted_any) sink.push('\n');
                    sink.append(job.is_array_header ? "[[" : "[");
                    for (std::size_t i = 0; i < job.path.size(); ++i) {
                        if (i > 0) sink.push('.');
                        write_toml_key(sink, job.path[i]);
                    }
                    sink.append(job.is_array_header ? "]]\n" : "]\n");
                    emitted_any = true;
                }

                std::vector<std::pair<std::string_view, const Data*>> entries;
                entries.reserve(job.obj->size());
                for (auto [k, v] : *job.obj) {
                    if (!v.is_null()) {
                        entries.emplace_back(std::string_view(k), &v);
                    }
                }
                if (cfg.sort_keys) {
                    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
                        return a.first < b.first;
                    });
                }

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

                for (std::size_t i = entries.size(); i-- > 0;) {
                    const auto& [k, v] = entries[i];
                    if (v->is_object()) {
                        auto sub_path = job.path;
                        sub_path.push_back(k);
                        stack.push_back(TableJob{v->try_object(), std::move(sub_path), true, false});
                    } else if (is_array_of_tables(*v)) {
                        const auto& arr = *v->try_array();
                        for (std::size_t j = arr.size(); j-- > 0;) {
                            auto sub_path = job.path;
                            sub_path.push_back(k);
                            stack.push_back(TableJob{arr.values[j].try_object(), std::move(sub_path), true, true});
                        }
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
        dump_toml_table_iterative(sink, *root.try_object(), cfg);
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
        dump_toml_table_iterative(sink, *root.try_object(), cfg);
        return sink.flush();
    }

}

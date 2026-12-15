#include <alib0/data/json.h>
#include <alib0/internal/data_stream.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace alib0::data {

    namespace {

        using internal::BufferedDumpSink;
        using internal::ByteStreamReader;

        inline bool is_json_ws(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n';
        }

        inline bool skip_ws_and_comments(ByteStreamReader& r, bool allow_comments, Reporter& rep) {
            while (!r.eof()) {
                const char c = r.peek();
                if (is_json_ws(c)) {
                    (void)r.get();
                    continue;
                }
                if (allow_comments && c == '/') {
                    (void)r.get();
                    if (r.eof()) {
                        rep.report(ErrorData::ParseError, "Unexpected '/' at EOF ({}:{})", r.line(), r.col());
                        return false;
                    }
                    const char next = r.get();
                    if (next == '/') {
                        while (!r.eof() && r.get() != '\n') {}
                        continue;
                    }
                    if (next == '*') {
                        bool closed = false;
                        while (!r.eof()) {
                            if (r.get() == '*' && !r.eof() && r.peek() == '/') {
                                (void)r.get();
                                closed = true;
                                break;
                            }
                        }
                        if (!closed) {
                            rep.report(ErrorData::ParseError, "Unterminated block comment ({}:{})", r.line(), r.col());
                            return false;
                        }
                        continue;
                    }
                    rep.report(ErrorData::ParseError, "Invalid comment syntax ({}:{})", r.line(), r.col());
                    return false;
                }
                break;
            }
            return true;
        }

        inline int hex_digit(char c) noexcept {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
            if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
            return -1;
        }

        inline bool read_hex4(ByteStreamReader& r, std::uint32_t& out) {
            out = 0;
            for (int i = 0; i < 4; ++i) {
                if (r.eof()) {
                    return false;
                }
                const int d = hex_digit(r.get());
                if (d < 0) {
                    return false;
                }
                out = (out << 4) | static_cast<std::uint32_t>(d);
            }
            return true;
        }

        inline void append_utf8(std::string& out, std::uint32_t cp) {
            if (cp <= 0x7Fu) {
                out.push_back(static_cast<char>(cp));
            } else if (cp <= 0x7FFu) {
                out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            } else if (cp <= 0xFFFFu) {
                out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            } else if (cp <= 0x10FFFFu) {
                out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            }
        }

        inline bool parse_json_string(ByteStreamReader& r, std::string& out, Reporter& rep) {
            out.clear();
            if (r.get() != '"') {
                rep.report(ErrorData::ParseError, "Expected '\"' at {}:{}", r.line(), r.col());
                return false;
            }
            while (!r.eof()) {
                const char c = r.get();
                if (c == '"') {
                    return true;
                }
                if (static_cast<unsigned char>(c) < 0x20u) {
                    rep.report(ErrorData::ParseError, "Unescaped control char in JSON string at {}:{}", r.line(), r.col());
                    return false;
                }
                if (c != '\\') {
                    out.push_back(c);
                    continue;
                }
                if (r.eof()) {
                    rep.report(ErrorData::ParseError, "Unterminated escape in JSON string at {}:{}", r.line(), r.col());
                    return false;
                }
                const char esc = r.get();
                switch (esc) {
                case '"':  out.push_back('"');  break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/');  break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    std::uint32_t u1 = 0;
                    if (!read_hex4(r, u1)) {
                        rep.report(ErrorData::ParseError, "Invalid \\uXXXX escape at {}:{}", r.line(), r.col());
                        return false;
                    }
                    if (u1 >= 0xD800u && u1 <= 0xDBFFu) {
                        if (r.eof() || r.get() != '\\' || r.eof() || r.get() != 'u') {
                            rep.report(ErrorData::ParseError, "Missing low surrogate at {}:{}", r.line(), r.col());
                            return false;
                        }
                        std::uint32_t u2 = 0;
                        if (!read_hex4(r, u2) || u2 < 0xDC00u || u2 > 0xDFFFu) {
                            rep.report(ErrorData::ParseError, "Invalid low surrogate at {}:{}", r.line(), r.col());
                            return false;
                        }
                        const std::uint32_t cp = 0x10000u + (((u1 - 0xD800u) << 10) | (u2 - 0xDC00u));
                        append_utf8(out, cp);
                    } else {
                        append_utf8(out, u1);
                    }
                    break;
                }
                default:
                    rep.report(ErrorData::ParseError, "Unknown escape '\\{}' at {}:{}", esc, r.line(), r.col());
                    return false;
                }
            }
            rep.report(ErrorData::ParseError, "Unterminated JSON string at EOF");
            return false;
        }

        inline bool expect_literal(ByteStreamReader& r, std::string_view lit, Reporter& rep) {
            for (char expected : lit) {
                if (r.eof() || r.get() != expected) {
                    rep.report(ErrorData::ParseError, "Expected literal '{}' at {}:{}", lit, r.line(), r.col());
                    return false;
                }
            }
            return true;
        }

        inline bool parse_json_number(ByteStreamReader& r, Data& target, Reporter& rep) {
            std::string num;
            bool is_float = false;

            if (r.peek() == '-') {
                num.push_back(r.get());
            }
            if (r.eof()) {
                rep.report(ErrorData::ParseError, "Unexpected EOF in number at {}:{}", r.line(), r.col());
                return false;
            }
            if (r.peek() == '0') {
                num.push_back(r.get());
            } else if (r.peek() >= '1' && r.peek() <= '9') {
                while (!r.eof() && r.peek() >= '0' && r.peek() <= '9') {
                    num.push_back(r.get());
                }
            } else {
                rep.report(ErrorData::ParseError, "Invalid number at {}:{}", r.line(), r.col());
                return false;
            }

            if (!r.eof() && r.peek() == '.') {
                is_float = true;
                num.push_back(r.get());
                if (r.eof() || r.peek() < '0' || r.peek() > '9') {
                    rep.report(ErrorData::ParseError, "Expected digit after '.' at {}:{}", r.line(), r.col());
                    return false;
                }
                while (!r.eof() && r.peek() >= '0' && r.peek() <= '9') {
                    num.push_back(r.get());
                }
            }
            if (!r.eof() && (r.peek() == 'e' || r.peek() == 'E')) {
                is_float = true;
                num.push_back(r.get());
                if (!r.eof() && (r.peek() == '+' || r.peek() == '-')) {
                    num.push_back(r.get());
                }
                if (r.eof() || r.peek() < '0' || r.peek() > '9') {
                    rep.report(ErrorData::ParseError, "Expected exponent digit at {}:{}", r.line(), r.col());
                    return false;
                }
                while (!r.eof() && r.peek() >= '0' && r.peek() <= '9') {
                    num.push_back(r.get());
                }
            }

            if (!is_float) {
                std::int64_t i64 = 0;
                const auto res = std::from_chars(num.data(), num.data() + num.size(), i64);
                if (res.ec == std::errc{} && res.ptr == num.data() + num.size()) {
                    target = i64;
                    return true;
                }
            }
            double f64 = 0.0;
            const auto res = std::from_chars(num.data(), num.data() + num.size(), f64);
            if (res.ec != std::errc{} || res.ptr != num.data() + num.size()) {
                rep.report(ErrorData::ParseError, "Number out of range '{}' at {}:{}", num, r.line(), r.col());
                return false;
            }
            target = f64;
            return true;
        }

        // 迭代式无回溯 LL(1) JSON 解析器
        bool parse_json_stream(ByteStreamReader& r, Data& root, const JSONConfig& cfg, Reporter& rep) {
            root.set_null();
            enum class FrameState : std::uint8_t {
                ExpectValue,
                AfterObjectOpen,
                AfterObjectValue,
                AfterArrayOpen,
                AfterArrayValue
            };
            struct Frame {
                Data* node;
                FrameState state;
            };

            std::vector<Frame> stack;
            stack.reserve(32);
            stack.push_back(Frame{&root, FrameState::ExpectValue});
            std::string key_buf;
            std::string str_buf;

            while (!stack.empty()) {
                if (!skip_ws_and_comments(r, cfg.allow_comments, rep)) {
                    return false;
                }

                Frame& top = stack.back();
                switch (top.state) {
                case FrameState::ExpectValue: {
                    if (r.eof()) {
                        rep.report(ErrorData::ParseError, "Unexpected EOF expecting JSON value");
                        return false;
                    }
                    Data* target = top.node;
                    const char c = r.peek();
                    if (c == '{') {
                        (void)r.get();
                        target->set_object();
                        top.state = FrameState::AfterObjectOpen;
                    } else if (c == '[') {
                        (void)r.get();
                        target->set_array();
                        top.state = FrameState::AfterArrayOpen;
                    } else if (c == '"') {
                        if (!parse_json_string(r, str_buf, rep)) {
                            return false;
                        }
                        *target = std::string_view(str_buf);
                        stack.pop_back();
                    } else if (c == 't') {
                        if (!expect_literal(r, "true", rep)) {
                            return false;
                        }
                        *target = true;
                        stack.pop_back();
                    } else if (c == 'f') {
                        if (!expect_literal(r, "false", rep)) {
                            return false;
                        }
                        *target = false;
                        stack.pop_back();
                    } else if (c == 'n') {
                        if (!expect_literal(r, "null", rep)) {
                            return false;
                        }
                        target->set_null();
                        stack.pop_back();
                    } else if (c == '-' || (c >= '0' && c <= '9')) {
                        if (!parse_json_number(r, *target, rep)) {
                            return false;
                        }
                        stack.pop_back();
                    } else {
                        rep.report(ErrorData::ParseError, "Unexpected char '{}' at {}:{}", c, r.line(), r.col());
                        return false;
                    }
                    break;
                }

                case FrameState::AfterObjectOpen: {
                    if (r.eof()) {
                        rep.report(ErrorData::ParseError, "Unexpected EOF inside JSON object");
                        return false;
                    }
                    if (r.peek() == '}') {
                        (void)r.get();
                        stack.pop_back();
                        break;
                    }
                    if (!parse_json_string(r, key_buf, rep)) {
                        return false;
                    }
                    if (!skip_ws_and_comments(r, cfg.allow_comments, rep)) {
                        return false;
                    }
                    if (r.eof() || r.get() != ':') {
                        rep.report(ErrorData::ParseError, "Expected ':' after object key at {}:{}", r.line(), r.col());
                        return false;
                    }
                    Data* child = top.node->try_object()->ensure_node(key_buf);
                    top.state = FrameState::AfterObjectValue;
                    stack.push_back(Frame{child, FrameState::ExpectValue});
                    break;
                }

                case FrameState::AfterObjectValue: {
                    if (r.eof()) {
                        rep.report(ErrorData::ParseError, "Unexpected EOF inside JSON object");
                        return false;
                    }
                    const char c = r.get();
                    if (c == '}') {
                        stack.pop_back();
                    } else if (c == ',') {
                        if (!skip_ws_and_comments(r, cfg.allow_comments, rep)) {
                            return false;
                        }
                        if (cfg.allow_trailing_commas && !r.eof() && r.peek() == '}') {
                            (void)r.get();
                            stack.pop_back();
                            break;
                        }
                        top.state = FrameState::AfterObjectOpen;
                    } else {
                        rep.report(ErrorData::ParseError, "Expected ',' or '}}' in JSON object at {}:{}", r.line(), r.col());
                        return false;
                    }
                    break;
                }

                case FrameState::AfterArrayOpen: {
                    if (r.eof()) {
                        rep.report(ErrorData::ParseError, "Unexpected EOF inside JSON array");
                        return false;
                    }
                    if (r.peek() == ']') {
                        (void)r.get();
                        stack.pop_back();
                        break;
                    }
                    Data& elem = top.node->try_array()->emplace_back();
                    top.state = FrameState::AfterArrayValue;
                    stack.push_back(Frame{&elem, FrameState::ExpectValue});
                    break;
                }

                case FrameState::AfterArrayValue: {
                    if (r.eof()) {
                        rep.report(ErrorData::ParseError, "Unexpected EOF inside JSON array");
                        return false;
                    }
                    const char c = r.get();
                    if (c == ']') {
                        stack.pop_back();
                    } else if (c == ',') {
                        if (!skip_ws_and_comments(r, cfg.allow_comments, rep)) {
                            return false;
                        }
                        if (cfg.allow_trailing_commas && !r.eof() && r.peek() == ']') {
                            (void)r.get();
                            stack.pop_back();
                            break;
                        }
                        Data& elem = top.node->try_array()->emplace_back();
                        stack.push_back(Frame{&elem, FrameState::ExpectValue});
                    } else {
                        rep.report(ErrorData::ParseError, "Expected ',' or ']' in JSON array at {}:{}", r.line(), r.col());
                        return false;
                    }
                    break;
                }
                }
            }

            if (!skip_ws_and_comments(r, cfg.allow_comments, rep)) {
                return false;
            }
            if (!r.eof()) {
                rep.report(ErrorData::ParseError, "Trailing content after JSON root at {}:{}", r.line(), r.col());
                return false;
            }
            return true;
        }

        // ==================== JSON Dump ====================

        inline void write_json_escaped(BufferedDumpSink& sink, std::string_view sv, bool ensure_ascii) {
            static constexpr char kHex[] = "0123456789abcdef";
            sink.push('"');
            for (unsigned char uc : sv) {
                switch (uc) {
                case '"':  sink.append("\\\""); break;
                case '\\': sink.append("\\\\"); break;
                case '\b': sink.append("\\b");  break;
                case '\f': sink.append("\\f");  break;
                case '\n': sink.append("\\n");  break;
                case '\r': sink.append("\\r");  break;
                case '\t': sink.append("\\t");  break;
                default:
                    if (uc < 0x20u || (ensure_ascii && uc >= 0x80u)) {
                        char esc[6] = {'\\', 'u', '0', '0', kHex[uc >> 4], kHex[uc & 0x0Fu]};
                        sink.append(std::string_view(esc, 6));
                    } else {
                        sink.push(static_cast<char>(uc));
                    }
                    break;
                }
            }
            sink.push('"');
        }

        void dump_json_node(
            BufferedDumpSink& sink,
            const Data& node,
            const JSONConfig& cfg,
            std::size_t depth,
            Reporter& rep
        ) {
            switch (node.kind()) {
            case DataKind::Null:
                sink.append("null");
                return;
            case DataKind::Value: {
                const auto& v = *node.try_value();
                if (v.is_string()) {
                    write_json_escaped(sink, v.as_string_view(), cfg.ensure_ascii);
                } else if (v.is_float()) {
                    const double d = v.raw_float();
                    if (std::isnan(d) || std::isinf(d)) {
                        rep.report(ErrorData::DumpError, "Non-finite float encountered in JSON dump; emitted as null");
                        sink.append("null");
                    } else {
                        sink.append(v.as_string_view());
                    }
                } else {
                    sink.append(v.as_string_view());
                }
                return;
            }
            case DataKind::Array: {
                const auto& arr = *node.try_array();
                if (arr.empty()) {
                    sink.append("[]");
                    return;
                }
                sink.push('[');
                if (!cfg.compact_lines) {
                    sink.push('\n');
                }
                for (std::size_t i = 0; i < arr.size(); ++i) {
                    if (i > 0) {
                        sink.push(',');
                        if (!cfg.compact_lines) {
                            sink.push('\n');
                        } else if (!cfg.compact_spaces) {
                            sink.push(' ');
                        }
                    }
                    if (!cfg.compact_lines) {
                        sink.append_repeat(cfg.indent_char, (depth + 1) * cfg.indent);
                    }
                    dump_json_node(sink, arr.values[i], cfg, depth + 1, rep);
                }
                if (!cfg.compact_lines) {
                    sink.push('\n');
                    sink.append_repeat(cfg.indent_char, depth * cfg.indent);
                }
                sink.push(']');
                return;
            }
            case DataKind::Object: {
                const auto& obj = *node.try_object();
                std::vector<std::pair<std::string_view, const Data*>> entries;
                entries.reserve(obj.size());
                for (auto [k, v] : obj) {
                    if (cfg.filter && cfg.filter(k, v) == JSONConfig::FilterOp::Discard) {
                        continue;
                    }
                    entries.emplace_back(std::string_view(k), &v);
                }
                if (entries.empty()) {
                    sink.append("{}");
                    return;
                }
                if (cfg.sort_object) {
                    std::sort(entries.begin(), entries.end(), [&](const auto& a, const auto& b) {
                        return cfg.sort_object(a.first, b.first);
                    });
                }
                sink.push('{');
                if (!cfg.compact_lines) {
                    sink.push('\n');
                }
                for (std::size_t i = 0; i < entries.size(); ++i) {
                    if (i > 0) {
                        sink.push(',');
                        if (!cfg.compact_lines) {
                            sink.push('\n');
                        } else if (!cfg.compact_spaces) {
                            sink.push(' ');
                        }
                    }
                    if (!cfg.compact_lines) {
                        sink.append_repeat(cfg.indent_char, (depth + 1) * cfg.indent);
                    }
                    write_json_escaped(sink, entries[i].first, cfg.ensure_ascii);
                    sink.append(cfg.compact_spaces ? ":" : ": ");
                    dump_json_node(sink, *entries[i].second, cfg, depth + 1, rep);
                }
                if (!cfg.compact_lines) {
                    sink.push('\n');
                    sink.append_repeat(cfg.indent_char, depth * cfg.indent);
                }
                sink.push('}');
                return;
            }
            }
        }

    } // namespace

    bool JSON::parse(std::string_view text, Data& root, Reporter rep) const {
        ByteStreamReader reader(text);
        return parse_json_stream(reader, root, cfg, rep);
    }

    bool JSON::parse(IOContext& ctx, Data& root, Reporter rep) const {
        if (!ctx.is_open()) {
            rep.report(ErrorIO::NotOpen, "JSON::parse called with closed IOContext");
            return false;
        }
        ByteStreamReader reader(ctx, cfg.page_size, root.get_allocator(), rep);
        return parse_json_stream(reader, root, cfg, rep);
    }

    bool JSON::dump(std::pmr::string& out, const Data& root, Reporter rep) const {
        BufferedDumpSink sink(out);
        dump_json_node(sink, root, cfg, 0, rep);
        return sink.flush();
    }

    bool JSON::dump(IOContext& ctx, const Data& root, Reporter rep) const {
        if (!ctx.is_open()) {
            rep.report(ErrorIO::NotOpen, "JSON::dump called with closed IOContext");
            return false;
        }
        BufferedDumpSink sink(ctx, rep);
        dump_json_node(sink, root, cfg, 0, rep);
        return sink.flush();
    }

}

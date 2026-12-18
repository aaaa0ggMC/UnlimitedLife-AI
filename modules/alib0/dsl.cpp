#include <alib0/internal/dsl_tree.h>

#include <array>
#include <string>

namespace alib0::internal {
namespace {
    using namespace dsl;
    using View = std::string_view;

    enum class Kind { Entry, Bare, String, Raw, Equal, Open, Close, End, Eof };
    struct Token {
        Kind kind;
        View text {};
    };

    constexpr auto delimiters = [] {
        std::array<bool, 256> result {};
        for (char c : View(" \t\r\n\v\f{};=\"")) result[static_cast<unsigned char>(c)] = true;
        return result;
    }();

    struct Lexer {
        View source;
        Reporter rep;
        std::size_t pos = 0;
        std::size_t start = 0;
        std::pmr::string scratch;

        bool fail(ErrorDsl code, std::size_t offset, View reason) {
            std::size_t line = 1, column = 1;
            for (std::size_t i = 0; i < offset; ++i) {
                if (source[i] == '\r' || source[i] == '\n') {
                    if (source[i] == '\r' && i + 1 < offset && source[i + 1] == '\n') ++i;
                    ++line;
                    column = 1;
                } else ++column;
            }
            rep.report(code, "DSL {}:{} (byte {}): {}", line, column, offset, reason);
            return false;
        }

        bool quoted(Token& out) {
            auto part = pos;
            scratch.clear();
            while (pos < source.size()) {
                const char c = source[pos++];
                if (c == '\n' || c == '\r') break;
                if (c == '"') {
                    const auto tail = source.substr(part, pos - part - 1);
                    if (scratch.empty()) out = { Kind::String, tail };
                    else out = { Kind::String, scratch.append(tail) };
                    return true;
                }
                if (c != '\\') continue;
                if (pos == source.size()) break;
                scratch.append(source.substr(part, pos - part - 1));
                switch (const char escape = source[pos++]) {
                case '\\': case '"': scratch += escape; break;
                case 'n': scratch += '\n'; break;
                case 'r': scratch += '\r'; break;
                case 't': scratch += '\t'; break;
                default: return fail(ErrorDsl::InvalidEscape, pos - 2, "invalid escape");
                }
                part = pos;
            }
            return fail(ErrorDsl::UnterminatedString, start, "unterminated string");
        }

        bool raw(Token& out) {
            pos += 2;
            const auto end = source.find("\"\"\"", pos);
            if (end == View::npos) return fail(ErrorDsl::UnterminatedString, start, "unterminated raw string");
            const auto begin = pos;
            auto body = source.substr(pos, end - pos);
            pos = end + 3;
            // 开头紧接正文时（即使正文跨行）不去缩进，不吞掉末尾换行。
            const auto first = body.starts_with("\r\n") ? 2u : body.starts_with('\n') ? 1u : 0u;
            if (!first) {
                out = { Kind::Raw, body };
                return true;
            }
            const auto last = body.rfind('\n');
            const auto indent = body.substr(last + 1);
            if (indent.find_first_not_of(" \t") != View::npos) {
                return fail(ErrorDsl::InvalidIndent, end, "closing triple quote must start its own line");
            }
            if (last < first) {
                out = { Kind::Raw, {} };
                return true;
            }
            body = body.substr(first, last - first);
            if (body.ends_with('\r')) body.remove_suffix(1);
            if (indent.empty()) {
                out = { Kind::Raw, body };
                return true;
            }
            scratch.clear();
            for (std::size_t i = 0; i < body.size();) {
                const auto nl = body.find('\n', i);
                auto line = body.substr(i, nl - i);
                if (line.starts_with(indent)) line.remove_prefix(indent.size());
                else if (line.find_first_not_of(" \t\r") != View::npos) {
                    return fail(ErrorDsl::InvalidIndent, begin + first + i, "missing block indentation");
                }
                scratch.append(line);
                if (nl == View::npos) break;
                scratch += '\n';
                i = nl + 1;
            }
            out = { Kind::Raw, scratch };
            return true;
        }

        bool next(Token& out) {
            while (pos < source.size()) {
                const char c = source[pos];
                if (c != ' ' && (c < '\t' || c > '\r')) break;
                ++pos;
            }
            start = pos;
            if (pos == source.size()) {
                out = { Kind::Eof };
                return true;
            }
            const char c = source[pos++];
            switch (c) {
            case '=': out = { Kind::Equal }; return true;
            case ';': out = { Kind::End }; return true;
            case '{': out = { Kind::Open }; return true;
            case '}': out = { Kind::Close }; return true;
            case '"': return source.substr(pos).starts_with("\"\"") ? raw(out) : quoted(out);
            default: break;
            }
            while (pos < source.size() && !delimiters[static_cast<unsigned char>(source[pos])]) ++pos;
            const bool entry = c == ':';
            const auto text = source.substr(start + entry, pos - start - entry);
            if (text.empty()) return fail(ErrorDsl::Syntax, start, "missing entry name after ':'");
            out = { entry ? Kind::Entry : Kind::Bare, text };
            return true;
        }
    };
} // namespace
} // namespace alib0::internal

namespace alib0::dsl {
    bool parse(std::string_view source, std::function_ref<void(const Event&)> emit, Reporter rep,
               std::pmr::memory_resource* scratch) {
        using internal::Kind;
        internal::Lexer lexer { source, rep, 0, 0, std::pmr::string(scratch) };
        internal::Token token;
        std::size_t depth = 0;
        bool active = false;
        // 只有裸词可能是 key，直接借用源文本。字符串须在下次扫描前消费。
        std::string_view pending;
        bool need_value = false;
        auto error = [&](std::string_view reason) { return lexer.fail(ErrorDsl::Syntax, lexer.start, reason); };
        while (lexer.next(token)) {
            if (need_value) {
                if (token.kind != Kind::Bare && token.kind != Kind::String && token.kind != Kind::Raw) {
                    return error("expected value after '='");
                }
            } else if (!pending.empty()) {
                if (token.kind == Kind::Equal) {
                    need_value = true;
                    continue;
                }
                emit({ EventKind::Argument, {}, { {}, pending, ValueKind::Literal } });
                pending = {};
            }

            switch (token.kind) {
            case Kind::Bare: case Kind::String: case Kind::Raw: {
                if (!active) return error("expected ':name' before data");
                if (token.kind == Kind::Bare && !need_value) {
                    pending = token.text;
                    break;
                }
                const auto kind = token.kind == Kind::Raw ? ValueKind::RawString :
                                  token.kind == Kind::String ? ValueKind::String : ValueKind::Literal;
                emit({ EventKind::Argument, {}, { pending, token.text, kind } });
                pending = {};
                need_value = false;
                break;
            }
            case Kind::Equal: return error("expected bare key before '='");
            case Kind::Open:
                if (!active) return error("expected entry before '{'");
                ++depth;
                active = false;
                break;
            case Kind::Entry: case Kind::End: case Kind::Close: case Kind::Eof:
                if (active) emit({ EventKind::End });
                active = token.kind == Kind::Entry;
                if (active) emit({ EventKind::Begin, token.text });
                if (token.kind == Kind::Close) {
                    if (!depth) return error("unmatched '}'");
                    --depth;
                    emit({ EventKind::End });
                }
                if (token.kind == Kind::Eof) return depth == 0 || error("expected '}' before EOF");
                break;
            }
        }
        return false;
    }

    bool Document::parse(std::string_view source, Reporter rep) {
        Document next(m_text.get_allocator().resource());
        if (!internal::build_dsl_tree(source, next.m_nodes, next.m_args, next.m_text, rep)) return false;
        m_text.swap(next.m_text);
        m_nodes.swap(next.m_nodes);
        m_args.swap(next.m_args);
        return true;
    }
} // namespace alib0::dsl

#include <alib0/internal/dsl_tree.h>
#include <alib0/storage/bitset.h>

#include <array>
#include <bit>
#include <string>

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace alib0::internal {
namespace {
    using namespace dsl;
    using View = std::string_view;

    enum class Kind { Entry, Bare, String, Raw, Block, Equal, Open, Close, End, Eof };
    struct Token {
        Kind kind;
        View text {};
        bool escaped {};
    };

    constexpr auto delimiters = [] {
        std::array<bool, 256> result {};
        for (char c : View(" \t\r\n\v\f{};=\"'")) result[static_cast<unsigned char>(c)] = true;
        return result;
    }();

    constexpr char unescape(char c) noexcept {
        switch (c) {
        case '\\': case '"': return c;
        case 'n': return '\n';
        case 'r': return '\r';
        case 't': return '\t';
        default: return 0;
        }
    }

    // 原始块以 LF 或 CRLF 开头；末行缩进由结束引号所在行决定。
    struct Block {
        View body, indent;

        explicit Block(View raw) {
            const auto first = raw.starts_with('\r') ? 2u : 1u;
            const auto last = raw.rfind('\n');
            indent = raw.substr(last + 1);
            body = raw.substr(first, last < first ? 0 : last - first);
            if (body.ends_with('\r')) body.remove_suffix(1);
        }

        // 同一套分行规则用于词法校验和按需去缩进。返回首个缩进不匹配的位置。
        template<class Emit>
        std::size_t lines(Emit emit) const {
            for (std::size_t i = 0; i < body.size();) {
                const auto nl = body.find('\n', i);
                auto line = body.substr(i, nl - i);
                if (line.starts_with(indent)) line.remove_prefix(indent.size());
                else if (line.find_first_not_of(" \t\r") != View::npos) return i;
                emit(line, nl != View::npos);
                if (nl == View::npos) break;
                i = nl + 1;
            }
            return View::npos;
        }
    };

    template<class String>
    void decode(const Value& value, String& out) {
        out.clear();
        if (!value) return;
        if (auto direct = value.try_to<View>()) {
            out.assign(*direct);
            return;
        }
        const auto raw = value.raw();
        out.reserve(raw.size());
        if (value.kind() == ValueKind::BlockString) {
            Block(raw).lines([&](View line, bool newline) {
                out.append(line);
                if (newline) out += '\n';
            });
            return;
        }
        // 词法分析已验证每个转义均完整、合法。
        for (std::size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '\\') out += unescape(raw[++i]);
            else out += raw[i];
        }
    }

    // 两条 SIMD 路径共用分类规则。只加载完整的 16 字节，不依赖源缓冲区尾部 padding。
#if defined(__SSE2__)
    inline std::uint64_t bare_mask(__m128i bytes) noexcept {
        auto eq = [&](char c) { return _mm_cmpeq_epi8(bytes, _mm_set1_epi8(c)); };
        const auto whitespace = _mm_and_si128(_mm_cmpgt_epi8(bytes, _mm_set1_epi8(8)),
                                              _mm_cmpgt_epi8(_mm_set1_epi8(14), bytes));
        auto boundary = _mm_or_si128(whitespace, _mm_or_si128(eq(' '), eq('"')));
        boundary = _mm_or_si128(boundary, _mm_or_si128(eq('\''), eq('=')));
        boundary = _mm_or_si128(boundary, _mm_or_si128(eq('{'), eq('}')));
        boundary = _mm_or_si128(boundary, eq(';'));
        return static_cast<unsigned>(_mm_movemask_epi8(boundary));
    }

    inline std::uint64_t quoted_mask(__m128i bytes) noexcept {
        auto eq = [&](char c) { return _mm_cmpeq_epi8(bytes, _mm_set1_epi8(c)); };
        const auto special = _mm_or_si128(_mm_or_si128(eq('"'), eq('\\')), _mm_or_si128(eq('\n'), eq('\r')));
        return static_cast<unsigned>(_mm_movemask_epi8(special));
    }
#endif

    struct Marks {
        BitSet bare;
        BitSet quoted;

        Marks(View source, std::pmr::memory_resource* mr)
            : bare(source.size(), mr), quoted(source.size(), mr) {
            std::size_t i = 0;
#if defined(__SSE2__)
            for (; source.size() - i >= 16; i += 16) {
                const auto bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(source.data() + i));
                bare.words[i >> 6] |= bare_mask(bytes) << (i & 63);
                quoted.words[i >> 6] |= quoted_mask(bytes) << (i & 63);
            }
#endif
            for (; i < source.size(); ++i) {
                const char c = source[i];
                if (delimiters[static_cast<unsigned char>(c)]) bare.set(i);
                if (c == '"' || c == '\\' || c == '\r' || c == '\n') quoted.set(i);
            }
        }
    };

    // 先探测 16 字节，长词再按 64 字节推进。当前语境只取一种掩码，raw() 直接跳过正文。
    template<bool Quoted>
    inline std::size_t skip_chunks([[maybe_unused]] View source, std::size_t pos) noexcept {
#if defined(__SSE2__)
        const auto mask = [](const char* p) {
            const auto bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
            return Quoted ? quoted_mask(bytes) : bare_mask(bytes);
        };
        if (source.size() - pos < 16) return pos;
        const auto first = mask(source.data() + pos);
        if (first) return pos + std::countr_zero(first);
        pos += 16;
        while (source.size() - pos >= 64) {
            const char* p = source.data() + pos;
            const auto hits = mask(p) | (mask(p + 16) << 16) | (mask(p + 32) << 32) | (mask(p + 48) << 48);
            if (hits) return pos + std::countr_zero(hits);
            pos += 64;
        }
        while (source.size() - pos >= 16) {
            const auto hits = mask(source.data() + pos);
            if (hits) return pos + std::countr_zero(hits);
            pos += 16;
        }
#endif
        return pos;
    }

    enum class Scan { Scalar, Full, Chunked };

    template<Scan Mode>
    struct Lexer {
        View source;
        Reporter rep;
        const Marks* marks = nullptr;
        std::size_t pos = 0;
        std::size_t start = 0;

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
            const auto begin = pos;
            bool escaped = false;
            while (pos < source.size()) {
                if constexpr (Mode == Scan::Full) {
                    pos = marks->quoted.find_next_1(pos).value_or(source.size());
                    if (pos == source.size()) break;
                } else if constexpr (Mode == Scan::Chunked) {
                    pos = skip_chunks<true>(source, pos);
                    if (pos == source.size()) break;
                }
                const char c = source[pos++];
                if (c == '\n' || c == '\r') break;
                if (c == '"') {
                    out = { Kind::String, source.substr(begin, pos - begin - 1), escaped };
                    return true;
                }
                if (c != '\\') continue;
                if (pos == source.size()) break;
                escaped = true;
                if (!unescape(source[pos++])) return fail(ErrorDsl::InvalidEscape, pos - 2, "invalid escape");
            }
            return fail(ErrorDsl::UnterminatedString, start, "unterminated string");
        }

        bool raw(Token& out, View delimiter) {
            pos += delimiter.size() - 1;
            const auto end = source.find(delimiter, pos);
            if (end == View::npos) return fail(ErrorDsl::UnterminatedString, start, "unterminated raw string");
            const auto body = source.substr(pos, end - pos);
            pos = end + delimiter.size();
            // 开头紧接正文时（即使正文跨行）不去缩进，不吞掉末尾换行。
            if (!body.starts_with("\r\n") && !body.starts_with('\n')) {
                out = { Kind::Raw, body };
                return true;
            }
            const Block block(body);
            if (block.indent.find_first_not_of(" \t") != View::npos) {
                return fail(ErrorDsl::InvalidIndent, end, "closing triple quote must start its own line");
            }
            if (!block.indent.empty()) {
                const auto bad = block.lines([](View, bool) {});
                if (bad != View::npos) {
                    return fail(ErrorDsl::InvalidIndent, block.body.data() - source.data() + bad, "missing block indentation");
                }
            }
            out = { Kind::Block, body };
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
            case '\'': return raw(out, "'");
            case '"': return source.substr(pos).starts_with("\"\"") ? raw(out, "\"\"\"") : quoted(out);
            default: break;
            }
            if constexpr (Mode == Scan::Full) pos = marks->bare.find_next_1(pos).value_or(source.size());
            else {
                if constexpr (Mode == Scan::Chunked) pos = skip_chunks<false>(source, pos);
                while (pos < source.size() && !delimiters[static_cast<unsigned char>(source[pos])]) ++pos;
            }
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
    std::optional<std::string_view> Value::try_view() const noexcept {
        if (!valid() || m_escaped) return std::nullopt;
        if (m_kind != ValueKind::BlockString) return m_raw;
        const internal::Block block(m_raw);
        if (block.body.empty() || block.indent.empty()) return block.body;
        if (!block.body.contains('\n') && block.body.starts_with(block.indent)) {
            return block.body.substr(block.indent.size());
        }
        return std::nullopt;
    }

    void Value::decode_to(std::string& out) const { internal::decode(*this, out); }
    void Value::decode_to(std::pmr::string& out) const { internal::decode(*this, out); }

} // namespace alib0::dsl

namespace alib0::internal {
    struct DslParser {
        template<Scan Mode>
        static bool run(Lexer<Mode> lexer, std::function_ref<void(const dsl::Event&)> emit);
    };

    template<Scan Mode>
    bool DslParser::run(Lexer<Mode> lexer, std::function_ref<void(const dsl::Event&)> emit) {
        using namespace dsl;
        Token token;
        std::size_t depth = 0;
        bool active = false;
        // 只有裸词可能是 key，延迟到看到下一个 token 再提交。
        std::string_view pending;
        bool need_value = false;
        auto error = [&](std::string_view reason) { return lexer.fail(ErrorDsl::Syntax, lexer.start, reason); };
        while (lexer.next(token)) {
            if (need_value) {
                if (token.kind != Kind::Bare && token.kind != Kind::String && token.kind != Kind::Raw && token.kind != Kind::Block) {
                    return error("expected value after '='");
                }
            } else if (!pending.empty()) {
                if (token.kind == Kind::Equal) {
                    need_value = true;
                    continue;
                }
                emit({ EventKind::Argument, {}, { {}, Value(pending, ValueKind::Literal) } });
                pending = {};
            }

            switch (token.kind) {
            case Kind::Bare: case Kind::String: case Kind::Raw: case Kind::Block: {
                if (!active) return error("expected ':name' before data");
                if (token.kind == Kind::Bare && !need_value) {
                    pending = token.text;
                    break;
                }
                const auto kind = token.kind == Kind::Block ? ValueKind::BlockString :
                                  token.kind == Kind::Raw ? ValueKind::RawString :
                                  token.kind == Kind::String ? ValueKind::String : ValueKind::Literal;
                emit({ EventKind::Argument, {}, { pending, Value(token.text, kind, token.escaped) } });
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

    bool parse_dsl_chunked(std::string_view source, std::function_ref<void(const dsl::Event&)> emit, Reporter rep) {
        return DslParser::run(Lexer<Scan::Chunked>{source, rep}, emit);
    }
} // namespace alib0::internal

namespace alib0::dsl {
    template<bool SIMD>
    bool parse(std::string_view source, std::function_ref<void(const Event&)> emit, Reporter rep,
               [[maybe_unused]] std::pmr::memory_resource* scratch) {
#if defined(__SSE2__)
        if constexpr (SIMD) {
            const internal::Marks marks(source, scratch);
            return internal::DslParser::run(internal::Lexer<internal::Scan::Full>{source, rep, &marks}, emit);
        }
#endif
        return internal::DslParser::run(internal::Lexer<internal::Scan::Scalar>{source, rep}, emit);
    }

    template<bool SIMD>
    bool Document::load(std::string_view source, bool borrow, Reporter rep) {
        if (source.size() > UINT32_MAX) {
            rep.report(ErrorDsl::TooLarge, "DSL document exceeds 32-bit offsets");
            return false;
        }
        Document next(m_text.get_allocator().resource());
        if (!source.empty() && !borrow) {
            next.m_text.assign(source.begin(), source.end());
            source = { next.m_text.data(), next.m_text.size() };
        } else if (!source.empty() && !m_text.empty()) {
            // 提交新树时会释放旧源码，不能借用旧树的 raw() 子串。
            std::less<const char*> less;
            if (!less(source.data(), m_text.data()) && less(source.data(), m_text.data() + m_text.size())) {
                rep.report(ErrorDsl::InvalidBorrow, "cannot borrow this document's owned source");
                return false;
            }
        }
        if (!internal::build_dsl_tree<SIMD>(source, next.m_nodes, next.m_args, rep)) return false;
        m_text.swap(next.m_text);
        m_nodes.swap(next.m_nodes);
        m_args.swap(next.m_args);
        return true;
    }

    template bool parse<false>(std::string_view, std::function_ref<void(const Event&)>, Reporter, std::pmr::memory_resource*);
    template bool parse<true>(std::string_view, std::function_ref<void(const Event&)>, Reporter, std::pmr::memory_resource*);
    template bool Document::load<false>(std::string_view, bool, Reporter);
    template bool Document::load<true>(std::string_view, bool, Reporter);
} // namespace alib0::dsl

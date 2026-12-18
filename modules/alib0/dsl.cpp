#include <alib0/internal/dsl_tree.h>

#include <alib0/io.h>
#include <alib0/storage/string_pool.h>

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

    // 先探测 16 字节，长词再按 64 字节推进。当前语境只取一种掩码，raw() 直接跳过正文。
    // 不足 16 字节的尾部交给标量循环，不要求输入有额外 padding。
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

    struct Location {
        std::uint64_t offset = 0, line = 1, column = 1;
        bool cr = false;

        void advance(View bytes) {
            offset += bytes.size();
            for (char c : bytes) {
                if (c == '\r' || c == '\n') {
                    if (!(cr && c == '\n')) ++line;
                    column = 1;
                } else ++column;
                cr = c == '\r';
            }
        }
    };

    template<bool SIMD>
    struct Lexer {
        Reporter rep;
        IOPageIterator page;
        View source;
        std::size_t pos = 0;
        Location here, start;
        std::string scratch;
        std::size_t segment = View::npos;
        const bool paged;

        Lexer(IOContext& io, Reporter reporter)
            : rep(reporter), source(io.memory_text()),
              paged(source.empty()) {
            if (paged) {
                page = io.pages(io_default_page_size, rep).begin();
                bind_page();
            }
        }

        void bind_page() {
            source = {};
            pos = 0;
            if (!page.at_end()) {
                const auto bytes = *page;
                source = View(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            }
        }

        // 只有跨页的词才拼接。推进迭代器前必须保存仍在使用的字节。
        bool available() {
            if (pos < source.size()) return true;
            if (!paged || page.at_end()) return false;
            if (segment != View::npos) {
                scratch.append(source.substr(segment));
                segment = 0;
            }
            ++page;
            bind_page();
            return !source.empty();
        }

        void begin_text() {
            scratch.clear();
            segment = pos;
        }

        View finish_text() {
            const auto tail = source.substr(segment, pos - segment);
            segment = View::npos;
            if (scratch.empty()) return tail;
            scratch.append(tail);
            return scratch;
        }

        void plain(std::size_t n = 1) {
            pos += n;
            here.offset += n;
            here.column += n;
            here.cr = false;
        }

        bool fail(ErrorDsl code, Location at, View reason) {
            if (page.failed()) return false;
            if (!paged) {
                // 连续输入仅在报错时计算行列，原始块可直接跳到结束引号。
                const auto prefix = source.substr(0, at.offset);
                at = {};
                at.advance(prefix);
            }
            rep.report(code, "DSL {}:{} (byte {}): {}", at.line, at.column, at.offset, reason);
            return false;
        }

        bool quoted(Token& out) {
            begin_text();
            bool escaped = false;
            while (available()) {
                if constexpr (SIMD) {
                    plain(skip_chunks<true>(source, pos) - pos);
                    if (pos == source.size()) continue;
                }
                const char c = source[pos];
                if (c == '\n' || c == '\r') break;
                if (c == '"') {
                    out = { Kind::String, finish_text(), escaped };
                    plain();
                    return true;
                }
                const auto slash = here;
                plain();
                if (c != '\\') continue;
                if (!available()) break;
                escaped = true;
                if (!unescape(source[pos])) return fail(ErrorDsl::InvalidEscape, slash, "invalid escape");
                plain();
            }
            return fail(ErrorDsl::UnterminatedString, start, "unterminated string");
        }

        bool raw(Token& out, char quote, std::size_t width) {
            const auto body_start = here;
            begin_text();
            std::size_t matched = 0;
            while (matched < width) {
                if (!available()) return fail(ErrorDsl::UnterminatedString, start, "unterminated raw string");
                const auto end = source.find(quote, pos);
                if (end != pos) {
                    matched = 0;
                    const auto bytes = source.substr(pos, end - pos);
                    if (paged) {
                        here.advance(bytes);
                        pos += bytes.size();
                    } else plain(bytes.size());
                    if (end == View::npos) continue;
                }
                plain();
                ++matched;
            }
            auto body = finish_text();
            body.remove_suffix(width);
            if (!body.starts_with("\r\n") && !body.starts_with('\n')) {
                out = { Kind::Raw, body };
                return true;
            }
            const Block block(body);
            if (block.indent.find_first_not_of(" \t") != View::npos) {
                auto closing = here;
                closing.offset -= width;
                closing.column -= width;
                return fail(ErrorDsl::InvalidIndent, closing, "closing quote must start its own line");
            }
            if (!block.indent.empty()) {
                const auto bad = block.lines([](View, bool) {});
                if (bad != View::npos) {
                    auto at = body_start;
                    at.advance(body.substr(0, block.body.data() - body.data() + bad));
                    return fail(ErrorDsl::InvalidIndent, at, "missing block indentation");
                }
            }
            out = { Kind::Block, body };
            return true;
        }

        bool next(Token& out) {
            while (available()) {
                const char c = source[pos];
                if (c != ' ' && (c < '\t' || c > '\r')) break;
                here.advance(source.substr(pos++, 1));
            }
            start = here;
            if (pos == source.size()) {
                out = { Kind::Eof };
                return !page.failed();
            }
            const char c = source[pos];
            plain();
            switch (c) {
            case '=': out = { Kind::Equal }; return true;
            case ';': out = { Kind::End }; return true;
            case '{': out = { Kind::Open }; return true;
            case '}': out = { Kind::Close }; return true;
            case '\'': return raw(out, '\'', 1);
            case '"':
                if (!available() || source[pos] != '"') return quoted(out);
                plain();
                if (!available() || source[pos] != '"') {
                    out = { Kind::String };
                    return !page.failed();
                }
                plain();
                return raw(out, '"', 3);
            default: break;
            }
            const bool entry = c == ':';
            begin_text();
            if (!entry) --segment;
            while (available()) {
                if constexpr (SIMD) plain(skip_chunks<false>(source, pos) - pos);
                const auto begin = pos;
                while (pos < source.size() && !delimiters[static_cast<unsigned char>(source[pos])]) ++pos;
                here.column += pos - begin;
                here.offset += pos - begin;
                if (pos < source.size()) break;
            }
            if (paged && page.failed()) return false;
            const auto text = finish_text();
            if (text.empty()) return fail(ErrorDsl::Syntax, start, "missing entry name after ':'");
            out = { entry ? Kind::Entry : Kind::Bare, text };
            return true;
        }
    };
} // namespace
} // namespace alib0::internal

namespace alib0::dsl {
    Value Value::intern(StringPool& pool) const { return {pool.intern(m_raw), m_kind, m_escaped}; }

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

    template<bool SIMD>
    bool parse(IOContext& source, std::function_ref<void(const Event&)> emit, Reporter rep) {
        if (!source.is_open()) {
            rep.report(ErrorIO::NotOpen, "DSL input is closed");
            return false;
        }
        if (source.mode() == OpenMode::Write || source.mode() == OpenMode::Append) {
            rep.report(ErrorIO::UnsupportedOperation, "DSL input is write-only");
            return false;
        }
        using internal::Kind;
        internal::Lexer<SIMD> lexer { source, rep };
        internal::Token token;
        std::size_t depth = 0;
        bool active = false;
        // 只有裸词可能是 key，延迟到看到下一个 token 再提交。
        std::string_view pending;
        std::string pending_storage;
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
                    if (lexer.paged) {
                        pending_storage.assign(token.text);
                        pending = pending_storage;
                    } else pending = token.text;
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
        m_borrowed = borrow && !source.empty() ? source : std::string_view{};
        m_text.swap(next.m_text);
        m_nodes.swap(next.m_nodes);
        m_args.swap(next.m_args);
        return true;
    }

    template bool parse<false>(IOContext&, std::function_ref<void(const Event&)>, Reporter);
    template bool parse<true>(IOContext&, std::function_ref<void(const Event&)>, Reporter);
    template bool Document::load<false>(std::string_view, bool, Reporter);
    template bool Document::load<true>(std::string_view, bool, Reporter);
} // namespace alib0::dsl

#include <alib0/log/filters.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

namespace alib0 {

    // ========================================================================
    // 1. Thompson NFA SimpleRegex (O(N*M) linear time, zero std::regex)
    // ========================================================================
    namespace internal {

        struct SimpleRegex {
            enum class Op : std::uint8_t {
                Literal,
                Any,        // . (except '\n')
                CharClass,  // index into classes[]
                StartAnchor,// ^
                EndAnchor,  // $
                Split,      // epsilon -> out1, out2
                Jump,       // epsilon -> out1
                Match
            };

            struct CharSet {
                std::array<std::uint64_t, 4> bits {};
                bool negated = false;

                inline void set(unsigned char c) noexcept {
                    bits[c >> 6] |= (std::uint64_t{1} << (c & 63));
                }

                [[nodiscard]] inline bool test(unsigned char c) const noexcept {
                    const bool in = ((bits[c >> 6] >> (c & 63)) & 1ULL) != 0;
                    return negated ? !in : in;
                }
            };

            struct State {
                Op op = Op::Match;
                unsigned char ch = 0;
                std::uint32_t class_idx = 0;
                int out1 = -1;
                int out2 = -1;
            };

            std::vector<State> states;
            std::vector<CharSet> classes;
            int start_state = -1;
            bool ok = false;

            struct Frag {
                int start = -1;
                std::vector<int*> outs;
            };

            int add_state(State s) {
                const int id = static_cast<int>(states.size());
                states.push_back(s);
                return id;
            }

            static void add_escape_to_class(char esc, CharSet& cs) noexcept {
                auto add_range = [&](unsigned char lo, unsigned char hi) {
                    for (unsigned int c = lo; c <= hi; ++c) {
                        cs.set(static_cast<unsigned char>(c));
                    }
                };
                switch (esc) {
                case 'd':
                    add_range('0', '9');
                    break;
                case 'D':
                    for (unsigned int c = 0; c < 256; ++c) {
                        if (c < '0' || c > '9') cs.set(static_cast<unsigned char>(c));
                    }
                    break;
                case 'w':
                    add_range('a', 'z');
                    add_range('A', 'Z');
                    add_range('0', '9');
                    cs.set('_');
                    break;
                case 'W':
                    for (unsigned int c = 0; c < 256; ++c) {
                        const bool w = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                       (c >= '0' && c <= '9') || c == '_';
                        if (!w) cs.set(static_cast<unsigned char>(c));
                    }
                    break;
                case 's':
                    cs.set(' '); cs.set('\t'); cs.set('\r'); cs.set('\n'); cs.set('\f'); cs.set('\v');
                    break;
                case 'S':
                    for (unsigned int c = 0; c < 256; ++c) {
                        const bool s = (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v');
                        if (!s) cs.set(static_cast<unsigned char>(c));
                    }
                    break;
                case 'n': cs.set('\n'); break;
                case 'r': cs.set('\r'); break;
                case 't': cs.set('\t'); break;
                default:  cs.set(static_cast<unsigned char>(esc)); break;
                }
            }

            // Recursive-descent parser -> Thompson NFA fragment (using state indices, safe across vector growth)
            struct FragIdx {
                int start = -1;
                std::vector<std::pair<int, bool>> outs; // (state_idx, is_out2)
            };

            void patch(const FragIdx& f, int target) {
                for (auto [sid, is_out2] : f.outs) {
                    if (is_out2) states[sid].out2 = target;
                    else states[sid].out1 = target;
                }
            }

            struct Parser {
                SimpleRegex& re;
                std::string_view pat;
                std::size_t pos = 0;
                std::string err_msg;

                [[nodiscard]] bool eof() const noexcept { return pos >= pat.size(); }
                [[nodiscard]] char peek() const noexcept { return pat[pos]; }

                bool fail(std::string_view msg) {
                    if (err_msg.empty()) {
                        err_msg.assign(msg);
                    }
                    return false;
                }

                std::optional<FragIdx> parse_alt() {
                    auto left = parse_concat();
                    if (!left) return std::nullopt;

                    while (!eof() && peek() == '|') {
                        ++pos;
                        auto right = parse_concat();
                        if (!right) return std::nullopt;
                        const int sp = re.add_state(State {
                            .op = Op::Split,
                            .out1 = left->start,
                            .out2 = right->start
                        });
                        FragIdx combined;
                        combined.start = sp;
                        combined.outs = std::move(left->outs);
                        combined.outs.insert(combined.outs.end(), right->outs.begin(), right->outs.end());
                        left = std::move(combined);
                    }
                    return left;
                }

                std::optional<FragIdx> parse_concat() {
                    std::optional<FragIdx> acc;
                    while (!eof() && peek() != ')' && peek() != '|') {
                        auto atom = parse_quant();
                        if (!atom) return std::nullopt;
                        if (!acc) {
                            acc = std::move(atom);
                        } else {
                            re.patch(*acc, atom->start);
                            acc->outs = std::move(atom->outs);
                        }
                    }
                    if (!acc) {
                        // Empty alternative (e.g. "a|")
                        const int j = re.add_state(State { .op = Op::Jump });
                        FragIdx empty_f;
                        empty_f.start = j;
                        empty_f.outs.push_back({j, false});
                        return empty_f;
                    }
                    return acc;
                }

                std::optional<FragIdx> parse_quant() {
                    auto atom = parse_atom();
                    if (!atom) return std::nullopt;

                    while (!eof()) {
                        const char c = peek();
                        if (c == '*') {
                            ++pos;
                            const int sp = re.add_state(State { .op = Op::Split, .out1 = atom->start, .out2 = -1 });
                            re.patch(*atom, sp);
                            FragIdx f;
                            f.start = sp;
                            f.outs.push_back({sp, true});
                            atom = std::move(f);
                        } else if (c == '+') {
                            ++pos;
                            const int sp = re.add_state(State { .op = Op::Split, .out1 = atom->start, .out2 = -1 });
                            re.patch(*atom, sp);
                            FragIdx f;
                            f.start = atom->start;
                            f.outs.push_back({sp, true});
                            atom = std::move(f);
                        } else if (c == '?') {
                            ++pos;
                            const int sp = re.add_state(State { .op = Op::Split, .out1 = atom->start, .out2 = -1 });
                            FragIdx f;
                            f.start = sp;
                            f.outs = std::move(atom->outs);
                            f.outs.push_back({sp, true});
                            atom = std::move(f);
                        } else {
                            break;
                        }
                    }
                    return atom;
                }

                std::optional<FragIdx> parse_char_class() {
                    ++pos; // consume '['
                    CharSet cs;
                    if (!eof() && peek() == '^') {
                        cs.negated = true;
                        ++pos;
                    }
                    bool first = true;
                    bool closed = false;
                    while (!eof()) {
                        char c = pat[pos++];
                        if (c == ']' && !first) {
                            closed = true;
                            break;
                        }
                        first = false;
                        if (c == '\\') {
                            if (eof()) {
                                fail("Trailing backslash in character class");
                                return std::nullopt;
                            }
                            add_escape_to_class(pat[pos++], cs);
                            continue;
                        }
                        if (pos + 1 < pat.size() && pat[pos] == '-' && pat[pos + 1] != ']') {
                            ++pos; // consume '-'
                            char end_c = pat[pos++];
                            if (static_cast<unsigned char>(c) > static_cast<unsigned char>(end_c)) {
                                fail("Invalid character range in [...]");
                                return std::nullopt;
                            }
                            for (unsigned int ch = static_cast<unsigned char>(c);
                                 ch <= static_cast<unsigned char>(end_c); ++ch) {
                                cs.set(static_cast<unsigned char>(ch));
                            }
                        } else {
                            cs.set(static_cast<unsigned char>(c));
                        }
                    }
                    if (!closed) {
                        fail("Unclosed '[' in regex");
                        return std::nullopt;
                    }
                    const std::uint32_t cid = static_cast<std::uint32_t>(re.classes.size());
                    re.classes.push_back(cs);
                    const int s = re.add_state(State { .op = Op::CharClass, .class_idx = cid });
                    FragIdx f;
                    f.start = s;
                    f.outs.push_back({s, false});
                    return f;
                }

                std::optional<FragIdx> parse_atom() {
                    if (eof()) {
                        fail("Unexpected end of pattern");
                        return std::nullopt;
                    }
                    const char c = peek();
                    if (c == '*' || c == '+' || c == '?') {
                        fail("Quantifier has nothing to repeat");
                        return std::nullopt;
                    }
                    if (c == '(') {
                        ++pos;
                        auto inner = parse_alt();
                        if (!inner) return std::nullopt;
                        if (eof() || peek() != ')') {
                            fail("Unclosed '(' in regex");
                            return std::nullopt;
                        }
                        ++pos;
                        return inner;
                    }
                    if (c == '[') {
                        return parse_char_class();
                    }
                    if (c == '.') {
                        ++pos;
                        const int s = re.add_state(State { .op = Op::Any });
                        FragIdx f;
                        f.start = s;
                        f.outs.push_back({s, false});
                        return f;
                    }
                    if (c == '^') {
                        ++pos;
                        const int s = re.add_state(State { .op = Op::StartAnchor });
                        FragIdx f;
                        f.start = s;
                        f.outs.push_back({s, false});
                        return f;
                    }
                    if (c == '$') {
                        ++pos;
                        const int s = re.add_state(State { .op = Op::EndAnchor });
                        FragIdx f;
                        f.start = s;
                        f.outs.push_back({s, false});
                        return f;
                    }
                    if (c == '\\') {
                        ++pos;
                        if (eof()) {
                            fail("Trailing backslash in regex");
                            return std::nullopt;
                        }
                        const char esc = pat[pos++];
                        if (esc == 'd' || esc == 'D' || esc == 'w' || esc == 'W' || esc == 's' || esc == 'S') {
                            CharSet cs;
                            add_escape_to_class(esc, cs);
                            const std::uint32_t cid = static_cast<std::uint32_t>(re.classes.size());
                            re.classes.push_back(cs);
                            const int s = re.add_state(State { .op = Op::CharClass, .class_idx = cid });
                            FragIdx f;
                            f.start = s;
                            f.outs.push_back({s, false});
                            return f;
                        }
                        unsigned char lit = static_cast<unsigned char>(esc);
                        if (esc == 'n') lit = '\n';
                        else if (esc == 'r') lit = '\r';
                        else if (esc == 't') lit = '\t';
                        const int s = re.add_state(State { .op = Op::Literal, .ch = lit });
                        FragIdx f;
                        f.start = s;
                        f.outs.push_back({s, false});
                        return f;
                    }
                    ++pos;
                    const int s = re.add_state(State { .op = Op::Literal, .ch = static_cast<unsigned char>(c) });
                    FragIdx f;
                    f.start = s;
                    f.outs.push_back({s, false});
                    return f;
                }
            };

            bool compile(std::string_view pattern, Reporter& rep) {
                states.clear();
                classes.clear();
                start_state = -1;
                ok = false;

                Parser p { *this, pattern, 0, {} };
                auto root = p.parse_alt();
                if (!root || !p.eof()) {
                    const std::string_view msg = !p.err_msg.empty()
                        ? std::string_view(p.err_msg)
                        : std::string_view("Unexpected ')' in regex");
                    rep.report(ErrorLog::RegexCompileFailed, "Regex compile failed for '{}': {}", pattern, msg);
                    return false;
                }

                const int match_s = add_state(State { .op = Op::Match });
                patch(*root, match_s);
                start_state = root->start;
                ok = true;
                return true;
            }

            void add_closure(
                int s,
                std::size_t pos,
                std::size_t text_len,
                std::vector<int>& list,
                std::vector<std::uint32_t>& gen,
                std::uint32_t cur_gen
            ) const {
                if (s < 0 || gen[s] == cur_gen) {
                    return;
                }
                gen[s] = cur_gen;
                const State& st = states[s];
                switch (st.op) {
                case Op::Split:
                    add_closure(st.out1, pos, text_len, list, gen, cur_gen);
                    add_closure(st.out2, pos, text_len, list, gen, cur_gen);
                    break;
                case Op::Jump:
                    add_closure(st.out1, pos, text_len, list, gen, cur_gen);
                    break;
                case Op::StartAnchor:
                    if (pos == 0) {
                        add_closure(st.out1, pos, text_len, list, gen, cur_gen);
                    }
                    break;
                case Op::EndAnchor:
                    if (pos == text_len) {
                        add_closure(st.out1, pos, text_len, list, gen, cur_gen);
                    }
                    break;
                default:
                    list.push_back(s);
                    break;
                }
            }

            /// 查找从 start_pos 起最早、最长的匹配区间 [begin, end)
            [[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>> find_first(
                std::string_view text,
                std::size_t start_pos = 0
            ) const {
                if (!ok) {
                    return std::nullopt;
                }
                std::vector<int> cur;
                std::vector<int> nxt;
                std::vector<std::uint32_t> gen(states.size(), 0);
                std::uint32_t g = 0;

                for (std::size_t begin = start_pos; begin <= text.size(); ++begin) {
                    cur.clear();
                    ++g;
                    add_closure(start_state, begin, text.size(), cur, gen, g);

                    std::optional<std::size_t> best_end;
                    for (int s : cur) {
                        if (states[s].op == Op::Match) {
                            best_end = begin;
                            break;
                        }
                    }

                    for (std::size_t p = begin; p < text.size() && !cur.empty(); ++p) {
                        const unsigned char ch = static_cast<unsigned char>(text[p]);
                        nxt.clear();
                        ++g;
                        for (int s : cur) {
                            const State& st = states[s];
                            bool matched = false;
                            if (st.op == Op::Literal) {
                                matched = (ch == st.ch);
                            } else if (st.op == Op::Any) {
                                matched = (ch != '\n');
                            } else if (st.op == Op::CharClass) {
                                matched = classes[st.class_idx].test(ch);
                            }
                            if (matched) {
                                add_closure(st.out1, p + 1, text.size(), nxt, gen, g);
                            }
                        }
                        cur.swap(nxt);
                        for (int s : cur) {
                            if (states[s].op == Op::Match) {
                                best_end = p + 1;
                                break;
                            }
                        }
                    }

                    if (best_end.has_value()) {
                        return std::pair<std::size_t, std::size_t>{begin, *best_end};
                    }
                }
                return std::nullopt;
            }

            [[nodiscard]] bool search(std::string_view text) const {
                return find_first(text, 0).has_value();
            }
        };

    }

    // ==================== RegexFilter ====================

    RegexFilter::RegexFilter(
        std::string_view pattern,
        Mode m,
        std::string_view replace_with,
        Reporter rep,
        char mask_ch
    ) : mode(m)
      , mask_char(mask_ch)
      , replacement(replace_with)
      , m_regex(std::make_unique<internal::SimpleRegex>()) {
        m_regex->compile(pattern, rep);
    }

    RegexFilter::~RegexFilter() = default;

    bool RegexFilter::valid() const noexcept {
        return m_regex != nullptr && m_regex->ok;
    }

    bool RegexFilter::matches(std::string_view text) const {
        return valid() && m_regex->search(text);
    }

    bool RegexFilter::pre_filter(int, std::string_view raw_message, const LogMsgConfig&) {
        if (!valid() || mode == Mode::Redact || mode == Mode::MaskInPlace) {
            return true;
        }
        const bool hit = m_regex->search(raw_message);
        return (mode == Mode::DropOnMatch) ? !hit : hit;
    }

    bool RegexFilter::filter(LogRecord& record) {
        if (!valid() || (mode != Mode::Redact && mode != Mode::MaskInPlace)) {
            return true;
        }
        std::string_view src(record.body);
        auto first = m_regex->find_first(src, 0);
        if (!first.has_value()) {
            return true;
        }

        if (mode == Mode::MaskInPlace) {
            std::size_t cursor = 0;
            while (first.has_value()) {
                const auto [mb, me] = *first;
                if (me > mb) {
                    std::memset(record.body.data() + mb, mask_char, me - mb);
                    cursor = me;
                } else {
                    if (mb < src.size()) {
                        cursor = mb + 1;
                    } else {
                        break;
                    }
                }
                first = m_regex->find_first(src, cursor);
            }
            record.reset_composed_flag();
            return true;
        }

        std::pmr::string out(record.body.get_allocator());
        out.reserve(src.size());
        std::size_t cursor = 0;
        while (first.has_value()) {
            const auto [mb, me] = *first;
            out.append(src.substr(cursor, mb - cursor));
            out.append(replacement);
            cursor = me;
            if (me == mb) {
                if (cursor < src.size()) {
                    out.push_back(src[cursor++]);
                } else {
                    break;
                }
            }
            first = m_regex->find_first(src, cursor);
        }
        out.append(src.substr(cursor));
        record.body = std::move(out);
        record.reset_composed_flag();
        return true;
    }

    // ========================================================================
    // 2. CredentialsFilter (C++26 #embed pre-built Aho-Corasick full DFA)
    // ========================================================================
    namespace {

        alignas(4) constexpr std::uint8_t kCredentialsDfaRaw[] = {
#embed "../../include/alib0/log/data/credentials_ac.bin"
        };

        static_assert(
            sizeof(kCredentialsDfaRaw) >= 16 &&
            kCredentialsDfaRaw[0] == 'A' &&
            kCredentialsDfaRaw[1] == 'C' &&
            kCredentialsDfaRaw[2] == '0' &&
            kCredentialsDfaRaw[3] == '1',
            "Invalid credentials_ac.bin header"
        );

        constexpr std::uint32_t read_u32_le(std::size_t off) noexcept {
            return static_cast<std::uint32_t>(kCredentialsDfaRaw[off]) |
                   (static_cast<std::uint32_t>(kCredentialsDfaRaw[off + 1]) << 8) |
                   (static_cast<std::uint32_t>(kCredentialsDfaRaw[off + 2]) << 16) |
                   (static_cast<std::uint32_t>(kCredentialsDfaRaw[off + 3]) << 24);
        }

        constexpr std::uint32_t kAcNumStates = read_u32_le(4);
        constexpr std::size_t kAcTableOff = 16;
        constexpr std::size_t kAcMatchLenOff = kAcTableOff + static_cast<std::size_t>(kAcNumStates) * 256 * sizeof(std::uint16_t);
        constexpr std::size_t kAcMatchKindOff = kAcMatchLenOff + static_cast<std::size_t>(kAcNumStates) * sizeof(std::uint16_t);

        static_assert(
            sizeof(kCredentialsDfaRaw) == kAcMatchKindOff + kAcNumStates,
            "credentials_ac.bin size mismatch"
        );

        inline std::uint16_t ac_next_state(std::uint16_t state, unsigned char byte) noexcept {
            const std::size_t off = kAcTableOff + (static_cast<std::size_t>(state) * 256 + byte) * 2;
            return static_cast<std::uint16_t>(
                static_cast<std::uint16_t>(kCredentialsDfaRaw[off]) |
                (static_cast<std::uint16_t>(kCredentialsDfaRaw[off + 1]) << 8)
            );
        }

        inline std::uint16_t ac_match_len(std::uint16_t state) noexcept {
            const std::size_t off = kAcMatchLenOff + static_cast<std::size_t>(state) * 2;
            return static_cast<std::uint16_t>(
                static_cast<std::uint16_t>(kCredentialsDfaRaw[off]) |
                (static_cast<std::uint16_t>(kCredentialsDfaRaw[off + 1]) << 8)
            );
        }

        inline std::uint8_t ac_match_kind(std::uint16_t state) noexcept {
            return kCredentialsDfaRaw[kAcMatchKindOff + state];
        }

        inline bool is_secret_token_char(unsigned char c) noexcept {
            return (c >= 'A' && c <= 'Z') ||
                   (c >= 'a' && c <= 'z') ||
                   (c >= '0' && c <= '9') ||
                   c == '_' || c == '-' || c == '+' || c == '/' || c == '=' || c == '.' || c == ':';
        }

    }

    bool CredentialsFilter::contains_credential(std::string_view text) noexcept {
        std::uint16_t state = 0;
        for (char ch : text) {
            state = ac_next_state(state, static_cast<unsigned char>(ch));
            if (ac_match_kind(state) != 0) [[unlikely]] {
                return true;
            }
        }
        return false;
    }

    bool CredentialsFilter::mask_in_place(char* data, std::size_t n, char mask_ch) noexcept {
        if (data == nullptr || n == 0) {
            return false;
        }

        bool modified = false;
        std::uint16_t state = 0;
        const std::string_view text(data, n);

        for (std::size_t i = 0; i < n; ++i) {
            state = ac_next_state(state, static_cast<unsigned char>(data[i]));
            const std::uint8_t kind = ac_match_kind(state);
            if (kind == 0) [[likely]] {
                continue;
            }

            const std::size_t mlen = ac_match_len(state);
            const std::size_t match_start = (i + 1 >= mlen) ? (i + 1 - mlen) : 0;

            if (kind == 1) {
                std::size_t end_pos = i + 1;
                while (end_pos < n && data[end_pos] == ' ') {
                    ++end_pos;
                }
                while (end_pos < n && is_secret_token_char(static_cast<unsigned char>(data[end_pos]))) {
                    ++end_pos;
                }
                std::memset(data + match_start, mask_ch, end_pos - match_start);
                modified = true;
                i = end_pos - 1;
                state = 0;
            } else if (kind == 2) {
                std::size_t end_pos = n;
                const std::size_t end_marker = text.find("-----END ", i + 1);
                if (end_marker != std::string_view::npos) {
                    const std::size_t end_tail = text.find("-----", end_marker + 9);
                    end_pos = (end_tail != std::string_view::npos) ? (end_tail + 5) : n;
                }
                std::memset(data + match_start, mask_ch, end_pos - match_start);
                modified = true;
                i = end_pos - 1;
                state = 0;
            } else if (kind == 3) {
                std::size_t val_start = i + 1;
                while (val_start < n && (data[val_start] == ' ' || data[val_start] == '\t')) {
                    ++val_start;
                }
                bool quoted = false;
                char quote_ch = '\0';
                if (val_start < n && (data[val_start] == '"' || data[val_start] == '\'')) {
                    quoted = true;
                    quote_ch = data[val_start];
                    ++val_start;
                }
                std::size_t val_end = val_start;
                if (quoted) {
                    while (val_end < n && data[val_end] != quote_ch) {
                        ++val_end;
                    }
                } else {
                    while (val_end < n) {
                        const char c = data[val_end];
                        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
                            c == ',' || c == ';' || c == '&' || c == '}' || c == ')' || c == ']') {
                            break;
                        }
                        ++val_end;
                    }
                }
                if (val_end > val_start) {
                    std::memset(data + val_start, mask_ch, val_end - val_start);
                    modified = true;
                }
                i = (val_end > 0) ? (val_end - 1) : 0;
                state = 0;
            }
        }
        return modified;
    }

    bool CredentialsFilter::sanitize(
        std::string_view text,
        std::pmr::string& out,
        std::string_view mask_str
    ) {
        if (!contains_credential(text)) [[likely]] {
            return false;
        }

        out.clear();
        out.reserve(text.size());

        std::uint16_t state = 0;
        std::size_t copy_from = 0;
        const std::size_t n = text.size();

        for (std::size_t i = 0; i < n; ++i) {
            state = ac_next_state(state, static_cast<unsigned char>(text[i]));
            const std::uint8_t kind = ac_match_kind(state);
            if (kind == 0) {
                continue;
            }

            const std::size_t mlen = ac_match_len(state);
            const std::size_t match_start = (i + 1 >= mlen) ? (i + 1 - mlen) : 0;

            if (kind == 1) {
                // Token prefix (sk-..., ghp_..., AKIA..., Bearer ...)
                std::size_t end_pos = i + 1;
                while (end_pos < n && text[end_pos] == ' ') {
                    ++end_pos;
                }
                while (end_pos < n && is_secret_token_char(static_cast<unsigned char>(text[end_pos]))) {
                    ++end_pos;
                }
                if (match_start > copy_from) {
                    out.append(text.substr(copy_from, match_start - copy_from));
                }
                out.append(mask_str);
                copy_from = end_pos;
                i = end_pos - 1;
                state = 0;
            } else if (kind == 2) {
                // PEM private key block: redact through -----END ...----- if present, else to end
                std::size_t end_pos = n;
                const std::size_t end_marker = text.find("-----END ", i + 1);
                if (end_marker != std::string_view::npos) {
                    const std::size_t end_tail = text.find("-----", end_marker + 9);
                    end_pos = (end_tail != std::string_view::npos) ? (end_tail + 5) : n;
                }
                if (match_start > copy_from) {
                    out.append(text.substr(copy_from, match_start - copy_from));
                }
                out.append(mask_str);
                copy_from = end_pos;
                i = end_pos - 1;
                state = 0;
            } else if (kind == 3) {
                // Key=Value / "key": value -> keep key prefix, redact value
                std::size_t val_start = i + 1;
                while (val_start < n && (text[val_start] == ' ' || text[val_start] == '\t')) {
                    ++val_start;
                }
                bool quoted = false;
                char quote_ch = '\0';
                if (val_start < n && (text[val_start] == '"' || text[val_start] == '\'')) {
                    quoted = true;
                    quote_ch = text[val_start];
                    ++val_start;
                }
                std::size_t val_end = val_start;
                if (quoted) {
                    while (val_end < n && text[val_end] != quote_ch) {
                        ++val_end;
                    }
                } else {
                    while (val_end < n) {
                        const char c = text[val_end];
                        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
                            c == ',' || c == ';' || c == '&' || c == '}' || c == ')' || c == ']') {
                            break;
                        }
                        ++val_end;
                    }
                }
                if (val_start > copy_from) {
                    out.append(text.substr(copy_from, val_start - copy_from));
                }
                out.append(mask_str);
                copy_from = val_end;
                i = (val_end > 0) ? (val_end - 1) : 0;
                state = 0;
            }
        }

        if (copy_from < n) {
            out.append(text.substr(copy_from));
        }
        return true;
    }

    bool CredentialsFilter::pre_filter(int, std::string_view raw_message, const LogMsgConfig&) {
        if (mode == Mode::Drop) {
            return !contains_credential(raw_message);
        }
        return true;
    }

    bool CredentialsFilter::filter(LogRecord& record) {
        if (mode == Mode::MaskInPlace) {
            if (mask_in_place(record.body.data(), record.body.size(), mask_char)) {
                record.reset_composed_flag();
            }
            return true;
        }
        if (mode == Mode::Redact) {
            std::pmr::string sanitized(record.body.get_allocator());
            if (sanitize(record.body, sanitized, mask)) {
                record.body = std::move(sanitized);
                record.reset_composed_flag();
            }
        }
        return true;
    }

}

#include <alib0/parser.h>

#include <cctype>

namespace alib0 {

    namespace {

        inline bool is_ascii_space(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n';
        }

    } // namespace

    void TokenParser::rebuild_views() {
        token_views.clear();
        token_views.reserve(tokens.size());
        for (const auto& tok : tokens) {
            token_views.emplace_back(tok.data(), tok.size());
        }
    }

    bool TokenParser::parse(std::string_view cmd, Reporter rep) {
        head.clear();
        arg_full.clear();
        tokens.clear();
        token_views.clear();

        const std::size_t n = cmd.size();
        std::size_t i = 0;
        std::size_t head_end_pos = 0;

        while (i < n) {
            while (i < n && is_ascii_space(cmd[i])) {
                ++i;
            }
            if (i >= n) {
                break;
            }

            std::pmr::string cur(resource);
            bool in_single = false;
            bool in_double = false;
            bool has_token = false;

            while (i < n) {
                const char c = cmd[i];
                if (!in_single && !in_double && is_ascii_space(c)) {
                    break;
                }
                has_token = true;

                if (in_single) {
                    if (c == '\'') {
                        in_single = false;
                    } else {
                        cur.push_back(c);
                    }
                    ++i;
                } else if (in_double) {
                    if (c == '\\' && i + 1 < n) {
                        const char nxt = cmd[i + 1];
                        if (nxt == '"' || nxt == '\\' || nxt == '$' || nxt == '`') {
                            cur.push_back(nxt);
                            i += 2;
                            continue;
                        }
                        if (nxt == 'n') { cur.push_back('\n'); i += 2; continue; }
                        if (nxt == 't') { cur.push_back('\t'); i += 2; continue; }
                        if (nxt == 'r') { cur.push_back('\r'); i += 2; continue; }
                    }
                    if (c == '"') {
                        in_double = false;
                    } else {
                        cur.push_back(c);
                    }
                    ++i;
                } else {
                    if (c == '\'') {
                        in_single = true;
                        ++i;
                    } else if (c == '"') {
                        in_double = true;
                        ++i;
                    } else if (c == '\\' && i + 1 < n) {
                        cur.push_back(cmd[i + 1]);
                        i += 2;
                    } else {
                        cur.push_back(c);
                        ++i;
                    }
                }
            }

            if (in_single || in_double) {
                rep.report(
                    ErrorParser::UnterminatedQuote,
                    "TokenParser::parse: unterminated {} quote in command",
                    in_single ? "single" : "double"
                );
                tokens.clear();
                token_views.clear();
                head.clear();
                arg_full.clear();
                return false;
            }

            if (has_token) {
                if (tokens.empty()) {
                    head.assign(cur.data(), cur.size());
                    head_end_pos = i;
                }
                tokens.push_back(std::move(cur));
            }
        }

        if (!tokens.empty()) {
            while (head_end_pos < n && is_ascii_space(cmd[head_end_pos])) {
                ++head_end_pos;
            }
            if (head_end_pos < n) {
                arg_full.assign(cmd.data() + head_end_pos, n - head_end_pos);
            }
        }

        rebuild_views();
        return true;
    }

    void TokenParser::from_args(int argc, const char* const argv[], bool skip_program_name) {
        head.clear();
        arg_full.clear();
        tokens.clear();
        token_views.clear();

        if (argc <= 0 || argv == nullptr) {
            return;
        }
        const int start = skip_program_name ? 1 : 0;
        if (start >= argc) {
            return;
        }

        tokens.reserve(static_cast<std::size_t>(argc - start));
        for (int i = start; i < argc; ++i) {
            const std::string_view sv = (argv[i] != nullptr) ? std::string_view(argv[i]) : std::string_view{};
            if (i == start) {
                head.assign(sv.data(), sv.size());
            } else {
                if (!arg_full.empty()) {
                    arg_full.push_back(' ');
                }
                arg_full.append(sv.data(), sv.size());
            }
            tokens.emplace_back(sv.data(), sv.size());
        }

        rebuild_views();
    }

} // namespace alib0

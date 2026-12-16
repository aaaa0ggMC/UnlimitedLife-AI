#include <alib0/extra/env_manager.h>

#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#include <stdlib.h>
#else
extern char** environ;
#endif

namespace alib0::extra {

    namespace {

        [[nodiscard]] bool is_valid_env_key(std::string_view key) noexcept {
            if (key.empty()) return false;
            for (char ch : key) {
                if (ch == '=' || ch == '\0') return false;
            }
            return true;
        }

        [[nodiscard]] std::string_view trim_ws(std::string_view sv) noexcept {
            while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) {
                sv.remove_prefix(1);
            }
            while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) {
                sv.remove_suffix(1);
            }
            return sv;
        }

    } // namespace

    EnvManager::EnvManager(bool sync_from_os, std::pmr::memory_resource* mr)
        : m_mr(mr ? mr : std::pmr::get_default_resource())
        , m_arena(m_mr) {
        if (sync_from_os) {
            refresh();
        }
    }

    std::string_view EnvManager::intern_value(std::string_view val) const {
        auto& stored = m_arena.emplace_back(val.data(), val.size());
        return std::string_view(stored.data(), stored.size());
    }

    void EnvManager::refresh() {
#if !defined(_WIN32)
        if (environ == nullptr) return;
        for (char** p = environ; *p != nullptr; ++p) {
            const std::string_view entry(*p);
            const std::size_t eq = entry.find('=');
            if (eq == std::string_view::npos || eq == 0) continue;
            const std::string_view key = entry.substr(0, eq);
            const std::string_view val = entry.substr(eq + 1);
            m_entries[std::string(key)] = intern_value(val);
        }
#endif
    }

    void EnvManager::clear_local() noexcept {
        m_entries.clear();
        m_arena.clear();
    }

    std::optional<ArgValue> EnvManager::operator[](std::string_view key) const {
        if (!is_valid_env_key(key)) {
            return std::nullopt;
        }
        const std::string k(key);
        if (auto it = m_entries.find(k); it != m_entries.end()) {
            return ArgValue(it->second);
        }
        if (m_os_fallback) {
            if (const char* raw = std::getenv(k.c_str()); raw != nullptr) {
                return ArgValue(intern_value(std::string_view(raw)));
            }
        }
        return std::nullopt;
    }

    bool EnvManager::set(
        std::string_view key,
        std::string_view value,
        bool overwrite,
        bool sync_os,
        Reporter rep
    ) {
        if (!is_valid_env_key(key)) {
            rep.report(ErrorEnv::InvalidKey, "EnvManager::set: invalid env key '{}'", key);
            return false;
        }
        std::string k(key);
        if (!overwrite && m_entries.contains(k)) {
            return true;
        }
        if (sync_os) {
            std::string v(value);
#if defined(_WIN32)
            if (!overwrite && std::getenv(k.c_str()) != nullptr) {
                return true;
            }
            if (_putenv_s(k.c_str(), v.c_str()) != 0) {
                rep.report(ErrorEnv::SystemFailed, "EnvManager::set: _putenv_s failed for '{}'", key);
                return false;
            }
#else
            if (::setenv(k.c_str(), v.c_str(), overwrite ? 1 : 0) != 0) {
                rep.report(ErrorEnv::SystemFailed, "EnvManager::set: setenv failed for '{}'", key);
                return false;
            }
#endif
        }
        m_entries[std::move(k)] = intern_value(value);
        return true;
    }

    bool EnvManager::unset(std::string_view key, bool sync_os, Reporter rep) {
        if (!is_valid_env_key(key)) {
            rep.report(ErrorEnv::InvalidKey, "EnvManager::unset: invalid env key '{}'", key);
            return false;
        }
        std::string k(key);
        m_entries.erase(k);
        if (sync_os) {
#if defined(_WIN32)
            if (_putenv_s(k.c_str(), "") != 0) {
                rep.report(ErrorEnv::SystemFailed, "EnvManager::unset: _putenv_s failed for '{}'", key);
                return false;
            }
#else
            if (::unsetenv(k.c_str()) != 0) {
                rep.report(ErrorEnv::SystemFailed, "EnvManager::unset: unsetenv failed for '{}'", key);
                return false;
            }
#endif
        }
        return true;
    }

    bool EnvManager::load_dotenv(
        IOContext& io,
        bool overwrite,
        bool sync_os,
        Reporter rep
    ) {
        if (!io.is_open()) {
            rep.report(ErrorIO::NotOpen, "EnvManager::load_dotenv: IOContext is not open");
            return false;
        }
        auto text = io.get_text(rep, m_mr);
        if (!text.has_value()) {
            return false;
        }
        return load_dotenv_text(std::string_view(*text), overwrite, sync_os, rep);
    }

    bool EnvManager::load_dotenv_text(
        std::string_view text,
        bool overwrite,
        bool sync_os,
        Reporter rep
    ) {
        bool all_ok = true;
        std::size_t pos = 0;
        std::size_t line_no = 0;
        while (pos <= text.size()) {
            ++line_no;
            const std::size_t nl = text.find('\n', pos);
            std::string_view line = (nl == std::string_view::npos)
                ? text.substr(pos)
                : text.substr(pos, nl - pos);
            line = trim_ws(line);

            if (!line.empty() && line.front() != '#') {
                if (line.starts_with("export ") || line.starts_with("export\t")) {
                    line.remove_prefix(6);
                    line = trim_ws(line);
                }
                const std::size_t eq = line.find('=');
                if (eq == std::string_view::npos || eq == 0) {
                    rep.report(ErrorEnv::DotEnvParseError,
                        "EnvManager::load_dotenv: malformed line {} '{}'", line_no, line);
                    all_ok = false;
                } else {
                    std::string_view key = trim_ws(line.substr(0, eq));
                    std::string_view raw_val = trim_ws(line.substr(eq + 1));
                    std::string parsed_val;

                    if (raw_val.size() >= 2 && raw_val.front() == '"' && raw_val.back() == '"') {
                        std::string_view inner = raw_val.substr(1, raw_val.size() - 2);
                        parsed_val.reserve(inner.size());
                        for (std::size_t i = 0; i < inner.size(); ++i) {
                            if (inner[i] == '\\' && i + 1 < inner.size()) {
                                const char next = inner[++i];
                                switch (next) {
                                case 'n':  parsed_val.push_back('\n'); break;
                                case 'r':  parsed_val.push_back('\r'); break;
                                case 't':  parsed_val.push_back('\t'); break;
                                case '"':  parsed_val.push_back('"');  break;
                                case '\\': parsed_val.push_back('\\'); break;
                                default:   parsed_val.push_back(next); break;
                                }
                            } else {
                                parsed_val.push_back(inner[i]);
                            }
                        }
                    } else if (raw_val.size() >= 2 && raw_val.front() == '\'' && raw_val.back() == '\'') {
                        parsed_val.assign(raw_val.substr(1, raw_val.size() - 2));
                    } else {
                        // 非引号值剥离行内注释（空格 + #）
                        for (std::size_t i = 0; i < raw_val.size(); ++i) {
                            if (raw_val[i] == '#' && i > 0 && (raw_val[i - 1] == ' ' || raw_val[i - 1] == '\t')) {
                                raw_val = trim_ws(raw_val.substr(0, i));
                                break;
                            }
                        }
                        parsed_val.assign(raw_val);
                    }

                    if (!set(key, parsed_val, overwrite, sync_os, rep)) {
                        all_ok = false;
                    }
                }
            }

            if (nl == std::string_view::npos) break;
            pos = nl + 1;
        }
        return all_ok;
    }

} // namespace alib0::extra

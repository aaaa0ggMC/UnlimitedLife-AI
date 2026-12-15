#include <alib0/log/targets.h>

#include <cerrno>
#include <cstdio>
#include <ctime>
#include <format>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

namespace alib0 {

    namespace {
        inline bool is_stream_tty(FILE* stream) noexcept {
            if (stream == nullptr) {
                return false;
            }
#if defined(_WIN32)
            return _isatty(_fileno(stream)) != 0;
#else
            return isatty(fileno(stream)) != 0;
#endif
        }

        inline std::size_t fwrite_fast(const void* data, std::size_t size, FILE* stream) noexcept {
#if defined(_WIN32)
            return _fwrite_nolock(data, 1, size, stream);
#elif defined(__linux__) && !defined(__ANDROID__)
            return fwrite_unlocked(data, 1, size, stream);
#else
            return std::fwrite(data, 1, size, stream);
#endif
        }

        inline void fflush_fast(FILE* stream) noexcept {
#if defined(_WIN32)
            _fflush_nolock(stream);
#elif defined(__linux__) && !defined(__ANDROID__)
            fflush_unlocked(stream);
#else
            std::fflush(stream);
#endif
        }

        inline void rotate_monotonic_now(std::timespec& ts) noexcept {
#if defined(__linux__) && defined(CLOCK_MONOTONIC_COARSE)
            clock_gettime(CLOCK_MONOTONIC_COARSE, &ts);
#elif defined(__linux__) && defined(CLOCK_MONOTONIC)
            clock_gettime(CLOCK_MONOTONIC, &ts);
#else
            const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()
            ).count();
            ts.tv_sec = static_cast<std::time_t>(ns / 1'000'000'000LL);
            ts.tv_nsec = static_cast<long>(ns % 1'000'000'000LL);
#endif
        }

        constexpr std::string_view kAnsiReset = "\033[0m";

        inline void append_sgr_from_payload(std::uint64_t payload, std::string& out) {
            if (payload == 0ULL) {
                out.append(kAnsiReset);
                return;
            }
            const std::uint8_t fg = static_cast<std::uint8_t>(payload & 0xFFULL);
            const std::uint8_t bg = static_cast<std::uint8_t>((payload >> 8) & 0xFFULL);
            const std::uint16_t st = static_cast<std::uint16_t>((payload >> 16) & 0xFFFFULL);

            out.append("\033[");
            bool first = true;
            const auto push_code = [&](int code) {
                if (!first) {
                    out.push_back(';');
                }
                first = false;
                char buf[16];
                auto res = std::to_chars(buf, buf + sizeof(buf), code);
                out.append(buf, static_cast<std::size_t>(res.ptr - buf));
            };

            if (st & static_cast<std::uint16_t>(lot::Style::Bold))      push_code(1);
            if (st & static_cast<std::uint16_t>(lot::Style::Dim))       push_code(2);
            if (st & static_cast<std::uint16_t>(lot::Style::Italic))    push_code(3);
            if (st & static_cast<std::uint16_t>(lot::Style::Underline)) push_code(4);
            if (st & static_cast<std::uint16_t>(lot::Style::Blink))     push_code(5);
            if (st & static_cast<std::uint16_t>(lot::Style::Reverse))   push_code(7);
            if (st & static_cast<std::uint16_t>(lot::Style::Hidden))    push_code(8);
            if (st & static_cast<std::uint16_t>(lot::Style::Strike))    push_code(9);
            if (fg != 0u) push_code(static_cast<int>(fg));
            if (bg != 0u) push_code(static_cast<int>(bg));
            if (first) {
                out.push_back('0');
            }
            out.push_back('m');
        }
    }

    // ==================== ConsoleTarget ====================

    std::mutex ConsoleTarget::s_console_mutex;

    std::string_view ConsoleConfig::default_level_color(int level) noexcept {
        switch (static_cast<LogLevel>(level)) {
        case LogLevel::Trace:    return "\033[90m";
        case LogLevel::Debug:    return "\033[36m";
        case LogLevel::Info:     return "\033[32m";
        case LogLevel::Warn:     return "\033[33m";
        case LogLevel::Error:    return "\033[31m";
        case LogLevel::Critical: return "\033[1;91m";
        default:                 return "";
        }
    }

    ConsoleTarget::ConsoleTarget(ConsoleConfig config)
        : cfg(config) {
        if (cfg.stream == nullptr) {
            cfg.stream = stdout;
        }
        support_color = cfg.force_color || (cfg.enable_color && is_stream_tty(cfg.stream));
    }

    ConsoleTarget::ConsoleTarget(FILE* target_stream)
        : ConsoleTarget(ConsoleConfig { .stream = target_stream ? target_stream : stdout }) {}

    void ConsoleTarget::write(LogRecord& record) {
        const std::string_view text = record.gen_composed();
        const std::string_view level_col =
            (support_color && cfg.level_color != nullptr) ? cfg.level_color(record.level) : std::string_view{};

        // 快路径：无内联标签或终端不支持颜色时，零拷贝直出
        if (record.tags.empty() || !support_color || !cfg.enable_inline_tags) {
            std::lock_guard<std::mutex> lock(s_console_mutex);
            if (!level_col.empty()) {
                fwrite_fast(level_col.data(), level_col.size(), cfg.stream);
                fwrite_fast(text.data(), text.size(), cfg.stream);
                fwrite_fast(kAnsiReset.data(), kAnsiReset.size(), cfg.stream);
            } else {
                fwrite_fast(text.data(), text.size(), cfg.stream);
            }
            return;
        }

        // 内联标签路径：仅解析匹配 cfg.color_tag_category 的 LogCustomTag 并翻译为 ANSI SGR
        static thread_local std::string s_rendered;
        s_rendered.clear();
        s_rendered.reserve(text.size() + record.tags.size() * 10 + 16);

        const std::size_t body_off = std::min(record.body_offset_in_composed, text.size());
        const std::size_t body_len = std::min(record.body.size(), text.size() - body_off);
        const std::string_view prefix = text.substr(0, body_off);
        const std::string_view body = text.substr(body_off, body_len);
        const std::string_view suffix = text.substr(body_off + body_len);

        if (!level_col.empty()) {
            s_rendered.append(level_col);
        }
        s_rendered.append(prefix);

        std::size_t cursor = 0;
        bool active_inline = false;
        for (const auto& tag : record.tags) {
            if (!tag.valid() || tag.category != cfg.color_tag_category) {
                continue;
            }
            const std::size_t pos = std::min<std::size_t>(tag.get_pos(), body.size());
            if (pos > cursor) {
                s_rendered.append(body.data() + cursor, pos - cursor);
                cursor = pos;
            }
            if (tag.payload == 0ULL) {
                s_rendered.append(kAnsiReset);
                if (!level_col.empty()) {
                    s_rendered.append(level_col);
                }
                active_inline = false;
            } else {
                append_sgr_from_payload(tag.payload, s_rendered);
                active_inline = true;
            }
        }
        if (cursor < body.size()) {
            s_rendered.append(body.data() + cursor, body.size() - cursor);
        }
        if (active_inline) {
            s_rendered.append(kAnsiReset);
            if (!level_col.empty()) {
                s_rendered.append(level_col);
            }
        }
        s_rendered.append(suffix);
        if (!level_col.empty()) {
            s_rendered.append(kAnsiReset);
        }

        std::lock_guard<std::mutex> lock(s_console_mutex);
        fwrite_fast(s_rendered.data(), s_rendered.size(), cfg.stream);
    }

    void ConsoleTarget::flush() {
        std::lock_guard<std::mutex> lock(s_console_mutex);
        fflush_fast(cfg.stream);
    }

    // ==================== FileTarget ====================

    FileTarget::FileTarget(std::string_view path, bool append, Reporter rep)
        : m_reporter(rep) {
        open(path, append, rep);
    }

    FileTarget::FileTarget(FILE* borrowed_stream) noexcept
        : m_file(borrowed_stream)
        , m_owns_file(false) {}

    FileTarget::~FileTarget() {
        close();
    }

    bool FileTarget::open(std::string_view path, bool append, Reporter rep) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_reporter = rep;
        if (m_file != nullptr) {
            if (m_owns_file) {
                std::fflush(m_file);
                std::fclose(m_file);
            }
            m_file = nullptr;
        }
        m_owns_file = true;
        m_path.assign(path);
        m_file = std::fopen(m_path.c_str(), append ? "ab" : "wb");
        if (m_file == nullptr) {
            const int err_no = errno;
            rep.report(
                ErrorLog::FileOpenFailed,
                "Failed to open log file '{}': {}",
                m_path,
                internal::errno_to_string(err_no)
            );
            return false;
        }
        return true;
    }

    void FileTarget::write(LogRecord& record) {
        const std::string_view text = record.gen_composed();
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_file == nullptr) {
            return;
        }
        const std::size_t written = fwrite_fast(text.data(), text.size(), m_file);
        if (written != text.size()) {
            const int err_no = errno;
            m_reporter.report(
                ErrorLog::FileWriteFailed,
                "Failed to write log file '{}': {}",
                m_path,
                internal::errno_to_string(err_no)
            );
        }
    }

    void FileTarget::flush() {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_file != nullptr) {
            fflush_fast(m_file);
        }
    }

    void FileTarget::close() {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_file != nullptr) {
            fflush_fast(m_file);
            if (m_owns_file) {
                std::fclose(m_file);
            }
            m_file = nullptr;
        }
    }

    // ==================== RotateFileTarget ====================

    RotateFileTarget::RotateFileTarget(RotateFileConfig config, Reporter rep)
        : m_config(std::move(config))
        , m_reporter(rep) {
        std::lock_guard<std::mutex> lock(m_mutex);
        open_next_unlocked(m_reporter);
    }

    RotateFileTarget::~RotateFileTarget() {
        close();
    }

    void RotateFileTarget::close_unlocked() noexcept {
        if (m_file != nullptr) {
            fflush_fast(m_file);
            std::fclose(m_file);
            m_file = nullptr;
            m_bytes_written = 0;
        }
    }

    bool RotateFileTarget::should_rotate_unlocked() noexcept {
        if (m_file == nullptr) {
            return true;
        }
        if (m_config.rotate_size > 0 && m_bytes_written >= m_config.rotate_size) {
            return true;
        }
        if (m_config.rotate_time_ms > 0) {
            std::timespec now {};
            rotate_monotonic_now(now);
            if (m_last_rotate_ts.tv_nsec < 0) {
                m_last_rotate_ts = now;
                return false;
            }
            const std::int64_t elapsed_ms =
                static_cast<std::int64_t>(now.tv_sec - m_last_rotate_ts.tv_sec) * 1000 +
                static_cast<std::int64_t>(now.tv_nsec - m_last_rotate_ts.tv_nsec) / 1'000'000;
            if (elapsed_ms >= m_config.rotate_time_ms) {
                return true;
            }
        }
        return false;
    }

    bool RotateFileTarget::open_next_unlocked(Reporter& rep) {
        close_unlocked();

        std::string next_path;
        const std::time_t cur_time = std::time(nullptr);
        try {
            std::format_to(
                std::back_inserter(next_path),
                std::dynamic_format(m_config.filepath_fmt),
                cur_time,
                m_rotate_index
            );
        } catch (const std::exception& ex) {
            rep.report_exception(ErrorLog::FormatFailed, ex);
            return false;
        }

        m_current_path = std::move(next_path);
        m_file = std::fopen(m_current_path.c_str(), m_config.append ? "ab" : "wb");
        if (m_file == nullptr) {
            const int err_no = errno;
            rep.report(
                ErrorLog::FileOpenFailed,
                "Failed to open rotate log file '{}': {}",
                m_current_path,
                internal::errno_to_string(err_no)
            );
            return false;
        }

        rotate_monotonic_now(m_last_rotate_ts);
        ++m_rotate_index;
        m_bytes_written = 0;
        return true;
    }

    std::string RotateFileTarget::current_filepath() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_current_path;
    }

    std::uint64_t RotateFileTarget::rotate_count() const noexcept {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_rotate_index;
    }

    std::uint64_t RotateFileTarget::bytes_written() const noexcept {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_bytes_written;
    }

    bool RotateFileTarget::is_open() const noexcept {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_file != nullptr;
    }

    bool RotateFileTarget::force_rotate(Reporter rep) {
        std::lock_guard<std::mutex> lock(m_mutex);
        return open_next_unlocked(rep);
    }

    void RotateFileTarget::write(LogRecord& record) {
        const std::string_view text = record.gen_composed();
        std::lock_guard<std::mutex> lock(m_mutex);
        if (should_rotate_unlocked()) {
            if (!open_next_unlocked(m_reporter)) {
                return;
            }
        }
        if (m_file == nullptr) {
            return;
        }
        const std::size_t written = fwrite_fast(text.data(), text.size(), m_file);
        m_bytes_written += written;
        if (written != text.size()) {
            const int err_no = errno;
            m_reporter.report(
                ErrorLog::FileWriteFailed,
                "Failed to write rotate log file '{}': {}",
                m_current_path,
                internal::errno_to_string(err_no)
            );
        }
    }

    void RotateFileTarget::flush() {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_file != nullptr) {
            fflush_fast(m_file);
        }
    }

    void RotateFileTarget::close() {
        std::lock_guard<std::mutex> lock(m_mutex);
        close_unlocked();
    }

}

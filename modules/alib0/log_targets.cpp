#include <alib0/log/prefab.h>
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
            if (st & static_cast<std::uint16_t>(lot::Style::BlinkFast)) push_code(6);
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

    // ==================== Prefab Global LogSystem ====================

    LogSystem& internal_log_system() {
        static LogSystem s_sys;
        static const bool s_init = [] {
            s_sys.add_mod<ConsoleTarget>("console");
            return true;
        }();
        (void)s_init;
        return s_sys;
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

    std::string_view ConsoleConfig::default_level_color_schema(const LogRecord& record) noexcept {
        return default_level_color(record.level);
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

    void ConsoleTarget::render_colored(std::string& out, const ConsoleConfig& cfg, LogRecord& record) {
        out.clear();
        if (out.capacity() < log_compose_str_reserve) {
            out.reserve(log_compose_str_reserve);
        }

        const auto append_colored_seg = [&](ConsoleConfig::ColorSchemaFn fn, std::string_view text) {
            const std::string_view col = fn ? fn(record) : std::string_view{};
            if (!col.empty()) out.append(col);
            out.append(text);
            if (!col.empty()) out.append(kAnsiReset);
        };

        if (!record.cfg.disable_extra_information) {
            if (record.cfg.gen_date) {
                out.push_back('[');
                append_colored_seg(cfg.date_color_schema, LogRecord::tls_date());
                out.push_back(']');
            }
            if (record.cfg.out_level && record.cfg.level_cast != nullptr) {
                out.push_back('[');
                append_colored_seg(cfg.level_color_schema, record.cfg.level_cast(record.level));
                out.push_back(']');
            }
            if (record.cfg.out_header && !record.header.empty()) {
                out.push_back('[');
                append_colored_seg(cfg.head_color_schema, record.header);
                out.push_back(']');
            }
            if (record.cfg.gen_time) {
                char buf[32];
                auto res = std::to_chars(buf, buf + sizeof(buf), record.timestamp_ms, std::chars_format::fixed, 2);
                const std::size_t n = static_cast<std::size_t>(res.ptr - buf);
                out.push_back('[');
                const std::string_view col = cfg.time_color_schema ? cfg.time_color_schema(record) : std::string_view{};
                if (!col.empty()) out.append(col);
                out.append(buf, n);
                out.append("ms");
                if (!col.empty()) out.append(kAnsiReset);
                out.push_back(']');
            }
            if (record.cfg.gen_thread_id) {
                char buf[32];
                auto res = std::to_chars(buf, buf + sizeof(buf), record.thread_id);
                const std::size_t n = static_cast<std::size_t>(res.ptr - buf);
                out.push_back('[');
                const std::string_view col = cfg.thread_id_color_schema ? cfg.thread_id_color_schema(record) : std::string_view{};
                if (!col.empty()) out.append(col);
                out.append("TID");
                out.append(buf, n);
                if (!col.empty()) out.append(kAnsiReset);
                out.push_back(']');
            }
            out.append(": ");
        }

        const std::string_view body_view = record.body;
        const std::string_view body_col = cfg.body_color_schema ? cfg.body_color_schema(record) : std::string_view{};
        if (!body_col.empty()) {
            out.append(body_col);
        }

        std::size_t last_pos = 0;
        std::uint64_t active_payload = 0;
        if (cfg.enable_inline_tags && !record.tags.empty()) {
            for (const auto& tag : record.tags) {
                if (!tag.valid() || tag.category != cfg.color_tag_category) {
                    continue;
                }
                const std::size_t cur_pos = std::min<std::size_t>(tag.get_pos(), body_view.size());
                if (cur_pos > last_pos) {
                    out.append(body_view.data() + last_pos, cur_pos - last_pos);
                    last_pos = cur_pos;
                }
                if (tag.payload != active_payload) {
                    if (tag.payload == 0ULL) {
                        out.append(kAnsiReset);
                        if (!body_col.empty()) {
                            out.append(body_col);
                        }
                    } else {
                        append_sgr_from_payload(tag.payload, out);
                    }
                    active_payload = tag.payload;
                }
            }
        }
        if (last_pos < body_view.size()) {
            out.append(body_view.data() + last_pos, body_view.size() - last_pos);
        }
        if (active_payload != 0ULL || !body_col.empty()) {
            out.append(kAnsiReset);
        }
        out.append(record.cfg.separator);
    }

    void ConsoleTarget::write(LogRecord& record) {
        if (cfg.stream == nullptr) return;

        if (!support_color) {
            const std::string_view text = record.gen_composed();
            std::lock_guard<std::mutex> lock(s_console_mutex);
            fwrite_fast(text.data(), text.size(), cfg.stream);
            return;
        }

        static thread_local std::string s_rendered;
        render_colored(s_rendered, cfg, record);
        std::lock_guard<std::mutex> lock(s_console_mutex);
        fwrite_fast(s_rendered.data(), s_rendered.size(), cfg.stream);
    }

    void ConsoleTarget::flush() {
        std::lock_guard<std::mutex> lock(s_console_mutex);
        fflush_fast(cfg.stream);
    }

    // ==================== ConsoleBufferTarget ====================

    ConsoleBufferTarget::ConsoleBufferTarget(ConsoleConfig config)
        : cfg(config)
        , support_color(config.force_color || config.enable_color) {}

    void ConsoleBufferTarget::write(LogRecord& record) {
        static thread_local std::string s_rendered;
        if (support_color) {
            ConsoleTarget::render_colored(s_rendered, cfg, record);
        } else {
            const std::string_view plain = record.gen_composed();
            s_rendered.assign(plain.data(), plain.size());
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        m_last = s_rendered;
    }

    std::string ConsoleBufferTarget::take() {
        std::lock_guard<std::mutex> lock(m_mutex);
        return std::exchange(m_last, std::string{});
    }

    std::string ConsoleBufferTarget::last() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_last;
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

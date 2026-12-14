#include <alib0/error.h>

#include <cstring>
#include <optional>

namespace alib0::internal {

    void append_full_error_message(
        std::string& appender,
        std::int64_t code,
        std::string_view message,
        std::source_location loc,
        const std::stacktrace& st
    ) {
        std::format_to(
            std::back_inserter(appender),
            error_fmt,
            code,
            message.empty() ? error_no_message : message,
            loc.function_name(),
            loc.file_name(),
            loc.line(),
            loc.column(),
            st
        );
    }

    std::string generate_full_error_message(
        std::int64_t code,
        std::string_view message,
        std::source_location loc,
        const std::stacktrace& st
    ) {
        return std::format(
            error_fmt,
            code,
            message.empty() ? error_no_message : message,
            loc.function_name(),
            loc.file_name(),
            loc.line(),
            loc.column(),
            st
        );
    }

    std::string errno_to_string(int err_no) {
        char buf[256] {};
#if defined(_WIN32)
        if (strerror_s(buf, sizeof(buf), err_no) == 0) {
            return std::string(buf);
        }
        return std::format("errno {}", err_no);
#elif defined(_GNU_SOURCE) && !defined(__APPLE__)
        const char* res = strerror_r(err_no, buf, sizeof(buf));
        return res ? std::string(res) : std::format("errno {}", err_no);
#else
        if (strerror_r(err_no, buf, sizeof(buf)) == 0) {
            return std::string(buf);
        }
        return std::format("errno {}", err_no);
#endif
    }

    void dispatch_unhosted(
        CodeWithLocation code,
        std::string_view message,
        bool critical,
        std::size_t wrappers,
        const ReporterConfig& config
    ) {
        auto condition = [critical](ReporterConfig::SeverityFlag flag) noexcept -> bool {
            if (critical) {
                return flag != ReporterConfig::Skip;
            }
            return flag == ReporterConfig::Always;
        };

        const bool do_output = condition(config.output);
        const bool do_abort = condition(config.abort);
        const bool do_exception = condition(config.exception);

        std::optional<std::stacktrace> st;
        if (do_output || do_exception) {
            st.emplace(std::stacktrace::current(error_st_skip + wrappers));
        }

        std::optional<std::string> full_output;
        auto gen_output = [&full_output, &code, message, &st]() -> std::string_view {
            if (!full_output.has_value()) {
                full_output.emplace(
                    generate_full_error_message(code.code, message, code.location, *st)
                );
            }
            return *full_output;
        };

        if (do_output && config.output_target != nullptr) [[likely]] {
            std::fputs(gen_output().data(), config.output_target);
        }

        if (do_abort) [[unlikely]] {
            std::abort();
        }

        if (do_exception) {
            gen_output();
            throw ErrorException(code, std::move(*full_output));
        }
    }

}

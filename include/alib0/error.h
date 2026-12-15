#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <format>
#include <iterator>
#include <ranges>
#include <source_location>
#include <stacktrace>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#ifndef ALIB0_REPORT_OUTPUT_MODE
#define ALIB0_REPORT_OUTPUT_MODE alib0::Reporter::Config::Always
#endif

namespace alib0 {
    /// 默认错误预分配槽位数（Error 通常由调用方长期复用）
    constexpr std::size_t error_reserve_size = 256;
    /// 约定 0 表示成功
    constexpr std::int64_t error_success = 0;
    /// 格式化失败时的兜底文案
    constexpr std::string_view error_failed_format_message = "[!FORMAT FAILED!]";
    /// 错误无附加消息时的展示占位
    constexpr std::string_view error_no_message = "<no message>";
    /// 无宿主上报时的默认输出模板
    constexpr std::string_view error_fmt =
        "===========================\n"
        "Code       : {}\n"
        "Message    : {}\n"
        "Location   : {} at {}:{}:{}\n"
        "StackTrace :\n{}"
        "===========================\n";
    /// 默认跳过内部栈帧层数（dispatch_unhosted + report）
    constexpr std::size_t error_st_skip = 2;

    /// 错误码 + 调用点源码位置（支持整数与枚举隐式构造）
    struct CodeWithLocation {
        std::int64_t code;
        std::source_location location;

        inline CodeWithLocation(
            std::int64_t c = error_success,
            std::source_location loc = std::source_location::current()
        ) noexcept : code(c), location(loc) {}

        template<class E>
            requires std::is_enum_v<E>
        inline CodeWithLocation(
            E e,
            std::source_location loc = std::source_location::current()
        ) noexcept : code(static_cast<std::int64_t>(e)), location(loc) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            return std::move(ctx)
                << "[Code " << code << " at "
                << location.file_name() << ':' << location.line() << ']';
        }
    };

    struct ErrorRecord {
        std::int64_t code;
        std::string_view message;
        std::source_location location;
        bool critical = false;

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            return std::move(ctx)
                << "|Code       : " << code << '\n'
                << "|Message    : " << (message.empty() ? error_no_message : message) << '\n'
                << "|Location   : " << location.function_name()
                << " at " << location.file_name()
                << ':' << location.line()
                << ':' << location.column() << '\n';
        }
    };

    struct Reporter;

    /// Reporter 配置（独立结构体以便实现文件使用，同时在 Reporter 内提供别名）
    struct ReporterConfig {
        enum SeverityFlag : std::uint8_t {
            Skip,
            IfCritical,
            Always
        };

        SeverityFlag abort;
        SeverityFlag exception;
        SeverityFlag output;
        FILE* output_target;
    };

    namespace internal {
        void append_full_error_message(
            std::string& appender,
            std::int64_t code,
            std::string_view message,
            std::source_location loc,
            const std::stacktrace& st
        );

        std::string generate_full_error_message(
            std::int64_t code,
            std::string_view message,
            std::source_location loc,
            const std::stacktrace& st
        );

        std::string errno_to_string(int err_no);

        void dispatch_unhosted(
            CodeWithLocation code,
            std::string_view message,
            bool critical,
            std::size_t wrappers,
            const ReporterConfig& config
        );
    }

    struct ErrorException : public std::runtime_error {
    public:
        std::int64_t code;
        std::source_location location;

        inline ErrorException(
            std::int64_t code,
            std::string_view message,
            std::source_location location
        ) : std::runtime_error(
            internal::generate_full_error_message(
                code, message, location, std::stacktrace::current(1)
            )
        ), code(code), location(location) {}

    private:
        inline ErrorException(
            CodeWithLocation c,
            std::string full_message
        ) : std::runtime_error(std::move(full_message))
          , code(c.code)
          , location(c.location) {}

        friend struct Reporter;
        friend void internal::dispatch_unhosted(
            CodeWithLocation,
            std::string_view,
            bool,
            std::size_t,
            const ReporterConfig&
        );
    };

    /// 错误累积容器（只复用不收缩消息槽，避免反复堆分配）
    struct Error {
        Error(const Error&) = delete("alib0::Error does not support copy construction");
        Error& operator=(const Error&) = delete("alib0::Error does not support copy assignment");

        inline Error(Error&& e) noexcept(false) {
            *this = std::move(e);
        }

        inline Error& operator=(Error&& e) noexcept(false) {
            if (this == &e) {
                return *this;
            }
            records = std::move(e.records);
            record_messages = std::move(e.record_messages);
            valid_message_count = e.valid_message_count;
            e.valid_message_count = 0;
            criticals = std::move(e.criticals);
            return *this;
        }

        std::vector<ErrorRecord> records;
        /// 使用 deque 保证 std::string 地址稳定，records 中 string_view 不会因扩容失效
        std::deque<std::string> record_messages;
        std::size_t valid_message_count = 0;
        std::vector<std::size_t> criticals;

        inline explicit Error(std::size_t reserve_size = error_reserve_size) {
            records.reserve(reserve_size);
        }

        [[nodiscard]] inline std::size_t size() const noexcept { return records.size(); }
        [[nodiscard]] inline std::size_t critical_size() const noexcept { return criticals.size(); }
        [[nodiscard]] inline bool empty() const noexcept { return records.empty(); }
        [[nodiscard]] inline bool has_error() const noexcept { return !records.empty(); }
        [[nodiscard]] inline bool has_critical() const noexcept { return !criticals.empty(); }
        [[nodiscard]] inline explicit operator bool() const noexcept { return !records.empty(); }

        [[nodiscard]] inline ErrorRecord& operator[](std::size_t idx) noexcept { return records[idx]; }
        [[nodiscard]] inline const ErrorRecord& operator[](std::size_t idx) const noexcept { return records[idx]; }
        [[nodiscard]] inline ErrorRecord& front() noexcept { return records.front(); }
        [[nodiscard]] inline const ErrorRecord& front() const noexcept { return records.front(); }
        [[nodiscard]] inline ErrorRecord& back() noexcept { return records.back(); }
        [[nodiscard]] inline const ErrorRecord& back() const noexcept { return records.back(); }

        inline auto begin() noexcept { return records.begin(); }
        inline auto begin() const noexcept { return records.begin(); }
        inline auto cbegin() const noexcept { return records.cbegin(); }
        inline auto end() noexcept { return records.end(); }
        inline auto end() const noexcept { return records.end(); }
        inline auto cend() const noexcept { return records.cend(); }

        inline auto critical_records() noexcept {
            return criticals | std::views::transform(
                [this](std::size_t index) -> ErrorRecord& {
                    return records[index];
                }
            );
        }

        inline auto critical_records() const noexcept {
            return criticals | std::views::transform(
                [this](std::size_t index) -> const ErrorRecord& {
                    return records[index];
                }
            );
        }

        /// 清空错误记录，保留 record_messages 已分配的内存以便复用
        inline void clear() noexcept {
            records.clear();
            criticals.clear();
            valid_message_count = 0;
        }

        /// 显式释放所有缓存的消息内存
        inline void shrink_to_fit() {
            records.shrink_to_fit();
            criticals.shrink_to_fit();
            record_messages.resize(valid_message_count);
            record_messages.shrink_to_fit();
        }

        inline ErrorRecord& new_record(
            std::int64_t code,
            std::source_location loc,
            bool critical = false
        ) {
            if (critical) [[unlikely]] {
                criticals.emplace_back(records.size());
            }
            return records.emplace_back(ErrorRecord {
                .code = code,
                .message = "",
                .location = loc,
                .critical = critical
            });
        }

        inline std::string& next_message_slot() {
            if (valid_message_count >= record_messages.size()) [[unlikely]] {
                record_messages.emplace_back();
            }
            std::string& target = record_messages[valid_message_count++];
            target.clear();
            return target;
        }

        inline std::string_view store_message(std::string_view msg) {
            if (msg.empty()) {
                return "";
            }
            std::string& target = next_message_slot();
            target.assign(msg);
            return target;
        }

        template<class... Args>
        inline std::string_view format_message(
            std::format_string<Args...> fmt,
            Args&&... args
        ) {
            std::string& target = next_message_slot();
            try {
                std::format_to(
                    std::back_inserter(target),
                    fmt,
                    std::forward<Args>(args)...
                );
            } catch (...) {
                target = error_failed_format_message;
            }
            return target;
        }

        template<class... Args>
        inline std::string_view format_dynamic_message(
            std::string_view fmt,
            Args&&... args
        ) {
            std::string& target = next_message_slot();
            try {
                std::format_to(
                    std::back_inserter(target),
                    std::dynamic_format(fmt),
                    std::forward<Args>(args)...
                );
            } catch (...) {
                target = error_failed_format_message;
            }
            return target;
        }

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            if (!has_error()) {
                return std::move(ctx);
            }
            for (std::size_t i = 0; i < records.size(); ++i) {
                const auto& rec = records[i];
                std::move(ctx)
                    << (rec.critical ? '@' : '#') << i << '\n'
                    << rec;
            }
            return std::move(ctx);
        }
    };

    /// 轻量错误上报器：有宿主 Error 时直接写入宿主；无宿主时按 Config 决定输出 / abort / 抛异常
    struct Reporter {
        using Config = ReporterConfig;

        Error* error;
        Config config;

        inline static Config default_config() noexcept {
            return Config {
                .abort = Config::Skip,
                .exception = Config::IfCritical,
                .output = ALIB0_REPORT_OUTPUT_MODE,
                .output_target = stderr
            };
        }

        /// 静默 Reporter（不输出、不抛异常、不 abort，适用于允许缺失的探测/析构路径）
        inline static Reporter silent() noexcept {
            return Reporter(Config {
                .abort = Config::Skip,
                .exception = Config::Skip,
                .output = Config::Skip,
                .output_target = nullptr
            });
        }

        inline Reporter(Error& err, Config cfg = default_config()) noexcept
            : error(&err), config(cfg) {}

        inline Reporter(Config cfg = default_config()) noexcept
            : error(nullptr), config(cfg) {}

        Reporter(Error&&) = delete("Rvalue alib0::Error is not allowed in Reporter");
        Reporter(const Error&) = delete("Const lvalue alib0::Error is not allowed in Reporter");

        [[nodiscard]] inline bool has_host() const noexcept {
            return error != nullptr;
        }

        template<bool critical = false>
        [[nodiscard]] inline bool will_handle() const noexcept {
            if (error != nullptr) {
                return true;
            }
            auto active = [](Config::SeverityFlag flag) noexcept -> bool {
                if constexpr (critical) {
                    return flag != Config::Skip;
                } else {
                    return flag == Config::Always;
                }
            };
            return active(config.output) || active(config.abort) || active(config.exception);
        }

        /// 仅上报错误码（零格式化开销）
        template<bool critical = false, std::size_t wrappers = 0>
        inline void report(CodeWithLocation code) {
            if (error != nullptr) {
                error->new_record(code.code, code.location, critical);
                return;
            }
            if (!will_handle<critical>()) {
                return;
            }
            internal::dispatch_unhosted(code, "", critical, wrappers, config);
        }

        /// 上报纯文本消息（零 std::format 开销）
        template<bool critical = false, std::size_t wrappers = 0>
        inline void report(CodeWithLocation code, std::string_view message) {
            if (error != nullptr) {
                ErrorRecord& record = error->new_record(code.code, code.location, critical);
                record.message = error->store_message(message);
                return;
            }
            if (!will_handle<critical>()) {
                return;
            }
            internal::dispatch_unhosted(code, message, critical, wrappers, config);
        }

        /// 编译期格式检查上报（至少 1 个格式化参数）
        template<bool critical = false, std::size_t wrappers = 0, class Arg0, class... Args>
        inline void report(
            CodeWithLocation code,
            std::format_string<Arg0, Args...> fmt,
            Arg0&& arg0,
            Args&&... args
        ) {
            if (error != nullptr) {
                ErrorRecord& record = error->new_record(code.code, code.location, critical);
                record.message = error->format_message(
                    fmt, std::forward<Arg0>(arg0), std::forward<Args>(args)...
                );
                return;
            }
            if (!will_handle<critical>()) {
                return;
            }
            std::string message;
            try {
                message = std::format(
                    fmt, std::forward<Arg0>(arg0), std::forward<Args>(args)...
                );
            } catch (...) {
                message = error_failed_format_message;
            }
            internal::dispatch_unhosted(code, message, critical, wrappers, config);
        }

        /// 运行期动态格式串上报（通过 std::dynamic_format + 异常截获安全传递格式错误）
        template<bool critical = false, std::size_t wrappers = 0, class... Args>
        inline void report_dynamic(
            CodeWithLocation code,
            std::string_view fmt,
            Args&&... args
        ) {
            if (error != nullptr) {
                ErrorRecord& record = error->new_record(code.code, code.location, critical);
                record.message = error->format_dynamic_message(
                    fmt, std::forward<Args>(args)...
                );
                return;
            }
            if (!will_handle<critical>()) {
                return;
            }
            std::string message;
            try {
                message = std::format(
                    std::dynamic_format(fmt), std::forward<Args>(args)...
                );
            } catch (...) {
                message = error_failed_format_message;
            }
            internal::dispatch_unhosted(code, message, critical, wrappers, config);
        }

        /// 将标准库或第三方异常转为 alib0 报错
        template<bool critical = false, std::size_t wrappers = 0>
        inline void report_exception(
            CodeWithLocation code,
            const std::exception& ex
        ) {
            const char* what = ex.what();
            report<critical, wrappers + 1>(code, what ? std::string_view(what) : error_no_message);
        }

        /// 上报系统 errno（线程安全）
        template<bool critical = false, std::size_t wrappers = 0>
        inline void report_errno(
            int err_no = errno,
            std::source_location loc = std::source_location::current()
        ) {
            CodeWithLocation c(err_no, loc);
            if (err_no == EAGAIN) {
                report<critical, wrappers + 1>(c);
                return;
            }
            report<critical, wrappers + 1>(c, internal::errno_to_string(err_no));
        }
    };
}

template<>
struct std::formatter<alib0::CodeWithLocation, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) {
        return ctx.begin();
    }

    template<class FmtContext>
    typename FmtContext::iterator format(const alib0::CodeWithLocation& c, FmtContext& ctx) const {
        return std::format_to(
            ctx.out(),
            "[Code {} at {}:{}]",
            c.code,
            c.location.file_name(),
            c.location.line()
        );
    }
};

template<>
struct std::formatter<alib0::ErrorRecord, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) {
        return ctx.begin();
    }

    template<class FmtContext>
    typename FmtContext::iterator format(const alib0::ErrorRecord& rec, FmtContext& ctx) const {
        return std::format_to(
            ctx.out(),
            "|Code       : {}\n"
            "|Message    : {}\n"
            "|Location   : {} at {}:{}:{}\n",
            rec.code,
            rec.message.empty() ? alib0::error_no_message : rec.message,
            rec.location.function_name(),
            rec.location.file_name(),
            rec.location.line(),
            rec.location.column()
        );
    }
};

template<>
struct std::formatter<alib0::Error, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) {
        return ctx.begin();
    }

    template<class FmtContext>
    typename FmtContext::iterator format(const alib0::Error& error, FmtContext& ctx) const {
        auto out = ctx.out();
        if (!error.has_error()) {
            return out;
        }
        for (std::size_t i = 0; i < error.size(); ++i) {
            const auto& rec = error[i];
            out = std::format_to(
                out,
                "{}{}\n"
                "|Code       : {}\n"
                "|Message    : {}\n"
                "|Location   : {} at {}:{}:{}\n",
                rec.critical ? "@" : "#",
                i,
                rec.code,
                rec.message.empty() ? alib0::error_no_message : rec.message,
                rec.location.function_name(),
                rec.location.file_name(),
                rec.location.line(),
                rec.location.column()
            );
        }
        return out;
    }
};

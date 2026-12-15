#pragma once

#include <cstdint>
#include <string_view>
#include <utility>

namespace alib0 {

    /// 日志自定义内联标签（16 字节对齐，pos 为 1-based 偏移，0 表示无效；语义完全由 Target 解释）
    struct LogCustomTag {
        std::uint64_t pos { 0 };
        std::uint64_t category : 16 { 0 };
        std::uint64_t payload  : 48 { 0 };

        inline constexpr void set_pos(std::uint64_t p) noexcept { pos = p + 1; }
        [[nodiscard]] inline constexpr std::uint64_t get_pos() const noexcept { return pos > 0 ? (pos - 1) : 0; }
        [[nodiscard]] inline constexpr bool valid() const noexcept { return pos != 0; }

        [[nodiscard]] constexpr bool operator==(const LogCustomTag& other) const noexcept {
            return pos == other.pos && category == other.category && payload == other.payload;
        }
    };

    /// 流式日志标签操纵子（可流式写入 StreamedContext 或 Table::Cell 等任意支持 tags 的上下文）
    struct log_tag {
        std::uint16_t category { 0 };
        std::uint64_t payload { 0 };

        constexpr log_tag() noexcept = default;
        constexpr log_tag(std::uint16_t cat, std::uint64_t pay) noexcept
            : category(cat)
            , payload(pay & ((1ULL << 48) - 1ULL)) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            if constexpr (requires { ctx.tags; ctx.cache_str; }) {
                LogCustomTag t {};
                t.category = category;
                t.payload = payload;
                t.set_pos(ctx.cache_str.size());
                ctx.tags.push_back(t);
            }
            return std::move(ctx);
        }
    };

    /// 日志模块错误码（以 ErrorXX 命名便于补全，配合 alib0::Error / alib0::Reporter 使用）
    enum class ErrorLog : std::int64_t {
        Ok = 0,
        ModLocked = 1001,
        ModDuplicate = 1002,
        ModCapacityExceeded = 1003,
        ModNotFound = 1004,
        FormatFailed = 1005,
        FileOpenFailed = 1006,
        FileWriteFailed = 1007,
        RegexCompileFailed = 1008,
        ContextAlreadyUsed = 1009
    };

    /// 默认日志级别
    enum class LogLevel : int {
        Trace = 0,
        Debug = 1,
        Info = 2,
        Warn = 3,
        Error = 4,
        Critical = 5,
        Off = 6
    };

    [[nodiscard]] inline constexpr std::string_view log_level_name(int level) noexcept {
        switch (static_cast<LogLevel>(level)) {
        case LogLevel::Trace:    return "TRACE";
        case LogLevel::Debug:    return "DEBUG";
        case LogLevel::Info:     return "INFO";
        case LogLevel::Warn:     return "WARN";
        case LogLevel::Error:    return "ERROR";
        case LogLevel::Critical: return "CRIT";
        case LogLevel::Off:      return "OFF";
        default:                 return "UNKNOWN";
        }
    }

    [[nodiscard]] inline constexpr std::string_view log_level_name(LogLevel level) noexcept {
        return log_level_name(static_cast<int>(level));
    }

    /// 单条日志消息的格式控制
    struct LogMsgConfig {
        using LevelCastFn = std::string_view (*)(int);

        bool disable_extra_information = false;
        bool gen_thread_id = false;
        bool gen_time = true;
        bool gen_date = true;
        bool out_header = true;
        bool out_level = true;
        LevelCastFn level_cast = &default_level_cast;
        std::string_view separator = "\n";

        static inline std::string_view default_level_cast(int level) noexcept {
            return log_level_name(level);
        }
    };

    /// LogSystem 配置
    struct LogSystemConfig {
        /// 消费者线程数：0 表示同步模式，>=1 表示异步模式
        std::uint32_t consumer_count = 1;
        /// 单次批量拉取消息上限
        std::uint32_t fetch_message_count_max = 128;
        /// 是否启用生产者背压（启用后可能出现乱序）
        bool enable_back_pressure = false;
        /// 背压阈值倍率：threshold = multiply * fetch_max * consumer_count
        std::uint32_t back_pressure_multiply = 4;
        /// 队列最大缓存消息数，超出触发丢弃一半旧消息
        std::uint32_t maximum_message_count = 100'000;
        /// 初始是否锁定 mods（默认 true：append-only 零锁快路径）
        bool lock_mods_on_init = true;
    };

    /// Logger 句柄配置
    struct LoggerConfig {
        using LevelKeepFn = bool (*)(int);

        std::string_view header = "";
        int default_level = static_cast<int>(LogLevel::Info);
        LevelKeepFn level_should_keep = nullptr;
        LogMsgConfig msg {};
    };

    /// 运行期诊断统计（用于观测线程同步与虚假/空唤醒频率）
    struct LogStats {
        std::uint64_t cv_waits = 0;
        std::uint64_t cv_notifies = 0;
        std::uint64_t empty_wakeups = 0;
        std::uint64_t dropped_messages = 0;
        std::uint64_t pushed_messages = 0;
        std::uint64_t processed_messages = 0;
    };

}

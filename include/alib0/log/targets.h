#pragma once

#include <alib0/error.h>
#include <alib0/log/mod.h>

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>

namespace alib0 {

    /// 默认轮转文件命名格式（{0}: unix 时间戳, {1}: 轮转序号）
    constexpr std::string_view log_rotate_default_fmt = "log_{1}.txt";
    /// 默认轮转文件大小上限（4 MiB）
    constexpr std::uint64_t log_rotate_default_size = 4ULL * 1024ULL * 1024ULL;

    /// ConsoleTarget 配置
    struct ConsoleConfig {
        using ColorSchemaFn = std::string_view (*)(int level);

        FILE* stream = stdout;
        bool enable_color = true;
        bool force_color = false; ///< 为 true 时即使非 TTY 也输出 ANSI 颜色
        ColorSchemaFn level_color = &default_level_color;

        static std::string_view default_level_color(int level) noexcept;
    };

    /// 控制台输出目标（支持 TTY 自动检测 ANSI 彩色输出，线程安全）
    struct ConsoleTarget : public LogTarget {
        ConsoleConfig cfg;
        bool support_color = false;

        explicit ConsoleTarget(ConsoleConfig config = ConsoleConfig{});
        explicit ConsoleTarget(FILE* target_stream);

        void write(LogRecord& record) override;
        void flush() override;

    private:
        static std::mutex s_console_mutex;
    };

    /// 单文件输出目标（追加/覆盖、支持借用 FILE*、集成 alib0::Reporter，线程安全）
    struct FileTarget : public LogTarget {
        FileTarget() noexcept = default;
        explicit FileTarget(
            std::string_view path,
            bool append = true,
            Reporter rep = Reporter()
        );
        explicit FileTarget(FILE* borrowed_stream) noexcept;
        ~FileTarget() override;

        FileTarget(const FileTarget&) = delete;
        FileTarget& operator=(const FileTarget&) = delete;

        bool open(std::string_view path, bool append = true, Reporter rep = Reporter());
        [[nodiscard]] inline bool is_open() const noexcept { return m_file != nullptr; }
        [[nodiscard]] inline std::string_view path() const noexcept { return m_path; }

        void write(LogRecord& record) override;
        void flush() override;
        void close() override;

    private:
        mutable std::mutex m_mutex;
        FILE* m_file = nullptr;
        bool m_owns_file = true;
        std::string m_path;
        Reporter m_reporter { Reporter::Config {
            .abort = Reporter::Config::Skip,
            .exception = Reporter::Config::Skip,
            .output = Reporter::Config::Always,
            .output_target = stderr
        } };
    };

    /// 轮转文件配置
    struct RotateFileConfig {
        /// 文件路径格式：{0} = unix 时间戳，{1} = 轮转序号（从 0 起）
        std::string filepath_fmt { log_rotate_default_fmt };
        /// 单文件大小上限（字节，0 表示不按大小轮转）
        std::uint64_t rotate_size = log_rotate_default_size;
        /// 时间轮转间隔（毫秒，<= 0 表示不按时间轮转）
        std::int64_t rotate_time_ms = -1;
        /// 是否以追加模式打开
        bool append = true;
    };

    /// 按大小/时间自动轮转的文件输出目标（线程安全，失败经由 Reporter 上报且不跳号）
    struct RotateFileTarget : public LogTarget {
        explicit RotateFileTarget(
            RotateFileConfig config = RotateFileConfig{},
            Reporter rep = Reporter()
        );
        ~RotateFileTarget() override;

        RotateFileTarget(const RotateFileTarget&) = delete;
        RotateFileTarget& operator=(const RotateFileTarget&) = delete;

        [[nodiscard]] std::string current_filepath() const;
        [[nodiscard]] std::uint64_t rotate_count() const noexcept;
        [[nodiscard]] std::uint64_t bytes_written() const noexcept;
        [[nodiscard]] bool is_open() const noexcept;

        /// 强制立即轮转到下一个文件
        bool force_rotate(Reporter rep = Reporter());

        void write(LogRecord& record) override;
        void flush() override;
        void close() override;

    private:
        mutable std::mutex m_mutex;
        RotateFileConfig m_config;
        Reporter m_reporter;
        FILE* m_file = nullptr;
        std::uint64_t m_rotate_index = 0;
        std::uint64_t m_bytes_written = 0;
        std::string m_current_path;
        std::timespec m_last_rotate_ts { -1, -1 };

        void close_unlocked() noexcept;
        bool should_rotate_unlocked() noexcept;
        bool open_next_unlocked(Reporter& rep);
    };

    /// 自定义回调输出目标（便于桥接外部系统或编写测试）
    struct CallbackTarget : public LogTarget {
        using CallbackFn = std::move_only_function<void(LogRecord&)>;

        inline explicit CallbackTarget(CallbackFn fn) : m_fn(std::move(fn)) {}

        inline void write(LogRecord& record) override {
            if (m_fn) {
                m_fn(record);
            }
        }

    private:
        CallbackFn m_fn;
    };

}

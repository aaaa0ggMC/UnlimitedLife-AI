#pragma once

#include <alib0/error.h>
#include <alib0/log/mod.h>

#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace alib0 {

    /// 控制台输出目标（线程安全）
    struct ConsoleTarget : public LogTarget {
        FILE* stream = stdout;

        inline explicit ConsoleTarget(FILE* target = stdout) noexcept
            : stream(target ? target : stdout) {}

        void write(LogRecord& record) override;
        void flush() override;

    private:
        static std::mutex s_console_mutex;
    };

    /// 文件输出目标（带错误上报，线程安全）
    struct FileTarget : public LogTarget {
        FileTarget() noexcept = default;
        explicit FileTarget(
            std::string_view path,
            bool append = true,
            Reporter rep = Reporter()
        );
        ~FileTarget() override;

        FileTarget(const FileTarget&) = delete;
        FileTarget& operator=(const FileTarget&) = delete;

        bool open(std::string_view path, bool append = true, Reporter rep = Reporter());
        [[nodiscard]] inline bool is_open() const noexcept { return m_file != nullptr; }

        void write(LogRecord& record) override;
        void flush() override;
        void close() override;

    private:
        std::mutex m_mutex;
        FILE* m_file = nullptr;
        std::string m_path;
        Reporter m_reporter { Reporter::Config {
            .abort = Reporter::Config::Skip,
            .exception = Reporter::Config::Skip,
            .output = Reporter::Config::Always,
            .output_target = stderr
        } };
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

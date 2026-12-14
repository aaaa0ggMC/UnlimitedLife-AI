#pragma once

#include <alib0/log/record.h>

#include <atomic>
#include <concepts>
#include <cstdint>
#include <type_traits>

namespace alib0 {

    namespace internal {
        using TypeId = const void*;

        /// 无 RTTI 的编译期唯一类型标识
        template<class T>
        [[nodiscard]] inline TypeId type_id() noexcept {
            static const std::uint8_t tag = 0;
            return &tag;
        }
    }

    /// 日志输出目标基类
    struct LogTarget {
        std::atomic<bool> enabled { true };

        LogTarget() noexcept = default;
        virtual ~LogTarget() = default;

        inline LogTarget& toggle(bool val) noexcept {
            enabled.store(val, std::memory_order_relaxed);
            return *this;
        }

        [[nodiscard]] inline bool is_enabled() const noexcept {
            return enabled.load(std::memory_order_relaxed);
        }

        virtual void write(LogRecord& record) { (void)record; }
        virtual void flush() {}
        virtual void close() {}

    private:
        friend struct LogSystem;
        internal::TypeId m_type_id = nullptr;
    };

    /// 日志过滤器基类
    struct LogFilter {
        std::atomic<bool> enabled { true };

        LogFilter() noexcept = default;
        virtual ~LogFilter() = default;

        inline LogFilter& toggle(bool val) noexcept {
            enabled.store(val, std::memory_order_relaxed);
            return *this;
        }

        [[nodiscard]] inline bool is_enabled() const noexcept {
            return enabled.load(std::memory_order_relaxed);
        }

        /// 推送前轻量剪枝（返回 false 直接丢弃）
        virtual bool pre_filter(
            int level,
            std::string_view raw_message,
            const LogMsgConfig& cfg
        ) {
            (void)level;
            (void)raw_message;
            (void)cfg;
            return true;
        }

        /// 消费者侧过滤（可修改记录，返回 false 丢弃）
        virtual bool filter(LogRecord& record) {
            (void)record;
            return true;
        }

        virtual void close() {}

    private:
        friend struct LogSystem;
        internal::TypeId m_type_id = nullptr;
    };

    template<class T>
    concept IsLogTarget = std::derived_from<T, LogTarget>;

    template<class T>
    concept IsLogFilter = std::derived_from<T, LogFilter>;

    template<class T>
    concept IsLogMod = IsLogTarget<T> || IsLogFilter<T>;

}

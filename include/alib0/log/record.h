#pragma once

#include <alib0/log/config.h>

#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <memory_resource>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace alib0 {

    constexpr std::size_t log_date_str_reserve = 32;
    constexpr std::size_t log_compose_str_reserve = 1024;

    /// 单条日志记录
    struct LogRecord {
    private:
        friend struct LogSystem;
        bool accepted = true;
        bool composed_ready = false;

    public:
        /// 指向 LogSystem::header_pool 的稳定视图（永不悬垂）
        std::string_view header = "";
        /// 日志正文（使用 LogSystem 的 pmr 池分配）
        std::pmr::string body;
        /// 可选自定义内联标签（空时零堆分配；语义由各 Target 自行决定）
        std::pmr::vector<LogCustomTag> tags;
        /// gen_composed() 中 body 起始的字节偏移（供支持内联标签的 Target 定位）
        std::size_t body_offset_in_composed = 0;
        /// 值拷贝配置，避免悬垂引用
        LogMsgConfig cfg {};
        int level = static_cast<int>(LogLevel::Info);
        std::uint64_t thread_id = 0;
        double timestamp_ms = 0.0;

        /// 线程局部日期/组合缓冲（使用全局默认堆分配器，与 LogSystem 生命周期完全解耦）
        static std::string& tls_date();
        static std::string& tls_composed();

        inline LogRecord() noexcept(false) = default;

        inline LogRecord(
            std::string_view head,
            int lvl,
            std::pmr::string&& b,
            const LogMsgConfig& c,
            std::pmr::vector<LogCustomTag>&& t = {}
        ) noexcept
            : accepted(true)
            , composed_ready(false)
            , header(head)
            , body(std::move(b))
            , tags(std::move(t))
            , body_offset_in_composed(0)
            , cfg(c)
            , level(lvl) {}

        inline void reset(
            std::string_view head,
            int lvl,
            std::pmr::string&& b,
            const LogMsgConfig& c,
            std::pmr::vector<LogCustomTag>&& t = {}
        ) noexcept {
            accepted = true;
            composed_ready = false;
            header = head;
            body = std::move(b);
            tags = std::move(t);
            body_offset_in_composed = 0;
            cfg = c;
            level = lvl;
            thread_id = 0;
            timestamp_ms = 0.0;
        }

        LogRecord(const LogRecord&) = delete;
        LogRecord& operator=(const LogRecord&) = delete;
        LogRecord(LogRecord&&) noexcept = default;
        LogRecord& operator=(LogRecord&&) noexcept = default;

        /// 生产者侧采集时间戳与线程 ID
        void build_on_producer(const std::timespec& start_ts) noexcept;

        /// 消费者侧刷新每秒缓存的日期字符串
        void build_on_consumer() noexcept;

        /// 懒合成完整日志文本（同一线程连续遍历单条消息时，多 Target 复用同一份结果）
        [[nodiscard]] std::string_view gen_composed();

        inline void reset_composed_flag() noexcept {
            composed_ready = false;
        }
    };

}

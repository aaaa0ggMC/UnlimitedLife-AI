#pragma once

#include <alib0/log/mod.h>

#include <atomic>

namespace alib0 {

    /// 级别过滤器（在 pre_filter 阶段即完成剪枝）
    struct LevelFilter : public LogFilter {
        std::atomic<int> min_level;

        inline explicit LevelFilter(int min_lvl = static_cast<int>(LogLevel::Info)) noexcept
            : min_level(min_lvl) {}

        inline explicit LevelFilter(LogLevel min_lvl) noexcept
            : min_level(static_cast<int>(min_lvl)) {}

        inline void set_min_level(int lvl) noexcept {
            min_level.store(lvl, std::memory_order_relaxed);
        }

        inline void set_min_level(LogLevel lvl) noexcept {
            set_min_level(static_cast<int>(lvl));
        }

        [[nodiscard]] inline bool pre_filter(
            int level,
            std::string_view,
            const LogMsgConfig&
        ) override {
            return level >= min_level.load(std::memory_order_relaxed);
        }
    };

}

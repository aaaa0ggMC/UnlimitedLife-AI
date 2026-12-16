#pragma once

#include <format>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace alib0 {

    /// 格式化并抛出 std::runtime_error（对齐 alib5::panic / panicf）
    [[noreturn]] inline void panic(
        std::string_view msg,
        std::source_location loc = std::source_location::current()
    ) {
        throw std::runtime_error(std::format(
            "{} [{}:{}]", msg, loc.file_name(), loc.line()));
    }

    template<class... Args>
    [[noreturn]] inline void panicf(std::format_string<Args...> fmt, Args&&... args) {
        throw std::runtime_error(std::format(fmt, std::forward<Args>(args)...));
    }

    template<class... Args>
    inline void panicf_if(bool condition, std::format_string<Args...> fmt, Args&&... args) {
        if (condition) [[unlikely]] {
            throw std::runtime_error(std::format(fmt, std::forward<Args>(args)...));
        }
    }

    template<class... Args>
    inline void panicf_debug([[maybe_unused]] bool condition,
                             [[maybe_unused]] std::format_string<Args...> fmt,
                             [[maybe_unused]] Args&&... args) {
#ifndef NDEBUG
        if (condition) [[unlikely]] {
            throw std::runtime_error(std::format(fmt, std::forward<Args>(args)...));
        }
#endif
    }

} // namespace alib0

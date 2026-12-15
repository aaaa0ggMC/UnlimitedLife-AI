#pragma once

#include <alib0/error.h>
#include <alib0/log/config.h>
#include <alib0/log/record.h>

#include <charconv>
#include <concepts>
#include <cstddef>
#include <format>
#include <iterator>
#include <memory_resource>
#include <ostream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#ifndef ALIB0_LOG_ENABLE_REFLECTION
#define ALIB0_LOG_ENABLE_REFLECTION 0
#endif

namespace alib0 {

    /// 字符串视图可转换概念（排除裸指针 nullptr_t）
    template<class T>
    concept IsLogStringLike =
        std::convertible_to<T, std::string_view> &&
        !std::same_as<std::remove_cvref_t<T>, std::nullptr_t>;

    /// 非侵入式 SelfForward 扩展点（类似 std::formatter<T>，供第三方类型与自定义类型特化）
    template<class T, class Enable = void>
    struct LogSelfForward {
        static constexpr bool enabled = false;
    };

    template<class T, class Context>
    concept HasSelfForwardTrait =
        LogSelfForward<std::remove_cvref_t<T>>::enabled &&
        requires(T&& t, Context&& ctx) {
            {
                LogSelfForward<std::remove_cvref_t<T>>::forward(std::move(ctx), std::forward<T>(t))
            } -> std::same_as<Context&&>;
        };

    template<class T, class Context>
    concept HasMemberSelfForward = requires(T&& t, Context&& ctx) {
        { std::forward<T>(t).self_forward(std::move(ctx)) } -> std::same_as<Context&&>;
    };

    template<class T, class Context>
    concept CanSelfForward =
        HasSelfForwardTrait<T, Context> || HasMemberSelfForward<T, Context>;

    /// 日志流终止标记
    struct LogEndTag {};
    inline constexpr LogEndTag endlog {};
    inline constexpr LogEndTag fls {};

    /// 仅可移动的流式日志上下文：累积内容并在终止符（endlog / fls / std::endl）处零拷贝 move 提交
    template<class LoggerT>
    struct StreamedContext {
        LoggerT& logger;
        std::pmr::string cache_str;
        std::pmr::vector<LogCustomTag> tags;
        int level;
        bool context_valid;
        bool context_used = false;
        LogMsgConfig msg_cfg;

        StreamedContext(const StreamedContext&) = delete;
        StreamedContext& operator=(const StreamedContext&) = delete;
        StreamedContext(StreamedContext&&) noexcept = default;
        StreamedContext& operator=(StreamedContext&&) noexcept = default;

        inline StreamedContext(int lvl, LoggerT& lg, bool valid = true)
            : logger(lg)
            , cache_str(lg.get_msg_str_alloc())
            , tags(lg.get_tag_alloc())
            , level(lvl)
            , context_valid(valid)
            , msg_cfg(lg.get_msg_config()) {}

        /// 提交累积内容到 Logger（零拷贝移动 cache_str 与 tags）
        inline bool upload(Reporter rep = Reporter()) && {
            if (context_used) [[unlikely]] {
                rep.report(ErrorLog::ContextAlreadyUsed, "StreamedContext::upload called on an already-used context");
                return false;
            }
            context_used = true;
            if (context_valid && (!cache_str.empty() || !tags.empty())) {
                if (tags.empty()) {
                    return logger.log_pmr(level, std::move(cache_str), msg_cfg);
                }
                return logger.log_pmr(level, std::move(cache_str), msg_cfg, std::move(tags));
            }
            return false;
        }

        /// 基础快速写入（对字符串 / bool / char / 整数 / 浮点直接走零 std::format 路径）
        template<class T>
        inline StreamedContext&& write(T&& val) && {
            if (!context_valid) {
                return std::move(*this);
            }
            using Decayed = std::remove_cvref_t<T>;
            if constexpr (IsLogStringLike<T>) {
                cache_str.append(std::string_view(val));
            } else if constexpr (std::same_as<Decayed, bool>) {
                cache_str.append(val ? "true" : "false");
            } else if constexpr (std::same_as<Decayed, char>) {
                cache_str.push_back(val);
            } else if constexpr (
                std::integral<Decayed> &&
                !std::same_as<Decayed, wchar_t> &&
                !std::same_as<Decayed, char8_t> &&
                !std::same_as<Decayed, char16_t> &&
                !std::same_as<Decayed, char32_t>
            ) {
                char buf[32];
                auto res = std::to_chars(buf, buf + sizeof(buf), val);
                cache_str.append(buf, static_cast<std::size_t>(res.ptr - buf));
            } else if constexpr (std::floating_point<Decayed>) {
                char buf[64];
                auto res = std::to_chars(buf, buf + sizeof(buf), val);
                cache_str.append(buf, static_cast<std::size_t>(res.ptr - buf));
            } else {
                try {
                    std::format_to(std::back_inserter(cache_str), "{}", std::forward<T>(val));
                } catch (...) {
                    cache_str.append(error_failed_format_message);
                }
            }
            return std::move(*this);
        }

        /// 统一扩展点：LogSelfForward<T> 特化优先，其次成员 self_forward
        template<CanSelfForward<StreamedContext> T>
        inline StreamedContext&& operator<<(T&& t) && {
            if (!context_valid) {
                return std::move(*this);
            }
            if constexpr (HasSelfForwardTrait<T, StreamedContext>) {
                return LogSelfForward<std::remove_cvref_t<T>>::forward(
                    std::move(*this), std::forward<T>(t)
                );
            } else {
                return std::forward<T>(t).self_forward(std::move(*this));
            }
        }

        /// 常规 std::formattable 类型走快速 write 路径
        template<class T>
            requires (std::formattable<std::remove_cvref_t<T>, char> && !CanSelfForward<T, StreamedContext>)
        inline StreamedContext&& operator<<(T&& t) && {
            return std::move(*this).template write<T>(std::forward<T>(t));
        }

#if ALIB0_LOG_ENABLE_REFLECTION
        /// C++26 反射格式化入口（实现在 streamed_reflect.inl）
        template<class T>
        inline StreamedContext&& write_reflected(T&& val, std::size_t depth = 0, bool quote_str = false) &&;

        /// 开启 ALIB0_LOG_ENABLE_REFLECTION=1 后，对无 SelfForward 且无 std::formatter 的类型自动走反射输出
        template<class T>
            requires (
                !CanSelfForward<T, StreamedContext> &&
                !std::formattable<std::remove_cvref_t<T>, char> &&
                !std::same_as<std::remove_cvref_t<T>, LogEndTag> &&
                !std::same_as<std::remove_cvref_t<T>, std::ostream& (*)(std::ostream&)>
            )
        inline StreamedContext&& operator<<(T&& t) && {
            return std::move(*this).write_reflected(std::forward<T>(t));
        }
#endif

        /// 终止提交：endlog / fls / std::endl
        inline bool operator<<(LogEndTag) && {
            return std::move(*this).upload();
        }

        inline bool operator|(LogEndTag) && {
            return std::move(*this).upload();
        }

        inline bool operator<<(std::ostream& (*)(std::ostream&)) && {
            return std::move(*this).upload();
        }
    };

}

#if ALIB0_LOG_ENABLE_REFLECTION
#include <alib0/log/streamed_reflect.inl>
#endif

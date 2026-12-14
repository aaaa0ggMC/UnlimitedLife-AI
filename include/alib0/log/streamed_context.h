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
#include <tuple>
#include <type_traits>
#include <utility>

namespace alib0 {

    /// 字符串视图可转换概念（排除裸指针 nullptr_t）
    template<class T>
    concept IsLogStringLike =
        std::convertible_to<T, std::string_view> &&
        !std::same_as<std::remove_cvref_t<T>, std::nullptr_t>;

    /// 非侵入式 SelfForward 扩展点（类似 std::formatter<T>，供第三方类型与自定义类型特化）
    /// 特化示例：
    ///   template<>
    ///   struct alib0::LogSelfForward<MyType> {
    ///       static constexpr bool enabled = true;
    ///       template<class Context>
    ///       static Context&& forward(Context&& ctx, const MyType& val) {
    ///           return std::move(ctx) << ...;
    ///       }
    ///   };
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

    /// 持久化格式串操纵器（通过 SelfForward 注入）
    struct log_fmt {
        std::string_view fmt_str;
        inline constexpr explicit log_fmt(std::string_view fmt) noexcept : fmt_str(fmt) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const noexcept {
            ctx.fmt_str = fmt_str;
            ctx.fmt_tmp = false;
            return std::move(ctx);
        }
    };

    /// 一次性临时格式串操纵器（使用一次后自动清除）
    struct log_tfmt {
        std::string_view fmt_str;
        inline constexpr explicit log_tfmt(std::string_view fmt) noexcept : fmt_str(fmt) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const noexcept {
            ctx.fmt_str = fmt_str;
            ctx.fmt_tmp = true;
            return std::move(ctx);
        }
    };

    /// 擦除末尾若干字符操纵器
    struct log_erase {
        std::size_t count;
        inline constexpr explicit log_erase(std::size_t n = 1) noexcept : count(n) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const noexcept {
            if (count >= ctx.cache_str.size()) {
                ctx.cache_str.clear();
            } else {
                ctx.cache_str.resize(ctx.cache_str.size() - count);
            }
            return std::move(ctx);
        }
    };

    /// 仅可移动的流式日志上下文：累积内容并在终止符（endlog / fls / std::endl）处零拷贝 move 提交
    template<class LoggerT>
    struct StreamedContext {
        LoggerT& logger;
        std::pmr::string cache_str;
        int level;
        bool context_valid;
        bool context_used = false;
        std::string_view fmt_str {};
        bool fmt_tmp = false;
        bool fmt_locked = false;
        LogMsgConfig msg_cfg;

        struct FmtLock {
            bool& flag;
            inline explicit FmtLock(bool& f) noexcept : flag(f) { flag = true; }
            inline ~FmtLock() { flag = false; }
            FmtLock(const FmtLock&) = delete;
            FmtLock& operator=(const FmtLock&) = delete;
        };

        StreamedContext(const StreamedContext&) = delete;
        StreamedContext& operator=(const StreamedContext&) = delete;
        StreamedContext(StreamedContext&&) noexcept = default;
        StreamedContext& operator=(StreamedContext&&) noexcept = default;

        inline StreamedContext(int lvl, LoggerT& lg, bool valid = true)
            : logger(lg)
            , cache_str(lg.get_msg_str_alloc())
            , level(lvl)
            , context_valid(valid)
            , msg_cfg(lg.get_msg_config()) {}

        [[nodiscard]] inline FmtLock lock_fmt() noexcept {
            return FmtLock(fmt_locked);
        }

        inline void try_restore_fmt() noexcept {
            if (fmt_tmp && !fmt_locked) {
                fmt_str = {};
            }
        }

        /// 提交累积内容到 Logger（零拷贝移动 cache_str）
        inline bool upload(Reporter rep = Reporter()) && {
            if (context_used) [[unlikely]] {
                rep.report(ErrorLog::ContextAlreadyUsed, "StreamedContext::upload called on an already-used context");
                return false;
            }
            context_used = true;
            if (context_valid && !cache_str.empty()) {
                return logger.log_pmr(level, std::move(cache_str), msg_cfg);
            }
            return false;
        }

        /// 基础快速写入（无格式串时对字符串/整数/浮点走零 std::format 路径）
        template<class T>
        inline StreamedContext&& write(T&& val) && {
            if (!context_valid) {
                return std::move(*this);
            }
            if (fmt_str.empty()) {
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
            } else {
                try {
                    std::format_to(
                        std::back_inserter(cache_str),
                        std::dynamic_format(fmt_str),
                        std::forward<T>(val)
                    );
                } catch (...) {
                    cache_str.append(error_failed_format_message);
                }
                try_restore_fmt();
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

    /// 打包多参数配合 log_fmt / log_tfmt 一次性格式化
    template<class... Ts>
    struct CoupledArgs {
        std::tuple<Ts...> storage;

        template<class... Args>
        inline explicit CoupledArgs(Args&&... args)
            : storage(std::forward<Args>(args)...) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) && {
            std::apply([&ctx](auto&... args) {
                const std::string_view fmt = ctx.fmt_str.empty() ? std::string_view("{}") : ctx.fmt_str;
                try {
                    std::format_to(
                        std::back_inserter(ctx.cache_str),
                        std::dynamic_format(fmt),
                        args...
                    );
                } catch (...) {
                    ctx.cache_str.append(error_failed_format_message);
                }
            }, storage);
            ctx.try_restore_fmt();
            return std::move(ctx);
        }
    };

    template<class... Args>
    [[nodiscard]] inline auto couple(Args&&... args) {
        return CoupledArgs<std::decay_t<Args>...>(std::forward<Args>(args)...);
    }

}

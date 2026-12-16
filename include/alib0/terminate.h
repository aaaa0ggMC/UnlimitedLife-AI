#pragma once

#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#ifndef ALIB0_TERMINATE_NO_STACKTRACE
#define ALIB0_TERMINATE_NO_STACKTRACE 0
#endif

#ifndef ALIB0_TERMINATE_NO_OUTPUT
#define ALIB0_TERMINATE_NO_OUTPUT 0
#endif

#ifndef ALIB0_TERMINATE_USE_EXCEPTION
#define ALIB0_TERMINATE_USE_EXCEPTION 0
#endif

#ifndef ALIB0_TERMINATE_SKIP_CPP_NATIVE
#define ALIB0_TERMINATE_SKIP_CPP_NATIVE 0
#endif

/// 将条件表达式打包为 PanicCondition（同时携带求值结果与源码文本，供 panic*_if 嵌入 Condition 诊断）
#ifndef $cond
#define $cond(EXPR) ::alib0::PanicCondition{ static_cast<bool>(EXPR), #EXPR }
#endif

/// Debug 专用条件打包：未定义 NDEBUG 时等价于 $cond(EXPR)；定义 NDEBUG 时直接折叠为恒假且完全不求值 EXPR
#ifndef $debug_cond
#ifdef NDEBUG
#define $debug_cond(EXPR) ::alib0::PanicCondition{ false, {} }
#else
#define $debug_cond(EXPR) ::alib0::PanicCondition{ static_cast<bool>(EXPR), #EXPR }
#endif
#endif

#if !ALIB0_TERMINATE_NO_STACKTRACE
#include <stacktrace>
#endif

namespace alib0 {

    /// 刻意终止（Panic）默认输出模板（登记于 REGISTRY.md）
    /// {0}=消息, {1}=文件, {2}=函数, {3}=行号, {4}=列号, {5}=调用栈
    inline constexpr std::string_view panic_fmt =
        "========== ALIB0 PANIC ==========\n"
        "Message  : {0}\n"
        "Source   : {1}:{3}:{4}\n"
        "Function : {2}\n"
        "Stack    :\n{5}"
        "=================================\n";

    /// Panic 采集调用栈时默认跳过的内部包装帧数（登记于 REGISTRY.md）
    inline constexpr std::size_t panic_st_skip = 2;

    /// Panic 最终执行动作：默认由 ALIB0_TERMINATE_USE_EXCEPTION 决定（默认 Abort，刻意终止）
    enum class TerminateAction : std::uint8_t {
        Abort = 0, ///< 刻意终止进程（std::abort）
        Throw = 1  ///< 抛出 alib0::PanicException（便于单测或宿主显式接管）
    };

    /// 条件载体：支持普通 bool 隐式构造，或经 $cond(expr) 同时携带条件源码文本
    struct PanicCondition {
        bool value { false };
        std::string_view expr {};

        constexpr PanicCondition(bool v, std::string_view e = {}) noexcept
            : value(v), expr(e) {}

        [[nodiscard]] constexpr explicit operator bool() const noexcept { return value; }
    };

    /// Panic 触发时传递给自定义回调钩子的只读上下文
    struct PanicInfo {
        std::string_view message {};
        std::string_view condition {};
        std::source_location location {};
        std::string_view stacktrace {};
        std::string_view formatted {};
    };

    /// Panic 异常类型（仅在 TerminateAction::Throw 下抛出）
    class PanicException : public std::runtime_error {
    public:
        PanicException(
            std::string formatted,
            std::string message,
            std::string condition,
            std::string stacktrace,
            std::source_location location
        )
            : std::runtime_error(std::move(formatted))
            , m_message(std::move(message))
            , m_condition(std::move(condition))
            , m_stacktrace(std::move(stacktrace))
            , m_location(location) {}

        [[nodiscard]] inline std::string_view message() const noexcept { return m_message; }
        [[nodiscard]] inline std::string_view condition() const noexcept { return m_condition; }
        [[nodiscard]] inline std::string_view stacktrace() const noexcept { return m_stacktrace; }
        [[nodiscard]] inline std::source_location location() const noexcept { return m_location; }

    private:
        std::string m_message;
        std::string m_condition;
        std::string m_stacktrace;
        std::source_location m_location;
    };

    /// 自定义 Panic 观察钩子（在输出后、Abort/Throw 前触发，禁止抛出异常）
    using PanicHandler = void(*)(const PanicInfo&) noexcept;

    /// 设置/获取全局 Panic 观察钩子（线程安全）
    PanicHandler set_panic_handler(PanicHandler handler) noexcept;
    [[nodiscard]] PanicHandler get_panic_handler() noexcept;

    /// 设置/获取 Panic 输出流（默认 stderr；置为 nullptr 则静默）
    FILE* set_panic_output_target(FILE* target) noexcept;
    [[nodiscard]] FILE* get_panic_output_target() noexcept;

    /// 设置/获取全局 Panic 动作（默认由 ALIB0_TERMINATE_USE_EXCEPTION 决定）
    TerminateAction set_terminate_action(TerminateAction action) noexcept;
    [[nodiscard]] TerminateAction get_terminate_action() noexcept;

    /// RAII 作用域切换 TerminateAction（析构自动恢复原值，适合单测或受控边界）
    class ScopedTerminateAction {
    public:
        explicit ScopedTerminateAction(TerminateAction action) noexcept
            : m_prev(set_terminate_action(action)) {}
        ~ScopedTerminateAction() noexcept {
            (void)set_terminate_action(m_prev);
        }

        ScopedTerminateAction(const ScopedTerminateAction&) = delete;
        ScopedTerminateAction& operator=(const ScopedTerminateAction&) = delete;

    private:
        TerminateAction m_prev;
    };

    /// 无宏捕获调用点 source_location 的编译期格式串载体
    template<class... Args>
    struct PanicFormat {
        std::format_string<Args...> fmt;
        std::source_location loc;

        template<class Str>
            requires std::constructible_from<std::format_string<Args...>, const Str&>
        consteval PanicFormat(
            const Str& str,
            std::source_location location = std::source_location::current()
        ) noexcept
            : fmt(str), loc(location) {}
    };

    /// 无宏捕获调用点 source_location 的运行期格式串载体
    struct VPanicFormat {
        std::string_view fmt;
        std::source_location loc;

        constexpr VPanicFormat(
            std::string_view str,
            std::source_location location = std::source_location::current()
        ) noexcept
            : fmt(str), loc(location) {}

        constexpr VPanicFormat(
            const char* str,
            std::source_location location = std::source_location::current()
        ) noexcept
            : fmt(str ? std::string_view(str) : std::string_view{}), loc(location) {}

        VPanicFormat(
            const std::string& str,
            std::source_location location = std::source_location::current()
        ) noexcept
            : fmt(str), loc(location) {}
    };

    namespace internal {
#if !ALIB0_TERMINATE_NO_STACKTRACE
        [[nodiscard]] std::string simplify_stacktrace(
            const std::stacktrace& st,
            std::size_t skip = panic_st_skip
        );
#endif
        [[noreturn]] void trigger_panic(
            std::string_view message,
            std::source_location location,
            std::size_t extra_skip = 0,
            std::string_view condition = {}
        );

        inline void panic_if_cond(
            PanicCondition cond,
            std::string_view message,
            std::source_location location,
            std::size_t extra_skip = 0
        ) {
            if (cond.value) [[unlikely]] {
                trigger_panic(message, location, extra_skip + 1, cond.expr);
            }
        }
    } // namespace internal

    /// 单值刻意终止（直接支持字符串或任意可 std::format 值，自动捕获调用点）
    [[noreturn]] inline void panic(
        std::string_view msg,
        std::source_location loc = std::source_location::current()
    ) {
        internal::trigger_panic(msg, loc, 0);
    }

    template<class T>
        requires (!std::convertible_to<const T&, std::string_view>)
    [[noreturn]] inline void panic(
        const T& value,
        std::source_location loc = std::source_location::current()
    ) {
        std::string msg = std::format("{}", value);
        internal::trigger_panic(msg, loc, 0);
    }

    /// 编译期检查格式串的刻意终止（自动捕获调用点源码位置）
    template<class... Args>
    [[noreturn]] inline void panicf(
        PanicFormat<std::type_identity_t<Args>...> fmt,
        Args&&... args
    ) {
        std::string msg = std::format(fmt.fmt, std::forward<Args>(args)...);
        internal::trigger_panic(msg, fmt.loc, 0);
    }

    /// 运行期格式串的刻意终止（自动捕获调用点源码位置）
    template<class... Args>
    [[noreturn]] inline void vpanicf(VPanicFormat fmt, Args&&... args) {
        std::string msg = std::vformat(fmt.fmt, std::make_format_args(args...));
        internal::trigger_panic(msg, fmt.loc, 0);
    }

    /// 条件刻意终止：condition 为真时触发（支持 bool 或 $cond(expr) 嵌入条件源码）
    inline void panic_if(
        PanicCondition condition,
        std::string_view msg,
        std::source_location loc = std::source_location::current()
    ) {
        internal::panic_if_cond(condition, msg, loc, 0);
    }

    template<class T>
        requires (!std::convertible_to<const T&, std::string_view>)
    inline void panic_if(
        PanicCondition condition,
        const T& value,
        std::source_location loc = std::source_location::current()
    ) {
        if (condition.value) [[unlikely]] {
            std::string msg = std::format("{}", value);
            internal::panic_if_cond(condition, msg, loc, 0);
        }
    }

    template<class... Args>
    inline void panicf_if(
        PanicCondition condition,
        PanicFormat<std::type_identity_t<Args>...> fmt,
        Args&&... args
    ) {
        if (condition.value) [[unlikely]] {
            std::string msg = std::format(fmt.fmt, std::forward<Args>(args)...);
            internal::panic_if_cond(condition, msg, fmt.loc, 0);
        }
    }

    template<class... Args>
    inline void vpanicf_if(PanicCondition condition, VPanicFormat fmt, Args&&... args) {
        if (condition.value) [[unlikely]] {
            std::string msg = std::vformat(fmt.fmt, std::make_format_args(args...));
            internal::panic_if_cond(condition, msg, fmt.loc, 0);
        }
    }

    /// 仅在 Debug（未定义 NDEBUG）生效的条件刻意终止（支持 bool 或 $cond(expr)）
    inline void panic_debug(
        [[maybe_unused]] PanicCondition condition,
        [[maybe_unused]] std::string_view msg,
        [[maybe_unused]] std::source_location loc = std::source_location::current()
    ) {
#ifndef NDEBUG
        internal::panic_if_cond(condition, msg, loc, 0);
#endif
    }

    template<class... Args>
    inline void panicf_debug(
        [[maybe_unused]] PanicCondition condition,
        [[maybe_unused]] PanicFormat<std::type_identity_t<Args>...> fmt,
        [[maybe_unused]] Args&&... args
    ) {
#ifndef NDEBUG
        if (condition.value) [[unlikely]] {
            std::string msg = std::format(fmt.fmt, std::forward<Args>(args)...);
            internal::panic_if_cond(condition, msg, fmt.loc, 0);
        }
#endif
    }

    template<class... Args>
    inline void vpanicf_debug(
        [[maybe_unused]] PanicCondition condition,
        [[maybe_unused]] VPanicFormat fmt,
        [[maybe_unused]] Args&&... args
    ) {
#ifndef NDEBUG
        if (condition.value) [[unlikely]] {
            std::string msg = std::vformat(fmt.fmt, std::make_format_args(args...));
            internal::panic_if_cond(condition, msg, fmt.loc, 0);
        }
#endif
    }

    /// 标记不可达代码分支：若运行期意外进入则刻意终止
    [[noreturn]] inline void unreachable(
        std::string_view reason = "unreachable code reached",
        std::source_location loc = std::source_location::current()
    ) {
        internal::trigger_panic(reason, loc, 0);
    }

} // namespace alib0

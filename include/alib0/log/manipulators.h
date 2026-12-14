#pragma once

#include <alib0/log/streamed_context.h>

#include <algorithm>
#include <charconv>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>

namespace alib0::log {

    /// 浮点数定点精度输出（编译期约束 std::floating_point，支持左值/右值）
    template<class T>
        requires std::floating_point<std::remove_cvref_t<T>>
    struct precision {
        T value;
        int digits;

        template<class U>
            requires std::floating_point<std::remove_cvref_t<U>>
        inline constexpr precision(U&& v, int prec = 2) noexcept
            : value(std::forward<U>(v)), digits(prec) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            char buf[96];
            const auto res = std::to_chars(
                buf, buf + sizeof(buf), value, std::chars_format::fixed, digits
            );
            if (res.ec == std::errc{}) {
                ctx.cache_str.append(buf, static_cast<std::size_t>(res.ptr - buf));
            } else {
                ctx.cache_str.append(error_failed_format_message);
            }
            return std::move(ctx);
        }
    };
    template<class U>
        requires std::floating_point<std::remove_cvref_t<U>>
    precision(U&&, int = 2) -> precision<U>;

    /// 浮点数科学计数法输出（编译期约束 std::floating_point，支持左值/右值）
    template<class T>
        requires std::floating_point<std::remove_cvref_t<T>>
    struct scientific {
        T value;
        int digits;

        template<class U>
            requires std::floating_point<std::remove_cvref_t<U>>
        inline constexpr scientific(U&& v, int prec = 3) noexcept
            : value(std::forward<U>(v)), digits(prec) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            char buf[96];
            const auto res = std::to_chars(
                buf, buf + sizeof(buf), value, std::chars_format::scientific, digits
            );
            if (res.ec == std::errc{}) {
                ctx.cache_str.append(buf, static_cast<std::size_t>(res.ptr - buf));
            } else {
                ctx.cache_str.append(error_failed_format_message);
            }
            return std::move(ctx);
        }
    };
    template<class U>
        requires std::floating_point<std::remove_cvref_t<U>>
    scientific(U&&, int = 3) -> scientific<U>;

    /// 整数十六进制输出（编译期约束 std::integral，排除 bool，支持左值/右值）
    template<class T>
        requires (std::integral<std::remove_cvref_t<T>> && !std::same_as<std::remove_cvref_t<T>, bool>)
    struct hex {
        T value;
        bool prefix;
        bool uppercase;

        template<class U>
            requires (std::integral<std::remove_cvref_t<U>> && !std::same_as<std::remove_cvref_t<U>, bool>)
        inline constexpr hex(U&& v, bool with_prefix = false, bool upper = false) noexcept
            : value(std::forward<U>(v)), prefix(with_prefix), uppercase(upper) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            if (prefix) {
                ctx.cache_str.append(uppercase ? "0X" : "0x");
            }
            char buf[32];
            const auto res = std::to_chars(buf, buf + sizeof(buf), value, 16);
            if (res.ec == std::errc{}) {
                const std::size_t len = static_cast<std::size_t>(res.ptr - buf);
                if (uppercase) {
                    for (std::size_t i = 0; i < len; ++i) {
                        if (buf[i] >= 'a' && buf[i] <= 'f') {
                            buf[i] = static_cast<char>(buf[i] - 'a' + 'A');
                        }
                    }
                }
                ctx.cache_str.append(buf, len);
            }
            return std::move(ctx);
        }
    };
    template<class U>
        requires (std::integral<std::remove_cvref_t<U>> && !std::same_as<std::remove_cvref_t<U>, bool>)
    hex(U&&, bool = false, bool = false) -> hex<U>;

    /// 整数二进制输出（编译期约束 std::integral，排除 bool，支持左值/右值）
    template<class T>
        requires (std::integral<std::remove_cvref_t<T>> && !std::same_as<std::remove_cvref_t<T>, bool>)
    struct bin {
        T value;
        bool prefix;

        template<class U>
            requires (std::integral<std::remove_cvref_t<U>> && !std::same_as<std::remove_cvref_t<U>, bool>)
        inline constexpr bin(U&& v, bool with_prefix = false) noexcept
            : value(std::forward<U>(v)), prefix(with_prefix) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            if (prefix) {
                ctx.cache_str.append("0b");
            }
            char buf[72];
            const auto res = std::to_chars(buf, buf + sizeof(buf), value, 2);
            if (res.ec == std::errc{}) {
                ctx.cache_str.append(buf, static_cast<std::size_t>(res.ptr - buf));
            }
            return std::move(ctx);
        }
    };
    template<class U>
        requires (std::integral<std::remove_cvref_t<U>> && !std::same_as<std::remove_cvref_t<U>, bool>)
    bin(U&&, bool = false) -> bin<U>;

    /// 整数八进制输出（编译期约束 std::integral，排除 bool，支持左值/右值）
    template<class T>
        requires (std::integral<std::remove_cvref_t<T>> && !std::same_as<std::remove_cvref_t<T>, bool>)
    struct oct {
        T value;
        bool prefix;

        template<class U>
            requires (std::integral<std::remove_cvref_t<U>> && !std::same_as<std::remove_cvref_t<U>, bool>)
        inline constexpr oct(U&& v, bool with_prefix = false) noexcept
            : value(std::forward<U>(v)), prefix(with_prefix) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            if (prefix) {
                ctx.cache_str.append("0o");
            }
            char buf[32];
            const auto res = std::to_chars(buf, buf + sizeof(buf), value, 8);
            if (res.ec == std::errc{}) {
                ctx.cache_str.append(buf, static_cast<std::size_t>(res.ptr - buf));
            }
            return std::move(ctx);
        }
    };
    template<class U>
        requires (std::integral<std::remove_cvref_t<U>> && !std::same_as<std::remove_cvref_t<U>, bool>)
    oct(U&&, bool = false) -> oct<U>;

    /// 指针地址格式化输出（0x...）
    struct ptr {
        const void* address;

        inline constexpr explicit ptr(const void* p) noexcept : address(p) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            return std::move(ctx) << hex(reinterpret_cast<std::uintptr_t>(address), true, false);
        }
    };

    /// 定宽填充输出（左右值通吃：左值零拷贝借用，右值按值持有防悬垂）
    template<class T>
    struct pad {
        T value;
        std::size_t width;
        char fill_char;
        bool align_right;

        template<class U>
        inline constexpr pad(U&& v, std::size_t w, char fill = ' ', bool right = false)
            noexcept(std::is_nothrow_constructible_v<T, U&&>)
            : value(std::forward<U>(v)), width(w), fill_char(fill), align_right(right) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) && {
            const std::size_t start = ctx.cache_str.size();
            std::move(ctx) << std::forward<T>(value);
            const std::size_t written = ctx.cache_str.size() - start;
            if (written < width) {
                const std::size_t diff = width - written;
                if (align_right) {
                    ctx.cache_str.insert(start, diff, fill_char);
                } else {
                    ctx.cache_str.append(diff, fill_char);
                }
            }
            return std::move(ctx);
        }
    };
    template<class U>
    pad(U&&, std::size_t, char = ' ', bool = false) -> pad<U>;

    /// 截断省略输出（左右值通吃：超长自动截断并追加省略后缀）
    template<class T>
    struct omit {
        T value;
        std::size_t max_len;
        std::string_view ellipsis;

        template<class U>
        inline constexpr omit(U&& v, std::size_t limit, std::string_view ell = "...")
            noexcept(std::is_nothrow_constructible_v<T, U&&>)
            : value(std::forward<U>(v)), max_len(limit), ellipsis(ell) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) && {
            const std::size_t start = ctx.cache_str.size();
            std::move(ctx) << std::forward<T>(value);
            if (ctx.cache_str.size() - start > max_len) {
                ctx.cache_str.resize(start + max_len);
                ctx.cache_str.append(ellipsis);
            }
            return std::move(ctx);
        }
    };
    template<class U>
    omit(U&&, std::size_t, std::string_view = "...") -> omit<U>;

    /// 引号包裹输出（左右值通吃）
    template<class T>
    struct quote {
        T value;
        char qchar;

        template<class U>
        inline constexpr quote(U&& v, char q = '"')
            noexcept(std::is_nothrow_constructible_v<T, U&&>)
            : value(std::forward<U>(v)), qchar(q) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) && {
            ctx.cache_str.push_back(qchar);
            std::move(ctx) << std::forward<T>(value);
            ctx.cache_str.push_back(qchar);
            return std::move(ctx);
        }
    };
    template<class U>
    quote(U&&, char = '"') -> quote<U>;

    /// 擦除末尾若干字符
    struct erase {
        std::size_t count;

        inline constexpr explicit erase(std::size_t n = 1) noexcept : count(n) {}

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

}

#pragma once

#include <alib0/log/streamed_context.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace alib0::log {

    enum class Align : std::uint8_t {
        None,
        Left,
        Right,
        Center,
        Internal ///< 在符号 / 进制前缀之后填充（如 +00042、0x00FF）
    };

    enum class Sign : std::uint8_t {
        MinusOnly,
        Plus,
        Space
    };

    enum class FloatFmt : std::uint8_t {
        Default,
        Fixed,
        Scientific,
        General,
        Hex
    };

    enum class IntBase : std::uint8_t {
        Dec = 10,
        Hex = 16,
        Bin = 2,
        Oct = 8
    };

    enum class BoolFmt : std::uint8_t {
        Default,
        Alpha,
        Numeric
    };

    /// 合并后的统一格式描述（值语义、可编译期传递与扁平合并）
    struct FormatSpec {
        Align align = Align::None;
        Sign sign = Sign::MinusOnly;
        FloatFmt float_fmt = FloatFmt::Default;
        IntBase int_base = IntBase::Dec;
        BoolFmt bool_fmt = BoolFmt::Default;
        int precision = -1;
        std::size_t width = 0;
        std::size_t max_width = 0;
        std::string_view ellipsis = "...";
        char fill = ' ';
        char group_sep = '\0';
        char quote_char = '\0';
        bool show_base = false;
        bool uppercase = false;
        bool escape = false;
    };

    /// 指针专用包装类型（用于和普通 const char* 字符串区分）
    struct PtrValue {
        const void* address;
    };

    /// 携带已合并 FormatSpec 的零开销流式包装（左值借用引用，右值按值持有）
    template<class T>
    struct Styled {
        using stored_type = T;
        using underlying_type = std::remove_cvref_t<T>;

        T value;
        FormatSpec spec {};

        template<class U>
        inline constexpr Styled(U&& v, FormatSpec s = {})
            noexcept(std::is_nothrow_constructible_v<T, U&&>)
            : value(std::forward<U>(v)), spec(s) {}

        template<class Context>
        inline Context&& self_forward(Context&& ctx) && {
            const std::size_t start = ctx.cache_str.size();
            std::size_t prefix_len = 0;

            using Decayed = std::remove_cvref_t<T>;
            if constexpr (std::same_as<Decayed, PtrValue>) {
                ctx.cache_str.append(spec.uppercase ? "0X" : "0x");
                prefix_len = 2;
                append_uint(ctx.cache_str, reinterpret_cast<std::uintptr_t>(value.address), 16, spec.uppercase, spec.group_sep);
            } else if constexpr (std::same_as<Decayed, bool>) {
                if (spec.bool_fmt == BoolFmt::Numeric) {
                    ctx.cache_str.push_back(value ? '1' : '0');
                } else {
                    if (spec.uppercase) {
                        ctx.cache_str.append(value ? "TRUE" : "FALSE");
                    } else {
                        ctx.cache_str.append(value ? "true" : "false");
                    }
                }
            } else if constexpr (
                std::integral<Decayed> &&
                !std::same_as<Decayed, char> &&
                !std::same_as<Decayed, wchar_t> &&
                !std::same_as<Decayed, char8_t> &&
                !std::same_as<Decayed, char16_t> &&
                !std::same_as<Decayed, char32_t>
            ) {
                prefix_len = format_integral(ctx.cache_str, value, spec);
            } else if constexpr (std::floating_point<Decayed>) {
                prefix_len = format_floating(ctx.cache_str, value, spec);
            } else {
                std::move(ctx) << std::forward<T>(value);
            }

            // 1. 转义控制字符
            if (spec.escape) {
                apply_escape(ctx.cache_str, start);
            }

            // 2. 最大宽度截断
            if (spec.max_width > 0 && (ctx.cache_str.size() - start) > spec.max_width) {
                ctx.cache_str.resize(start + spec.max_width);
                ctx.cache_str.append(spec.ellipsis);
            }

            // 3. 引号包裹
            if (spec.quote_char != '\0') {
                ctx.cache_str.insert(start, 1, spec.quote_char);
                ctx.cache_str.push_back(spec.quote_char);
                prefix_len = 0;
            }

            // 4. 宽度与对齐填充
            const std::size_t written = ctx.cache_str.size() - start;
            if (spec.width > written) {
                const std::size_t diff = spec.width - written;
                switch (spec.align) {
                case Align::Left:
                    ctx.cache_str.append(diff, spec.fill);
                    break;
                case Align::Center: {
                    const std::size_t lpad = diff / 2;
                    const std::size_t rpad = diff - lpad;
                    ctx.cache_str.insert(start, lpad, spec.fill);
                    ctx.cache_str.append(rpad, spec.fill);
                    break;
                }
                case Align::Internal:
                    ctx.cache_str.insert(start + prefix_len, diff, spec.fill);
                    break;
                case Align::Right:
                case Align::None:
                default:
                    ctx.cache_str.insert(start, diff, spec.fill);
                    break;
                }
            }

            return std::move(ctx);
        }

    private:
        static inline void append_uint(
            std::pmr::string& out,
            std::uint64_t mag,
            int base,
            bool upper,
            char group_sep
        ) {
            char buf[72];
            const auto res = std::to_chars(buf, buf + sizeof(buf), mag, base);
            if (res.ec != std::errc{}) {
                out.append(error_failed_format_message);
                return;
            }
            const std::size_t len = static_cast<std::size_t>(res.ptr - buf);
            if (upper && base == 16) {
                for (std::size_t i = 0; i < len; ++i) {
                    if (buf[i] >= 'a' && buf[i] <= 'f') {
                        buf[i] = static_cast<char>(buf[i] - 'a' + 'A');
                    }
                }
            }
            if (group_sep == '\0') {
                out.append(buf, len);
                return;
            }
            const std::size_t group_step = (base == 10) ? 3u : 4u;
            std::size_t first = len % group_step;
            if (first == 0) {
                first = group_step;
            }
            out.append(buf, first);
            for (std::size_t i = first; i < len; i += group_step) {
                out.push_back(group_sep);
                out.append(buf + i, group_step);
            }
        }

        template<class Int>
        static inline std::size_t format_integral(
            std::pmr::string& out,
            Int val,
            const FormatSpec& s
        ) {
            std::size_t prefix = 0;
            std::uint64_t mag = 0;
            if constexpr (std::is_signed_v<Int>) {
                if (val < 0) {
                    out.push_back('-');
                    prefix += 1;
                    // 避免 INT64_MIN 溢出
                    mag = static_cast<std::uint64_t>(-(val + 1)) + 1ULL;
                } else {
                    if (s.sign == Sign::Plus) {
                        out.push_back('+');
                        prefix += 1;
                    } else if (s.sign == Sign::Space) {
                        out.push_back(' ');
                        prefix += 1;
                    }
                    mag = static_cast<std::uint64_t>(val);
                }
            } else {
                if (s.sign == Sign::Plus) {
                    out.push_back('+');
                    prefix += 1;
                } else if (s.sign == Sign::Space) {
                    out.push_back(' ');
                    prefix += 1;
                }
                mag = static_cast<std::uint64_t>(val);
            }

            const int base = static_cast<int>(s.int_base);
            if (s.show_base) {
                if (base == 16) {
                    out.append(s.uppercase ? "0X" : "0x");
                    prefix += 2;
                } else if (base == 2) {
                    out.append(s.uppercase ? "0B" : "0b");
                    prefix += 2;
                } else if (base == 8) {
                    out.append(s.uppercase ? "0O" : "0o");
                    prefix += 2;
                }
            }

            append_uint(out, mag, base, s.uppercase, s.group_sep);
            return prefix;
        }

        template<class Flt>
        static inline std::size_t format_floating(
            std::pmr::string& out,
            Flt val,
            const FormatSpec& s
        ) {
            std::size_t prefix = 0;
            const bool neg = std::signbit(val);
            if (!neg) {
                if (s.sign == Sign::Plus) {
                    out.push_back('+');
                    prefix = 1;
                } else if (s.sign == Sign::Space) {
                    out.push_back(' ');
                    prefix = 1;
                }
            } else {
                prefix = 1;
            }

            char buf[128];
            std::to_chars_result res {};
            if (s.float_fmt == FloatFmt::Default && s.precision < 0) {
                res = std::to_chars(buf, buf + sizeof(buf), val);
            } else {
                std::chars_format cf = std::chars_format::general;
                switch (s.float_fmt) {
                case FloatFmt::Fixed:      cf = std::chars_format::fixed; break;
                case FloatFmt::Scientific: cf = std::chars_format::scientific; break;
                case FloatFmt::Hex:        cf = std::chars_format::hex; break;
                case FloatFmt::General:
                case FloatFmt::Default:
                default:                   cf = std::chars_format::general; break;
                }
                if (s.precision >= 0) {
                    res = std::to_chars(buf, buf + sizeof(buf), val, cf, s.precision);
                } else {
                    res = std::to_chars(buf, buf + sizeof(buf), val, cf);
                }
            }

            if (res.ec != std::errc{}) {
                out.append(error_failed_format_message);
                return prefix;
            }
            const std::size_t len = static_cast<std::size_t>(res.ptr - buf);
            if (s.uppercase) {
                for (std::size_t i = 0; i < len; ++i) {
                    if (buf[i] >= 'a' && buf[i] <= 'z') {
                        buf[i] = static_cast<char>(buf[i] - 'a' + 'A');
                    }
                }
            }
            out.append(buf, len);
            return prefix;
        }

        static inline void apply_escape(std::pmr::string& out, std::size_t start) {
            std::string escaped;
            escaped.reserve(out.size() - start + 8);
            bool changed = false;
            for (std::size_t i = start; i < out.size(); ++i) {
                const char c = out[i];
                switch (c) {
                case '\n': escaped.append("\\n"); changed = true; break;
                case '\r': escaped.append("\\r"); changed = true; break;
                case '\t': escaped.append("\\t"); changed = true; break;
                case '\\': escaped.append("\\\\"); changed = true; break;
                case '"':  escaped.append("\\\""); changed = true; break;
                default:   escaped.push_back(c); break;
                }
            }
            if (changed) {
                out.replace(start, out.size() - start, escaped);
            }
        }
    };

    namespace internal {
        template<class T>
        struct IsStyledHelper : std::false_type {
            using underlying = std::remove_cvref_t<T>;
        };

        template<class U>
        struct IsStyledHelper<Styled<U>> : std::true_type {
            using underlying = std::remove_cvref_t<U>;
        };

        template<class T>
        concept IsStyled = IsStyledHelper<std::remove_cvref_t<T>>::value;

        template<class T>
        using UnderlyingOf = typename IsStyledHelper<std::remove_cvref_t<T>>::underlying;

        template<class T>
        concept IsNonBoolIntegral =
            std::integral<UnderlyingOf<T>> && !std::same_as<UnderlyingOf<T>, bool>;

        template<class T>
        concept IsFloatingValue = std::floating_point<UnderlyingOf<T>>;

        template<class T>
        concept IsNumericValue =
            (std::integral<UnderlyingOf<T>> && !std::same_as<UnderlyingOf<T>, bool>) ||
            std::floating_point<UnderlyingOf<T>>;

        /// 将任意值（或已有 Styled<U>）与修饰函数合并为单个 Styled，零嵌套开销
        template<class T, class ApplyFn>
        inline constexpr auto apply_spec(T&& val, ApplyFn&& fn) {
            if constexpr (IsStyled<T>) {
                auto merged = std::forward<T>(val);
                fn(merged.spec);
                return merged;
            } else {
                FormatSpec s {};
                fn(s);
                return Styled<T>(std::forward<T>(val), s);
            }
        }

        /// 管道适配器包装：支持 `val | mod` 与 `styled | mod` 自动合并
        template<class ConstraintTag, class ApplyFn>
        struct PipeMod {
            ApplyFn apply;
        };

        template<class ConstraintTag, class ApplyFn>
        inline constexpr PipeMod<ConstraintTag, std::decay_t<ApplyFn>> make_pipe(ApplyFn&& fn) noexcept {
            return { std::forward<ApplyFn>(fn) };
        }

        struct AnyConstraint {
            template<class T>
            static constexpr bool ok = true;
        };
        struct FloatConstraint {
            template<class T>
            static constexpr bool ok = IsFloatingValue<T>;
        };
        struct IntConstraint {
            template<class T>
            static constexpr bool ok = IsNonBoolIntegral<T>;
        };
        struct NumericConstraint {
            template<class T>
            static constexpr bool ok = IsNumericValue<T>;
        };
        struct BoolConstraint {
            template<class T>
            static constexpr bool ok = std::same_as<UnderlyingOf<T>, bool>;
        };
    }

    /// 管道运算符：`val | log::precision(2) | log::showpos() | log::internal_pad(10, '0')`
    template<class T, class ConstraintTag, class ApplyFn>
        requires (ConstraintTag::template ok<T>)
    inline constexpr auto operator|(T&& val, const internal::PipeMod<ConstraintTag, ApplyFn>& mod) {
        return internal::apply_spec(std::forward<T>(val), mod.apply);
    }

    // ==================== 浮点格式化（std::floating_point 约束） ====================

    inline constexpr auto precision(int digits = 2) noexcept {
        return internal::make_pipe<internal::FloatConstraint>([digits](FormatSpec& s) {
            s.float_fmt = FloatFmt::Fixed;
            s.precision = digits;
        });
    }
    template<class T> requires internal::IsFloatingValue<T>
    inline constexpr auto precision(T&& v, int digits = 2) {
        return std::forward<T>(v) | precision(digits);
    }

    inline constexpr auto scientific(int digits = 3) noexcept {
        return internal::make_pipe<internal::FloatConstraint>([digits](FormatSpec& s) {
            s.float_fmt = FloatFmt::Scientific;
            s.precision = digits;
        });
    }
    template<class T> requires internal::IsFloatingValue<T>
    inline constexpr auto scientific(T&& v, int digits = 3) {
        return std::forward<T>(v) | scientific(digits);
    }

    inline constexpr auto general(int digits = 6) noexcept {
        return internal::make_pipe<internal::FloatConstraint>([digits](FormatSpec& s) {
            s.float_fmt = FloatFmt::General;
            s.precision = digits;
        });
    }
    template<class T> requires internal::IsFloatingValue<T>
    inline constexpr auto general(T&& v, int digits = 6) {
        return std::forward<T>(v) | general(digits);
    }

    inline constexpr auto hexfloat() noexcept {
        return internal::make_pipe<internal::FloatConstraint>([](FormatSpec& s) {
            s.float_fmt = FloatFmt::Hex;
        });
    }
    template<class T> requires internal::IsFloatingValue<T>
    inline constexpr auto hexfloat(T&& v) {
        return std::forward<T>(v) | hexfloat();
    }

    // ==================== 整数进制与分组（非 bool std::integral 约束） ====================

    inline constexpr auto hex(bool with_prefix = false, bool upper = false) noexcept {
        return internal::make_pipe<internal::IntConstraint>([with_prefix, upper](FormatSpec& s) {
            s.int_base = IntBase::Hex;
            s.show_base = with_prefix;
            if (upper) s.uppercase = true;
        });
    }
    template<class T> requires internal::IsNonBoolIntegral<T>
    inline constexpr auto hex(T&& v, bool with_prefix = false, bool upper = false) {
        return std::forward<T>(v) | hex(with_prefix, upper);
    }

    inline constexpr auto bin(bool with_prefix = false) noexcept {
        return internal::make_pipe<internal::IntConstraint>([with_prefix](FormatSpec& s) {
            s.int_base = IntBase::Bin;
            s.show_base = with_prefix;
        });
    }
    template<class T> requires internal::IsNonBoolIntegral<T>
    inline constexpr auto bin(T&& v, bool with_prefix = false) {
        return std::forward<T>(v) | bin(with_prefix);
    }

    inline constexpr auto oct(bool with_prefix = false) noexcept {
        return internal::make_pipe<internal::IntConstraint>([with_prefix](FormatSpec& s) {
            s.int_base = IntBase::Oct;
            s.show_base = with_prefix;
        });
    }
    template<class T> requires internal::IsNonBoolIntegral<T>
    inline constexpr auto oct(T&& v, bool with_prefix = false) {
        return std::forward<T>(v) | oct(with_prefix);
    }

    inline constexpr auto group(char sep = ',') noexcept {
        return internal::make_pipe<internal::IntConstraint>([sep](FormatSpec& s) {
            s.group_sep = sep;
        });
    }
    template<class T> requires internal::IsNonBoolIntegral<T>
    inline constexpr auto group(T&& v, char sep = ',') {
        return std::forward<T>(v) | group(sep);
    }

    // ==================== 符号、大小写、布尔、指针 ====================

    inline constexpr auto showpos() noexcept {
        return internal::make_pipe<internal::NumericConstraint>([](FormatSpec& s) {
            s.sign = Sign::Plus;
        });
    }
    template<class T> requires internal::IsNumericValue<T>
    inline constexpr auto showpos(T&& v) {
        return std::forward<T>(v) | showpos();
    }

    inline constexpr auto space_sign() noexcept {
        return internal::make_pipe<internal::NumericConstraint>([](FormatSpec& s) {
            s.sign = Sign::Space;
        });
    }
    template<class T> requires internal::IsNumericValue<T>
    inline constexpr auto space_sign(T&& v) {
        return std::forward<T>(v) | space_sign();
    }

    inline constexpr auto upper() noexcept {
        return internal::make_pipe<internal::AnyConstraint>([](FormatSpec& s) {
            s.uppercase = true;
        });
    }
    template<class T>
    inline constexpr auto upper(T&& v) {
        return std::forward<T>(v) | upper();
    }

    inline constexpr auto lower() noexcept {
        return internal::make_pipe<internal::AnyConstraint>([](FormatSpec& s) {
            s.uppercase = false;
        });
    }
    template<class T>
    inline constexpr auto lower(T&& v) {
        return std::forward<T>(v) | lower();
    }

    inline constexpr auto boolalpha() noexcept {
        return internal::make_pipe<internal::BoolConstraint>([](FormatSpec& s) {
            s.bool_fmt = BoolFmt::Alpha;
        });
    }
    template<class T> requires std::same_as<internal::UnderlyingOf<T>, bool>
    inline constexpr auto boolalpha(T&& v) {
        return std::forward<T>(v) | boolalpha();
    }

    inline constexpr auto noboolalpha() noexcept {
        return internal::make_pipe<internal::BoolConstraint>([](FormatSpec& s) {
            s.bool_fmt = BoolFmt::Numeric;
        });
    }
    template<class T> requires std::same_as<internal::UnderlyingOf<T>, bool>
    inline constexpr auto noboolalpha(T&& v) {
        return std::forward<T>(v) | noboolalpha();
    }

    [[nodiscard]] inline constexpr Styled<PtrValue> ptr(const void* p) noexcept {
        return Styled<PtrValue>(PtrValue { p }, FormatSpec {});
    }

    // ==================== 宽度、对齐、截断、包裹与转义 ====================

    inline constexpr auto width(std::size_t w, char fill_ch = ' ') noexcept {
        return internal::make_pipe<internal::AnyConstraint>([w, fill_ch](FormatSpec& s) {
            s.width = w;
            s.fill = fill_ch;
        });
    }
    template<class T, std::integral W>
        requires (!std::same_as<std::remove_cvref_t<W>, char>)
    inline constexpr auto width(T&& v, W w) {
        return std::forward<T>(v) | width(static_cast<std::size_t>(w), ' ');
    }
    template<class T>
    inline constexpr auto width(T&& v, std::size_t w, char fill_ch) {
        return std::forward<T>(v) | width(w, fill_ch);
    }

    inline constexpr auto left(std::size_t w, char fill_ch = ' ') noexcept {
        return internal::make_pipe<internal::AnyConstraint>([w, fill_ch](FormatSpec& s) {
            s.width = w;
            s.fill = fill_ch;
            s.align = Align::Left;
        });
    }
    template<class T, std::integral W>
        requires (!std::same_as<std::remove_cvref_t<W>, char>)
    inline constexpr auto left(T&& v, W w) {
        return std::forward<T>(v) | left(static_cast<std::size_t>(w), ' ');
    }
    template<class T>
    inline constexpr auto left(T&& v, std::size_t w, char fill_ch) {
        return std::forward<T>(v) | left(w, fill_ch);
    }

    inline constexpr auto right(std::size_t w, char fill_ch = ' ') noexcept {
        return internal::make_pipe<internal::AnyConstraint>([w, fill_ch](FormatSpec& s) {
            s.width = w;
            s.fill = fill_ch;
            s.align = Align::Right;
        });
    }
    template<class T, std::integral W>
        requires (!std::same_as<std::remove_cvref_t<W>, char>)
    inline constexpr auto right(T&& v, W w) {
        return std::forward<T>(v) | right(static_cast<std::size_t>(w), ' ');
    }
    template<class T>
    inline constexpr auto right(T&& v, std::size_t w, char fill_ch) {
        return std::forward<T>(v) | right(w, fill_ch);
    }

    inline constexpr auto center(std::size_t w, char fill_ch = ' ') noexcept {
        return internal::make_pipe<internal::AnyConstraint>([w, fill_ch](FormatSpec& s) {
            s.width = w;
            s.fill = fill_ch;
            s.align = Align::Center;
        });
    }
    template<class T, std::integral W>
        requires (!std::same_as<std::remove_cvref_t<W>, char>)
    inline constexpr auto center(T&& v, W w) {
        return std::forward<T>(v) | center(static_cast<std::size_t>(w), ' ');
    }
    template<class T>
    inline constexpr auto center(T&& v, std::size_t w, char fill_ch) {
        return std::forward<T>(v) | center(w, fill_ch);
    }

    inline constexpr auto internal_pad(std::size_t w, char fill_ch = '0') noexcept {
        return internal::make_pipe<internal::AnyConstraint>([w, fill_ch](FormatSpec& s) {
            s.width = w;
            s.fill = fill_ch;
            s.align = Align::Internal;
        });
    }
    template<class T, std::integral W>
        requires (!std::same_as<std::remove_cvref_t<W>, char>)
    inline constexpr auto internal_pad(T&& v, W w) {
        return std::forward<T>(v) | internal_pad(static_cast<std::size_t>(w), '0');
    }
    template<class T>
    inline constexpr auto internal_pad(T&& v, std::size_t w, char fill_ch) {
        return std::forward<T>(v) | internal_pad(w, fill_ch);
    }

    /// 兼容简写：pad(v, w, fill, align_right)
    template<class T>
    inline constexpr auto pad(T&& v, std::size_t w, char fill_ch = ' ', bool align_right = false) {
        return align_right ? right(std::forward<T>(v), w, fill_ch)
                           : left(std::forward<T>(v), w, fill_ch);
    }

    inline constexpr auto max_width(std::size_t limit, std::string_view ell = "...") noexcept {
        return internal::make_pipe<internal::AnyConstraint>([limit, ell](FormatSpec& s) {
            s.max_width = limit;
            s.ellipsis = ell;
        });
    }
    template<class T, std::integral W>
        requires (!std::same_as<std::remove_cvref_t<W>, char>)
    inline constexpr auto max_width(T&& v, W limit) {
        return std::forward<T>(v) | max_width(static_cast<std::size_t>(limit), "...");
    }
    template<class T>
    inline constexpr auto max_width(T&& v, std::size_t limit, std::string_view ell) {
        return std::forward<T>(v) | max_width(limit, ell);
    }

    /// omit 别名（等价 max_width）
    inline constexpr auto omit(std::size_t limit, std::string_view ell = "...") noexcept {
        return max_width(limit, ell);
    }
    template<class T, std::integral W>
        requires (!std::same_as<std::remove_cvref_t<W>, char>)
    inline constexpr auto omit(T&& v, W limit) {
        return max_width(std::forward<T>(v), limit);
    }
    template<class T>
    inline constexpr auto omit(T&& v, std::size_t limit, std::string_view ell) {
        return max_width(std::forward<T>(v), limit, ell);
    }

    inline constexpr auto quote(char q = '"') noexcept {
        return internal::make_pipe<internal::AnyConstraint>([q](FormatSpec& s) {
            s.quote_char = q;
        });
    }
    template<class T>
    inline constexpr auto quote(T&& v, char q = '"') {
        return std::forward<T>(v) | quote(q);
    }

    inline constexpr auto escape() noexcept {
        return internal::make_pipe<internal::AnyConstraint>([](FormatSpec& s) {
            s.escape = true;
        });
    }
    template<class T>
    inline constexpr auto escape(T&& v) {
        return std::forward<T>(v) | escape();
    }

    /// 擦除流缓冲末尾若干字符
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

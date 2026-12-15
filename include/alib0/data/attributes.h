#pragma once

#include <alib0/attributes.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <meta>
#include <string_view>
#include <utility>

namespace alib0 {

    /// Data / Validator 专属反射注解（通用注解定义于 <alib0/attributes.h>）
    namespace attr {

        // ==================== Data/Validator 零括号标签注解 ====================

        struct OverrideConflictTag {};
        struct StrictTag {};
        struct OmitEmptyTag {};

        inline constexpr OverrideConflictTag override_conflict {};
        inline constexpr StrictTag strict {};
        inline constexpr OmitEmptyTag omit_empty {};

        // ==================== Data/Validator CTAD 参数化注解 ====================

        /// 下界约束：`[[=alib0::attr::min(1)]]`
        struct min {
            double value;
            constexpr explicit min(double v) noexcept : value(v) {}
        };

        /// 上界约束：`[[=alib0::attr::max(100)]]`
        struct max {
            double value;
            constexpr explicit max(double v) noexcept : value(v) {}
        };

        /// 范围约束：`[[=alib0::attr::range(1, 65535)]]`
        struct range {
            double lo;
            double hi;
            constexpr range(double min_v, double max_v) noexcept : lo(min_v), hi(max_v) {}
        };

        /// 附加统一 Validator DSL 规则串：`[[=alib0::attr::rule("min(1) | max(16)")]]`
        template<std::size_t N>
        struct rule {
            FixedString<N> expr;
            constexpr rule(const char (&s)[N]) noexcept : expr(s) {}
            [[nodiscard]] constexpr std::string_view view() const noexcept { return expr.view(); }
        };
        template<std::size_t N>
        rule(const char (&)[N]) -> rule<N>;

        /// 自定义校验钩子：支持 0~N 个字符串参数，如 `[[=attr::check("is_email")]]`、`[[=attr::check("between", "a", "z")]]`
        template<std::size_t MN, std::size_t... ANs>
        struct check {
            FixedString<MN> method;
            internal::StructuralTuple<FixedString<ANs>...> args;
            static constexpr std::size_t arg_count = sizeof...(ANs);

            constexpr check(const char (&m)[MN], const char (&...as)[ANs]) noexcept
                : method(m), args(FixedString<ANs>(as)...) {}

            template<std::size_t I>
            [[nodiscard]] constexpr std::string_view arg() const noexcept {
                return args.template get<I>().view();
            }
        };
        template<std::size_t MN, std::size_t... ANs>
        check(const char (&m)[MN], const char (&...as)[ANs]) -> check<MN, ANs...>;

        /// 容器元素注解穿透：`[[=alib0::attr::element_attr(alib0::attr::min(1), alib0::attr::max(16))]]`
        template<class... Attrs>
        struct element_attr {
            internal::StructuralTuple<Attrs...> attrs;
            static constexpr std::size_t count = sizeof...(Attrs);

            constexpr element_attr(Attrs... as) noexcept : attrs(as...) {}

            consteval std::array<std::meta::info, sizeof...(Attrs)> to_reflections() const {
                return [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                    return std::array<std::meta::info, sizeof...(Attrs)>{
                        std::meta::reflect_constant(attrs.template get<Is>())...
                    };
                }(std::make_index_sequence<sizeof...(Attrs)>{});
            }
        };
        template<class... Attrs>
        element_attr(Attrs...) -> element_attr<Attrs...>;

    } // namespace attr

} // namespace alib0

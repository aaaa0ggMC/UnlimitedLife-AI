#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <meta>
#include <string_view>
#include <utility>

namespace alib0 {

    /// 编译期结构化定长字符串（满足 C++26 P3394 注解 StructuralType 要求）
    template<std::size_t N>
    struct FixedString {
        char data[N] {};

        constexpr FixedString(const char (&str)[N]) noexcept {
            for (std::size_t i = 0; i < N; ++i) {
                data[i] = str[i];
            }
        }

        [[nodiscard]] constexpr std::string_view view() const noexcept {
            return std::string_view(data, N > 0 ? N - 1 : 0);
        }

        [[nodiscard]] constexpr const char* c_str() const noexcept {
            return data;
        }

        [[nodiscard]] constexpr std::size_t size() const noexcept {
            return N > 0 ? N - 1 : 0;
        }
    };

    template<std::size_t N>
    FixedString(const char (&)[N]) -> FixedString<N>;

    namespace internal {

        /// 满足 StructuralType 的编译期轻量元组（用于可变参注解）
        template<class... Ts>
        struct StructuralTuple {};

        template<class T, class... Rest>
        struct StructuralTuple<T, Rest...> {
            T head;
            [[no_unique_address]] StructuralTuple<Rest...> tail;

            constexpr StructuralTuple(T h, Rest... r) noexcept : head(h), tail(r...) {}

            static constexpr std::size_t size() noexcept { return 1 + sizeof...(Rest); }

            template<std::size_t I>
            [[nodiscard]] constexpr const auto& get() const noexcept {
                if constexpr (I == 0) {
                    return head;
                } else {
                    return tail.template get<I - 1>();
                }
            }
        };

        template<>
        struct StructuralTuple<> {
            static constexpr std::size_t size() noexcept { return 0; }
        };

    } // namespace internal

    /// C++26 [[=alib0::attr::...]] 统一反射注解命名空间
    /// - 全部采用结构化值 + CTAD / inline constexpr 标签，消除冗长尖括号与多层子命名空间
    namespace attr {

        /// 跳过作用域位掩码
        enum class Scope : std::uint8_t {
            None        = 0,
            Serialize   = 1 << 0,
            Deserialize = 1 << 1,
            Schema      = 1 << 2,
            All         = Serialize | Deserialize | Schema
        };

        [[nodiscard]] constexpr Scope operator|(Scope a, Scope b) noexcept {
            return static_cast<Scope>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
        }

        [[nodiscard]] constexpr bool has_scope(Scope mask, Scope flag) noexcept {
            return (static_cast<std::uint8_t>(mask) & static_cast<std::uint8_t>(flag)) != 0;
        }

        // ==================== 零括号标签注解（inline constexpr） ====================

        struct Skip {
            Scope scope = Scope::All;
        };
        struct OptionalTag {};
        struct RequiredTag {};
        struct OverrideConflictTag {};
        struct StrictTag {};
        struct OmitEmptyTag {};

        inline constexpr Skip skip { Scope::All };
        inline constexpr Skip skip_serialize { Scope::Serialize };
        inline constexpr Skip skip_deserialize { Scope::Deserialize };
        inline constexpr Skip skip_schema { Scope::Schema };

        inline constexpr OptionalTag optional {};
        inline constexpr RequiredTag required {};
        inline constexpr OverrideConflictTag override_conflict {};
        inline constexpr StrictTag strict {};
        inline constexpr OmitEmptyTag omit_empty {};

        // ==================== CTAD 参数化注解 ====================

        /// 字段重命名：`[[=alib0::attr::rename("user_id")]]`
        template<std::size_t N>
        struct rename {
            FixedString<N> name;
            constexpr rename(const char (&s)[N]) noexcept : name(s) {}
            [[nodiscard]] constexpr std::string_view view() const noexcept { return name.view(); }
        };
        template<std::size_t N>
        rename(const char (&)[N]) -> rename<N>;

        /// 反序列化别名：支持单别名 `[[=attr::alias("uid")]]`、多别名 `[[=attr::alias("uid", "id")]]` 或叠加多个注解
        template<std::size_t... Ns>
        struct alias {
            internal::StructuralTuple<FixedString<Ns>...> names;
            constexpr alias(const char (&...ss)[Ns]) noexcept : names(FixedString<Ns>(ss)...) {}
            static constexpr std::size_t count = sizeof...(Ns);

            template<std::size_t I>
            [[nodiscard]] constexpr std::string_view get() const noexcept {
                return names.template get<I>().view();
            }
        };
        template<std::size_t... Ns>
        alias(const char (&...ss)[Ns]) -> alias<Ns...>;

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

        /// Schema 默认值注入：`[[=alib0::attr::default_val(8080)]]` 或 `[[=alib0::attr::default_val("127.0.0.1")]]`
        template<class T>
        struct default_val {
            T value;
            constexpr explicit default_val(T v) noexcept : value(v) {}
        };
        template<std::size_t N>
        struct default_val<FixedString<N>> {
            FixedString<N> value;
            constexpr explicit default_val(const char (&s)[N]) noexcept : value(s) {}
        };
        template<std::size_t N>
        default_val(const char (&)[N]) -> default_val<FixedString<N>>;
        template<class T>
        default_val(T) -> default_val<T>;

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

}

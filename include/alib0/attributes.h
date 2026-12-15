#pragma once

#include <cstddef>
#include <cstdint>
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

    /// C++26 [[=alib0::attr::...]] 通用反射注解命名空间（无模块依赖，供 data / command 等模块共用）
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

        // ==================== 通用零括号标签注解 ====================

        struct Skip {
            Scope scope = Scope::All;
        };
        struct OptionalTag {};
        struct RequiredTag {};

        inline constexpr Skip skip { Scope::All };
        inline constexpr Skip skip_serialize { Scope::Serialize };
        inline constexpr Skip skip_deserialize { Scope::Deserialize };
        inline constexpr Skip skip_schema { Scope::Schema };

        inline constexpr OptionalTag optional {};
        inline constexpr RequiredTag required {};

        // ==================== 通用 CTAD 参数化注解 ====================

        /// 字段/选项重命名：`[[=alib0::attr::rename("user_id")]]`
        template<std::size_t N>
        struct rename {
            FixedString<N> name;
            constexpr rename(const char (&s)[N]) noexcept : name(s) {}
            [[nodiscard]] constexpr std::string_view view() const noexcept { return name.view(); }
        };
        template<std::size_t N>
        rename(const char (&)[N]) -> rename<N>;

        /// 多别名：`[[=alib0::attr::alias("uid", "id")]]`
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

        /// 默认值注入：`[[=alib0::attr::default_val(8080)]]` 或 `[[=alib0::attr::default_val("127.0.0.1")]]`
        template<class T>
        struct default_val {
            T value;
            constexpr explicit default_val(T v) noexcept : value(std::move(v)) {}
        };
        template<std::size_t N>
        struct default_val<FixedString<N>> {
            FixedString<N> value;
            constexpr explicit default_val(const char (&s)[N]) noexcept : value(s) {}
            constexpr explicit default_val(FixedString<N> s) noexcept : value(s) {}
        };
        template<std::size_t N>
        default_val(const char (&)[N]) -> default_val<FixedString<N>>;
        template<class T>
        default_val(T) -> default_val<T>;

        /// 短名注解（如 CLI 短选项）：`[[=alib0::attr::short_name('p')]]`
        struct short_name {
            char value { '\0' };
            constexpr explicit short_name(char c) noexcept : value(c) {}
        };

        /// 人类可读描述注解：`[[=alib0::attr::desc("Listen port")]]`
        template<std::size_t N>
        struct desc {
            FixedString<N> text;
            constexpr desc(const char (&s)[N]) noexcept : text(s) {}
            [[nodiscard]] constexpr std::string_view view() const noexcept { return text.view(); }
        };
        template<std::size_t N>
        desc(const char (&)[N]) -> desc<N>;

        /// 值占位名注解（如帮助文档显示 `<PORT>`）：`[[=alib0::attr::value_name("PORT")]]`
        template<std::size_t N>
        struct value_name {
            FixedString<N> text;
            constexpr value_name(const char (&s)[N]) noexcept : text(s) {}
            [[nodiscard]] constexpr std::string_view view() const noexcept { return text.view(); }
        };
        template<std::size_t N>
        value_name(const char (&)[N]) -> value_name<N>;

    } // namespace attr

} // namespace alib0

#pragma once

#include <meta>
#include <string_view>
#include <type_traits>

namespace alib0 {

    /// C++26 静态反射：将任意枚举值转换为其枚举项标识符名称（零分配、constexpr）
    template<class E>
        requires std::is_enum_v<std::remove_cvref_t<E>>
    [[nodiscard]] constexpr std::string_view enum_name(
        E value,
        std::string_view fallback = "unknown"
    ) noexcept {
        using EnumT = std::remove_cvref_t<E>;
        template for (
            constexpr auto e :
            std::define_static_array(std::meta::enumerators_of(^^EnumT))
        ) {
            if (value == [:e:]) {
                return std::meta::identifier_of(e);
            }
        }
        return fallback;
    }

    /// C++26 静态反射：获取类型的可读名称（-fno-rtti 下可用，constexpr）
    template<class T>
    [[nodiscard]] constexpr std::string_view reflect_type_name() noexcept {
        return std::meta::display_string_of(^^std::remove_cvref_t<T>);
    }

}

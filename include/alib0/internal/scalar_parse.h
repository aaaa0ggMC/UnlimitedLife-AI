#pragma once

#include <concepts>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>

namespace alib0 {

    /// 通用类字符串概念（可转换为 std::string_view 且非 nullptr_t；登记于 REGISTRY.md）
    template<class T>
    concept IsStringLike =
        std::convertible_to<T, std::string_view> &&
        !std::same_as<std::remove_cvref_t<T>, std::nullptr_t>;

    namespace internal {

        [[nodiscard]] std::optional<std::int64_t> parse_i64_exact(std::string_view sv) noexcept;
        [[nodiscard]] std::optional<double> parse_f64_exact(std::string_view sv) noexcept;
        [[nodiscard]] std::optional<bool> parse_bool_exact(std::string_view sv) noexcept;

    } // namespace internal

} // namespace alib0

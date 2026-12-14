#pragma once

#include <cstddef>
#include <functional>
#include <memory_resource>
#include <string>
#include <string_view>

namespace alib0::internal {

    struct TransparentStringHash {
        using is_transparent = void;

        [[nodiscard]] inline std::size_t operator()(std::string_view sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
        [[nodiscard]] inline std::size_t operator()(const std::string& s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
        [[nodiscard]] inline std::size_t operator()(const std::pmr::string& s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };

    struct TransparentStringEqual {
        using is_transparent = void;

        [[nodiscard]] inline bool operator()(std::string_view a, std::string_view b) const noexcept {
            return a == b;
        }
    };

}

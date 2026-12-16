#include "color_utils.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace lua_painter {

    using ave0::u8;
    using ave0::strokes::Color;

    std::optional<Color> parse_hex_color(std::string_view hex) noexcept {
        if (!hex.empty() && hex.front() == '#') {
            hex.remove_prefix(1);
        }
        auto nibble = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
            if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
            return -1;
        };
        auto byte_at = [&](std::size_t pos) -> int {
            const int hi = nibble(hex[pos]);
            const int lo = nibble(hex[pos + 1]);
            return (hi < 0 || lo < 0) ? -1 : ((hi << 4) | lo);
        };

        if (hex.size() == 3 || hex.size() == 4) {
            const int r = nibble(hex[0]);
            const int g = nibble(hex[1]);
            const int b = nibble(hex[2]);
            const int a = (hex.size() == 4) ? nibble(hex[3]) : 15;
            if (r < 0 || g < 0 || b < 0 || a < 0) return std::nullopt;
            return Color {
                static_cast<u8>(r * 17),
                static_cast<u8>(g * 17),
                static_cast<u8>(b * 17),
                static_cast<u8>(a * 17)
            };
        }
        if (hex.size() == 6 || hex.size() == 8) {
            const int r = byte_at(0);
            const int g = byte_at(2);
            const int b = byte_at(4);
            const int a = (hex.size() == 8) ? byte_at(6) : 255;
            if (r < 0 || g < 0 || b < 0 || a < 0) return std::nullopt;
            return Color {
                static_cast<u8>(r),
                static_cast<u8>(g),
                static_cast<u8>(b),
                static_cast<u8>(a)
            };
        }
        return std::nullopt;
    }

    Color hsv_to_color(double h, double s, double v, double a) noexcept {
        h = std::fmod(h, 360.0);
        if (h < 0.0) h += 360.0;
        s = std::clamp(s, 0.0, 1.0);
        v = std::clamp(v, 0.0, 1.0);
        a = std::clamp(a, 0.0, 1.0);

        const double c = v * s;
        const double x = c * (1.0 - std::abs(std::fmod(h / 60.0, 2.0) - 1.0));
        const double m = v - c;
        double r = 0.0, g = 0.0, b = 0.0;
        if (h < 60.0)       { r = c; g = x; b = 0; }
        else if (h < 120.0) { r = x; g = c; b = 0; }
        else if (h < 180.0) { r = 0; g = c; b = x; }
        else if (h < 240.0) { r = 0; g = x; b = c; }
        else if (h < 300.0) { r = x; g = 0; b = c; }
        else                { r = c; g = 0; b = x; }

        return Color {
            static_cast<u8>(std::clamp((r + m) * 255.0, 0.0, 255.0)),
            static_cast<u8>(std::clamp((g + m) * 255.0, 0.0, 255.0)),
            static_cast<u8>(std::clamp((b + m) * 255.0, 0.0, 255.0)),
            static_cast<u8>(std::clamp(a * 255.0, 0.0, 255.0))
        };
    }

    Color decode_color_arg(const alib0::lua::Object& obj, Color fallback) {
        if (obj.is_string()) {
            if (auto sv = obj.as<std::string>()) {
                if (auto c = parse_hex_color(*sv)) {
                    return *c;
                }
            }
            return fallback;
        }
        return obj.as_or<Color>(fallback);
    }

} // namespace lua_painter

#pragma once

#include <alib0/lua.h>
#include <ave0/image/strokes.h>

#include <optional>
#include <string_view>

namespace lua_painter {

    /// 十六进制色码解析：支持 `#RGB` / `#RGBA` / `#RRGGBB` / `#RRGGBBAA`
    [[nodiscard]] std::optional<ave0::strokes::Color> parse_hex_color(std::string_view hex) noexcept;

    /// HSV(h in [0, 360), s/v/a in [0, 1]) -> RGBA8
    [[nodiscard]] ave0::strokes::Color hsv_to_color(double h, double s, double v, double a = 1.0) noexcept;

    /// 统一解码 Lua 传入的颜色参数（支持 `"#rrggbb[aa]"` 字符串或 `{r,g,b,a}` 表）
    [[nodiscard]] ave0::strokes::Color decode_color_arg(
        const alib0::lua::Object& obj,
        ave0::strokes::Color fallback = ave0::strokes::Color::White()
    );

} // namespace lua_painter

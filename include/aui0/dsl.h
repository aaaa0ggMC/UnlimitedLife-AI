#pragma once

#include <alib0/dsl.h>
#include <alib0/error.h>
#include <alib0/io.h>
#include <aui0/ui/types.h>

#include <string_view>

namespace aui0::dsl {

    /// 解析单条 CSS 风格颜色字符串（#rgb/#rgba/#rrggbb/#rrggbbaa/rgb()/rgba()/rgb(r g b / a%)/transparent）。
    [[nodiscard]] bool parse_color(std::string_view text, ui::Color& out) noexcept;

    namespace internal {
        struct Runtime;
    }

} // namespace aui0::dsl

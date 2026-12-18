#pragma once

#include <aui0/layout/kernel.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace aui0::ui {

    /// 内置 8x8 ASCII 位图字体基线尺寸（零外部字体依赖，保证 headless 与单测确定性）。
    inline constexpr int builtin_glyph_width = 8;
    inline constexpr int builtin_glyph_height = 8;

    /// 返回字符 ch 第 row 行（0..7）的 8-bit 像素掩码；bit 7（0x80）为最左像素。
    /// 非 ASCII 可打印字符回退为方框占位符。
    [[nodiscard]] std::uint8_t builtin_glyph_row(char ch, int row) noexcept;

    /// 文本换行后的单行切片（指向原始 std::string_view）。
    struct TextLine {
        std::size_t offset {};
        std::size_t length {};
    };

    /// 按与渲染器完全一致的规则逐行切分文本（支持 '\n' 与超宽折行），每行调用 emit(TextLine)。
    /// max_width <= 0 或为 +inf 或 !wrap 时不按宽折行，仅按 '\n' 切分。无堆分配、无递归。
    template<class Emit>
    void for_each_text_line(std::string_view text, float scale, bool wrap, float max_width, Emit&& emit) noexcept {
        const float cell_w = scale > 0.0f ? static_cast<float>(builtin_glyph_width) * scale : 0.0f;
        const bool do_wrap = wrap && cell_w > 0.0f && max_width > 0.0f && max_width < 1e20f;
        const std::size_t max_cols = do_wrap
            ? std::max<std::size_t>(1, static_cast<std::size_t>(max_width / cell_w))
            : text.size() + 1;

        std::size_t pos = 0;
        const std::size_t n = text.size();
        while (pos <= n) {
            std::size_t nl = pos;
            while (nl < n && text[nl] != '\n') ++nl;
            if (nl == pos) {
                emit(TextLine{pos, 0});
                pos = nl + 1;
                if (pos > n) break;
                continue;
            }
            std::size_t seg = pos;
            while (seg < nl) {
                const std::size_t rem = nl - seg;
                if (rem <= max_cols) {
                    emit(TextLine{seg, rem});
                    break;
                }
                // 优先在空格处断行，避免截断单词；无空格则硬折行。
                std::size_t cut = seg + max_cols;
                std::size_t space = cut;
                while (space > seg && text[space - 1] != ' ') --space;
                if (space > seg) {
                    std::size_t len = space - seg;
                    while (len > 0 && text[seg + len - 1] == ' ') --len;
                    emit(TextLine{seg, len});
                    seg = space;
                    while (seg < nl && text[seg] == ' ') ++seg;
                } else {
                    emit(TextLine{seg, max_cols});
                    seg = cut;
                }
            }
            if (nl == n) break;
            pos = nl + 1;
        }
    }

    /// 测量文本在给定 max_width 下的包围尺寸（无堆分配、无递归）。
    [[nodiscard]] layout::Size measure_text(std::string_view text, float scale, float line_height,
                                            bool wrap, float max_width) noexcept;

} // namespace aui0::ui

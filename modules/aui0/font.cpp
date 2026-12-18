#include <aui0/ui/font.h>

#include <cmath>

namespace aui0::ui {
    namespace {
        // 从高字节到低字节依次为顶行到底行，每行最高位在左。
        constexpr std::uint64_t glyphs[] = {
            0x0000000000000000, 0x1818181818001800, 0x3636240000000000, 0x24247e247e242400, // space ! " #
            0x083e483c127c0800, 0x6264081020464600, 0x30484830524c3200, 0x1818100000000000, // $ % & '
            0x0c10202020100c00, 0x3010080808103000, 0x0024187e18240000, 0x0010107c10100000, // ( ) * +
            0x0000000000181810, 0x0000007e00000000, 0x0000000000181800, 0x0204081020404000, // , - . /
            0x3c42464a52623c00, 0x1030501010107c00, 0x3c42020c30407e00, 0x3c42021c02423c00, // 0123
            0x040c1424447e0400, 0x7e407c0202423c00, 0x1c20407c42423c00, 0x7e02040810101000, // 4567
            0x3c42423c42423c00, 0x3c42423e02043800, 0x0018180018180000, 0x0018180018181000, // 89 : ;
            0x0408102010080400, 0x00007e007e000000, 0x2010080408102000, 0x3c42020c10001000, // < = > ?
            0x3c425a565c403c00, 0x182442427e424200, 0x7c42427c42427c00, 0x3c42404040423c00, // @ABC
            0x7844424242447800, 0x7e40407c40407e00, 0x7e40407c40404000, 0x3c42404e42423c00, // DEFG
            0x4242427e42424200, 0x3e08080808083e00, 0x1e04040404443800, 0x4244487048444200, // HIJK
            0x4040404040407e00, 0x42665a5a42424200, 0x4262524a46424200, 0x3c42424242423c00, // LMNO
            0x7c42427c40404000, 0x3c4242424a443a00, 0x7c42427c48444200, 0x3c42403c02423c00, // PQRS
            0x7f08080808080800, 0x4242424242423c00, 0x4242424224241800, 0x4242425a5a664200, // TUVW
            0x4242241824424200, 0x4141221408080800, 0x7e02040810207e00, 0x3c20202020203c00, // XYZ [
            0x4020100804020200, 0x3c04040404043c00, 0x1028440000000000, 0x000000000000007e, // backslash ] ^ _
            0x2010080000000000, 0x00003c023e423e00, 0x40407c4242427c00, 0x00003c4240423c00, // `abc
            0x02023e4242423e00, 0x00003c427e403c00, 0x0c12107c10101000, 0x00003e42423e023c, // defg
            0x40407c4242424200, 0x0800180808081c00, 0x04000c0404044438, 0x4040444870484400, // hijk
            0x1808080808081c00, 0x0000764949494900, 0x00007c4242424200, 0x00003c4242423c00, // lmno
            0x00007c42427c4040, 0x00003e42423e0202, 0x00005c6240404000, 0x00003e403c027c00, // pqrs
            0x10107c1010120c00, 0x0000424242423e00, 0x0000424242241800, 0x0000414949493600, // tuvw
            0x0000422418244200, 0x00004242423e023c, 0x00007e0410207e00, 0x0c10102010100c00, // xyz {
            0x0808080808080800, 0x3008080408083000, 0x0000324c00000000, // | } ~
        };
        static_assert(sizeof(glyphs) / sizeof(*glyphs) == 95);
    }

    std::uint8_t builtin_glyph_row(char ch, int row) noexcept {
        if (row < 0 || row >= 8) return 0;
        const auto bits = ch >= ' ' && ch <= '~' ? glyphs[ch - ' '] : 0x7e42424242427e00ULL;
        return static_cast<std::uint8_t>(bits >> (8 * (7 - row)));
    }

    layout::Size measure_text(std::string_view text, float scale, float line_height,
                              bool wrap, float max_width) noexcept {
        if (text.empty() || !std::isfinite(scale) || scale <= 0) return {};
        const float lh = std::isfinite(line_height) && line_height > 0 ? line_height : 1.f;
        std::size_t max_len = 0, lines = 0;
        for_each_text_line(text, scale, wrap, max_width, [&](TextLine line) {
            max_len = std::max(max_len, line.length);
            ++lines;
        });
        return {max_len * 8.f * scale, lines * 8.f * scale * lh};
    }
} // namespace aui0::ui

#include <alib0/extra/table.h>

#include <algorithm>

namespace alib0::table {

    namespace {

        [[nodiscard]] inline bool is_combining_mark(std::uint32_t cp) noexcept {
            return (cp >= 0x0300 && cp <= 0x036F) ||
                   (cp >= 0x1AB0 && cp <= 0x1AFF) ||
                   (cp >= 0x1DC0 && cp <= 0x1DFF) ||
                   (cp >= 0x20D0 && cp <= 0x20FF) ||
                   (cp >= 0xFE00 && cp <= 0xFE0F) || // Variation Selectors
                   (cp >= 0xFE20 && cp <= 0xFE2F);
        }

        [[nodiscard]] inline std::uint32_t decode_utf8(
            const unsigned char*& p,
            const unsigned char* end
        ) noexcept {
            const unsigned char c = *p++;
            if (c < 0x80) return c;
            const auto is_cont = [](unsigned char b) noexcept { return (b & 0xC0) == 0x80; };
            if ((c & 0xE0) == 0xC0 && c >= 0xC2 && p < end && is_cont(*p)) {
                return ((static_cast<std::uint32_t>(c & 0x1F)) << 6) | static_cast<std::uint32_t>(*p++ & 0x3F);
            }
            if ((c & 0xF0) == 0xE0 && p + 1 < end && is_cont(p[0]) && is_cont(p[1])) {
                const std::uint32_t res =
                    ((static_cast<std::uint32_t>(c & 0x0F)) << 12) |
                    ((static_cast<std::uint32_t>(p[0] & 0x3F)) << 6) |
                    static_cast<std::uint32_t>(p[1] & 0x3F);
                if (res >= 0x800 && !(res >= 0xD800 && res <= 0xDFFF)) {
                    p += 2;
                    return res;
                }
            }
            if ((c & 0xF8) == 0xF0 && p + 2 < end && is_cont(p[0]) && is_cont(p[1]) && is_cont(p[2])) {
                const std::uint32_t res =
                    ((static_cast<std::uint32_t>(c & 0x07)) << 18) |
                    ((static_cast<std::uint32_t>(p[0] & 0x3F)) << 12) |
                    ((static_cast<std::uint32_t>(p[1] & 0x3F)) << 6) |
                    static_cast<std::uint32_t>(p[2] & 0x3F);
                if (res >= 0x10000 && res <= 0x10FFFF) {
                    p += 3;
                    return res;
                }
            }
            return 0xFFFD;
        }

        [[nodiscard]] inline std::size_t codepoint_width(std::uint32_t cp) noexcept {
            if (cp < 32 || (cp >= 0x7F && cp < 0xA0)) {
                return 0;
            }
            if ((cp >= 0x1100 && cp <= 0x115F) ||
                (cp >= 0x2E80 && cp <= 0xA4CF && cp != 0x303F) ||
                (cp >= 0xAC00 && cp <= 0xD7A3) ||
                (cp >= 0xF900 && cp <= 0xFAFF) ||
                (cp >= 0xFE10 && cp <= 0xFE19) ||
                (cp >= 0xFF00 && cp <= 0xFF60) ||
                (cp >= 0xFFE0 && cp <= 0xFFE6) ||
                (cp >= 0x1F000 && cp <= 0x1FAFF) ||
                (cp >= 0x20000 && cp <= 0x3FFFD)) {
                return 2;
            }
            return 1;
        }

        /// 跳过 ANSI CSI 转义序列（如 "\033[31;1m"），返回是否命中
        inline bool skip_ansi_csi(const unsigned char*& p, const unsigned char* end) noexcept {
            if (p + 1 < end && p[0] == 0x1B && p[1] == '[') {
                p += 2;
                while (p < end && (*p < 0x40 || *p > 0x7E)) {
                    ++p;
                }
                if (p < end) {
                    ++p;
                }
                return true;
            }
            return false;
        }

        [[nodiscard]] inline int color_to_sgr(Color c, bool is_bg) noexcept {
            const int base = is_bg ? 40 : 30;
            const int bright_base = is_bg ? 100 : 90;
            switch (c) {
            case Color::Black:         return base + 0;
            case Color::Red:           return base + 1;
            case Color::Green:         return base + 2;
            case Color::Yellow:        return base + 3;
            case Color::Blue:          return base + 4;
            case Color::Magenta:       return base + 5;
            case Color::Cyan:          return base + 6;
            case Color::White:         return base + 7;
            case Color::BrightBlack:   return bright_base + 0;
            case Color::BrightRed:     return bright_base + 1;
            case Color::BrightGreen:   return bright_base + 2;
            case Color::BrightYellow:  return bright_base + 3;
            case Color::BrightBlue:    return bright_base + 4;
            case Color::BrightMagenta: return bright_base + 5;
            case Color::BrightCyan:    return bright_base + 6;
            case Color::BrightWhite:   return bright_base + 7;
            case Color::None:
            default:                   return 0;
            }
        }

    } // namespace

    // ==================== AnsiStyle ====================

    std::uint64_t AnsiStyle::merge_payload(std::uint64_t prev_payload, std::uint64_t next_payload) noexcept {
        const AnsiStyle next = unpack(next_payload);
        if (next.is_reset) {
            return 0ULL;
        }
        const AnsiStyle prev = unpack(prev_payload);
        if (prev.is_reset) {
            return next_payload;
        }
        const AnsiStyle merged {
            .fg = (next.fg != Color::None) ? next.fg : prev.fg,
            .bg = (next.bg != Color::None) ? next.bg : prev.bg,
            .style = prev.style | next.style,
            .is_reset = false
        };
        return merged.pack();
    }

    void AnsiStyle::append_ansi(std::uint64_t payload, std::pmr::string& out) {
        const AnsiStyle st = unpack(payload);
        if (st.is_reset) {
            out.append("\033[0m");
            return;
        }

        out.append("\033[");
        bool first = true;
        const auto push_code = [&](int code) {
            if (!first) {
                out.push_back(';');
            }
            first = false;
            std::format_to(std::back_inserter(out), "{}", code);
        };

        const auto mask = static_cast<std::uint8_t>(st.style);
        if (mask & static_cast<std::uint8_t>(Style::Bold))      push_code(1);
        if (mask & static_cast<std::uint8_t>(Style::Dim))       push_code(2);
        if (mask & static_cast<std::uint8_t>(Style::Italic))    push_code(3);
        if (mask & static_cast<std::uint8_t>(Style::Underline)) push_code(4);
        if (mask & static_cast<std::uint8_t>(Style::Blink))     push_code(5);
        if (mask & static_cast<std::uint8_t>(Style::Inverse))   push_code(7);
        if (mask & static_cast<std::uint8_t>(Style::Strike))    push_code(9);

        if (const int fg_code = color_to_sgr(st.fg, false); fg_code != 0) {
            push_code(fg_code);
        }
        if (const int bg_code = color_to_sgr(st.bg, true); bg_code != 0) {
            push_code(bg_code);
        }

        if (first) {
            out.push_back('0');
        }
        out.push_back('m');
    }

    // ==================== UTF-8 视觉宽度与不等宽边框填充 ====================

    std::size_t calc_display_width(std::string_view sv) noexcept {
        std::size_t total_width = 0;
        const auto* p = reinterpret_cast<const unsigned char*>(sv.data());
        const auto* end = p + sv.size();

        while (p < end) {
            if (skip_ansi_csi(p, end)) {
                continue;
            }
            const std::uint32_t cp = decode_utf8(p, end);
            if (cp == 0xFFFD) {
                continue;
            }
            if (is_combining_mark(cp)) {
                continue;
            }
            if (cp == 0x200D) {
                if (p < end) {
                    (void)decode_utf8(p, end);
                }
                continue;
            }
            total_width += codepoint_width(cp);
        }
        return total_width;
    }

    StringCalcInfo calc_string_dimensions(std::string_view sv, std::pmr::memory_resource* mem) {
        StringCalcInfo info(mem);
        std::size_t start = 0;
        while (true) {
            const std::size_t nl = sv.find('\n', start);
            const std::string_view line = (nl == std::string_view::npos)
                ? sv.substr(start)
                : sv.substr(start, nl - start);
            info.lines.push_back(line);
            const std::size_t w = calc_display_width(line);
            info.cols.push_back(w);
            if (w > info.max_cols) {
                info.max_cols = w;
            }
            if (nl == std::string_view::npos) {
                break;
            }
            start = nl + 1;
        }
        return info;
    }

    void fill_border_to_width(
        std::string_view pattern,
        std::size_t target_width,
        std::pmr::string& out
    ) {
        out.clear();
        if (target_width == 0) {
            return;
        }
        const std::size_t pat_w = calc_display_width(pattern);
        if (pat_w == 0) {
            out.append(target_width, ' ');
            return;
        }

        const std::size_t full_repeats = target_width / pat_w;
        const std::size_t rem_width = target_width % pat_w;

        out.reserve(pattern.size() * (full_repeats + (rem_width > 0 ? 1 : 0)) + 2);
        for (std::size_t i = 0; i < full_repeats; ++i) {
            out.append(pattern);
        }

        if (rem_width == 0) {
            return;
        }

        // 按 UTF-8 码点 + 视觉宽度安全切片，绝不截断多字节字符或组合音标
        const auto* begin = reinterpret_cast<const unsigned char*>(pattern.data());
        const auto* p = begin;
        const auto* end = begin + pattern.size();
        std::size_t acc_w = 0;
        const unsigned char* slice_end = begin;

        while (p < end) {
            if (skip_ansi_csi(p, end)) {
                slice_end = p;
                continue;
            }
            const unsigned char* cp_start = p;
            const std::uint32_t cp = decode_utf8(p, end);
            if (cp == 0xFFFD) {
                slice_end = p;
                continue;
            }
            if (is_combining_mark(cp)) {
                // 仅附加在前序字符之后；若仍在起始处不越界
                slice_end = p;
                continue;
            }
            if (cp == 0x200D) {
                if (p < end) {
                    (void)decode_utf8(p, end);
                }
                slice_end = p;
                continue;
            }
            const std::size_t w = codepoint_width(cp);
            if (acc_w + w > rem_width) {
                p = cp_start;
                break;
            }
            acc_w += w;
            slice_end = p;
        }

        if (slice_end > begin) {
            out.append(pattern.data(), static_cast<std::size_t>(slice_end - begin));
        }
        // 若下一个码点为宽字符（宽 2）而仅剩 1 列，则补 1 空格保证总宽度精确等于 target_width
        if (acc_w < rem_width) {
            out.append(rem_width - acc_w, ' ');
        }
    }

    // ==================== TableConfig 预设 ====================

    TableConfig TableConfig::unicode_rounded() {
        TableConfig c;
        c.lborder = "│"; c.rborder = "│"; c.mid_column_sep = "│";
        c.line_sep = "─"; c.top_border = "─"; c.bottom_border = "─";
        c.top_left = "╭"; c.top_right = "╮"; c.top_joint = "┬";
        c.bottom_left = "╰"; c.bottom_right = "╯"; c.bottom_joint = "┴";
        c.lline_joint = "├"; c.rline_joint = "┤"; c.mid_line_joint = "┼";
        return c;
    }

    TableConfig TableConfig::unicode_box() {
        TableConfig c;
        c.lborder = "│"; c.rborder = "│"; c.mid_column_sep = "│";
        c.line_sep = "─"; c.top_border = "─"; c.bottom_border = "─";
        c.top_left = "┌"; c.top_right = "┐"; c.top_joint = "┬";
        c.bottom_left = "└"; c.bottom_right = "┘"; c.bottom_joint = "┴";
        c.lline_joint = "├"; c.rline_joint = "┤"; c.mid_line_joint = "┼";
        return c;
    }

    TableConfig TableConfig::double_line() {
        TableConfig c;
        c.lborder = "║"; c.rborder = "║"; c.mid_column_sep = "║";
        c.line_sep = "═"; c.top_border = "═"; c.bottom_border = "═";
        c.top_left = "╔"; c.top_right = "╗"; c.top_joint = "╦";
        c.bottom_left = "╚"; c.bottom_right = "╝"; c.bottom_joint = "╩";
        c.lline_joint = "╠"; c.rline_joint = "╣"; c.mid_line_joint = "╬";
        return c;
    }

    TableConfig TableConfig::modern_dot() {
        TableConfig c;
        c.lborder = "┋"; c.rborder = "┋"; c.mid_column_sep = "┊";
        c.line_sep = "┈"; c.top_border = "━"; c.bottom_border = "━";
        c.top_left = "┏"; c.top_right = "┓"; c.top_joint = "┳";
        c.bottom_left = "┗"; c.bottom_right = "┛"; c.bottom_joint = "┻";
        c.lline_joint = "┣"; c.rline_joint = "┫"; c.mid_line_joint = "╋";
        return c;
    }

    TableConfig TableConfig::markdown() {
        TableConfig c;
        c.enable_top_border = false;
        c.enable_bottom_border = false;
        c.enable_lborder = true;
        c.enable_rborder = true;
        c.enable_mid_sep = true;
        c.enable_line_sep = true;

        c.lborder = "|"; c.rborder = "|"; c.mid_column_sep = "|";
        c.line_sep = "-"; c.mid_line_joint = "|";
        c.lline_joint = "|"; c.rline_joint = "|";
        c.base_padding = 1;
        return c;
    }

    TableConfig TableConfig::minimal() {
        TableConfig c;
        c.enable_lborder = false;
        c.enable_rborder = false;
        c.enable_top_border = false;
        c.enable_bottom_border = false;
        c.enable_line_sep = true;

        c.mid_column_sep = " ";
        c.line_sep = "─";
        c.mid_line_joint = "─";
        c.lline_joint = "─";
        c.rline_joint = "─";
        c.base_padding = 2;
        return c;
    }

    TableConfig TableConfig::ascii_classic() {
        TableConfig c;
        c.lborder = "|"; c.rborder = "|"; c.mid_column_sep = "|";
        c.line_sep = "-"; c.top_border = "-"; c.bottom_border = "-";
        c.top_left = "+"; c.top_right = "+"; c.top_joint = "+";
        c.bottom_left = "+"; c.bottom_right = "+"; c.bottom_joint = "+";
        c.lline_joint = "+"; c.rline_joint = "+"; c.mid_line_joint = "+";
        return c;
    }

    // ==================== Table 行列交换 ====================

    void Table::swap_rows(std::uint32_t r1, std::uint32_t r2) {
        if (r1 == r2) return;
        const std::uint32_t start_r = std::min(r1, r2);
        const std::uint32_t end_r = std::max(r1, r2);

        if (!view_fixed) {
            top_row = std::min({ top_row, static_cast<std::size_t>(r1), static_cast<std::size_t>(r2) });
            bottom_row = std::max({ bottom_row, static_cast<std::size_t>(r1), static_cast<std::size_t>(r2) });
        }

        std::vector<data_t::node_type> nodes_a;
        std::vector<data_t::node_type> nodes_b;

        for (auto it = cells.lower_bound(Pos { .row = start_r, .col = 0 });
             it != cells.end() && it->first.row <= end_r;) {
            if (it->first.row == r1) {
                auto node = cells.extract(it++);
                node.key().row = r2;
                nodes_a.push_back(std::move(node));
            } else if (it->first.row == r2) {
                auto node = cells.extract(it++);
                node.key().row = r1;
                nodes_b.push_back(std::move(node));
            } else {
                ++it;
            }
        }

        for (auto& n : nodes_a) cells.insert(std::move(n));
        for (auto& n : nodes_b) cells.insert(std::move(n));
    }

    void Table::swap_cols(std::uint32_t c1, std::uint32_t c2) {
        if (c1 == c2) return;
        if (!view_fixed) {
            left_col = std::min({ left_col, static_cast<std::size_t>(c1), static_cast<std::size_t>(c2) });
            right_col = std::max({ right_col, static_cast<std::size_t>(c1), static_cast<std::size_t>(c2) });
        }

        std::vector<data_t::node_type> nodes_a;
        std::vector<data_t::node_type> nodes_b;

        for (auto it = cells.begin(); it != cells.end();) {
            if (it->first.col == c1) {
                auto node = cells.extract(it++);
                node.key().col = c2;
                nodes_a.push_back(std::move(node));
            } else if (it->first.col == c2) {
                auto node = cells.extract(it++);
                node.key().col = c1;
                nodes_b.push_back(std::move(node));
            } else {
                ++it;
            }
        }

        for (auto& n : nodes_a) cells.insert(std::move(n));
        for (auto& n : nodes_b) cells.insert(std::move(n));
    }

} // namespace alib0::table

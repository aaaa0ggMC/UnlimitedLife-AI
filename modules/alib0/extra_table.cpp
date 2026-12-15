#include <alib0/extra/table.h>

#include <algorithm>

namespace alib0::table {

    namespace {

        [[nodiscard]] inline bool is_combining_mark(std::uint32_t cp) noexcept {
            return (cp >= 0x0300 && cp <= 0x036F) ||
                   (cp >= 0x1AB0 && cp <= 0x1AFF) ||
                   (cp >= 0x1DC0 && cp <= 0x1DFF) ||
                   (cp >= 0x20D0 && cp <= 0x20FF) ||
                   (cp >= 0xFE00 && cp <= 0xFE0F) ||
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
            // Emoji_Presentation 常用宽 2 符号（U+2300..U+2BFF 区间：⚡ ⏳ ✅ ❌ ⭐ ✨ 等）
            if ((cp >= 0x231A && cp <= 0x231B) ||
                (cp >= 0x23E9 && cp <= 0x23F3) ||
                (cp >= 0x23F8 && cp <= 0x23FA) ||
                (cp >= 0x25FD && cp <= 0x25FE) ||
                (cp >= 0x2614 && cp <= 0x2615) ||
                (cp >= 0x2648 && cp <= 0x2653) ||
                cp == 0x267F || cp == 0x2693 || cp == 0x26A1 ||
                (cp >= 0x26AA && cp <= 0x26AB) ||
                (cp >= 0x26BD && cp <= 0x26BE) ||
                (cp >= 0x26C4 && cp <= 0x26C5) ||
                cp == 0x26CE || cp == 0x26D4 || cp == 0x26EA ||
                (cp >= 0x26F2 && cp <= 0x26F3) ||
                cp == 0x26F5 || cp == 0x26FA || cp == 0x26FD ||
                cp == 0x2705 || (cp >= 0x270A && cp <= 0x270B) ||
                cp == 0x2728 || cp == 0x274C || cp == 0x274E ||
                (cp >= 0x2753 && cp <= 0x2755) || cp == 0x2757 ||
                (cp >= 0x2795 && cp <= 0x2797) || cp == 0x27B0 || cp == 0x27BF ||
                (cp >= 0x2B1B && cp <= 0x2B1C) || cp == 0x2B50 || cp == 0x2B55) {
                return 2;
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

    } // namespace

    // ==================== UTF-8 视觉宽度与不等宽边框填充 ====================

    std::size_t calc_display_width(std::string_view sv) noexcept {
        std::size_t total_width = 0;
        const auto* p = reinterpret_cast<const unsigned char*>(sv.data());
        const auto* end = p + sv.size();

        while (p < end) {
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
            const unsigned char* cp_start = p;
            const std::uint32_t cp = decode_utf8(p, end);
            if (cp == 0xFFFD) {
                slice_end = p;
                continue;
            }
            if (is_combining_mark(cp)) {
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

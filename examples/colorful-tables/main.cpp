#include <alib0/extra/table.h>
#include <alib0/log.h>
#include <alib0/perf.h>

#include <memory_resource>
#include <string>
#include <string_view>

using alib0::Table;
using alib0::TableConfig;
using alib0::table::ColAlign;
using alib0::table::RowAlign;
namespace lot = alib0::lot;

namespace {

    Table make_styled_table(TableConfig cfg = TableConfig::unicode_rounded()) {
        Table t(std::move(cfg));
        t.register_tag_merger(0, &lot::merge_color_payload);
        return t;
    }

    void print_section(alib0::Logger& lg, std::string_view title) {
        lg(alib0::LogLevel::Info)
            << "\n"
            << lot::color(lot::Color::LCyan, lot::Color::None, lot::Style::Bold)
            << "═══ " << title << " ═══"
            << lot::reset_color()
            << alib0::endlog;
    }

} // namespace

int main() {
    alib0::LogSystemConfig scfg;
    scfg.consumer_count = 0; // 同步直出，保证示例顺序整洁
    alib0::LogSystem sys(scfg);

    // 仅由 ConsoleTarget 将 LogCustomTag 渲染为 ANSI SGR；Table 本身 100% 感知不到 ANSI
    sys.add_mod<alib0::ConsoleTarget>("console", alib0::ConsoleConfig {
        .stream = stdout,
        .enable_color = true,
        .force_color = true,
        .enable_inline_tags = true,
        .color_tag_category = 0,
        .level_color_schema = nullptr // 不给级别套色，让表格自带的彩色标签更突出
    });

    alib0::LoggerConfig lcfg;
    lcfg.msg.disable_extra_information = true; // 仅输出纯正文，让终端展示最清爽
    lcfg.msg.separator = "\n";
    alib0::Logger lg(sys, lcfg);

    // =========================================================================
    // 1. 五颜六色彩虹调色盘 + 样式叠加（展示 Tag Merge 同偏移合并）
    // =========================================================================
    print_section(lg, "1. Rainbow Colors & Style Merge");
    {
        auto tbl = make_styled_table(TableConfig::unicode_rounded());
        tbl.config.col_align = ColAlign::Center;
        tbl.config.row_align = RowAlign::Center;

        tbl[0][0] << lot::color(lot::Color::LWhite, lot::Color::Blue, lot::Style::Bold) << " Color ";
        tbl[0][1] << lot::color(lot::Color::LWhite, lot::Color::Blue, lot::Style::Bold) << " Normal ";
        tbl[0][2] << lot::color(lot::Color::LWhite, lot::Color::Blue, lot::Style::Bold) << " Bold + Merged ";
        tbl[0][3] << lot::color(lot::Color::LWhite, lot::Color::Blue, lot::Style::Bold) << " Badge (FG/BG) ";

        struct PaletteRow {
            std::string_view name;
            lot::Color fg;
            lot::Color bg;
            lot::Style extra_style;
        };
        const PaletteRow rows[] = {
            { "Red",     lot::Color::LRed,     lot::Color::Red,     lot::Style::Underline },
            { "Green",   lot::Color::LGreen,   lot::Color::Green,   lot::Style::Italic    },
            { "Yellow",  lot::Color::LYellow,  lot::Color::Yellow,  lot::Style::Bold      },
            { "Blue",    lot::Color::LBlue,    lot::Color::Blue,    lot::Style::Strike    },
            { "Magenta", lot::Color::LMagenta, lot::Color::Magenta, lot::Style::Reverse   },
            { "Cyan",    lot::Color::LCyan,    lot::Color::Cyan,    lot::Style::Dim       }
        };

        for (std::uint32_t i = 0; i < std::size(rows); ++i) {
            const auto& r = rows[i];
            const std::uint32_t row = i + 1;
            tbl[row][0] << lot::color(r.fg, lot::Color::None, lot::Style::Bold) << r.name;
            tbl[row][1] << lot::color(r.fg) << "Hello alib0";
            // 同位置连续注入两次 tag：merge_color_payload 自动合并为单个 tag！
            tbl[row][2] << lot::color(r.fg)
                        << lot::color(lot::Color::None, lot::Color::None, lot::Style::Bold | r.extra_style)
                        << "Merged Style";
            tbl[row][3] << lot::color(lot::Color::Black, r.bg, lot::Style::Bold) << " " << r.name << " ";
        }

        lg(alib0::LogLevel::Info) << tbl << alib0::endlog;
    }

    // =========================================================================
    // 2. Emoji + 中/日/韩/英混排 + 多行垂直/水平对齐
    // =========================================================================
    print_section(lg, "2. Emoji, CJK & Multi-line Alignment");
    {
        auto tbl = make_styled_table(TableConfig::double_line());
        tbl[0][0].align(ColAlign::Center) << lot::color(lot::Color::LYellow, lot::Color::None, lot::Style::Bold) << "🚀 Subsystem";
        tbl[0][1].align(ColAlign::Center) << lot::color(lot::Color::LYellow, lot::Color::None, lot::Style::Bold) << "🌐 多语言描述";
        tbl[0][2].align(ColAlign::Center) << lot::color(lot::Color::LYellow, lot::Color::None, lot::Style::Bold) << "📊 状态";

        tbl[1][0].align(ColAlign::Left, RowAlign::Center)
            << lot::color(lot::Color::LCyan, lot::Color::None, lot::Style::Bold) << "⚡ Renderer";
        tbl[1][1]
            << "Vulkan 1.4 渲染管线\n"
            << lot::color(lot::Color::LWhite, lot::Color::None, lot::Style::Dim)
            << "リアルタイム描画 / 실시간 렌더링";
        tbl[1][2].align(ColAlign::Center, RowAlign::Center)
            << lot::color(lot::Color::Black, lot::Color::LGreen, lot::Style::Bold) << " ✔ READY ";

        tbl[2][0].align(ColAlign::Left, RowAlign::Top)
            << lot::color(lot::Color::LMagenta, lot::Color::None, lot::Style::Bold) << "🔥 Async IO";
        tbl[2][1]
            << "IOBackend::Mixed (io_uring + Std)\n"
            << "流式 TarGz 归档 & 逃逸防护 🛡️";
        tbl[2][2].align(ColAlign::Right, RowAlign::Bottom)
            << lot::color(lot::Color::LGreen, lot::Color::None, lot::Style::Bold) << "2.37x Fast";

        tbl[3][0].align(ColAlign::Left, RowAlign::Bottom)
            << lot::color(lot::Color::LRed, lot::Color::None, lot::Style::Bold) << "🎮 Physics";
        tbl[3][1]
            << "C++26 Reflection + Hive ECS\n"
            << "组合音标测试: cafe\xCC\x81 / naive\xCC\x88";
        tbl[3][2].align(ColAlign::Center, RowAlign::Center)
            << lot::color(lot::Color::Black, lot::Color::LYellow, lot::Style::Bold) << " ⏳ WIP ";

        lg(alib0::LogLevel::Info) << tbl << alib0::endlog;
    }

    // =========================================================================
    // 3. 不等宽自定义 Border（Repeat + UTF-8 Slice + 槽宽自动对齐）
    // =========================================================================
    print_section(lg, "3. Unequal-Width Custom Borders (Repeat + Slice + Align)");
    {
        TableConfig fancy = TableConfig::double_line();
        fancy.top_border     = "-=";    // 宽 2 交替图案
        fancy.line_sep       = "═╬═";   // 宽 3 装饰线
        fancy.bottom_border  = "一";    // 宽 2 CJK 字符（奇数宽度自动安全切片 + 尾差补齐）
        fancy.lborder        = "║ ";    // 宽 2（配宽 1 的 top_left "╔"）
        fancy.rborder        = " ║";    // 宽 2（配宽 1 的 top_right "╗"）
        fancy.mid_column_sep = " │ ";   // 宽 3（配宽 1 的 top_joint "╦"）

        auto tbl = make_styled_table(fancy);
        tbl[0][0].align(ColAlign::Center) << lot::color(lot::Color::LYellow, lot::Color::None, lot::Style::Bold) << "Border Piece";
        tbl[0][1].align(ColAlign::Center) << lot::color(lot::Color::LYellow, lot::Color::None, lot::Style::Bold) << "Pattern";
        tbl[0][2].align(ColAlign::Center) << lot::color(lot::Color::LYellow, lot::Color::None, lot::Style::Bold) << "Visual Width";

        tbl[1][0] << lot::color(lot::Color::LCyan) << "top_border";
        tbl[1][1] << "\"-=\" (repeat + slice)";
        tbl[1][2].align(ColAlign::Right) << lot::color(lot::Color::LGreen) << "2";

        tbl[2][0] << lot::color(lot::Color::LCyan) << "line_sep";
        tbl[2][1] << "\"═╬═\" (repeat + slice)";
        tbl[2][2].align(ColAlign::Right) << lot::color(lot::Color::LGreen) << "3";

        tbl[3][0] << lot::color(lot::Color::LCyan) << "bottom_border";
        tbl[3][1] << "\"一\" (CJK width 2)";
        tbl[3][2].align(ColAlign::Right) << lot::color(lot::Color::LGreen) << "2";

        tbl[4][0] << lot::color(lot::Color::LCyan) << "mid_column_sep";
        tbl[4][1] << "\" │ \" vs joint \"╦\"";
        tbl[4][2].align(ColAlign::Right) << lot::color(lot::Color::LGreen) << "3 vs 1";

        lg(alib0::LogLevel::Info) << tbl << alib0::endlog;
    }

    // =========================================================================
    // 4. 三层嵌套五彩套娃表（验证 Tag Merge 杜绝指数爆炸）
    // =========================================================================
    print_section(lg, "4. 3-Level Nested Colorful Tables (Zero Tag Explosion)");
    {
        // Level 3 最内层迷你表
        auto mini = make_styled_table(TableConfig::ascii_classic());
        mini[0][0] << lot::color(lot::Color::LRed, lot::Color::None, lot::Style::Bold) << "DrawCalls";
        mini[0][1].align(ColAlign::Right) << lot::color(lot::Color::LYellow) << "1,024";
        mini[1][0] << lot::color(lot::Color::LGreen, lot::Color::None, lot::Style::Bold) << "Triangles";
        mini[1][1].align(ColAlign::Right) << lot::color(lot::Color::LCyan) << "4.2M";

        // Level 2 左内表（包含 Level 3）
        auto gpu_tbl = make_styled_table(TableConfig::modern_dot());
        gpu_tbl[0][0].align(ColAlign::Center) << lot::color(lot::Color::LMagenta, lot::Color::None, lot::Style::Bold) << "GPU Frame";
        gpu_tbl[0][1].align(ColAlign::Center) << lot::color(lot::Color::LMagenta, lot::Color::None, lot::Style::Bold) << "Metrics";
        gpu_tbl[1][0].align(ColAlign::Center, RowAlign::Center) << lot::color(lot::Color::LBlue) << "Pass #1\nShadow";
        gpu_tbl[1][1] << mini;

        // Level 2 右内表
        auto mem_tbl = make_styled_table(TableConfig::unicode_box());
        mem_tbl[0][0] << lot::color(lot::Color::LGreen, lot::Color::None, lot::Style::Bold) << "Pool";
        mem_tbl[0][1] << lot::color(lot::Color::LGreen, lot::Color::None, lot::Style::Bold) << "Usage";
        mem_tbl[1][0] << "Hive<Node>";
        mem_tbl[1][1].align(ColAlign::Right) << lot::color(lot::Color::LCyan) << "1.8 MiB";
        mem_tbl[2][0] << "PMR Scratch";
        mem_tbl[2][1].align(ColAlign::Right) << lot::color(lot::Color::LYellow) << "64 KiB";

        // Level 1 最外层仪表盘
        auto dashboard = make_styled_table(TableConfig::unicode_rounded());
        dashboard[0][0].align(ColAlign::Center)
            << lot::color(lot::Color::LWhite, lot::Color::Blue, lot::Style::Bold)
            << " 🖥️ UnlimitedLife-AI Live Telemetry (3-Level Nested) ";
        dashboard[0][1].align(ColAlign::Center)
            << lot::color(lot::Color::Black, lot::Color::LGreen, lot::Style::Bold)
            << " 144 FPS ";
        dashboard[1][0] << gpu_tbl;
        dashboard[1][1].align(ColAlign::Center, RowAlign::Center) << mem_tbl;

        lg(alib0::LogLevel::Info) << dashboard << alib0::endlog;
    }

    // =========================================================================
    // 5. 七大预设风格对比（嵌入外层画廊表格）
    // =========================================================================
    print_section(lg, "5. Built-in Presets Gallery");
    {
        auto sample = [](std::string_view name, TableConfig cfg) {
            auto t = make_styled_table(std::move(cfg));
            t[0][0] << lot::color(lot::Color::LYellow, lot::Color::None, lot::Style::Bold) << name;
            t[0][1] << lot::color(lot::Color::LCyan) << "Val";
            t[1][0] << "α";
            t[1][1] << lot::color(lot::Color::LGreen) << "42";
            return t;
        };

        auto gallery = make_styled_table(TableConfig::minimal());
        gallery[0][0] << sample("rounded", TableConfig::unicode_rounded());
        gallery[0][1] << sample("box", TableConfig::unicode_box());
        gallery[0][2] << sample("double", TableConfig::double_line());
        gallery[1][0] << sample("dot", TableConfig::modern_dot());
        gallery[1][1] << sample("markdown", TableConfig::markdown());
        gallery[1][2] << sample("ascii", TableConfig::ascii_classic());

        lg(alib0::LogLevel::Info) << gallery << alib0::endlog;
    }

    // =========================================================================
    // 6. 实时性能基准对比表 (make_table_compare_bench)
    // =========================================================================
    print_section(lg, "6. Live Benchmark Comparison Table");
    {
        auto cmp = alib0::table::make_table_compare_bench<500, 5>(
            "std::string concat",
            []() {
                std::string s;
                for (int i = 0; i < 16; ++i) s.append("alib0_");
                return s.size();
            },
            "pmr::string monotonic",
            []() {
                char buf[256];
                std::pmr::monotonic_buffer_resource mbr(buf, sizeof(buf));
                std::pmr::string s(&mbr);
                for (int i = 0; i < 16; ++i) s.append("alib0_");
                return s.size();
            }
        );

        lg(alib0::LogLevel::Info) << cmp << alib0::endlog;
    }

    sys.flush();
    return 0;
}

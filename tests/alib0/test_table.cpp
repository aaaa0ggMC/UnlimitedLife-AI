#include <alib0/extra/table.h>
#include <alib0/log.h>
#include <alib0/perf.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace {

    std::vector<std::string_view> split_lines(std::string_view sv) {
        std::vector<std::string_view> out;
        std::size_t pos = 0;
        while (pos < sv.size()) {
            const std::size_t nl = sv.find('\n', pos);
            if (nl == std::string_view::npos) {
                out.push_back(sv.substr(pos));
                break;
            }
            out.push_back(sv.substr(pos, nl - pos));
            pos = nl + 1;
        }
        return out;
    }

    void expect_all_lines_same_visual_width(std::string_view rendered) {
        const auto lines = split_lines(rendered);
        ASSERT_FALSE(lines.empty());
        const std::size_t expected_w = alib0::table::calc_display_width(lines[0]);
        ASSERT_GT(expected_w, 0u);
        for (std::size_t i = 1; i < lines.size(); ++i) {
            EXPECT_EQ(alib0::table::calc_display_width(lines[i]), expected_w)
                << "Line " << i << " width mismatch: [" << lines[i] << "]";
        }
    }

} // namespace

TEST(Alib0Table, PresetsUtf8CjkAlignmentAndSwap) {
    using namespace alib0::table;

    // 1. UTF-8 / CJK / Emoji / 组合音标 / ANSI CSI 宽度计算
    EXPECT_EQ(calc_display_width("hello"), 5u);
    EXPECT_EQ(calc_display_width("中文测试"), 8u);
    EXPECT_EQ(calc_display_width("a\xCC\x81"), 1u); // 'a' + combining acute accent
    EXPECT_EQ(calc_display_width("\033[1;31mRed\033[0m"), 3u);

    // 2. 7 套预设全部输出逐行等宽
    const TableConfig presets[] = {
        TableConfig::unicode_rounded(),
        TableConfig::unicode_box(),
        TableConfig::double_line(),
        TableConfig::modern_dot(),
        TableConfig::markdown(),
        TableConfig::minimal(),
        TableConfig::ascii_classic()
    };

    for (const auto& preset : presets) {
        Table tbl(preset);
        tbl[0][0] << "模块";
        tbl[0][1] << "Status";
        tbl[1][0] << "日志\n引擎";
        tbl[1][1].align(ColAlign::Right, RowAlign::Bottom) << "OK";
        tbl[2][0] << "IO";
        tbl[2][1].align(ColAlign::Center) << "🚀 Fast";

        const auto rendered = tbl.str();
        expect_all_lines_same_visual_width(rendered);
    }

    // 3. swap_rows / swap_cols / set_view
    Table t(TableConfig::ascii_classic());
    t[0][0] = "A0"; t[0][1] = "B0";
    t[1][0] = "A1"; t[1][1] = "B1";
    t.swap_rows(0, 1);
    t.swap_cols(0, 1);
    EXPECT_EQ(t[0][0].get().view(), "B1");
    EXPECT_EQ(t[1][1].get().view(), "A0");

    t.set_view(0, 0, 1, 1);
    const auto sub = t.str();
    EXPECT_NE(sub.find("B1"), std::string::npos);
    EXPECT_EQ(sub.find("A0"), std::string::npos);
}

TEST(Alib0Table, UnequalWidthBordersRepeatSliceAndAlign) {
    using namespace alib0::table;

    // 1. 直接验证 fill_border_to_width 的 Repeat + UTF-8 Slice + 尾差补齐
    std::pmr::string buf;
    fill_border_to_width("-=", 5, buf);
    EXPECT_EQ(buf, "-=-=-");
    EXPECT_EQ(calc_display_width(buf), 5u);

    fill_border_to_width("═╬═", 7, buf);
    EXPECT_EQ(buf, "═╬══╬══");
    EXPECT_EQ(calc_display_width(buf), 7u);

    // 宽 2 的 CJK 边框填充奇数宽 5 -> "一一 "（绝不截断 UTF-8，且总视觉宽度精确等于 5）
    fill_border_to_width("一", 5, buf);
    EXPECT_EQ(buf, "一一 ");
    EXPECT_EQ(calc_display_width(buf), 5u);

    // 2. 复杂不等宽边框（多字符水平图案 + 不等宽左右边框与中间分隔符）
    TableConfig cfg = TableConfig::double_line();
    cfg.top_border     = "-=";   // 宽 2
    cfg.line_sep       = "═╬═";  // 宽 3
    cfg.bottom_border  = "一";   // 宽 2（CJK）
    cfg.lborder        = "║ ";   // 宽 2（top_left "╔" 宽 1 -> 自动用 top_border 补齐右侧）
    cfg.rborder        = " ║";   // 宽 2（top_right "╗" 宽 1 -> 自动用 top_border 补齐左侧）
    cfg.mid_column_sep = " │ ";  // 宽 3（top_joint "╦" 宽 1 -> 自动居中并用水平边框补齐两侧）

    Table tbl(cfg);
    tbl[0][0] << "Key";
    tbl[0][1] << "Value";
    tbl[1][0] << "中文键";
    tbl[1][1] << "1234567";

    const auto rendered = tbl.str();
    expect_all_lines_same_visual_width(rendered);

    // 验证左右边界与中间分隔符均完整出现且无半个 UTF-8 字符
    EXPECT_NE(rendered.find("║ "), std::string::npos);
    EXPECT_NE(rendered.find(" ║"), std::string::npos);
    EXPECT_NE(rendered.find(" │ "), std::string::npos);
    EXPECT_NE(rendered.find("一一"), std::string::npos);
}

TEST(Alib0Table, TagMergeAndDeepNestedTableNoExplosion) {
    using namespace alib0::table;

    // 1. 同位置标签合并 + 冗余 Reset 消除
    {
        Table tbl(TableConfig::ascii_classic());
        // 连续注入 Red + Bold（同位置应合并为单个 Red|Bold 标签），末尾再重复注入两个 Reset（应合并/消除）
        tbl[0][0] << color(Color::Red) << color(Color::None, Color::None, Style::Bold)
                  << "Alert" << reset_color() << reset_color();
        // 空样式切换（设色后立刻 Reset，中间无文本 -> 彻底消除，不产生任何标签！）
        tbl[0][1] << color(Color::Green) << reset_color() << "Plain";

        struct CaptureCtx {
            std::pmr::string cache_str;
            std::pmr::vector<TableTag> tags;
            void append(std::string_view sv) { cache_str.append(sv); }
        } cap;

        tbl.render_into_context(cap);
        // 仅应有 2 个标签：Alert 前的 Red|Bold + Alert 后的单个 Reset！
        ASSERT_EQ(cap.tags.size(), 2u);
        const auto st0 = AnsiStyle::unpack(cap.tags[0].payload);
        EXPECT_EQ(st0.fg, Color::Red);
        EXPECT_EQ(st0.style, Style::Bold);
        EXPECT_TRUE(AnsiStyle::unpack(cap.tags[1].payload).is_reset);

        const auto ansi = tbl.str_ansi();
        EXPECT_NE(ansi.find("\033[1;31mAlert\033[0m"), std::string::npos);
        EXPECT_EQ(ansi.find("\033[32m"), std::string::npos); // 已被消除
        expect_all_lines_same_visual_width(ansi);
    }

    // 2. 自定义分类 TagMergeFn（例如位掩码按 OR 合并）
    {
        constexpr std::uint32_t kCustomCat = 42;
        auto or_merge = [](std::uint64_t prev, std::uint64_t next) noexcept -> std::uint64_t {
            return (next == 0) ? 0ULL : (prev | next);
        };

        Table tbl(TableConfig::ascii_classic());
        tbl.register_tag_merger(kCustomCat, or_merge);
        tbl.add_restore_tag(TableTag { kCustomCat, 0ULL, 0 });
        tbl[0][0] << TableTag { kCustomCat, 0x01ULL, 0 }
                  << TableTag { kCustomCat, 0x04ULL, 0 }
                  << "Bitmask";

        struct CaptureCtx {
            std::pmr::string cache_str;
            std::pmr::vector<TableTag> tags;
            void append(std::string_view sv) { cache_str.append(sv); }
        } cap;

        tbl.render_into_context(cap);
        ASSERT_EQ(cap.tags.size(), 2u);
        EXPECT_EQ(cap.tags[0].category, kCustomCat);
        EXPECT_EQ(cap.tags[0].payload, 0x05ULL);
        EXPECT_EQ(cap.tags[1].payload, 0ULL);
    }

    // 3. 5 层深嵌套彩色表格：验证标签数量严格线性（绝无指数爆炸）且视觉对齐精确
    {
        Table cur(TableConfig::unicode_rounded());
        cur[0][0] << color(Color::Cyan, Color::None, Style::Bold) << "LeafA";
        cur[0][1] << color(Color::Yellow) << "LeafB";

        for (int depth = 1; depth <= 5; ++depth) {
            Table outer(TableConfig::unicode_rounded());
            outer[0][0] << color(Color::Green) << std::format("L{}", depth);
            outer[0][1] << cur;
            cur = std::move(outer);
        }

        struct CaptureCtx {
            std::pmr::string cache_str;
            std::pmr::vector<TableTag> tags;
            void append(std::string_view sv) { cache_str.append(sv); }
        } cap;

        cur.render_into_context(cap);
        // 5 层外框各 1 个着色单元格 ("L1".."L5") + 最内层 2 个着色单元格 ("LeafA", "LeafB")
        // = 7 个有效彩色片段，每个片段恰好 2 个标签（开色 + Reset）= 14 个标签！
        EXPECT_EQ(cap.tags.size(), 14u);

        const auto ansi = cur.str_ansi();
        expect_all_lines_same_visual_width(ansi);
    }
}

TEST(Alib0Table, StreamedContextFormatterAndPerfBench) {
    using namespace alib0::table;

    // 1. std::format + alib0::StreamedContext (SelfForward)
    Table tbl(TableConfig::unicode_rounded());
    tbl[0][0] << "Engine";
    tbl[0][1] << "alib0";

    const std::string formatted = std::format("{}", tbl);
    EXPECT_EQ(std::string_view(formatted), std::string_view(tbl.str()));

    alib0::LogSystemConfig lcfg;
    lcfg.consumer_count = 0;
    alib0::LogSystem sys(lcfg);
    std::string captured;
    struct CaptureTarget : alib0::LogTarget {
        std::string* dst;
        explicit CaptureTarget(std::string* d) : dst(d) {}
        void write(alib0::LogRecord& rec) override { dst->append(rec.body); }
    };
    sys.add_mod<CaptureTarget>("cap", &captured);
    alib0::Logger lg(sys, "TBL");
    lg(alib0::LogLevel::Info) << tbl << alib0::endlog;
    EXPECT_EQ(std::string_view(captured), std::string_view(tbl.str()));

    // 2. make_table / make_table_compare + 性能基准测试（使用 alib0::bench）
    auto b_plain = alib0::bench("Table::str (4x4)", 200, 3, [&]() {
        Table t(TableConfig::unicode_rounded());
        for (std::uint32_t r = 0; r < 4; ++r) {
            for (std::uint32_t c = 0; c < 4; ++c) {
                t[r][c] << "Cell_" << r << "_" << c;
            }
        }
        auto s = t.str();
        alib0::do_not_optimize(s.size());
    }, 5);

    auto b_nested = alib0::bench("Table::str_ansi (nested)", 100, 3, [&]() {
        Table inner(TableConfig::ascii_classic());
        inner[0][0] << color(Color::Blue) << "A";
        inner[0][1] << color(Color::Red) << "B";
        Table outer(TableConfig::unicode_rounded());
        outer[0][0] << color(Color::Green) << "Outer";
        outer[0][1] << inner;
        auto s = outer.str_ansi();
        alib0::do_not_optimize(s.size());
    }, 5);

    auto cmp = make_table_compare(b_plain, b_nested);
    const auto cmp_str = cmp.str();
    expect_all_lines_same_visual_width(cmp_str);
    EXPECT_NE(cmp_str.find("Relative Diff (A vs B)"), std::string::npos);
    std::printf("\n%s\n", cmp.str_ansi().c_str());
}

#pragma once

#include <alib0/data/kernel.h>

#include <compare>
#include <cstddef>
#include <functional>
#include <string_view>

namespace alib0::data {

    /// JSON 序列化与解析配置
    struct JSONConfig {
        enum class FilterOp : std::uint8_t {
            Discard = 0,
            Keep = 1
        };

        static constexpr auto sort_asc = [](std::string_view a, std::string_view b) {
            return (a <=> b) == std::strong_ordering::less;
        };
        static constexpr auto sort_desc = [](std::string_view a, std::string_view b) {
            return (a <=> b) == std::strong_ordering::greater;
        };

        using CompareFn = bool(std::string_view a, std::string_view b);
        using FilterFn = FilterOp(std::string_view key, const Data& node);

        // Dump 配置
        std::size_t indent = 2;
        char indent_char = ' ';
        bool compact_lines = false;
        bool compact_spaces = false;
        bool ensure_ascii = false;
        int float_precision = -1; ///< 负数表示默认最短往返精度；>= 0 表示固定小数位数
        std::function<CompareFn> sort_object {};
        std::function<FilterFn> filter {};

        // Parse 配置（基于 RapidJSON SAX 无回溯流式解析）
        bool iterative = true;              ///< 启用 kParseIterativeFlag 防止深层嵌套爆栈
        bool allow_comments = false;        ///< 启用 kParseCommentsFlag
        bool allow_trailing_commas = false; ///< 启用 kParseTrailingCommasFlag
        bool full_precision = false;        ///< 启用 kParseFullPrecisionFlag
        bool allow_nan_inf = false;         ///< 启用 kParseNanAndInfFlag
        std::size_t page_size = io_default_page_size;
    };

    /// 无回溯流式 JSON 数据策略（同时支持 string_view / pmr::string 与 IOContext 分页流）
    struct JSON {
        JSONConfig cfg {};

        inline explicit JSON(JSONConfig c = JSONConfig{}) : cfg(std::move(c)) {}

        bool parse(std::string_view text, Data& root, Reporter rep = Reporter()) const;
        bool parse(IOContext& ctx, Data& root, Reporter rep = Reporter()) const;
        inline bool parse(IOContext&& ctx, Data& root, Reporter rep = Reporter()) const {
            return parse(ctx, root, rep);
        }

        bool dump(std::pmr::string& out, const Data& root, Reporter rep = Reporter()) const;
        bool dump(IOContext& ctx, const Data& root, Reporter rep = Reporter()) const;
        inline bool dump(IOContext&& ctx, const Data& root, Reporter rep = Reporter()) const {
            return dump(ctx, root, rep);
        }
    };

}

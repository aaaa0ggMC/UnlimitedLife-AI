#pragma once

#include <alib0/data/kernel.h>

#include <cstddef>
#include <string_view>

namespace alib0::data {

    /// Flat 扁平化文本策略配置（适用于日志/命令行/配置预览，注：该格式为有损格式）
    struct FlatConfig {
        char key_value_sep = '=';
        char path_sep = '.';
        char item_sep = ',';
        char array_open = '[';
        char array_close = ']';
        bool array_bracket = true;
        std::string_view null_text = "null";
        bool sort_keys = true;
        bool always_quote_string = false;
        bool quote_when_needed = true;
        int float_precision = -1; ///< 负数表示默认最短往返精度；>= 0 表示固定小数位数
        std::size_t page_size = io_default_page_size;
    };

    /// 无回溯流式 Flat 数据策略（同时支持 string_view / pmr::string 与 IOContext 分页流）
    struct Flat {
        FlatConfig cfg {};

        inline explicit Flat(FlatConfig c = FlatConfig{}) : cfg(c) {}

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

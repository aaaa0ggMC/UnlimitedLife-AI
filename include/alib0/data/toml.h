#pragma once

#include <alib0/data/kernel.h>

#include <cstddef>

namespace alib0::data {

    /// TOML 解析与序列化配置
    struct TOMLConfig {
        bool sort_keys = true;
        std::size_t page_size = io_default_page_size;
    };

    /// 无回溯流式 TOML v1.0 数据策略（同时支持 string_view / pmr::string 与 IOContext 分页流）
    struct TOML {
        TOMLConfig cfg {};

        inline explicit TOML(TOMLConfig c = TOMLConfig{}) : cfg(c) {}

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

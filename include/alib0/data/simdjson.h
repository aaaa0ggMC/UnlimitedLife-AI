#pragma once

#include <alib0/data/json.h>
#include <alib0/data/kernel.h>

namespace alib0::data {

    /// SIMDJSON 解析与转储配置（解析走 simdjson On-Demand SIMD 加速，转储委托给 RapidJSON）
    struct SIMDJSONConfig {
        JSONConfig dump_cfg {};
    };

    /// 基于 simdjson On-Demand 的高性能 JSON 数据策略（自动对接 IOContext，零额外中间拷贝）
    struct SIMDJSON {
        SIMDJSONConfig cfg {};

        inline explicit SIMDJSON(SIMDJSONConfig c = SIMDJSONConfig{}) : cfg(std::move(c)) {}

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

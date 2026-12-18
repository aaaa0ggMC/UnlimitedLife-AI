#pragma once

#include <alib0/data/kernel.h>
#include <alib0/dsl.h>

namespace alib0::dsl {

    /// 有序节点数组。位置参数直接存标量，命名参数存 [key, value]，允许重复和交错。
    /// :Button "OK" tag=a tag=b → [{"name":"Button","args":["OK",["tag","a"],["tag","b"]],"children":[]}]
    /// :comment 也是普通节点。所有字符串均已解码并归 Data 所有。
    [[nodiscard]] Data to_data(const Document& doc,
                               std::pmr::memory_resource* mr = std::pmr::get_default_resource());

} // namespace alib0::dsl

namespace alib0 {
    using dsl::to_data;
}

namespace alib0::data {

    struct DSLConfig {
        bool simd = false;
        std::size_t indent = 2;
    };

    /// Data 的 DSL 读写策略。只对裸词推断 null、布尔、整数、浮点；引号内始终是字符串。
    /// dump 接受上述节点数组，空 args / children 可省略；输出使用双引号规范化字符串。
    struct DSL {
        DSLConfig cfg {};

        explicit DSL(DSLConfig c = {}) : cfg(c) {}

        bool parse(IOContext& io, Data& root, Reporter rep = Reporter()) const;
        bool parse(std::string_view text, Data& root, Reporter rep = Reporter()) const {
            auto io = IOContext::from_memory_view(text);
            return parse(io, root, rep);
        }
        bool dump(std::pmr::string& out, const Data& root, Reporter rep = Reporter()) const;
        bool dump(IOContext& ctx, const Data& root, Reporter rep = Reporter()) const;
        bool dump(IOContext&& ctx, const Data& root, Reporter rep = Reporter()) const {
            return dump(ctx, root, rep);
        }
    };

} // namespace alib0::data

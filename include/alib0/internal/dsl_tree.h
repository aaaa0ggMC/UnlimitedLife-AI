#pragma once

#include <alib0/dsl.h>

#include <algorithm>
#include <type_traits>

namespace alib0::internal {

    [[nodiscard]] bool parse_dsl_chunked(std::string_view source, std::function_ref<void(const dsl::Event&)> emit,
                                         Reporter rep = Reporter::silent());

    // 两种追加式存储共享建树逻辑。连续容器扩容后须按下标回查，Hive 可直接保存稳定地址。
    template<bool SIMD = false, class Nodes>
    bool build_dsl_tree(std::string_view source, Nodes& nodes, std::pmr::vector<dsl::Argument>& args,
                        Reporter rep, bool reserve_nodes = true) {
        constexpr bool contiguous = requires { nodes.data(); };
        using Handle = std::conditional_t<contiguous, std::uint32_t, dsl::Node*>;
        std::pmr::vector<Handle> stack(args.get_allocator().resource());
        const auto estimate = std::min<std::size_t>(source.size(), 1 << 20);
        args.reserve(estimate / 14);
        // Hive 预分配多个块时会改变插入顺序与迭代顺序的对应关系。
        if constexpr (contiguous) {
            if (reserve_nodes) nodes.reserve(estimate / 32);
        }

        auto top = [&]() -> dsl::Node& {
            if constexpr (contiguous) return nodes[stack.back()];
            else return *stack.back();
        };

        return dsl::parse<SIMD>(source, [&](const dsl::Event& ev) {
            switch (ev.kind) {
            case dsl::EventKind::Begin: {
                dsl::Node node { ev.name, static_cast<std::uint32_t>(stack.size()), 0,
                                 static_cast<std::uint32_t>(args.size()), 0 };
                if constexpr (contiguous) {
                    stack.push_back(static_cast<std::uint32_t>(nodes.size()));
                    nodes.push_back(node);
                } else {
                    stack.push_back(&*nodes.emplace(node));
                }
                break;
            }
            case dsl::EventKind::Argument:
                args.push_back(ev.argument);
                ++top().argument_count;
                break;
            case dsl::EventKind::End:
                top().subtree_end = static_cast<std::uint32_t>(nodes.size());
                stack.pop_back();
                break;
            }
        }, rep, args.get_allocator().resource());
    }

} // namespace alib0::internal

#pragma once

#include <alib0/dsl.h>

#include <algorithm>
#include <type_traits>

namespace alib0::internal {

    // 两种追加式存储共享建树逻辑。连续容器扩容后须按下标回查，Hive 可直接保存稳定地址。
    template<class Nodes>
    bool build_dsl_tree(std::string_view source, Nodes& nodes, std::pmr::vector<dsl::Argument>& args,
                        std::pmr::vector<char>& text, Reporter rep, bool reserve_nodes = true) {
        if (source.size() > UINT32_MAX) {
            rep.report(ErrorDsl::TooLarge, "DSL document exceeds 32-bit offsets");
            return false;
        }
        constexpr bool contiguous = requires { nodes.data(); };
        using Handle = std::conditional_t<contiguous, std::uint32_t, dsl::Node*>;
        std::pmr::vector<Handle> stack(text.get_allocator().resource());
        // 解码只会缩短文本，每个词只存一次，故下文的 string_view 不因扩容失效。
        text.reserve(source.size());
        const auto estimate = std::min<std::size_t>(source.size(), 1 << 20);
        args.reserve(estimate / 14);
        // Hive 预分配多个块时会改变插入顺序与迭代顺序的对应关系。
        if constexpr (contiguous) {
            if (reserve_nodes) nodes.reserve(estimate / 32);
        }

        auto store = [&](std::string_view s) -> std::string_view {
            if (s.empty()) return {};
            const auto start = text.size();
            text.insert(text.end(), s.begin(), s.end());
            return { text.data() + start, s.size() };
        };
        auto top = [&]() -> dsl::Node& {
            if constexpr (contiguous) return nodes[stack.back()];
            else return *stack.back();
        };

        return dsl::parse(source, [&](const dsl::Event& ev) {
            switch (ev.kind) {
            case dsl::EventKind::Begin: {
                dsl::Node node { store(ev.name), static_cast<std::uint32_t>(stack.size()), 0,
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
                args.push_back({ store(ev.argument.key), store(ev.argument.text), ev.argument.kind });
                ++top().argument_count;
                break;
            case dsl::EventKind::End:
                top().subtree_end = static_cast<std::uint32_t>(nodes.size());
                stack.pop_back();
                break;
            }
        }, rep, text.get_allocator().resource());
    }

} // namespace alib0::internal

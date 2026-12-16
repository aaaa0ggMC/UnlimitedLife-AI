#pragma once

#include <alib0/error.h>
#include <alib0/internal/string_hash.h>
#include <alib0/parser.h>
#include <alib0/storage/hash_map.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace alib0 {

    /// Router 模块错误码（以 ErrorXX 命名便于补全）
    enum class ErrorRouter : std::int64_t {
        Ok = 0,
        EmptyPath = 10001,
        InvalidNode = 10002,
        WildcardConflict = 10003,
        CatchAllNotTerminal = 10004
    };

    /// 路由节点扁平池下标（0 恒为根节点）
    using RouterNodeId = std::uint32_t;

    /// 无效路由节点哨兵（登记于 REGISTRY.md）
    inline constexpr RouterNodeId router_invalid_node = std::numeric_limits<RouterNodeId>::max();
    /// 路由树根节点 ID（登记于 REGISTRY.md）
    inline constexpr RouterNodeId router_root_node = 0;
    /// 未绑定/默认分发器 ID（登记于 REGISTRY.md）
    inline constexpr std::int64_t router_empty_dispatcher = 0;

    /// 路由分发器标识（router_empty_dispatcher 表示未绑定/默认分发器）
    struct RouteDispatcher {
        std::int64_t id { router_empty_dispatcher };

        constexpr RouteDispatcher() noexcept = default;
        constexpr RouteDispatcher(std::int64_t i) noexcept : id(i) {}

        [[nodiscard]] constexpr operator std::int64_t() const noexcept { return id; }
        [[nodiscard]] constexpr bool valid() const noexcept { return id != router_empty_dispatcher; }
        [[nodiscard]] constexpr bool operator==(const RouteDispatcher&) const noexcept = default;

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            std::format_to(std::back_inserter(ctx.cache_str), "Dispatcher({})", id);
            return std::move(ctx);
        }
    };

    /// 路由段匹配规则
    enum class RouteMatchRule : std::uint8_t {
        Follow = 0,   ///< 仅用于 add_route 时保留节点既有规则（匹配时等同 Full）
        Full = 1,     ///< 精确字面量匹配
        Any = 2,      ///< 命名单段通配捕获（如 `{id}`，同层最多 1 个）
        CatchAll = 3  ///< 末端贪婪剩余捕获（如 `*rest`，同层最多 1 个且须在末端）
    };

    /// 路由判定钩子概念：支持 `nullptr_t`、`fn(TokenStream&)` 或 `fn(RouterNodeId, TokenStream&)`
    template<class Fn>
    concept IsRouterJudge =
        std::same_as<std::remove_cvref_t<Fn>, std::nullptr_t> ||
        requires(Fn&& fn, RouterNodeId nid, TokenStream& st) { std::forward<Fn>(fn)(nid, st); } ||
        requires(Fn&& fn, TokenStream& st) { std::forward<Fn>(fn)(st); };

    /// 剩余参数漫游钩子概念：支持 `nullptr_t` 或 `fn(TokenStream&)`
    template<class Fn>
    concept IsRouterRoamer =
        std::same_as<std::remove_cvref_t<Fn>, std::nullptr_t> ||
        requires(Fn&& fn, TokenStream& st) { std::forward<Fn>(fn)(st); };

    /// 扁平池存储的路由树节点（零递归析构、拷贝/移动安全、无悬垂缓存指针）
    struct RouterNode {
        using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

        RouteMatchRule rule { RouteMatchRule::Full };
        RouteDispatcher dispatcher { 0 };
        std::pmr::string name;
        RouterNodeId parent { router_invalid_node };
        RouterNodeId any_child { router_invalid_node };
        RouterNodeId catch_all_child { router_invalid_node };
        HashMap<
            std::pmr::string,
            RouterNodeId,
            internal::TransparentStringHash,
            internal::TransparentStringEqual,
            std::pmr::vector
        > children;

        explicit RouterNode(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
            : name(mem)
            , children(mem) {}

        RouterNode(const allocator_type& alloc)
            : RouterNode(alloc.resource()) {}

        RouterNode(const RouterNode& other, const allocator_type& alloc)
            : rule(other.rule)
            , dispatcher(other.dispatcher)
            , name(other.name, alloc.resource())
            , parent(other.parent)
            , any_child(other.any_child)
            , catch_all_child(other.catch_all_child)
            , children(other.children, alloc.resource()) {}

        RouterNode(RouterNode&& other, const allocator_type& alloc)
            : rule(other.rule)
            , dispatcher(other.dispatcher)
            , name(std::move(other.name), alloc.resource())
            , parent(other.parent)
            , any_child(other.any_child)
            , catch_all_child(other.catch_all_child)
            , children(std::move(other.children), alloc.resource()) {}

        RouterNode(const RouterNode&) = default;
        RouterNode(RouterNode&&) noexcept = default;
        RouterNode& operator=(const RouterNode&) = default;
        RouterNode& operator=(RouterNode&&) noexcept = default;
    };

    /// 编译期 NTTP 路由匹配配置：按需零开销裁剪 DispatchResult 填充字段
    struct RouterMatchSettings {
        bool keys { true };        ///< 采集 `{key}` / `*rest` 通配捕获键值
        bool remains { true };     ///< 采集未消费的剩余 token 视图
        bool dispatchers { true }; ///< 采集沿路径命中的分发器链
        bool routes { true };      ///< 采集沿路径命中的段名
        bool nodes { true };       ///< 采集沿路径命中的节点 ID
        bool run_root_judge { true }; ///< 是否在进入根节点匹配前先调用一次 Judge（用于解析根级全局选项）
    };

    /// 默认全开匹配设置（登记于 REGISTRY.md）
    inline constexpr RouterMatchSettings router_default_match_settings {};

    /// 基于扁平节点池的前缀树路由器（支持精确段、`{key}` 通配、`*rest` 捕获与 NTTP 零开销裁剪）
    class Router {
    public:
        /// 路由匹配结果集（PMR 分配）
        struct DispatchResult {
            std::pmr::vector<RouteDispatcher> dispatches;
            std::pmr::vector<RouterNodeId> matched_nodes;
            HashMap<
                std::pmr::string,
                std::pmr::string,
                internal::TransparentStringHash,
                internal::TransparentStringEqual
            > keys;
            std::pmr::vector<std::string_view> remains;
            std::pmr::vector<std::string_view> routes;

            explicit DispatchResult(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
                : dispatches(mem)
                , matched_nodes(mem)
                , keys(mem)
                , remains(mem)
                , routes(mem) {}

            [[nodiscard]] inline bool matched() const noexcept {
                return !dispatches.empty() || !routes.empty() || !matched_nodes.empty();
            }

            [[nodiscard]] inline ArgValue key(std::string_view k) const noexcept {
                auto it = keys.find(k);
                if (it == keys.end()) return ArgValue::none();
                return ArgValue(std::string_view(it->second));
            }

            template<class Context>
            inline Context&& self_forward(Context&& ctx) const {
                std::format_to(
                    std::back_inserter(ctx.cache_str),
                    "DispatchResult(dispatches={}, keys={}, remains={})",
                    dispatches.size(),
                    keys.size(),
                    remains.size()
                );
                return std::move(ctx);
            }
        };

        /// 流式路由组构建句柄（仅持有 Router* + NodeId，绝不因节点池扩容悬垂！）
        struct GroupHandle {
            Router* router { nullptr };
            RouterNodeId node_id { router_invalid_node };

            [[nodiscard]] inline bool valid() const noexcept {
                return router != nullptr && node_id != router_invalid_node;
            }

            GroupHandle group(
                std::string_view segment,
                std::optional<RouteDispatcher> disp = std::nullopt,
                Reporter rep = Reporter::silent()
            );

            GroupHandle& dispatch(RouteDispatcher disp, Reporter rep = Reporter::silent());
            GroupHandle& operator=(RouteDispatcher disp) {
                return dispatch(disp);
            }
        };

        explicit Router(std::pmr::memory_resource* mem = std::pmr::get_default_resource());

        [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept {
            return m_mem;
        }

        void clear();

        [[nodiscard]] inline RouterNodeId root_id() const noexcept { return router_root_node; }
        [[nodiscard]] inline std::size_t node_count() const noexcept { return m_nodes.size(); }

        [[nodiscard]] inline const RouterNode& node(RouterNodeId id) const noexcept {
            return m_nodes[id];
        }

        [[nodiscard]] inline RouterNode& node(RouterNodeId id) noexcept {
            return m_nodes[id];
        }

        /// 流式构建顶层路由组
        inline GroupHandle group(
            std::string_view segment,
            std::optional<RouteDispatcher> disp = std::nullopt,
            Reporter rep = Reporter::silent()
        ) {
            return GroupHandle { this, router_root_node }.group(segment, disp, rep);
        }

        /// 按路径段切片注册路由（支持 `"server"`, `"{id}"`, `"*rest"`），返回末端节点 ID（失败返回 router_invalid_node）
        RouterNodeId add_route(
            std::span<const std::string_view> segments,
            RouteDispatcher disp,
            Reporter rep = Reporter::silent()
        );

        /// 按 `/` 分隔路径字符串注册路由（自动跳过前导与尾随空段）
        RouterNodeId add_route(
            std::string_view path,
            RouteDispatcher disp,
            Reporter rep = Reporter::silent()
        );

        /// 雷霆 NTTP 零开销路由匹配：直接驱动 BitSet TokenStream，零中间 Analyser 分配、零 vector::erase
        template<
            RouterMatchSettings Settings = router_default_match_settings,
            IsRouterJudge Judge = std::nullptr_t,
            IsRouterRoamer Roamer = std::nullptr_t
        >
        [[nodiscard]] DispatchResult match(
            TokenStream& stream,
            Judge&& judge = nullptr,
            Roamer&& roamer = nullptr
        ) const {
            DispatchResult result(m_mem);
            RouterNodeId cur_id = router_root_node;

            auto invoke_judge = [&](RouterNodeId nid) {
                if constexpr (!std::same_as<std::remove_cvref_t<Judge>, std::nullptr_t>) {
                    if constexpr (requires { judge(nid, stream); }) {
                        judge(nid, stream);
                    } else {
                        judge(stream);
                    }
                } else {
                    (void)nid;
                }
            };

            if constexpr (Settings.run_root_judge) {
                invoke_judge(router_root_node);
            }

            while (!stream.empty()) {
                const RouterNode& cur = m_nodes[cur_id];
                const ArgValue tok = stream.peek();
                if (!tok.valid()) {
                    break;
                }
                const std::string_view sv = tok.as_string_view();

                RouterNodeId next_id = router_invalid_node;

                // 1. 优先精确字面量匹配
                if (const auto* child_ptr = cur.children.find_ptr(sv)) {
                    next_id = *child_ptr;
                    (void)stream.next();
                    if constexpr (Settings.routes) {
                        result.routes.emplace_back(m_nodes[next_id].name);
                    }
                }
                // 2. 其次单段命名通配 `{key}`
                else if (cur.any_child != router_invalid_node) {
                    next_id = cur.any_child;
                    (void)stream.next();
                    const std::string_view kname(m_nodes[next_id].name);
                    if constexpr (Settings.keys) {
                        if (!kname.empty()) {
                            result.keys.insert_or_assign(
                                std::pmr::string(kname, m_mem),
                                std::pmr::string(sv, m_mem)
                            );
                        }
                    }
                    if constexpr (Settings.routes) {
                        result.routes.emplace_back(kname);
                    }
                }
                // 3. 最后末端贪婪捕获 `*rest`
                else if (cur.catch_all_child != router_invalid_node) {
                    next_id = cur.catch_all_child;
                    cur_id = next_id;
                    const std::string_view kname(m_nodes[next_id].name);
                    if constexpr (Settings.dispatchers) {
                        result.dispatches.push_back(m_nodes[next_id].dispatcher);
                    }
                    if constexpr (Settings.nodes) {
                        result.matched_nodes.push_back(next_id);
                    }
                    if constexpr (Settings.routes) {
                        result.routes.emplace_back(kname);
                    }
                    invoke_judge(next_id);

                    // 收集全部剩余 token 作为 catch-all 值（以空格拼接存入 keys，同时保留在 remains）
                    if constexpr (Settings.keys) {
                        if (!kname.empty()) {
                            std::pmr::string joined(m_mem);
                            bool first = true;
                            stream.for_each_remaining([&](std::size_t, std::string_view rem) {
                                if (!first) joined.push_back(' ');
                                first = false;
                                joined.append(rem);
                            });
                            result.keys.insert_or_assign(std::pmr::string(kname, m_mem), std::move(joined));
                        }
                    }
                    break;
                }
                // 4. 无匹配子节点 -> 路由终止，余下 token 归入 remains
                else {
                    break;
                }

                cur_id = next_id;
                if constexpr (Settings.dispatchers) {
                    result.dispatches.push_back(m_nodes[cur_id].dispatcher);
                }
                if constexpr (Settings.nodes) {
                    result.matched_nodes.push_back(cur_id);
                }
                invoke_judge(cur_id);
            }

            if (!stream.empty()) {
                if constexpr (!std::same_as<std::remove_cvref_t<Roamer>, std::nullptr_t>) {
                    roamer(stream);
                }
                if constexpr (Settings.remains) {
                    stream.collect_remains(result.remains);
                }
            }

            return result;
        }

        /// 便捷重载：直接从 TokenParser 构造 TokenStream 并匹配
        template<
            RouterMatchSettings Settings = router_default_match_settings,
            IsRouterJudge Judge = std::nullptr_t,
            IsRouterRoamer Roamer = std::nullptr_t
        >
        [[nodiscard]] inline DispatchResult match(
            const TokenParser& parser,
            Judge&& judge = nullptr,
            Roamer&& roamer = nullptr,
            bool skip_head = false
        ) const {
            TokenStream st = parser.stream(skip_head);
            return match<Settings>(st, std::forward<Judge>(judge), std::forward<Roamer>(roamer));
        }

    private:
        RouterNodeId ensure_child(
            RouterNodeId parent_id,
            std::string_view raw_segment,
            bool is_terminal,
            Reporter rep
        );

        std::pmr::memory_resource* m_mem;
        std::pmr::vector<RouterNode> m_nodes;
    };

} // namespace alib0

#include <alib0/router.h>

namespace alib0 {

    namespace {

        struct ParsedSegment {
            RouteMatchRule rule { RouteMatchRule::Full };
            std::string_view name {};
        };

        [[nodiscard]] inline ParsedSegment parse_segment(std::string_view seg) noexcept {
            if (seg.size() >= 2 && seg.front() == '{' && seg.back() == '}') {
                return ParsedSegment { RouteMatchRule::Any, seg.substr(1, seg.size() - 2) };
            }
            if (!seg.empty() && seg.front() == '*') {
                return ParsedSegment { RouteMatchRule::CatchAll, seg.substr(1) };
            }
            return ParsedSegment { RouteMatchRule::Full, seg };
        }

    } // namespace

    Router::Router(std::pmr::memory_resource* mem)
        : m_mem(mem)
        , m_nodes(mem) {
        m_nodes.emplace_back(); // 0 号节点为 root
    }

    void Router::clear() {
        m_nodes.clear();
        m_nodes.emplace_back();
    }

    RouterNodeId Router::ensure_child(
        RouterNodeId parent_id,
        std::string_view raw_segment,
        bool is_terminal,
        Reporter rep
    ) {
        if (parent_id >= m_nodes.size()) {
            rep.report(ErrorRouter::InvalidNode, "Router::ensure_child: invalid parent node id {}", parent_id);
            return router_invalid_node;
        }
        if (raw_segment.empty()) {
            rep.report(ErrorRouter::EmptyPath, "Router::ensure_child: empty path segment");
            return router_invalid_node;
        }

        const ParsedSegment seg = parse_segment(raw_segment);

        if (seg.rule == RouteMatchRule::CatchAll) {
            if (!is_terminal) {
                rep.report(
                    ErrorRouter::CatchAllNotTerminal,
                    "Router: catch-all segment '{}' must be the final segment",
                    raw_segment
                );
                return router_invalid_node;
            }
            const RouterNodeId existing = m_nodes[parent_id].catch_all_child;
            if (existing != router_invalid_node) {
                if (m_nodes[existing].name != seg.name) {
                    rep.report(
                        ErrorRouter::WildcardConflict,
                        "Router: conflicting catch-all '*{}' vs existing '*{}'",
                        seg.name,
                        std::string_view(m_nodes[existing].name)
                    );
                    return router_invalid_node;
                }
                return existing;
            }
            const RouterNodeId nid = static_cast<RouterNodeId>(m_nodes.size());
            m_nodes.emplace_back();
            m_nodes[nid].rule = RouteMatchRule::CatchAll;
            m_nodes[nid].name.assign(seg.name.data(), seg.name.size());
            m_nodes[nid].parent = parent_id;
            m_nodes[parent_id].catch_all_child = nid;
            return nid;
        }

        if (seg.rule == RouteMatchRule::Any) {
            const RouterNodeId existing = m_nodes[parent_id].any_child;
            if (existing != router_invalid_node) {
                if (m_nodes[existing].name != seg.name) {
                    rep.report(
                        ErrorRouter::WildcardConflict,
                        "Router: conflicting wildcard '{{{}}}' vs existing '{{{}}}'",
                        seg.name,
                        std::string_view(m_nodes[existing].name)
                    );
                    return router_invalid_node;
                }
                return existing;
            }
            const RouterNodeId nid = static_cast<RouterNodeId>(m_nodes.size());
            m_nodes.emplace_back();
            m_nodes[nid].rule = RouteMatchRule::Any;
            m_nodes[nid].name.assign(seg.name.data(), seg.name.size());
            m_nodes[nid].parent = parent_id;
            m_nodes[parent_id].any_child = nid;
            return nid;
        }

        // Exact literal match
        if (auto it = m_nodes[parent_id].children.find(seg.name); it != m_nodes[parent_id].children.end()) {
            return it->second;
        }
        const RouterNodeId nid = static_cast<RouterNodeId>(m_nodes.size());
        m_nodes.emplace_back();
        m_nodes[nid].rule = RouteMatchRule::Full;
        m_nodes[nid].name.assign(seg.name.data(), seg.name.size());
        m_nodes[nid].parent = parent_id;
        m_nodes[parent_id].children.emplace(std::pmr::string(seg.name, m_mem), nid);
        return nid;
    }

    Router::GroupHandle Router::GroupHandle::group(
        std::string_view segment,
        std::optional<RouteDispatcher> disp,
        Reporter rep
    ) {
        if (!valid()) {
            rep.report(ErrorRouter::InvalidNode, "Router::GroupHandle::group called on invalid handle");
            return GroupHandle {};
        }
        const RouterNodeId child = router->ensure_child(node_id, segment, true, rep);
        if (child == router_invalid_node) {
            return GroupHandle {};
        }
        if (disp.has_value()) {
            router->m_nodes[child].dispatcher = *disp;
        }
        return GroupHandle { router, child };
    }

    Router::GroupHandle& Router::GroupHandle::dispatch(RouteDispatcher disp, Reporter rep) {
        if (!valid()) {
            rep.report(ErrorRouter::InvalidNode, "Router::GroupHandle::dispatch called on invalid handle");
            return *this;
        }
        router->m_nodes[node_id].dispatcher = disp;
        return *this;
    }

    RouterNodeId Router::add_route(
        std::span<const std::string_view> segments,
        RouteDispatcher disp,
        Reporter rep
    ) {
        if (segments.empty()) {
            rep.report(ErrorRouter::EmptyPath, "Router::add_route: empty segment list");
            return router_invalid_node;
        }
        RouterNodeId cur = router_root_node;
        for (std::size_t i = 0; i < segments.size(); ++i) {
            const bool is_last = (i + 1 == segments.size());
            cur = ensure_child(cur, segments[i], is_last, rep);
            if (cur == router_invalid_node) {
                return router_invalid_node;
            }
        }
        m_nodes[cur].dispatcher = disp;
        return cur;
    }

    RouterNodeId Router::add_route(
        std::string_view path,
        RouteDispatcher disp,
        Reporter rep
    ) {
        std::pmr::vector<std::string_view> segs(m_mem);
        std::size_t pos = 0;
        while (pos < path.size()) {
            while (pos < path.size() && path[pos] == '/') {
                ++pos;
            }
            if (pos >= path.size()) break;
            const std::size_t next = path.find('/', pos);
            if (next == std::string_view::npos) {
                segs.push_back(path.substr(pos));
                break;
            }
            segs.push_back(path.substr(pos, next - pos));
            pos = next + 1;
        }
        if (segs.empty()) {
            rep.report(ErrorRouter::EmptyPath, "Router::add_route: path '{}' contains no segments", path);
            return router_invalid_node;
        }
        return add_route(std::span<const std::string_view>(segs), disp, rep);
    }

} // namespace alib0

#include <alib0/command.h>

#include <algorithm>

namespace alib0 {

    namespace {

        /// 将 `/` 分隔路径切分为非空段切片
        void split_route_segments(
            std::string_view path,
            std::pmr::vector<std::string_view>& out
        ) {
            out.clear();
            std::size_t pos = 0;
            while (pos < path.size()) {
                while (pos < path.size() && path[pos] == '/') {
                    ++pos;
                }
                if (pos >= path.size()) {
                    break;
                }
                std::size_t end = path.find('/', pos);
                if (end == std::string_view::npos) {
                    end = path.size();
                }
                if (end > pos) {
                    out.push_back(path.substr(pos, end - pos));
                }
                pos = end;
            }
        }

        /// 判断字符是否为合法短选项名（可打印 ASCII 且非 '-'、'='、空白）
        [[nodiscard]] inline bool is_valid_short_opt_char(char c) noexcept {
            const unsigned char uc = static_cast<unsigned char>(c);
            return uc > 0x20u && uc < 0x7Fu && c != '-' && c != '=';
        }

        /// 判断 token 是否像一个选项（`--xxx` 或 `-x`，排除单独的 `"-"`）
        [[nodiscard]] inline bool looks_like_option(std::string_view tok) noexcept {
            return tok.size() >= 2 && tok[0] == '-';
        }

    } // namespace

    // ==================== CommandContext ====================

    ArgValue CommandContext::explicit_opt(std::string_view name) const noexcept {
        if (!command || !m_layers || m_layers->empty()) {
            return ArgValue::none();
        }
        const auto [canonical, _] = command->resolve_option_query(node_id, name);
        const std::size_t top_idx = std::min(m_layer_index, m_layers->size() - 1);
        for (std::size_t step = top_idx + 1; step > 0; --step) {
            const auto& layer = (*m_layers)[step - 1];
            if (auto it = layer.values.find(canonical); it != layer.values.end()) {
                return it->second;
            }
        }
        return ArgValue::none();
    }

    ArgValue CommandContext::opt(std::string_view name) const noexcept {
        if (!command) {
            return ArgValue::none();
        }
        const auto [canonical, spec_idx] = command->resolve_option_query(node_id, name);

        // 1. 当前层 -> 更浅层 -> 根层
        if (m_layers && !m_layers->empty()) {
            const std::size_t top_idx = std::min(m_layer_index, m_layers->size() - 1);
            for (std::size_t step = top_idx + 1; step > 0; --step) {
                const auto& layer = (*m_layers)[step - 1];
                if (auto it = layer.values.find(canonical); it != layer.values.end()) {
                    return it->second;
                }
            }
        }

        // 2. 回退到注册默认值
        if (spec_idx.has_value()) {
            const auto& sp = command->m_specs[*spec_idx];
            if (sp.has_default) {
                return ArgValue(std::string_view(sp.default_value));
            }
        }
        return ArgValue::none();
    }

    // ==================== Command::RouteHandle & HelpView ====================

    Command::RouteHandle& Command::RouteHandle::desc(std::string_view description) {
        if (valid()) {
            cmd->ensure_node_table(node_id);
            cmd->m_node_tables[node_id].description.assign(description.data(), description.size());
        }
        return *this;
    }

    Command::RouteHandle& Command::RouteHandle::example(
        std::string_view cmdline,
        std::string_view description
    ) {
        if (valid() && !cmdline.empty()) {
            cmd->ensure_node_table(node_id);
            auto& ex = cmd->m_node_tables[node_id].examples.emplace_back();
            ex.cmdline.assign(cmdline.data(), cmdline.size());
            ex.description.assign(description.data(), description.size());
        }
        return *this;
    }

    Command::RouteHandle Command::RouteHandle::group(std::string_view sub_path, Reporter rep) {
        if (!valid()) {
            rep.report(ErrorCommand::InvalidRoute, "Cannot create sub-group on invalid RouteHandle");
            return RouteHandle {};
        }
        return cmd->ensure_group_under(node_id, sub_path, rep);
    }

    std::pmr::string Command::HelpView::str(std::pmr::memory_resource* mem) const {
        if (!cmd) {
            return std::pmr::string(mem ? mem : std::pmr::get_default_resource());
        }
        if (!mem) {
            mem = cmd->get_allocator();
        }
        std::pmr::string buf(mem);
        struct PlainSink {
            std::pmr::string& cache_str;
        } sink { buf };
        HelpOptions plain_opts = opts;
        plain_opts.colored = false;
        cmd->render_help_into(sink, plain_opts);
        return buf;
    }

    // ==================== Command 构造与配置 ====================

    Command::Command(std::pmr::memory_resource* mem)
        : m_mem(mem ? mem : std::pmr::get_default_resource())
        , m_router(m_mem)
        , m_name(m_mem)
        , m_version(m_mem)
        , m_description(m_mem)
        , m_handlers(m_mem)
        , m_specs(m_mem)
        , m_node_tables(m_mem) {
        ensure_node_table(router_root_node);
    }

    Command& Command::set_name(std::string_view name) {
        m_name.assign(name.data(), name.size());
        return *this;
    }

    Command& Command::set_version(std::string_view version) {
        m_version.assign(version.data(), version.size());
        return *this;
    }

    Command& Command::set_description(std::string_view description) {
        m_description.assign(description.data(), description.size());
        return *this;
    }

    Command& Command::example(std::string_view cmdline, std::string_view description) {
        if (!cmdline.empty()) {
            ensure_node_table(router_root_node);
            auto& ex = m_node_tables[router_root_node].examples.emplace_back();
            ex.cmdline.assign(cmdline.data(), cmdline.size());
            ex.description.assign(description.data(), description.size());
        }
        return *this;
    }

    void Command::clear() {
        m_router.clear();
        m_handlers.clear();
        m_default_handler = {};
        m_specs.clear();
        m_node_tables.clear();
        ensure_node_table(router_root_node);
    }

    void Command::ensure_node_table(RouterNodeId nid) {
        if (nid == router_invalid_node) {
            return;
        }
        const std::size_t needed = static_cast<std::size_t>(nid) + 1;
        while (m_node_tables.size() < needed) {
            m_node_tables.emplace_back();
        }
    }

    RouteDispatcher Command::register_handler_fn(HandlerFn fn) {
        m_handlers.push_back(std::move(fn));
        return RouteDispatcher(command_handler_id_base + static_cast<std::int64_t>(m_handlers.size() - 1));
    }

    bool Command::add_option(RouterNodeId node_id, OptionSpec spec, Reporter rep) {
        if (node_id == router_invalid_node || node_id >= m_router.node_count()) {
            rep.report(ErrorCommand::InvalidRoute, "Cannot add option to invalid RouterNodeId {}", node_id);
            return false;
        }

        const std::string_view norm_long = internal::normalize_option_name(spec.long_name);
        if (spec.short_name != command_short_opt_none && !is_valid_short_opt_char(spec.short_name)) {
            rep.report(ErrorCommand::InvalidOption, "Invalid short option character '{}'", spec.short_name);
            return false;
        }
        if (norm_long.empty() && spec.short_name == command_short_opt_none) {
            rep.report(ErrorCommand::InvalidOption, "OptionSpec must specify at least long_name or short_name");
            return false;
        }

        ensure_node_table(node_id);
        auto& tbl = m_node_tables[node_id];

        std::pmr::string canonical(m_mem);
        if (!norm_long.empty()) {
            canonical.assign(norm_long.data(), norm_long.size());
        } else {
            canonical.push_back(spec.short_name);
        }

        if (tbl.long_index.find(canonical) != tbl.long_index.end()) {
            rep.report(ErrorCommand::DuplicateOption, "Duplicate option '--{}' on node {}", canonical, node_id);
            return false;
        }
        if (spec.short_name != command_short_opt_none && tbl.short_index.find(spec.short_name) != tbl.short_index.end()) {
            rep.report(ErrorCommand::DuplicateOption, "Duplicate short option '-{}' on node {}", spec.short_name, node_id);
            return false;
        }

        const std::size_t spec_idx = m_specs.size();
        auto& stored = m_specs.emplace_back();
        stored.canonical_name = std::move(canonical);
        stored.short_name = spec.short_name;
        stored.is_flag = spec.is_flag;
        stored.required = spec.required;
        stored.has_default = spec.default_value.has_value();
        if (spec.default_value.has_value()) {
            stored.default_value.assign(spec.default_value->data(), spec.default_value->size());
        }
        stored.description.assign(spec.description.data(), spec.description.size());
        stored.value_name.assign(spec.value_name.data(), spec.value_name.size());
        stored.scope_node = node_id;

        tbl.spec_indices.push_back(spec_idx);
        tbl.long_index.emplace(stored.canonical_name, spec_idx);
        if (stored.short_name != command_short_opt_none) {
            tbl.short_index.emplace(stored.short_name, spec_idx);
        }
        return true;
    }

    Command::RouteHandle Command::group(std::string_view path, Reporter rep) {
        return ensure_group_under(router_root_node, path, rep);
    }

    Command::RouteHandle Command::ensure_group_under(
        RouterNodeId base_node,
        std::string_view path,
        Reporter rep
    ) {
        if (base_node == router_invalid_node || base_node >= m_router.node_count()) {
            rep.report(ErrorCommand::InvalidRoute, "Invalid base node {} for group '{}'", base_node, path);
            return RouteHandle {};
        }

        std::pmr::vector<std::string_view> segs(m_mem);
        split_route_segments(path, segs);
        if (segs.empty()) {
            return RouteHandle { this, base_node };
        }

        Router::GroupHandle gh { &m_router, base_node };
        for (std::string_view seg : segs) {
            gh = gh.group(seg, std::nullopt, rep);
            if (!gh.valid()) {
                return RouteHandle {};
            }
        }
        ensure_node_table(gh.node_id);
        return RouteHandle { this, gh.node_id };
    }

    Command::RouteHandle Command::register_route_under(
        RouterNodeId base_node,
        std::string_view path,
        HandlerFn fn,
        Reporter rep
    ) {
        RouteHandle gh = ensure_group_under(base_node, path, rep);
        if (!gh.valid()) {
            return RouteHandle {};
        }
        const RouteDispatcher disp = register_handler_fn(std::move(fn));
        Router::GroupHandle rgh { &m_router, gh.node_id };
        rgh.dispatch(disp, rep);
        return gh;
    }

    RouterNodeId Command::find_route_node(std::string_view path) const {
        std::pmr::vector<std::string_view> segs(m_mem);
        split_route_segments(path, segs);
        RouterNodeId cur = router_root_node;
        for (std::string_view seg : segs) {
            const RouterNode& rn = m_router.node(cur);
            if (seg.size() >= 2 && seg.front() == '{' && seg.back() == '}') {
                const std::string_view kname = seg.substr(1, seg.size() - 2);
                if (rn.any_child != router_invalid_node && m_router.node(rn.any_child).name == kname) {
                    cur = rn.any_child;
                } else {
                    return router_invalid_node;
                }
            } else if (seg.size() >= 2 && seg.front() == '*') {
                const std::string_view kname = seg.substr(1);
                if (rn.catch_all_child != router_invalid_node && m_router.node(rn.catch_all_child).name == kname) {
                    cur = rn.catch_all_child;
                } else {
                    return router_invalid_node;
                }
            } else {
                auto it = rn.children.find(seg);
                if (it != rn.children.end()) {
                    cur = it->second;
                } else if (rn.any_child != router_invalid_node) {
                    cur = rn.any_child;
                } else {
                    return router_invalid_node;
                }
            }
        }
        return cur;
    }

    // ==================== 选项查找与路径构建（迭代无递归） ====================

    std::optional<std::size_t> Command::find_spec_long(
        RouterNodeId start_node,
        std::string_view canonical_name
    ) const noexcept {
        RouterNodeId cur = start_node;
        while (cur != router_invalid_node && cur < m_router.node_count()) {
            if (cur < m_node_tables.size()) {
                const auto& tbl = m_node_tables[cur];
                if (auto it = tbl.long_index.find(canonical_name); it != tbl.long_index.end()) {
                    return it->second;
                }
            }
            cur = m_router.node(cur).parent;
        }
        return std::nullopt;
    }

    std::optional<std::size_t> Command::find_spec_short(
        RouterNodeId start_node,
        char short_opt
    ) const noexcept {
        if (short_opt == command_short_opt_none) {
            return std::nullopt;
        }
        RouterNodeId cur = start_node;
        while (cur != router_invalid_node && cur < m_router.node_count()) {
            if (cur < m_node_tables.size()) {
                const auto& tbl = m_node_tables[cur];
                if (auto it = tbl.short_index.find(short_opt); it != tbl.short_index.end()) {
                    return it->second;
                }
            }
            cur = m_router.node(cur).parent;
        }
        return std::nullopt;
    }

    std::pair<std::string_view, std::optional<std::size_t>> Command::resolve_option_query(
        RouterNodeId start_node,
        std::string_view query
    ) const noexcept {
        const std::string_view norm = internal::normalize_option_name(query);
        if (auto idx = find_spec_long(start_node, norm)) {
            return { std::string_view(m_specs[*idx].canonical_name), idx };
        }
        if (norm.size() == 1) {
            if (auto idx = find_spec_short(start_node, norm[0])) {
                return { std::string_view(m_specs[*idx].canonical_name), idx };
            }
        }
        return { norm, std::nullopt };
    }

    std::pmr::string Command::build_node_path(RouterNodeId nid) const {
        std::pmr::vector<RouterNodeId> chain(m_mem);
        for (RouterNodeId cur = nid;
             cur != router_invalid_node && cur != router_root_node && cur < m_router.node_count();
             cur = m_router.node(cur).parent) {
            chain.push_back(cur);
        }
        std::reverse(chain.begin(), chain.end());

        std::pmr::string out(m_mem);
        for (std::size_t i = 0; i < chain.size(); ++i) {
            if (i > 0) out.push_back('/');
            const RouterNode& rn = m_router.node(chain[i]);
            if (rn.rule == RouteMatchRule::Any) {
                out.push_back('{');
                out.append(rn.name);
                out.push_back('}');
            } else if (rn.rule == RouteMatchRule::CatchAll) {
                out.push_back('*');
                out.append(rn.name);
            } else {
                out.append(rn.name);
            }
        }
        return out;
    }

    std::pmr::string Command::build_node_display_chain(RouterNodeId nid) const {
        std::pmr::vector<RouterNodeId> chain(m_mem);
        for (RouterNodeId cur = nid;
             cur != router_invalid_node && cur != router_root_node && cur < m_router.node_count();
             cur = m_router.node(cur).parent) {
            chain.push_back(cur);
        }
        std::reverse(chain.begin(), chain.end());

        std::pmr::string out(m_mem);
        for (std::size_t i = 0; i < chain.size(); ++i) {
            if (i > 0) out.push_back(' ');
            const RouterNode& rn = m_router.node(chain[i]);
            if (rn.rule == RouteMatchRule::Any) {
                out.push_back('{');
                out.append(rn.name);
                out.push_back('}');
            } else if (rn.rule == RouteMatchRule::CatchAll) {
                out.push_back('*');
                out.append(rn.name);
            } else {
                out.append(rn.name);
            }
        }
        return out;
    }

    // ==================== Judge / Roamer 选项抽取 ====================

    bool Command::parse_options_at_node(
        RouterNodeId nid,
        TokenStream& stream,
        internal::ParsedOptionLayer& out_layer,
        bool& options_terminated,
        bool scan_all_remaining,
        Reporter rep
    ) const {
        if (options_terminated) {
            return true;
        }

        const std::size_t total = stream.total_size();
        std::size_t idx = scan_all_remaining ? stream.next_unconsumed_from(0) : stream.cursor_index();

        while (idx < total) {
            const std::string_view tok = stream.raw_tokens()[idx];

            // `--` 选项终止符：消费自身，后续所有 token 均视为字面位置参数
            if (tok == command_opt_terminator) {
                (void)stream.consume_at(idx);
                options_terminated = true;
                return true;
            }

            if (!looks_like_option(tok)) {
                if (!scan_all_remaining) {
                    return true;
                }
                idx = stream.next_unconsumed_from(idx + 1);
                continue;
            }

            // 1. 长选项 `--name` 或 `--name=value`
            if (tok.starts_with(command_long_opt_prefix)) {
                const ArgValue raw_arg(tok);
                const auto [key_part, val_part] = raw_arg.split_kv(command_opt_kv_sep);
                const std::string_view opt_name = key_part.as_string_view().substr(command_long_opt_prefix.size());

                const auto spec_idx = find_spec_long(nid, opt_name);
                if (!spec_idx.has_value()) {
                    rep.report(ErrorCommand::UnknownOption, "Unknown option '--{}'", opt_name);
                    return false;
                }

                const auto& sp = m_specs[*spec_idx];
                (void)stream.consume_at(idx);

                if (sp.is_flag) {
                    const ArgValue fval = val_part.valid() ? val_part : ArgValue(std::string_view("true"));
                    out_layer.values.insert_or_assign(std::string_view(sp.canonical_name), fval);
                } else {
                    if (val_part.valid()) {
                        out_layer.values.insert_or_assign(std::string_view(sp.canonical_name), val_part);
                    } else {
                        const std::size_t next_idx = stream.next_unconsumed_from(idx + 1);
                        if (next_idx >= total) {
                            rep.report(ErrorCommand::MissingOptionValue, "Option '--{}' requires a value", sp.canonical_name);
                            return false;
                        }
                        const std::string_view next_tok = stream.raw_tokens()[next_idx];
                        if (next_tok == command_opt_terminator) {
                            rep.report(ErrorCommand::MissingOptionValue, "Option '--{}' requires a value before '--'", sp.canonical_name);
                            return false;
                        }
                        // 若下一个 token 恰好是已注册选项（非负数等字面值），判定为缺值
                        if (next_tok.starts_with(command_long_opt_prefix) && next_tok.size() > 2) {
                            const auto [nk, _] = ArgValue(next_tok).split_kv(command_opt_kv_sep);
                            if (find_spec_long(nid, nk.as_string_view().substr(2)).has_value()) {
                                rep.report(ErrorCommand::MissingOptionValue, "Option '--{}' requires a value", sp.canonical_name);
                                return false;
                            }
                        } else if (next_tok.size() >= 2 && next_tok[0] == '-' && next_tok[1] != '-') {
                            if (find_spec_short(nid, next_tok[1]).has_value()) {
                                rep.report(ErrorCommand::MissingOptionValue, "Option '--{}' requires a value", sp.canonical_name);
                                return false;
                            }
                        }
                        const ArgValue taken = stream.take_at(next_idx);
                        out_layer.values.insert_or_assign(std::string_view(sp.canonical_name), taken);
                        idx = next_idx;
                    }
                }

                idx = scan_all_remaining ? stream.next_unconsumed_from(idx + 1) : stream.cursor_index();
                continue;
            }

            // 2. 短选项 `-p 8080`、`-p=8080`、`-v` 或组合短开关 `-vf`
            const std::string_view body = tok.substr(command_short_opt_prefix.size());

            // `-p=8080`
            if (body.size() >= 2 && body[1] == '=') {
                const char sc = body[0];
                const auto spec_idx = find_spec_short(nid, sc);
                if (!spec_idx.has_value()) {
                    rep.report(ErrorCommand::UnknownOption, "Unknown option '-{}'", sc);
                    return false;
                }
                const auto& sp = m_specs[*spec_idx];
                (void)stream.consume_at(idx);
                out_layer.values.insert_or_assign(
                    std::string_view(sp.canonical_name),
                    ArgValue(body.substr(2))
                );
                idx = scan_all_remaining ? stream.next_unconsumed_from(idx + 1) : stream.cursor_index();
                continue;
            }

            // 单短选项 `-p` / `-v`
            if (body.size() == 1) {
                const char sc = body[0];
                const auto spec_idx = find_spec_short(nid, sc);
                if (!spec_idx.has_value()) {
                    rep.report(ErrorCommand::UnknownOption, "Unknown option '-{}'", sc);
                    return false;
                }
                const auto& sp = m_specs[*spec_idx];
                (void)stream.consume_at(idx);

                if (sp.is_flag) {
                    out_layer.values.insert_or_assign(
                        std::string_view(sp.canonical_name),
                        ArgValue(std::string_view("true"))
                    );
                } else {
                    const std::size_t next_idx = stream.next_unconsumed_from(idx + 1);
                    if (next_idx >= total) {
                        rep.report(ErrorCommand::MissingOptionValue, "Option '-{}' (--{}) requires a value", sc, sp.canonical_name);
                        return false;
                    }
                    const std::string_view next_tok = stream.raw_tokens()[next_idx];
                    if (next_tok == command_opt_terminator) {
                        rep.report(ErrorCommand::MissingOptionValue, "Option '-{}' (--{}) requires a value before '--'", sc, sp.canonical_name);
                        return false;
                    }
                    const ArgValue taken = stream.take_at(next_idx);
                    out_layer.values.insert_or_assign(std::string_view(sp.canonical_name), taken);
                    idx = next_idx;
                }

                idx = scan_all_remaining ? stream.next_unconsumed_from(idx + 1) : stream.cursor_index();
                continue;
            }

            // 组合短开关（如 `-vf`，要求全部为已注册开关）
            bool all_flags = true;
            for (char sc : body) {
                const auto spec_idx = find_spec_short(nid, sc);
                if (!spec_idx.has_value() || !m_specs[*spec_idx].is_flag) {
                    all_flags = false;
                    break;
                }
            }
            if (!all_flags) {
                rep.report(ErrorCommand::UnknownOption, "Unknown or invalid short option cluster '{}'", tok);
                return false;
            }
            (void)stream.consume_at(idx);
            for (char sc : body) {
                const auto spec_idx = find_spec_short(nid, sc);
                const auto& sp = m_specs[*spec_idx];
                out_layer.values.insert_or_assign(
                    std::string_view(sp.canonical_name),
                    ArgValue(std::string_view("true"))
                );
            }
            idx = scan_all_remaining ? stream.next_unconsumed_from(idx + 1) : stream.cursor_index();
        }

        return true;
    }

    // ==================== 分发执行 ====================

    Command::DispatchSummary Command::from_str(std::string_view cmdline, Reporter rep) const {
        TokenParser parser(m_mem);
        if (!parser.parse(cmdline, rep)) {
            DispatchSummary summary(m_mem);
            summary.ok = false;
            summary.last_code = command_error_code;
            rep.report(ErrorCommand::ParseFailed, "Command::from_str failed to tokenize command line");
            return summary;
        }
        return dispatch(parser, false, rep);
    }

    Command::DispatchSummary Command::from_args(
        int argc,
        const char* const argv[],
        bool skip_program_name,
        Reporter rep
    ) const {
        TokenParser parser(m_mem);
        parser.from_args(argc, argv, skip_program_name);
        return dispatch(parser, false, rep);
    }

    Command::DispatchSummary Command::dispatch(
        const TokenParser& parser,
        bool skip_head,
        Reporter rep
    ) const {
        DispatchSummary summary(m_mem);

        std::pmr::vector<internal::ParsedOptionLayer> layers(m_mem);
        bool parse_ok = true;
        bool options_terminated = false;
        RouterNodeId deepest_node = router_root_node;

        auto judge = [&](RouterNodeId nid, TokenStream& st) {
            if (!parse_ok) {
                return;
            }
            deepest_node = nid;
            auto& layer = layers.emplace_back();
            layer.node_id = nid;
            if (!parse_options_at_node(nid, st, layer, options_terminated, false, rep)) {
                parse_ok = false;
            }
        };

        auto roamer = [&](TokenStream& st) {
            if (!parse_ok || layers.empty()) {
                return;
            }
            if (!parse_options_at_node(deepest_node, st, layers.back(), options_terminated, true, rep)) {
                parse_ok = false;
            }
        };

        TokenStream stream = parser.stream(skip_head);
        const Router::DispatchResult dr = m_router.match<router_default_match_settings>(stream, judge, roamer);

        if (!parse_ok) {
            summary.ok = false;
            summary.last_code = command_error_code;
            return summary;
        }

        // 校验某节点上所有必填选项是否已被满足（显式提供或具有默认值）
        auto check_required_for = [&](RouterNodeId nid, std::size_t layer_idx) -> bool {
            if (nid >= m_node_tables.size()) {
                return true;
            }
            const auto& tbl = m_node_tables[nid];
            for (std::size_t spec_idx : tbl.spec_indices) {
                const auto& sp = m_specs[spec_idx];
                if (!sp.required || sp.has_default) {
                    continue;
                }
                bool found = false;
                if (!layers.empty()) {
                    const std::size_t top = std::min(layer_idx, layers.size() - 1);
                    for (std::size_t step = top + 1; step > 0; --step) {
                        if (layers[step - 1].values.find(std::string_view(sp.canonical_name)) != layers[step - 1].values.end()) {
                            found = true;
                            break;
                        }
                    }
                }
                if (!found) {
                    rep.report(
                        ErrorCommand::MissingRequiredOption,
                        "Missing required option '--{}'",
                        sp.canonical_name
                    );
                    return false;
                }
            }
            return true;
        };

        // 根级必填选项校验（允许出现在任意层级，包括子命令之后）
        const std::size_t deepest_layer_idx = layers.empty() ? 0 : (layers.size() - 1);
        if (!check_required_for(router_root_node, deepest_layer_idx)) {
            summary.ok = false;
            summary.last_code = command_error_code;
            return summary;
        }

        const std::size_t matched_count = dr.matched_nodes.size();
        summary.matched = (matched_count > 0);

        // 无路由命中：尝试调用默认处理器
        if (matched_count == 0) {
            if (m_default_handler) {
                const CommandContext ctx(*this, dr, layers, 0, 0, router_root_node, true, rep);
                const CommandResult r = m_default_handler(ctx);
                if (!r.is_skip()) {
                    summary.results.push_back(r);
                    summary.last_code = r.code;
                }
            }
            return summary;
        }

        // 沿命中路径依次调用各层处理器（layers[0] 是根层，layers[i + 1] 对应 matched_nodes[i]）
        bool any_handler_invoked = false;
        for (std::size_t i = 0; i < matched_count; ++i) {
            const RouterNodeId nid = dr.matched_nodes[i];
            const std::size_t layer_idx = (i + 1 < layers.size()) ? (i + 1) : (layers.empty() ? 0 : layers.size() - 1);
            const bool is_terminal = (i + 1 == matched_count);

            if (!check_required_for(nid, layer_idx)) {
                summary.ok = false;
                summary.last_code = command_error_code;
                return summary;
            }

            const RouteDispatcher disp = (i < dr.dispatches.size()) ? dr.dispatches[i] : RouteDispatcher {};
            if (!disp.valid()) {
                continue;
            }
            const std::int64_t raw_idx = disp.id - command_handler_id_base;
            if (raw_idx < 0 || static_cast<std::size_t>(raw_idx) >= m_handlers.size()) {
                continue;
            }

            any_handler_invoked = true;
            const CommandContext ctx(*this, dr, layers, layer_idx, i, nid, is_terminal, rep);
            const CommandResult r = m_handlers[static_cast<std::size_t>(raw_idx)](ctx);

            if (!r.is_skip()) {
                summary.results.push_back(r);
                summary.last_code = r.code;
            }
            if (r.is_stop()) {
                break;
            }
        }

        // 路由命中但沿途均无绑定处理器时，回退至默认处理器
        if (!any_handler_invoked && m_default_handler) {
            const RouterNodeId last_nid = dr.matched_nodes.back();
            const std::size_t last_layer = layers.empty() ? 0 : (layers.size() - 1);
            const CommandContext ctx(*this, dr, layers, last_layer, matched_count - 1, last_nid, true, rep);
            const CommandResult r = m_default_handler(ctx);
            if (!r.is_skip()) {
                summary.results.push_back(r);
                summary.last_code = r.code;
            }
        }

        return summary;
    }

} // namespace alib0

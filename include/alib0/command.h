#pragma once

#include <alib0/attributes.h>
#include <alib0/error.h>
#include <alib0/extra/table.h>
#include <alib0/internal/string_hash.h>
#include <alib0/log/targets.h>
#include <alib0/parser.h>
#include <alib0/reflect.h>
#include <alib0/router.h>
#include <alib0/storage/hash_map.h>

#include <algorithm>
#include <charconv>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <memory_resource>
#include <meta>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace alib0 {

    /// Command 模块错误码（以 ErrorXX 命名便于补全，码段 11xxx）
    enum class ErrorCommand : std::int64_t {
        Ok = 0,
        InvalidOption = 11001,         ///< 选项定义非法（长短名均为空、短名非法等）
        DuplicateOption = 11002,       ///< 同作用域下长名或短名冲突
        UnknownOption = 11003,         ///< 命令行中出现未注册的选项
        MissingOptionValue = 11004,    ///< 带值选项缺少参数值
        MissingRequiredOption = 11005, ///< 必填选项缺失
        OptionTypeMismatch = 11006,    ///< 选项值无法转换为目标类型
        InvalidRoute = 11007,          ///< 路由注册或节点无效
        ParseFailed = 11008            ///< 词法解析失败（如引号未闭合）
    };

    /// CommandResult 默认成功退出码（登记于 REGISTRY.md）
    inline constexpr std::int32_t command_ok_code = 0;
    /// CommandResult 默认错误退出码（登记于 REGISTRY.md）
    inline constexpr std::int32_t command_error_code = 1;
    /// 处理器分发器 ID 起始基准（1-based，0 为 router_empty_dispatcher；登记于 REGISTRY.md）
    inline constexpr std::int64_t command_handler_id_base = 1;
    /// Help 渲染使用的 Console 颜色标签分类 ID（登记于 REGISTRY.md）
    inline constexpr std::uint16_t command_help_color_category = 0;
    /// 无短选项哨兵字符（登记于 REGISTRY.md）
    inline constexpr char command_short_opt_none = '\0';
    /// 长选项前缀（登记于 REGISTRY.md）
    inline constexpr std::string_view command_long_opt_prefix = "--";
    /// 短选项前缀（登记于 REGISTRY.md）
    inline constexpr std::string_view command_short_opt_prefix = "-";
    /// 选项解析终止分隔符（登记于 REGISTRY.md）
    inline constexpr std::string_view command_opt_terminator = "--";
    /// 选项键值分隔符（登记于 REGISTRY.md）
    inline constexpr std::string_view command_opt_kv_sep = "=";

    /// 统一选项规格表项（替代 alib5 割裂的五张表；同时支持长短名、开关、默认值、必填与描述）
    struct OptionSpec {
        std::string_view long_name {};
        char short_name { command_short_opt_none };
        bool is_flag { false };
        bool required { false };
        std::optional<std::string_view> default_value { std::nullopt };
        std::string_view description {};
        std::string_view value_name {};

        [[nodiscard]] static constexpr OptionSpec flag(
            std::string_view name,
            char short_opt = command_short_opt_none,
            std::string_view desc = {}
        ) noexcept {
            return OptionSpec {
                .long_name = name,
                .short_name = short_opt,
                .is_flag = true,
                .required = false,
                .default_value = std::nullopt,
                .description = desc,
                .value_name = {}
            };
        }

        [[nodiscard]] static constexpr OptionSpec value(
            std::string_view name,
            char short_opt = command_short_opt_none,
            std::optional<std::string_view> default_val = std::nullopt,
            std::string_view desc = {},
            bool is_required = false,
            std::string_view val_name = {}
        ) noexcept {
            return OptionSpec {
                .long_name = name,
                .short_name = short_opt,
                .is_flag = false,
                .required = is_required,
                .default_value = default_val,
                .description = desc,
                .value_name = val_name
            };
        }
    };

    /// 命令处理器执行流控状态
    enum class CommandFlow : std::uint8_t {
        Continue = 0, ///< 正常完成，继续后续路由链路
        Stop = 1,     ///< 立即终止后续路由链路
        Skip = 2      ///< 跳过（不视为有效结果）
    };

    /// 命令处理器返回值（清晰语义替代 CommandOutput(bool)）
    struct CommandResult {
        CommandFlow flow { CommandFlow::Continue };
        std::int32_t code { command_ok_code };

        [[nodiscard]] static constexpr CommandResult ok(std::int32_t exit_code = command_ok_code) noexcept {
            return CommandResult { CommandFlow::Continue, exit_code };
        }

        [[nodiscard]] static constexpr CommandResult stop(std::int32_t exit_code = command_ok_code) noexcept {
            return CommandResult { CommandFlow::Stop, exit_code };
        }

        [[nodiscard]] static constexpr CommandResult skip() noexcept {
            return CommandResult { CommandFlow::Skip, command_ok_code };
        }

        [[nodiscard]] constexpr bool is_ok() const noexcept { return flow == CommandFlow::Continue; }
        [[nodiscard]] constexpr bool is_stop() const noexcept { return flow == CommandFlow::Stop; }
        [[nodiscard]] constexpr bool is_skip() const noexcept { return flow == CommandFlow::Skip; }

        [[nodiscard]] constexpr bool operator==(const CommandResult&) const noexcept = default;
    };

    /// 帮助文档渲染配置（支持全局概览、子命令定向帮助、颜色 Tag 开关与自定义表格样式）
    struct HelpOptions {
        bool colored { true };
        std::string_view route_path {};           ///< 空表示根级总览；非空如 `"server/{id}/start"` 仅渲染该子命令帮助
        RouterNodeId target_node { router_invalid_node }; ///< 若非 router_invalid_node 则优先按节点 ID 定向渲染
        bool show_subcommand_options { true };    ///< 根级总览中是否按子命令分组展示局部选项
        std::optional<table::TableConfig> table_cfg { std::nullopt }; ///< 未设置时采用清爽无边框风格
    };

    class Command;
    class CommandContext;

    /// 命令处理器概念：支持 `fn(const CommandContext&) -> CommandResult | void`（登记于 REGISTRY.md）
    template<class Fn>
    concept IsCommandHandler = requires(Fn&& fn, const CommandContext& ctx) {
        std::forward<Fn>(fn)(ctx);
    } && (
        std::same_as<std::invoke_result_t<Fn, const CommandContext&>, void> ||
        std::convertible_to<std::invoke_result_t<Fn, const CommandContext&>, CommandResult>
    );

    /// 反射结构体命令处理器概念：支持 `fn(const CommandContext&, OptsT&&) -> CommandResult | void`（兼容 `const OptsT&` / `OptsT&&` / 按值 `OptsT`；登记于 REGISTRY.md）
    template<class Fn, class OptsT>
    concept IsCommandStructHandler = requires(Fn&& fn, const CommandContext& ctx, OptsT&& opts) {
        std::forward<Fn>(fn)(ctx, std::move(opts));
    } && (
        std::same_as<std::invoke_result_t<Fn, const CommandContext&, OptsT&&>, void> ||
        std::convertible_to<std::invoke_result_t<Fn, const CommandContext&, OptsT&&>, CommandResult>
    );

    namespace internal {

        /// PMR 存储的规范化选项定义
        struct StoredOptionSpec {
            using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

            std::pmr::string canonical_name;
            char short_name { command_short_opt_none };
            bool is_flag { false };
            bool required { false };
            bool has_default { false };
            std::pmr::string default_value;
            std::pmr::string description;
            std::pmr::string value_name;
            RouterNodeId scope_node { router_root_node };

            explicit StoredOptionSpec(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
                : canonical_name(mem)
                , default_value(mem)
                , description(mem)
                , value_name(mem) {}

            StoredOptionSpec(const allocator_type& alloc)
                : StoredOptionSpec(alloc.resource()) {}

            StoredOptionSpec(const StoredOptionSpec& other, const allocator_type& alloc)
                : canonical_name(other.canonical_name, alloc.resource())
                , short_name(other.short_name)
                , is_flag(other.is_flag)
                , required(other.required)
                , has_default(other.has_default)
                , default_value(other.default_value, alloc.resource())
                , description(other.description, alloc.resource())
                , value_name(other.value_name, alloc.resource())
                , scope_node(other.scope_node) {}

            StoredOptionSpec(StoredOptionSpec&& other, const allocator_type& alloc)
                : canonical_name(std::move(other.canonical_name), alloc.resource())
                , short_name(other.short_name)
                , is_flag(other.is_flag)
                , required(other.required)
                , has_default(other.has_default)
                , default_value(std::move(other.default_value), alloc.resource())
                , description(std::move(other.description), alloc.resource())
                , value_name(std::move(other.value_name), alloc.resource())
                , scope_node(other.scope_node) {}

            StoredOptionSpec(const StoredOptionSpec&) = default;
            StoredOptionSpec(StoredOptionSpec&&) noexcept = default;
            StoredOptionSpec& operator=(const StoredOptionSpec&) = default;
            StoredOptionSpec& operator=(StoredOptionSpec&&) noexcept = default;
        };

        /// 帮助示例条目
        struct StoredExample {
            using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

            std::pmr::string cmdline;
            std::pmr::string description;

            explicit StoredExample(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
                : cmdline(mem)
                , description(mem) {}

            StoredExample(const allocator_type& alloc)
                : StoredExample(alloc.resource()) {}

            StoredExample(const StoredExample& other, const allocator_type& alloc)
                : cmdline(other.cmdline, alloc.resource())
                , description(other.description, alloc.resource()) {}

            StoredExample(StoredExample&& other, const allocator_type& alloc)
                : cmdline(std::move(other.cmdline), alloc.resource())
                , description(std::move(other.description), alloc.resource()) {}

            StoredExample(const StoredExample&) = default;
            StoredExample(StoredExample&&) noexcept = default;
            StoredExample& operator=(const StoredExample&) = default;
            StoredExample& operator=(StoredExample&&) noexcept = default;
        };

        /// 每个路由节点关联的局部选项与元信息
        struct NodeOptionTable {
            using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

            std::pmr::string description;
            std::pmr::vector<StoredExample> examples;
            std::pmr::vector<std::size_t> spec_indices;
            HashMap<
                std::pmr::string,
                std::size_t,
                TransparentStringHash,
                TransparentStringEqual
            > long_index;
            HashMap<char, std::size_t> short_index;

            explicit NodeOptionTable(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
                : description(mem)
                , examples(mem)
                , spec_indices(mem)
                , long_index(mem)
                , short_index(mem) {}

            NodeOptionTable(const allocator_type& alloc)
                : NodeOptionTable(alloc.resource()) {}

            NodeOptionTable(const NodeOptionTable& other, const allocator_type& alloc)
                : description(other.description, alloc.resource())
                , examples(other.examples, alloc.resource())
                , spec_indices(other.spec_indices, alloc.resource())
                , long_index(other.long_index, alloc.resource())
                , short_index(other.short_index, alloc.resource()) {}

            NodeOptionTable(NodeOptionTable&& other, const allocator_type& alloc)
                : description(std::move(other.description), alloc.resource())
                , examples(std::move(other.examples), alloc.resource())
                , spec_indices(std::move(other.spec_indices), alloc.resource())
                , long_index(std::move(other.long_index), alloc.resource())
                , short_index(std::move(other.short_index), alloc.resource()) {}

            NodeOptionTable(const NodeOptionTable&) = default;
            NodeOptionTable(NodeOptionTable&&) noexcept = default;
            NodeOptionTable& operator=(const NodeOptionTable&) = default;
            NodeOptionTable& operator=(NodeOptionTable&&) noexcept = default;
        };

        /// 单层解析出的选项值映射（canonical_name -> ArgValue）
        struct ParsedOptionLayer {
            using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

            RouterNodeId node_id { router_root_node };
            HashMap<
                std::string_view,
                ArgValue,
                TransparentStringHash,
                TransparentStringEqual
            > values;

            explicit ParsedOptionLayer(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
                : values(mem) {}

            ParsedOptionLayer(const allocator_type& alloc)
                : ParsedOptionLayer(alloc.resource()) {}

            ParsedOptionLayer(const ParsedOptionLayer& other, const allocator_type& alloc)
                : node_id(other.node_id)
                , values(other.values, alloc.resource()) {}

            ParsedOptionLayer(ParsedOptionLayer&& other, const allocator_type& alloc)
                : node_id(other.node_id)
                , values(std::move(other.values), alloc.resource()) {}

            ParsedOptionLayer(const ParsedOptionLayer&) = default;
            ParsedOptionLayer(ParsedOptionLayer&&) noexcept = default;
            ParsedOptionLayer& operator=(const ParsedOptionLayer&) = default;
            ParsedOptionLayer& operator=(ParsedOptionLayer&&) noexcept = default;
        };

        /// 规范化选项名（去掉前导 `-` / `--`）
        [[nodiscard]] inline std::string_view normalize_option_name(std::string_view raw) noexcept {
            if (raw.starts_with(command_long_opt_prefix)) {
                return raw.substr(command_long_opt_prefix.size());
            }
            if (raw.starts_with(command_short_opt_prefix)) {
                return raw.substr(command_short_opt_prefix.size());
            }
            return raw;
        }

        /// 默认清爽无边框 Help 表格配置（支持 UTF-8/CJK 列宽对齐与颜色 Tag 合并）
        [[nodiscard]] inline table::TableConfig default_help_table_config() {
            table::TableConfig cfg;
            cfg.enable_lborder = false;
            cfg.enable_rborder = false;
            cfg.enable_top_border = false;
            cfg.enable_bottom_border = false;
            cfg.enable_line_sep = false;
            cfg.enable_mid_sep = true;
            cfg.mid_column_sep = "  ";
            cfg.base_padding = 0;
            return cfg;
        }

        // ==================== C++26 反射命令选项提取 ====================

        template<class T> struct IsCmdDescAttr : std::false_type {};
        template<std::size_t N> struct IsCmdDescAttr<attr::desc<N>> : std::true_type {};

        template<class T> struct IsCmdValueNameAttr : std::false_type {};
        template<std::size_t N> struct IsCmdValueNameAttr<attr::value_name<N>> : std::true_type {};

        template<class T> struct IsCmdRenameAttr : std::false_type {};
        template<std::size_t N> struct IsCmdRenameAttr<attr::rename<N>> : std::true_type {};

        template<class T> struct IsCmdOptional : std::false_type {};
        template<class U> struct IsCmdOptional<std::optional<U>> : std::true_type {};

        template<std::meta::info Member>
        consteval std::string_view reflect_member_identifier() {
            return []() consteval -> std::string_view {
                try {
                    return std::meta::identifier_of(Member);
                } catch (const std::meta::exception&) {
                    return {};
                }
            }();
        }

        template<std::meta::info Member>
        consteval bool reflect_cmd_skip() {
            static constexpr auto annos = std::define_static_array([]() consteval {
                try {
                    return std::meta::annotations_of(Member);
                } catch (const std::meta::exception&) {
                    return std::vector<std::meta::info>{};
                }
            }());
            template for (constexpr auto a : annos) {
                using AT = std::remove_cvref_t<typename[:std::meta::type_of(a):]>;
                if constexpr (std::same_as<AT, attr::Skip>) {
                    constexpr auto val = std::meta::extract<AT>(a);
                    if (attr::has_scope(val.scope, attr::Scope::Deserialize)) {
                        return true;
                    }
                }
            }
            return false;
        }

        template<std::meta::info Member>
        consteval std::string_view reflect_cmd_long_name() {
            static constexpr auto annos = std::define_static_array([]() consteval {
                try {
                    return std::meta::annotations_of(Member);
                } catch (const std::meta::exception&) {
                    return std::vector<std::meta::info>{};
                }
            }());
            template for (constexpr auto a : annos) {
                using AT = std::remove_cvref_t<typename[:std::meta::type_of(a):]>;
                if constexpr (IsCmdRenameAttr<AT>::value) {
                    return std::string_view(std::define_static_string(std::meta::extract<AT>(a).view()));
                }
            }
            return reflect_member_identifier<Member>();
        }

        template<std::meta::info Member>
        consteval char reflect_cmd_short_name() {
            static constexpr auto annos = std::define_static_array([]() consteval {
                try {
                    return std::meta::annotations_of(Member);
                } catch (const std::meta::exception&) {
                    return std::vector<std::meta::info>{};
                }
            }());
            template for (constexpr auto a : annos) {
                using AT = std::remove_cvref_t<typename[:std::meta::type_of(a):]>;
                if constexpr (std::same_as<AT, attr::short_name>) {
                    return std::meta::extract<AT>(a).value;
                }
            }
            return command_short_opt_none;
        }

        template<std::meta::info Member>
        consteval std::string_view reflect_cmd_desc() {
            static constexpr auto annos = std::define_static_array([]() consteval {
                try {
                    return std::meta::annotations_of(Member);
                } catch (const std::meta::exception&) {
                    return std::vector<std::meta::info>{};
                }
            }());
            template for (constexpr auto a : annos) {
                using AT = std::remove_cvref_t<typename[:std::meta::type_of(a):]>;
                if constexpr (IsCmdDescAttr<AT>::value) {
                    return std::string_view(std::define_static_string(std::meta::extract<AT>(a).view()));
                }
            }
            return {};
        }

        template<std::meta::info Member>
        consteval std::string_view reflect_cmd_value_name() {
            static constexpr auto annos = std::define_static_array([]() consteval {
                try {
                    return std::meta::annotations_of(Member);
                } catch (const std::meta::exception&) {
                    return std::vector<std::meta::info>{};
                }
            }());
            template for (constexpr auto a : annos) {
                using AT = std::remove_cvref_t<typename[:std::meta::type_of(a):]>;
                if constexpr (IsCmdValueNameAttr<AT>::value) {
                    return std::string_view(std::define_static_string(std::meta::extract<AT>(a).view()));
                }
            }
            return {};
        }

        template<std::meta::info Member>
        consteval bool reflect_cmd_required() {
            static constexpr auto annos = std::define_static_array([]() consteval {
                try {
                    return std::meta::annotations_of(Member);
                } catch (const std::meta::exception&) {
                    return std::vector<std::meta::info>{};
                }
            }());
            template for (constexpr auto a : annos) {
                using AT = std::remove_cvref_t<typename[:std::meta::type_of(a):]>;
                if constexpr (std::same_as<AT, attr::RequiredTag>) {
                    return true;
                }
            }
            return false;
        }

        template<class T>
        inline std::optional<std::string> format_option_default(const T& val) {
            using U = std::remove_cvref_t<T>;
            if constexpr (IsCmdOptional<U>::value) {
                if (!val.has_value()) return std::nullopt;
                return format_option_default(*val);
            } else if constexpr (std::same_as<U, bool>) {
                return val ? std::string("true") : std::string("false");
            } else if constexpr (std::same_as<U, std::string> || std::same_as<U, std::pmr::string> || std::same_as<U, std::string_view>) {
                return std::string(val);
            } else if constexpr (std::integral<U> || std::floating_point<U>) {
                char buf[64];
                auto res = std::to_chars(buf, buf + sizeof(buf), val);
                if (res.ec == std::errc{}) {
                    return std::string(buf, static_cast<std::size_t>(res.ptr - buf));
                }
                return std::nullopt;
            } else {
                return std::nullopt;
            }
        }

    } // namespace internal

    /// 分发期传递给路由处理器的只读执行上下文
    class CommandContext {
    public:
        bool is_terminal { false };                     ///< 是否为命中路径的最深层终端处理器
        std::size_t depth { 0 };                        ///< 当前处理器在命中路由链中的 0-based 深度
        RouterNodeId node_id { router_root_node };      ///< 当前命中的路由节点 ID
        std::span<const std::string_view> routes {};    ///< 沿路径命中的路由段名列表
        const Command* command { nullptr };             ///< 所属 Command 实例指针

        CommandContext(
            const Command& cmd,
            const Router::DispatchResult& dispatch,
            const std::pmr::vector<internal::ParsedOptionLayer>& layers,
            std::size_t layer_index,
            std::size_t route_depth,
            RouterNodeId nid,
            bool terminal,
            Reporter rep
        ) noexcept
            : is_terminal(terminal)
            , depth(route_depth)
            , node_id(nid)
            , routes(dispatch.routes.data(), dispatch.routes.size())
            , command(&cmd)
            , m_dispatch(&dispatch)
            , m_layers(&layers)
            , m_layer_index(layer_index)
            , m_reporter(rep) {}

        /// 获取路由通配捕获参数（`{key}` 或 `*rest`）的 ArgValue
        [[nodiscard]] inline ArgValue param(std::string_view name) const noexcept {
            if (!m_dispatch) return ArgValue::none();
            return m_dispatch->key(name);
        }

        /// 安全转换路由通配参数（失败返回 nullopt）
        template<class T>
        [[nodiscard]] inline std::optional<T> try_param(std::string_view name) const {
            return param(name).try_to<T>();
        }

        /// 转换路由通配参数（失败经 Reporter 上报）
        template<class T>
        [[nodiscard]] inline T param(std::string_view name, Reporter rep) const {
            return param(name).to<T>(rep);
        }

        /// 转换路由通配参数（使用本次分发的 Reporter）
        template<class T>
        [[nodiscard]] inline T param(std::string_view name) const {
            return param(name).to<T>(m_reporter);
        }

        /// 带默认回退的路由通配参数转换
        template<class T>
        [[nodiscard]] inline T param_or(std::string_view name, T default_val) const {
            return param(name).to_or<T>(std::move(default_val));
        }

        [[nodiscard]] inline bool has_param(std::string_view name) const noexcept {
            return param(name).valid();
        }

        /// 按回退顺序（当前层 -> 更浅层 -> 根层 -> 注册默认值）获取选项 ArgValue
        [[nodiscard]] ArgValue opt(std::string_view name) const noexcept;

        /// 仅检查选项是否在命令行中显式提供（不含注册默认值）
        [[nodiscard]] ArgValue explicit_opt(std::string_view name) const noexcept;

        /// 安全转换选项值（失败返回 nullopt）
        template<class T>
        [[nodiscard]] inline std::optional<T> try_opt(std::string_view name) const {
            return opt(name).try_to<T>();
        }

        /// 转换选项值（失败经 Reporter 上报）
        template<class T>
        [[nodiscard]] inline T opt(std::string_view name, Reporter rep) const {
            return opt(name).to<T>(rep);
        }

        /// 转换选项值（使用本次分发的 Reporter）
        template<class T>
        [[nodiscard]] inline T opt(std::string_view name) const {
            return opt(name).to<T>(m_reporter);
        }

        /// 带默认回退的选项值转换
        template<class T>
        [[nodiscard]] inline T opt_or(std::string_view name, T default_val) const {
            return opt(name).to_or<T>(std::move(default_val));
        }

        /// 选项是否有效（显式提供或具有注册默认值）
        [[nodiscard]] inline bool has_opt(std::string_view name) const noexcept {
            return opt(name).valid();
        }

        /// 查询布尔开关选项（未出现返回 false；支持 `--flag=false` 显式关闭）
        [[nodiscard]] inline bool flag(std::string_view name) const noexcept {
            const ArgValue v = opt(name);
            if (!v.valid()) return false;
            return v.to_or<bool>(true);
        }

        /// 路由匹配完成后剩余的未消费位置参数
        [[nodiscard]] inline std::span<const std::string_view> remains() const noexcept {
            if (!m_dispatch) return {};
            return std::span<const std::string_view>(m_dispatch->remains.data(), m_dispatch->remains.size());
        }

        /// 获取本次分发的 Reporter
        [[nodiscard]] inline Reporter reporter() const noexcept {
            return m_reporter;
        }

    private:
        const Router::DispatchResult* m_dispatch { nullptr };
        const std::pmr::vector<internal::ParsedOptionLayer>* m_layers { nullptr };
        std::size_t m_layer_index { 0 };
        Reporter m_reporter { Reporter::silent() };
    };

    /// 树形路由命令行解释器（Parser -> Router -> Command 应用层，零 adata 依赖）
    class Command {
    public:
        using HandlerFn = std::function<CommandResult(const CommandContext&)>;

        /// 单次命令分发摘要
        struct DispatchSummary {
            bool ok { true };
            bool matched { false };
            std::int32_t last_code { command_ok_code };
            std::pmr::vector<CommandResult> results;

            explicit DispatchSummary(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
                : results(mem) {}
        };

        /// 流式路由注册句柄（仅持有 Command* + RouterNodeId，绝不因节点池扩容悬垂）
        struct RouteHandle {
            Command* cmd { nullptr };
            RouterNodeId node_id { router_invalid_node };

            [[nodiscard]] inline bool valid() const noexcept {
                return cmd != nullptr && node_id != router_invalid_node;
            }

            /// 在当前路由节点注册局部选项
            inline RouteHandle& option(OptionSpec spec, Reporter rep = Reporter::silent()) {
                if (valid()) {
                    (void)cmd->add_option(node_id, spec, rep);
                }
                return *this;
            }

            /// 设置当前路由节点的帮助描述
            RouteHandle& desc(std::string_view description);

            /// 为当前路由节点添加一条帮助示例
            RouteHandle& example(std::string_view cmdline, std::string_view description = {});

            /// 在当前路由节点下注册子路由处理器
            template<IsCommandHandler Fn>
            RouteHandle on(std::string_view sub_path, Fn&& fn, Reporter rep = Reporter::silent());

            /// 在当前路由节点下注册反射结构体选项子路由处理器
            template<class OptsT, IsCommandStructHandler<OptsT> Fn>
            RouteHandle on(std::string_view sub_path, Fn&& fn, Reporter rep = Reporter::silent());

            /// 在当前路由节点下创建/获取子路由组
            RouteHandle group(std::string_view sub_path, Reporter rep = Reporter::silent());
        };

        /// 可流式输出的帮助视图（支持 StreamedContext 颜色 Tag 透传与纯文本渲染）
        struct HelpView {
            const Command* cmd { nullptr };
            HelpOptions opts {};

            [[nodiscard]] std::pmr::string str(std::pmr::memory_resource* mem = nullptr) const;

            template<class Context>
            Context&& self_forward(Context&& ctx) const {
                if (cmd) {
                    cmd->render_help_into(ctx, opts);
                }
                return std::move(ctx);
            }
        };

        explicit Command(std::pmr::memory_resource* mem = std::pmr::get_default_resource());

        [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept {
            return m_mem;
        }

        [[nodiscard]] inline const Router& router() const noexcept { return m_router; }
        [[nodiscard]] inline Router& router() noexcept { return m_router; }

        /// 设置程序/命令根名称（用于帮助头与 Usage 行显示）
        Command& set_name(std::string_view name);
        /// 设置版本号（用于帮助头显示）
        Command& set_version(std::string_view version);
        /// 设置命令根描述（用于帮助头显示）
        Command& set_description(std::string_view description);
        /// 添加根级帮助示例
        Command& example(std::string_view cmdline, std::string_view description = {});

        /// 清空所有路由、处理器与选项定义
        void clear();

        /// 注册全局选项（挂载于 router_root_node）
        inline Command& option(OptionSpec spec, Reporter rep = Reporter::silent()) {
            (void)add_option(router_root_node, spec, rep);
            return *this;
        }

        /// 在指定路由节点注册选项（全局选项传 router_root_node）
        bool add_option(RouterNodeId node_id, OptionSpec spec, Reporter rep = Reporter::silent());

        /// 注册默认兜底处理器（当无路由命中或节点无专属处理器时触发）
        template<IsCommandHandler Fn>
        Command& set_default(Fn&& fn) {
            m_default_handler = wrap_handler(std::forward<Fn>(fn));
            return *this;
        }

        /// C++26 反射结构体默认兜底处理器：`cmd.set_default<AppOpts>([](const CommandContext&, const AppOpts&) { ... })`
        template<class OptsT, IsCommandStructHandler<OptsT> Fn>
        Command& set_default(Fn&& fn, Reporter rep = Reporter::silent()) {
            m_default_handler = wrap_struct_handler<OptsT>(std::forward<Fn>(fn));
            register_struct_options<OptsT>(router_root_node, rep);
            return *this;
        }

        /// 创建或获取路由组句柄（不绑定处理器，用于挂载共享选项与子路由）
        RouteHandle group(std::string_view path, Reporter rep = Reporter::silent());

        /// 查找已有路由路径对应的节点 ID（不存在返回 router_invalid_node）
        [[nodiscard]] RouterNodeId find_route_node(std::string_view path) const;

        /// 注册路由处理器：`cmd.on("server/{id}/start", handler)`
        template<IsCommandHandler Fn>
        RouteHandle on(std::string_view path, Fn&& fn, Reporter rep = Reporter::silent()) {
            return register_route_under(router_root_node, path, wrap_handler(std::forward<Fn>(fn)), rep);
        }

        /// C++26 反射结构体语法糖：`cmd.on<StartOpts>("server/{id}/start", [](const CommandContext&, const StartOpts&) { ... })`
        template<class OptsT, IsCommandStructHandler<OptsT> Fn>
        RouteHandle on(std::string_view path, Fn&& fn, Reporter rep = Reporter::silent()) {
            return register_struct_route_under<OptsT>(router_root_node, path, std::forward<Fn>(fn), rep);
        }

        /// 从命令行字符串解析并分发执行
        DispatchSummary from_str(std::string_view cmdline, Reporter rep = Reporter::silent()) const;

        /// 从 main(argc, argv) 解析并分发执行
        DispatchSummary from_args(
            int argc,
            const char* const argv[],
            bool skip_program_name = true,
            Reporter rep = Reporter::silent()
        ) const;

        /// 直接分发已解析的 TokenParser
        DispatchSummary dispatch(
            const TokenParser& parser,
            bool skip_head = false,
            Reporter rep = Reporter::silent()
        ) const;

        /// 构造可流式输出的帮助视图（支持 `lg(LogLevel::Info) << cmd.help() << endlog;`）
        [[nodiscard]] inline HelpView help(HelpOptions opts) const {
            return HelpView { this, std::move(opts) };
        }

        [[nodiscard]] inline HelpView help(bool colored = true) const {
            return HelpView { this, HelpOptions { .colored = colored } };
        }

        /// 构造指定子命令路径的定向帮助视图（如 `cmd.help("server/{id}/start")`）
        [[nodiscard]] inline HelpView help(std::string_view route_path, bool colored = true) const {
            return HelpView { this, HelpOptions { .colored = colored, .route_path = route_path } };
        }

        /// 构造指定节点的定向帮助视图
        [[nodiscard]] inline HelpView help(RouterNodeId nid, bool colored = true) const {
            return HelpView { this, HelpOptions { .colored = colored, .target_node = nid } };
        }

        /// 渲染纯文本帮助信息
        [[nodiscard]] inline std::pmr::string help_str(
            std::string_view route_path = {},
            std::pmr::memory_resource* mem = nullptr
        ) const {
            return help(HelpOptions { .colored = false, .route_path = route_path }).str(mem);
        }

        /// 将 CLI 级帮助信息渲染到通用流上下文（Usage + 对齐路由树 + 分域选项表 + 示例表，颜色全部走 LogCustomTag）
        template<class CTX>
        void render_help_into(CTX& ctx, const HelpOptions& opts = {}) const {
            constexpr bool has_tags = requires { ctx.tags; ctx.cache_str; };
            const bool colored = opts.colored;

            auto append_text = [&](std::string_view sv) {
                if (sv.empty()) return;
                if constexpr (requires { ctx.cache_str.append(sv); }) {
                    ctx.cache_str.append(sv);
                } else if constexpr (requires { ctx.append(sv); }) {
                    ctx.append(sv);
                }
            };

            auto emit_tag = [&](log_tag tag) {
                if (!colored) return;
                if constexpr (has_tags) {
                    LogCustomTag t {};
                    t.category = tag.category;
                    t.payload = tag.payload;
                    t.set_pos(ctx.cache_str.size());
                    ctx.tags.push_back(t);
                }
            };

            const auto c_reset   = lot::reset_color(command_help_color_category);
            const auto c_title   = lot::color(lot::Color::LWhite,   lot::Color::None, lot::Style::Bold, command_help_color_category);
            const auto c_section = lot::color(lot::Color::LGreen,   lot::Color::None, lot::Style::Bold, command_help_color_category);
            const auto c_branch  = lot::color(lot::Color::LWhite,   lot::Color::None, lot::Style::Bold, command_help_color_category);
            const auto c_leaf    = lot::color(lot::Color::LCyan,    lot::Color::None, lot::Style::None, command_help_color_category);
            const auto c_any     = lot::color(lot::Color::Yellow,   lot::Color::None, lot::Style::None, command_help_color_category);
            const auto c_catch   = lot::color(lot::Color::LMagenta, lot::Color::None, lot::Style::None, command_help_color_category);
            const auto c_req     = lot::color(lot::Color::LRed,     lot::Color::None, lot::Style::Bold, command_help_color_category);
            const auto c_dim     = lot::color(lot::Color::LBlack,   lot::Color::None, lot::Style::Dim,  command_help_color_category);

            // 解析目标节点（根总览 vs 子命令定向帮助）
            RouterNodeId root_target = router_root_node;
            if (opts.target_node != router_invalid_node && opts.target_node < m_router.node_count()) {
                root_target = opts.target_node;
            } else if (!opts.route_path.empty()) {
                const RouterNodeId found = find_route_node(opts.route_path);
                if (found != router_invalid_node) {
                    root_target = found;
                }
            }
            const bool is_sub_help = (root_target != router_root_node);
            const std::string_view prog_name = m_name.empty() ? std::string_view("command") : std::string_view(m_name);
            const table::TableConfig tbl_cfg = opts.table_cfg.value_or(internal::default_help_table_config());

            auto make_help_table = [&]() {
                table::Table tbl(tbl_cfg, m_mem);
                if (colored) {
                    tbl.register_tag_merger(command_help_color_category, &lot::merge_color_payload);
                }
                return tbl;
            };

            auto has_children = [&](RouterNodeId nid) noexcept -> bool {
                const RouterNode& rn = m_router.node(nid);
                return !rn.children.empty() ||
                       rn.any_child != router_invalid_node ||
                       rn.catch_all_child != router_invalid_node;
            };

            // 1. 头部标题（程序名 / 子命令全名 + 版本 + 描述）
            emit_tag(c_title);
            append_text(prog_name);
            if (is_sub_help) {
                const std::pmr::string sub_path = build_node_display_chain(root_target);
                if (!sub_path.empty()) {
                    append_text(" ");
                    append_text(sub_path);
                }
            }
            emit_tag(c_reset);

            if (!is_sub_help && !m_version.empty()) {
                emit_tag(c_dim);
                append_text(" ");
                append_text(m_version);
                emit_tag(c_reset);
            }

            std::string_view header_desc = m_description;
            if (is_sub_help && root_target < m_node_tables.size() && !m_node_tables[root_target].description.empty()) {
                header_desc = m_node_tables[root_target].description;
            }
            if (!header_desc.empty()) {
                append_text("\n  ");
                append_text(header_desc);
            }
            append_text("\n\n");

            // 2. 自动生成 Usage 行
            emit_tag(c_section);
            append_text("Usage:\n");
            emit_tag(c_reset);
            append_text("  ");
            emit_tag(c_title);
            append_text(prog_name);
            emit_tag(c_reset);

            if (is_sub_help) {
                // 迭代收集从 root 到 root_target 的路径段（零递归）
                std::pmr::vector<RouterNodeId> chain(m_mem);
                for (RouterNodeId cur = root_target;
                     cur != router_invalid_node && cur != router_root_node;
                     cur = m_router.node(cur).parent) {
                    chain.push_back(cur);
                }
                std::reverse(chain.begin(), chain.end());
                for (RouterNodeId seg_id : chain) {
                    const RouterNode& rn = m_router.node(seg_id);
                    append_text(" ");
                    if (rn.rule == RouteMatchRule::Any) {
                        emit_tag(c_any);
                        append_text("<");
                        append_text(rn.name);
                        append_text(">");
                        emit_tag(c_reset);
                    } else if (rn.rule == RouteMatchRule::CatchAll) {
                        emit_tag(c_catch);
                        append_text("[");
                        append_text(rn.name);
                        append_text("...]");
                        emit_tag(c_reset);
                    } else {
                        emit_tag(c_leaf);
                        append_text(rn.name);
                        emit_tag(c_reset);
                    }
                }
            }

            if (has_children(root_target)) {
                append_text(" ");
                emit_tag(c_leaf);
                append_text("<COMMAND>");
                emit_tag(c_reset);
            }

            // 在 Usage 行高亮该作用域的必填选项
            if (root_target < m_node_tables.size()) {
                for (std::size_t idx : m_node_tables[root_target].spec_indices) {
                    const auto& sp = m_specs[idx];
                    if (!sp.required) continue;
                    append_text(" ");
                    emit_tag(c_req);
                    append_text(command_long_opt_prefix);
                    append_text(sp.canonical_name);
                    if (!sp.is_flag) {
                        append_text(" <");
                        append_text(sp.value_name.empty() ? std::string_view("VALUE") : std::string_view(sp.value_name));
                        append_text(">");
                    }
                    emit_tag(c_reset);
                }
            }

            if (!m_specs.empty()) {
                append_text(" ");
                emit_tag(c_dim);
                append_text("[OPTIONS]");
                emit_tag(c_reset);
            }
            append_text("\n");

            // 3. 迭代 DFS 渲染命令树（放入无边框 Table 实现 UTF-8/CJK 描述列对齐，严禁递归）
            if (has_children(root_target)) {
                append_text("\n");
                emit_tag(c_section);
                append_text(is_sub_help ? "Subcommands:\n" : "Commands:\n");
                emit_tag(c_reset);

                struct DfsFrame {
                    RouterNodeId node_id { router_invalid_node };
                    std::size_t depth { 0 };
                    bool is_last { false };
                };

                auto collect_sorted_children = [&](RouterNodeId pid, std::pmr::vector<RouterNodeId>& out) {
                    out.clear();
                    const RouterNode& pnode = m_router.node(pid);
                    out.reserve(pnode.children.size() + 2);
                    for (const auto& [_, cid] : pnode.children) {
                        out.push_back(cid);
                    }
                    std::sort(out.begin(), out.end(), [&](RouterNodeId a, RouterNodeId b) {
                        return m_router.node(a).name < m_router.node(b).name;
                    });
                    if (pnode.any_child != router_invalid_node) {
                        out.push_back(pnode.any_child);
                    }
                    if (pnode.catch_all_child != router_invalid_node) {
                        out.push_back(pnode.catch_all_child);
                    }
                };

                std::pmr::vector<DfsFrame> stack(m_mem);
                std::pmr::vector<RouterNodeId> children_buf(m_mem);
                std::pmr::vector<bool> active_guides(m_mem);

                collect_sorted_children(root_target, children_buf);
                for (std::size_t i = children_buf.size(); i > 0; --i) {
                    stack.push_back(DfsFrame {
                        .node_id = children_buf[i - 1],
                        .depth = 0,
                        .is_last = (i == children_buf.size())
                    });
                }

                table::Table tree_tbl = make_help_table();
                std::uint32_t row = 0;

                while (!stack.empty()) {
                    const DfsFrame cur = stack.back();
                    stack.pop_back();

                    if (active_guides.size() <= cur.depth) {
                        active_guides.resize(cur.depth + 1, false);
                    }

                    auto col0 = tree_tbl[row][0];
                    col0 << "  ";
                    if (colored) col0 << c_dim;
                    for (std::size_t d = 0; d < cur.depth; ++d) {
                        col0 << (active_guides[d] ? "│   " : "    ");
                    }
                    col0 << (cur.is_last ? "└── " : "├── ");
                    if (colored) col0 << c_reset;

                    active_guides[cur.depth] = !cur.is_last;

                    const RouterNode& rnode = m_router.node(cur.node_id);
                    const bool is_leaf = !has_children(cur.node_id);

                    if (rnode.rule == RouteMatchRule::Any) {
                        if (colored) col0 << c_any;
                        col0 << "{" << rnode.name << "}";
                        if (colored) col0 << c_reset;
                    } else if (rnode.rule == RouteMatchRule::CatchAll) {
                        if (colored) col0 << c_catch;
                        col0 << "*" << rnode.name;
                        if (colored) col0 << c_reset;
                    } else {
                        if (colored) col0 << (is_leaf ? c_leaf : c_branch);
                        col0 << rnode.name;
                        if (colored) col0 << c_reset;
                    }

                    if (cur.node_id < m_node_tables.size() && !m_node_tables[cur.node_id].description.empty()) {
                        tree_tbl[row][1] << m_node_tables[cur.node_id].description;
                    } else {
                        tree_tbl[row][1] << "";
                    }

                    ++row;

                    collect_sorted_children(cur.node_id, children_buf);
                    for (std::size_t i = children_buf.size(); i > 0; --i) {
                        stack.push_back(DfsFrame {
                            .node_id = children_buf[i - 1],
                            .depth = cur.depth + 1,
                            .is_last = (i == children_buf.size())
                        });
                    }
                }

                tree_tbl.render_into_context(ctx);
            }

            // 4. 分域选项表渲染辅助
            auto render_option_group = [&](std::string_view title, const std::pmr::vector<std::size_t>& indices) {
                if (indices.empty()) return;

                std::pmr::vector<std::size_t> sorted(indices.begin(), indices.end(), m_mem);
                std::sort(sorted.begin(), sorted.end(), [&](std::size_t a, std::size_t b) {
                    return m_specs[a].canonical_name < m_specs[b].canonical_name;
                });

                append_text("\n");
                emit_tag(c_section);
                append_text(title);
                append_text(":\n");
                emit_tag(c_reset);

                table::Table opt_tbl = make_help_table();
                std::uint32_t row = 0;

                for (std::size_t idx : sorted) {
                    const auto& sp = m_specs[idx];

                    // Col 0: "  -p, --port <PORT>"
                    std::pmr::string sig(m_mem);
                    sig.append("  ");
                    if (sp.short_name != command_short_opt_none) {
                        sig.push_back('-');
                        sig.push_back(sp.short_name);
                        if (!sp.canonical_name.empty() &&
                            !(sp.canonical_name.size() == 1 && sp.canonical_name[0] == sp.short_name)) {
                            sig.append(", ");
                        }
                    } else {
                        sig.append("    ");
                    }
                    if (!sp.canonical_name.empty() &&
                        !(sp.short_name != command_short_opt_none &&
                          sp.canonical_name.size() == 1 &&
                          sp.canonical_name[0] == sp.short_name)) {
                        sig.append(command_long_opt_prefix);
                        sig.append(sp.canonical_name);
                    }
                    if (!sp.is_flag) {
                        sig.append(" <");
                        sig.append(sp.value_name.empty() ? std::string_view("VALUE") : std::string_view(sp.value_name));
                        sig.push_back('>');
                    }

                    if (colored) {
                        opt_tbl[row][0] << c_any << sig << c_reset;
                    } else {
                        opt_tbl[row][0] << sig;
                    }

                    // Col 1: Description + [required] / [default: ...]
                    auto col1 = opt_tbl[row][1];
                    if (!sp.description.empty()) {
                        col1 << sp.description;
                    }
                    if (sp.required) {
                        if (!sp.description.empty()) col1 << " ";
                        if (colored) col1 << c_req;
                        col1 << "[required]";
                        if (colored) col1 << c_reset;
                    } else if (sp.has_default) {
                        if (!sp.description.empty()) col1 << " ";
                        if (colored) col1 << c_dim;
                        col1 << "[default: " << sp.default_value << "]";
                        if (colored) col1 << c_reset;
                    }

                    ++row;
                }

                opt_tbl.render_into_context(ctx);
            };

            if (is_sub_help) {
                // 子命令帮助：局部选项 + 继承选项（沿父链向上聚合）
                if (root_target < m_node_tables.size()) {
                    render_option_group("Command Options", m_node_tables[root_target].spec_indices);
                }
                std::pmr::vector<std::size_t> inherited(m_mem);
                for (RouterNodeId p = m_router.node(root_target).parent;
                     p != router_invalid_node;
                     p = m_router.node(p).parent) {
                    if (p < m_node_tables.size()) {
                        for (std::size_t idx : m_node_tables[p].spec_indices) {
                            inherited.push_back(idx);
                        }
                    }
                }
                render_option_group("Inherited Options", inherited);
            } else {
                // 根级总览：Global Options 优先，其次按子命令路径分组展示局部选项
                if (router_root_node < m_node_tables.size()) {
                    render_option_group("Global Options", m_node_tables[router_root_node].spec_indices);
                }
                if (opts.show_subcommand_options) {
                    std::pmr::vector<RouterNodeId> scoped_nodes(m_mem);
                    for (RouterNodeId nid = 1; nid < m_node_tables.size(); ++nid) {
                        if (!m_node_tables[nid].spec_indices.empty()) {
                            scoped_nodes.push_back(nid);
                        }
                    }
                    std::sort(scoped_nodes.begin(), scoped_nodes.end(), [&](RouterNodeId a, RouterNodeId b) {
                        return build_node_path(a) < build_node_path(b);
                    });
                    for (RouterNodeId nid : scoped_nodes) {
                        std::pmr::string title("Options (", m_mem);
                        title.append(build_node_path(nid));
                        title.push_back(')');
                        render_option_group(title, m_node_tables[nid].spec_indices);
                    }
                }
            }

            // 5. 示例区（若当前目标节点配置了示例）
            if (root_target < m_node_tables.size() && !m_node_tables[root_target].examples.empty()) {
                append_text("\n");
                emit_tag(c_section);
                append_text("Examples:\n");
                emit_tag(c_reset);

                table::Table ex_tbl = make_help_table();
                std::uint32_t row = 0;
                for (const auto& ex : m_node_tables[root_target].examples) {
                    if (colored) {
                        ex_tbl[row][0] << "  " << c_leaf << ex.cmdline << c_reset;
                    } else {
                        ex_tbl[row][0] << "  " << ex.cmdline;
                    }
                    if (!ex.description.empty()) {
                        if (colored) {
                            ex_tbl[row][1] << c_dim << "# " << ex.description << c_reset;
                        } else {
                            ex_tbl[row][1] << "# " << ex.description;
                        }
                    } else {
                        ex_tbl[row][1] << "";
                    }
                    ++row;
                }
                ex_tbl.render_into_context(ctx);
            }
        }

    private:
        friend class CommandContext;

        template<IsCommandHandler Fn>
        static HandlerFn wrap_handler(Fn&& fn) {
            return [f = std::forward<Fn>(fn)](const CommandContext& ctx) mutable -> CommandResult {
                if constexpr (std::same_as<std::invoke_result_t<Fn, const CommandContext&>, void>) {
                    f(ctx);
                    return CommandResult::ok();
                } else {
                    return static_cast<CommandResult>(f(ctx));
                }
            };
        }

        void ensure_node_table(RouterNodeId nid);
        RouteDispatcher register_handler_fn(HandlerFn fn);
        RouteHandle register_route_under(
            RouterNodeId base_node,
            std::string_view path,
            HandlerFn fn,
            Reporter rep
        );
        RouteHandle ensure_group_under(
            RouterNodeId base_node,
            std::string_view path,
            Reporter rep
        );

        /// 沿节点父链查找长选项规格下标（不存在返回 std::nullopt）
        [[nodiscard]] std::optional<std::size_t> find_spec_long(
            RouterNodeId start_node,
            std::string_view canonical_name
        ) const noexcept;

        /// 沿节点父链查找短选项规格下标（不存在返回 std::nullopt）
        [[nodiscard]] std::optional<std::size_t> find_spec_short(
            RouterNodeId start_node,
            char short_opt
        ) const noexcept;

        /// 将任意查询名（支持 `--port` / `port` / `-p` / `p`）解析到规范名与规格下标
        [[nodiscard]] std::pair<std::string_view, std::optional<std::size_t>> resolve_option_query(
            RouterNodeId start_node,
            std::string_view query
        ) const noexcept;

        /// 迭代拼接某节点的完整路由路径（如 `server/{id}/start`）
        [[nodiscard]] std::pmr::string build_node_path(RouterNodeId nid) const;
        /// 迭代拼接某节点的空格分隔展示链（如 `server {id} start`）
        [[nodiscard]] std::pmr::string build_node_display_chain(RouterNodeId nid) const;

        /// 在单个路由层级从 TokenStream 抽取连续选项（Judge / Roamer 钩子）
        bool parse_options_at_node(
            RouterNodeId nid,
            TokenStream& stream,
            internal::ParsedOptionLayer& out_layer,
            bool& options_terminated,
            bool scan_all_remaining,
            Reporter rep
        ) const;

        /// C++26 反射结构体处理器包装辅助
        template<class OptsT, IsCommandStructHandler<OptsT> Fn>
        HandlerFn wrap_struct_handler(Fn&& fn) {
            return [f = std::forward<Fn>(fn)](const CommandContext& ctx) mutable -> CommandResult {
                OptsT opts {};
                bool parse_ok = true;

                static constexpr auto members = std::define_static_array([]() consteval {
                    try {
                        return std::meta::nonstatic_data_members_of(^^OptsT, std::meta::access_context::current());
                    } catch (const std::meta::exception&) {
                        return std::vector<std::meta::info>{};
                    }
                }());

                template for (constexpr auto m : members) {
                    if constexpr (!internal::reflect_cmd_skip<m>()) {
                        using MemberT = std::remove_cvref_t<typename[:std::meta::type_of(m):]>;
                        constexpr std::string_view opt_name = internal::reflect_cmd_long_name<m>();

                        if constexpr (std::same_as<MemberT, bool>) {
                            if (const ArgValue v = ctx.explicit_opt(opt_name); v.valid()) {
                                if (auto b = v.try_to<bool>()) {
                                    opts.[:m:] = *b;
                                } else {
                                    ctx.reporter().report(
                                        ErrorCommand::OptionTypeMismatch,
                                        "Failed to convert option '--{}' value '{}' to bool",
                                        opt_name,
                                        v.as_string_view()
                                    );
                                    parse_ok = false;
                                }
                            }
                        } else if constexpr (internal::IsCmdOptional<MemberT>::value) {
                            using InnerT = typename MemberT::value_type;
                            if (const ArgValue v = ctx.explicit_opt(opt_name); v.valid()) {
                                if (auto parsed = v.try_to<InnerT>()) {
                                    opts.[:m:] = std::move(*parsed);
                                } else {
                                    ctx.reporter().report(
                                        ErrorCommand::OptionTypeMismatch,
                                        "Failed to convert option '--{}' value '{}' to '{}'",
                                        opt_name,
                                        v.as_string_view(),
                                        reflect_type_name<InnerT>()
                                    );
                                    parse_ok = false;
                                }
                            }
                        } else {
                            if (const ArgValue v = ctx.explicit_opt(opt_name); v.valid()) {
                                if (auto parsed = v.try_to<MemberT>()) {
                                    opts.[:m:] = std::move(*parsed);
                                } else {
                                    ctx.reporter().report(
                                        ErrorCommand::OptionTypeMismatch,
                                        "Failed to convert option '--{}' value '{}' to '{}'",
                                        opt_name,
                                        v.as_string_view(),
                                        reflect_type_name<MemberT>()
                                    );
                                    parse_ok = false;
                                }
                            }
                        }
                    }
                }

                if (!parse_ok) {
                    return CommandResult::stop(command_error_code);
                }

                if constexpr (std::same_as<std::invoke_result_t<Fn, const CommandContext&, OptsT&&>, void>) {
                    f(ctx, std::move(opts));
                    return CommandResult::ok();
                } else {
                    return static_cast<CommandResult>(f(ctx, std::move(opts)));
                }
            };
        }

        /// 编译期反射注册结构体成员对应的 OptionSpec 到指定路由节点
        template<class OptsT>
        void register_struct_options(RouterNodeId node_id, Reporter rep) {
            const OptsT defaults {};
            static constexpr auto members = std::define_static_array([]() consteval {
                try {
                    return std::meta::nonstatic_data_members_of(^^OptsT, std::meta::access_context::current());
                } catch (const std::meta::exception&) {
                    return std::vector<std::meta::info>{};
                }
            }());

            template for (constexpr auto m : members) {
                if constexpr (!internal::reflect_cmd_skip<m>()) {
                    using MemberT = std::remove_cvref_t<typename[:std::meta::type_of(m):]>;
                    constexpr std::string_view opt_name = internal::reflect_cmd_long_name<m>();
                    constexpr char s_name = internal::reflect_cmd_short_name<m>();
                    constexpr std::string_view desc_sv = internal::reflect_cmd_desc<m>();
                    constexpr std::string_view vname_sv = internal::reflect_cmd_value_name<m>();
                    constexpr bool is_req = internal::reflect_cmd_required<m>();
                    constexpr bool is_bool = std::same_as<MemberT, bool>;

                    std::optional<std::string> def_str;
                    if constexpr (!is_req && !is_bool) {
                        def_str = internal::format_option_default(defaults.[:m:]);
                    }

                    OptionSpec spec {
                        .long_name = opt_name,
                        .short_name = s_name,
                        .is_flag = is_bool,
                        .required = is_req,
                        .default_value = def_str.has_value()
                            ? std::optional<std::string_view>(std::string_view(*def_str))
                            : std::nullopt,
                        .description = desc_sv,
                        .value_name = vname_sv
                    };
                    (void)add_option(node_id, spec, rep);
                }
            }
        }

        /// C++26 反射结构体注册与填充辅助
        template<class OptsT, IsCommandStructHandler<OptsT> Fn>
        RouteHandle register_struct_route_under(
            RouterNodeId base_node,
            std::string_view path,
            Fn&& fn,
            Reporter rep
        ) {
            RouteHandle handle = register_route_under(
                base_node,
                path,
                wrap_struct_handler<OptsT>(std::forward<Fn>(fn)),
                rep
            );
            if (!handle.valid()) {
                return handle;
            }
            register_struct_options<OptsT>(handle.node_id, rep);
            return handle;
        }

        std::pmr::memory_resource* m_mem;
        Router m_router;
        std::pmr::string m_name;
        std::pmr::string m_version;
        std::pmr::string m_description;
        std::pmr::vector<HandlerFn> m_handlers;
        HandlerFn m_default_handler {};
        std::pmr::vector<internal::StoredOptionSpec> m_specs;
        std::pmr::vector<internal::NodeOptionTable> m_node_tables;
    };

    // ==================== RouteHandle 模板成员内联实现 ====================

    template<IsCommandHandler Fn>
    inline Command::RouteHandle Command::RouteHandle::on(
        std::string_view sub_path,
        Fn&& fn,
        Reporter rep
    ) {
        if (!valid()) {
            rep.report(ErrorCommand::InvalidRoute, "Cannot register sub-route on invalid RouteHandle");
            return RouteHandle {};
        }
        return cmd->register_route_under(node_id, sub_path, Command::wrap_handler(std::forward<Fn>(fn)), rep);
    }

    template<class OptsT, IsCommandStructHandler<OptsT> Fn>
    inline Command::RouteHandle Command::RouteHandle::on(
        std::string_view sub_path,
        Fn&& fn,
        Reporter rep
    ) {
        if (!valid()) {
            rep.report(ErrorCommand::InvalidRoute, "Cannot register sub-route on invalid RouteHandle");
            return RouteHandle {};
        }
        return cmd->register_struct_route_under<OptsT>(node_id, sub_path, std::forward<Fn>(fn), rep);
    }

} // namespace alib0

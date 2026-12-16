#pragma once

#include <alib0/attributes.h>
#include <alib0/error.h>
#include <alib0/io.h>
#include <alib0/parser.h>
#include <alib0/reflect.h>

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <format>
#include <memory_resource>
#include <meta>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace alib0 {

    /// EnvManager 模块错误码（以 Error<Module> 命名便于补全）
    enum class ErrorEnv : std::int64_t {
        Ok               = 0,
        NotFound         = 11001,
        InvalidKey       = 11002,
        ConversionFailed = 11003,
        MissingRequired  = 11004,
        SystemFailed     = 11005,
        DotEnvParseError = 11006
    };

    namespace extra {

        /// 环境变量反射绑定选项
        struct EnvBindOptions {
            std::string_view prefix {};              ///< 环境变量前缀（如 "FOG_"）
            std::string_view nested_separator {"_"}; ///< 嵌套结构体字段拼接分隔符
            char list_separator { ',' };             ///< `std::vector<T>` 列表分隔符
            bool uppercase_keys { true };            ///< 自动将未 rename 的字段名转为 UPPER_SNAKE_CASE
            bool treat_empty_as_missing { false };   ///< 空字符串环境变量是否视为缺失
            bool strict_conversion { true };         ///< 类型转换失败时返回 false 并通过 Reporter 报错
        };

        namespace internal {

            [[nodiscard]] inline std::string to_upper_ascii(std::string_view sv) {
                std::string out;
                out.reserve(sv.size());
                for (unsigned char ch : sv) {
                    if (ch >= 'a' && ch <= 'z') {
                        out.push_back(static_cast<char>(ch - 'a' + 'A'));
                    } else {
                        out.push_back(static_cast<char>(ch));
                    }
                }
                return out;
            }

            [[nodiscard]] inline bool ascii_ieq(std::string_view a, std::string_view b) noexcept {
                if (a.size() != b.size()) return false;
                for (std::size_t i = 0; i < a.size(); ++i) {
                    unsigned char ca = static_cast<unsigned char>(a[i]);
                    unsigned char cb = static_cast<unsigned char>(b[i]);
                    if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
                    if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
                    if (ca != cb) return false;
                }
                return true;
            }

            template<class T>
            struct is_std_optional : std::false_type {};
            template<class U>
            struct is_std_optional<std::optional<U>> : std::true_type {};

            template<class T>
            struct is_std_vector : std::false_type {};
            template<class U, class Alloc>
            struct is_std_vector<std::vector<U, Alloc>> : std::true_type {};

            template<class T>
            inline constexpr bool is_env_leaf_v =
                std::is_same_v<T, bool> ||
                std::is_integral_v<T> ||
                std::is_floating_point_v<T> ||
                std::is_enum_v<T> ||
                std::is_same_v<T, std::string> ||
                std::is_same_v<T, std::pmr::string> ||
                std::is_same_v<T, std::string_view> ||
                std::is_same_v<T, std::filesystem::path>;

            template<std::meta::info M>
            consteval bool has_skip_scope(attr::Scope scope) noexcept {
                return [scope]() consteval {
                    try {
                        for (auto a : std::meta::annotations_of(M)) {
                            if (std::meta::remove_cv(std::meta::type_of(a)) == ^^attr::Skip) {
                                auto sk = std::meta::extract<attr::Skip>(a);
                                if (attr::has_scope(sk.scope, scope)) return true;
                            }
                        }
                    } catch (const std::meta::exception&) {}
                    return false;
                }();
            }

            template<std::meta::info M>
            consteval bool has_required_attr() noexcept {
                return []() consteval {
                    try {
                        for (auto a : std::meta::annotations_of(M)) {
                            if (std::meta::remove_cv(std::meta::type_of(a)) == ^^attr::RequiredTag) return true;
                        }
                    } catch (const std::meta::exception&) {}
                    return false;
                }();
            }

            template<std::meta::info M>
            consteval std::string_view member_identifier() noexcept {
                return []() consteval -> std::string_view {
                    try {
                        return std::meta::identifier_of(M);
                    } catch (const std::meta::exception&) {
                        return {};
                    }
                }();
            }

            template<class E>
                requires std::is_enum_v<E>
            [[nodiscard]] inline std::optional<E> parse_enum_value(std::string_view text) noexcept {
                static constexpr auto enums = std::define_static_array([]() consteval {
                    try {
                        return std::meta::enumerators_of(^^E);
                    } catch (const std::meta::exception&) {
                        return std::vector<std::meta::info>{};
                    }
                }());

                template for (constexpr auto e : enums) {
                    constexpr std::string_view ename = []() consteval -> std::string_view {
                        try {
                            return std::meta::identifier_of(e);
                        } catch (const std::meta::exception&) {
                            return {};
                        }
                    }();
                    if (!ename.empty() && ascii_ieq(text, ename)) {
                        return [:e:];
                    }
                }
                using U = std::underlying_type_t<E>;
                if (auto num = ArgValue(text).try_to<U>()) {
                    return static_cast<E>(*num);
                }
                return std::nullopt;
            }

            template<class T>
            [[nodiscard]] inline bool assign_leaf_from_arg(
                T& dst,
                const ArgValue& arg,
                std::string_view env_key,
                Reporter rep
            ) {
                if constexpr (std::is_same_v<T, std::string>) {
                    dst.assign(arg.as_string_view());
                    return true;
                } else if constexpr (std::is_same_v<T, std::pmr::string>) {
                    dst.assign(arg.as_string_view());
                    return true;
                } else if constexpr (std::is_same_v<T, std::string_view>) {
                    dst = arg.as_string_view();
                    return true;
                } else if constexpr (std::is_same_v<T, std::filesystem::path>) {
                    dst = std::filesystem::path(arg.as_string_view());
                    return true;
                } else if constexpr (std::is_enum_v<T>) {
                    auto parsed = parse_enum_value<T>(arg.as_string_view());
                    if (!parsed) {
                        rep.report(ErrorEnv::ConversionFailed,
                            "EnvManager::bind: failed to parse enum for '{}' from '{}'",
                            env_key, arg.as_string_view());
                        return false;
                    }
                    dst = *parsed;
                    return true;
                } else {
                    auto parsed = arg.try_to<T>();
                    if (!parsed) {
                        rep.report(ErrorEnv::ConversionFailed,
                            "EnvManager::bind: failed to convert '{}' = '{}'",
                            env_key, arg.as_string_view());
                        return false;
                    }
                    dst = std::move(*parsed);
                    return true;
                }
            }

            template<class T>
            [[nodiscard]] inline std::string format_leaf_to_env(const T& val) {
                if constexpr (std::is_same_v<T, bool>) {
                    return val ? "true" : "false";
                } else if constexpr (std::is_same_v<T, std::string>) {
                    return val;
                } else if constexpr (std::is_same_v<T, std::pmr::string>) {
                    return std::string(val.data(), val.size());
                } else if constexpr (std::is_same_v<T, std::string_view>) {
                    return std::string(val);
                } else if constexpr (std::is_same_v<T, std::filesystem::path>) {
                    return val.string();
                } else if constexpr (std::is_enum_v<T>) {
                    static constexpr auto enums = std::define_static_array([]() consteval {
                        try {
                            return std::meta::enumerators_of(^^T);
                        } catch (const std::meta::exception&) {
                            return std::vector<std::meta::info>{};
                        }
                    }());
                    template for (constexpr auto e : enums) {
                        if (val == [:e:]) {
                            constexpr std::string_view ename = []() consteval -> std::string_view {
                                try {
                                    return std::meta::identifier_of(e);
                                } catch (const std::meta::exception&) {
                                    return {};
                                }
                            }();
                            if (!ename.empty()) return std::string(ename);
                        }
                    }
                    return std::format("{}", static_cast<std::underlying_type_t<T>>(val));
                } else {
                    return std::format("{}", val);
                }
            }

            /// 对成员注解执行 rename / alias / default_val 检查（编译期展开注解列表）
            template<std::meta::info M>
            inline void collect_member_env_meta(
                std::string_view& out_rename,
                std::vector<std::string_view>& out_aliases
            ) {
                static constexpr auto annots = std::define_static_array([]() consteval {
                    try {
                        return std::meta::annotations_of(M);
                    } catch (const std::meta::exception&) {
                        return std::vector<std::meta::info>{};
                    }
                }());

                template for (constexpr auto a : annots) {
                    using AT = std::remove_cvref_t<typename[:std::meta::type_of(a):]>;
                    if constexpr (requires(const AT& x) { x.name.view(); }) {
                        static constexpr auto val = std::meta::extract<AT>(a);
                        out_rename = val.view();
                    } else if constexpr (requires(const AT& x) { x.names; AT::count; }) {
                        static constexpr auto val = std::meta::extract<AT>(a);
                        [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                            (out_aliases.push_back(val.template get<Is>()), ...);
                        }(std::make_index_sequence<AT::count>{});
                    }
                }
            }

            template<std::meta::info M, class FieldT>
            inline bool apply_member_default_val(FieldT& field) {
                static constexpr auto annots = std::define_static_array([]() consteval {
                    try {
                        return std::meta::annotations_of(M);
                    } catch (const std::meta::exception&) {
                        return std::vector<std::meta::info>{};
                    }
                }());

                bool applied = false;
                template for (constexpr auto a : annots) {
                    using AT = std::remove_cvref_t<typename[:std::meta::type_of(a):]>;
                    if constexpr (requires(const AT& x) { x.value; } &&
                                  !std::is_same_v<AT, attr::short_name>) {
                        static constexpr auto def = std::meta::extract<AT>(a);
                        if constexpr (requires { def.value.view(); }) {
                            if constexpr (std::is_same_v<FieldT, std::string> ||
                                          std::is_same_v<FieldT, std::pmr::string>) {
                                field.assign(def.value.view());
                                applied = true;
                            } else if constexpr (std::is_same_v<FieldT, std::string_view>) {
                                field = def.value.view();
                                applied = true;
                            } else if constexpr (std::is_same_v<FieldT, std::filesystem::path>) {
                                field = std::filesystem::path(def.value.view());
                                applied = true;
                            }
                        } else if constexpr (std::is_assignable_v<FieldT&, decltype(def.value)>) {
                            field = def.value;
                            applied = true;
                        }
                    }
                }
                return applied;
            }

        } // namespace internal

        /// 环境变量管理器：提供 `env["KEY"] -> std::optional<ArgValue>`、进程环境读写、`.env` 加载与 C++26 结构体反射绑定
        class EnvManager {
        public:
            /// @param sync_from_os 是否在构造时自动从当前进程环境变量同步快照
            explicit EnvManager(
                bool sync_from_os = true,
                std::pmr::memory_resource* mr = std::pmr::get_default_resource()
            );

            /// 重新从进程环境变量同步快照（覆盖本地缓存中已存在的同名 OS 变量）
            void refresh();

            /// 清空本地覆盖与缓存（不修改 OS 进程环境）
            void clear_local() noexcept;

            /// 设置进程级查询回退：本地缓存未命中时是否实时查询 `std::getenv`（默认 true）
            inline void set_os_fallback(bool enabled) noexcept { m_os_fallback = enabled; }
            [[nodiscard]] inline bool os_fallback() const noexcept { return m_os_fallback; }

            /// 查询环境变量：命中返回 `std::optional<ArgValue>`（支持 `.try_to<T>()` / `.to_or<T>()` / `.as_string_view()`）
            [[nodiscard]] std::optional<ArgValue> operator[](std::string_view key) const;

            /// 等价于 `(*this)[key]`
            [[nodiscard]] inline std::optional<ArgValue> get_arg(std::string_view key) const {
                return (*this)[key];
            }

            /// 判断环境变量是否存在
            [[nodiscard]] inline bool has(std::string_view key) const {
                return (*this)[key].has_value();
            }

            /// 直接按目标类型读取环境变量（不存在或转换失败返回 `std::nullopt`）
            template<class T>
            [[nodiscard]] inline std::optional<T> get(std::string_view key) const {
                auto v = (*this)[key];
                if (!v) return std::nullopt;
                if constexpr (std::is_same_v<T, std::string>) {
                    return std::string(v->as_string_view());
                } else if constexpr (std::is_same_v<T, std::string_view>) {
                    return v->as_string_view();
                } else if constexpr (std::is_same_v<T, std::filesystem::path>) {
                    return std::filesystem::path(v->as_string_view());
                } else if constexpr (std::is_enum_v<T>) {
                    return internal::parse_enum_value<T>(v->as_string_view());
                } else {
                    return v->try_to<T>();
                }
            }

            /// 按目标类型读取，不存在或转换失败时返回默认值
            template<class T>
            [[nodiscard]] inline T get_or(std::string_view key, T fallback) const {
                if (auto v = get<T>(key)) {
                    return std::move(*v);
                }
                return fallback;
            }

            /// 设置环境变量（`sync_os=true` 时同步调用 `setenv` / `_putenv_s`）
            bool set(
                std::string_view key,
                std::string_view value,
                bool overwrite = true,
                bool sync_os = false,
                Reporter rep = Reporter::silent()
            );

            /// 删除环境变量（`sync_os=true` 时同步调用 `unsetenv`）
            bool unset(
                std::string_view key,
                bool sync_os = false,
                Reporter rep = Reporter::silent()
            );

            /// 从 `IOContext` 加载 `.env` 格式文本（支持注释 `#`、`export KEY=VAL`、单/双引号及常见转义）
            bool load_dotenv(
                IOContext& io,
                bool overwrite = false,
                bool sync_os = false,
                Reporter rep = Reporter::silent()
            );

            inline bool load_dotenv(
                IOContext&& io,
                bool overwrite = false,
                bool sync_os = false,
                Reporter rep = Reporter::silent()
            ) {
                return load_dotenv(io, overwrite, sync_os, rep);
            }

            /// 仅解析内存中的 `.env` 文本
            bool load_dotenv_text(
                std::string_view text,
                bool overwrite = false,
                bool sync_os = false,
                Reporter rep = Reporter::silent()
            );

            /// 当前缓存的环境变量数量
            [[nodiscard]] inline std::size_t size() const noexcept { return m_entries.size(); }
            [[nodiscard]] inline bool empty() const noexcept { return m_entries.empty(); }

            /// 将环境变量按 C++26 `<meta>` 反射绑定到结构体 `out`
            /// 支持 `attr::rename`、`attr::alias`、`attr::skip`、`attr::required`、`attr::default_val`、嵌套结构体、`std::optional`、`std::vector` 与枚举
            template<class T>
            bool bind(
                T& out,
                const EnvBindOptions& opts = {},
                Reporter rep = Reporter::silent()
            ) const {
                return bind_struct_impl(out, std::string(opts.prefix), opts, rep);
            }

            /// 按值返回绑定后的结构体
            template<class T>
            [[nodiscard]] T bind(
                const EnvBindOptions& opts = {},
                Reporter rep = Reporter::silent()
            ) const {
                T out {};
                (void)bind(out, opts, rep);
                return out;
            }

            /// 将反射结构体导出回环境变量缓存（可选同步至 OS）
            template<class T>
            bool export_struct(
                const T& in,
                const EnvBindOptions& opts = {},
                bool overwrite = true,
                bool sync_os = false,
                Reporter rep = Reporter::silent()
            ) {
                return export_struct_impl(in, std::string(opts.prefix), opts, overwrite, sync_os, rep);
            }

        private:
            [[nodiscard]] std::string_view intern_value(std::string_view val) const;

            template<class T>
            bool bind_struct_impl(
                T& out,
                const std::string& cur_prefix,
                const EnvBindOptions& opts,
                Reporter rep
            ) const {
                static constexpr auto members = std::define_static_array([]() consteval {
                    try {
                        return std::meta::nonstatic_data_members_of(
                            ^^T, std::meta::access_context::unchecked());
                    } catch (const std::meta::exception&) {
                        return std::vector<std::meta::info>{};
                    }
                }());

                bool all_ok = true;
                template for (constexpr auto m : members) {
                    if constexpr (!internal::has_skip_scope<m>(attr::Scope::Deserialize)) {
                        using FieldT = std::remove_cvref_t<typename[:std::meta::type_of(m):]>;
                        auto& field = out.[:m:];

                        std::string_view renamed {};
                        std::vector<std::string_view> aliases;
                        internal::collect_member_env_meta<m>(renamed, aliases);

                        const std::string base_name = !renamed.empty()
                            ? std::string(renamed)
                            : (opts.uppercase_keys
                                   ? internal::to_upper_ascii(internal::member_identifier<m>())
                                   : std::string(internal::member_identifier<m>()));

                        const std::string full_key = cur_prefix + base_name;

                        if constexpr (!internal::is_env_leaf_v<FieldT> &&
                                      !internal::is_std_optional<FieldT>::value &&
                                      !internal::is_std_vector<FieldT>::value &&
                                      std::is_class_v<FieldT>) {
                            std::string next_prefix = full_key;
                            next_prefix.append(opts.nested_separator);
                            if (!bind_struct_impl(field, next_prefix, opts, rep)) {
                                all_ok = false;
                            }
                        } else {
                            // 按主键 -> 别名顺序查找
                            std::optional<ArgValue> found = (*this)[full_key];
                            std::string matched_key = full_key;
                            if (!found || (opts.treat_empty_as_missing && found->as_string_view().empty())) {
                                found.reset();
                                for (std::string_view al : aliases) {
                                    std::string al_key = cur_prefix;
                                    al_key.append(al);
                                    if (auto av = (*this)[al_key];
                                        av && !(opts.treat_empty_as_missing && av->as_string_view().empty())) {
                                        found = av;
                                        matched_key = std::move(al_key);
                                        break;
                                    }
                                }
                            }

                            if (!found) {
                                if constexpr (internal::is_std_optional<FieldT>::value) {
                                    // optional 缺席保留原值（或 nullopt）
                                } else {
                                    const bool has_def = internal::apply_member_default_val<m>(field);
                                    if constexpr (internal::has_required_attr<m>()) {
                                        if (!has_def) {
                                            rep.report(ErrorEnv::MissingRequired,
                                                "EnvManager::bind: missing required env '{}'", full_key);
                                            all_ok = false;
                                        }
                                    }
                                }
                            } else {
                                if constexpr (internal::is_std_optional<FieldT>::value) {
                                    using InnerT = typename FieldT::value_type;
                                    InnerT tmp {};
                                    if (internal::assign_leaf_from_arg(tmp, *found, matched_key, rep)) {
                                        field = std::move(tmp);
                                    } else if (opts.strict_conversion) {
                                        all_ok = false;
                                    }
                                } else if constexpr (internal::is_std_vector<FieldT>::value) {
                                    using ElemT = typename FieldT::value_type;
                                    FieldT parsed_vec;
                                    std::string_view sv = found->as_string_view();
                                    std::size_t pos = 0;
                                    bool vec_ok = true;
                                    while (pos <= sv.size()) {
                                        const std::size_t sep = sv.find(opts.list_separator, pos);
                                        std::string_view item = (sep == std::string_view::npos)
                                            ? sv.substr(pos)
                                            : sv.substr(pos, sep - pos);
                                        while (!item.empty() && std::isspace(static_cast<unsigned char>(item.front()))) item.remove_prefix(1);
                                        while (!item.empty() && std::isspace(static_cast<unsigned char>(item.back()))) item.remove_suffix(1);
                                        if (!item.empty()) {
                                            ElemT elem {};
                                            if (internal::assign_leaf_from_arg(elem, ArgValue(item), matched_key, rep)) {
                                                parsed_vec.push_back(std::move(elem));
                                            } else {
                                                vec_ok = false;
                                                if (opts.strict_conversion) all_ok = false;
                                            }
                                        }
                                        if (sep == std::string_view::npos) break;
                                        pos = sep + 1;
                                    }
                                    if (vec_ok || !opts.strict_conversion) {
                                        field = std::move(parsed_vec);
                                    }
                                } else {
                                    if (!internal::assign_leaf_from_arg(field, *found, matched_key, rep) &&
                                        opts.strict_conversion) {
                                        all_ok = false;
                                    }
                                }
                            }
                        }
                    }
                }
                return all_ok;
            }

            template<class T>
            bool export_struct_impl(
                const T& in,
                const std::string& cur_prefix,
                const EnvBindOptions& opts,
                bool overwrite,
                bool sync_os,
                Reporter rep
            ) {
                static constexpr auto members = std::define_static_array([]() consteval {
                    try {
                        return std::meta::nonstatic_data_members_of(
                            ^^T, std::meta::access_context::unchecked());
                    } catch (const std::meta::exception&) {
                        return std::vector<std::meta::info>{};
                    }
                }());

                bool all_ok = true;
                template for (constexpr auto m : members) {
                    if constexpr (!internal::has_skip_scope<m>(attr::Scope::Serialize)) {
                        using FieldT = std::remove_cvref_t<typename[:std::meta::type_of(m):]>;
                        const auto& field = in.[:m:];

                        std::string_view renamed {};
                        std::vector<std::string_view> aliases;
                        internal::collect_member_env_meta<m>(renamed, aliases);

                        const std::string base_name = !renamed.empty()
                            ? std::string(renamed)
                            : (opts.uppercase_keys
                                   ? internal::to_upper_ascii(internal::member_identifier<m>())
                                   : std::string(internal::member_identifier<m>()));
                        const std::string full_key = cur_prefix + base_name;

                        if constexpr (!internal::is_env_leaf_v<FieldT> &&
                                      !internal::is_std_optional<FieldT>::value &&
                                      !internal::is_std_vector<FieldT>::value &&
                                      std::is_class_v<FieldT>) {
                            std::string next_prefix = full_key;
                            next_prefix.append(opts.nested_separator);
                            if (!export_struct_impl(field, next_prefix, opts, overwrite, sync_os, rep)) {
                                all_ok = false;
                            }
                        } else if constexpr (internal::is_std_optional<FieldT>::value) {
                            if (field.has_value()) {
                                if (!set(full_key, internal::format_leaf_to_env(*field), overwrite, sync_os, rep)) {
                                    all_ok = false;
                                }
                            }
                        } else if constexpr (internal::is_std_vector<FieldT>::value) {
                            std::string joined;
                            for (std::size_t i = 0; i < field.size(); ++i) {
                                if (i > 0) joined.push_back(opts.list_separator);
                                joined.append(internal::format_leaf_to_env(field[i]));
                            }
                            if (!set(full_key, joined, overwrite, sync_os, rep)) {
                                all_ok = false;
                            }
                        } else {
                            if (!set(full_key, internal::format_leaf_to_env(field), overwrite, sync_os, rep)) {
                                all_ok = false;
                            }
                        }
                    }
                }
                return all_ok;
            }

            std::pmr::memory_resource* m_mr;
            mutable std::pmr::deque<std::pmr::string> m_arena;
            std::unordered_map<std::string, std::string_view> m_entries;
            bool m_os_fallback { true };
        };

        /// 一体化便捷入口：从当前进程环境变量按 C++26 反射直接绑定到结构体 `out`
        template<class T>
        [[nodiscard]] inline bool load_env(
            T& out,
            const EnvBindOptions& opts = {},
            Reporter rep = Reporter::silent()
        ) {
            EnvManager env(/*sync_from_os=*/true);
            return env.bind(out, opts, rep);
        }

        /// 一体化便捷入口（按值返回）：`auto cfg = alib0::load_env<FogEnv>({ .prefix = "FOG_" });`
        template<class T>
        [[nodiscard]] inline T load_env(
            const EnvBindOptions& opts = {},
            Reporter rep = Reporter::silent()
        ) {
            T out {};
            (void)load_env(out, opts, rep);
            return out;
        }

    } // namespace extra

    using extra::EnvBindOptions;
    using extra::EnvManager;
    using extra::load_env;

} // namespace alib0

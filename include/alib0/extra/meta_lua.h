#pragma once

#include <alib0/attributes.h>
#include <alib0/data/kernel.h>
#include <alib0/error.h>
#include <alib0/io.h>
#include <alib0/reflect.h>

#include <sol/sol.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <meta>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace alib0 {

    /// Lua 模块错误码（以 ErrorXX 命名便于补全，码段 13xxx）
    enum class ErrorLua : std::int64_t {
        Ok = 0,
        LoadFailed = 13001,
        ScriptError = 13002,
        RuntimeError = 13003,
        TypeMismatch = 13004,
        InvalidArgument = 13005
    };

    namespace lua {

        // ==================== 运行时后端编译期探测（无缝兼顾 Lua 5.4 与 LuaJIT） ====================

#if defined(LUAJIT_VERSION) || (defined(SOL_LUAJIT) && SOL_LUAJIT)
        inline constexpr bool lua_is_luajit = true;
#else
        inline constexpr bool lua_is_luajit = false;
#endif
        inline constexpr int lua_version_num = LUA_VERSION_NUM;

        [[nodiscard]] inline constexpr std::string_view lua_backend_name() noexcept {
            if constexpr (lua_is_luajit) {
                return "luajit";
            } else if constexpr (lua_version_num >= 504) {
                return "lua5.4";
            } else if constexpr (lua_version_num >= 503) {
                return "lua5.3";
            } else {
                return "lua";
            }
        }

        // ==================== C++26 反射专属注解 ====================

        /// 只读字段注解：`[[=alib0::lua::readonly]]`
        struct ReadonlyTag {};
        inline constexpr ReadonlyTag readonly {};

        namespace internal {

            template<std::meta::info M>
            consteval bool has_skip_attr() {
                return []() consteval {
                    try {
                        for (auto ann : std::meta::annotations_of(M)) {
                            if (std::meta::remove_cv(std::meta::type_of(ann)) == ^^alib0::attr::Skip) {
                                auto sk = std::meta::extract<alib0::attr::Skip>(ann);
                                if (alib0::attr::has_scope(sk.scope, alib0::attr::Scope::Serialize) ||
                                    alib0::attr::has_scope(sk.scope, alib0::attr::Scope::Deserialize)) {
                                    return true;
                                }
                            }
                        }
                    } catch (const std::meta::exception&) {
                    }
                    return false;
                }();
            }

            template<std::meta::info M>
            consteval bool has_readonly_attr() {
                return []() consteval {
                    try {
                        for (auto ann : std::meta::annotations_of(M)) {
                            if (std::meta::remove_cv(std::meta::type_of(ann)) == ^^ReadonlyTag) {
                                return true;
                            }
                        }
                    } catch (const std::meta::exception&) {
                    }
                    return false;
                }();
            }

            template<std::meta::info M>
            [[nodiscard]] consteval std::string_view resolve_member_name() noexcept {
                std::string_view custom {};
                template for (constexpr auto ann : std::define_static_array(std::meta::annotations_of(M))) {
                    constexpr auto t = std::meta::remove_cv(std::meta::type_of(ann));
                    if constexpr (std::meta::has_template_arguments(t) &&
                                  std::meta::template_of(t) == ^^alib0::attr::rename) {
                        constexpr auto r = std::meta::extract<typename[:t:]>(ann);
                        custom = std::define_static_string(r.view());
                    }
                }
                if (!custom.empty()) {
                    return custom;
                }
                return []() consteval -> std::string_view {
                    try {
                        if (std::meta::has_identifier(M)) {
                            return std::meta::identifier_of(M);
                        }
                    } catch (const std::meta::exception&) {
                    }
                    return {};
                }();
            }

            template<class T, std::meta::info Fn>
            consteval bool is_unique_bindable_method() {
                return []() consteval {
                    try {
                        if (!std::meta::is_function(Fn) ||
                            std::meta::is_special_member_function(Fn) ||
                            std::meta::is_operator_function(Fn) ||
                            std::meta::is_static_member(Fn) ||
                            std::meta::is_template(Fn) ||
                            !std::meta::is_public(Fn) ||
                            !std::meta::has_identifier(Fn)) {
                            return false;
                        }
                        const std::string_view name = std::meta::identifier_of(Fn);
                        int count = 0;
                        for (auto m : std::meta::members_of(^^T, std::meta::access_context::current())) {
                            if (std::meta::is_function(m) &&
                                !std::meta::is_special_member_function(m) &&
                                !std::meta::is_operator_function(m) &&
                                std::meta::has_identifier(m) &&
                                std::meta::identifier_of(m) == name) {
                                ++count;
                            }
                        }
                        return count == 1;
                    } catch (const std::meta::exception&) {
                        return false;
                    }
                }();
            }

            template<class T>
            consteval std::string_view default_type_name() {
                return []() consteval -> std::string_view {
                    try {
                        if (std::meta::has_identifier(^^T)) {
                            return std::meta::identifier_of(^^T);
                        }
                        return std::meta::display_string_of(^^T);
                    } catch (const std::meta::exception&) {
                        return "UnknownType";
                    }
                }();
            }

            template<class T>
            struct is_std_optional : std::false_type {};
            template<class U>
            struct is_std_optional<std::optional<U>> : std::true_type {};

            template<class T>
            struct is_std_vector : std::false_type {};
            template<class U, class A>
            struct is_std_vector<std::vector<U, A>> : std::true_type {};

            template<class T>
            [[nodiscard]] inline sol::object value_to_lua_impl(sol::state_view lua, const T& val);

            template<class T>
            [[nodiscard]] inline bool lua_to_value_impl(const sol::object& obj, T& out, Reporter rep);

        } // namespace internal

        // ==================== 1. C++26 反射自动注册枚举 ====================

        /// 一行注册任意 C++26 枚举到 Lua table / state（自动导出全部枚举项名）
        template<class E, class TableLike = sol::state_view>
            requires std::is_enum_v<std::remove_cvref_t<E>>
        inline sol::table register_enum(
            TableLike& target,
            std::string_view name = internal::default_type_name<std::remove_cvref_t<E>>()
        ) {
            using EnumT = std::remove_cvref_t<E>;
            sol::state_view lua(target.lua_state());
            sol::table tbl = lua.create_table();
            template for (constexpr auto e : std::define_static_array(std::meta::enumerators_of(^^EnumT))) {
                constexpr std::string_view ename = std::meta::identifier_of(e);
                tbl[ename] = [:e:];
            }
            target[name] = tbl;
            return tbl;
        }

        // ==================== 2. C++26 反射自动注册结构体/类 Usertype ====================

        /// 一行将任意 C++26 结构体/类自动反射绑定为 sol::usertype<T>：
        /// - 自动绑定全部公开非静态数据成员（支持 `attr::skip` / `attr::rename` / `lua::readonly` / `const` 字段）
        /// - 自动绑定全部非重载公开非静态成员函数（支持 `attr::skip` / `attr::rename`）
        /// - 可选传入 `customizer(sol::usertype<T>&)` 补充重载函数、元方法或额外属性
        template<class T, class... Ctors, class TableLike = sol::state_view, class Customizer = std::nullptr_t>
        inline sol::usertype<T> register_type(
            TableLike& target,
            std::string_view name = internal::default_type_name<T>(),
            Customizer&& customizer = nullptr
        ) {
            auto make_ut = [&]() -> sol::usertype<T> {
                if constexpr (sizeof...(Ctors) > 0) {
                    return target.template new_usertype<T>(name, sol::constructors<Ctors...>());
                } else if constexpr (std::default_initializable<T>) {
                    return target.template new_usertype<T>(name, sol::constructors<T()>());
                } else {
                    return target.template new_usertype<T>(name, sol::no_constructor);
                }
            };

            sol::usertype<T> ut = make_ut();

            // 1. 反射绑定全部公开非静态数据成员
            template for (
                constexpr auto m :
                std::define_static_array(
                    std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::current())
                )
            ) {
                if constexpr (std::meta::is_public(m) && !internal::has_skip_attr<m>()) {
                    constexpr std::string_view key = internal::resolve_member_name<m>();
                    if constexpr (!key.empty()) {
                        constexpr bool is_ro =
                            std::meta::is_const(std::meta::type_of(m)) ||
                            internal::has_readonly_attr<m>();
                        if constexpr (is_ro) {
                            ut[key] = sol::readonly(&[:m:]);
                        } else {
                            ut[key] = &[:m:];
                        }
                    }
                }
            }

            // 2. 反射绑定全部非重载公开非静态成员函数
            template for (
                constexpr auto fn :
                std::define_static_array(
                    std::meta::members_of(^^T, std::meta::access_context::current())
                )
            ) {
                if constexpr (internal::is_unique_bindable_method<T, fn>() && !internal::has_skip_attr<fn>()) {
                    constexpr std::string_view key = internal::resolve_member_name<fn>();
                    if constexpr (!key.empty()) {
                        ut[key] = &[:fn:];
                    }
                }
            }

            // 3. 可选定制钩子（绑定重载、元方法、静态工厂等）
            if constexpr (!std::same_as<std::remove_cvref_t<Customizer>, std::nullptr_t>) {
                std::forward<Customizer>(customizer)(ut);
            }
            return ut;
        }

        // ==================== 3. C++26 结构体 <-> Lua Table 零样板互转 ====================

        template<class T>
        [[nodiscard]] inline sol::table to_table(sol::state_view lua, const T& obj) {
            sol::table tbl = lua.create_table();
            template for (
                constexpr auto m :
                std::define_static_array(
                    std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::current())
                )
            ) {
                if constexpr (std::meta::is_public(m) && !internal::has_skip_attr<m>()) {
                    constexpr std::string_view key = internal::resolve_member_name<m>();
                    if constexpr (!key.empty()) {
                        tbl[key] = internal::value_to_lua_impl(lua, obj.[:m:]);
                    }
                }
            }
            return tbl;
        }

        template<class T>
        [[nodiscard]] inline bool from_table(
            const sol::table& tbl,
            T& out,
            Reporter rep = Reporter::silent()
        ) {
            bool all_ok = true;
            template for (
                constexpr auto m :
                std::define_static_array(
                    std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::current())
                )
            ) {
                if constexpr (std::meta::is_public(m) && !internal::has_skip_attr<m>()) {
                    constexpr std::string_view key = internal::resolve_member_name<m>();
                    if constexpr (!key.empty()) {
                        sol::object field_obj = tbl[key];
                        if (field_obj.valid() && field_obj.get_type() != sol::type::lua_nil) {
                            if (!internal::lua_to_value_impl(field_obj, out.[:m:], rep)) {
                                all_ok = false;
                            }
                        }
                    }
                }
            }
            return all_ok;
        }

        namespace internal {

            template<class T>
            [[nodiscard]] inline sol::object value_to_lua_impl(sol::state_view lua, const T& val) {
                using U = std::remove_cvref_t<T>;
                if constexpr (std::same_as<U, bool>) {
                    return sol::make_object(lua, val);
                } else if constexpr (std::is_enum_v<U>) {
                    return sol::make_object(lua, std::string(alib0::enum_name(val)));
                } else if constexpr (std::is_integral_v<U> || std::is_floating_point_v<U>) {
                    return sol::make_object(lua, val);
                } else if constexpr (std::same_as<U, std::string> || std::same_as<U, std::string_view> ||
                                     std::same_as<U, std::pmr::string>) {
                    return sol::make_object(lua, std::string_view(val));
                } else if constexpr (is_std_optional<U>::value) {
                    if (!val.has_value()) return sol::make_object(lua, sol::lua_nil);
                    return value_to_lua_impl(lua, *val);
                } else if constexpr (is_std_vector<U>::value) {
                    sol::table arr = lua.create_table(static_cast<int>(val.size()), 0);
                    for (std::size_t i = 0; i < val.size(); ++i) {
                        arr[i + 1] = value_to_lua_impl(lua, val[i]);
                    }
                    return arr;
                } else if constexpr (std::is_class_v<U>) {
                    return to_table(lua, val);
                } else {
                    return sol::make_object(lua, val);
                }
            }

            template<class T>
            [[nodiscard]] inline bool lua_to_value_impl(const sol::object& obj, T& out, Reporter rep) {
                using U = std::remove_cvref_t<T>;
                if constexpr (std::same_as<U, bool>) {
                    if (obj.is<bool>()) { out = obj.as<bool>(); return true; }
                    rep.report(ErrorLua::TypeMismatch, "Expected boolean from Lua");
                    return false;
                } else if constexpr (std::is_enum_v<U>) {
                    if (obj.is<U>()) {
                        out = obj.as<U>();
                        return true;
                    }
                    if (obj.is<std::string_view>()) {
                        const std::string_view sv = obj.as<std::string_view>();
                        bool matched = false;
                        template for (constexpr auto e : std::define_static_array(std::meta::enumerators_of(^^U))) {
                            if (!matched && sv == std::meta::identifier_of(e)) {
                                out = [:e:];
                                matched = true;
                            }
                        }
                        if (matched) return true;
                    }
                    if (obj.is<std::int64_t>()) {
                        out = static_cast<U>(obj.as<std::int64_t>());
                        return true;
                    }
                    rep.report(ErrorLua::TypeMismatch, "Expected enum value/name from Lua");
                    return false;
                } else if constexpr (std::is_integral_v<U>) {
                    if (obj.is<std::int64_t>()) { out = static_cast<U>(obj.as<std::int64_t>()); return true; }
                    if (obj.is<double>()) { out = static_cast<U>(obj.as<double>()); return true; }
                    rep.report(ErrorLua::TypeMismatch, "Expected integer from Lua");
                    return false;
                } else if constexpr (std::is_floating_point_v<U>) {
                    if (obj.is<double>()) { out = static_cast<U>(obj.as<double>()); return true; }
                    rep.report(ErrorLua::TypeMismatch, "Expected number from Lua");
                    return false;
                } else if constexpr (std::same_as<U, std::string> || std::same_as<U, std::pmr::string>) {
                    if (obj.is<std::string_view>()) {
                        const auto sv = obj.as<std::string_view>();
                        out.assign(sv.data(), sv.size());
                        return true;
                    }
                    rep.report(ErrorLua::TypeMismatch, "Expected string from Lua");
                    return false;
                } else if constexpr (is_std_optional<U>::value) {
                    if (!obj.valid() || obj.get_type() == sol::type::lua_nil) {
                        out.reset();
                        return true;
                    }
                    typename U::value_type inner {};
                    if (!lua_to_value_impl(obj, inner, rep)) return false;
                    out = std::move(inner);
                    return true;
                } else if constexpr (is_std_vector<U>::value) {
                    if (obj.get_type() != sol::type::table) {
                        rep.report(ErrorLua::TypeMismatch, "Expected sequence table from Lua");
                        return false;
                    }
                    sol::table tbl = obj.as<sol::table>();
                    const std::size_t n = tbl.size();
                    out.clear();
                    out.reserve(n);
                    bool ok = true;
                    for (std::size_t i = 1; i <= n; ++i) {
                        typename U::value_type elem {};
                        if (!lua_to_value_impl(tbl[i], elem, rep)) ok = false;
                        out.push_back(std::move(elem));
                    }
                    return ok;
                } else if constexpr (std::is_class_v<U>) {
                    if (obj.get_type() != sol::type::table) {
                        rep.report(ErrorLua::TypeMismatch, "Expected table for struct from Lua");
                        return false;
                    }
                    return from_table(obj.as<sol::table>(), out, rep);
                } else {
                    if (obj.is<U>()) { out = obj.as<U>(); return true; }
                    rep.report(ErrorLua::TypeMismatch, "Unsupported Lua value conversion");
                    return false;
                }
            }

        } // namespace internal

        // ==================== 4. alib0::Data <-> Lua Table（纯显式迭代栈，严禁递归） ====================

        /// 将任意深层嵌套的 `alib0::Data` 迭代转换为 Lua 对象/表
        [[nodiscard]] inline sol::object data_to_lua(sol::state_view lua, const alib0::Data& root) {
            auto make_leaf = [&](const alib0::Data& d) -> sol::object {
                if (d.is_null()) return sol::make_object(lua, sol::lua_nil);
                if (const auto* v = d.try_value()) {
                    if (v->is_bool())   return sol::make_object(lua, v->raw_bool());
                    if (v->is_int())    return sol::make_object(lua, v->raw_int());
                    if (v->is_float())  return sol::make_object(lua, v->raw_float());
                    if (v->is_string()) return sol::make_object(lua, v->as_string_view());
                }
                return sol::make_object(lua, sol::lua_nil);
            };

            if (!root.is_object() && !root.is_array()) {
                return make_leaf(root);
            }

            struct Frame {
                const alib0::Data* src;
                sol::table dst;
            };
            sol::table root_tbl = lua.create_table();
            std::vector<Frame> stack;
            stack.push_back(Frame { &root, root_tbl });

            while (!stack.empty()) {
                Frame f = std::move(stack.back());
                stack.pop_back();

                if (f.src->is_array()) {
                    const auto& arr = f.src->array();
                    for (std::size_t i = 0; i < arr.size(); ++i) {
                        const alib0::Data& child = arr[i];
                        if (child.is_object() || child.is_array()) {
                            sol::table sub = lua.create_table();
                            f.dst[i + 1] = sub;
                            stack.push_back(Frame { &child, std::move(sub) });
                        } else {
                            f.dst[i + 1] = make_leaf(child);
                        }
                    }
                } else if (f.src->is_object()) {
                    const auto& obj = f.src->object();
                    for (const auto& [k, child] : obj) {
                        if (child.is_object() || child.is_array()) {
                            sol::table sub = lua.create_table();
                            f.dst[std::string_view(k)] = sub;
                            stack.push_back(Frame { &child, std::move(sub) });
                        } else {
                            f.dst[std::string_view(k)] = make_leaf(child);
                        }
                    }
                }
            }
            return root_tbl;
        }

        /// 将任意 Lua 对象/表迭代转换为 `alib0::Data`（自动区分连续 1-based 数组与键值对象）
        [[nodiscard]] inline bool lua_to_data(
            const sol::object& root_obj,
            alib0::Data& out,
            Reporter rep = Reporter::silent()
        ) {
            auto assign_leaf = [&](const sol::object& o, alib0::Data& dst) -> bool {
                const sol::type t = o.get_type();
                if (!o.valid() || t == sol::type::lua_nil) {
                    dst.set_null();
                    return true;
                }
                if (t == sol::type::boolean) {
                    dst = o.as<bool>();
                    return true;
                }
                if (t == sol::type::number) {
                    // Lua 5.4 原生区分 integer 与 float；LuaJIT 下统一判断是否为精确整数
                    if (o.is<std::int64_t>()) {
                        const double dv = o.as<double>();
                        const auto iv = o.as<std::int64_t>();
                        if (static_cast<double>(iv) == dv) {
                            dst = iv;
                        } else {
                            dst = dv;
                        }
                    } else {
                        dst = o.as<double>();
                    }
                    return true;
                }
                if (t == sol::type::string) {
                    dst = o.as<std::string_view>();
                    return true;
                }
                rep.report(ErrorLua::TypeMismatch, "Unsupported Lua type for alib0::Data conversion");
                return false;
            };

            if (root_obj.get_type() != sol::type::table) {
                return assign_leaf(root_obj, out);
            }

            struct Frame {
                sol::table src;
                alib0::Data* dst;
            };
            std::vector<Frame> stack;
            stack.push_back(Frame { root_obj.as<sol::table>(), &out });
            bool all_ok = true;

            while (!stack.empty()) {
                Frame f = std::move(stack.back());
                stack.pop_back();

                // 判定是否为连续 1..N 序列数组
                const std::size_t seq_len = f.src.size();
                std::size_t total_entries = 0;
                bool is_seq = (seq_len > 0);
                for (const auto& kv : f.src) {
                    ++total_entries;
                    if (is_seq) {
                        if (kv.first.get_type() != sol::type::number) {
                            is_seq = false;
                        } else {
                            const auto idx = kv.first.as<std::int64_t>();
                            if (idx < 1 || static_cast<std::size_t>(idx) > seq_len) {
                                is_seq = false;
                            }
                        }
                    }
                }
                if (total_entries != seq_len) {
                    is_seq = false;
                }

                if (is_seq) {
                    auto& arr = f.dst->set_array();
                    arr.reserve(seq_len);
                    for (std::size_t i = 1; i <= seq_len; ++i) {
                        sol::object elem = f.src[i];
                        auto& slot = arr.emplace_back();
                        if (elem.get_type() == sol::type::table) {
                            stack.push_back(Frame { elem.as<sol::table>(), &slot });
                        } else if (!assign_leaf(elem, slot)) {
                            all_ok = false;
                        }
                    }
                } else {
                    auto& obj = f.dst->set_object();
                    for (const auto& kv : f.src) {
                        std::string key_str;
                        if (kv.first.get_type() == sol::type::string) {
                            key_str = kv.first.as<std::string>();
                        } else if (kv.first.get_type() == sol::type::number) {
                            key_str = std::to_string(kv.first.as<std::int64_t>());
                        } else {
                            continue;
                        }
                        alib0::Data& slot = obj[key_str];
                        if (kv.second.get_type() == sol::type::table) {
                            stack.push_back(Frame { kv.second.as<sol::table>(), &slot });
                        } else if (!assign_leaf(kv.second, slot)) {
                            all_ok = false;
                        }
                    }
                }
            }
            return all_ok;
        }

        // ==================== 5. IOContext 脚本加载与安全调用（接入 alib0::Reporter） ====================

        /// 执行内存中的 Lua 脚本文本，出错时上报至 alib0::Reporter
        [[nodiscard]] inline sol::object exec_string(
            sol::state_view lua,
            std::string_view code,
            std::string_view chunk_name = "<string>",
            Reporter rep = Reporter::silent()
        ) {
            sol::protected_function_result pfr = lua.safe_script(
                code,
                sol::script_pass_on_error,
                std::string(chunk_name)
            );
            if (!pfr.valid()) {
                sol::error err = pfr;
                rep.report(ErrorLua::ScriptError, "Lua script error ({}): {}", chunk_name, err.what());
                return sol::make_object(lua, sol::lua_nil);
            }
            return pfr.get<sol::object>();
        }

        /// 通过 `alib0::IOContext` 读取并执行 Lua 脚本（支持磁盘、内存、归档与 Android 资产）
        [[nodiscard]] inline sol::object exec_io(
            sol::state_view lua,
            alib0::IOContext& io,
            std::string_view chunk_name = "<io>",
            Reporter rep = Reporter::silent()
        ) {
            auto bytes = io.get(rep);
            if (!bytes.has_value()) {
                rep.report(ErrorLua::LoadFailed, "Failed to read Lua script from IOContext ({})", chunk_name);
                return sol::make_object(lua, sol::lua_nil);
            }
            const std::string_view code(
                reinterpret_cast<const char*>(bytes->data()),
                bytes->size()
            );
            return exec_string(lua, code, chunk_name, rep);
        }

        [[nodiscard]] inline sol::object exec_io(
            sol::state_view lua,
            alib0::IOContext&& io,
            std::string_view chunk_name = "<io>",
            Reporter rep = Reporter::silent()
        ) {
            return exec_io(lua, io, chunk_name, rep);
        }

        /// 安全调用 Lua 函数，将运行期错误转交 alib0::Reporter
        template<class Ret = void, class... Args>
        [[nodiscard]] inline auto safe_call(
            const sol::protected_function& fn,
            Reporter rep,
            Args&&... args
        ) {
            if (!fn.valid()) {
                rep.report(ErrorLua::InvalidArgument, "safe_call invoked with invalid Lua function");
                if constexpr (std::same_as<Ret, void>) {
                    return false;
                } else {
                    return std::optional<Ret>{};
                }
            }
            sol::protected_function_result pfr = fn(std::forward<Args>(args)...);
            if (!pfr.valid()) {
                sol::error err = pfr;
                rep.report(ErrorLua::RuntimeError, "Lua call failed: {}", err.what());
                if constexpr (std::same_as<Ret, void>) {
                    return false;
                } else {
                    return std::optional<Ret>{};
                }
            }
            if constexpr (std::same_as<Ret, void>) {
                return true;
            } else {
                return std::optional<Ret>(pfr.get<Ret>());
            }
        }

    } // namespace lua

} // namespace alib0

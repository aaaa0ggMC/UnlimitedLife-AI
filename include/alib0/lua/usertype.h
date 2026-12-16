#pragma once

/// @file alib0/lua/usertype.h
/// @brief 基于 C++26 `<meta>` 静态反射的零样板 Usertype 自动绑定系统。
///
/// 设计参考：
/// - `new` 构造函数重载分发、属性读写器（含 `readonly` 拦截）与 `customizer` 扩展模式参考了
///   Sol2 (v3, https://github.com/ThePhD/sol2) 的 `sol::usertype<T>`；
/// - 借助 C++26 `<meta>`，公开字段（含 `attr::rename` / `attr::skip` / `lua::readonly` / `const`）
///   与非重载成员函数均在编译期自动展开绑定，无需手写字段列表。

#include <alib0/lua/ref.h>

#include <concepts>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <meta>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace alib0 {

    namespace internal::lua {

        inline constexpr const char* kMtGetters = "__alib0_getters";
        inline constexpr const char* kMtSetters = "__alib0_setters";
        inline constexpr const char* kMtMethods = "__alib0_methods";

        template<class T>
        inline int usertype_gc(lua_State* L) noexcept {
            auto* box = static_cast<UserdataBox<T>*>(lua_touserdata(L, 1));
            if (box) {
                box->destroy();
            }
            return 0;
        }

        template<class T>
        inline int usertype_tostring(lua_State* L) {
            T* ptr = try_get_userdata<T>(L, 1);
            constexpr std::string_view tname = default_type_name<T>();
            char buf[128];
            const int n = std::snprintf(
                buf, sizeof(buf), "<%.*s: %p>",
                static_cast<int>(tname.size()), tname.data(),
                static_cast<const void*>(ptr)
            );
            lua_pushlstring(L, buf, n > 0 ? static_cast<std::size_t>(n) : 0);
            return 1;
        }

        /// `__index(self, key)`：优先查找属性 getter，其次查找 methods 表
        template<class T>
        inline int usertype_index(lua_State* L) {
            if (!lua_getmetatable(L, 1)) {
                lua_pushnil(L);
                return 1;
            }
            const int mt_idx = lua_gettop(L);

            // 1. 属性 getter
            lua_getfield(L, mt_idx, kMtGetters);
            if (lua_istable(L, -1)) {
                lua_pushvalue(L, 2);
                lua_rawget(L, -2);
                if (lua_iscfunction(L, -1)) {
                    lua_CFunction getter = lua_tocfunction(L, -1);
                    lua_pop(L, 3); // getter, getters_tbl, mt
                    return getter(L);
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);

            // 2. 方法表
            lua_getfield(L, mt_idx, kMtMethods);
            if (lua_istable(L, -1)) {
                lua_pushvalue(L, 2);
                lua_rawget(L, -2);
                if (!lua_isnil(L, -1)) {
                    return 1;
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 2);
            lua_pushnil(L);
            return 1;
        }

        /// `__newindex(self, key, val)`：查找属性 setter 并执行，未知字段或只读字段报错
        template<class T>
        inline int usertype_newindex(lua_State* L) {
            if (!lua_getmetatable(L, 1)) {
                return luaL_error(L, "Missing metatable for usertype");
            }
            const int mt_idx = lua_gettop(L);
            lua_getfield(L, mt_idx, kMtSetters);
            if (lua_istable(L, -1)) {
                lua_pushvalue(L, 2);
                lua_rawget(L, -2);
                if (lua_iscfunction(L, -1)) {
                    lua_CFunction setter = lua_tocfunction(L, -1);
                    lua_pop(L, 3); // setter, setters_tbl, mt
                    return setter(L);
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 2);

            const char* key = lua_tostring(L, 2);
            constexpr std::string_view tname = default_type_name<T>();
            return luaL_error(
                L,
                "Cannot assign to unknown field '%s' on usertype '%.*s'",
                key ? key : "<non-string>",
                static_cast<int>(tname.size()),
                tname.data()
            );
        }

        /// 编译期生成的成员属性读取器
        template<class T, std::meta::info M>
        inline int reflected_member_getter(lua_State* L) {
            T* self = try_get_userdata<T>(L, 1);
            if (!self) {
                return luaL_error(L, "Invalid self userdata in property getter");
            }
            alib0::Error err(4);
            Reporter rep(err);
            const int pushed = alib0::lua::push_value(L, self->[:M:], rep);
            if (err.has_error()) {
                lua_pop(L, pushed);
                push_string_view(L, err.records.front().message);
                return lua_error(L);
            }
            return pushed;
        }

        /// 编译期生成的成员属性写入器
        template<class T, std::meta::info M>
        inline int reflected_member_setter(lua_State* L) {
            T* self = try_get_userdata<T>(L, 1);
            if (!self) {
                return luaL_error(L, "Invalid self userdata in property setter");
            }
            alib0::Error err(4);
            Reporter rep(err);
            if (!alib0::lua::read_value(L, 3, self->[:M:], rep)) {
                if (err.has_error()) {
                    push_string_view(L, err.records.front().message);
                    return lua_error(L);
                }
                return luaL_error(L, "Type mismatch assigning usertype property");
            }
            return 0;
        }

        /// 只读属性写入拦截器
        template<class T, std::meta::info M>
        inline int reflected_readonly_setter(lua_State* L) {
            constexpr std::string_view key = resolve_member_name<M>();
            constexpr std::string_view tname = default_type_name<T>();
            return luaL_error(
                L,
                "Cannot modify readonly field '%.*s' on usertype '%.*s'",
                static_cast<int>(key.size()), key.data(),
                static_cast<int>(tname.size()), tname.data()
            );
        }

        // ==================== 构造函数签名解析与多构造重载分发 ====================

        template<class CtorSig>
        struct CtorTraits;

        template<class T, class... Args>
        struct CtorTraits<T(Args...)> {
            using ClassType = T;
            using ArgsTuple = std::tuple<Args...>;
            static constexpr std::size_t arity = sizeof...(Args);
        };

        template<class T, class ArgsTuple, std::size_t... Is>
        inline int construct_one_impl(lua_State* L, std::index_sequence<Is...>, int arg_offset) {
            (void)arg_offset;
            std::tuple<typename ArgReader<std::tuple_element_t<Is, ArgsTuple>>::Storage...> storages {};
            alib0::Error err(4);
            Reporter rep(err);

            bool ok = true;
            if constexpr (sizeof...(Is) > 0) {
                auto decode_one = [&](auto ic) {
                    constexpr std::size_t I = decltype(ic)::value;
                    if (!ok) {
                        return;
                    }
                    using Param = std::tuple_element_t<I, ArgsTuple>;
                    if (!ArgReader<Param>::read(L, arg_offset + static_cast<int>(I), std::get<I>(storages), rep)) {
                        ok = false;
                    }
                };
                (decode_one(std::integral_constant<std::size_t, Is>{}), ...);
            }

            if (!ok) {
                push_string_view(L, err.has_error() ? err.records.front().message : std::string_view("Constructor argument mismatch"));
                return -1;
            }

            try {
                if (!push_owned_userdata<T>(
                        L,
                        ArgReader<std::tuple_element_t<Is, ArgsTuple>>::forward_arg(std::get<Is>(storages))...
                    )) {
                    push_string_view(L, "Usertype metatable not registered");
                    return -1;
                }
                return 1;
            } catch (const std::exception& ex) {
                push_string_view(L, ex.what() ? std::string_view(ex.what()) : std::string_view("C++ constructor exception"));
                return -1;
            } catch (...) {
                push_string_view(L, "Unknown C++ constructor exception");
                return -1;
            }
        }

        /// `Type.new(...)` 构造入口（按参数个数自动匹配 `Ctors...`）
        template<class T, class... Ctors>
        inline int usertype_constructor_dispatcher(lua_State* L) {
            const int argc = lua_gettop(L);
            int result = -2; // -2 表示未匹配任何重载

            auto try_ctor = [&]<class CtorSig>() {
                if (result != -2) {
                    return;
                }
                using CT = CtorTraits<CtorSig>;
                if (argc == static_cast<int>(CT::arity)) {
                    result = construct_one_impl<T, typename CT::ArgsTuple>(
                        L, std::make_index_sequence<CT::arity>{}, 1
                    );
                }
            };
            (try_ctor.template operator()<Ctors>(), ...);

            if (result == -2) {
                constexpr std::string_view tname = default_type_name<T>();
                return luaL_error(
                    L,
                    "No matching constructor for '%.*s' taking %d argument(s)",
                    static_cast<int>(tname.size()), tname.data(), argc
                );
            }
            if (result < 0) {
                return lua_error(L);
            }
            return result;
        }

    } // namespace internal::lua

    namespace lua {

        /// Usertype 定制构建器（供 `register_type` 的 `customizer` 回调补充方法、静态工厂与元方法）
        template<class T>
        class UsertypeBuilder {
        public:
            UsertypeBuilder(lua_State* L, int mt_idx, Table& companion_tbl) noexcept
                : L_(L), mt_idx_(mt_idx), companion_(companion_tbl) {}

            /// 绑定实例方法（可通过 `obj:name(...)` 调用）
            template<class Fn>
            UsertypeBuilder& set_method(std::string_view name, Fn&& fn) {
                StackGuard guard(L_);
                lua_getfield(L_, mt_idx_, alib0::internal::lua::kMtMethods);
                alib0::internal::lua::push_string_view(L_, name);
                alib0::internal::lua::push_callable(L_, std::forward<Fn>(fn));
                lua_rawset(L_, -3);
                return *this;
            }

            /// 绑定类型表上的静态函数或常量（如 `Hero.create(...)`）
            template<class V>
            UsertypeBuilder& set_static(std::string_view name, V&& val) {
                companion_.set(name, std::forward<V>(val));
                return *this;
            }

            /// 绑定元方法（如 `__tostring` / `__add` / `__eq`）
            template<class Fn>
            UsertypeBuilder& set_metamethod(std::string_view metamethod_name, Fn&& fn) {
                StackGuard guard(L_);
                alib0::internal::lua::push_string_view(L_, metamethod_name);
                alib0::internal::lua::push_callable(L_, std::forward<Fn>(fn));
                lua_rawset(L_, mt_idx_);
                return *this;
            }

            /// Sol2 风格快捷下标赋值：`ut["describe"] = [](const Hero& h) { ... };`
            struct MethodSlot {
                UsertypeBuilder* self;
                std::string_view name;

                template<class Fn>
                MethodSlot& operator=(Fn&& fn) {
                    self->set_method(name, std::forward<Fn>(fn));
                    return *this;
                }
            };

            [[nodiscard]] MethodSlot operator[](std::string_view name) noexcept {
                return MethodSlot { this, name };
            }

            [[nodiscard]] Table& companion_table() noexcept { return companion_; }

        private:
            lua_State* L_ { nullptr };
            int mt_idx_ { 0 };
            Table& companion_;
        };

        /// 一行静态反射注册任意 C++26 结构体/类为 Lua Usertype（挂载至指定 `Table`）
        template<class T, class... Ctors, class Customizer>
        inline void register_type_into(
            Table& target,
            std::string_view name,
            Customizer&& customizer
        ) {
            lua_State* L = target.lua_state();
            if (!L || !target.valid()) {
                return;
            }

            StackGuard guard(L);
            alib0::internal::lua::get_or_create_metatable(L, alib0::internal::lua::type_tag<T>());
            const int mt_idx = lua_gettop(L);

            // 创建 __getters / __setters / __methods 子表
            lua_newtable(L);
            const int getters_idx = lua_gettop(L);
            lua_pushvalue(L, getters_idx);
            lua_setfield(L, mt_idx, alib0::internal::lua::kMtGetters);

            lua_newtable(L);
            const int setters_idx = lua_gettop(L);
            lua_pushvalue(L, setters_idx);
            lua_setfield(L, mt_idx, alib0::internal::lua::kMtSetters);

            lua_newtable(L);
            const int methods_idx = lua_gettop(L);
            lua_pushvalue(L, methods_idx);
            lua_setfield(L, mt_idx, alib0::internal::lua::kMtMethods);

            // 1. C++26 <meta> 自动绑定全部公开非静态数据成员
            template for (
                constexpr auto m :
                std::define_static_array([]() consteval {
                    try {
                        return std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::current());
                    } catch (const std::meta::exception&) {
                        return std::vector<std::meta::info>{};
                    }
                }())
            ) {
                if constexpr (std::meta::is_public(m) && !alib0::internal::lua::has_skip_any<m>()) {
                    constexpr std::string_view key = alib0::internal::lua::resolve_member_name<m>();
                    if constexpr (!key.empty()) {
                        // getter
                        alib0::internal::lua::push_string_view(L, key);
                        lua_pushcfunction(L, (&alib0::internal::lua::reflected_member_getter<T, m>));
                        lua_rawset(L, getters_idx);

                        // setter（const 或 lua::readonly 拦截写入）
                        constexpr bool is_ro =
                            std::meta::is_const(std::meta::type_of(m)) ||
                            alib0::internal::lua::has_readonly_attr<m>();
                        alib0::internal::lua::push_string_view(L, key);
                        if constexpr (is_ro) {
                            lua_pushcfunction(L, (&alib0::internal::lua::reflected_readonly_setter<T, m>));
                        } else {
                            lua_pushcfunction(L, (&alib0::internal::lua::reflected_member_setter<T, m>));
                        }
                        lua_rawset(L, setters_idx);
                    }
                }
            }

            // 2. C++26 <meta> 自动绑定全部非重载公开非静态成员函数
            template for (
                constexpr auto fn :
                std::define_static_array([]() consteval {
                    try {
                        return std::meta::members_of(^^T, std::meta::access_context::current());
                    } catch (const std::meta::exception&) {
                        return std::vector<std::meta::info>{};
                    }
                }())
            ) {
                if constexpr (alib0::internal::lua::is_unique_bindable_method<T, fn>() && !alib0::internal::lua::has_skip_any<fn>()) {
                    constexpr std::string_view key = alib0::internal::lua::resolve_member_name<fn>();
                    if constexpr (!key.empty()) {
                        alib0::internal::lua::push_string_view(L, key);
                        alib0::internal::lua::push_callable(L, &[:fn:]);
                        lua_rawset(L, methods_idx);
                    }
                }
            }

            // 3. 标准元方法（__index / __newindex / __gc / __tostring）
            lua_pushcfunction(L, &alib0::internal::lua::usertype_index<T>);
            lua_setfield(L, mt_idx, "__index");

            lua_pushcfunction(L, &alib0::internal::lua::usertype_newindex<T>);
            lua_setfield(L, mt_idx, "__newindex");

            lua_pushcfunction(L, &alib0::internal::lua::usertype_gc<T>);
            lua_setfield(L, mt_idx, "__gc");

            lua_pushcfunction(L, &alib0::internal::lua::usertype_tostring<T>);
            lua_setfield(L, mt_idx, "__tostring");

            // 4. 创建伴生表（挂载 `TypeName.new(...)` 构造器与静态成员）
            Table companion = Table::create(L);
            if constexpr (sizeof...(Ctors) > 0) {
                companion.push();
                lua_pushcfunction(L, (&alib0::internal::lua::usertype_constructor_dispatcher<T, Ctors...>));
                lua_setfield(L, -2, "new");
                lua_pop(L, 1);
            } else if constexpr (std::default_initializable<T>) {
                companion.push();
                lua_pushcfunction(L, (&alib0::internal::lua::usertype_constructor_dispatcher<T, T()>));
                lua_setfield(L, -2, "new");
                lua_pop(L, 1);
            }

            // 5. 可选定制钩子（补充重载方法、静态函数或自定义元方法）
            if constexpr (!std::same_as<std::remove_cvref_t<Customizer>, std::nullptr_t>) {
                UsertypeBuilder<T> builder(L, mt_idx, companion);
                std::forward<Customizer>(customizer)(builder);
            }

            target.set(name, companion);
        }

    } // namespace lua

} // namespace alib0

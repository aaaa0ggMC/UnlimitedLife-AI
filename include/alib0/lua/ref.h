#pragma once

/// @file alib0/lua/ref.h
/// @brief RAII Lua 引用句柄（`Ref` / `Object` / `Table` / `Function` / `TableProxy`）与 C++ 可调用对象自动包装。
///
/// 设计参考：
/// - `Ref` / `Object` / `Table` / `Function` / `TableProxy` 的接口风格与 `tbl["k"]` 代理读写参考了
///   Sol2 (v3, https://github.com/ThePhD/sol2) 的 `sol::reference` / `sol::object` / `sol::table` /
///   `sol::protected_function` / `sol::proxy`；
/// - 借助 C++26 模板与 `<meta>`，可调用包装、多返回值与错误上报大幅简化，且全链路对接 `alib0::Reporter`。

#include <alib0/lua/codec.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace alib0 {

    namespace lua {

        template<class T>
        class UsertypeBuilder;

        template<class T, class... Ctors, class Customizer = std::nullptr_t>
        inline void register_type_into(
            Table& target,
            std::string_view name = alib0::internal::lua::default_type_name<T>(),
            Customizer&& customizer = nullptr
        );

        // ==================== 1. Ref 基础 RAII 句柄 ====================

        /// Lua `LUA_REGISTRYINDEX` RAII 引用句柄（支持拷贝与移动，析构自动 `luaL_unref`）
        class Ref {
        public:
            constexpr Ref() noexcept = default;

            Ref(lua_State* L, int ref) noexcept : L_(L), ref_(ref) {}

            Ref(const Ref& other) : L_(other.L_) {
                if (other.valid()) {
                    lua_rawgeti(L_, LUA_REGISTRYINDEX, other.ref_);
                    ref_ = luaL_ref(L_, LUA_REGISTRYINDEX);
                }
            }

            Ref& operator=(const Ref& other) {
                if (this == &other) {
                    return *this;
                }
                reset();
                L_ = other.L_;
                if (other.valid()) {
                    lua_rawgeti(L_, LUA_REGISTRYINDEX, other.ref_);
                    ref_ = luaL_ref(L_, LUA_REGISTRYINDEX);
                }
                return *this;
            }

            Ref(Ref&& other) noexcept : L_(other.L_), ref_(other.ref_) {
                other.L_ = nullptr;
                other.ref_ = LUA_NOREF;
            }

            Ref& operator=(Ref&& other) noexcept {
                if (this == &other) {
                    return *this;
                }
                reset();
                L_ = other.L_;
                ref_ = other.ref_;
                other.L_ = nullptr;
                other.ref_ = LUA_NOREF;
                return *this;
            }

            ~Ref() noexcept {
                reset();
            }

            void reset() noexcept {
                if (L_ && ref_ != LUA_NOREF && ref_ != LUA_REFNIL) {
                    luaL_unref(L_, LUA_REGISTRYINDEX, ref_);
                }
                L_ = nullptr;
                ref_ = LUA_NOREF;
            }

            [[nodiscard]] bool valid() const noexcept {
                return L_ != nullptr && ref_ != LUA_NOREF && ref_ != LUA_REFNIL;
            }

            [[nodiscard]] explicit operator bool() const noexcept { return valid(); }
            [[nodiscard]] lua_State* lua_state() const noexcept { return L_; }
            [[nodiscard]] int registry_ref() const noexcept { return ref_; }

            /// 将所引用对象压入 Lua 栈顶（无效句柄压入 nil）
            void push() const {
                if (!L_) {
                    return;
                }
                if (valid()) {
                    lua_rawgeti(L_, LUA_REGISTRYINDEX, ref_);
                } else {
                    lua_pushnil(L_);
                }
            }

            [[nodiscard]] LuaType type() const noexcept {
                if (!L_) {
                    return LuaType::None;
                }
                if (!valid()) {
                    return LuaType::Nil;
                }
                StackGuard guard(L_);
                lua_rawgeti(L_, LUA_REGISTRYINDEX, ref_);
                return static_cast<LuaType>(lua_type(L_, -1));
            }

            [[nodiscard]] bool is_nil() const noexcept {
                const auto t = type();
                return t == LuaType::Nil || t == LuaType::None;
            }

            [[nodiscard]] static Ref from_stack(lua_State* L, int idx) {
                if (!L) {
                    return {};
                }
                const int abs_idx = alib0::internal::lua::abs_index(L, idx);
                if (lua_type(L, abs_idx) == LUA_TNIL || lua_type(L, abs_idx) == LUA_TNONE) {
                    return Ref(L, LUA_REFNIL);
                }
                lua_pushvalue(L, abs_idx);
                return Ref(L, luaL_ref(L, LUA_REGISTRYINDEX));
            }

        protected:
            lua_State* L_ { nullptr };
            int ref_ { LUA_NOREF };
        };

        // ==================== 2. Object 通用值句柄 ====================

        /// 任意 Lua 值的持有句柄（支持泛型 `as<T>` / `read_into<T>` / `is_table` 等）
        class Object : public Ref {
        public:
            using Ref::Ref;

            explicit Object(Ref r) noexcept : Ref(std::move(r)) {}

            [[nodiscard]] static Object from_stack(lua_State* L, int idx) {
                return Object(Ref::from_stack(L, idx));
            }

            [[nodiscard]] bool is_boolean() const noexcept { return type() == LuaType::Boolean; }
            [[nodiscard]] bool is_number() const noexcept { return type() == LuaType::Number; }
            [[nodiscard]] bool is_string() const noexcept { return type() == LuaType::String; }
            [[nodiscard]] bool is_table() const noexcept { return type() == LuaType::Table; }
            [[nodiscard]] bool is_function() const noexcept { return type() == LuaType::Function; }
            [[nodiscard]] bool is_userdata() const noexcept { return type() == LuaType::Userdata; }

            template<class T>
            [[nodiscard]] bool read_into(T& out, Reporter rep = Reporter::silent()) const {
                if (!L_) {
                    rep.report(ErrorLua::InvalidArgument, "Attempted to read from null Lua Object");
                    return false;
                }
                StackGuard guard(L_);
                push();
                return read_value(L_, -1, out, rep);
            }

            template<class T>
            [[nodiscard]] std::optional<T> as(Reporter rep = Reporter::silent()) const {
                T out {};
                if (!read_into(out, rep)) {
                    return std::nullopt;
                }
                return out;
            }

            template<class T>
            [[nodiscard]] T as_or(T fallback) const {
                T out {};
                if (read_into(out, Reporter::silent())) {
                    return out;
                }
                return fallback;
            }
        };

    } // namespace lua

    // ==================== 3. C++ 可调用对象自动包装（内部实现） ====================

    namespace internal::lua {

        template<class T>
        struct FunctionTraits;

        // 普通函数指针
        template<class R, class... Args>
        struct FunctionTraits<R (*)(Args...)> {
            using ReturnType = R;
            using ArgsTuple = std::tuple<Args...>;
            static constexpr std::size_t arity = sizeof...(Args);
            static constexpr bool is_member = false;
        };

        template<class R, class... Args>
        struct FunctionTraits<R (*)(Args...) noexcept> : FunctionTraits<R (*)(Args...)> {};

        // 成员函数指针
        template<class C, class R, class... Args>
        struct FunctionTraits<R (C::*)(Args...)> {
            using ClassType = C;
            using ReturnType = R;
            using ArgsTuple = std::tuple<C&, Args...>;
            static constexpr std::size_t arity = 1 + sizeof...(Args);
            static constexpr bool is_member = true;
        };

        template<class C, class R, class... Args>
        struct FunctionTraits<R (C::*)(Args...) const> {
            using ClassType = C;
            using ReturnType = R;
            using ArgsTuple = std::tuple<const C&, Args...>;
            static constexpr std::size_t arity = 1 + sizeof...(Args);
            static constexpr bool is_member = true;
        };

        template<class C, class R, class... Args>
        struct FunctionTraits<R (C::*)(Args...) noexcept> : FunctionTraits<R (C::*)(Args...)> {};

        template<class C, class R, class... Args>
        struct FunctionTraits<R (C::*)(Args...) const noexcept> : FunctionTraits<R (C::*)(Args...) const> {};

        // Lambda / Functor（取其非重载 `operator()`）
        template<class F>
            requires requires { &std::remove_cvref_t<F>::operator(); }
        struct FunctionTraits<F> {
        private:
            using OpTraits = FunctionTraits<decltype(&std::remove_cvref_t<F>::operator())>;
            template<class Tuple>
            struct TailTuple;
            template<class First, class... Rest>
            struct TailTuple<std::tuple<First, Rest...>> {
                using type = std::tuple<Rest...>;
            };
        public:
            using ReturnType = typename OpTraits::ReturnType;
            using ArgsTuple = typename TailTuple<typename OpTraits::ArgsTuple>::type;
            static constexpr std::size_t arity = std::tuple_size_v<ArgsTuple>;
            static constexpr bool is_member = false;
        };

        template<class F>
        concept BindableCallable =
            (!alib0::lua::LuaPushable<std::remove_cvref_t<F>>) &&
            requires { typename FunctionTraits<std::decay_t<F>>::ReturnType; };

        /// 参数读取辅助：
        /// - 非 const `T&`：绑定已注册 Usertype 的原位指针（支持 Lua 侧原位修改）
        /// - `const T&`：优先原位绑定已注册 Usertype（零拷贝），若为 Lua Table 则自动 `<meta>` 反序列化至临时槽位
        /// - `T*`：绑定已注册 Usertype 指针（`nil` 映射为 `nullptr`）
        template<class Param>
        struct ArgReader {
            using Raw = std::remove_cvref_t<Param>;
            static constexpr bool is_mut_ud_ref =
                std::is_lvalue_reference_v<Param> &&
                !std::is_const_v<std::remove_reference_t<Param>> &&
                is_reflected_struct_v<Raw>;
            static constexpr bool is_const_struct_ref =
                std::is_lvalue_reference_v<Param> &&
                std::is_const_v<std::remove_reference_t<Param>> &&
                is_reflected_struct_v<Raw>;
            static constexpr bool is_ud_ptr =
                std::is_pointer_v<Raw> && is_reflected_struct_v<std::remove_pointer_t<Raw>>;

            struct ConstRefStorage {
                const Raw* ptr { nullptr };
                std::optional<Raw> owned {};
            };

            using Storage = std::conditional_t<
                is_mut_ud_ref,
                Raw*,
                std::conditional_t<
                    is_const_struct_ref,
                    ConstRefStorage,
                    Raw
                >
            >;

            static bool read(lua_State* L, int idx, Storage& slot, Reporter rep) {
                if constexpr (is_mut_ud_ref) {
                    Raw* ud = try_get_userdata<Raw>(L, idx);
                    if (!ud) {
                        rep.report(
                            ErrorLua::TypeMismatch,
                            "Argument {} expected usertype '{}', got '{}'",
                            idx,
                            alib0::reflect_type_name<Raw>(),
                            alib0::lua::lua_type_name(static_cast<alib0::lua::LuaType>(lua_type(L, idx)))
                        );
                        return false;
                    }
                    slot = ud;
                    return true;
                } else if constexpr (is_const_struct_ref) {
                    if (Raw* ud = try_get_userdata<Raw>(L, idx)) {
                        slot.ptr = ud;
                        return true;
                    }
                    if constexpr (std::default_initializable<Raw>) {
                        if (lua_type(L, idx) == LUA_TTABLE) {
                            slot.owned.emplace();
                            if (!alib0::lua::read_from_table(L, idx, *slot.owned, rep)) {
                                slot.owned.reset();
                                return false;
                            }
                            slot.ptr = &(*slot.owned);
                            return true;
                        }
                    }
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Argument {} expected usertype or table for '{}', got '{}'",
                        idx,
                        alib0::reflect_type_name<Raw>(),
                        alib0::lua::lua_type_name(static_cast<alib0::lua::LuaType>(lua_type(L, idx)))
                    );
                    return false;
                } else if constexpr (is_ud_ptr) {
                    using Pointee = std::remove_cv_t<std::remove_pointer_t<Raw>>;
                    if (lua_type(L, idx) == LUA_TNIL || lua_type(L, idx) == LUA_TNONE) {
                        slot = nullptr;
                        return true;
                    }
                    Pointee* ud = try_get_userdata<Pointee>(L, idx);
                    if (!ud) {
                        rep.report(
                            ErrorLua::TypeMismatch,
                            "Argument {} expected usertype '{}*', got '{}'",
                            idx,
                            alib0::reflect_type_name<Pointee>(),
                            alib0::lua::lua_type_name(static_cast<alib0::lua::LuaType>(lua_type(L, idx)))
                        );
                        return false;
                    }
                    slot = ud;
                    return true;
                } else {
                    return alib0::lua::read_value(L, idx, slot, rep);
                }
            }

            static decltype(auto) forward_arg(Storage& slot) {
                if constexpr (is_mut_ud_ref) {
                    return static_cast<Param>(*slot);
                } else if constexpr (is_const_struct_ref) {
                    return static_cast<Param>(*slot.ptr);
                } else if constexpr (is_ud_ptr) {
                    return slot;
                } else if constexpr (std::is_rvalue_reference_v<Param>) {
                    return std::move(slot);
                } else {
                    return static_cast<Param>(slot);
                }
            }
        };

        template<class Callable>
        struct CallableBox {
            Callable fn;

            static int gc(lua_State* L) noexcept {
                auto* box = static_cast<CallableBox*>(lua_touserdata(L, 1));
                if (box) {
                    box->~CallableBox();
                }
                return 0;
            }
        };

        template<class Callable, class ArgsTuple, std::size_t... Is>
        inline int invoke_callable_impl(
            lua_State* L,
            Callable& fn,
            std::index_sequence<Is...>
        ) {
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
                    if (!ArgReader<Param>::read(L, static_cast<int>(I) + 1, std::get<I>(storages), rep)) {
                        ok = false;
                    }
                };
                (decode_one(std::integral_constant<std::size_t, Is>{}), ...);
            }

            if (!ok) {
                std::string msg = "Lua->C++ argument error";
                if (!err.empty()) {
                    msg.assign(err.records.front().message);
                }
                push_string_view(L, msg);
                return -1; // 由外层调用 lua_error，确保局部 RAII 对象已析构
            }

            using Ret = typename FunctionTraits<Callable>::ReturnType;
            try {
                if constexpr (std::same_as<Ret, void>) {
                    std::invoke(
                        fn,
                        ArgReader<std::tuple_element_t<Is, ArgsTuple>>::forward_arg(std::get<Is>(storages))...
                    );
                    return 0;
                } else {
                    decltype(auto) res = std::invoke(
                        fn,
                        ArgReader<std::tuple_element_t<Is, ArgsTuple>>::forward_arg(std::get<Is>(storages))...
                    );
                    const int pushed = alib0::lua::push_value(L, res, rep);
                    if (err.has_error()) {
                        lua_pop(L, pushed);
                        push_string_view(L, err.records.front().message);
                        return -1;
                    }
                    return pushed;
                }
            } catch (const std::exception& ex) {
                push_string_view(L, ex.what() ? std::string_view(ex.what()) : std::string_view("C++ std::exception"));
                return -1;
            } catch (...) {
                push_string_view(L, "Unknown C++ exception thrown inside Lua callback");
                return -1;
            }
        }

        template<class Callable>
        inline int callable_trampoline(lua_State* L) {
            auto* box = static_cast<CallableBox<Callable>*>(lua_touserdata(L, lua_upvalueindex(1)));
            if (!box) {
                return luaL_error(L, "Corrupted C++ callable upvalue");
            }
            using Traits = FunctionTraits<Callable>;
            const int nret = invoke_callable_impl<Callable, typename Traits::ArgsTuple>(
                L,
                box->fn,
                std::make_index_sequence<Traits::arity>{}
            );
            if (nret < 0) {
                return lua_error(L);
            }
            return nret;
        }

        /// 将任意 C++ 函数、成员函数指针或捕获 Lambda 包装为带自动 `__gc` 的 Lua C Closure 并压栈
        template<class F>
        inline void push_callable(lua_State* L, F&& fn) {
            using Decayed = std::decay_t<F>;
            void* mem = new_userdata(L, sizeof(CallableBox<Decayed>));
            ::new (mem) CallableBox<Decayed>{ std::forward<F>(fn) };

            if constexpr (!std::is_trivially_destructible_v<Decayed>) {
                static constexpr char kGcTag = 0;
                if (get_or_create_metatable(L, &kGcTag)) {
                    lua_pushcfunction(L, &CallableBox<Decayed>::gc);
                    lua_setfield(L, -2, "__gc");
                }
                lua_setmetatable(L, -2);
            }
            lua_pushcclosure(L, &callable_trampoline<Decayed>, 1);
        }

    } // namespace internal::lua

    namespace lua {

        // ==================== 4. Function 安全调用句柄 ====================

        /// Lua 函数句柄（对标 Sol2 `sol::protected_function`，错误走 `alib0::Reporter`）
        class Function : public Ref {
        public:
            using Ref::Ref;

            explicit Function(Ref r) noexcept : Ref(std::move(r)) {}

            [[nodiscard]] static Function from_stack(lua_State* L, int idx) {
                if (!L || lua_type(L, idx) != LUA_TFUNCTION) {
                    return {};
                }
                return Function(Ref::from_stack(L, idx));
            }

            /// 调用 Lua 函数并将错误上报至 `rep`：
            /// - `Ret = void` 时返回 `bool`
            /// - `Ret = std::tuple<Ts...>` 时自动解包多返回值并返回 `std::optional<std::tuple<Ts...>>`
            /// - 其余类型返回 `std::optional<Ret>`
            template<class Ret = void, class... Args>
            [[nodiscard]] auto call(Reporter rep, Args&&... args) const {
                auto fail = [&]() {
                    if constexpr (std::same_as<Ret, void>) {
                        return false;
                    } else {
                        return std::optional<Ret>{};
                    }
                };

                if (!valid()) {
                    rep.report(ErrorLua::InvalidArgument, "Attempted to call invalid Lua Function");
                    return fail();
                }

                StackGuard guard(L_);
                lua_pushcfunction(L_, &alib0::internal::lua::traceback_msgh);
                const int msgh_idx = lua_gettop(L_);

                push();
                if (lua_type(L_, -1) != LUA_TFUNCTION) {
                    rep.report(ErrorLua::InvalidArgument, "Attempted to call non-function Lua handle");
                    return fail();
                }

                int total_args = 0;
                ((total_args += push_value(L_, std::forward<Args>(args), rep)), ...);

                constexpr int nresults = []() constexpr -> int {
                    if constexpr (std::same_as<Ret, void>) {
                        return 0;
                    } else if constexpr (alib0::internal::lua::is_std_tuple<std::remove_cvref_t<Ret>>::value) {
                        return static_cast<int>(std::tuple_size_v<std::remove_cvref_t<Ret>>);
                    } else {
                        return 1;
                    }
                }();

                const int status = lua_pcall(L_, total_args, nresults, msgh_idx);
                if (status != LUA_OK) {
                    const auto msg = alib0::internal::lua::to_string_view(L_, -1);
                    rep.report(
                        alib0::internal::lua::status_to_error(status, false),
                        "Lua function call failed: {}",
                        msg.empty() ? "<non-string error>" : msg
                    );
                    return fail();
                }

                if constexpr (std::same_as<Ret, void>) {
                    return true;
                } else {
                    Ret out {};
                    if (!read_value(L_, msgh_idx + 1, out, rep)) {
                        return std::optional<Ret>{};
                    }
                    return std::optional<Ret>(std::move(out));
                }
            }

            template<class Ret = void, class... Args>
            [[nodiscard]] auto operator()(Args&&... args) const {
                return call<Ret>(Reporter::silent(), std::forward<Args>(args)...);
            }
        };

        // ==================== 5. Table 与链式代理 TableProxy ====================

        class Table;

        /// 表索引代理（参考 Sol2 `sol::table_proxy`，支持 `tbl["a"]["b"] = 1` 与 `.get<T>(rep)`）
        template<class KeyT>
        class TableProxy {
        public:
            TableProxy(const Table* owner, KeyT key) noexcept
                : owner_(owner), key_(std::move(key)) {}

            template<class V>
            TableProxy& operator=(V&& value);

            template<class Fn>
                requires alib0::internal::lua::BindableCallable<Fn>
            void set_function(Fn&& fn);

            template<class T>
            [[nodiscard]] bool read_into(T& out, Reporter rep = Reporter::silent()) const;

            template<class T>
            [[nodiscard]] std::optional<T> get(Reporter rep = Reporter::silent()) const {
                T out {};
                if (!read_into(out, rep)) {
                    return std::nullopt;
                }
                return out;
            }

            template<class T>
            [[nodiscard]] T get_or(T fallback) const {
                T out {};
                if (read_into(out, Reporter::silent())) {
                    return out;
                }
                return fallback;
            }

            [[nodiscard]] Object to_object() const;
            [[nodiscard]] bool valid() const noexcept;

        private:
            const Table* owner_ { nullptr };
            KeyT key_;
        };

        /// Lua 表句柄（支持泛型读写、函数绑定、反射枚举/类型注册与安全遍历）
        class Table : public Ref {
        public:
            using Ref::Ref;

            explicit Table(Ref r) noexcept : Ref(std::move(r)) {}

            [[nodiscard]] static Table from_stack(lua_State* L, int idx) {
                if (!L || lua_type(L, idx) != LUA_TTABLE) {
                    return {};
                }
                return Table(Ref::from_stack(L, idx));
            }

            [[nodiscard]] static Table create(lua_State* L, int narr = 0, int nrec = 0) {
                if (!L) {
                    return {};
                }
                StackGuard guard(L);
                lua_createtable(L, narr, nrec);
                return Table(L, luaL_ref(L, LUA_REGISTRYINDEX));
            }

            [[nodiscard]] std::size_t size() const noexcept {
                if (!valid()) {
                    return 0;
                }
                StackGuard guard(L_);
                push();
                return alib0::internal::lua::raw_len(L_, -1);
            }

            template<class K, class V>
            void set(K&& key, V&& value, Reporter rep = Reporter::silent()) const {
                if (!valid()) {
                    rep.report(ErrorLua::InvalidArgument, "Attempted to write to invalid Lua Table");
                    return;
                }
                StackGuard guard(L_);
                push();
                push_value(L_, std::forward<K>(key), rep);
                if constexpr (alib0::internal::lua::BindableCallable<V>) {
                    alib0::internal::lua::push_callable(L_, std::forward<V>(value));
                } else {
                    const int pushed = push_value(L_, std::forward<V>(value), rep);
                    if (pushed == 0) {
                        lua_pushnil(L_);
                    } else if (pushed > 1) {
                        lua_pop(L_, pushed - 1);
                    }
                }
                lua_settable(L_, -3);
            }

            template<class K, class Fn>
            void set_function(K&& key, Fn&& fn, Reporter rep = Reporter::silent()) const {
                if (!valid()) {
                    rep.report(ErrorLua::InvalidArgument, "Attempted to bind function on invalid Lua Table");
                    return;
                }
                StackGuard guard(L_);
                push();
                push_value(L_, std::forward<K>(key), rep);
                alib0::internal::lua::push_callable(L_, std::forward<Fn>(fn));
                lua_settable(L_, -3);
            }

            template<class T, class K>
            [[nodiscard]] bool read_into(K&& key, T& out, Reporter rep = Reporter::silent()) const {
                if (!valid()) {
                    rep.report(ErrorLua::InvalidArgument, "Attempted to read from invalid Lua Table");
                    return false;
                }
                StackGuard guard(L_);
                push();
                push_value(L_, std::forward<K>(key), rep);
                lua_gettable(L_, -2);
                return read_value(L_, -1, out, rep);
            }

            template<class T, class K>
            [[nodiscard]] std::optional<T> get(K&& key, Reporter rep = Reporter::silent()) const {
                T out {};
                if (!read_into(std::forward<K>(key), out, rep)) {
                    return std::nullopt;
                }
                return out;
            }

            template<class T, class K>
            [[nodiscard]] T get_or(K&& key, T fallback) const {
                T out {};
                if (read_into(std::forward<K>(key), out, Reporter::silent())) {
                    return out;
                }
                return fallback;
            }

            template<class K>
            [[nodiscard]] auto operator[](K&& key) const {
                using StoredK = std::conditional_t<
                    std::is_array_v<std::remove_cvref_t<K>> ||
                        std::same_as<std::decay_t<K>, const char*>,
                    std::string_view,
                    std::decay_t<K>
                >;
                return TableProxy<StoredK>(this, StoredK(std::forward<K>(key)));
            }

            template<class K>
            [[nodiscard]] Table create_subtable(K&& key, int narr = 0, int nrec = 0) const {
                Table sub = Table::create(L_, narr, nrec);
                set(std::forward<K>(key), sub);
                return sub;
            }

            /// 调用表中的具名函数
            template<class Ret = void, class... Args>
            [[nodiscard]] auto call(std::string_view fn_name, Reporter rep, Args&&... args) const {
                auto fn = get<Function>(fn_name, rep);
                if (!fn.has_value()) {
                    if constexpr (std::same_as<Ret, void>) {
                        return false;
                    } else {
                        return std::optional<Ret>{};
                    }
                }
                return fn->template call<Ret>(rep, std::forward<Args>(args)...);
            }

            /// 一行静态反射注册任意 C++26 枚举到当前表
            template<ReflectedEnum E>
            Table register_enum(
                std::string_view name = alib0::internal::lua::default_type_name<std::remove_cvref_t<E>>()
            ) const {
                using EnumT = std::remove_cvref_t<E>;
                Table enum_tbl = Table::create(L_);
                template for (
                    constexpr auto e :
                    std::define_static_array([]() consteval {
                        try {
                            return std::meta::enumerators_of(^^EnumT);
                        } catch (const std::meta::exception&) {
                            return std::vector<std::meta::info>{};
                        }
                    }())
                ) {
                    constexpr std::string_view ename = std::meta::identifier_of(e);
                    enum_tbl.set(ename, [:e:]);
                }
                set(name, enum_tbl);
                return enum_tbl;
            }

            /// 一行静态反射注册任意 C++26 结构体/类为 Usertype（实现位于 `usertype.h`）
            template<class T, class... Ctors, class Customizer = std::nullptr_t>
            void register_type(
                std::string_view name = alib0::internal::lua::default_type_name<T>(),
                Customizer&& customizer = nullptr
            ) {
                register_type_into<T, Ctors...>(*this, name, std::forward<Customizer>(customizer));
            }

            /// 安全遍历当前表所有键值对（非递归）
            template<class Fn>
            void for_each(Fn&& visitor) const {
                if (!valid()) {
                    return;
                }
                StackGuard guard(L_);
                push();
                const int tbl_idx = lua_gettop(L_);
                lua_pushnil(L_);
                while (lua_next(L_, tbl_idx) != 0) {
                    Object k = Object::from_stack(L_, -2);
                    Object v = Object::from_stack(L_, -1);
                    lua_pop(L_, 1);
                    if constexpr (std::same_as<std::invoke_result_t<Fn, Object, Object>, bool>) {
                        if (!visitor(std::move(k), std::move(v))) {
                            break;
                        }
                    } else {
                        visitor(std::move(k), std::move(v));
                    }
                }
            }
        };

        // ==================== TableProxy 成员实现 ====================

        template<class KeyT>
        template<class V>
        inline TableProxy<KeyT>& TableProxy<KeyT>::operator=(V&& value) {
            if (owner_) {
                owner_->set(key_, std::forward<V>(value));
            }
            return *this;
        }

        template<class KeyT>
        template<class Fn>
            requires alib0::internal::lua::BindableCallable<Fn>
        inline void TableProxy<KeyT>::set_function(Fn&& fn) {
            if (owner_) {
                owner_->set_function(key_, std::forward<Fn>(fn));
            }
        }

        template<class KeyT>
        template<class T>
        inline bool TableProxy<KeyT>::read_into(T& out, Reporter rep) const {
            if (!owner_) {
                rep.report(ErrorLua::InvalidArgument, "Null TableProxy");
                return false;
            }
            return owner_->read_into(key_, out, rep);
        }

        template<class KeyT>
        inline Object TableProxy<KeyT>::to_object() const {
            return get<Object>().value_or(Object{});
        }

        template<class KeyT>
        inline bool TableProxy<KeyT>::valid() const noexcept {
            return owner_ && owner_->valid() && !to_object().is_nil();
        }

        // ==================== 6. 句柄类型的 Codec 特化 ====================

        template<>
        struct Codec<Ref> {
            static int push(lua_State* L, const Ref& val, Reporter, std::size_t) {
                if (val.valid() && val.lua_state() == L) {
                    val.push();
                } else {
                    lua_pushnil(L);
                }
                return 1;
            }
            static bool read(lua_State* L, int idx, Ref& out, Reporter, std::size_t) {
                out = Ref::from_stack(L, idx);
                return true;
            }
        };

        template<>
        struct Codec<Object> {
            static int push(lua_State* L, const Object& val, Reporter, std::size_t) {
                if (val.valid() && val.lua_state() == L) {
                    val.push();
                } else {
                    lua_pushnil(L);
                }
                return 1;
            }
            static bool read(lua_State* L, int idx, Object& out, Reporter, std::size_t) {
                out = Object::from_stack(L, idx);
                return true;
            }
        };

        template<>
        struct Codec<Table> {
            static int push(lua_State* L, const Table& val, Reporter, std::size_t) {
                if (val.valid() && val.lua_state() == L) {
                    val.push();
                } else {
                    lua_pushnil(L);
                }
                return 1;
            }
            static bool read(lua_State* L, int idx, Table& out, Reporter rep, std::size_t) {
                if (lua_type(L, idx) != LUA_TTABLE) {
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Expected Lua table, got '{}'",
                        lua_type_name(static_cast<LuaType>(lua_type(L, idx)))
                    );
                    return false;
                }
                out = Table::from_stack(L, idx);
                return true;
            }
        };

        template<>
        struct Codec<Function> {
            static int push(lua_State* L, const Function& val, Reporter, std::size_t) {
                if (val.valid() && val.lua_state() == L) {
                    val.push();
                } else {
                    lua_pushnil(L);
                }
                return 1;
            }
            static bool read(lua_State* L, int idx, Function& out, Reporter rep, std::size_t) {
                if (lua_type(L, idx) != LUA_TFUNCTION) {
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Expected Lua function, got '{}'",
                        lua_type_name(static_cast<LuaType>(lua_type(L, idx)))
                    );
                    return false;
                }
                out = Function::from_stack(L, idx);
                return true;
            }
        };

    } // namespace lua

} // namespace alib0

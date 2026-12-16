#pragma once

/// @file alib0/lua/state.h
/// @brief `StateView`（非拥有轻量视图）与 `State`（RAII 虚拟机句柄）。
///
/// 设计参考：
/// - `State` / `StateView` 双层设计、`open_libraries(Lib...)` 以及全局快捷读写接口参考了
///   Sol2 (v3, https://github.com/ThePhD/sol2) 的 `sol::state` / `sol::state_view`；
/// - 结合 C++26 `<meta>` 与 `alib0/error.h`，实现极简零样板绑定与统一 `Reporter` 错误链路。

#include <alib0/lua/context.h>

#include <optional>
#include <string_view>
#include <utility>

namespace alib0 {

    namespace lua {

        /// 非拥有 Lua VM 视图（对标 Sol2 `sol::state_view`）
        class StateView {
        public:
            constexpr StateView() noexcept = default;
            constexpr explicit StateView(lua_State* L) noexcept : L_(L) {}

            [[nodiscard]] constexpr bool valid() const noexcept { return L_ != nullptr; }
            [[nodiscard]] constexpr explicit operator bool() const noexcept { return valid(); }
            [[nodiscard]] constexpr lua_State* lua_state() const noexcept { return L_; }

            // ==================== Sol2 风格标准库按需加载 ====================

            void open_libraries(Lib mask) const {
                if (!L_) {
                    return;
                }
                StackGuard guard(L_);
                alib0::internal::lua::open_libraries_mask(L_, mask);
            }

            template<class... Libs>
                requires (sizeof...(Libs) > 1 && (std::same_as<Libs, Lib> && ...))
            void open_libraries(Libs... libs) const {
                const Lib mask = (Lib::None | ... | libs);
                open_libraries(mask);
            }

            // ==================== 表与执行上下文构造 ====================

            [[nodiscard]] Table globals() const {
                if (!L_) {
                    return {};
                }
                StackGuard guard(L_);
#if LUA_VERSION_NUM >= 502
                lua_pushglobaltable(L_);
#else
                lua_pushvalue(L_, LUA_GLOBALSINDEX);
#endif
                return Table(L_, luaL_ref(L_, LUA_REGISTRYINDEX));
            }

            [[nodiscard]] Table create_table(int narr = 0, int nrec = 0) const {
                return Table::create(L_, narr, nrec);
            }

            [[nodiscard]] ExecutionContext create_context(EnvMode mode = EnvMode::InheritGlobal) const {
                return ExecutionContext::create(L_, mode);
            }

            [[nodiscard]] ExecutionContext create_context(const Table& fallback_parent) const {
                return ExecutionContext::create_derived(fallback_parent);
            }

            // ==================== 全局变量读写与函数/类型/枚举注册 ====================

            template<class K, class V>
            void set(K&& key, V&& value, Reporter rep = Reporter::silent()) const {
                globals().set(std::forward<K>(key), std::forward<V>(value), rep);
            }

            template<class K, class Fn>
            void set_function(K&& key, Fn&& fn, Reporter rep = Reporter::silent()) const {
                globals().set_function(std::forward<K>(key), std::forward<Fn>(fn), rep);
            }

            template<class T, class K>
            [[nodiscard]] bool read_into(K&& key, T& out, Reporter rep = Reporter::silent()) const {
                return globals().read_into(std::forward<K>(key), out, rep);
            }

            template<class T, class K>
            [[nodiscard]] std::optional<T> get(K&& key, Reporter rep = Reporter::silent()) const {
                return globals().get<T>(std::forward<K>(key), rep);
            }

            template<class T, class K>
            [[nodiscard]] T get_or(K&& key, T fallback) const {
                return globals().get_or<T>(std::forward<K>(key), std::move(fallback));
            }

            template<ReflectedEnum E>
            Table register_enum(
                std::string_view name = alib0::internal::lua::default_type_name<std::remove_cvref_t<E>>()
            ) const {
                return globals().register_enum<E>(name);
            }

            template<class T, class... Ctors, class Customizer = std::nullptr_t>
            void register_type(
                std::string_view name = alib0::internal::lua::default_type_name<T>(),
                Customizer&& customizer = nullptr
            ) const {
                Table g = globals();
                g.template register_type<T, Ctors...>(name, std::forward<Customizer>(customizer));
            }

            // ==================== 全局脚本编译、执行与函数调用 ====================

            [[nodiscard]] std::optional<Function> load(
                std::string_view code,
                std::string_view chunk_name = "<chunk>",
                Reporter rep = Reporter::silent()
            ) const {
                if (!L_) {
                    rep.report(ErrorLua::InvalidArgument, "StateView::load called on null lua_State");
                    return std::nullopt;
                }
                StackGuard guard(L_);
                const int status = alib0::internal::lua::load_buffer(L_, code, chunk_name);
                if (status != LUA_OK) {
                    const auto msg = alib0::internal::lua::to_string_view(L_, -1);
                    rep.report(
                        alib0::internal::lua::status_to_error(status, true),
                        "Lua chunk compile error ({}): {}",
                        chunk_name,
                        msg.empty() ? "<non-string error>" : msg
                    );
                    return std::nullopt;
                }
                return Function::from_stack(L_, -1);
            }

            template<class Ret = Object>
            [[nodiscard]] auto exec(
                std::string_view code,
                std::string_view chunk_name = "<string>",
                Reporter rep = Reporter::silent()
            ) const {
                auto fn = load(code, chunk_name, rep);
                if (!fn.has_value()) {
                    if constexpr (std::same_as<Ret, void>) {
                        return false;
                    } else {
                        return std::optional<Ret>{};
                    }
                }
                return fn->template call<Ret>(rep);
            }

            template<class Ret = Object>
            [[nodiscard]] auto exec_io(
                alib0::IOContext& io,
                std::string_view chunk_name = "<io>",
                Reporter rep = Reporter::silent()
            ) const {
                auto bytes = io.get(rep);
                if (!bytes.has_value()) {
                    rep.report(ErrorLua::LoadFailed, "Failed to read Lua script from IOContext ({})", chunk_name);
                    if constexpr (std::same_as<Ret, void>) {
                        return false;
                    } else {
                        return std::optional<Ret>{};
                    }
                }
                const std::string_view code(
                    reinterpret_cast<const char*>(bytes->data()),
                    bytes->size()
                );
                return exec<Ret>(code, chunk_name, rep);
            }

            template<class Ret = Object>
            [[nodiscard]] auto exec_io(
                alib0::IOContext&& io,
                std::string_view chunk_name = "<io>",
                Reporter rep = Reporter::silent()
            ) const {
                return exec_io<Ret>(io, chunk_name, rep);
            }

            template<class Ret = void, class... Args>
            [[nodiscard]] auto call(std::string_view fn_name, Reporter rep, Args&&... args) const {
                return globals().call<Ret>(fn_name, rep, std::forward<Args>(args)...);
            }

            // ==================== 便捷结构体 / Data 互转入口 ====================

            template<ReflectedStruct T>
            [[nodiscard]] Table to_table(const T& obj, Reporter rep = Reporter::silent()) const {
                if (!L_) {
                    return {};
                }
                StackGuard guard(L_);
                push_as_table(L_, obj, rep);
                return Table::from_stack(L_, -1);
            }

            template<ReflectedStruct T>
            [[nodiscard]] bool from_table(
                const Table& tbl,
                T& out,
                Reporter rep = Reporter::silent()
            ) const {
                if (!L_ || !tbl.valid()) {
                    rep.report(ErrorLua::InvalidArgument, "Invalid table in StateView::from_table");
                    return false;
                }
                StackGuard guard(L_);
                tbl.push();
                return read_from_table(L_, -1, out, rep);
            }

            [[nodiscard]] Object data_to_lua(
                const alib0::Data& d,
                Reporter rep = Reporter::silent(),
                std::size_t max_depth = lua_default_max_depth
            ) const {
                if (!L_) {
                    return {};
                }
                StackGuard guard(L_);
                push_data(L_, d, rep, max_depth);
                return Object::from_stack(L_, -1);
            }

            [[nodiscard]] bool lua_to_data(
                const Object& obj,
                alib0::Data& out,
                Reporter rep = Reporter::silent(),
                std::size_t max_depth = lua_default_max_depth
            ) const {
                if (!L_) {
                    rep.report(ErrorLua::InvalidArgument, "Null lua_State in StateView::lua_to_data");
                    return false;
                }
                StackGuard guard(L_);
                obj.push();
                return read_data(L_, -1, out, rep, max_depth);
            }

            void collect_garbage() const {
                if (L_) {
                    lua_gc(L_, LUA_GCCOLLECT, 0);
                }
            }

        protected:
            lua_State* L_ { nullptr };
        };

        /// 拥有生命周期的 Lua 虚拟机句柄（Move-only，析构自动 `lua_close`）
        class State : public StateView {
        public:
            State() : StateView(luaL_newstate()) {}

            explicit State(Lib libs) : StateView(luaL_newstate()) {
                if (L_) {
                    open_libraries(libs);
                }
            }

            State(const State&) = delete;
            State& operator=(const State&) = delete;

            State(State&& other) noexcept : StateView(other.L_) {
                other.L_ = nullptr;
            }

            State& operator=(State&& other) noexcept {
                if (this == &other) {
                    return *this;
                }
                close();
                L_ = other.L_;
                other.L_ = nullptr;
                return *this;
            }

            ~State() noexcept {
                close();
            }

            void close() noexcept {
                if (L_) {
                    lua_close(L_);
                    L_ = nullptr;
                }
            }
        };

    } // namespace lua

} // namespace alib0

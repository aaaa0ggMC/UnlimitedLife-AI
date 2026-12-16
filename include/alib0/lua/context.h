#pragma once

/// @file alib0/lua/context.h
/// @brief Sol2 (v3) 风格的 `ExecutionContext`（受控脚本隔离环境与执行上下文）。
///
/// 设计参考：
/// - 环境继承（`__index` fallback）、隔离沙箱与 chunk 环境绑定机制参考了
///   Sol2 (v3, https://github.com/ThePhD/sol2) 的 `sol::environment`；
/// - 底层兼容 Lua 5.4（`_ENV` upvalue 1）与 LuaJIT 2.1（`lua_setfenv`），
///   并无缝接入 `alib0::IOContext` 与 `alib0::Reporter`。

#include <alib0/io.h>
#include <alib0/lua/usertype.h>

#include <optional>
#include <string_view>
#include <utility>

namespace alib0 {

    namespace lua {

        /// `ExecutionContext` 的父环境继承策略
        enum class EnvMode : std::uint8_t {
            /// 完全隔离沙箱：无 `__index` 回退，脚本仅能访问显式注入本上下文的符号
            Isolated = 0,
            /// 继承全局 `_G`：可读全局标准库与全局符号，但脚本的全局写入仅落在本上下文，不污染 `_G`
            InheritGlobal = 1
        };

        /// Lua 执行上下文（对标 Sol2 `sol::environment`，继承自 `Table`）
        class ExecutionContext : public Table {
        public:
            using Table::Table;

            explicit ExecutionContext(Table tbl) noexcept : Table(std::move(tbl)) {}

            /// 创建新的执行上下文（`Isolated` 纯沙箱，或 `InheritGlobal` 只读继承 `_G`）
            [[nodiscard]] static ExecutionContext create(
                lua_State* L,
                EnvMode mode = EnvMode::InheritGlobal
            ) {
                if (!L) {
                    return {};
                }
                StackGuard guard(L);
                lua_newtable(L); // env
                if (mode == EnvMode::InheritGlobal) {
                    lua_newtable(L); // mt
#if LUA_VERSION_NUM >= 502
                    lua_pushglobaltable(L);
#else
                    lua_pushvalue(L, LUA_GLOBALSINDEX);
#endif
                    lua_setfield(L, -2, "__index");
                    lua_setmetatable(L, -2);
                }
                return ExecutionContext(Table(L, luaL_ref(L, LUA_REGISTRYINDEX)));
            }

            /// 基于父 `Table` / `ExecutionContext` 派生子执行上下文（`__index = parent`）
            [[nodiscard]] static ExecutionContext create_derived(const Table& parent) {
                lua_State* L = parent.lua_state();
                if (!L || !parent.valid()) {
                    return {};
                }
                StackGuard guard(L);
                lua_newtable(L); // env
                lua_newtable(L); // mt
                parent.push();
                lua_setfield(L, -2, "__index");
                lua_setmetatable(L, -2);
                return ExecutionContext(Table(L, luaL_ref(L, LUA_REGISTRYINDEX)));
            }

            /// 编译脚本文本并将本 `ExecutionContext` 绑定为其 `_ENV` / `fenv`，返回可执行 `Function`
            [[nodiscard]] std::optional<Function> load(
                std::string_view code,
                std::string_view chunk_name = "<chunk>",
                Reporter rep = Reporter::silent()
            ) const {
                if (!valid()) {
                    rep.report(ErrorLua::InvalidArgument, "ExecutionContext::load called on invalid context");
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
                // 栈顶为已编译 chunk 函数
                const int chunk_idx = lua_gettop(L_);
                push(); // 压入 env 表
                const int env_idx = lua_gettop(L_);
                if (!alib0::internal::lua::set_chunk_env(L_, chunk_idx, env_idx)) {
                    rep.report(ErrorLua::RuntimeError, "Failed to bind ExecutionContext environment ({})", chunk_name);
                    return std::nullopt;
                }
                lua_pop(L_, 1); // 弹出 env 表，栈顶回到 chunk
                return Function::from_stack(L_, chunk_idx);
            }

            /// 在当前 `ExecutionContext` 中编译并立即执行脚本文本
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

            /// 通过 `alib0::IOContext` 读取脚本并在当前 `ExecutionContext` 中执行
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
        };

        template<>
        struct Codec<ExecutionContext> {
            static int push(lua_State* L, const ExecutionContext& val, Reporter, std::size_t) {
                if (val.valid() && val.lua_state() == L) {
                    val.push();
                } else {
                    lua_pushnil(L);
                }
                return 1;
            }
            static bool read(lua_State* L, int idx, ExecutionContext& out, Reporter rep, std::size_t) {
                if (lua_type(L, idx) != LUA_TTABLE) {
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Expected Lua table for ExecutionContext, got '{}'",
                        lua_type_name(static_cast<LuaType>(lua_type(L, idx)))
                    );
                    return false;
                }
                out = ExecutionContext(Table::from_stack(L, idx));
                return true;
            }
        };

    } // namespace lua

} // namespace alib0

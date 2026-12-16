#pragma once

/// @file alib0/lua/compat.h
/// @brief Lua 5.4 / LuaJIT 2.1 C API 统一兼容层、错误码与标准库位掩码。
///
/// 设计参考：
/// - `Lib` 枚举按需加载标准库机制与 `ExecutionContext` 跨版本环境绑定机制参考了
///   Sol2 (v3, https://github.com/ThePhD/sol2) 的 `sol::lib` 与 `sol::environment` 设计；
/// - 本库完全基于原生 Lua C API 与 C++26 `<meta>` 静态反射独立实现，零 Sol2 依赖，
///   全链路错误通过 `alib0/error.h`（`alib0::Reporter` / `alib0::ErrorLua`）传递。

#include <alib0/error.h>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>

namespace alib0 {

    /// Lua 模块错误码（以 ErrorXX 命名便于补全，码段 13xxx）
    enum class ErrorLua : std::int64_t {
        Ok = 0,
        LoadFailed = 13001,
        ScriptError = 13002,
        RuntimeError = 13003,
        TypeMismatch = 13004,
        InvalidArgument = 13005,
        MemoryError = 13006,
        MissingField = 13007,
        DepthExceeded = 13008,
        ReadonlyField = 13009
    };

    namespace lua {

        // ==================== 运行时后端编译期探测（无缝兼顾 Lua 5.4 与 LuaJIT） ====================

#if defined(LUAJIT_VERSION) || defined(LUA_JITLIBNAME) || (defined(SOL_LUAJIT) && SOL_LUAJIT)
        inline constexpr bool lua_is_luajit = true;
#else
        inline constexpr bool lua_is_luajit = false;
#endif
        inline constexpr int lua_version_num = LUA_VERSION_NUM;

        /// 嵌套表/容器读写默认最大深度（防循环引用与栈溢出）
        inline constexpr std::size_t lua_default_max_depth = 64;

        [[nodiscard]] inline constexpr std::string_view lua_backend_name() noexcept {
            if constexpr (lua_is_luajit) {
                return "luajit";
            } else if constexpr (lua_version_num >= 504) {
                return "lua5.4";
            } else if constexpr (lua_version_num >= 503) {
                return "lua5.3";
            } else if constexpr (lua_version_num >= 502) {
                return "lua5.2";
            } else {
                return "lua5.1";
            }
        }

        // ==================== C++26 反射专属注解与哨兵标签 ====================

        /// 只读字段注解：`[[=alib0::lua::readonly]]`
        struct ReadonlyTag {};
        inline constexpr ReadonlyTag readonly {};

        /// Lua `nil` 哨兵标签
        struct NilTag {};
        inline constexpr NilTag nil {};

        /// Lua 值类型枚举（与 `LUA_T*` 一一对应）
        enum class LuaType : int {
            None = LUA_TNONE,
            Nil = LUA_TNIL,
            Boolean = LUA_TBOOLEAN,
            LightUserdata = LUA_TLIGHTUSERDATA,
            Number = LUA_TNUMBER,
            String = LUA_TSTRING,
            Table = LUA_TTABLE,
            Function = LUA_TFUNCTION,
            Userdata = LUA_TUSERDATA,
            Thread = LUA_TTHREAD
        };

        [[nodiscard]] inline constexpr std::string_view lua_type_name(LuaType t) noexcept {
            switch (t) {
                case LuaType::None: return "none";
                case LuaType::Nil: return "nil";
                case LuaType::Boolean: return "boolean";
                case LuaType::LightUserdata: return "lightuserdata";
                case LuaType::Number: return "number";
                case LuaType::String: return "string";
                case LuaType::Table: return "table";
                case LuaType::Function: return "function";
                case LuaType::Userdata: return "userdata";
                case LuaType::Thread: return "thread";
            }
            return "unknown";
        }

        // ==================== Sol2 (v3) 风格标准库按需加载枚举 ====================

        /// Lua 标准库位掩码（参考 Sol2 v3 `sol::lib`，支持单选、变参或位掩码组合）
        enum class Lib : std::uint32_t {
            None      = 0u,
            Base      = 1u << 0,
            Package   = 1u << 1,
            Coroutine = 1u << 2,
            String    = 1u << 3,
            Os        = 1u << 4,
            Math      = 1u << 5,
            Table     = 1u << 6,
            Debug     = 1u << 7,
            Io        = 1u << 8,
            Utf8      = 1u << 9,   ///< Lua 5.3+ 生效，LuaJIT 下静默跳过
            Bit       = 1u << 10,  ///< LuaJIT `bit` 库，Lua 5.4 下静默跳过
            Jit       = 1u << 11,  ///< LuaJIT `jit` 库，Lua 5.4 下静默跳过
            Ffi       = 1u << 12,  ///< LuaJIT `ffi` 库，Lua 5.4 下静默跳过
            /// 沙箱安全预设（排除 Package / Os / Io / Debug / Ffi）
            Safe      = Base | Coroutine | String | Math | Table | Utf8 | Bit,
            All       = 0xFFFFFFFFu
        };

        [[nodiscard]] inline constexpr Lib operator|(Lib a, Lib b) noexcept {
            return static_cast<Lib>(static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b));
        }

        [[nodiscard]] inline constexpr Lib operator&(Lib a, Lib b) noexcept {
            return static_cast<Lib>(static_cast<std::uint32_t>(a) & static_cast<std::uint32_t>(b));
        }

        [[nodiscard]] inline constexpr bool has_lib(Lib mask, Lib flag) noexcept {
            return (static_cast<std::uint32_t>(mask) & static_cast<std::uint32_t>(flag)) != 0u;
        }

    } // namespace lua

    namespace internal::lua {

        [[nodiscard]] inline int abs_index(lua_State* L, int idx) noexcept {
#if LUA_VERSION_NUM >= 502
            return lua_absindex(L, idx);
#else
            if (idx > 0 || idx <= LUA_REGISTRYINDEX) {
                return idx;
            }
            return lua_gettop(L) + idx + 1;
#endif
        }

        [[nodiscard]] inline std::size_t raw_len(lua_State* L, int idx) noexcept {
#if LUA_VERSION_NUM >= 502
            return static_cast<std::size_t>(lua_rawlen(L, idx));
#else
            return static_cast<std::size_t>(lua_objlen(L, idx));
#endif
        }

        [[nodiscard]] inline bool is_integer(lua_State* L, int idx) noexcept {
#if LUA_VERSION_NUM >= 503
            return lua_isinteger(L, idx) != 0;
#else
            if (lua_type(L, idx) != LUA_TNUMBER) {
                return false;
            }
            const double d = static_cast<double>(lua_tonumber(L, idx));
            if (!std::isfinite(d)) {
                return false;
            }
            constexpr double kMinI64 = -9223372036854775808.0;
            constexpr double kMaxI64 = 9223372036854774784.0;
            if (d < kMinI64 || d > kMaxI64) {
                return false;
            }
            return std::trunc(d) == d;
#endif
        }

        [[nodiscard]] inline std::int64_t to_integer(lua_State* L, int idx, bool& ok) noexcept {
            if (lua_type(L, idx) != LUA_TNUMBER) {
                ok = false;
                return 0;
            }
#if LUA_VERSION_NUM >= 503
            int isnum = 0;
            const lua_Integer v = lua_tointegerx(L, idx, &isnum);
            if (isnum != 0) {
                ok = true;
                return static_cast<std::int64_t>(v);
            }
            ok = true;
            return static_cast<std::int64_t>(lua_tonumber(L, idx));
#else
            ok = true;
            return static_cast<std::int64_t>(lua_tonumber(L, idx));
#endif
        }

        [[nodiscard]] inline void* new_userdata(lua_State* L, std::size_t size) {
#if LUA_VERSION_NUM >= 504
            return lua_newuserdatauv(L, size, 0);
#else
            return lua_newuserdata(L, size);
#endif
        }

        inline void push_string_view(lua_State* L, std::string_view sv) {
            lua_pushlstring(L, sv.data() ? sv.data() : "", sv.size());
        }

        [[nodiscard]] inline std::string_view to_string_view(lua_State* L, int idx) noexcept {
            std::size_t len = 0;
            const char* ptr = lua_tolstring(L, idx, &len);
            if (!ptr) {
                return {};
            }
            return std::string_view(ptr, len);
        }

        /// 以编译期唯一地址（lightuserdata）在 Registry 中查找或创建 metatable（无 RTTI、零哈希字符串）
        inline bool get_or_create_metatable(lua_State* L, const void* key) {
            lua_pushlightuserdata(L, const_cast<void*>(key));
            lua_rawget(L, LUA_REGISTRYINDEX);
            if (!lua_isnil(L, -1)) {
                return false; // 已存在，留在栈顶
            }
            lua_pop(L, 1);
            lua_newtable(L);
            lua_pushlightuserdata(L, const_cast<void*>(key));
            lua_pushvalue(L, -2);
            lua_rawset(L, LUA_REGISTRYINDEX);
            return true; // 新建，留在栈顶
        }

        inline bool push_metatable(lua_State* L, const void* key) {
            lua_pushlightuserdata(L, const_cast<void*>(key));
            lua_rawget(L, LUA_REGISTRYINDEX);
            if (lua_istable(L, -1)) {
                return true;
            }
            lua_pop(L, 1);
            return false;
        }

        /// 跨 Lua 5.4 / LuaJIT 为已加载的 chunk 函数绑定环境表（参考 Sol2 v3 `set_environment`）
        inline bool set_chunk_env(lua_State* L, int chunk_idx, int env_idx) noexcept {
            const int abs_chunk = abs_index(L, chunk_idx);
            const int abs_env = abs_index(L, env_idx);
            lua_pushvalue(L, abs_env);
#if LUA_VERSION_NUM >= 502
            const char* upname = lua_setupvalue(L, abs_chunk, 1);
            if (!upname) {
                lua_pop(L, 1);
                return false;
            }
            return true;
#else
            return lua_setfenv(L, abs_chunk) != 0;
#endif
        }

        [[nodiscard]] inline int load_buffer(
            lua_State* L,
            std::string_view code,
            std::string_view chunk_name
        ) {
            const std::string name_str(chunk_name);
#if LUA_VERSION_NUM >= 502
            return luaL_loadbufferx(L, code.data() ? code.data() : "", code.size(), name_str.c_str(), "t");
#else
            return luaL_loadbuffer(L, code.data() ? code.data() : "", code.size(), name_str.c_str());
#endif
        }

        /// `lua_pcall` 错误处理函数：附带完整 Lua 调用栈回溯
        inline int traceback_msgh(lua_State* L) {
            const char* msg = lua_tostring(L, 1);
            if (!msg) {
                if (luaL_callmeta(L, 1, "__tostring") && lua_type(L, -1) == LUA_TSTRING) {
                    return 1;
                }
                msg = lua_pushfstring(L, "(error object is a %s value)", luaL_typename(L, 1));
            }
#if LUA_VERSION_NUM >= 502 || defined(LUA_JITLIBNAME)
            luaL_traceback(L, L, msg, 1);
#else
            lua_pushstring(L, msg);
#endif
            return 1;
        }

        /// 带调用栈回溯的安全 pcall（自动压入并清理 msgh）
        [[nodiscard]] inline int pcall_with_traceback(lua_State* L, int nargs, int nresults) {
            const int base = lua_gettop(L) - nargs;
            lua_pushcfunction(L, &traceback_msgh);
            lua_insert(L, base);
            const int status = lua_pcall(L, nargs, nresults, base);
            lua_remove(L, base);
            return status;
        }

        inline void require_lib_entry(lua_State* L, const char* name, lua_CFunction openf) {
#if LUA_VERSION_NUM >= 502
            luaL_requiref(L, name, openf, 1);
            lua_pop(L, 1);
#else
            lua_pushcfunction(L, openf);
            lua_pushstring(L, name);
            lua_call(L, 1, 0);
#endif
        }

        /// 按 `alib0::lua::Lib` 位掩码打开指定标准库（兼容 Lua 5.4 与 LuaJIT）
        inline void open_libraries_mask(lua_State* L, alib0::lua::Lib mask) {
            using alib0::lua::Lib;
            using alib0::lua::has_lib;

            if (has_lib(mask, Lib::Base)) {
#if LUA_VERSION_NUM >= 502
                require_lib_entry(L, "_G", luaopen_base);
#else
                require_lib_entry(L, "", luaopen_base);
#endif
            }
            if (has_lib(mask, Lib::Package)) {
                require_lib_entry(L, LUA_LOADLIBNAME, luaopen_package);
            }
#if LUA_VERSION_NUM >= 502
            if (has_lib(mask, Lib::Coroutine)) {
                require_lib_entry(L, LUA_COLIBNAME, luaopen_coroutine);
            }
#endif
            if (has_lib(mask, Lib::Table)) {
                require_lib_entry(L, LUA_TABLIBNAME, luaopen_table);
            }
            if (has_lib(mask, Lib::Io)) {
                require_lib_entry(L, LUA_IOLIBNAME, luaopen_io);
            }
            if (has_lib(mask, Lib::Os)) {
                require_lib_entry(L, LUA_OSLIBNAME, luaopen_os);
            }
            if (has_lib(mask, Lib::String)) {
                require_lib_entry(L, LUA_STRLIBNAME, luaopen_string);
            }
            if (has_lib(mask, Lib::Math)) {
                require_lib_entry(L, LUA_MATHLIBNAME, luaopen_math);
            }
            if (has_lib(mask, Lib::Debug)) {
                require_lib_entry(L, LUA_DBLIBNAME, luaopen_debug);
            }
#if defined(LUA_UTF8LIBNAME)
            if (has_lib(mask, Lib::Utf8)) {
                require_lib_entry(L, LUA_UTF8LIBNAME, luaopen_utf8);
            }
#endif
#if defined(LUA_BITLIBNAME)
            if (has_lib(mask, Lib::Bit)) {
                require_lib_entry(L, LUA_BITLIBNAME, luaopen_bit);
            }
#endif
#if defined(LUA_JITLIBNAME)
            if (has_lib(mask, Lib::Jit)) {
                require_lib_entry(L, LUA_JITLIBNAME, luaopen_jit);
            }
#endif
#if defined(LUA_FFILIBNAME)
            if (has_lib(mask, Lib::Ffi)) {
                require_lib_entry(L, LUA_FFILIBNAME, luaopen_ffi);
            }
#endif
        }

        /// 将 `lua_pcall` / `luaL_load*` 状态码映射到 `ErrorLua`
        [[nodiscard]] inline ErrorLua status_to_error(int status, bool is_load = false) noexcept {
            switch (status) {
                case LUA_OK: return ErrorLua::Ok;
                case LUA_ERRMEM: return ErrorLua::MemoryError;
                case LUA_ERRSYNTAX: return ErrorLua::ScriptError;
                default: return is_load ? ErrorLua::LoadFailed : ErrorLua::RuntimeError;
            }
        }

    } // namespace internal::lua

} // namespace alib0

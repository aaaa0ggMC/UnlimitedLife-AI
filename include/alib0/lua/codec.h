#pragma once

/// @file alib0/lua/codec.h
/// @brief 基于 C++26 `<meta>` 静态反射的 Lua 栈编解码器（`Codec<T>`）与 `alib0::Data` 迭代互转。
///
/// 设计参考：
/// - `Codec<T>` 扩展点模式参考了 Sol2 (v3) 的 `sol::stack::pusher` / `sol::stack::getter`；
/// - 借助 C++26 `<meta>` 静态反射，任意结构体、枚举、容器与 `std::tuple` 多返回值均可零样板自动编解码；
/// - `alib0::Data <-> Lua` 互转严格使用显式迭代栈（严禁递归），并内置嵌套深度与 Lua 栈空间保护。

#include <alib0/data/kernel.h>
#include <alib0/lua/compat.h>
#include <alib0/lua/reflect_meta.h>
#include <alib0/lua/stack.h>
#include <alib0/reflect.h>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <map>
#include <meta>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace alib0 {

    namespace lua {

        /// 可扩展编解码特化点（默认自动支持基础类型、枚举、容器、反射结构体、`Data`、`RefPtr` 与 `tuple`）
        template<class T, class Enable = void>
        struct Codec;

        /// 公开概念：支持压入 Lua 栈的类型
        template<class T>
        concept LuaPushable = requires(lua_State* L, const std::remove_cvref_t<T>& v, Reporter rep) {
            { Codec<std::remove_cvref_t<T>>::push(L, v, rep, std::size_t{0}) } -> std::convertible_to<int>;
        };

        /// 公开概念：支持从 Lua 栈读取的类型
        template<class T>
        concept LuaReadable = requires(lua_State* L, int idx, std::remove_cvref_t<T>& out, Reporter rep) {
            { Codec<std::remove_cvref_t<T>>::read(L, idx, out, rep, std::size_t{0}) } -> std::convertible_to<bool>;
        };

        /// 通用压栈入口：返回实际压入 Lua 栈的值数量（`std::tuple<Ts...>` 返回 `sizeof...(Ts)`）
        template<class T>
        inline int push_value(
            lua_State* L,
            const T& value,
            Reporter rep = Reporter::silent(),
            std::size_t depth = 0
        ) {
            return Codec<std::remove_cvref_t<T>>::push(L, value, rep, depth);
        }

        /// 通用读栈入口：将栈槽 `idx` 解码至 `out`，失败时向 `rep` 报告详细错误
        template<class T>
        [[nodiscard]] inline bool read_value(
            lua_State* L,
            int idx,
            T& out,
            Reporter rep = Reporter::silent(),
            std::size_t depth = 0
        ) {
            return Codec<std::remove_cvref_t<T>>::read(L, idx, out, rep, depth);
        }

        /// 将反射结构体显式压为 Lua Table（即使该类型已注册为 Usertype）
        template<ReflectedStruct T>
        inline int push_as_table(
            lua_State* L,
            const T& obj,
            Reporter rep = Reporter::silent(),
            std::size_t depth = 0
        );

        /// 从栈槽 `idx` 的 Lua Table 显式读取到反射结构体
        template<ReflectedStruct T>
        [[nodiscard]] inline bool read_from_table(
            lua_State* L,
            int idx,
            T& out,
            Reporter rep = Reporter::silent(),
            std::size_t depth = 0
        );

        /// 将任意深层嵌套的 `alib0::Data` 迭代压入 Lua 栈（纯显式迭代栈，严禁递归）
        inline int push_data(
            lua_State* L,
            const alib0::Data& root,
            Reporter rep = Reporter::silent(),
            std::size_t max_depth = lua_default_max_depth
        );

        /// 将栈槽 `idx` 处的 Lua 值/表迭代转换为 `alib0::Data`（纯显式迭代栈，严禁递归）
        [[nodiscard]] inline bool read_data(
            lua_State* L,
            int idx,
            alib0::Data& out,
            Reporter rep = Reporter::silent(),
            std::size_t max_depth = lua_default_max_depth
        );

    } // namespace lua

    namespace internal::lua {

        inline bool check_depth_and_stack(
            lua_State* L,
            std::size_t depth,
            int extra_slots,
            Reporter rep,
            std::size_t max_depth = alib0::lua::lua_default_max_depth
        ) {
            if (depth > max_depth) {
                rep.report(ErrorLua::DepthExceeded, "Lua nested conversion exceeded max depth ({})", max_depth);
                return false;
            }
            if (!lua_checkstack(L, extra_slots)) {
                rep.report(ErrorLua::MemoryError, "Lua stack overflow (failed to grow by {} slots)", extra_slots);
                return false;
            }
            return true;
        }

        inline void push_data_leaf(lua_State* L, const alib0::Data& d) {
            if (d.is_null()) {
                lua_pushnil(L);
                return;
            }
            if (const auto* v = d.try_value()) {
                if (v->is_bool()) {
                    lua_pushboolean(L, v->raw_bool() ? 1 : 0);
                    return;
                }
                if (v->is_int()) {
                    lua_pushinteger(L, static_cast<lua_Integer>(v->raw_int()));
                    return;
                }
                if (v->is_float()) {
                    lua_pushnumber(L, static_cast<lua_Number>(v->raw_float()));
                    return;
                }
                if (v->is_string()) {
                    push_string_view(L, v->as_string_view());
                    return;
                }
            }
            lua_pushnil(L);
        }

        [[nodiscard]] inline bool read_data_leaf(lua_State* L, int idx, alib0::Data& dst, Reporter rep) {
            const int t = lua_type(L, idx);
            if (t == LUA_TNONE || t == LUA_TNIL) {
                dst.set_null();
                return true;
            }
            if (t == LUA_TBOOLEAN) {
                dst = (lua_toboolean(L, idx) != 0);
                return true;
            }
            if (t == LUA_TNUMBER) {
                if (is_integer(L, idx)) {
                    bool ok = false;
                    const auto iv = to_integer(L, idx, ok);
                    if (ok) {
                        dst = iv;
                        return true;
                    }
                }
                dst = static_cast<double>(lua_tonumber(L, idx));
                return true;
            }
            if (t == LUA_TSTRING) {
                dst = to_string_view(L, idx);
                return true;
            }
            rep.report(
                ErrorLua::TypeMismatch,
                "Unsupported Lua type '{}' for alib0::Data conversion",
                alib0::lua::lua_type_name(static_cast<alib0::lua::LuaType>(t))
            );
            return false;
        }

    } // namespace internal::lua

    namespace lua {

        // ==================== 1. 反射结构体 <-> Lua Table ====================

        template<ReflectedStruct T>
        inline int push_as_table(
            lua_State* L,
            const T& obj,
            Reporter rep,
            std::size_t depth
        ) {
            if (!alib0::internal::lua::check_depth_and_stack(L, depth, 4, rep)) {
                lua_pushnil(L);
                return 1;
            }
            lua_newtable(L);
            const int tbl_idx = lua_gettop(L);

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
                if constexpr (std::meta::is_public(m) && !alib0::internal::lua::has_skip_serialize<m>()) {
                    constexpr std::string_view key = alib0::internal::lua::resolve_member_name<m>();
                    if constexpr (!key.empty()) {
                        alib0::internal::lua::push_string_view(L, key);
                        const int pushed = push_value(L, obj.[:m:], rep, depth + 1);
                        if (pushed == 0) {
                            lua_pushnil(L);
                        } else if (pushed > 1) {
                            lua_pop(L, pushed - 1);
                        }
                        lua_rawset(L, tbl_idx);
                    }
                }
            }
            return 1;
        }

        template<ReflectedStruct T>
        [[nodiscard]] inline bool read_from_table(
            lua_State* L,
            int idx,
            T& out,
            Reporter rep,
            std::size_t depth
        ) {
            if (!alib0::internal::lua::check_depth_and_stack(L, depth, 4, rep)) {
                return false;
            }
            const int abs_idx = alib0::internal::lua::abs_index(L, idx);
            if (lua_type(L, abs_idx) != LUA_TTABLE) {
                rep.report(
                    ErrorLua::TypeMismatch,
                    "Expected Lua table for struct '{}', got '{}'",
                    alib0::reflect_type_name<T>(),
                    lua_type_name(static_cast<LuaType>(lua_type(L, abs_idx)))
                );
                return false;
            }

            bool all_ok = true;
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
                if constexpr (std::meta::is_public(m) && !alib0::internal::lua::has_skip_deserialize<m>()) {
                    constexpr std::string_view key = alib0::internal::lua::resolve_member_name<m>();
                    if constexpr (!key.empty()) {
                        alib0::internal::lua::push_string_view(L, key);
                        lua_gettable(L, abs_idx);
                        const int field_type = lua_type(L, -1);
                        if (field_type == LUA_TNIL || field_type == LUA_TNONE) {
                            lua_pop(L, 1);
                            const bool has_def = alib0::internal::lua::apply_default_val_attr<m>(out.[:m:]);
                            if constexpr (alib0::internal::lua::has_required_attr<m>()) {
                                if (!has_def) {
                                    rep.report(
                                        ErrorLua::MissingField,
                                        "Missing required Lua table field '{}' in struct '{}'",
                                        key,
                                        alib0::reflect_type_name<T>()
                                    );
                                    all_ok = false;
                                }
                            }
                        } else {
                            if (!read_value(L, -1, out.[:m:], rep, depth + 1)) {
                                all_ok = false;
                            }
                            lua_pop(L, 1);
                        }
                    }
                }
            }
            return all_ok;
        }

        // ==================== 2. alib0::Data <-> Lua（纯显式迭代栈，严禁递归） ====================

        inline int push_data(
            lua_State* L,
            const alib0::Data& root,
            Reporter rep,
            std::size_t max_depth
        ) {
            if (!root.is_object() && !root.is_array()) {
                alib0::internal::lua::push_data_leaf(L, root);
                return 1;
            }

            if (!alib0::internal::lua::check_depth_and_stack(L, 0, 4, rep, max_depth)) {
                lua_pushnil(L);
                return 1;
            }

            struct Frame {
                const alib0::Data* node { nullptr };
                int table_idx { 0 };
                std::size_t depth { 0 };
                // 数组迭代索引或对象条目快照
                std::size_t arr_cursor { 0 };
                std::vector<std::pair<std::string_view, const alib0::Data*>> obj_entries;
                std::size_t obj_cursor { 0 };
                // 挂载回父表时的键信息（depth == 0 时忽略）
                bool parent_is_array { false };
                lua_Integer parent_arr_idx { 0 };
                std::string_view parent_key {};
            };

            auto make_frame = [&](const alib0::Data* node,
                                  int tbl_idx,
                                  std::size_t depth,
                                  bool parent_is_arr,
                                  lua_Integer p_idx,
                                  std::string_view p_key) -> Frame {
                Frame f;
                f.node = node;
                f.table_idx = tbl_idx;
                f.depth = depth;
                f.parent_is_array = parent_is_arr;
                f.parent_arr_idx = p_idx;
                f.parent_key = p_key;
                if (node->is_object()) {
                    const auto& obj = node->object();
                    f.obj_entries.reserve(obj.size());
                    for (const auto& [k, v] : obj) {
                        f.obj_entries.emplace_back(std::string_view(k), &v);
                    }
                }
                return f;
            };

            const int base_top = lua_gettop(L);
            lua_createtable(
                L,
                root.is_array() ? static_cast<int>(root.array().size()) : 0,
                root.is_object() ? static_cast<int>(root.object().size()) : 0
            );
            std::vector<Frame> stack;
            stack.push_back(make_frame(&root, lua_gettop(L), 0, false, 0, {}));

            while (!stack.empty()) {
                Frame& f = stack.back();

                if (f.node->is_array()) {
                    const auto& arr = f.node->array();
                    if (f.arr_cursor < arr.size()) {
                        const std::size_t i = f.arr_cursor++;
                        const alib0::Data& child = arr[i];
                        if (child.is_array() || child.is_object()) {
                            if (!alib0::internal::lua::check_depth_and_stack(L, f.depth + 1, 4, rep, max_depth)) {
                                lua_settop(L, base_top);
                                lua_pushnil(L);
                                return 1;
                            }
                            lua_createtable(
                                L,
                                child.is_array() ? static_cast<int>(child.array().size()) : 0,
                                child.is_object() ? static_cast<int>(child.object().size()) : 0
                            );
                            const int child_tbl_idx = lua_gettop(L);
                            const std::size_t next_depth = f.depth + 1;
                            stack.push_back(make_frame(
                                &child, child_tbl_idx, next_depth, true, static_cast<lua_Integer>(i + 1), {}
                            ));
                        } else {
                            alib0::internal::lua::push_data_leaf(L, child);
                            lua_rawseti(L, f.table_idx, static_cast<lua_Integer>(i + 1));
                        }
                        continue;
                    }
                } else if (f.node->is_object()) {
                    if (f.obj_cursor < f.obj_entries.size()) {
                        const auto [k, child] = f.obj_entries[f.obj_cursor++];
                        if (child->is_array() || child->is_object()) {
                            if (!alib0::internal::lua::check_depth_and_stack(L, f.depth + 1, 4, rep, max_depth)) {
                                lua_settop(L, base_top);
                                lua_pushnil(L);
                                return 1;
                            }
                            lua_createtable(
                                L,
                                child->is_array() ? static_cast<int>(child->array().size()) : 0,
                                child->is_object() ? static_cast<int>(child->object().size()) : 0
                            );
                            const int child_tbl_idx = lua_gettop(L);
                            const std::size_t next_depth = f.depth + 1;
                            stack.push_back(make_frame(child, child_tbl_idx, next_depth, false, 0, k));
                        } else {
                            alib0::internal::lua::push_string_view(L, k);
                            alib0::internal::lua::push_data_leaf(L, *child);
                            lua_rawset(L, f.table_idx);
                        }
                        continue;
                    }
                }

                // 当前帧完成：若非根表，则挂载回父表并弹出
                Frame done = std::move(stack.back());
                stack.pop_back();
                if (!stack.empty()) {
                    const Frame& parent = stack.back();
                    if (done.parent_is_array) {
                        lua_rawseti(L, parent.table_idx, done.parent_arr_idx);
                    } else {
                        alib0::internal::lua::push_string_view(L, done.parent_key);
                        lua_insert(L, -2); // [..., key, child_tbl]
                        lua_rawset(L, parent.table_idx);
                    }
                }
            }
            return 1;
        }

        [[nodiscard]] inline bool read_data(
            lua_State* L,
            int idx,
            alib0::Data& out,
            Reporter rep,
            std::size_t max_depth
        ) {
            const int abs_root = alib0::internal::lua::abs_index(L, idx);
            if (lua_type(L, abs_root) != LUA_TTABLE) {
                return alib0::internal::lua::read_data_leaf(L, abs_root, out, rep);
            }

            StackGuard guard(L);
            struct Frame {
                int table_ref { LUA_NOREF };
                alib0::Data* dst { nullptr };
                std::size_t depth { 0 };
            };

            std::vector<Frame> stack;
            struct StackRefCleaner {
                lua_State* L;
                std::vector<Frame>& st;
                ~StackRefCleaner() noexcept {
                    for (auto& f : st) {
                        if (f.table_ref != LUA_NOREF) {
                            luaL_unref(L, LUA_REGISTRYINDEX, f.table_ref);
                        }
                    }
                }
            } cleaner { L, stack };

            lua_pushvalue(L, abs_root);
            stack.push_back(Frame { luaL_ref(L, LUA_REGISTRYINDEX), &out, 0 });
            bool all_ok = true;

            while (!stack.empty()) {
                Frame f = stack.back();
                stack.pop_back();

                const int frame_top = lua_gettop(L);
                lua_rawgeti(L, LUA_REGISTRYINDEX, f.table_ref);
                luaL_unref(L, LUA_REGISTRYINDEX, f.table_ref);
                f.table_ref = LUA_NOREF;

                if (!alib0::internal::lua::check_depth_and_stack(L, f.depth, 6, rep, max_depth)) {
                    lua_settop(L, frame_top);
                    return false;
                }

                const int tbl_idx = lua_gettop(L);

                // 判定是否为连续 1..N 序列数组
                const std::size_t seq_len = alib0::internal::lua::raw_len(L, tbl_idx);
                std::size_t total_entries = 0;
                bool is_seq = (seq_len > 0);
                lua_pushnil(L);
                while (lua_next(L, tbl_idx) != 0) {
                    ++total_entries;
                    if (is_seq) {
                        if (!alib0::internal::lua::is_integer(L, -2)) {
                            is_seq = false;
                        } else {
                            bool ok = false;
                            const auto k = alib0::internal::lua::to_integer(L, -2, ok);
                            if (!ok || k < 1 || static_cast<std::size_t>(k) > seq_len) {
                                is_seq = false;
                            }
                        }
                    }
                    lua_pop(L, 1);
                }
                if (total_entries != seq_len) {
                    is_seq = false;
                }

                if (is_seq) {
                    auto& arr = f.dst->set_array();
                    arr.resize(seq_len);
                    for (std::size_t i = 1; i <= seq_len; ++i) {
                        lua_rawgeti(L, tbl_idx, static_cast<lua_Integer>(i));
                        if (lua_type(L, -1) == LUA_TTABLE) {
                            const int sub_ref = luaL_ref(L, LUA_REGISTRYINDEX); // 弹出子表
                            stack.push_back(Frame { sub_ref, &arr[i - 1], f.depth + 1 });
                        } else {
                            if (!alib0::internal::lua::read_data_leaf(L, -1, arr[i - 1], rep)) {
                                all_ok = false;
                            }
                            lua_pop(L, 1);
                        }
                    }
                } else {
                    auto& obj = f.dst->set_object();
                    lua_pushnil(L);
                    while (lua_next(L, tbl_idx) != 0) {
                        std::string key_str;
                        const int kt = lua_type(L, -2);
                        if (kt == LUA_TSTRING) {
                            const auto sv = alib0::internal::lua::to_string_view(L, -2);
                            key_str.assign(sv.data(), sv.size());
                        } else if (kt == LUA_TNUMBER) {
                            bool ok = false;
                            const auto iv = alib0::internal::lua::to_integer(L, -2, ok);
                            if (ok) {
                                key_str = std::to_string(iv);
                            } else {
                                lua_pop(L, 1);
                                continue;
                            }
                        } else {
                            lua_pop(L, 1);
                            continue;
                        }

                        alib0::Data& slot = obj[key_str];
                        if (lua_type(L, -1) == LUA_TTABLE) {
                            const int sub_ref = luaL_ref(L, LUA_REGISTRYINDEX); // 弹出 value，栈顶仍为 key
                            stack.push_back(Frame { sub_ref, &slot, f.depth + 1 });
                        } else {
                            if (!alib0::internal::lua::read_data_leaf(L, -1, slot, rep)) {
                                all_ok = false;
                            }
                            lua_pop(L, 1);
                        }
                    }
                }
                lua_settop(L, frame_top);
            }
            return all_ok;
        }

        // ==================== 3. Codec<T> 特化族 ====================

        /// NilTag / nullptr_t
        template<>
        struct Codec<NilTag> {
            static int push(lua_State* L, const NilTag&, Reporter, std::size_t) {
                lua_pushnil(L);
                return 1;
            }
            static bool read(lua_State* L, int idx, NilTag&, Reporter rep, std::size_t) {
                const int t = lua_type(L, idx);
                if (t == LUA_TNIL || t == LUA_TNONE) {
                    return true;
                }
                rep.report(ErrorLua::TypeMismatch, "Expected nil, got '{}'", lua_type_name(static_cast<LuaType>(t)));
                return false;
            }
        };

        template<>
        struct Codec<std::nullptr_t> {
            static int push(lua_State* L, std::nullptr_t, Reporter, std::size_t) {
                lua_pushnil(L);
                return 1;
            }
            static bool read(lua_State* L, int idx, std::nullptr_t& out, Reporter rep, std::size_t) {
                const int t = lua_type(L, idx);
                if (t == LUA_TNIL || t == LUA_TNONE) {
                    out = nullptr;
                    return true;
                }
                rep.report(ErrorLua::TypeMismatch, "Expected nil, got '{}'", lua_type_name(static_cast<LuaType>(t)));
                return false;
            }
        };

        /// bool
        template<>
        struct Codec<bool> {
            static int push(lua_State* L, bool val, Reporter, std::size_t) {
                lua_pushboolean(L, val ? 1 : 0);
                return 1;
            }
            static bool read(lua_State* L, int idx, bool& out, Reporter rep, std::size_t) {
                const int t = lua_type(L, idx);
                if (t == LUA_TBOOLEAN) {
                    out = (lua_toboolean(L, idx) != 0);
                    return true;
                }
                rep.report(ErrorLua::TypeMismatch, "Expected boolean, got '{}'", lua_type_name(static_cast<LuaType>(t)));
                return false;
            }
        };

        /// 整型（排除 bool）
        template<class T>
            requires (std::is_integral_v<T> && !std::same_as<T, bool>)
        struct Codec<T> {
            static int push(lua_State* L, T val, Reporter, std::size_t) {
                lua_pushinteger(L, static_cast<lua_Integer>(val));
                return 1;
            }
            static bool read(lua_State* L, int idx, T& out, Reporter rep, std::size_t) {
                bool ok = false;
                const auto v = alib0::internal::lua::to_integer(L, idx, ok);
                if (!ok) {
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Expected integer, got '{}'",
                        lua_type_name(static_cast<LuaType>(lua_type(L, idx)))
                    );
                    return false;
                }
                out = static_cast<T>(v);
                return true;
            }
        };

        /// 浮点型
        template<class T>
            requires std::is_floating_point_v<T>
        struct Codec<T> {
            static int push(lua_State* L, T val, Reporter, std::size_t) {
                lua_pushnumber(L, static_cast<lua_Number>(val));
                return 1;
            }
            static bool read(lua_State* L, int idx, T& out, Reporter rep, std::size_t) {
                if (lua_type(L, idx) != LUA_TNUMBER) {
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Expected number, got '{}'",
                        lua_type_name(static_cast<LuaType>(lua_type(L, idx)))
                    );
                    return false;
                }
                out = static_cast<T>(lua_tonumber(L, idx));
                return true;
            }
        };

        /// 字符串类型
        template<>
        struct Codec<std::string_view> {
            static int push(lua_State* L, std::string_view val, Reporter, std::size_t) {
                alib0::internal::lua::push_string_view(L, val);
                return 1;
            }
            static bool read(lua_State* L, int idx, std::string_view& out, Reporter rep, std::size_t) {
                if (lua_type(L, idx) != LUA_TSTRING) {
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Expected string, got '{}'",
                        lua_type_name(static_cast<LuaType>(lua_type(L, idx)))
                    );
                    return false;
                }
                out = alib0::internal::lua::to_string_view(L, idx);
                return true;
            }
        };

        template<>
        struct Codec<const char*> {
            static int push(lua_State* L, const char* val, Reporter, std::size_t) {
                if (!val) {
                    lua_pushnil(L);
                } else {
                    lua_pushstring(L, val);
                }
                return 1;
            }
            static bool read(lua_State* L, int idx, const char*& out, Reporter rep, std::size_t) {
                if (lua_type(L, idx) != LUA_TSTRING) {
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Expected string, got '{}'",
                        lua_type_name(static_cast<LuaType>(lua_type(L, idx)))
                    );
                    return false;
                }
                out = lua_tostring(L, idx);
                return true;
            }
        };

        template<std::size_t N>
        struct Codec<char[N]> {
            static int push(lua_State* L, const char (&val)[N], Reporter, std::size_t) {
                const std::size_t len = (N > 0 && val[N - 1] == '\0') ? (N - 1) : N;
                lua_pushlstring(L, val, len);
                return 1;
            }
        };

        template<>
        struct Codec<std::string> {
            static int push(lua_State* L, const std::string& val, Reporter, std::size_t) {
                alib0::internal::lua::push_string_view(L, val);
                return 1;
            }
            static bool read(lua_State* L, int idx, std::string& out, Reporter rep, std::size_t) {
                if (lua_type(L, idx) != LUA_TSTRING) {
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Expected string, got '{}'",
                        lua_type_name(static_cast<LuaType>(lua_type(L, idx)))
                    );
                    return false;
                }
                const auto sv = alib0::internal::lua::to_string_view(L, idx);
                out.assign(sv.data(), sv.size());
                return true;
            }
        };

        template<>
        struct Codec<std::pmr::string> {
            static int push(lua_State* L, const std::pmr::string& val, Reporter, std::size_t) {
                alib0::internal::lua::push_string_view(L, val);
                return 1;
            }
            static bool read(lua_State* L, int idx, std::pmr::string& out, Reporter rep, std::size_t) {
                if (lua_type(L, idx) != LUA_TSTRING) {
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Expected string, got '{}'",
                        lua_type_name(static_cast<LuaType>(lua_type(L, idx)))
                    );
                    return false;
                }
                const auto sv = alib0::internal::lua::to_string_view(L, idx);
                out.assign(sv.data(), sv.size());
                return true;
            }
        };

        /// C++26 静态反射枚举（压栈默认为整数值，兼容 `register_enum` 导出的表；读取同时接受整数与枚举名字符串）
        template<ReflectedEnum E>
        struct Codec<E> {
            static int push(lua_State* L, E val, Reporter, std::size_t) {
                lua_pushinteger(L, static_cast<lua_Integer>(static_cast<std::underlying_type_t<E>>(val)));
                return 1;
            }
            static bool read(lua_State* L, int idx, E& out, Reporter rep, std::size_t) {
                const int t = lua_type(L, idx);
                if (t == LUA_TNUMBER) {
                    bool ok = false;
                    const auto v = alib0::internal::lua::to_integer(L, idx, ok);
                    if (ok) {
                        out = static_cast<E>(v);
                        return true;
                    }
                } else if (t == LUA_TSTRING) {
                    const auto sv = alib0::internal::lua::to_string_view(L, idx);
                    bool matched = false;
                    template for (
                        constexpr auto e :
                        std::define_static_array([]() consteval {
                            try {
                                return std::meta::enumerators_of(^^E);
                            } catch (const std::meta::exception&) {
                                return std::vector<std::meta::info>{};
                            }
                        }())
                    ) {
                        if (!matched && sv == std::meta::identifier_of(e)) {
                            out = [:e:];
                            matched = true;
                        }
                    }
                    if (matched) {
                        return true;
                    }
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Unknown enum identifier '{}' for '{}'",
                        sv,
                        alib0::reflect_type_name<E>()
                    );
                    return false;
                }
                rep.report(
                    ErrorLua::TypeMismatch,
                    "Expected integer or string for enum '{}', got '{}'",
                    alib0::reflect_type_name<E>(),
                    lua_type_name(static_cast<LuaType>(t))
                );
                return false;
            }
        };

        /// std::optional<U>
        template<class U>
        struct Codec<std::optional<U>> {
            static int push(lua_State* L, const std::optional<U>& val, Reporter rep, std::size_t depth) {
                if (!val.has_value()) {
                    lua_pushnil(L);
                    return 1;
                }
                return push_value(L, *val, rep, depth);
            }
            static bool read(lua_State* L, int idx, std::optional<U>& out, Reporter rep, std::size_t depth) {
                const int t = lua_type(L, idx);
                if (t == LUA_TNONE || t == LUA_TNIL) {
                    out.reset();
                    return true;
                }
                U inner {};
                if (!read_value(L, idx, inner, rep, depth)) {
                    return false;
                }
                out = std::move(inner);
                return true;
            }
        };

        /// std::vector<U, A>
        template<class U, class A>
        struct Codec<std::vector<U, A>> {
            static int push(lua_State* L, const std::vector<U, A>& vec, Reporter rep, std::size_t depth) {
                if (!alib0::internal::lua::check_depth_and_stack(L, depth, 4, rep)) {
                    lua_pushnil(L);
                    return 1;
                }
                lua_createtable(L, static_cast<int>(vec.size()), 0);
                const int tbl_idx = lua_gettop(L);
                for (std::size_t i = 0; i < vec.size(); ++i) {
                    const int pushed = push_value(L, vec[i], rep, depth + 1);
                    if (pushed == 0) {
                        lua_pushnil(L);
                    } else if (pushed > 1) {
                        lua_pop(L, pushed - 1);
                    }
                    lua_rawseti(L, tbl_idx, static_cast<lua_Integer>(i + 1));
                }
                return 1;
            }
            static bool read(lua_State* L, int idx, std::vector<U, A>& out, Reporter rep, std::size_t depth) {
                if (!alib0::internal::lua::check_depth_and_stack(L, depth, 4, rep)) {
                    return false;
                }
                const int abs_idx = alib0::internal::lua::abs_index(L, idx);
                if (lua_type(L, abs_idx) != LUA_TTABLE) {
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Expected Lua sequence table for std::vector, got '{}'",
                        lua_type_name(static_cast<LuaType>(lua_type(L, abs_idx)))
                    );
                    return false;
                }
                const std::size_t n = alib0::internal::lua::raw_len(L, abs_idx);
                out.clear();
                out.reserve(n);
                bool all_ok = true;
                for (std::size_t i = 1; i <= n; ++i) {
                    lua_rawgeti(L, abs_idx, static_cast<lua_Integer>(i));
                    U elem {};
                    if (!read_value(L, -1, elem, rep, depth + 1)) {
                        all_ok = false;
                    }
                    lua_pop(L, 1);
                    out.push_back(std::move(elem));
                }
                return all_ok;
            }
        };

        /// std::array<U, N>
        template<class U, std::size_t N>
        struct Codec<std::array<U, N>> {
            static int push(lua_State* L, const std::array<U, N>& arr, Reporter rep, std::size_t depth) {
                if (!alib0::internal::lua::check_depth_and_stack(L, depth, 4, rep)) {
                    lua_pushnil(L);
                    return 1;
                }
                lua_createtable(L, static_cast<int>(N), 0);
                const int tbl_idx = lua_gettop(L);
                for (std::size_t i = 0; i < N; ++i) {
                    const int pushed = push_value(L, arr[i], rep, depth + 1);
                    if (pushed == 0) {
                        lua_pushnil(L);
                    } else if (pushed > 1) {
                        lua_pop(L, pushed - 1);
                    }
                    lua_rawseti(L, tbl_idx, static_cast<lua_Integer>(i + 1));
                }
                return 1;
            }
            static bool read(lua_State* L, int idx, std::array<U, N>& out, Reporter rep, std::size_t depth) {
                if (!alib0::internal::lua::check_depth_and_stack(L, depth, 4, rep)) {
                    return false;
                }
                const int abs_idx = alib0::internal::lua::abs_index(L, idx);
                if (lua_type(L, abs_idx) != LUA_TTABLE) {
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Expected Lua table for std::array, got '{}'",
                        lua_type_name(static_cast<LuaType>(lua_type(L, abs_idx)))
                    );
                    return false;
                }
                bool all_ok = true;
                for (std::size_t i = 0; i < N; ++i) {
                    lua_rawgeti(L, abs_idx, static_cast<lua_Integer>(i + 1));
                    if (!read_value(L, -1, out[i], rep, depth + 1)) {
                        all_ok = false;
                    }
                    lua_pop(L, 1);
                }
                return all_ok;
            }
        };

        /// std::map / std::unordered_map
        template<class MapT>
            requires alib0::internal::lua::is_std_map<MapT>::value
        struct Codec<MapT> {
            using KeyT = typename MapT::key_type;
            using ValT = typename MapT::mapped_type;

            static int push(lua_State* L, const MapT& m, Reporter rep, std::size_t depth) {
                if (!alib0::internal::lua::check_depth_and_stack(L, depth, 4, rep)) {
                    lua_pushnil(L);
                    return 1;
                }
                lua_createtable(L, 0, static_cast<int>(m.size()));
                const int tbl_idx = lua_gettop(L);
                for (const auto& [k, v] : m) {
                    push_value(L, k, rep, depth + 1);
                    const int pushed = push_value(L, v, rep, depth + 1);
                    if (pushed == 0) {
                        lua_pushnil(L);
                    } else if (pushed > 1) {
                        lua_pop(L, pushed - 1);
                    }
                    lua_rawset(L, tbl_idx);
                }
                return 1;
            }

            static bool read(lua_State* L, int idx, MapT& out, Reporter rep, std::size_t depth) {
                if (!alib0::internal::lua::check_depth_and_stack(L, depth, 4, rep)) {
                    return false;
                }
                const int abs_idx = alib0::internal::lua::abs_index(L, idx);
                if (lua_type(L, abs_idx) != LUA_TTABLE) {
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Expected Lua table for map, got '{}'",
                        lua_type_name(static_cast<LuaType>(lua_type(L, abs_idx)))
                    );
                    return false;
                }
                out.clear();
                bool all_ok = true;
                lua_pushnil(L);
                while (lua_next(L, abs_idx) != 0) {
                    KeyT k {};
                    ValT v {};
                    // 注意：不能对 lua_next 的 key 原地调用 lua_tostring，Codec<string> 已仅接受 LUA_TSTRING
                    if (!read_value(L, -2, k, rep, depth + 1) || !read_value(L, -1, v, rep, depth + 1)) {
                        all_ok = false;
                    } else {
                        out.emplace(std::move(k), std::move(v));
                    }
                    lua_pop(L, 1);
                }
                return all_ok;
            }
        };

        /// std::tuple<Ts...>（天然映射 Lua 多返回值）
        template<class... Ts>
        struct Codec<std::tuple<Ts...>> {
            static int push(lua_State* L, const std::tuple<Ts...>& tup, Reporter rep, std::size_t depth) {
                int total = 0;
                [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                    ((total += push_value(L, std::get<Is>(tup), rep, depth)), ...);
                }(std::index_sequence_for<Ts...>{});
                return total;
            }
            static bool read(lua_State* L, int idx, std::tuple<Ts...>& out, Reporter rep, std::size_t depth) {
                const int abs_start = alib0::internal::lua::abs_index(L, idx);
                const int top = lua_gettop(L);
                bool all_ok = true;
                [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                    auto read_one = [&](auto ic) {
                        constexpr std::size_t I = decltype(ic)::value;
                        const int slot = abs_start + static_cast<int>(I);
                        if (slot > top) {
                            // Lua 尾随省略返回值等价于 nil
                            lua_pushnil(L);
                            if (!read_value(L, -1, std::get<I>(out), rep, depth)) {
                                all_ok = false;
                            }
                            lua_pop(L, 1);
                        } else {
                            if (!read_value(L, slot, std::get<I>(out), rep, depth)) {
                                all_ok = false;
                            }
                        }
                    };
                    (read_one(std::integral_constant<std::size_t, Is>{}), ...);
                }(std::index_sequence_for<Ts...>{});
                return all_ok;
            }
        };

        /// RefPtr<T>（非拥有 Usertype 引用语义）
        template<class T>
        struct Codec<RefPtr<T>> {
            static int push(lua_State* L, RefPtr<T> val, Reporter rep, std::size_t) {
                if (!alib0::internal::lua::push_borrowed_userdata(L, val.ptr)) {
                    rep.report(
                        ErrorLua::InvalidArgument,
                        "Type '{}' is not registered as a Lua usertype before pushing RefPtr",
                        alib0::reflect_type_name<T>()
                    );
                    lua_pushnil(L);
                }
                return 1;
            }
            static bool read(lua_State* L, int idx, RefPtr<T>& out, Reporter rep, std::size_t) {
                if (lua_type(L, idx) == LUA_TNIL || lua_type(L, idx) == LUA_TNONE) {
                    out.ptr = nullptr;
                    return true;
                }
                T* ptr = alib0::internal::lua::try_get_userdata<T>(L, idx);
                if (!ptr) {
                    rep.report(
                        ErrorLua::TypeMismatch,
                        "Expected registered usertype '{}', got '{}'",
                        alib0::reflect_type_name<T>(),
                        lua_type_name(static_cast<LuaType>(lua_type(L, idx)))
                    );
                    return false;
                }
                out.ptr = ptr;
                return true;
            }
        };

        /// alib0::Data
        template<>
        struct Codec<alib0::Data> {
            static int push(lua_State* L, const alib0::Data& val, Reporter rep, std::size_t) {
                return push_data(L, val, rep);
            }
            static bool read(lua_State* L, int idx, alib0::Data& out, Reporter rep, std::size_t) {
                return read_data(L, idx, out, rep);
            }
        };

        /// 任意可静态反射结构体：
        /// - 压栈时：若已注册为 Usertype 则以托管 Userdata 压栈，否则自动 `<meta>` 序列化为 Lua Table
        /// - 读栈时：若栈槽是匹配的 Userdata 则拷贝，若是 Table 则自动 `<meta>` 反序列化
        template<ReflectedStruct T>
        struct Codec<T> {
            static int push(lua_State* L, const T& val, Reporter rep, std::size_t depth) {
                if constexpr (std::copy_constructible<T>) {
                    if (alib0::internal::lua::push_owned_userdata<T>(L, val)) {
                        return 1;
                    }
                }
                return push_as_table(L, val, rep, depth);
            }
            static bool read(lua_State* L, int idx, T& out, Reporter rep, std::size_t depth) {
                if constexpr (std::is_copy_assignable_v<T>) {
                    if (T* ud = alib0::internal::lua::try_get_userdata<T>(L, idx)) {
                        out = *ud;
                        return true;
                    }
                }
                return read_from_table(L, idx, out, rep, depth);
            }
        };

    } // namespace lua

} // namespace alib0

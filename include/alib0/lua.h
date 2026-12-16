#pragma once

/// @file alib0/lua.h
/// @brief `alib0::lua` 纯 Header-only C++26 `<meta>` Lua 5.4 / LuaJIT 封装层总入口。
///
/// 设计参考：
/// - `Lib` 按需加载、`ExecutionContext`（Environment）、`State` / `StateView`、
///   `Table` / `Function` / `Usertype` 接口风格参考了 Sol2 (v3, https://github.com/ThePhD/sol2)；
/// - 完全基于原生 Lua C API 与 C++26 `<meta>` 静态反射独立实现，零 Sol2 依赖，
///   全链路错误通过 `alib0/error.h`（`alib0::Reporter` / `alib0::ErrorLua`）传递。

#include <alib0/lua/compat.h>
#include <alib0/lua/reflect_meta.h>
#include <alib0/lua/stack.h>
#include <alib0/lua/codec.h>
#include <alib0/lua/ref.h>
#include <alib0/lua/usertype.h>
#include <alib0/lua/context.h>
#include <alib0/lua/state.h>

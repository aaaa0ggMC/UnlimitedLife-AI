#include <alib0/extra/sol_lua.h>
#include <alib0/lua.h>
#include <alib0/perf.h>

#include <cstdio>
#include <format>
#include <optional>
#include <string>
#include <vector>

namespace {

    enum class BenchRole : std::uint8_t {
        Warrior = 0,
        Mage = 1,
        Ranger = 2
    };

    struct BenchVec2 {
        double x { 1.5 };
        double y { -2.5 };
    };

    struct BenchConfig {
        std::string title { "UnlimitedLife" };
        int width { 1920 };
        bool vsync { true };
        BenchRole role { BenchRole::Mage };
        BenchVec2 spawn {};
        std::vector<int> levels { 1, 2, 3, 4, 5 };
        std::optional<std::string> motd { "hello" };
    };

} // namespace

int main() {
    std::printf(
        "=== alib0::lua vs sol2(v3) 基准测试 [backend: %.*s, LUA_VERSION_NUM=%d] ===\n",
        static_cast<int>(alib0::lua::lua_backend_name().size()),
        alib0::lua::lua_backend_name().data(),
        alib0::lua::lua_version_num
    );

    const BenchConfig src {};

    // ==================== 1. alib0::lua (C++26 <meta> + Raw Lua C API) ====================
    alib0::lua::State native_lua(alib0::lua::Lib::Safe);
    (void)native_lua.exec<void>("function add_fn(a, b) return a + b end");
    auto native_fn = native_lua.get<alib0::lua::Function>("add_fn").value();
    auto native_tbl = native_lua.to_table(src);

    // ==================== 2. sol2 (v3) + sol_lua.h ====================
    sol::state sol_lua;
    sol_lua.open_libraries(sol::lib::base, sol::lib::math, sol::lib::table, sol::lib::string);
    sol_lua.script("function add_fn(a, b) return a + b end");
    sol::protected_function sol_fn = sol_lua["add_fn"];
    sol::table sol_tbl = alib0::sol_lua::to_table(sol_lua, src);

    // 1) Struct -> Lua Table
    auto r_native_to = alib0::bench("alib0::lua::to_table(BenchConfig)", 20000, 5, [&]() {
        auto t = native_lua.to_table(src);
        return t.valid() ? 1 : 0;
    }, 100);

    auto r_sol_to = alib0::bench("sol2/sol_lua::to_table(BenchConfig)", 20000, 5, [&]() {
        auto t = alib0::sol_lua::to_table(sol_lua, src);
        return t.valid() ? 1 : 0;
    }, 100);

    // 2) Lua Table -> Struct
    auto r_native_from = alib0::bench("alib0::lua::from_table<BenchConfig>", 20000, 5, [&]() {
        BenchConfig dst {};
        (void)native_lua.from_table(native_tbl, dst);
        return dst.width;
    }, 100);

    auto r_sol_from = alib0::bench("sol2/sol_lua::from_table<BenchConfig>", 20000, 5, [&]() {
        BenchConfig dst {};
        (void)alib0::sol_lua::from_table(sol_tbl, dst);
        return dst.width;
    }, 100);

    // 3) C++ -> Lua Function Call
    auto r_native_call = alib0::bench("alib0::lua::Function::call<int>(a, b)", 50000, 5, [&]() {
        return native_fn.call<int>(alib0::Reporter::silent(), 13, 29).value_or(0);
    }, 200);

    auto r_sol_call = alib0::bench("sol2/sol_lua::safe_call<int>(a, b)", 50000, 5, [&]() {
        return alib0::sol_lua::safe_call<int>(sol_fn, alib0::Reporter::silent(), 13, 29).value_or(0);
    }, 200);

    // 4) alib0::Data <-> Lua 迭代互转
    alib0::Data doc;
    doc["title"] = "UnlimitedLife";
    doc["width"] = std::int64_t{1920};
    doc["vsync"] = true;
    auto& arr = doc["levels"].set_array();
    for (int i = 1; i <= 8; ++i) {
        arr.emplace_back(std::int64_t{i * 10});
    }
    doc["nested"]["x"] = 1.5;
    doc["nested"]["y"] = -2.5;

    auto native_data_obj = native_lua.data_to_lua(doc);
    auto sol_data_obj = alib0::sol_lua::data_to_lua(sol_lua, doc);

    auto r_native_data = alib0::bench("alib0::lua::lua_to_data (iterative)", 20000, 5, [&]() {
        alib0::Data out;
        (void)native_lua.lua_to_data(native_data_obj, out);
        return out.size();
    }, 100);

    auto r_sol_data = alib0::bench("sol2/sol_lua::lua_to_data (iterative)", 20000, 5, [&]() {
        alib0::Data out;
        (void)alib0::sol_lua::lua_to_data(sol_data_obj, out);
        return out.size();
    }, 100);

    std::puts(std::format(
        "{}{}{}{}{}{}{}{}",
        r_native_to, r_sol_to,
        r_native_from, r_sol_from,
        r_native_call, r_sol_call,
        r_native_data, r_sol_data
    ).c_str());

    return 0;
}

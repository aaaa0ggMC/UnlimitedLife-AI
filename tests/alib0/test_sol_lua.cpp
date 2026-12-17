#include <alib0/extra/sol_lua.h>
#include <alib0/perf.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <optional>
#include <string>
#include <vector>

namespace {

    enum class HeroRole : std::uint8_t {
        Warrior = 0,
        Mage = 1,
        Ranger = 2
    };

    struct Hero {
        [[=alib0::lua::readonly]] int id { 1001 };
        std::string name { "unnamed" };
        int hp { 100 };
        [[=alib0::attr::rename("atk")]] int attack { 25 };
        [[=alib0::attr::skip]] int internal_secret { 999 };
        HeroRole role { HeroRole::Warrior };

        Hero() = default;
        Hero(std::string n, int h) : name(std::move(n)), hp(h) {}

        void take_damage(int dmg) {
            hp -= dmg;
            if (hp < 0) hp = 0;
        }

        [[nodiscard]] bool is_alive() const noexcept {
            return hp > 0;
        }

        [[nodiscard]] int power_score() const noexcept {
            return hp + attack * 3;
        }
    };

    struct Vec2Cfg {
        double x { 0.0 };
        double y { 0.0 };
    };

    struct GameConfig {
        std::string title { "default" };
        int width { 1280 };
        bool vsync { true };
        HeroRole default_role { HeroRole::Warrior };
        Vec2Cfg spawn {};
        std::vector<int> levels;
        std::optional<std::string> motd;
        [[=alib0::attr::skip]] int ignored_field { 42 };
    };

} // namespace

TEST(Alib0SolLua, ReflectedEnumUsertypeAnnotationsAndSafeCall) {
    sol::state lua;
    lua.open_libraries(sol::lib::base, sol::lib::math, sol::lib::table, sol::lib::string);

    EXPECT_FALSE(alib0::lua::lua_backend_name().empty());
    std::printf("\n[SolLua] Active backend: %.*s (LUA_VERSION_NUM=%d, is_luajit=%s)\n",
                static_cast<int>(alib0::lua::lua_backend_name().size()),
                alib0::lua::lua_backend_name().data(),
                alib0::lua::lua_version_num,
                alib0::lua::lua_is_luajit ? "true" : "false");

    // 1. 一行反射注册枚举与结构体（含构造、字段、重命名、只读、跳过、成员函数）
    alib0::sol_lua::register_enum<HeroRole>(lua);
    alib0::sol_lua::register_type<Hero, Hero(), Hero(std::string, int)>(
        lua,
        "Hero",
        [](sol::usertype<Hero>& ut) {
            ut["describe"] = [](const Hero& h) { return h.name + ":" + std::to_string(h.hp); };
        }
    );

    // 2. 通过 IOContext 执行 Lua 脚本
    constexpr std::string_view script = R"lua(
        local h = Hero.new("Aria", 120)
        h.atk = 40
        h.role = HeroRole.Mage
        h:take_damage(35)
        assert(h.id == 1001)
        assert(h.name == "Aria")
        assert(h.hp == 85)
        assert(h.atk == 40)
        assert(h.internal_secret == nil)
        assert(h:is_alive() == true)
        assert(h:power_score() == 85 + 40 * 3)
        assert(h:describe() == "Aria:85")

        -- 验证 readonly 字段不可写
        local ro_ok = pcall(function() h.id = 2002 end)
        assert(not ro_ok)

        function compute_damage(hero, bonus)
            return hero:power_score() + bonus
        end
        return h
    )lua";

    alib0::Error err;
    sol::object ret = alib0::sol_lua::exec_io(
        lua,
        alib0::IOContext::from_memory_view(script, "hero_test.lua"),
        "hero_test.lua",
        alib0::Reporter(err)
    );
    ASSERT_TRUE(err.empty());
    ASSERT_TRUE(ret.is<Hero>());
    const Hero& h = ret.as<Hero>();
    EXPECT_EQ(h.name, "Aria");
    EXPECT_EQ(h.hp, 85);
    EXPECT_EQ(h.attack, 40);
    EXPECT_EQ(h.role, HeroRole::Mage);

    // 3. safe_call 正常调用与错误路由到 Reporter
    sol::protected_function fn = lua["compute_damage"];
    auto score = alib0::sol_lua::safe_call<int>(fn, alib0::Reporter(err), h, 15);
    ASSERT_TRUE(score.has_value());
    EXPECT_EQ(*score, 85 + 40 * 3 + 15);
    EXPECT_TRUE(err.empty());

    // 语法错误脚本 -> 上报 ErrorLua::ScriptError
    (void)alib0::sol_lua::exec_string(lua, "local x = ???", "bad.lua", alib0::Reporter(err));
    ASSERT_FALSE(err.empty());
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorLua::ScriptError));
}

TEST(Alib0SolLua, StructTableAndDataIterativeRoundTrip) {
    sol::state lua;
    lua.open_libraries(sol::lib::base, sol::lib::table);

    // 1. C++26 结构体 <-> Lua Table 零样板互转
    GameConfig cfg {
        .title = "UnlimitedLife",
        .width = 1920,
        .vsync = false,
        .default_role = HeroRole::Ranger,
        .spawn = { 12.5, -34.25 },
        .levels = { 1, 3, 7, 15 },
        .motd = "hello lua",
        .ignored_field = 777
    };

    sol::table tbl = alib0::sol_lua::to_table(lua, cfg);
    EXPECT_EQ(tbl["title"].get<std::string>(), "UnlimitedLife");
    EXPECT_EQ(tbl["default_role"].get<std::string>(), "Ranger");
    EXPECT_TRUE(tbl["ignored_field"] == sol::lua_nil);

    GameConfig parsed {};
    alib0::Error err;
    ASSERT_TRUE(alib0::sol_lua::from_table(tbl, parsed, alib0::Reporter(err)));
    EXPECT_TRUE(err.empty());
    EXPECT_EQ(parsed.title, "UnlimitedLife");
    EXPECT_EQ(parsed.width, 1920);
    EXPECT_FALSE(parsed.vsync);
    EXPECT_EQ(parsed.default_role, HeroRole::Ranger);
    EXPECT_DOUBLE_EQ(parsed.spawn.x, 12.5);
    EXPECT_DOUBLE_EQ(parsed.spawn.y, -34.25);
    ASSERT_EQ(parsed.levels.size(), 4u);
    EXPECT_EQ(parsed.levels[2], 7);
    ASSERT_TRUE(parsed.motd.has_value());
    EXPECT_EQ(*parsed.motd, "hello lua");
    EXPECT_EQ(parsed.ignored_field, 42); // skip 字段未被覆盖

    // 2. alib0::Data <-> Lua Table 迭代式双向互转（零递归）
    alib0::Data d;
    d["engine"] = "ave0";
    d["version"] = 26;
    d["pi"] = 3.14159;
    d["enabled"] = true;
    d["tags"][0] = "vulkan";
    d["tags"][1] = "cpp26";
    d["nested"]["x"] = -42;

    sol::object lua_data = alib0::sol_lua::data_to_lua(lua, d);
    alib0::Data roundtrip;
    ASSERT_TRUE(alib0::sol_lua::lua_to_data(lua_data, roundtrip, alib0::Reporter(err)));
    EXPECT_TRUE(err.empty());
    EXPECT_EQ(roundtrip["engine"].try_value()->as_string_view(), "ave0");
    EXPECT_EQ(roundtrip["version"].try_value()->raw_int(), 26);
    EXPECT_NEAR(roundtrip["pi"].try_value()->raw_float(), 3.14159, 1e-6);
    EXPECT_TRUE(roundtrip["enabled"].try_value()->raw_bool());
    ASSERT_TRUE(roundtrip["tags"].is_array());
    EXPECT_EQ(roundtrip["tags"][1].try_value()->as_string_view(), "cpp26");
    EXPECT_EQ(roundtrip["nested"]["x"].try_value()->raw_int(), -42);

    // 3. 性能基准测试
    alib0::sol_lua::register_type<Hero, Hero()>(lua);
    (void)alib0::sol_lua::exec_string(lua, R"lua(
        bench_hero = Hero.new()
        function bench_step()
            bench_hero:take_damage(1)
            return bench_hero:power_score()
        end
    )lua");
    sol::protected_function step_fn = lua["bench_step"];
    auto b_call = alib0::bench("SolLua call reflected method", 5000, 3, [&]() {
        auto r = alib0::sol_lua::safe_call<int>(step_fn, alib0::Reporter::silent());
        alib0::do_not_optimize(r.value_or(0));
    }, 5);
    EXPECT_GT(b_call.calculate().times, 0u);
    std::printf("[Bench] SolLua (%.*s) reflected call: %.4f us\n",
                static_cast<int>(alib0::lua::lua_backend_name().size()),
                alib0::lua::lua_backend_name().data(),
                b_call.calculate().global_aver * 1000.0);
}

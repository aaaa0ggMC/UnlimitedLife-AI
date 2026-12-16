#include <alib0/lua.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace {

    enum class UnitClass : std::uint8_t {
        Knight = 0,
        Wizard = 1,
        Archer = 2
    };

    struct Vec2 {
        double x { 0.0 };
        double y { 0.0 };
    };

    struct ServerCfg {
        [[=alib0::attr::rename("listen_host"), =alib0::attr::default_val("127.0.0.1")]]
        std::string host;

        [[=alib0::attr::default_val(8080)]]
        int port { 0 };

        [[=alib0::attr::required]]
        std::string name;

        UnitClass default_class { UnitClass::Knight };
        Vec2 origin {};
        std::vector<int> channels;
        std::optional<std::string> motd;
        [[=alib0::attr::skip]]
        int secret { 777 };
    };

    struct Actor {
        static inline int alive_count = 0;

        [[=alib0::lua::readonly]]
        int id { 100 };
        std::string name { "anon" };
        int hp { 50 };
        [[=alib0::attr::rename("atk")]]
        int attack { 10 };
        [[=alib0::attr::skip]]
        int hidden { 999 };
        UnitClass role { UnitClass::Knight };

        Actor() { ++alive_count; }
        Actor(std::string n, int h) : name(std::move(n)), hp(h) { ++alive_count; }
        Actor(const Actor& o)
            : id(o.id), name(o.name), hp(o.hp), attack(o.attack), hidden(o.hidden), role(o.role) {
            ++alive_count;
        }
        Actor(Actor&& o) noexcept
            : id(o.id), name(std::move(o.name)), hp(o.hp), attack(o.attack), hidden(o.hidden), role(o.role) {
            ++alive_count;
        }
        Actor& operator=(const Actor&) = default;
        Actor& operator=(Actor&&) noexcept = default;
        ~Actor() { --alive_count; }

        void damage(int d) {
            hp -= d;
            if (hp < 0) hp = 0;
        }

        [[nodiscard]] bool alive() const noexcept { return hp > 0; }
        [[nodiscard]] int score() const noexcept { return hp + attack * 2; }
    };

    int free_add(int a, int b) {
        return a + b;
    }

} // namespace

TEST(Alib0Lua, LibrarySandboxAndBasicCodecRoundtrip) {
    alib0::lua::State lua(alib0::lua::Lib::Safe);
    ASSERT_TRUE(lua.valid());

    std::printf("\n[alib0::lua] Active backend: %.*s (LUA_VERSION_NUM=%d, is_luajit=%s)\n",
                static_cast<int>(alib0::lua::lua_backend_name().size()),
                alib0::lua::lua_backend_name().data(),
                alib0::lua::lua_version_num,
                alib0::lua::lua_is_luajit ? "true" : "false");

    // Lib::Safe 应加载 math/string/table，但不加载 io/os/debug
    alib0::Error err;
    alib0::Reporter rep(err);
    auto sandbox_ok = lua.exec<bool>(R"lua(
        return (math ~= nil) and (table ~= nil) and (string ~= nil)
               and (io == nil) and (os == nil) and (debug == nil)
    )lua", "sandbox_check", rep);
    ASSERT_TRUE(sandbox_ok.has_value());
    EXPECT_TRUE(*sandbox_ok);
    EXPECT_FALSE(err.has_error());

    // 按需补开 os 库
    lua.open_libraries(alib0::lua::Lib::Os);
    auto has_os = lua.exec<bool>("return os ~= nil", "os_check", rep);
    ASSERT_TRUE(has_os.has_value());
    EXPECT_TRUE(*has_os);

    // 基础类型与容器往返
    lua.set("flag", true);
    lua.set("num_i", std::int64_t{42});
    lua.set("num_d", 3.25);
    lua.set("text", std::string("hello"));
    lua.set("vec", std::vector<int>{10, 20, 30});
    lua.set("arr", std::array<int, 3>{7, 8, 9});
    lua.set("opt_some", std::optional<int>{123});
    lua.set("opt_none", std::optional<int>{});
    lua.set("kv", std::unordered_map<std::string, int>{{"a", 1}, {"b", 2}});

    EXPECT_EQ(lua.get<bool>("flag", rep), true);
    EXPECT_EQ(lua.get<std::int64_t>("num_i", rep), 42);
    EXPECT_DOUBLE_EQ(lua.get<double>("num_d", rep).value_or(0.0), 3.25);
    EXPECT_EQ(lua.get<std::string>("text", rep), "hello");

    auto vec_out = lua.get<std::vector<int>>("vec", rep);
    ASSERT_TRUE(vec_out.has_value());
    EXPECT_EQ(*vec_out, (std::vector<int>{10, 20, 30}));

    auto arr_out = lua.get<std::array<int, 3>>("arr", rep);
    ASSERT_TRUE(arr_out.has_value());
    EXPECT_EQ(*arr_out, (std::array<int, 3>{7, 8, 9}));

    auto opt_some = lua.get<std::optional<int>>("opt_some", rep);
    ASSERT_TRUE(opt_some.has_value());
    EXPECT_EQ(*opt_some, 123);

    auto opt_none = lua.get<std::optional<int>>("opt_none", rep);
    ASSERT_TRUE(opt_none.has_value());
    EXPECT_FALSE(opt_none->has_value());

    auto kv_out = lua.get<std::map<std::string, int>>("kv", rep);
    ASSERT_TRUE(kv_out.has_value());
    EXPECT_EQ((*kv_out)["a"], 1);
    EXPECT_EQ((*kv_out)["b"], 2);

    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(lua_gettop(lua.lua_state()), 0);
}

TEST(Alib0Lua, ExecutionContextIsolationInheritanceAndIO) {
    alib0::lua::State lua(alib0::lua::Lib::Safe);
    alib0::Error err;
    alib0::Reporter rep(err);

    lua.set("global_magic", 9000);

    // 1. 完全隔离沙箱：看不到 _G 中的 global_magic 和 math
    auto isolated = lua.create_context(alib0::lua::EnvMode::Isolated);
    isolated.set("local_v", 7);
    auto iso_res = isolated.exec<std::tuple<int, bool, bool>>(
        "return local_v, (global_magic == nil), (math == nil)",
        "isolated_chunk",
        rep
    );
    ASSERT_TRUE(iso_res.has_value());
    EXPECT_EQ(std::get<0>(*iso_res), 7);
    EXPECT_TRUE(std::get<1>(*iso_res));
    EXPECT_TRUE(std::get<2>(*iso_res));

    // 2. 继承全局的两个并行 ExecutionContext：读写互不污染，也不污染 _G
    auto ctx_a = lua.create_context(alib0::lua::EnvMode::InheritGlobal);
    auto ctx_b = lua.create_context(alib0::lua::EnvMode::InheritGlobal);

    EXPECT_TRUE(ctx_a.exec<void>("score = math.floor(10.8) + global_magic", "ctx_a", rep));
    EXPECT_TRUE(ctx_b.exec<void>("score = 42", "ctx_b", rep));

    EXPECT_EQ(ctx_a.get<int>("score", rep), 9010);
    EXPECT_EQ(ctx_b.get<int>("score", rep), 42);
    EXPECT_FALSE(lua.get<int>("score").has_value()); // _G 未被污染

    // 3. 多层继承：Global -> Mod -> Entity
    auto mod_ctx = lua.create_context(alib0::lua::EnvMode::InheritGlobal);
    mod_ctx.set("mod_rate", 3);
    auto entity_ctx = lua.create_context(mod_ctx);
    EXPECT_TRUE(entity_ctx.exec<void>("damage = mod_rate * 10; mod_rate = 999", "entity", rep));
    EXPECT_EQ(entity_ctx.get<int>("damage", rep), 30);
    EXPECT_EQ(entity_ctx.get<int>("mod_rate", rep), 999);
    EXPECT_EQ(mod_ctx.get<int>("mod_rate", rep), 3); // 父上下文未被修改

    // 4. 通过 alib0::IOContext 在 ExecutionContext 中加载执行脚本
    constexpr std::string_view io_script = R"lua(
        function compute(x)
            return x * mod_rate + 1
        end
        return compute(5)
    )lua";
    auto io_ret = mod_ctx.exec_io<int>(alib0::IOContext::from_memory_view(io_script, "io_mod.lua"), "io_mod", rep);
    ASSERT_TRUE(io_ret.has_value());
    EXPECT_EQ(*io_ret, 16);

    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(lua_gettop(lua.lua_state()), 0);
}

TEST(Alib0Lua, ReflectedStructAnnotationsAndRequiredCheck) {
    alib0::lua::State lua(alib0::lua::Lib::Safe);
    alib0::Error err;
    alib0::Reporter rep(err);

    // 1. 缺省 host/port 触发 attr::default_val，存在 name 满足 attr::required，枚举支持字符串名
    auto tbl_opt = lua.exec<alib0::lua::Table>(R"lua(
        return {
            name = "alpha",
            default_class = "Wizard",
            origin = { x = 1.5, y = -2.5 },
            channels = { 10, 20, 30 },
            motd = "welcome",
            secret = 12345
        }
    )lua", "cfg_chunk", rep);
    ASSERT_TRUE(tbl_opt.has_value());

    ServerCfg cfg {};
    ASSERT_TRUE(lua.from_table(*tbl_opt, cfg, rep));
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(cfg.host, "127.0.0.1");
    EXPECT_EQ(cfg.port, 8080);
    EXPECT_EQ(cfg.name, "alpha");
    EXPECT_EQ(cfg.default_class, UnitClass::Wizard);
    EXPECT_DOUBLE_EQ(cfg.origin.x, 1.5);
    EXPECT_DOUBLE_EQ(cfg.origin.y, -2.5);
    EXPECT_EQ(cfg.channels, (std::vector<int>{10, 20, 30}));
    ASSERT_TRUE(cfg.motd.has_value());
    EXPECT_EQ(*cfg.motd, "welcome");
    EXPECT_EQ(cfg.secret, 777); // attr::skip 不被反序列化覆盖

    // 2. 直接通过 ctx.set / ctx.get 零样板双向读写未注册为 Usertype 的结构体
    cfg.host = "0.0.0.0";
    cfg.port = 9090;
    lua.set("server_cfg", cfg, rep);

    ServerCfg roundtrip {};
    ASSERT_TRUE(lua.read_into("server_cfg", roundtrip, rep));
    EXPECT_EQ(roundtrip.host, "0.0.0.0");
    EXPECT_EQ(roundtrip.port, 9090);
    EXPECT_EQ(roundtrip.name, "alpha");
    EXPECT_EQ(roundtrip.default_class, UnitClass::Wizard);
    EXPECT_EQ(roundtrip.channels, cfg.channels);

    // 验证 attr::rename 和 attr::skip 在 Lua 侧生效
    auto check_fields = lua.exec<bool>(
        "return server_cfg.listen_host == '0.0.0.0' and server_cfg.secret == nil",
        "check_fields",
        rep
    );
    ASSERT_TRUE(check_fields.has_value());
    EXPECT_TRUE(*check_fields);

    // 3. 缺失 attr::required 字段时上报 ErrorLua::MissingField
    auto bad_tbl = lua.exec<alib0::lua::Table>("return { port = 1234 }", "missing_req", rep);
    ASSERT_TRUE(bad_tbl.has_value());
    alib0::Error req_err;
    ServerCfg bad_cfg {};
    EXPECT_FALSE(lua.from_table(*bad_tbl, bad_cfg, alib0::Reporter(req_err)));
    ASSERT_TRUE(req_err.has_error());
    EXPECT_EQ(req_err.records.front().code, static_cast<std::int64_t>(alib0::ErrorLua::MissingField));
    EXPECT_EQ(lua_gettop(lua.lua_state()), 0);
}

TEST(Alib0Lua, ReflectedUsertypeLifecycleAndRefPtr) {
    Actor::alive_count = 0;
    {
        alib0::lua::State lua(alib0::lua::Lib::Safe);
        alib0::Error err;
        alib0::Reporter rep(err);

        auto ctx = lua.create_context(alib0::lua::EnvMode::InheritGlobal);
        ctx.register_enum<UnitClass>();
        ctx.register_type<Actor, Actor(), Actor(std::string, int)>(
            "Actor",
            [](alib0::lua::UsertypeBuilder<Actor>& ut) {
                ut["describe"] = [](const Actor& a) {
                    return a.name + ":" + std::to_string(a.hp);
                };
                ut.set_static("make_boss", [](std::string n) {
                    return Actor(std::move(n), 500);
                });
            }
        );

        // 1. 构造、字段读写、重命名、只读拦截、方法调用、静态工厂
        auto ok = ctx.exec<bool>(R"lua(
            local a = Actor.new("Aria", 120)
            a.atk = 30
            a.role = UnitClass.Archer
            a:damage(40)
            assert(a.id == 100)
            assert(a.name == "Aria")
            assert(a.hp == 80)
            assert(a.atk == 30)
            assert(a.hidden == nil)
            assert(a:alive() == true)
            assert(a:score() == 80 + 30 * 2)
            assert(a:describe() == "Aria:80")

            local ro_ok = pcall(function() a.id = 999 end)
            assert(not ro_ok)

            local boss = Actor.make_boss("Dragon")
            assert(boss.name == "Dragon" and boss.hp == 500)
            return true
        )lua", "usertype_test", rep);
        ASSERT_TRUE(ok.has_value()) << (err.has_error() ? std::string(err.records.front().message) : "no err");
        EXPECT_TRUE(*ok);
        EXPECT_FALSE(err.has_error());

        // 2. RefPtr 非拥有借用指针：Lua 原位修改 C++ 栈对象，GC 不释放 C++ 对象
        Actor host_actor("Host", 200);
        const int before_ref = Actor::alive_count;
        ctx.set("host_actor", alib0::lua::RefPtr(host_actor), rep);
        EXPECT_TRUE(ctx.exec<void>("host_actor:damage(75); host_actor.atk = 55", "borrow_mut", rep));
        EXPECT_EQ(host_actor.hp, 125);
        EXPECT_EQ(host_actor.attack, 55);

        ctx.set("host_actor", alib0::lua::nil);
        lua.collect_garbage();
        // host_actor 仍然存活且未被 Lua __gc 误析构
        EXPECT_GE(Actor::alive_count, 1);
        EXPECT_LE(Actor::alive_count, before_ref);
        EXPECT_EQ(lua_gettop(lua.lua_state()), 0);
    }
    // State 析构与 host_actor 析构后，所有 Actor 实例应完全归零
    EXPECT_EQ(Actor::alive_count, 0);
}

TEST(Alib0Lua, CallbacksMultiReturnAndExceptionBoundary) {
    alib0::lua::State lua(alib0::lua::Lib::Safe);
    alib0::Error err;
    alib0::Reporter rep(err);

    // 1. 普通函数、捕获 Lambda（含堆分配释放验证）与多返回值
    auto shared_counter = std::make_shared<int>(10);
    lua.set_function("c_add", &free_add);
    lua.set_function("c_inc", [shared_counter](int delta) {
        *shared_counter += delta;
        return *shared_counter;
    });
    lua.set_function("c_divmod", [](int a, int b) {
        return std::make_tuple(a / b, a % b);
    });
    lua.set_function("c_boom", []() -> int {
        throw std::runtime_error("intentional cpp boom");
    });

    auto multi = lua.exec<std::tuple<int, int, int, int>>(R"lua(
        local s = c_add(3, 4)
        local c = c_inc(5)
        local q, r = c_divmod(17, 5)
        return s, c, q, r
    )lua", "callbacks", rep);
    ASSERT_TRUE(multi.has_value());
    EXPECT_EQ(std::get<0>(*multi), 7);
    EXPECT_EQ(std::get<1>(*multi), 15);
    EXPECT_EQ(std::get<2>(*multi), 3);
    EXPECT_EQ(std::get<3>(*multi), 2);
    EXPECT_EQ(*shared_counter, 15);

    // 2. C++ 异常在 C 边界被截获并安全转为 Lua 错误 -> Reporter（不触发 std::terminate）
    alib0::Error boom_err;
    auto boom_res = lua.exec<int>("return c_boom()", "boom_chunk", alib0::Reporter(boom_err));
    EXPECT_FALSE(boom_res.has_value());
    ASSERT_TRUE(boom_err.has_error());
    EXPECT_EQ(boom_err.records.front().code, static_cast<std::int64_t>(alib0::ErrorLua::RuntimeError));
    EXPECT_NE(boom_err.records.front().message.find("intentional cpp boom"), std::string_view::npos);

    // 3. 释放回调引用后，GC 应析构捕获 Lambda
    lua.set("c_inc", alib0::lua::nil);
    lua.collect_garbage();
    EXPECT_EQ(shared_counter.use_count(), 1);
    EXPECT_EQ(lua_gettop(lua.lua_state()), 0);
}

TEST(Alib0Lua, IterativeDataBridgeCycleGuardAndErrorPaths) {
    alib0::lua::State lua(alib0::lua::Lib::Safe);
    alib0::Error err;
    alib0::Reporter rep(err);

    // 1. 深层嵌套 alib0::Data 迭代互转
    alib0::Data doc;
    doc["engine"] = "UnlimitedLife";
    doc["version"] = std::int64_t{26};
    doc["enabled"] = true;
    auto& arr = doc["scores"].set_array();
    arr.emplace_back(std::int64_t{10});
    arr.emplace_back(std::int64_t{20});
    arr.emplace_back(std::int64_t{30});
    doc["nested"]["ratio"] = 0.75;

    auto lua_obj = lua.data_to_lua(doc, rep);
    ASSERT_TRUE(lua_obj.is_table());

    alib0::Data out;
    ASSERT_TRUE(lua.lua_to_data(lua_obj, out, rep));
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(out["engine"].try_value()->as_string_view(), "UnlimitedLife");
    EXPECT_EQ(out["version"].try_value()->raw_int(), 26);
    EXPECT_EQ(out["enabled"].try_value()->raw_bool(), true);
    ASSERT_TRUE(out["scores"].is_array());
    EXPECT_EQ(out["scores"].size(), 3u);
    EXPECT_EQ(out["scores"][1].try_value()->raw_int(), 20);
    EXPECT_DOUBLE_EQ(out["nested"]["ratio"].try_value()->raw_float(), 0.75);

    // 2. 循环引用 Lua 表 -> DepthExceeded 防爆栈保护
    auto cyclic = lua.exec<alib0::lua::Object>("local t = {}; t.self = t; return t", "cyclic", rep);
    ASSERT_TRUE(cyclic.has_value());
    alib0::Error cyc_err;
    alib0::Data cyc_out;
    EXPECT_FALSE(lua.lua_to_data(*cyclic, cyc_out, alib0::Reporter(cyc_err), 16));
    ASSERT_TRUE(cyc_err.has_error());
    EXPECT_EQ(cyc_err.records.front().code, static_cast<std::int64_t>(alib0::ErrorLua::DepthExceeded));

    // 3. 语法错误 -> ScriptError
    alib0::Error syn_err;
    EXPECT_FALSE(lua.exec<void>("function broken( end", "bad_syntax", alib0::Reporter(syn_err)));
    ASSERT_TRUE(syn_err.has_error());
    EXPECT_EQ(syn_err.records.front().code, static_cast<std::int64_t>(alib0::ErrorLua::ScriptError));

    // 4. 运行期错误 -> RuntimeError
    alib0::Error rt_err;
    EXPECT_FALSE(lua.exec<void>("error('boom_runtime')", "bad_rt", alib0::Reporter(rt_err)));
    ASSERT_TRUE(rt_err.has_error());
    EXPECT_EQ(rt_err.records.front().code, static_cast<std::int64_t>(alib0::ErrorLua::RuntimeError));
    EXPECT_NE(rt_err.records.front().message.find("boom_runtime"), std::string_view::npos);

    EXPECT_EQ(lua_gettop(lua.lua_state()), 0);
}

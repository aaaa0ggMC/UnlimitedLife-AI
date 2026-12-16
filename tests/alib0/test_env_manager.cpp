#include <alib0/extra/env_manager.h>
#include <alib0/extra/table.h>
#include <alib0/perf.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace {

    enum class RenderBackend {
        Auto   = 0,
        Vulkan = 1,
        Legacy = 2
    };

    struct WindowEnv {
        int width { 1280 };
        int height { 720 };
        bool vsync { true };
    };

    struct AppEnvConfig {
        [[=alib0::attr::required]]
        std::string host {};

        [[=alib0::attr::default_val(8080)]]
        int port { 0 };

        [[=alib0::attr::rename("RENDER_MODE")]]
        RenderBackend backend { RenderBackend::Auto };

        [[=alib0::attr::alias("LEGACY_TOKEN", "OLD_TOKEN")]]
        std::optional<std::string> api_token {};

        std::vector<int> worker_ids {};

        WindowEnv window {};

        [[=alib0::attr::skip]]
        int internal_secret { 999 };
    };

} // namespace

TEST(Alib0EnvManager, BasicLookupSetUnsetAndArgValue) {
    alib0::EnvManager env(/*sync_from_os=*/false);
    env.set_os_fallback(false);

    EXPECT_FALSE(env["MISSING_KEY"].has_value());
    EXPECT_FALSE(env.has("MISSING_KEY"));
    EXPECT_EQ(env.get_or<int>("MISSING_KEY", 42), 42);

    ASSERT_TRUE(env.set("PORT", "9090"));
    ASSERT_TRUE(env.set("DEBUG", "true"));
    ASSERT_TRUE(env.set("SCALE", "1.75"));

    auto port_arg = env["PORT"];
    ASSERT_TRUE(port_arg.has_value());
    EXPECT_EQ(port_arg->as_string_view(), "9090");
    EXPECT_EQ(port_arg->try_to<int>(), 9090);
    EXPECT_EQ(env.get<bool>("DEBUG"), true);
    EXPECT_NEAR(env.get_or<double>("SCALE", 0.0), 1.75, 1e-6);

    // overwrite=false preserves existing value
    ASSERT_TRUE(env.set("PORT", "1234", /*overwrite=*/false));
    EXPECT_EQ(env.get<int>("PORT"), 9090);

    // overwrite=true updates value
    ASSERT_TRUE(env.set("PORT", "1234", /*overwrite=*/true));
    EXPECT_EQ(env.get<int>("PORT"), 1234);

    // invalid key rejected via Reporter
    alib0::Error err;
    EXPECT_FALSE(env.set("BAD=KEY", "1", true, false, alib0::Reporter(err)));
    EXPECT_TRUE(err.has_error());

    ASSERT_TRUE(env.unset("PORT"));
    EXPECT_FALSE(env["PORT"].has_value());
}

TEST(Alib0EnvManager, LoadDotEnvFromIOContext) {
    constexpr std::string_view dotenv_src = R"(
# comment line
export APP_HOST = "127.0.0.1"
APP_GREETING = "hello\nworld"
APP_SINGLE = 'raw\nvalue'
APP_PORT = 7777 # inline comment
)";

    alib0::EnvManager env(false);
    env.set_os_fallback(false);

    alib0::Error err;
    ASSERT_TRUE(env.load_dotenv(
        alib0::IOContext::from_memory_view(dotenv_src),
        /*overwrite=*/true,
        /*sync_os=*/false,
        alib0::Reporter(err)
    ));
    EXPECT_FALSE(err.has_error());

    EXPECT_EQ(env["APP_HOST"]->as_string_view(), "127.0.0.1");
    EXPECT_EQ(env["APP_GREETING"]->as_string_view(), "hello\nworld");
    EXPECT_EQ(env["APP_SINGLE"]->as_string_view(), "raw\\nvalue");
    EXPECT_EQ(env.get<int>("APP_PORT"), 7777);
}

TEST(Alib0EnvManager, ReflectBindAndExportRoundTrip) {
    alib0::EnvManager env(false);
    env.set_os_fallback(false);

    env.set("FOG_HOST", "localhost");
    env.set("FOG_RENDER_MODE", "vulkan");
    env.set("FOG_OLD_TOKEN", "sec_abc");
    env.set("FOG_WORKER_IDS", "1, 2, 4, 8");
    env.set("FOG_WINDOW_WIDTH", "1920");
    env.set("FOG_WINDOW_HEIGHT", "1080");
    env.set("FOG_WINDOW_VSYNC", "false");
    env.set("FOG_INTERNAL_SECRET", "0"); // skipped

    AppEnvConfig cfg;
    alib0::Error err;
    const alib0::EnvBindOptions opts { .prefix = "FOG_" };
    ASSERT_TRUE(env.bind(cfg, opts, alib0::Reporter(err)));
    EXPECT_FALSE(err.has_error());

    EXPECT_EQ(cfg.host, "localhost");
    EXPECT_EQ(cfg.port, 8080); // injected from attr::default_val(8080)
    EXPECT_EQ(cfg.backend, RenderBackend::Vulkan);
    ASSERT_TRUE(cfg.api_token.has_value());
    EXPECT_EQ(*cfg.api_token, "sec_abc"); // resolved via attr::alias
    EXPECT_EQ(cfg.worker_ids, (std::vector<int>{ 1, 2, 4, 8 }));
    EXPECT_EQ(cfg.window.width, 1920);
    EXPECT_EQ(cfg.window.height, 1080);
    EXPECT_FALSE(cfg.window.vsync);
    EXPECT_EQ(cfg.internal_secret, 999); // attr::skip respected

    // Round-trip export into a fresh EnvManager
    alib0::EnvManager exported(false);
    exported.set_os_fallback(false);
    ASSERT_TRUE(exported.export_struct(cfg, opts));
    EXPECT_EQ(exported["FOG_HOST"]->as_string_view(), "localhost");
    EXPECT_EQ(exported["FOG_PORT"]->as_string_view(), "8080");
    EXPECT_EQ(exported["FOG_RENDER_MODE"]->as_string_view(), "Vulkan");
    EXPECT_EQ(exported["FOG_API_TOKEN"]->as_string_view(), "sec_abc");
    EXPECT_EQ(exported["FOG_WORKER_IDS"]->as_string_view(), "1,2,4,8");
    EXPECT_EQ(exported["FOG_WINDOW_WIDTH"]->as_string_view(), "1920");
    EXPECT_FALSE(exported.has("FOG_INTERNAL_SECRET"));
}

TEST(Alib0EnvManager, ReflectBindValidationErrors) {
    alib0::EnvManager env(false);
    env.set_os_fallback(false);

    // Missing required FOG_HOST
    AppEnvConfig cfg;
    alib0::Error err;
    EXPECT_FALSE(env.bind(cfg, { .prefix = "FOG_" }, alib0::Reporter(err)));
    EXPECT_TRUE(err.has_error());
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorEnv::MissingRequired));

    // Invalid integer conversion
    err.clear();
    env.set("FOG_HOST", "ok");
    env.set("FOG_PORT", "not_a_number");
    EXPECT_FALSE(env.bind(cfg, { .prefix = "FOG_" }, alib0::Reporter(err)));
    EXPECT_TRUE(err.has_error());
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorEnv::ConversionFailed));
}

TEST(Alib0EnvManager, OneShotLoadEnvFromProcess) {
    struct ProbeEnv {
        int port { 0 };
        bool enabled { false };
    };
    alib0::EnvManager setter(false);
    ASSERT_TRUE(setter.set("ALIB0_PROBE_PORT", "4321", true, /*sync_os=*/true));
    ASSERT_TRUE(setter.set("ALIB0_PROBE_ENABLED", "true", true, /*sync_os=*/true));

    const auto loaded = alib0::load_env<ProbeEnv>({ .prefix = "ALIB0_PROBE_" });
    EXPECT_EQ(loaded.port, 4321);
    EXPECT_TRUE(loaded.enabled);

    (void)setter.unset("ALIB0_PROBE_PORT", /*sync_os=*/true);
    (void)setter.unset("ALIB0_PROBE_ENABLED", /*sync_os=*/true);
}

TEST(Alib0EnvManager, PerfBenchLookupAndBind) {
    alib0::EnvManager env(false);
    env.set_os_fallback(false);
    env.set("FOG_HOST", "localhost");
    env.set("FOG_PORT", "8080");
    env.set("FOG_RENDER_MODE", "Vulkan");
    env.set("FOG_WORKER_IDS", "1,2,3,4");
    env.set("FOG_WINDOW_WIDTH", "1920");
    env.set("FOG_WINDOW_HEIGHT", "1080");
    env.set("FOG_WINDOW_VSYNC", "true");

    auto b_lookup = alib0::bench("EnvManager::operator[]", 50000, 3, [&]() {
        auto v = env["FOG_WINDOW_WIDTH"];
        alib0::do_not_optimize(v);
    }, 100);

    const alib0::EnvBindOptions opts { .prefix = "FOG_" };
    auto b_bind = alib0::bench("EnvManager::bind<AppEnvConfig>", 5000, 3, [&]() {
        AppEnvConfig cfg;
        (void)env.bind(cfg, opts);
        alib0::do_not_optimize(cfg.window.width);
    }, 50);

    auto tbl = alib0::table::make_table({ b_lookup, b_bind });
    std::printf("\n%s\n", tbl.str().c_str());
}

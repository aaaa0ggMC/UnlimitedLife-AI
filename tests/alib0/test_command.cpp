#include <alib0/command.h>
#include <alib0/extra/table.h>
#include <alib0/log.h>
#include <alib0/perf.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {

    struct ReflectedStartOpts {
        [[=alib0::attr::short_name('p'), =alib0::attr::desc("Listen port"), =alib0::attr::value_name("PORT")]]
        int port = 8080;

        [[=alib0::attr::short_name('H'), =alib0::attr::rename("host"), =alib0::attr::desc("Bind host address")]]
        std::string bind_host = "127.0.0.1";

        [[=alib0::attr::short_name('v'), =alib0::attr::desc("Enable verbose logging")]]
        bool verbose = false;

        [[=alib0::attr::required, =alib0::attr::desc("Auth token"), =alib0::attr::value_name("TOKEN")]]
        std::string token;

        [[=alib0::attr::skip]]
        int internal_ignored = 99;
    };

} // namespace

TEST(Alib0Command, OptionsFlagsWildcardsAndCatchAll) {
    alib0::Command cmd;
    alib0::Error err;

    cmd.option(alib0::OptionSpec::flag("verbose", 'v', "Verbose output"), alib0::Reporter(err))
       .option(alib0::OptionSpec::flag("force", 'f', "Force action"), alib0::Reporter(err))
       .option(alib0::OptionSpec::value("port", 'p', "8080", "Listen port", false, "PORT"), alib0::Reporter(err))
       .option(alib0::OptionSpec::value("offset", 'o', "0", "Signed offset"), alib0::Reporter(err));

    int captured_id = 0;
    int captured_port = 0;
    int captured_offset = 0;
    bool captured_verbose = false;
    bool captured_force = false;
    std::vector<std::string> captured_remains;

    cmd.on("server/{id}/start", [&](const alib0::CommandContext& ctx) {
        captured_id = ctx.param<int>("id");
        captured_port = ctx.opt<int>("port");
        captured_offset = ctx.opt<int>("offset");
        captured_verbose = ctx.flag("verbose");
        captured_force = ctx.flag("force");
        captured_remains.clear();
        for (auto r : ctx.remains()) {
            captured_remains.emplace_back(r);
        }
        return alib0::CommandResult::ok(42);
    }, alib0::Reporter(err));

    std::string captured_files;
    cmd.on("files/*path", [&](const alib0::CommandContext& ctx) {
        captured_files = std::string(ctx.param("path").as_string_view());
        return alib0::CommandResult::ok(0);
    }, alib0::Reporter(err));

    EXPECT_FALSE(err.has_error());

    // 1. 短选项空格值 + 组合短开关 + 负数参数 + `--` 终止符
    auto s1 = cmd.from_str("server 77 -p 9090 -vf -o -15 start -- --not-an-opt tail", alib0::Reporter(err));
    EXPECT_TRUE(s1.ok);
    EXPECT_TRUE(s1.matched);
    EXPECT_EQ(s1.last_code, 42);
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(captured_id, 77);
    EXPECT_EQ(captured_port, 9090);
    EXPECT_EQ(captured_offset, -15);
    EXPECT_TRUE(captured_verbose);
    EXPECT_TRUE(captured_force);
    ASSERT_EQ(captured_remains.size(), 2u);
    EXPECT_EQ(captured_remains[0], "--not-an-opt");
    EXPECT_EQ(captured_remains[1], "tail");

    // 2. 长选项等号值 + 尾部开关 + 默认值回退
    auto s2 = cmd.from_str("server 12 start extra --port=7000 --verbose=false", alib0::Reporter(err));
    EXPECT_TRUE(s2.ok);
    EXPECT_EQ(captured_id, 12);
    EXPECT_EQ(captured_port, 7000);
    EXPECT_EQ(captured_offset, 0);
    EXPECT_FALSE(captured_verbose);
    EXPECT_FALSE(captured_force);
    ASSERT_EQ(captured_remains.size(), 1u);
    EXPECT_EQ(captured_remains[0], "extra");

    // 3. *path 贪婪捕获
    auto s3 = cmd.from_str("files docs/2026/guide.md README.md", alib0::Reporter(err));
    EXPECT_TRUE(s3.ok);
    EXPECT_EQ(captured_files, "docs/2026/guide.md README.md");
}

TEST(Alib0Command, MultiLayerFallbackScopedIsolationAndChainStop) {
    alib0::Command cmd;
    alib0::Error err;

    cmd.option(alib0::OptionSpec::value("env", 'e', "dev", "Environment"), alib0::Reporter(err))
       .option(alib0::OptionSpec::flag("trace", 't', "Trace mode"), alib0::Reporter(err));

    std::vector<std::string> trace_log;

    // 节点 1: server（挂载局部选项 --region）
    auto srv = cmd.on("server", [&](const alib0::CommandContext& ctx) {
        trace_log.push_back(std::string("server:") + std::string(ctx.opt("env").as_string_view()));
        if (ctx.flag("trace")) {
            return alib0::CommandResult::stop(99);
        }
        return alib0::CommandResult::ok(1);
    }, alib0::Reporter(err))
    .option(alib0::OptionSpec::value("region", 'r', "us-east", "Region"), alib0::Reporter(err));

    // 节点 2: server/deploy（继承 server 的 --region 与全局 --env）
    srv.on("deploy", [&](const alib0::CommandContext& ctx) {
        trace_log.push_back(
            std::string("deploy:") +
            std::string(ctx.opt("env").as_string_view()) + ":" +
            std::string(ctx.opt("region").as_string_view())
        );
        return alib0::CommandResult::ok(2);
    }, alib0::Reporter(err));

    // 兄弟节点: client（不应识别 server 的局部选项 --region）
    cmd.on("client", [](const alib0::CommandContext&) {
        return alib0::CommandResult::ok(3);
    }, alib0::Reporter(err));

    // 1. 多层回退：根层 --env=staging，deploy 层覆盖 --env=prod，server 层提供 --region=ap-sg
    auto s1 = cmd.from_str("--env=staging server -r ap-sg deploy --env prod", alib0::Reporter(err));
    EXPECT_TRUE(s1.ok);
    EXPECT_FALSE(err.has_error());
    ASSERT_EQ(trace_log.size(), 2u);
    EXPECT_EQ(trace_log[0], "server:staging");
    EXPECT_EQ(trace_log[1], "deploy:prod:ap-sg");
    EXPECT_EQ(s1.last_code, 2);

    // 2. CommandResult::stop 中断链路（deploy 不应执行）
    trace_log.clear();
    auto s2 = cmd.from_str("-t server deploy", alib0::Reporter(err));
    EXPECT_TRUE(s2.ok);
    ASSERT_EQ(trace_log.size(), 1u);
    EXPECT_EQ(trace_log[0], "server:dev");
    EXPECT_EQ(s2.last_code, 99);

    // 3. 子命令选项隔离：client 使用 --region 应报 UnknownOption
    err.clear();
    auto s3 = cmd.from_str("client --region=eu", alib0::Reporter(err));
    EXPECT_FALSE(s3.ok);
    ASSERT_FALSE(err.empty());
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorCommand::UnknownOption));
}

TEST(Alib0Command, ErrorReportingRequiredMissingValueUnknownAndDuplicate) {
    alib0::Command cmd;
    alib0::Error err;

    cmd.option(alib0::OptionSpec::value("config", 'c', std::nullopt, "Config path", true), alib0::Reporter(err));
    EXPECT_FALSE(err.has_error());

    // 重复注册报错
    EXPECT_FALSE(cmd.add_option(alib0::router_root_node, alib0::OptionSpec::value("config"), alib0::Reporter(err)));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorCommand::DuplicateOption));

    cmd.on("run", [](const alib0::CommandContext&) { return alib0::CommandResult::ok(); });

    // 1. 必填选项缺失
    err.clear();
    auto s1 = cmd.from_str("run", alib0::Reporter(err));
    EXPECT_FALSE(s1.ok);
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorCommand::MissingRequiredOption));

    // 2. 带值选项缺值
    err.clear();
    auto s2 = cmd.from_str("run --config", alib0::Reporter(err));
    EXPECT_FALSE(s2.ok);
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorCommand::MissingOptionValue));

    // 3. 未知选项
    err.clear();
    auto s3 = cmd.from_str("run --config app.toml --bogus", alib0::Reporter(err));
    EXPECT_FALSE(s3.ok);
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorCommand::UnknownOption));

    // 4. 必填全局选项放在子命令之后也能正常通过
    err.clear();
    auto s4 = cmd.from_str("run -c app.toml", alib0::Reporter(err));
    EXPECT_TRUE(s4.ok);
    EXPECT_FALSE(err.has_error());
}

TEST(Alib0Command, Cpp26ReflectionStructOptions) {
    alib0::Command cmd;
    alib0::Error err;

    ReflectedStartOpts got {};
    int got_id = 0;

    cmd.on<ReflectedStartOpts>(
        "server/{id}/start",
        [&](const alib0::CommandContext& ctx, const ReflectedStartOpts& opts) {
            got_id = ctx.param<int>("id");
            got = opts;
            return alib0::CommandResult::ok(7);
        },
        alib0::Reporter(err)
    );
    EXPECT_FALSE(err.has_error());

    // 正常解析（含默认值 host="127.0.0.1"、覆盖 port & verbose & required token）
    auto s1 = cmd.from_str("server 5 start -p 9001 -v --token secret123", alib0::Reporter(err));
    EXPECT_TRUE(s1.ok);
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(s1.last_code, 7);
    EXPECT_EQ(got_id, 5);
    EXPECT_EQ(got.port, 9001);
    EXPECT_EQ(got.bind_host, "127.0.0.1");
    EXPECT_TRUE(got.verbose);
    EXPECT_EQ(got.token, "secret123");
    EXPECT_EQ(got.internal_ignored, 99);

    // 必填字段缺失
    err.clear();
    auto s2 = cmd.from_str("server 5 start -p 9001", alib0::Reporter(err));
    EXPECT_FALSE(s2.ok);
    ASSERT_FALSE(err.empty());
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorCommand::MissingRequiredOption));

    // 类型转换失败（port 不是整数）
    err.clear();
    auto s3 = cmd.from_str("server 5 start -p not_a_num --token ok", alib0::Reporter(err));
    EXPECT_EQ(s3.last_code, alib0::command_error_code);
    ASSERT_FALSE(err.empty());
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorCommand::OptionTypeMismatch));

    // 右值引用回调 (OptsT&&) 零拷贝移动 + FixedString 构造 attr::default_val 验证
    constexpr auto dv = alib0::attr::default_val(alib0::FixedString("ok"));
    static_assert(dv.value.view() == "ok");

    ReflectedStartOpts moved_got {};
    cmd.on<ReflectedStartOpts>(
        "server/{id}/move",
        [&](const alib0::CommandContext&, ReflectedStartOpts&& opts) {
            moved_got = std::move(opts);
        },
        alib0::Reporter(err)
    );
    err.clear();
    auto s4 = cmd.from_str("server 9 move --token moved_tok -p 7777", alib0::Reporter(err));
    EXPECT_TRUE(s4.ok);
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(moved_got.port, 7777);
    EXPECT_EQ(moved_got.token, "moved_tok");
}

TEST(Alib0Command, HelpRenderingOverviewSubcommandAndConsoleTags) {
    alib0::Command cmd;
    cmd.set_name("ulctl")
       .set_version("v0.1.0")
       .set_description("UnlimitedLife control CLI")
       .option(alib0::OptionSpec::flag("verbose", 'v', "Enable verbose output"))
       .option(alib0::OptionSpec::value("config", 'c', "config.toml", "Config file", false, "FILE"))
       .example("ulctl server 42 start --token abc -p 9000", "Start server #42");

    auto srv = cmd.group("server").desc("Manage game servers");
    srv.on<ReflectedStartOpts>("start", [](const alib0::CommandContext&, const ReflectedStartOpts&) {})
       .desc("Start a server instance")
       .example("ulctl server start --token xyz", "Quick start");
    srv.on("{id}/stop", [](const alib0::CommandContext&) {})
       .desc("Stop server by ID");

    // 1. 纯文本全局概览（不应包含任何硬编码 ANSI 转义）
    const std::pmr::string root_help = cmd.help_str();
    const std::string_view root_sv(root_help);
    EXPECT_EQ(root_sv.find('\x1b'), std::string_view::npos);
    EXPECT_NE(root_sv.find("ulctl v0.1.0"), std::string_view::npos);
    EXPECT_NE(root_sv.find("Usage:"), std::string_view::npos);
    EXPECT_NE(root_sv.find("Commands:"), std::string_view::npos);
    EXPECT_NE(root_sv.find("Global Options:"), std::string_view::npos);
    EXPECT_NE(root_sv.find("Examples:"), std::string_view::npos);
    EXPECT_NE(root_sv.find("server"), std::string_view::npos);
    EXPECT_NE(root_sv.find("--config <FILE>"), std::string_view::npos);

    // 2. 子命令定向帮助
    const std::pmr::string sub_help = cmd.help_str("server/start");
    const std::string_view sub_sv(sub_help);
    EXPECT_EQ(sub_sv.find('\x1b'), std::string_view::npos);
    EXPECT_NE(sub_sv.find("ulctl server start"), std::string_view::npos);
    EXPECT_NE(sub_sv.find("Command Options:"), std::string_view::npos);
    EXPECT_NE(sub_sv.find("Inherited Options:"), std::string_view::npos);
    EXPECT_NE(sub_sv.find("--token <TOKEN>"), std::string_view::npos);
    EXPECT_NE(sub_sv.find("[required]"), std::string_view::npos);
    EXPECT_NE(sub_sv.find("[default: 8080]"), std::string_view::npos);

    // 3. 流式输出到 ConsoleTarget（force_color=true），验证 LogCustomTag 被渲染为 ANSI 序列
    FILE* tmp = std::tmpfile();
    ASSERT_NE(tmp, nullptr);
    {
        alib0::LogSystem sys;
        alib0::ConsoleConfig ccfg;
        ccfg.stream = tmp;
        ccfg.enable_color = true;
        ccfg.force_color = true;
        ccfg.enable_inline_tags = true;
        sys.add_mod<alib0::ConsoleTarget>("console", alib0::Reporter::silent(), ccfg);

        alib0::Logger lg(sys, "help");
        lg(alib0::LogLevel::Info) << "\n" << cmd.help(true) << alib0::endlog;
        sys.flush();
    } // LogSystem 先于 fclose 析构！

    std::rewind(tmp);
    std::string rendered;
    char buf[512];
    while (std::size_t n = std::fread(buf, 1, sizeof(buf), tmp)) {
        rendered.append(buf, n);
    }
    std::fclose(tmp);

    EXPECT_NE(rendered.find("\x1b["), std::string::npos);
    EXPECT_NE(rendered.find("ulctl"), std::string::npos);
    EXPECT_NE(rendered.find("Global Options:"), std::string::npos);

    // 打印纯文本帮助便于肉眼检视排版效果
    std::printf("\n%s\n", root_help.c_str());
    std::printf("\n%s\n", sub_help.c_str());
}

TEST(Alib0Command, PerfBenchDispatch) {
    alib0::Command cmd;
    cmd.option(alib0::OptionSpec::value("port", 'p', "8080"))
       .option(alib0::OptionSpec::flag("verbose", 'v'))
       .option(alib0::OptionSpec::value("host", 'h', "127.0.0.1"));

    std::int64_t sink = 0;
    cmd.on("api/v1/server/{id}/start", [&](const alib0::CommandContext& ctx) {
        sink += ctx.param_or<int>("id", 0) + ctx.opt_or<int>("port", 0) + (ctx.flag("verbose") ? 1 : 0);
        return alib0::CommandResult::ok();
    });

    cmd.on<ReflectedStartOpts>("api/v1/server/{id}/rstart", [&](const alib0::CommandContext& ctx, const ReflectedStartOpts& opts) {
        sink += ctx.param_or<int>("id", 0) + opts.port + (opts.verbose ? 1 : 0);
        return alib0::CommandResult::ok();
    });

    constexpr std::string_view kManualCmd = "api v1 server 42 start -p 9090 -v --host=0.0.0.0 extra";
    constexpr std::string_view kReflectCmd = "api v1 server 42 rstart -p 9090 -v --token=tok123 extra";

    std::vector<alib0::BenchmarkResults> results;
    results.push_back(alib0::bench("Command::from_str (manual)", 3000, 5, [&]() {
        auto s = cmd.from_str(kManualCmd);
        alib0::do_not_optimize(s.last_code);
    }, 10));

    results.push_back(alib0::bench("Command::from_str (reflect struct)", 3000, 5, [&]() {
        auto s = cmd.from_str(kReflectCmd);
        alib0::do_not_optimize(s.last_code);
    }, 10));

    alib0::do_not_optimize(sink);
    auto tbl = alib0::table::make_table(results);
    std::printf("\n%s\n", tbl.str().c_str());
}

TEST(Alib0Command, SetDefaultReflectedStruct) {
    struct DefaultAppOpts {
        [[=alib0::attr::short_name('p'), =alib0::attr::desc("Port")]]
        int port = 3000;

        [[=alib0::attr::short_name('v'), =alib0::attr::desc("Verbose")]]
        bool verbose = false;
    };

    alib0::Command cmd;
    alib0::Error err;
    int got_port = 0;
    bool got_verbose = false;

    cmd.set_default<DefaultAppOpts>([&](const alib0::CommandContext&, const DefaultAppOpts& opts) {
        got_port = opts.port;
        got_verbose = opts.verbose;
        return alib0::CommandResult::stop(7);
    }, err);

    EXPECT_FALSE(err.has_error());

    const auto s1 = cmd.from_str("-p 9090 -v", err);
    EXPECT_TRUE(s1.ok);
    EXPECT_EQ(s1.last_code, 7);
    EXPECT_EQ(got_port, 9090);
    EXPECT_TRUE(got_verbose);

    const auto s2 = cmd.from_str("", err);
    EXPECT_TRUE(s2.ok);
    EXPECT_EQ(s2.last_code, 7);
    EXPECT_EQ(got_port, 3000);
    EXPECT_FALSE(got_verbose);
}

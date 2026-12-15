#include <alib0/extra/table.h>
#include <alib0/perf.h>
#include <alib0/router.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <string>
#include <vector>

TEST(Alib0Router, ExactWildcardCatchAllAndConflicts) {
    alib0::Router router;
    alib0::Error err;

    ASSERT_NE(router.add_route("server/{id}/start", 10, alib0::Reporter(err)), alib0::router_invalid_node);
    ASSERT_NE(router.add_route("server/{id}/stop", 11, alib0::Reporter(err)), alib0::router_invalid_node);
    ASSERT_NE(router.add_route("files/*path", 20, alib0::Reporter(err)), alib0::router_invalid_node);
    EXPECT_FALSE(err.has_error());

    // 冲突检测：同层不同名通配符 & 非末端 catch-all
    EXPECT_EQ(router.add_route("server/{other}/restart", 12, alib0::Reporter(err)), alib0::router_invalid_node);
    EXPECT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorRouter::WildcardConflict));

    err.clear();
    EXPECT_EQ(router.add_route("bad/*mid/tail", 21, alib0::Reporter(err)), alib0::router_invalid_node);
    EXPECT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorRouter::CatchAllNotTerminal));

    // 1. 精确 + {id} 通配匹配 + Judge 中间抽离选项
    alib0::TokenParser parser;
    ASSERT_TRUE(parser.parse("server --global=1 42 -v start extra1 extra2"));

    std::vector<std::string_view> plucked_opts;
    auto judge = [&](alib0::RouterNodeId, alib0::TokenStream& st) {
        while (auto tok = st.peek()) {
            if (tok.as_string_view().starts_with("-")) {
                plucked_opts.push_back(st.next().as_string_view());
            } else {
                break;
            }
        }
    };

    auto res = router.match(parser, judge);
    ASSERT_EQ(res.dispatches.size(), 3u);
    EXPECT_EQ(res.dispatches.back().id, 10);
    EXPECT_EQ(res.key("id").to_or<int>(0), 42);
    ASSERT_EQ(plucked_opts.size(), 2u);
    EXPECT_EQ(plucked_opts[0], "--global=1");
    EXPECT_EQ(plucked_opts[1], "-v");
    ASSERT_EQ(res.remains.size(), 2u);
    EXPECT_EQ(res.remains[0], "extra1");
    EXPECT_EQ(res.remains[1], "extra2");

    // 2. *path 贪婪捕获
    ASSERT_TRUE(parser.parse("files docs/2026/readme.md extra.txt"));
    auto res_files = router.match(parser);
    ASSERT_FALSE(res_files.dispatches.empty());
    EXPECT_EQ(res_files.dispatches.back().id, 20);
    EXPECT_EQ(res_files.key("path").as_string_view(), "docs/2026/readme.md extra.txt");
}

TEST(Alib0Router, NttpSettingsTrimmingFluentGroupAndCopySafety) {
    alib0::Router r;
    auto srv = r.group("api", 1);
    srv.group("v1", 2).group("{tenant}", 3).group("ping", 4);

    // 拷贝安全（扁平池无 any_cache 悬垂指针）
    alib0::Router r_copy = r;

    alib0::TokenParser p;
    ASSERT_TRUE(p.parse("api v1 acme ping tail"));

    // NTTP 裁剪：仅保留 dispatchers 与 keys，关闭 remains / routes / nodes
    constexpr alib0::RouterMatchSettings kMinimal {
        .keys = true,
        .remains = false,
        .dispatchers = true,
        .routes = false,
        .nodes = false,
        .run_root_judge = false
    };
    auto res = r_copy.match<kMinimal>(p);
    ASSERT_EQ(res.dispatches.size(), 4u);
    EXPECT_EQ(res.dispatches.back().id, 4);
    EXPECT_EQ(res.key("tenant").as_string_view(), "acme");
    EXPECT_TRUE(res.remains.empty());
    EXPECT_TRUE(res.routes.empty());
    EXPECT_TRUE(res.matched_nodes.empty());
}

TEST(Alib0Router, PerfBenchMatchFullVsMinimalNttp) {
    alib0::Router r;
    r.add_route("api/v1/users/{id}/profile", 100);
    r.add_route("api/v1/users/{id}/settings", 101);
    r.add_route("api/v1/orders/{id}/cancel", 102);

    alib0::TokenParser p;
    ASSERT_TRUE(p.parse("api v1 users 98765 profile --json"));

    constexpr alib0::RouterMatchSettings kFast {
        .keys = true,
        .remains = false,
        .dispatchers = true,
        .routes = false,
        .nodes = false,
        .run_root_judge = false
    };

    std::vector<alib0::BenchmarkResults> results;
    results.push_back(alib0::bench("Router::match<Full>", 5000, 5, [&]() {
        auto res = r.match(p);
        alib0::do_not_optimize(res.dispatches.size());
    }, 10));

    results.push_back(alib0::bench("Router::match<FastNTTP>", 5000, 5, [&]() {
        auto res = r.match<kFast>(p);
        alib0::do_not_optimize(res.dispatches.size());
    }, 10));

    auto tbl = alib0::table::make_table(results);
    std::printf("\n%s\n", tbl.str().c_str());
}

#include <alib0/extra/table.h>
#include <alib0/parser.h>
#include <alib0/perf.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

TEST(Alib0Parser, TokenizeQuotesEscapesAndFromArgs) {
    alib0::TokenParser p;
    alib0::Error err;

    ASSERT_TRUE(p.parse(R"(server --name="hello world" --empty="" 'raw\path' -p 8080)", alib0::Reporter(err)));
    EXPECT_FALSE(err.has_error());
    EXPECT_TRUE(p.match("server"));
    EXPECT_TRUE(p.match({"client", "server"}));
    ASSERT_EQ(p.size(), 6u);
    EXPECT_EQ(p.token_views[0], "server");
    EXPECT_EQ(p.token_views[1], "--name=hello world");
    EXPECT_EQ(p.token_views[2], "--empty=");
    EXPECT_EQ(p.token_views[3], R"(raw\path)");
    EXPECT_EQ(p.token_views[4], "-p");
    EXPECT_EQ(p.token_views[5], "8080");

    // 未闭合引号经由 Reporter 报错
    err.clear();
    EXPECT_FALSE(p.parse(R"(server --name="unterminated)", alib0::Reporter(err)));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorParser::UnterminatedQuote));

    // from_args + skip_program_name
    const char* argv[] = { "./app", "run", "--workers=4", "-v" };
    p.from_args(4, argv, true);
    ASSERT_EQ(p.size(), 3u);
    EXPECT_EQ(p.head, "run");
    EXPECT_EQ(p.arg_full, "--workers=4 -v");
}

TEST(Alib0Parser, ArgValueMatchesDataValueStyle) {
    // 风格与 CacheValue 完全对齐：try_to<T> / to<T>(Reporter) / to_or<T> / as_string_view
    alib0::ArgValue v_int("42");
    alib0::ArgValue v_flt("3.14");
    alib0::ArgValue v_bool("true");
    alib0::ArgValue v_bad("not_a_number");
    alib0::ArgValue v_none = alib0::ArgValue::none();

    EXPECT_EQ(v_int.try_to<int>(), 42);
    EXPECT_NEAR(v_flt.to_or<double>(0.0), 3.14, 1e-6);
    EXPECT_EQ(v_bool.try_to<bool>(), true);
    EXPECT_EQ(v_bad.try_to<int>(), std::nullopt);
    EXPECT_EQ(v_bad.to_or<int>(99), 99);
    EXPECT_FALSE(v_none.valid());
    EXPECT_EQ(v_none.to_or<int>(7), 7);

    alib0::Error err;
    EXPECT_EQ(v_bad.to<int>(alib0::Reporter(err)), 0);
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorParser::ConversionFailed));

    // split_kv
    auto [k, v] = alib0::ArgValue("--port=8080").split_kv("=");
    EXPECT_EQ(k.as_string_view(), "--port");
    EXPECT_EQ(v.to_or<int>(0), 8080);
}

TEST(Alib0Parser, TokenStreamMidPluckCheckpointAndLargeBitSet) {
    // 1. <= 64 token（内联 64-bit 位图路径）：中间任意抽离 + 事务回滚
    alib0::TokenParser p;
    ASSERT_TRUE(p.parse("server --port=8080 123 start -v tail"));
    auto st = p.stream();
    EXPECT_EQ(st.remaining_count(), 6u);

    // 从中间直接抽离 "--port=8080" (idx=1) 和 "-v" (idx=4)
    auto opt = st.take_at(1);
    auto flg = st.take_at(4);
    EXPECT_EQ(opt.as_string_view(), "--port=8080");
    EXPECT_EQ(flg.as_string_view(), "-v");
    EXPECT_EQ(st.remaining_count(), 4u);

    // 事务回滚测试
    auto cp = st.checkpoint();
    EXPECT_EQ(st.next().as_string_view(), "server");
    EXPECT_EQ(st.next().as_string_view(), "123"); // 自动跳过已消费的 idx=1！
    EXPECT_EQ(st.remaining_count(), 2u);
    st.rollback(cp);
    EXPECT_EQ(st.remaining_count(), 4u);

    std::pmr::vector<std::string_view> remains;
    st.collect_remains(remains);
    ASSERT_EQ(remains.size(), 4u);
    EXPECT_EQ(remains[0], "server");
    EXPECT_EQ(remains[1], "123");
    EXPECT_EQ(remains[2], "start");
    EXPECT_EQ(remains[3], "tail");

    // 2. > 64 token（自动回退到 alib0::BitSet 路径）
    std::string big_cmd;
    for (int i = 0; i < 150; ++i) {
        if (i > 0) big_cmd.push_back(' ');
        big_cmd += (i % 3 == 0) ? "--opt" : "arg";
    }
    ASSERT_TRUE(p.parse(big_cmd));
    ASSERT_EQ(p.size(), 150u);
    auto big_st = p.stream();
    for (std::size_t i = 0; i < 150; i += 3) {
        EXPECT_TRUE(big_st.consume_at(i));
    }
    EXPECT_EQ(big_st.remaining_count(), 100u);
    auto big_cp = big_st.checkpoint();
    EXPECT_EQ(big_st.next().as_string_view(), "arg");
    big_st.rollback(big_cp);
    EXPECT_EQ(big_st.remaining_count(), 100u);
}

TEST(Alib0Parser, PerfBenchBitSetVsVectorEraseMidPluck) {
    // 对比：从中间抽离一半 token 时，BitSet TokenStream vs vector::erase（alib5 方案）的性能差距！
    auto make_tokens = [](std::size_t n) {
        std::vector<std::string> storage;
        storage.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            storage.push_back((i % 2 == 0) ? "--flag" : "positional");
        }
        return storage;
    };

    auto run_pair = [&](std::size_t n, const char* label_bs, const char* label_vec, std::vector<alib0::BenchmarkResults>& out) {
        auto owned = make_tokens(n);
        std::vector<std::string_view> views;
        views.reserve(n);
        for (const auto& s : owned) views.emplace_back(s);

        out.push_back(alib0::bench(label_bs, 2000, 5, [&]() {
            alib0::TokenStream st(views);
            for (std::size_t i = 0; i < n; i += 2) {
                (void)st.consume_at(i);
            }
            std::size_t left = 0;
            while (auto v = st.next()) {
                left += v.as_string_view().size();
            }
            alib0::do_not_optimize(left);
        }, 10));

        out.push_back(alib0::bench(label_vec, 2000, 5, [&]() {
            std::vector<std::string_view> vec(views.begin(), views.end());
            // 模拟 alib5 中间抽离 token（逐个 erase）
            for (std::size_t i = 0; i < vec.size();) {
                if (vec[i] == "--flag") {
                    vec.erase(vec.begin() + static_cast<std::ptrdiff_t>(i));
                } else {
                    ++i;
                }
            }
            std::size_t left = 0;
            for (auto sv : vec) {
                left += sv.size();
            }
            alib0::do_not_optimize(left);
        }, 10));
    };

    std::vector<alib0::BenchmarkResults> results;
    run_pair(16,  "TokenStream BitSet (16 tok)",  "vector::erase (16 tok)",  results);
    run_pair(64,  "TokenStream BitSet (64 tok)",  "vector::erase (64 tok)",  results);
    run_pair(256, "TokenStream BitSet (256 tok)", "vector::erase (256 tok)", results);

    auto tbl = alib0::table::make_table(results);
    std::printf("\n%s\n", tbl.str().c_str());
}

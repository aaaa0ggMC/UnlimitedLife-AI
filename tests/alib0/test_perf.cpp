#include <alib0/perf.h>
#include <gtest/gtest.h>

#include <format>
#include <string>

TEST(Alib0Perf, NormalizeElapseUnits) {
    auto [v_ns, u_ns] = alib0::normalize_elapse(0.0005);
    EXPECT_EQ(u_ns, "ns");
    EXPECT_NEAR(v_ns, 500.0, 1e-6);

    auto [v_us, u_us] = alib0::normalize_elapse(0.25);
    EXPECT_EQ(u_us, "us");
    EXPECT_NEAR(v_us, 250.0, 1e-6);

    auto [v_ms, u_ms] = alib0::normalize_elapse(12.5);
    EXPECT_EQ(u_ms, "ms");
    EXPECT_NEAR(v_ms, 12.5, 1e-6);

    auto [v_s, u_s] = alib0::normalize_elapse(2500.0);
    EXPECT_EQ(u_s, "s");
    EXPECT_NEAR(v_s, 2.5, 1e-6);
}

TEST(Alib0Perf, CalculateAndFormatter) {
    alib0::BenchmarkResults rs("sample_suite");
    rs.results.push_back({10.0, 100});
    rs.results.push_back({20.0, 100});

    const auto info = rs.calculate();
    EXPECT_EQ(info.times, 200u);
    EXPECT_DOUBLE_EQ(info.sum, 30.0);
    EXPECT_NEAR(info.global_aver, 0.15, 1e-9);
    EXPECT_NEAR(info.shortest_avg, 0.10, 1e-9);
    EXPECT_NEAR(info.longest_avg, 0.20, 1e-9);
    EXPECT_GT(info.stddev, 0.0);
    EXPECT_GT(info.cv, 0.0);

    const std::string formatted = std::format("{}", rs);
    EXPECT_NE(formatted.find("sample_suite"), std::string::npos);
    EXPECT_NE(formatted.find("RunTimes"), std::string::npos);
    EXPECT_NE(formatted.find("200"), std::string::npos);

    const std::string single = std::format("{}", rs.results[0]);
    EXPECT_NE(single.find("TimeCost"), std::string::npos);
    EXPECT_NE(single.find("100"), std::string::npos);
}

TEST(Alib0Perf, BenchVoidAndReturnCallable) {
    int counter = 0;
    auto r1 = alib0::bench("void_inc", 1000, 3, [&]() {
        ++counter;
    }, 5);
    EXPECT_EQ(r1.m_name, "void_inc");
    EXPECT_EQ(r1.results.size(), 3u);
    EXPECT_GT(counter, 3000);

    auto r2 = alib0::bench("ret_mul", 1000, 3, [x = 1]() mutable {
        x = x * 3 + 1;
        return x;
    }, 5);
    EXPECT_EQ(r2.m_name, "ret_mul");
    EXPECT_EQ(r2.results.size(), 3u);
    EXPECT_FALSE(std::format("{}", r2).empty());
}

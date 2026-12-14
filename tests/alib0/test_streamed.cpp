#include <alib0/log.h>
#include <alib0/perf.h>
#include <gtest/gtest.h>

#include <iostream>
#include <string>
#include <type_traits>
#include <vector>

namespace {

    struct TestVec3 {
        int x = 0;
        int y = 0;
        int z = 0;
    };

    struct CountedForward {
        int* calls = nullptr;

        template<class Context>
        Context&& self_forward(Context&& ctx) const {
            if (calls != nullptr) {
                ++(*calls);
            }
            return std::move(ctx) << "counted";
        }
    };

}

template<>
struct alib0::LogSelfForward<TestVec3> {
    static constexpr bool enabled = true;

    template<class Context>
    static Context&& forward(Context&& ctx, const TestVec3& v) {
        return std::move(ctx) << "(" << v.x << ", " << v.y << ", " << v.z << ")";
    }
};

// 编译期类型安全检查：precision 仅接受浮点，hex 仅接受非 bool 整数
template<class T>
concept CanPrecision = requires(T&& v) { std::forward<T>(v) | alib0::log::precision(2); };
template<class T>
concept CanHex = requires(T&& v) { std::forward<T>(v) | alib0::log::hex(); };

static_assert(CanPrecision<double&>);
static_assert(CanPrecision<float>);
static_assert(!CanPrecision<int>);
static_assert(!CanPrecision<const char*>);
static_assert(CanHex<int&>);
static_assert(CanHex<std::uint64_t>);
static_assert(!CanHex<double>);
static_assert(!CanHex<bool>);

// 左右值推导检查：左值借用引用，右值按值持有，且嵌套/管道自动合并为单层 Styled<T>
static_assert(std::is_same_v<decltype(alib0::log::omit(std::declval<std::string&>(), 5)), alib0::log::Styled<std::string&>>);
static_assert(std::is_same_v<decltype(alib0::log::omit(std::declval<const std::string&>(), 5)), alib0::log::Styled<const std::string&>>);
static_assert(std::is_same_v<decltype(alib0::log::omit(std::string("tmp"), 5)), alib0::log::Styled<std::string>>);
static_assert(std::is_same_v<
    decltype(3.14 | alib0::log::precision(2) | alib0::log::showpos() | alib0::log::internal_pad(10, '0')),
    alib0::log::Styled<double>
>);
static_assert(std::is_same_v<
    decltype(alib0::log::center(alib0::log::precision(3.14, 2), 10, '.')),
    alib0::log::Styled<double>
>);

TEST(Alib0Streamed, BasicChainingAndTerminators) {
    alib0::LogSystemConfig cfg;
    cfg.consumer_count = 0;
    alib0::LogSystem sys(cfg);

    std::vector<std::pair<int, std::string>> entries;
    sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) {
        entries.emplace_back(rec.level, std::string(rec.body));
    });

    alib0::Logger log(sys, "Stream");
    EXPECT_TRUE(log << "Worker " << 100 << " status: " << true << '!' << alib0::endlog);
    EXPECT_TRUE(log(alib0::LogLevel::Warn) << "pi=" << 3.5 << alib0::fls);
    EXPECT_TRUE(log(alib0::LogLevel::Error) << "via endl" << std::endl);
    EXPECT_TRUE((log(alib0::LogLevel::Debug) << "via pipe") | alib0::fls);

    // 空流不上传
    EXPECT_FALSE(log() << alib0::endlog);

    ASSERT_EQ(entries.size(), 4u);
    EXPECT_EQ(entries[0].first, static_cast<int>(alib0::LogLevel::Info));
    EXPECT_EQ(entries[0].second, "Worker 100 status: true!");
    EXPECT_EQ(entries[1].first, static_cast<int>(alib0::LogLevel::Warn));
    EXPECT_EQ(entries[1].second, "pi=3.5");
    EXPECT_EQ(entries[2].first, static_cast<int>(alib0::LogLevel::Error));
    EXPECT_EQ(entries[2].second, "via endl");
    EXPECT_EQ(entries[3].first, static_cast<int>(alib0::LogLevel::Debug));
    EXPECT_EQ(entries[3].second, "via pipe");
}

TEST(Alib0Streamed, NonIntrusiveLogSelfForwardAndManipulators) {
    alib0::LogSystemConfig cfg;
    cfg.consumer_count = 0;
    alib0::LogSystem sys(cfg);

    std::vector<std::string> bodies;
    sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) {
        bodies.emplace_back(rec.body);
    });

    alib0::Logger log(sys, "Ext");
    TestVec3 pos { 1, 2, 3 };
    const double pi = 3.1415926;
    const int n = 255;
    std::string long_s = "abcdefghij";

    log << "pos=" << pos << alib0::endlog;
    log << alib0::log::precision(pi, 2) << " " << alib0::log::precision(2.71828, 3) << alib0::endlog;
    log << alib0::log::hex(n, true, true) << " " << alib0::log::bin(10, true) << " " << alib0::log::oct(64, true) << alib0::endlog;
    log << alib0::log::pad("hi", 5, '.') << "|" << alib0::log::pad(42, 4, '0', true) << alib0::endlog;
    log << alib0::log::omit(long_s, 4) << " " << alib0::log::omit(std::string("1234567"), 3, "~") << alib0::endlog;
    log << alib0::log::quote(pos) << " " << "abcde" << alib0::log::erase(2) << "!" << alib0::endlog;
    // 合并特性：管道与嵌套自动扁平化、internal 对齐、千分位、居中、转义、noboolalpha
    log << (pi | alib0::log::precision(2) | alib0::log::showpos() | alib0::log::internal_pad(8, '0')) << " "
        << (n | alib0::log::hex(true) | alib0::log::upper() | alib0::log::internal_pad(6, '0')) << alib0::endlog;
    log << (1234567 | alib0::log::group(',')) << " "
        << alib0::log::center("OK", 6, '-') << " "
        << (true | alib0::log::noboolalpha()) << " "
        << ("a\nb\t\"c" | alib0::log::escape() | alib0::log::quote()) << alib0::endlog;

    ASSERT_EQ(bodies.size(), 8u);
    EXPECT_EQ(bodies[0], "pos=(1, 2, 3)");
    EXPECT_EQ(bodies[1], "3.14 2.718");
    EXPECT_EQ(bodies[2], "0XFF 0b1010 0o100");
    EXPECT_EQ(bodies[3], "hi...|0042");
    EXPECT_EQ(bodies[4], "abcd... 123~");
    EXPECT_EQ(bodies[5], "\"(1, 2, 3)\" abc!");
    EXPECT_EQ(bodies[6], "+0003.14 0X00FF");
    EXPECT_EQ(bodies[7], "1,234,567 --OK-- 1 \"a\\nb\\t\\\"c\"");
}

TEST(Alib0Streamed, EarlyPruningSkipsSelfForwardAndDoubleUploadReportsError) {
    alib0::LogSystemConfig cfg;
    cfg.consumer_count = 0;
    alib0::LogSystem sys(cfg);

    alib0::Logger log(sys, "Prune", alib0::LogLevel::Info, [](int lvl) {
        return lvl >= static_cast<int>(alib0::LogLevel::Error);
    });

    int calls = 0;
    EXPECT_FALSE(log(alib0::LogLevel::Info) << CountedForward{&calls} << alib0::endlog);
    EXPECT_EQ(calls, 0);

    EXPECT_TRUE(log(alib0::LogLevel::Error) << CountedForward{&calls} << alib0::endlog);
    EXPECT_EQ(calls, 1);

    // 重复 upload 上报 ContextAlreadyUsed
    alib0::Error err;
    auto ctx = log(alib0::LogLevel::Error) << "once";
    EXPECT_TRUE(std::move(ctx).upload(alib0::Reporter(err)));
    EXPECT_FALSE(err.has_error());
    EXPECT_FALSE(std::move(ctx).upload(alib0::Reporter(err)));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorLog::ContextAlreadyUsed));
}

TEST(Alib0Streamed, ErrorAndPerfDuckTypedSelfForward) {
    alib0::LogSystemConfig cfg;
    cfg.consumer_count = 0;
    alib0::LogSystem sys(cfg);

    std::vector<std::string> bodies;
    sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) {
        bodies.emplace_back(rec.body);
    });
    alib0::Logger log(sys, "Fwd");

    alib0::Error err;
    alib0::Reporter rep(err);
    rep.report(404, "missing asset");
    alib0::CodeWithLocation cwl(500);

    alib0::BenchmarkResults br("mini_bench");
    br.results.push_back({1.5, 100});

    log << cwl << alib0::endlog;
    log << err[0] << alib0::endlog;
    log << err << alib0::endlog;
    log << br.results[0] << alib0::endlog;
    log << br << alib0::endlog;

    ASSERT_EQ(bodies.size(), 5u);
    EXPECT_NE(bodies[0].find("[Code 500 at "), std::string::npos);
    EXPECT_NE(bodies[1].find("missing asset"), std::string::npos);
    EXPECT_NE(bodies[2].find("#0\n"), std::string::npos);
    EXPECT_NE(bodies[3].find("RunTimes"), std::string::npos);
    EXPECT_NE(bodies[4].find("mini_bench"), std::string::npos);
    EXPECT_NE(std::format("{}", cwl).find("[Code 500 at "), std::string::npos);
}

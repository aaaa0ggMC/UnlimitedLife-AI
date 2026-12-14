#include <alib0/log.h>
#include <gtest/gtest.h>

#include <iostream>
#include <string>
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
    log << "pos=" << pos << alib0::endlog;
    log << alib0::log_tfmt("{:.2f}") << 3.14159 << " next=" << 7 << alib0::endlog;
    log << alib0::log_fmt("[{}:{}]") << alib0::couple("k", 42) << alib0::endlog;
    log << "abcde" << alib0::log_erase(2) << "!" << alib0::endlog;
    log << alib0::log_tfmt("{bad_fmt") << 1 << alib0::endlog;

    ASSERT_EQ(bodies.size(), 5u);
    EXPECT_EQ(bodies[0], "pos=(1, 2, 3)");
    EXPECT_EQ(bodies[1], "3.14 next=7");
    EXPECT_EQ(bodies[2], "[k:42]");
    EXPECT_EQ(bodies[3], "abc!");
    EXPECT_EQ(bodies[4], alib0::error_failed_format_message);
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

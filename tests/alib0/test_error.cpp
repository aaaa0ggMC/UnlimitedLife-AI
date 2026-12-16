#include <alib0/error.h>
#include <alib0/terminate.h>
#include <gtest/gtest.h>

#include <cerrno>
#include <cstdio>
#include <format>
#include <stdexcept>
#include <string>
#include <type_traits>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace {

    enum class SampleErr : std::int64_t {
        Ok = 0,
        InvalidArg = 1001,
        FatalIo = 2002
    };

    std::string read_tmpfile(FILE* fp) {
        std::rewind(fp);
        std::string out;
        char buf[512];
        while (std::size_t n = std::fread(buf, 1, sizeof(buf), fp)) {
            out.append(buf, n);
        }
        return out;
    }

}

static_assert(!std::is_copy_constructible_v<alib0::Error>);
static_assert(!std::is_copy_assignable_v<alib0::Error>);
static_assert(std::is_move_constructible_v<alib0::Error>);
static_assert(std::is_move_assignable_v<alib0::Error>);
static_assert(!std::is_constructible_v<alib0::Reporter, alib0::Error&&>);
static_assert(!std::is_constructible_v<alib0::Reporter, const alib0::Error&>);

TEST(Alib0Error, CodeOnlyReportAndLocation) {
    alib0::Error err;
    EXPECT_FALSE(err.has_error());
    EXPECT_FALSE(static_cast<bool>(err));
    EXPECT_TRUE(err.empty());
    EXPECT_EQ(err.size(), 0u);

    alib0::Reporter rep(err);
    EXPECT_TRUE(rep.has_host());

    const std::uint_least32_t expected_line = __LINE__ + 1;
    rep.report(42);

    EXPECT_TRUE(err.has_error());
    EXPECT_TRUE(static_cast<bool>(err));
    EXPECT_EQ(err.size(), 1u);
    EXPECT_EQ(err.critical_size(), 0u);
    EXPECT_EQ(err.valid_message_count, 0u);
    EXPECT_EQ(err[0].code, 42);
    EXPECT_TRUE(err[0].message.empty());
    EXPECT_FALSE(err[0].critical);
    EXPECT_EQ(err[0].location.line(), expected_line);
}

TEST(Alib0Error, EnumCodeImplicitConversion) {
    alib0::Error err;
    alib0::Reporter rep(err);

    rep.report(SampleErr::InvalidArg, "bad parameter");
    rep.report<true>(SampleErr::FatalIo, "fd={} failed", 7);

    ASSERT_EQ(err.size(), 2u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(SampleErr::InvalidArg));
    EXPECT_EQ(err[0].message, "bad parameter");
    EXPECT_FALSE(err[0].critical);

    EXPECT_EQ(err[1].code, static_cast<std::int64_t>(SampleErr::FatalIo));
    EXPECT_EQ(err[1].message, "fd=7 failed");
    EXPECT_TRUE(err[1].critical);
}

TEST(Alib0Error, PlainAndFormattedMessages) {
    alib0::Error err;
    alib0::Reporter rep(err);

    rep.report(1, std::string_view{});
    EXPECT_EQ(err.valid_message_count, 0u);
    EXPECT_TRUE(err[0].message.empty());

    rep.report(2, "plain message");
    EXPECT_EQ(err.valid_message_count, 1u);
    EXPECT_EQ(err[1].message, "plain message");

    rep.report(3, "x={}, y={:.2f}", 10, 3.14159);
    EXPECT_EQ(err.valid_message_count, 2u);
    EXPECT_EQ(err[2].message, "x=10, y=3.14");
}

TEST(Alib0Error, DynamicFormatAndFormatErrorRecovery) {
    alib0::Error err;
    alib0::Reporter rep(err);

    rep.report_dynamic(1, "hello {} #{}", "alib0", 99);
    rep.report_dynamic(2, "bad {invalid}", 99);
    int neg_width = -5;
    rep.report(3, "{:{}}", 42, neg_width);

    ASSERT_EQ(err.size(), 3u);
    EXPECT_EQ(err[0].message, "hello alib0 #99");
    EXPECT_EQ(err[1].message, alib0::error_failed_format_message);
    EXPECT_EQ(err[2].message, alib0::error_failed_format_message);
}

TEST(Alib0Error, CriticalTrackingAndViews) {
    alib0::Error err;
    alib0::Reporter rep(err);

    rep.report(10, "normal 1");
    rep.report<true>(20, "crit 1");
    rep.report(30, "normal 2");
    rep.report<true>(40, "crit 2");

    EXPECT_EQ(err.size(), 4u);
    EXPECT_EQ(err.critical_size(), 2u);
    EXPECT_TRUE(err.has_critical());

    std::vector<std::int64_t> crit_codes;
    for (const auto& rec : err.critical_records()) {
        EXPECT_TRUE(rec.critical);
        crit_codes.push_back(rec.code);
    }
    ASSERT_EQ(crit_codes.size(), 2u);
    EXPECT_EQ(crit_codes[0], 20);
    EXPECT_EQ(crit_codes[1], 40);

    const alib0::Error& cerr = err;
    std::size_t const_count = 0;
    for (const auto& rec : cerr.critical_records()) {
        EXPECT_TRUE(rec.critical);
        ++const_count;
    }
    EXPECT_EQ(const_count, 2u);
}

TEST(Alib0Error, ClearReusesMessageSlots) {
    alib0::Error err;
    alib0::Reporter rep(err);

    const std::string long_msg(128, 'A');
    for (int i = 0; i < 8; ++i) {
        rep.report(i, "{}:{}", i, long_msg);
    }
    ASSERT_EQ(err.record_messages.size(), 8u);
    const std::size_t cap0 = err.record_messages[0].capacity();

    err.clear();
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(err.size(), 0u);
    EXPECT_EQ(err.critical_size(), 0u);
    EXPECT_EQ(err.valid_message_count, 0u);
    EXPECT_EQ(err.record_messages.size(), 8u);

    for (int i = 0; i < 8; ++i) {
        rep.report(i + 100, "reused-{}", i);
    }
    EXPECT_EQ(err.record_messages.size(), 8u);
    EXPECT_GE(err.record_messages[0].capacity(), cap0);
    EXPECT_EQ(err[0].message, "reused-0");

    err.clear();
    err.shrink_to_fit();
    EXPECT_EQ(err.record_messages.size(), 0u);
}

TEST(Alib0Error, MoveSemanticsPreservesViews) {
    alib0::Error src;
    alib0::Reporter rep(src);

    const std::string long_msg(200, 'Z');
    rep.report(1, "sso");
    rep.report<true>(2, "{}", long_msg);

    alib0::Error dst(std::move(src));
    EXPECT_FALSE(src.has_error());
    EXPECT_EQ(src.valid_message_count, 0u);

    ASSERT_EQ(dst.size(), 2u);
    EXPECT_EQ(dst[0].message, "sso");
    EXPECT_EQ(dst[1].message, long_msg);
    EXPECT_TRUE(dst.has_critical());

    alib0::Error dst2;
    dst2 = std::move(dst);
    ASSERT_EQ(dst2.size(), 2u);
    EXPECT_EQ(dst2[0].message, "sso");
    EXPECT_EQ(dst2[1].message, long_msg);
}

TEST(Alib0Error, ReportExceptionAndErrno) {
    alib0::Error err;
    alib0::Reporter rep(err);

    std::runtime_error ex("std boom");
    rep.report_exception(500, ex);
    rep.report_errno(ENOENT);
    rep.report_errno(EAGAIN);

    ASSERT_EQ(err.size(), 3u);
    EXPECT_EQ(err[0].code, 500);
    EXPECT_EQ(err[0].message, "std boom");

    EXPECT_EQ(err[1].code, ENOENT);
    EXPECT_FALSE(err[1].message.empty());

    EXPECT_EQ(err[2].code, EAGAIN);
    EXPECT_TRUE(err[2].message.empty());
}

TEST(Alib0Error, UnhostedPoliciesOutputAndException) {
    // 1. All Skip
    alib0::Reporter silent(alib0::Reporter::Config {
        .abort = alib0::Reporter::Config::Skip,
        .exception = alib0::Reporter::Config::Skip,
        .output = alib0::Reporter::Config::Skip,
        .output_target = nullptr
    });
    EXPECT_FALSE(silent.has_host());
    EXPECT_FALSE(silent.will_handle<false>());
    EXPECT_FALSE(silent.will_handle<true>());
    EXPECT_NO_THROW(silent.report(1, "ignored {}", 123));
    EXPECT_NO_THROW(silent.report<true>(2, "ignored crit"));

    // 2. Output to FILE* + exception IfCritical
    FILE* tmp = std::tmpfile();
    ASSERT_NE(tmp, nullptr);

    alib0::Reporter rep(alib0::Reporter::Config {
        .abort = alib0::Reporter::Config::Skip,
        .exception = alib0::Reporter::Config::IfCritical,
        .output = alib0::Reporter::Config::Always,
        .output_target = tmp
    });

    EXPECT_NO_THROW(rep.report(77, "warn msg {}", "abc"));
    std::string out1 = read_tmpfile(tmp);
    EXPECT_NE(out1.find("Code       : 77"), std::string::npos);
    EXPECT_NE(out1.find("Message    : warn msg abc"), std::string::npos);
    EXPECT_NE(out1.find("StackTrace :"), std::string::npos);

    try {
        rep.report<true>(88, "fatal msg {}", 42);
        FAIL() << "Expected alib0::ErrorException";
    } catch (const alib0::ErrorException& e) {
        EXPECT_EQ(e.code, 88);
        std::string what = e.what();
        EXPECT_NE(what.find("Code       : 88"), std::string::npos);
        EXPECT_NE(what.find("Message    : fatal msg 42"), std::string::npos);
    }

    std::fclose(tmp);
}

TEST(Alib0Error, UnhostedAbortPolicyDeathTest) {
    alib0::Reporter rep(alib0::Reporter::Config {
        .abort = alib0::Reporter::Config::IfCritical,
        .exception = alib0::Reporter::Config::Skip,
        .output = alib0::Reporter::Config::Skip,
        .output_target = nullptr
    });
    EXPECT_NO_THROW(rep.report(1, "non-critical"));
    auto trigger_abort = [&]() {
#if defined(__unix__) || defined(__APPLE__)
        rlimit rl {};
        setrlimit(RLIMIT_CORE, &rl);
#endif
        rep.report<true>(2, "abort now");
    };
    EXPECT_DEATH(trigger_abort(), "");
}

TEST(Alib0Error, FormatterOutput) {
    alib0::Error err;
    EXPECT_TRUE(std::format("{}", err).empty());

    alib0::Reporter rep(err);
    rep.report(1);
    rep.report<true>(2, "critical failure");

    const std::string formatted = std::format("{}", err);
    EXPECT_NE(formatted.find("#0\n"), std::string::npos);
    EXPECT_NE(formatted.find("|Code       : 1"), std::string::npos);
    EXPECT_NE(formatted.find("|Message    : <no message>"), std::string::npos);
    EXPECT_NE(formatted.find("@1\n"), std::string::npos);
    EXPECT_NE(formatted.find("|Code       : 2"), std::string::npos);
    EXPECT_NE(formatted.find("|Message    : critical failure"), std::string::npos);

    const std::string single = std::format("{}", err[1]);
    EXPECT_NE(single.find("|Code       : 2"), std::string::npos);
    EXPECT_NE(single.find("|Message    : critical failure"), std::string::npos);
}

TEST(Alib0Terminate, ThrowModeHookAndDiagnostics) {
    alib0::ScopedTerminateAction scoped(alib0::TerminateAction::Throw);
    FILE* prev_out = alib0::set_panic_output_target(nullptr);

    static std::string captured_msg;
    static std::string captured_file;
    static std::uint_least32_t captured_line = 0;
    captured_msg.clear();
    captured_file.clear();
    captured_line = 0;

    auto prev_handler = alib0::set_panic_handler([](const alib0::PanicInfo& info) noexcept {
        captured_msg = std::string(info.message);
        captured_file = info.location.file_name();
        captured_line = info.location.line();
    });

    EXPECT_NO_THROW(alib0::panic_if(false, "should not fire"));
    EXPECT_NO_THROW(alib0::panicf_if(false, "nope {}", 1));
    EXPECT_NO_THROW(alib0::vpanicf_if(false, "nope {}", 2));

    try {
        alib0::panicf("deliberate panic code={} tag={}", 42, "gpu");
        FAIL() << "Expected alib0::PanicException";
    } catch (const alib0::PanicException& e) {
        EXPECT_EQ(e.message(), "deliberate panic code=42 tag=gpu");
        EXPECT_FALSE(e.stacktrace().empty());
        EXPECT_NE(std::string_view(e.what()).find("ALIB0 PANIC"), std::string_view::npos);
        EXPECT_NE(std::string_view(e.what()).find("test_error.cpp"), std::string_view::npos);
        EXPECT_EQ(captured_msg, "deliberate panic code=42 tag=gpu");
        EXPECT_NE(captured_file.find("test_error.cpp"), std::string::npos);
        EXPECT_GT(captured_line, 0u);
    }

    try {
        std::string dyn_fmt = "runtime fmt {}";
        alib0::vpanicf(dyn_fmt, 99);
        FAIL() << "Expected alib0::PanicException";
    } catch (const alib0::PanicException& e) {
        EXPECT_EQ(e.message(), "runtime fmt 99");
    }

    EXPECT_THROW(alib0::unreachable("bad branch"), alib0::PanicException);

    // Test $cond(expr) embeds condition expression text
    const int a = 2, b = 3;
    EXPECT_NO_THROW(alib0::panicf_if($cond(a + b == 99), "should not fire"));
    try {
        alib0::panicf_if($cond(a + b == 5), "sum matched {}", a + b);
        FAIL() << "Expected alib0::PanicException";
    } catch (const alib0::PanicException& e) {
        EXPECT_EQ(e.message(), "sum matched 5");
        EXPECT_EQ(e.condition(), "a + b == 5");
        EXPECT_NE(std::string_view(e.what()).find("Condition: a + b == 5"), std::string_view::npos);
    }

    // Test $debug_cond(expr): in release (NDEBUG) it short-circuits without evaluating side effects
    int debug_evals = 0;
    [[maybe_unused]] auto side_effect_cond = [&]() { ++debug_evals; return true; };
#ifdef NDEBUG
    EXPECT_NO_THROW(alib0::panicf_debug($debug_cond(side_effect_cond()), "release skipped"));
    EXPECT_EQ(debug_evals, 0);
#else
    EXPECT_THROW(alib0::panicf_debug($debug_cond(side_effect_cond()), "debug fired"), alib0::PanicException);
    EXPECT_EQ(debug_evals, 1);
#endif

    (void)alib0::set_panic_handler(prev_handler);
    (void)alib0::set_panic_output_target(prev_out);
}

TEST(Alib0Terminate, DefaultAbortDeathTest) {
    EXPECT_EQ(alib0::get_terminate_action(), alib0::TerminateAction::Abort);
    auto trigger = []() {
#if defined(__unix__) || defined(__APPLE__)
        rlimit rl {};
        setrlimit(RLIMIT_CORE, &rl);
#endif
        alib0::panicf("fatal abort test {}", 777);
    };
    EXPECT_DEATH(trigger(), "ALIB0 PANIC");
}

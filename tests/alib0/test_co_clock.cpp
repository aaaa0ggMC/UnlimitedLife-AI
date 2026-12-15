#include <alib0/clock.h>
#include <alib0/co.h>
#include <alib0/extra/table.h>
#include <alib0/perf.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <format>
#include <generator>
#include <thread>
#include <vector>

namespace {

    std::generator<int> count_up(int n, int& counter) {
        for (int i = 1; i <= n; ++i) {
            counter += i;
            co_yield i;
        }
    }

    std::generator<int> infinite_counter(int& ticks) {
        while (true) {
            ++ticks;
            co_yield ticks;
        }
    }

} // namespace

TEST(Alib0CoClock, TaskWaitUntilSignalWaitGroupAndError) {
    using namespace alib0::co;

    static_assert(CanUntil<Signal>);
    static_assert(CanUntil<WaitGroup>);
    static_assert(CanUntil<RepetitiveWork>);
    static_assert(CanUntil<ThreadingWork>);
    static_assert(CanUntil<alib0::Trigger>);
    static_assert(CanUntil<alib0::RateLimiter>);
    static_assert(CanUntil<alib0::Timer>);

    // 1. Task 正常推进与耗尽报错（通过 Reporter，不崩溃）
    int sum = 0;
    Task t(count_up(3, sum));
    EXPECT_TRUE(t.should_next());
    EXPECT_TRUE(t.next());  // yield 1
    EXPECT_EQ(t.value(), 1);
    EXPECT_TRUE(t.next());  // yield 2
    EXPECT_EQ(t.value(), 2);
    EXPECT_TRUE(t.next());  // yield 3
    EXPECT_EQ(t.value(), 3);
    EXPECT_FALSE(t.next()); // co_return
    EXPECT_FALSE(t.should_next());
    EXPECT_EQ(sum, 6);

    alib0::Error err;
    EXPECT_FALSE(t.next(alib0::Reporter(err)));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorCo::TaskExpired));

    // 2. WaitGroup + wait_until + Signal + Race + All
    WaitGroup wg;
    int ticks = 0;
    Task idle(infinite_counter(ticks));
    {
        std::jthread worker([guard = wg.make_guard()]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        });
        ASSERT_TRUE(wait_until(idle, wg));
    }
    EXPECT_GT(ticks, 0);
    EXPECT_TRUE(wg.ready());
    EXPECT_TRUE(wg.reset());

    // Race / any：Signal 立刻就绪 vs 5s Timer -> Signal 胜出（index 0）
    Signal sig;
    sig.fire();
    alib0::Timer long_timer(5000.0);
    auto winner = any(idle, sig, long_timer);
    ASSERT_TRUE(winner.has_value());
    EXPECT_EQ(*winner, 0u);

    // All：全部就绪
    Signal sig2;
    sig2.fire();
    All all_cond(sig, sig2);
    EXPECT_TRUE(all_cond.until());
}

TEST(Alib0CoClock, CombineTasksWithAndWithoutOnErrAndWorkers) {
    using namespace alib0::co;

    // 1. combine_tasks 合并多个有限任务，自然结束不崩溃
    int a = 0, b = 0;
    auto combined = combine_tasks(Task(count_up(2, a)), Task(count_up(4, b)));
    int steps = 0;
    while (combined.should_next()) {
        combined.next();
        ++steps;
    }
    EXPECT_EQ(a, 3);
    EXPECT_EQ(b, 10);
    EXPECT_GE(steps, 4);

    // 2. combine_tasks + OnErr 兜底任务
    int primary_sum = 0;
    int fallback_ticks = 0;
    auto with_fb = combine_tasks(
        OnErr(infinite_counter(fallback_ticks)),
        Task(count_up(2, primary_sum))
    );
    for (int i = 0; i < 6; ++i) {
        ASSERT_TRUE(with_fb.should_next());
        with_fb.next();
    }
    EXPECT_EQ(primary_sum, 3);
    EXPECT_GT(fallback_ticks, 0);

    // 3. ThreadingWork & RepetitiveWork
    std::atomic<int> bg_done { 0 };
    ThreadingWork tw([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        bg_done.store(1, std::memory_order_release);
    });
    Task nap_task(alib0::nap0());
    ASSERT_TRUE(wait_until(nap_task, tw));
    EXPECT_EQ(bg_done.load(std::memory_order_acquire), 1);

    std::atomic<int> rep_count { 0 };
    RepetitiveWork rw([&]() {
        rep_count.fetch_add(1, std::memory_order_relaxed);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(6));
    rw.cancel();
    rw.wait();
    EXPECT_TRUE(rw.until());
    EXPECT_GT(rep_count.load(std::memory_order_relaxed), 0);
}

TEST(Alib0CoClock, ClockPauseResumeTriggerRateLimiterTimerAndBench) {
    // 1. Clock 分段计时 + pause / resume / clear_offset / format
    alib0::Clock clk(true);
    EXPECT_EQ(clk.status(), alib0::Clock::Status::Running);
    std::this_thread::sleep_for(std::chrono::milliseconds(8));
    clk.pause();
    EXPECT_EQ(clk.status(), alib0::Clock::Status::Paused);
    const double paused_ms = clk.get_all();
    EXPECT_GE(paused_ms, 5.0);
    std::this_thread::sleep_for(std::chrono::milliseconds(8));
    // 暂停期间累计时间不再增长
    EXPECT_DOUBLE_EQ(clk.get_all(), paused_ms);

    clk.resume();
    clk.clear_offset();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    EXPECT_GT(clk.get_all(), paused_ms);
    EXPECT_GE(clk.get_offset(), 2.0);
    EXPECT_NE(std::format("{}", clk).find("Clock(all="), std::string::npos);

    clk.stop();
    EXPECT_EQ(clk.status(), alib0::Clock::Status::Stopped);
    EXPECT_DOUBLE_EQ(clk.get_all(), 0.0);

    // 2. Timer + RateLimiter 在空闲期间推进协同任务
    int timer_ticks = 0;
    alib0::co::Task timer_task(infinite_counter(timer_ticks));
    alib0::Timer timer(5.0);
    timer.wait(timer_task);
    EXPECT_GT(timer_ticks, 0);

    int fps_ticks = 0;
    alib0::co::Task fps_task(infinite_counter(fps_ticks));
    alib0::RateLimiter limiter(200.0); // 5ms / frame
    limiter.wait(fps_task);
    EXPECT_GT(fps_ticks, 0);

    // 3. 性能基准测试（使用 alib0::bench）
    int bench_ticks = 0;
    alib0::co::Task bench_task(infinite_counter(bench_ticks));
    alib0::Clock bclk(true);
    alib0::Trigger btrig(bclk, 1e9);

    std::vector<alib0::BenchmarkResults> results;
    results.push_back(alib0::bench("co::Task::next() (generator)", 5000, 5, [&]() {
        bench_task.next();
    }, 10));
    results.push_back(alib0::bench("Clock::now()", 5000, 5, [&]() {
        auto p = bclk.now();
        alib0::do_not_optimize(p.first);
    }, 10));
    results.push_back(alib0::bench("Trigger::test()", 5000, 5, [&]() {
        bool hit = btrig.test();
        alib0::do_not_optimize(hit);
    }, 10));

    auto tbl = alib0::table::make_table(results);
    std::printf("\n%s\n", tbl.str().c_str());
}

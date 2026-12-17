#include <alib0/log.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

    struct DropKeywordFilter : public alib0::LogFilter {
        std::string keyword;
        explicit DropKeywordFilter(std::string kw) : keyword(std::move(kw)) {}

        bool filter(alib0::LogRecord& rec) override {
            return rec.body.find(keyword) == std::pmr::string::npos;
        }
    };

}

TEST(Alib0Log, SyncBasicFormattingAndDynamicRecovery) {
    alib0::LogSystemConfig cfg;
    cfg.consumer_count = 0;
    alib0::LogSystem sys(cfg);

    std::vector<std::string> out1;
    std::vector<std::string> out2;
    sys.add_mod<alib0::CallbackTarget>("cb1", [&](alib0::LogRecord& rec) {
        out1.emplace_back(rec.gen_composed());
    });
    sys.add_mod<alib0::CallbackTarget>("cb2", [&](alib0::LogRecord& rec) {
        out2.emplace_back(rec.gen_composed());
    });

    alib0::Logger log(sys, "Render");
    EXPECT_TRUE(log.info("started"));
    EXPECT_TRUE(log.warn("fps={}", 144));

    alib0::Error err;
    EXPECT_TRUE(log.log_dynamic(alib0::LogLevel::Error, alib0::Reporter(err), "code={}", 500));
    EXPECT_FALSE(err.has_error());

    EXPECT_FALSE(log.log_dynamic(alib0::LogLevel::Error, alib0::Reporter(err), "bad {invalid}", 500));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorLog::FormatFailed));

    ASSERT_EQ(out1.size(), 3u);
    ASSERT_EQ(out2.size(), 3u);
    EXPECT_NE(out1[0].find("[INFO][Render]"), std::string::npos);
    EXPECT_NE(out1[0].find(":started\n"), std::string::npos);
    EXPECT_NE(out1[1].find("[WARN][Render]"), std::string::npos);
    EXPECT_NE(out1[1].find(":fps=144\n"), std::string::npos);
    EXPECT_EQ(out1[2], out2[2]);

    // 验证 disable_extra_information 在多 Target 下不会重复追加换行符
    alib0::LogMsgConfig raw_cfg;
    raw_cfg.disable_extra_information = true;
    alib0::Logger raw_log(sys, "Raw", alib0::LogLevel::Info, nullptr, raw_cfg);
    EXPECT_TRUE(raw_log.info("plain"));
    ASSERT_EQ(out1.size(), 4u);
    EXPECT_EQ(out1[3], "plain\n");
    EXPECT_EQ(out2[3], "plain\n");
}

TEST(Alib0Log, FileTargetAndErrorReporting) {
    alib0::Error err;
    alib0::FileTarget bad("/nonexistent_dir_alib0_xyz/test.log", true, alib0::Reporter(err));
    EXPECT_FALSE(bad.is_open());
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorLog::FileOpenFailed));

    const auto tmp_path = std::filesystem::temp_directory_path() / "alib0_test_log.txt";
    std::filesystem::remove(tmp_path);

    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);
        err.clear();
        auto ft = sys.add_mod<alib0::FileTarget>("file", tmp_path.string(), false, alib0::Reporter(err));
        ASSERT_NE(ft, nullptr);
        EXPECT_TRUE(ft->is_open());
        EXPECT_FALSE(err.has_error());

        alib0::Logger log(sys, "IO");
        log.info("file line {}", 1);
        sys.flush();
    }

    std::ifstream ifs(tmp_path);
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    EXPECT_NE(content.find("[INFO][IO]"), std::string::npos);
    EXPECT_NE(content.find(":file line 1\n"), std::string::npos);
    std::filesystem::remove(tmp_path);
}

TEST(Alib0Log, LevelFilterAndCustomFilter) {
    alib0::LogSystemConfig cfg;
    cfg.consumer_count = 0;
    alib0::LogSystem sys(cfg);

    std::vector<std::string> collected;
    sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) {
        collected.emplace_back(rec.body);
    });
    sys.add_mod<alib0::LevelFilter>("lvl", alib0::LogLevel::Warn);
    sys.add_mod<DropKeywordFilter>("kw", "SECRET");

    alib0::Logger log(sys, "Sec");
    EXPECT_FALSE(log.info("below threshold"));
    EXPECT_TRUE(log.warn("keep this"));
    EXPECT_TRUE(log.error("contains SECRET token"));

    ASSERT_EQ(collected.size(), 1u);
    EXPECT_EQ(collected[0], "keep this");
}

TEST(Alib0Log, ModsLockUnlockAndNoRttiGetMod) {
    alib0::LogSystemConfig cfg;
    cfg.consumer_count = 0;
    alib0::LogSystem sys(cfg);

    EXPECT_TRUE(sys.is_mods_locked());

    std::atomic<int> count { 0 };
    auto cb = sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord&) {
        count.fetch_add(1, std::memory_order_relaxed);
    });
    ASSERT_NE(cb, nullptr);

    // 无 RTTI 类型查询
    EXPECT_EQ(sys.get_mod<alib0::CallbackTarget>("cb"), cb);
    EXPECT_EQ(sys.get_mod<alib0::FileTarget>("cb"), nullptr);
    EXPECT_NE(sys.get_mod<alib0::LogTarget>("cb"), nullptr);

    // locked 状态下禁止 remove / clear / 覆盖同名
    alib0::Error err;
    EXPECT_FALSE(sys.remove_mod<alib0::LogTarget>("cb", alib0::Reporter(err)));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorLog::ModLocked));

    err.clear();
    EXPECT_FALSE(sys.clear_targets(alib0::Reporter(err)));
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorLog::ModLocked));

    err.clear();
    EXPECT_EQ(sys.add_mod<alib0::CallbackTarget>("cb", alib0::Reporter(err), [](alib0::LogRecord&) {}), nullptr);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorLog::ModLocked));

    // locked 状态下通过 toggle(false) 停用
    alib0::Logger log(sys, "Mod");
    log.info("msg1");
    EXPECT_EQ(count.load(std::memory_order_acquire), 1);
    cb->toggle(false);
    log.info("msg2");
    EXPECT_EQ(count.load(std::memory_order_acquire), 1);
    cb->toggle(true);
    log.info("msg3");
    EXPECT_EQ(count.load(std::memory_order_acquire), 2);

    // unlock 后可移除，再 lock 切回快路径
    sys.unlock_mods();
    EXPECT_FALSE(sys.is_mods_locked());
    err.clear();
    EXPECT_TRUE(sys.remove_mod<alib0::LogTarget>("cb", alib0::Reporter(err)));
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(sys.get_mod<alib0::CallbackTarget>("cb"), nullptr);

    sys.lock_mods();
    EXPECT_TRUE(sys.is_mods_locked());
    log.info("msg4");
    EXPECT_EQ(count.load(std::memory_order_acquire), 2);
}

TEST(Alib0Log, AsyncThreadSafetyStressAndDynamicLockSwitch) {
    alib0::LogSystemConfig cfg;
    cfg.consumer_count = 2;
    cfg.fetch_message_count_max = 64;
    alib0::LogSystem sys(cfg);

    std::atomic<std::uint64_t> primary_count { 0 };
    std::atomic<std::uint64_t> aux_count { 0 };
    sys.add_mod<alib0::CallbackTarget>("primary", [&](alib0::LogRecord& rec) {
        (void)rec.gen_composed();
        primary_count.fetch_add(1, std::memory_order_relaxed);
    });
    auto aux = sys.add_mod<alib0::CallbackTarget>("aux", [&](alib0::LogRecord&) {
        aux_count.fetch_add(1, std::memory_order_relaxed);
    });

    constexpr int kProducers = 4;
    constexpr int kPerProducer = 5000;
    std::atomic<bool> done_producing { false };

    // 后台线程持续切换 toggle 与 unlock/add/remove/lock
    std::thread mutator([&]() {
        bool on = true;
        int iter = 0;
        while (!done_producing.load(std::memory_order_relaxed)) {
            on = !on;
            aux->toggle(on);
            if ((++iter % 20) == 0) {
                sys.unlock_mods();
                auto tmp = sys.add_mod<alib0::CallbackTarget>("tmp", [](alib0::LogRecord&) {});
                (void)tmp;
                sys.remove_mod<alib0::LogTarget>("tmp");
                sys.lock_mods();
            }
            std::this_thread::yield();
        }
    });

    std::vector<std::thread> producers;
    producers.reserve(kProducers);
    for (int p = 0; p < kProducers; ++p) {
        producers.emplace_back([&, p]() {
            alib0::Logger log(sys, "Worker");
            for (int i = 0; i < kPerProducer; ++i) {
                log.info("p={} i={}", p, i);
                if ((i % 1000) == 0) {
                    sys.flush_targets();
                }
            }
        });
    }

    for (auto& t : producers) {
        t.join();
    }
    done_producing.store(true, std::memory_order_relaxed);
    mutator.join();

    sys.flush();
    const auto st = sys.stats();
    EXPECT_EQ(st.dropped_messages, 0u);
    EXPECT_EQ(st.pushed_messages, static_cast<std::uint64_t>(kProducers * kPerProducer));
    EXPECT_EQ(primary_count.load(std::memory_order_acquire), static_cast<std::uint64_t>(kProducers * kPerProducer));
}

TEST(Alib0Log, LifetimeNoDoubleFreeWithReusedProducerThread) {
    // 复现 thread_local + pmr 经典陷阱：长生命周期生产者线程先后向多个短生命周期 LogSystem 写日志
    for (int round = 0; round < 5; ++round) {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 1;
        cfg.enable_back_pressure = true;
        cfg.fetch_message_count_max = 16;
        cfg.back_pressure_multiply = 1;
        alib0::LogSystem sys(cfg);

        std::atomic<std::uint64_t> received { 0 };
        sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) {
            (void)rec.gen_composed();
            received.fetch_add(1, std::memory_order_relaxed);
        });

        alib0::Logger log(sys, "Round");
        for (int i = 0; i < 500; ++i) {
            log.info("round={} msg={} payload=0123456789abcdef0123456789abcdef", round, i);
        }
        sys.flush();
        EXPECT_EQ(received.load(std::memory_order_acquire), 500u);
    }
}

TEST(Alib0Log, SpuriousAndEmptyWakeupFrequency) {
    // 1. 单消费者突发场景：验证 pending_wakeups 抑制冗余 notify 与空唤醒
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 1;
        cfg.fetch_message_count_max = 64;
        alib0::LogSystem sys(cfg);

        std::atomic<std::uint64_t> count { 0 };
        sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord&) {
            count.fetch_add(1, std::memory_order_relaxed);
        });

        alib0::Logger log(sys, "Wake1");
        constexpr int kBatches = 100;
        constexpr int kBatchSize = 50;
        for (int b = 0; b < kBatches; ++b) {
            for (int i = 0; i < kBatchSize; ++i) {
                log.info("b={} i={}", b, i);
            }
            // 让消费者有机会处理完并重新进入 cv.wait
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        sys.flush();

        const auto st = sys.stats();
        const double empty_ratio = st.cv_waits > 0
            ? static_cast<double>(st.empty_wakeups) / static_cast<double>(st.cv_waits)
            : 0.0;
        std::printf(
            "[Wakeup 1C] pushed=%llu processed=%llu waits=%llu notifies=%llu empty_wakeups=%llu (%.2f%%)\n",
            static_cast<unsigned long long>(st.pushed_messages),
            static_cast<unsigned long long>(st.processed_messages),
            static_cast<unsigned long long>(st.cv_waits),
            static_cast<unsigned long long>(st.cv_notifies),
            static_cast<unsigned long long>(st.empty_wakeups),
            empty_ratio * 100.0
        );
        EXPECT_EQ(count.load(std::memory_order_acquire), static_cast<std::uint64_t>(kBatches * kBatchSize));
        // 单消费者下空唤醒应极低（仅可能来自 OS 偶发真实虚假唤醒）
        EXPECT_LE(st.empty_wakeups, 5u);
    }

    // 2. 多消费者突发场景（4 消费者）：验证 pending_wakeups 将空唤醒率控制在低水平
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 4;
        cfg.fetch_message_count_max = 32;
        alib0::LogSystem sys(cfg);

        std::atomic<std::uint64_t> count { 0 };
        sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord&) {
            count.fetch_add(1, std::memory_order_relaxed);
        });

        alib0::Logger log(sys, "Wake4");
        constexpr int kBatches = 100;
        constexpr int kBatchSize = 100;
        for (int b = 0; b < kBatches; ++b) {
            for (int i = 0; i < kBatchSize; ++i) {
                log.info("b={} i={}", b, i);
            }
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        sys.flush();

        const auto st = sys.stats();
        const double empty_per_msg = st.processed_messages > 0
            ? static_cast<double>(st.empty_wakeups) / static_cast<double>(st.processed_messages)
            : 0.0;
        std::printf(
            "[Wakeup 4C] pushed=%llu processed=%llu waits=%llu notifies=%llu empty_wakeups=%llu (%.4f/msg)\n",
            static_cast<unsigned long long>(st.pushed_messages),
            static_cast<unsigned long long>(st.processed_messages),
            static_cast<unsigned long long>(st.cv_waits),
            static_cast<unsigned long long>(st.cv_notifies),
            static_cast<unsigned long long>(st.empty_wakeups),
            empty_per_msg
        );
        EXPECT_EQ(count.load(std::memory_order_acquire), static_cast<std::uint64_t>(kBatches * kBatchSize));
        // 空唤醒次数应远低于消息数与通知数
        EXPECT_LT(empty_per_msg, 0.05);
    }
}

TEST(Alib0Log, ZeroBatchStillDrains) {
    alib0::LogSystem sys({.fetch_message_count_max = 0, .maximum_message_count = 0});
    ASSERT_GT(sys.config.fetch_message_count_max, 0u);
    ASSERT_GT(sys.config.maximum_message_count, 0u);
    alib0::Logger logger(sys, "zero");
    EXPECT_TRUE(logger.info("drain"));
    sys.flush();
}

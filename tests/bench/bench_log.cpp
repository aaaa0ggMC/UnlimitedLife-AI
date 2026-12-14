#include <alib0/log.h>
#include <alib0/perf.h>

#include <atomic>
#include <cstdio>
#include <format>

int main() {
    constexpr std::uint32_t kTimes = 50000;
    constexpr std::uint32_t kRepeat = 5;

    // 1. Sync + locked mods (default fast path)
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);

        std::uint64_t bytes = 0;
        sys.add_mod<alib0::CallbackTarget>("sink", [&](alib0::LogRecord& rec) {
            bytes += rec.gen_composed().size();
        });
        alib0::Logger log(sys, "Bench");

        int i = 0;
        auto rs = alib0::bench("Log: sync + locked mods (formatted)", kTimes, kRepeat, [&]() {
            log.info("tick={} value={}", ++i, 42);
        });
        alib0::do_not_optimize(bytes);
        std::puts(std::format("{}", rs).c_str());
    }

    // 2. Sync + unlocked mods (snapshot path)
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        cfg.lock_mods_on_init = false;
        alib0::LogSystem sys(cfg);

        std::uint64_t bytes = 0;
        sys.add_mod<alib0::CallbackTarget>("sink", [&](alib0::LogRecord& rec) {
            bytes += rec.gen_composed().size();
        });
        alib0::Logger log(sys, "Bench");

        int i = 0;
        auto rs = alib0::bench("Log: sync + unlocked mods (snapshot)", kTimes, kRepeat, [&]() {
            log.info("tick={} value={}", ++i, 42);
        });
        alib0::do_not_optimize(bytes);
        std::puts(std::format("{}", rs).c_str());
    }

    // 3. Async (1 consumer) + locked mods (pure push_message_pmr move, SSO 11B & non-SSO 23B)
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 1;
        cfg.maximum_message_count = 200'000;
        alib0::LogSystem sys(cfg);

        std::atomic<std::uint64_t> count { 0 };
        sys.add_mod<alib0::CallbackTarget>("sink", [&](alib0::LogRecord&) {
            count.fetch_add(1, std::memory_order_relaxed);
        });
        alib0::LogMsgConfig mcfg;

        auto rs_sso = alib0::bench("Log: async(1C) pure push_pmr (11B SSO)", kTimes, kRepeat, [&]() {
            std::pmr::string s("Hello World", sys.msg_str_alloc);
            sys.push_message_pmr(2, "Bench", std::move(s), mcfg);
        }, 20);
        sys.flush();
        std::puts(std::format("{}", rs_sso).c_str());

        auto rs_long = alib0::bench("Log: async(1C) pure push_pmr (23B sync_pool)", kTimes, kRepeat, [&]() {
            std::pmr::string s("Worker 100 status: true", sys.msg_str_alloc);
            sys.push_message_pmr(2, "Bench", std::move(s), mcfg);
        }, 20);
        sys.flush();
        alib0::do_not_optimize(count.load(std::memory_order_relaxed));
        std::puts(std::format("{}", rs_long).c_str());
    }

    // 4. Filtered-out by LevelFilter (pre_filter, locked fast path)
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);
        sys.add_mod<alib0::LevelFilter>("lvl", alib0::LogLevel::Error);
        alib0::Logger log(sys, "Bench");

        auto rs = alib0::bench("Log: LevelFilter pre_filter reject (locked)", kTimes, kRepeat, [&]() {
            return log.info("filtered out plain message");
        });
        std::puts(std::format("{}", rs).c_str());
    }

    // 5. Early-pruned by Logger::level_should_keep
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);
        alib0::Logger log(sys, "Bench", alib0::LogLevel::Info, [](int lvl) {
            return lvl >= static_cast<int>(alib0::LogLevel::Error);
        });

        int i = 0;
        auto rs = alib0::bench("Log: Logger level_should_keep reject", kTimes, kRepeat, [&]() {
            return log.info("never formatted {}", ++i);
        });
        std::puts(std::format("{}", rs).c_str());
    }

    return 0;
}

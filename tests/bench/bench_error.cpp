#include <alib0/error.h>
#include <alib0/perf.h>

#include <cstdio>
#include <format>
#include <string>

int main() {
    constexpr std::uint32_t kTimes = 100000;
    constexpr std::uint32_t kRepeat = 5;

    // 1. Hosted code-only report (zero formatting, warm clear reuse)
    {
        alib0::Error err;
        alib0::Reporter rep(err);
        auto rs = alib0::bench("Error: hosted code-only + clear", kTimes, kRepeat, [&]() {
            err.clear();
            rep.report(42);
            alib0::do_not_optimize(err.size());
        });
        std::puts(std::format("{}", rs).c_str());
    }

    // 2. Hosted plain string_view report (warm slot reuse)
    {
        alib0::Error err;
        alib0::Reporter rep(err);
        auto rs = alib0::bench("Error: hosted plain string_view + clear", kTimes, kRepeat, [&]() {
            err.clear();
            rep.report(42, "connection reset by peer");
            alib0::do_not_optimize(err[0].message.size());
        });
        std::puts(std::format("{}", rs).c_str());
    }

    // 3. Hosted compile-time std::format report (warm slot reuse)
    {
        alib0::Error err;
        alib0::Reporter rep(err);
        int i = 0;
        auto rs = alib0::bench("Error: hosted std::format + clear", kTimes, kRepeat, [&]() {
            err.clear();
            rep.report(42, "request failed: id={} code={}", ++i, 503);
            alib0::do_not_optimize(err[0].message.size());
        });
        std::puts(std::format("{}", rs).c_str());
    }

    // 4. Hosted dynamic_format report (warm slot reuse)
    {
        alib0::Error err;
        alib0::Reporter rep(err);
        int i = 0;
        constexpr std::string_view dyn_fmt = "request failed: id={} code={}";
        auto rs = alib0::bench("Error: hosted std::dynamic_format + clear", kTimes, kRepeat, [&]() {
            err.clear();
            rep.report_dynamic(42, dyn_fmt, ++i, 503);
            alib0::do_not_optimize(err[0].message.size());
        });
        std::puts(std::format("{}", rs).c_str());
    }

    // 5. Unhosted skip-all reporter (zero-overhead skip path)
    {
        alib0::Reporter rep(alib0::Reporter::Config {
            .abort = alib0::Reporter::Config::Skip,
            .exception = alib0::Reporter::Config::Skip,
            .output = alib0::Reporter::Config::Skip,
            .output_target = nullptr
        });
        int i = 0;
        auto rs = alib0::bench("Error: unhosted skip-all", kTimes, kRepeat, [&]() {
            rep.report(42, "never formatted {}", ++i);
        });
        std::puts(std::format("{}", rs).c_str());
    }

    return 0;
}

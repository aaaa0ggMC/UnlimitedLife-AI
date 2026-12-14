#include <alib0/log.h>
#include <alib0/perf.h>

#include <charconv>
#include <cstdio>
#include <format>
#include <iomanip>
#include <memory_resource>
#include <sstream>
#include <string>
#include <string_view>

namespace {

    struct BenchEvent {
        std::uint64_t id = 0;
        std::string_view name;
        double latency_ms = 0.0;
        bool ok = true;

        // 方式 B: write_to_log 直接往 pmr::string 追加（手工 to_chars）
        inline void write_to_log(std::pmr::string& out) const {
            char buf[64];
            out.append("Event{id=");
            auto r1 = std::to_chars(buf, buf + sizeof(buf), id);
            out.append(buf, static_cast<std::size_t>(r1.ptr - buf));
            out.append(", name=");
            out.append(name);
            out.append(", dt=");
            auto r2 = std::to_chars(buf, buf + sizeof(buf), latency_ms);
            out.append(buf, static_cast<std::size_t>(r2.ptr - buf));
            out.append(", ok=");
            out.append(ok ? "true}" : "false}");
        }

        // 方式 C: to_string() 返回 std::string 再追加
        [[nodiscard]] inline std::string to_string() const {
            return std::format("Event{{id={}, name={}, dt={}, ok={}}}", id, name, latency_ms, ok);
        }
    };

    struct NullTarget : public alib0::LogTarget {
        void write(alib0::LogRecord&) override {}
    };

}

// 方式 A: LogSelfForward<T> 非侵入式特化
template<>
struct alib0::LogSelfForward<BenchEvent> {
    static constexpr bool enabled = true;

    template<class Context>
    static inline Context&& forward(Context&& ctx, const BenchEvent& ev) {
        return std::move(ctx)
            << "Event{id=" << ev.id
            << ", name=" << ev.name
            << ", dt=" << ev.latency_ms
            << ", ok=" << ev.ok << '}';
    }
};

// 方式 D: std::formatter<T> 特化
template<>
struct std::formatter<BenchEvent, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) {
        return ctx.begin();
    }

    template<class FmtContext>
    typename FmtContext::iterator format(const BenchEvent& ev, FmtContext& ctx) const {
        return std::format_to(
            ctx.out(),
            "Event{{id={}, name={}, dt={}, ok={}}}",
            ev.id, ev.name, ev.latency_ms, ev.ok
        );
    }
};

int main() {
    constexpr std::uint32_t kTimes = 50'000;
    constexpr std::uint32_t kRepeat = 5;

    const BenchEvent ev { 123456, "RenderFrame", 6.94, true };

    std::puts("=== 1. 自定义结构体序列化对比：SelfForward vs write_to_log vs to_string vs std::formatter ===");
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);
        sys.add_mod<NullTarget>("null");
        alib0::Logger log(sys, "Cmp");

        // A. LogSelfForward<BenchEvent>
        auto r_sf = alib0::bench("A. LogSelfForward<BenchEvent>", kTimes, kRepeat, [&]() {
            auto ctx = log() << ev;
            alib0::do_not_optimize(ctx.cache_str.size());
        }, 50);

        // B. write_to_log(pmr::string&) 直接写入
        auto r_wtl = alib0::bench("B. write_to_log(pmr::string&)", kTimes, kRepeat, [&]() {
            std::pmr::string s(log.get_msg_str_alloc());
            ev.write_to_log(s);
            alib0::do_not_optimize(s.size());
        }, 50);

        // C. to_string() 返回 std::string 后追加到 pmr::string
        auto r_ts = alib0::bench("C. to_string() -> append pmr::string", kTimes, kRepeat, [&]() {
            std::pmr::string s(log.get_msg_str_alloc());
            s.append(ev.to_string());
            alib0::do_not_optimize(s.size());
        }, 50);

        // D. std::formatter<BenchEvent> via std::format_to
        auto r_fmt = alib0::bench("D. std::formatter<BenchEvent> format_to", kTimes, kRepeat, [&]() {
            std::pmr::string s(log.get_msg_str_alloc());
            std::format_to(std::back_inserter(s), "{}", ev);
            alib0::do_not_optimize(s.size());
        }, 50);

        std::puts(std::format("{}{}{}{}", r_sf, r_wtl, r_ts, r_fmt).c_str());
    }

    std::puts("\n=== 2. StreamedContext 完整异步推流（对齐 alib5 场景 B & 场景 C） ===");
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 1;
        cfg.maximum_message_count = 200'000;
        alib0::LogSystem sys(cfg);
        sys.add_mod<NullTarget>("null");
        alib0::Logger log(sys, "A0");

        auto r_b = alib0::bench("Scene B: log << \"Hello World\" << endlog (async 1C)", kTimes, kRepeat, [&]() {
            return log << "Hello World" << alib0::endlog;
        }, 20);
        sys.flush();

        auto r_c = alib0::bench("Scene C: log << \"Worker \" << 100 << \" status: \" << true << endlog (async 1C)", kTimes, kRepeat, [&]() {
            return log << "Worker " << 100 << " status: " << true << alib0::endlog;
        }, 20);
        sys.flush();

        std::puts(std::format("{}{}", r_b, r_c).c_str());
    }

    std::puts("\n=== 3. 合并操纵器 Styled<T> vs std::format vs <iomanip> ===");
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);
        sys.add_mod<NullTarget>("null");
        alib0::Logger log(sys, "M");
        const double pi = 3.1415926;

        auto r_styled = alib0::bench("alib0 fused: pi | precision(2) | showpos | internal_pad(10,'0')", kTimes, kRepeat, [&]() {
            auto ctx = log() << (pi | alib0::log::precision(2) | alib0::log::showpos() | alib0::log::internal_pad(10, '0'));
            alib0::do_not_optimize(ctx.cache_str.size());
        }, 50);

        auto r_fmt = alib0::bench("std::format_to(\"{:+010.2f}\", pi)", kTimes, kRepeat, [&]() {
            std::pmr::string s(log.get_msg_str_alloc());
            std::format_to(std::back_inserter(s), "{:+010.2f}", pi);
            alib0::do_not_optimize(s.size());
        }, 50);

        auto r_io = alib0::bench("std::ostringstream + <iomanip>", kTimes, kRepeat, [&]() {
            std::ostringstream oss;
            oss << std::showpos << std::internal << std::setfill('0') << std::setw(10)
                << std::fixed << std::setprecision(2) << pi;
            auto s = oss.str();
            alib0::do_not_optimize(s.size());
        }, 50);

        std::puts(std::format("{}{}{}", r_styled, r_fmt, r_io).c_str());
    }

    return 0;
}

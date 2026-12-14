#include <alib0/log.h>
#include <alib0/perf.h>

#include <cstdio>
#include <format>
#include <memory_resource>
#include <string>

int main() {
    constexpr std::uint32_t kTimes = 100'000;
    constexpr std::uint32_t kRepeat = 5;

    // 1. CredentialsFilter (#embed AC DFA) clean log hot path
    {
        constexpr std::string_view kClean =
            "2026-12-15 [INFO][Render] frame=1440 draw_calls=312 triangles=128400 dt=6.94ms";
        auto rs = alib0::bench("CredentialsFilter::contains_credential (clean 78B)", kTimes, kRepeat, [&]() {
            return alib0::CredentialsFilter::contains_credential(kClean);
        });
        std::puts(std::format("{}", rs).c_str());
    }

    // 2. CredentialsFilter mask_in_place (default) vs sanitize ([REDACTED]) hit path
    {
        constexpr std::string_view kLeak =
            "request failed: Authorization: Bearer eyJhbGciOiJIUzI1NiJ9.payload.sig retry=1";
        std::string buf(kLeak);
        auto rs_ip = alib0::bench("CredentialsFilter::mask_in_place (hit Bearer)", kTimes, kRepeat, [&]() {
            buf.replace(31, 7, "Bearer ");
            return alib0::CredentialsFilter::mask_in_place(buf.data(), buf.size(), '*');
        });
        std::puts(std::format("{}", rs_ip).c_str());

        std::pmr::string out;
        auto rs = alib0::bench("CredentialsFilter::sanitize ([REDACTED], hit Bearer)", kTimes, kRepeat, [&]() {
            return alib0::CredentialsFilter::sanitize(kLeak, out, alib0::log_redact_default_mask);
        });
        alib0::do_not_optimize(out.size());
        std::puts(std::format("{}", rs).c_str());
    }

    // 3. RegexFilter (Thompson NFA) clean log & ReDoS adversarial input
    {
        alib0::RegexFilter ip_re(R"(\d+\.\d+\.\d+\.\d+)", alib0::RegexFilter::Mode::DropOnMatch);
        constexpr std::string_view kClean =
            "frame=1440 draw_calls=312 triangles=128400 status=ok";
        auto rs1 = alib0::bench("RegexFilter::matches (IP regex on clean 52B)", 20'000, kRepeat, [&]() {
            return ip_re.matches(kClean);
        });
        std::puts(std::format("{}", rs1).c_str());

        alib0::RegexFilter redos_re("(a+)+b", alib0::RegexFilter::Mode::DropOnMatch);
        const std::string evil = std::string(30, 'a') + "c";
        auto rs2 = alib0::bench("RegexFilter::matches ReDoS '(a+)+b' on 31B", 10'000, kRepeat, [&]() {
            return redos_re.matches(evil);
        });
        std::puts(std::format("{}", rs2).c_str());
    }

    return 0;
}

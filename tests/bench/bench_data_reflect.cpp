#include <alib0/data.h>
#include <alib0/perf.h>

#include <array>
#include <cstdio>
#include <format>
#include <string>
#include <vector>

namespace {

    enum class BenchMode { Fast, Balanced, Quality };

    struct BenchConfig {
        [[=alib0::attr::rename("listen_host")]]
        std::string host = "127.0.0.1";
        [[=alib0::attr::range(1, 65535)]]
        int port = 8080;
        BenchMode mode = BenchMode::Fast;
        std::array<int, 2> size {1920, 1080};
        std::vector<std::string> tags {"a", "b", "c"};
    };

}

int main() {
    const BenchConfig src;
    const alib0::Data d = alib0::to_data(src);

    std::puts("=== 1. C++26 <meta> to_data / from_data / generate_schema 基准 ===");
    {
        auto r_to = alib0::bench("to_data(BenchConfig)", 50000, 5, [&]() {
            return alib0::to_data(src).size();
        }, 50);

        auto r_from = alib0::bench("from_data<BenchConfig>", 50000, 5, [&]() {
            auto c = alib0::from_data<BenchConfig>(d);
            return c.port;
        }, 50);

        auto r_schema = alib0::bench("generate_schema<BenchConfig>", 50000, 5, [&]() {
            return alib0::generate_schema<BenchConfig>().size();
        }, 50);

        std::puts(std::format("{}{}{}", r_to, r_from, r_schema).c_str());
    }
    return 0;
}

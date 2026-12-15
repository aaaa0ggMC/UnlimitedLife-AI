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

        auto r_consteval = alib0::bench("generate_schema<BenchConfig> (consteval)", 50000, 5, [&]() {
            constexpr std::string_view sv = alib0::generate_schema<BenchConfig>();
            return sv.size();
        }, 50);

        std::puts(std::format("{}{}{}", r_to, r_from, r_consteval).c_str());
    }

    std::puts("=== 2. 编译期 StaticSchema vs 动态 Validator 校验对比 ===");
    {
        alib0::Error err;
        alib0::Validator dyn_val;
        (void)dyn_val.compile(alib0::generate_schema<BenchConfig>(), err);
        alib0::Validator static_val;
        alib0::Data doc = alib0::to_data(src);

        auto r_compile_dyn = alib0::bench("Validator::compile(schema_json) [dynamic]", 20000, 5, [&]() {
            alib0::Validator v;
            return v.compile(alib0::schema_v<BenchConfig>, alib0::Reporter::silent());
        }, 50);

        auto r_compile_static = alib0::bench("compiled_schema_v<BenchConfig> [consteval]", 50000, 5, [&]() {
            constexpr alib0::StaticSchema s = alib0::compiled_schema_v<BenchConfig>;
            return s.node_count();
        }, 50);

        auto r_val_dyn = alib0::bench("Validator::validate(doc) [dynamic tree]", 50000, 5, [&]() {
            return dyn_val.validate(doc, alib0::Reporter::silent());
        }, 50);

        auto r_val_static = alib0::bench("Validator::validate(doc, StaticSchema) [.rodata]", 50000, 5, [&]() {
            return static_val.validate(doc, alib0::compiled_schema_v<BenchConfig>, alib0::Reporter::silent());
        }, 50);

        std::puts(std::format("{}{}{}{}", r_compile_dyn, r_compile_static, r_val_dyn, r_val_static).c_str());
    }
    return 0;
}

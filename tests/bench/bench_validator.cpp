#include <alib0/data.h>
#include <alib0/perf.h>

#include <cstdio>
#include <format>

int main() {
    constexpr std::string_view schema_json = R"json({
        "$alib0_self": "strict",
        "host": ["string | min(1)", "127.0.0.1"],
        "port": ["int | range(1, 65535)", 8080],
        "mode": ["enum(debug, release, test)", "release"],
        "tags": ["$alib0_list", "min(1) | max(8)", "string | min(1)"],
        "point": ["$alib0_tuple", "int", "int"]
    })json";

    alib0::Data schema_doc;
    (void)schema_doc.load_from_memory(schema_json, alib0::data::JSON());

    alib0::Validator val;
    (void)val.compile(schema_doc);

    alib0::Data valid_doc;
    (void)valid_doc.load_from_memory(R"({
        "host": "0.0.0.0",
        "port": 443,
        "mode": "release",
        "tags": ["http", "tls", "quic"],
        "point": [128, 256]
    })", alib0::data::JSON());

    std::puts("=== 1. Validator Schema 编译开销 ===");
    {
        auto r = alib0::bench("Validator::compile (6-field schema)", 10000, 5, [&]() {
            alib0::Validator v;
            return v.compile(schema_doc);
        }, 50);
        std::puts(std::format("{}", r).c_str());
    }

    std::puts("\n=== 2. Validator::validate 校验开销（完整合法文档） ===");
    {
        auto r = alib0::bench("Validator::validate (valid 6-field doc)", 100000, 5, [&]() {
            return val.validate(valid_doc, alib0::Reporter::silent());
        }, 50);
        std::puts(std::format("{}", r).c_str());
    }

    return 0;
}

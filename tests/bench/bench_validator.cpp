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

    // 3. 大规模嵌套网络协议 Schema（20 个子服务 × 10 字段 = 200+ 节点）
    alib0::Data big_schema;
    alib0::Data big_doc;
    {
        auto& sobj = big_schema.set_object();
        sobj["$alib0_self"] = "strict";
        auto& dobj = big_doc.set_object();
        for (int i = 0; i < 20; ++i) {
            const std::string skey = std::format("svc_{:02d}", i);
            auto& sub_s = sobj[skey].set_object();
            sub_s["$alib0_self"] = "strict";
            sub_s["name"] = "string | min(1)";
            sub_s["port"] = "int | range(1, 65535)";
            sub_s["weight"] = "float | range(0, 100)";
            sub_s["enabled"] = "bool";
            sub_s["region"] = "enum(us, eu, ap)";
            auto& tags_s = sub_s["tags"].set_array();
            tags_s.push_back("$alib0_list");
            tags_s.push_back("min(1) | max(4)");
            tags_s.push_back("string | min(1)");
            auto& sub_meta_s = sub_s["meta"].set_object();
            sub_meta_s["$alib0_self"] = "strict";
            sub_meta_s["version"] = "int | min(1)";
            sub_meta_s["owner"] = "string | min(1)";
            sub_meta_s["tier"] = "enum(gold, silver, bronze)";

            auto& sub_d = dobj[skey].set_object();
            sub_d["name"] = skey;
            sub_d["port"] = 8000 + i;
            sub_d["weight"] = 10.5;
            sub_d["enabled"] = true;
            sub_d["region"] = "ap";
            auto& tags_d = sub_d["tags"].set_array();
            tags_d.push_back("prod");
            tags_d.push_back("v2");
            auto& sub_meta_d = sub_d["meta"].set_object();
            sub_meta_d["version"] = 3;
            sub_meta_d["owner"] = "core";
            sub_meta_d["tier"] = "gold";
        }
    }

    alib0::Validator big_val;
    (void)big_val.compile(big_schema);

    std::puts("\n=== 3. 大规模嵌套网络 Schema（200+ 节点）compile & validate ===");
    {
        auto rc = alib0::bench("Validator::compile (200+ node schema)", 500, 5, [&]() {
            alib0::Validator v;
            return v.compile(big_schema);
        }, 10);
        auto rv = alib0::bench("Validator::validate (200+ node doc)", 5000, 5, [&]() {
            return big_val.validate(big_doc, alib0::Reporter::silent());
        }, 50);
        std::puts(std::format("{}{}", rc, rv).c_str());
    }

    return 0;
}

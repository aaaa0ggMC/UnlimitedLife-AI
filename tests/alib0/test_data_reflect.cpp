#include <alib0/data.h>
#include <gtest/gtest.h>

#include <array>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace {

    enum class RunMode {
        Debug,
        Release,
        Test
    };

    struct BaseMeta {
        [[=alib0::attr::min(1)]]
        int id = 1;
    };

    struct [[=alib0::attr::strict]] ServerConfig : BaseMeta {
        [[=alib0::attr::rename("listen_host")]]
        [[=alib0::attr::alias("host")]]
        [[=alib0::attr::min(1)]]
        [[=alib0::attr::default_val("127.0.0.1")]]
        std::string host = "127.0.0.1";

        [[=alib0::attr::range(1, 65535)]]
        [[=alib0::attr::override_conflict]]
        [[=alib0::attr::default_val(8080)]]
        int port = 8080;

        [[=alib0::attr::default_val(RunMode::Release)]]
        RunMode mode = RunMode::Release;

        [[=alib0::attr::min(1)]]
        [[=alib0::attr::max(4)]]
        std::vector<std::string> tags;

        std::array<int, 2> resolution {1920, 1080};

        std::optional<std::string> tls_cert;

        [[=alib0::attr::omit_empty]]
        [[=alib0::attr::optional]]
        std::string note;

        [[=alib0::attr::optional]]
        [[=alib0::attr::check("has_at", "@")]]
        std::string contact;

        [[=alib0::attr::skip]]
        int runtime_fd = -1;
    };

}

TEST(Alib0DataReflect, ToDataAndFromDataWithAnnotations) {
    ServerConfig cfg;
    cfg.id = 42;
    cfg.host = "0.0.0.0";
    cfg.port = 443;
    cfg.mode = RunMode::Test;
    cfg.tags = {"http", "quic"};
    cfg.resolution = {2560, 1440};
    cfg.tls_cert = "/etc/cert.pem";
    cfg.note = ""; // omit_empty -> 不出现在 Data 中
    cfg.contact = "ops@alib0.dev";
    cfg.runtime_fd = 999; // skip -> 不序列化

    alib0::Data d = alib0::to_data(cfg);
    ASSERT_TRUE(d.is_object());
    EXPECT_EQ(d["id"].to<int>(), 42);
    EXPECT_EQ(d["listen_host"].to<std::string_view>(), "0.0.0.0");
    EXPECT_FALSE(d.contains("host"));
    EXPECT_FALSE(d.contains("note"));
    EXPECT_FALSE(d.contains("runtime_fd"));
    EXPECT_EQ(d["mode"].to<std::string_view>(), "Test");
    EXPECT_EQ(d["resolution"][1].to<int>(), 1440);

    // 反序列化（含 alias "host" 回退 + 枚举大小写不敏感匹配）
    alib0::Data input;
    alib0::Error err;
    ASSERT_TRUE(input.load_from_memory(R"json({
        "id": 7,
        "host": "10.0.0.5",
        "port": 9000,
        "mode": "debug",
        "tags": ["a", "b"],
        "resolution": [800, 600],
        "tls_cert": null,
        "runtime_fd": 12345
    })json", alib0::data::JSON(), err));

    ServerConfig parsed = alib0::from_data<ServerConfig>(input, err);
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(parsed.id, 7);
    EXPECT_EQ(parsed.host, "10.0.0.5"); // 命中 alias("host")
    EXPECT_EQ(parsed.port, 9000);
    EXPECT_EQ(parsed.mode, RunMode::Debug); // 大小写不敏感匹配
    EXPECT_EQ(parsed.tags.size(), 2u);
    EXPECT_EQ(parsed.resolution[0], 800);
    EXPECT_FALSE(parsed.tls_cert.has_value());
    EXPECT_EQ(parsed.runtime_fd, -1); // skip 未被覆盖
}

TEST(Alib0DataReflect, GenerateSchemaAndEndToEndValidatePipeline) {
    alib0::Error err;
    alib0::Data schema = alib0::generate_schema<ServerConfig>();
    ASSERT_TRUE(schema.contains(alib0::data_schema_self_key)) << schema.to_compact_string();
    EXPECT_EQ(schema[alib0::data_schema_self_key].to<std::string_view>(), "strict") << schema.to_compact_string();

    alib0::Validator val;
    val.register_check("has_at", [](alib0::Data& node, std::span<const std::string_view> args, alib0::Reporter) {
        return node.is_value() && !args.empty() &&
               node.try_value()->as_string_view().find(args[0]) != std::string_view::npos;
    });
    ASSERT_TRUE(val.compile(schema, err)) << std::format("{}", err);

    // 缺失 listen_host / mode 自动注入默认值；port 越界触发 override 恢复为 8080
    alib0::Data doc;
    ASSERT_TRUE(doc.load_from_memory(R"json({
        "id": 3,
        "port": 999999,
        "tags": ["game"],
        "resolution": [1280, 720],
        "contact": "hi@alib0.dev"
    })json", alib0::data::JSON(), err));

    ASSERT_TRUE(val.validate(doc, err)) << std::format("{}", err);
    EXPECT_EQ(doc["listen_host"].to<std::string_view>(), "127.0.0.1");
    EXPECT_EQ(doc["port"].to<int>(), 8080);
    EXPECT_EQ(doc["mode"].to<std::string_view>(), "Release");

    // 再无缝反序列化为强类型 C++ 结构体！
    ServerConfig cfg = alib0::from_data<ServerConfig>(doc, err);
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(cfg.host, "127.0.0.1");
    EXPECT_EQ(cfg.port, 8080);
    EXPECT_EQ(cfg.mode, RunMode::Release);
    EXPECT_EQ(cfg.resolution[0], 1280);

    // 验证 strict 拒绝未知字段
    doc["unexpected_key"] = 123;
    EXPECT_FALSE(val.validate(doc, err));
    EXPECT_TRUE(err.has_error());
}

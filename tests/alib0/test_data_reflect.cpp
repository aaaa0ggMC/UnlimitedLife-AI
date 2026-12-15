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
        [[=alib0::attr::alias("host", "bind_ip")]]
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
        [[=alib0::attr::element_attr(alib0::attr::min(2), alib0::attr::max(16))]]
        std::vector<std::string> tags;

        [[=alib0::attr::element_attr(alib0::attr::min(1))]]
        std::array<int, 2> resolution {1920, 1080};

        std::optional<std::string> tls_cert;

        [[=alib0::attr::omit_empty]]
        [[=alib0::attr::optional]]
        std::string note;

        [[=alib0::attr::optional]]
        [[=alib0::attr::check("contains_all", "@", ".")]]
        std::string contact;

        [[=alib0::attr::skip]]
        int runtime_fd = -1;
    };

    struct WithRefMember {
        int value = 10;
        int& ref;
    };

    // 编译期 static_assert 验证 consteval JSON Schema 直接固化在 .rodata
    constexpr std::string_view kServerSchemaJson = alib0::generate_schema<ServerConfig>();
    static_assert(kServerSchemaJson == alib0::schema_v<ServerConfig>);
    static_assert(!kServerSchemaJson.empty());
    static_assert(kServerSchemaJson.find("\"$alib0_self\":\"strict\"") != std::string_view::npos);
    static_assert(kServerSchemaJson.find("\"listen_host\":[\"string | min(1)\",\"127.0.0.1\"]") != std::string_view::npos);
    static_assert(kServerSchemaJson.find("\"tags\":[\"$alib0_list\",\"min(1) | max(4)\",\"string | min(2) | max(16)\"]") != std::string_view::npos);
    static_assert(kServerSchemaJson.find("\"resolution\":[\"$alib0_tuple\",\"int | min(1)\",\"int | min(1)\"]") != std::string_view::npos);
    static_assert(kServerSchemaJson.find("check(contains_all, \\\"@\\\", \\\".\\\")") != std::string_view::npos);
    static_assert(kServerSchemaJson.find("runtime_fd") == std::string_view::npos);

    constexpr std::string_view kRefSchemaJson = alib0::schema_v<WithRefMember>;
    static_assert(kRefSchemaJson == "{\"value\":\"int\"}");

    // 编译期 StaticSchema 预编译校验（驻留 .rodata，零运行期编译开销）
    constexpr alib0::StaticSchema kCompiledServerSchema = alib0::compiled_schema_v<ServerConfig>;
    static_assert(!kCompiledServerSchema.empty());
    static_assert(kCompiledServerSchema.root().type == alib0::TypeConstraint::Object);
    static_assert(kCompiledServerSchema.root().strict_object);
    static_assert(kCompiledServerSchema.root().children.size() == 9);

    // 编译期负向测试：验证非法范围/未知指令/非法默认值在编译期即被拦截
    struct BadRangeStruct {
        [[=alib0::attr::range(100, 10)]]
        int port = 50;
    };
    struct BadRuleStruct {
        [[=alib0::attr::rule("unknown_directive")]]
        int x = 1;
    };
    struct BadDefaultStruct {
        [[=alib0::attr::default_val("not_an_int")]]
        int x = 1;
    };

    consteval bool verify_compile_time_rejections() {
        bool r1 = false, r2 = false, r3 = false;
        try { (void)alib0::compile_schema<BadRangeStruct>(); } catch (const char*) { r1 = true; }
        try { (void)alib0::compile_schema<BadRuleStruct>(); } catch (const char*) { r2 = true; }
        try { (void)alib0::compile_schema<BadDefaultStruct>(); } catch (const char*) { r3 = true; }
        return r1 && r2 && r3;
    }
    static_assert(verify_compile_time_rejections());

    // 验证 consteval lambda 捕获 std::meta::exception（无名内置类型调用 safe_identifier_of）
    static_assert(alib0::internal::safe_identifier_of<^^int>().empty());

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

    // 反序列化（含多参数 alias("host", "bind_ip") 回退 + 枚举大小写不敏感匹配）
    alib0::Data input;
    alib0::Error err;
    ASSERT_TRUE(input.load_from_memory(R"json({
        "id": 7,
        "bind_ip": "10.0.0.5",
        "port": 9000,
        "mode": "debug",
        "tags": ["aa", "bb"],
        "resolution": [800, 600],
        "tls_cert": null,
        "runtime_fd": 12345
    })json", alib0::data::JSON(), err));

    ServerConfig parsed = alib0::from_data<ServerConfig>(input, err);
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(parsed.id, 7);
    EXPECT_EQ(parsed.host, "10.0.0.5"); // 命中 alias("host", "bind_ip")
    EXPECT_EQ(parsed.port, 9000);
    EXPECT_EQ(parsed.mode, RunMode::Debug); // 大小写不敏感匹配
    EXPECT_EQ(parsed.tags.size(), 2u);
    EXPECT_EQ(parsed.resolution[0], 800);
    EXPECT_FALSE(parsed.tls_cert.has_value());
    EXPECT_EQ(parsed.runtime_fd, -1); // skip 未被覆盖

    // 含引用成员的结构体安全跳过引用成员
    int anchor = 99;
    WithRefMember wrm { 123, anchor };
    alib0::Data wrm_data = alib0::to_data(wrm);
    EXPECT_EQ(wrm_data["value"].to<int>(), 123);
    EXPECT_FALSE(wrm_data.contains("ref"));
}

TEST(Alib0DataReflect, GenerateSchemaAndConstevalJsonPipeline) {
    alib0::Error err;
    alib0::Validator val;
    val.register_check("contains_all", [](alib0::Data& node, std::span<const std::string_view> args, alib0::Reporter) {
        if (!node.is_value() || !node.try_value()->is_string()) return false;
        const std::string_view s = node.try_value()->as_string_view();
        for (auto needle : args) {
            if (s.find(needle) == std::string_view::npos) return false;
        }
        return true;
    });
    ASSERT_TRUE(val.compile(alib0::generate_schema<ServerConfig>(), err)) << std::format("{}", err);

    // 缺失 listen_host / mode 自动注入默认值；port 越界触发 override 恢复为 8080
    alib0::Data doc;
    ASSERT_TRUE(doc.load_from_memory(R"json({
        "id": 3,
        "port": 999999,
        "tags": ["game", "net"],
        "resolution": [1280, 720],
        "contact": "hi@alib0.dev"
    })json", alib0::data::JSON(), err));

    ASSERT_TRUE(val.validate(doc, err)) << std::format("{}", err);
    EXPECT_EQ(doc["listen_host"].to<std::string_view>(), "127.0.0.1");
    EXPECT_EQ(doc["port"].to<int>(), 8080);
    EXPECT_EQ(doc["mode"].to<std::string_view>(), "Release");

    // 无缝反序列化为强类型 C++ 结构体
    ServerConfig cfg = alib0::from_data<ServerConfig>(doc, err);
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(cfg.host, "127.0.0.1");
    EXPECT_EQ(cfg.port, 8080);
    EXPECT_EQ(cfg.mode, RunMode::Release);
    EXPECT_EQ(cfg.resolution[0], 1280);

    // 验证 element_attr 穿透生效：tags 元素长度 < 2 被拒绝
    doc["tags"][0] = "x";
    EXPECT_FALSE(val.validate(doc, err));
    EXPECT_TRUE(err.has_error());
    err.clear();
    doc["tags"][0] = "game";

    // 验证 strict 拒绝未知字段
    doc["unexpected_key"] = 123;
    EXPECT_FALSE(val.validate(doc, err));
    EXPECT_TRUE(err.has_error());
}

TEST(Alib0DataReflect, ConstevalCompiledStaticSchemaValidate) {
    alib0::Error err;
    alib0::Validator val;
    val.register_check("contains_all", [](alib0::Data& node, std::span<const std::string_view> args, alib0::Reporter) {
        if (!node.is_value() || !node.try_value()->is_string()) return false;
        const std::string_view s = node.try_value()->as_string_view();
        for (auto needle : args) {
            if (s.find(needle) == std::string_view::npos) return false;
        }
        return true;
    });

    // 无需调用 val.compile(...)，直接用编译期固化在 .rodata 的 StaticSchema 校验
    alib0::Data doc;
    ASSERT_TRUE(doc.load_from_memory(R"json({
        "id": 3,
        "port": 999999,
        "tags": ["game", "net"],
        "resolution": [1280, 720],
        "contact": "hi@alib0.dev"
    })json", alib0::data::JSON(), err));

    ASSERT_TRUE(val.validate(doc, alib0::compiled_schema_v<ServerConfig>, err)) << std::format("{}", err);
    EXPECT_EQ(doc["listen_host"].to<std::string_view>(), "127.0.0.1");
    EXPECT_EQ(doc["port"].to<int>(), 8080);
    EXPECT_EQ(doc["mode"].to<std::string_view>(), "Release");

    // element_attr 穿透生效：tags 元素长度 < 2 被拒绝
    doc["tags"][0] = "x";
    EXPECT_FALSE(val.validate(doc, alib0::compiled_schema_v<ServerConfig>, err));
    EXPECT_TRUE(err.has_error());
    err.clear();
    doc["tags"][0] = "game";

    // strict 二分查找拒绝未知字段
    doc["unexpected_key"] = 123;
    EXPECT_FALSE(val.validate(doc, alib0::compiled_schema_v<ServerConfig>, err));
    EXPECT_TRUE(err.has_error());
}

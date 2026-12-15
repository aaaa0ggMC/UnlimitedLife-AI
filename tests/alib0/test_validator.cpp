#include <alib0/data.h>
#include <gtest/gtest.h>

#include <string>
#include <string_view>

TEST(Alib0Validator, UnifiedDSLCompileValidateDefaultsAndOverride) {
    constexpr std::string_view schema_json = R"json({
        "$alib0_self": "strict",
        "host": ["string | min(1)", "127.0.0.1"],
        "port": ["int | range(1, 65535) | override", 8080],
        "mode": ["enum(debug, release, test)", "release"],
        "tags": ["$alib0_list", "min(1) | max(4)", "string | min(1)"],
        "point": ["$alib0_tuple", "int", "int"],
        "email": "string | optional | check(has_at, \"@\")"
    })json";

    alib0::Error err;
    alib0::Data schema_doc;
    ASSERT_TRUE(schema_doc.load_from_memory(schema_json, alib0::data::JSON(), err));

    alib0::Validator val;
    val.register_check("has_at", [](alib0::Data& node, std::span<const std::string_view> args, alib0::Reporter) {
        if (!node.is_value()) return false;
        const auto sv = node.try_value()->as_string_view();
        return !args.empty() && sv.find(args[0]) != std::string_view::npos;
    });
    ASSERT_TRUE(val.compile(schema_doc, err));
    EXPECT_FALSE(err.has_error());

    // 1. 合法文档 + 自动注入缺失的 host/mode 默认值 + port 越界走 override 恢复为 8080
    alib0::Data doc;
    ASSERT_TRUE(doc.load_from_memory(R"({
        "port": 99999,
        "tags": ["core", "net"],
        "point": [10, 20],
        "email": "dev@alib0.dev"
    })", alib0::data::JSON(), err));

    EXPECT_TRUE(val.validate(doc, err));
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(doc["host"].to<std::string_view>(), "127.0.0.1");
    EXPECT_EQ(doc["port"].to<int>(), 8080);
    EXPECT_EQ(doc["mode"].to<std::string_view>(), "release");
}

TEST(Alib0Validator, StrictUnknownKeyTupleRangeEnumAndCustomCheckErrors) {
    constexpr std::string_view schema_json = R"json({
        "$alib0_self": "strict",
        "name": "string | min(2) | max(8)",
        "mode": "enum(a, b)",
        "pair": ["$alib0_tuple", "int", "bool"],
        "custom": "string | optional | check(non_empty)"
    })json";

    alib0::Error err;
    alib0::Data schema_doc;
    ASSERT_TRUE(schema_doc.load_from_memory(schema_json, alib0::data::JSON(), err));

    alib0::Validator val;
    ASSERT_TRUE(val.compile(schema_doc, err));

    // 同时触发多种错误（不设 stop_on_first 应全部收集）
    alib0::Data bad;
    ASSERT_TRUE(bad.load_from_memory(R"({
        "name": "x",
        "mode": "z",
        "pair": [1],
        "custom": "hi",
        "extra_field": 123
    })", alib0::data::JSON(), err));

    EXPECT_FALSE(val.validate(bad, err));
    EXPECT_GE(err.size(), 5u);

    auto has_code = [&](alib0::ErrorValidator code) {
        for (const auto& rec : err.records) {
            if (rec.code == static_cast<std::int64_t>(code)) return true;
        }
        return false;
    };
    EXPECT_TRUE(has_code(alib0::ErrorValidator::RangeViolation));
    EXPECT_TRUE(has_code(alib0::ErrorValidator::EnumMismatch));
    EXPECT_TRUE(has_code(alib0::ErrorValidator::TupleSizeMismatch));
    EXPECT_TRUE(has_code(alib0::ErrorValidator::MissingCheckMethod));
    EXPECT_TRUE(has_code(alib0::ErrorValidator::UnknownKey));

    // stop_on_first = true 仅上报首条错误
    err.clear();
    EXPECT_FALSE(val.validate(bad, err, {.stop_on_first = true}));
    EXPECT_EQ(err.size(), 1u);

    // ignore_missing = true 忽略缺失必填字段
    err.clear();
    alib0::Data partial;
    partial.set_object();
    EXPECT_TRUE(val.validate(partial, err, {.ignore_missing = true}));
    EXPECT_FALSE(err.has_error());
}

TEST(Alib0Validator, CompileTimeSchemaErrorDetection) {
    alib0::Error err;
    alib0::Validator val;

    // 1. min > max
    alib0::Data bad_range;
    bad_range["x"] = "int | range(10, 5)";
    EXPECT_FALSE(val.compile(bad_range, err));
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorValidator::SchemaSyntaxError));

    // 2. 默认值类型与规则冲突
    err.clear();
    alib0::Data bad_default;
    ASSERT_TRUE(bad_default.load_from_memory(R"({"port": ["int", "not_an_int"]})", alib0::data::JSON(), err));
    EXPECT_FALSE(val.compile(bad_default, err));
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorValidator::InvalidSchemaNode));

    // 3. 未知指令
    err.clear();
    alib0::Data bad_dir;
    bad_dir["k"] = "int | nonexistent_flag";
    EXPECT_FALSE(val.compile(bad_dir, err));
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorValidator::SchemaSyntaxError));
}

TEST(Alib0Validator, OptionalDefaultAndArrayNullDefaultInjection) {
    alib0::Error err;
    alib0::Validator val;
    ASSERT_TRUE(val.compile(std::string_view(R"({
        "opt_port": ["int | optional", 8080],
        "items": ["$alib0_list", ["int", 7]]
    })"), err));

    alib0::Data doc;
    ASSERT_TRUE(doc.load_from_memory(R"({"items": [1, null, 3]})", alib0::data::JSON(), err));
    ASSERT_TRUE(val.validate(doc, err));
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(doc["opt_port"].value().to<int>(), 8080);
    EXPECT_EQ(doc["items"][1].value().to<int>(), 7);
}

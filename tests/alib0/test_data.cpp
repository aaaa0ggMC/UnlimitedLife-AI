#include <alib0/data.h>
#include <alib0/log.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <format>
#include <string>

TEST(Alib0Data, CacheValueAndConstableValueConversionAndCompare) {
    alib0::CacheValue vi(42);
    EXPECT_TRUE(vi.is_int());
    EXPECT_EQ(vi.to<int>(), 42);
    EXPECT_EQ(vi.as_string_view(), "42");
    EXPECT_DOUBLE_EQ(vi.to<double>(), 42.0);
    EXPECT_TRUE(vi.to<bool>());

    alib0::CacheValue vs("123");
    EXPECT_TRUE(vs.is_string());
    EXPECT_EQ(vs.try_to<int>().value_or(0), 123);

    alib0::CacheValue vbad("not_a_number");
    alib0::Error err;
    EXPECT_FALSE(vbad.try_to<int>().has_value());
    EXPECT_EQ(vbad.to<int>(alib0::Reporter(err)), 0);
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorData::ConversionFailed));

    // CompareStrategy 逐级放宽
    alib0::CacheValue a(1);
    alib0::CacheValue b(1.0);
    alib0::CacheValue c(true);
    alib0::CacheValue d("1");
    EXPECT_FALSE(a.equals(b, alib0::CompareStrategy::Strict));
    EXPECT_TRUE(a.equals(b, alib0::CompareStrategy::BoolStrict));
    EXPECT_TRUE(a.equals(c, alib0::CompareStrategy::BoolStrict));
    EXPECT_FALSE(a.equals(d, alib0::CompareStrategy::Lesser));
    EXPECT_TRUE(a.equals(d, alib0::CompareStrategy::Fuzzy));

    // ConstableValue const 线程安全变体
    const alib0::ConstableValue cv(3.5);
    EXPECT_TRUE(cv.is_float());
    EXPECT_DOUBLE_EQ(cv.to<double>(), 3.5);
    EXPECT_EQ(cv.to<std::string>(), "3.5");
    EXPECT_FALSE(cv.try_to<std::string_view>().has_value());
}

TEST(Alib0Data, ObjectHivePointerStabilityAndStructuredBindingTraversal) {
    alib0::Data root;
    auto& first_ref = root["key_0"];
    first_ref = 100;
    const alib0::Data* first_ptr = &first_ref;

    // 连续插入 200 个兄弟键触发多次 Hive 扩块与 unordered_map rehash
    for (int i = 1; i <= 200; ++i) {
        root["key_" + std::to_string(i)] = i;
    }

    // 验证 Hive 指针/引用 100% 稳定（不失效！）
    EXPECT_EQ(root.object().at_ptr("key_0"), first_ptr);
    EXPECT_EQ(first_ref.to<int>(), 100);

    // 验证 O(1) rename 保持节点地址不变
    EXPECT_TRUE(root.object().rename("key_0", "renamed_0"));
    EXPECT_FALSE(root.contains("key_0"));
    EXPECT_EQ(root.object().at_ptr("renamed_0"), first_ptr);
    EXPECT_EQ(root["renamed_0"].to<int>(), 100);

    // 验证结构化绑定遍历体验（可写 & 只读）
    std::int64_t sum = 0;
    for (auto [k, v] : root.object()) {
        if (k == "renamed_0") {
            v = 1000;
        }
        sum += v.to<std::int64_t>();
    }
    EXPECT_EQ(root["renamed_0"].to<int>(), 1000);
    EXPECT_EQ(sum, 1000 + 200 * 201 / 2);

    const auto& const_root = root;
    std::size_t count = 0;
    for (auto [k, v] : const_root.object()) {
        (void)k;
        (void)v;
        ++count;
    }
    EXPECT_EQ(count, 201u);

    // 验证 remove
    EXPECT_TRUE(root.object().remove("renamed_0"));
    EXPECT_FALSE(root.contains("renamed_0"));
    EXPECT_EQ(root.size(), 200u);
}

TEST(Alib0Data, ArrayNegativeIndexAutoExpandAndTraversal) {
    alib0::Data arr_node = {10, 20, 30};
    ASSERT_TRUE(arr_node.is_array());
    EXPECT_EQ(arr_node.size(), 3u);
    EXPECT_EQ(arr_node[-1].to<int>(), 30);
    EXPECT_EQ(arr_node[-3].to<int>(), 10);

    // 自动扩展步长内（index=5 < 3 + 4）
    arr_node[5] = 60;
    EXPECT_EQ(arr_node.size(), 6u);
    EXPECT_TRUE(arr_node[3].is_null());
    EXPECT_EQ(arr_node[5].to<int>(), 60);

    // 越界访问经 Reporter 上报 ErrorData::IndexOutOfRange
    alib0::Error err;
    (void)arr_node.array().at(100, alib0::Reporter(err));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorData::IndexOutOfRange));

    // 遍历体验
    int non_null_sum = 0;
    for (auto& elem : arr_node.array()) {
        if (elem.is_value()) {
            non_null_sum += elem.to<int>();
        }
    }
    EXPECT_EQ(non_null_sum, 10 + 20 + 30 + 60);

    EXPECT_TRUE(arr_node.array().erase(-1));
    EXPECT_EQ(arr_node.size(), 5u);
}

TEST(Alib0Data, JumpMergeDiffPruneMigrateAndFormatting) {
    alib0::Data base;
    base["server"]["host"] = "127.0.0.1";
    base["server"]["port"] = 8080;
    base["a/b"]["c~d"] = "escaped";
    base["list"] = {1, 2, 3};

    // RFC 6901 JSON Pointer
    ASSERT_NE(base.jump_ptr("/server/port"), nullptr);
    EXPECT_EQ(base.jump("/server/port").to<int>(), 8080);
    EXPECT_EQ(base.jump("/list/2").to<int>(), 3);
    EXPECT_EQ(base.jump("/a~1b/c~0d").to<std::string_view>(), "escaped");

    // Merge（保留原 host，覆盖 port，新增 tls）
    alib0::Data patch;
    patch["server"]["port"] = 9090;
    patch["server"]["tls"] = true;
    patch["empty_obj"].set_object();

    alib0::Data merged = base.detach();
    merged.merge(patch);
    EXPECT_EQ(merged.jump("/server/host").to<std::string_view>(), "127.0.0.1");
    EXPECT_EQ(merged.jump("/server/port").to<int>(), 9090);
    EXPECT_TRUE(merged.jump("/server/tls").to<bool>());
    EXPECT_TRUE(merged.contains("empty_obj"));

    // Prune 清理空对象
    merged.prune();
    EXPECT_FALSE(merged.contains("empty_obj"));

    // Diff
    alib0::Data added_mod;
    alib0::Data lacking;
    EXPECT_TRUE(base.diff(merged, &added_mod, &lacking));
    EXPECT_EQ(added_mod.jump("/server/port").to<int>(), 9090);
    EXPECT_TRUE(added_mod.jump("/server/tls").to<bool>());
    EXPECT_TRUE(lacking.empty());

    // Migrate: CacheValue -> ConstableValue -> CacheValue
    auto cdata = alib0::migrate_data<alib0::ConstableValue>(merged);
    EXPECT_EQ(cdata.jump("/server/port").to<int>(), 9090);
    auto back = alib0::migrate_data<alib0::CacheValue>(cdata);
    EXPECT_TRUE(back.equals(merged));

    // std::formatter & StreamedContext duck-typed self_forward
    alib0::Data tiny;
    tiny["x"] = 5;
    EXPECT_EQ(std::format("{}", tiny), "{\"x\": 5}");

    alib0::LogSystemConfig lcfg;
    lcfg.consumer_count = 0;
    alib0::LogSystem sys(lcfg);
    std::string logged;
    sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) { logged = rec.body; });
    alib0::Logger log(sys, "DATA");
    log << tiny << alib0::endlog;
    EXPECT_EQ(logged, "{\"x\": 5}");
}

TEST(Alib0Data, StreamingJSONWithRvalueIOContextAndTinyPages) {
    const auto dir = std::filesystem::temp_directory_path() / "alib0_data_json_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto fpath = (dir / "config.json").string();

    alib0::Data src;
    src["title"] = "Hello \"World\"\nLine2";
    src["pi"] = 3.14159;
    src["enabled"] = true;
    src["empty"].set_null();
    src["nums"] = {1, -2, 300};
    src["nested"]["k"] = "v";

    alib0::Error err;
    alib0::data::JSONConfig dump_cfg;
    dump_cfg.sort_object = alib0::data::JSONConfig::sort_asc;

    // 一条龙右值 IOContext 流式写出！
    ASSERT_TRUE(src.dump(
        alib0::load_entry(fpath, alib0::Reporter::silent()).open(alib0::OpenMode::Write, alib0::IOBackend::Std, alib0::Reporter(err)),
        alib0::data::JSON(dump_cfg),
        alib0::Reporter(err)
    ));

    // 用极小页大小（17 字节）测试无回溯跨页边界流式解析（含 Mmap 与 Auto/IOUring）
    for (auto backend : {alib0::IOBackend::Mmap, alib0::IOBackend::Auto, alib0::IOBackend::Std}) {
        alib0::Data loaded;
        alib0::data::JSONConfig parse_cfg;
        parse_cfg.page_size = 17;
        ASSERT_TRUE(loaded.load(
            alib0::load_entry(fpath).open(alib0::OpenMode::Read, backend, alib0::Reporter(err)),
            alib0::data::JSON(parse_cfg),
            alib0::Reporter(err)
        ));
        EXPECT_TRUE(loaded.equals(src, alib0::CompareStrategy::Strict));
    }

    // 测试注释、尾逗号与 UTF-16 代理对（\uD83D\uDE00 -> 😀）
    alib0::Data fancy;
    alib0::data::JSONConfig fancy_cfg;
    fancy_cfg.allow_comments = true;
    fancy_cfg.allow_trailing_commas = true;
    ASSERT_TRUE(fancy.load_from_memory(
        R"({
            // line comment
            "emoji": "\uD83D\uDE00",
            /* block comment */
            "arr": [1, 2, ],
        })",
        alib0::data::JSON(fancy_cfg),
        alib0::Reporter(err)
    ));
    EXPECT_EQ(fancy["emoji"].to<std::string_view>(), "\xF0\x9F\x98\x80");
    EXPECT_EQ(fancy["arr"].size(), 2u);
    EXPECT_FALSE(err.has_error());

    std::filesystem::remove_all(dir);
}

TEST(Alib0Data, StreamingFlatWithRvalueIOContext) {
    const auto dir = std::filesystem::temp_directory_path() / "alib0_data_flat_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto fpath = (dir / "flat.txt").string();

    alib0::Data src;
    src["window"]["x"] = 100;
    src["window"]["y"] = 200;
    src["window"]["title"] = "hello, world";
    src["tags"] = {"a", "b"};
    src["flag"] = true;

    alib0::Error err;
    ASSERT_TRUE(src.dump(
        alib0::load_entry(fpath, alib0::Reporter::silent()).open(alib0::OpenMode::Write, alib0::IOBackend::Std, alib0::Reporter(err)),
        alib0::data::Flat(),
        alib0::Reporter(err)
    ));

    alib0::Data loaded;
    alib0::data::FlatConfig fcfg;
    fcfg.page_size = 13;
    ASSERT_TRUE(loaded.load(
        alib0::load_entry(fpath).open(alib0::OpenMode::Read, alib0::IOBackend::Mmap, alib0::Reporter(err)),
        alib0::data::Flat(fcfg),
        alib0::Reporter(err)
    ));
    EXPECT_EQ(loaded.jump("/window/x").to<int>(), 100);
    EXPECT_EQ(loaded.jump("/window/y").to<int>(), 200);
    EXPECT_EQ(loaded.jump("/window/title").to<std::string_view>(), "hello, world");
    EXPECT_EQ(loaded.jump("/tags/1").to<std::string_view>(), "b");
    EXPECT_TRUE(loaded.jump("/flag").to<bool>());
    EXPECT_FALSE(err.has_error());

    std::filesystem::remove_all(dir);
}

TEST(Alib0Data, StreamingTOMLWithRvalueIOContext) {
    const auto dir = std::filesystem::temp_directory_path() / "alib0_data_toml_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto fpath = (dir / "config.toml").string();

    constexpr std::string_view toml_src = R"(
# Top comment
name = "alib0"
port = 8_080
hex_id = 0xFF
enabled = true
inline = { x = 1, y = "ok" }

[database]
hosts = ["127.0.0.1", "10.0.0.1"]
ratio = 0.75

[[plugins]]
id = "logger"
level = 2

[[plugins]]
id = "io"
level = 3
)";

    alib0::Error err;
    alib0::Data parsed;
    ASSERT_TRUE(parsed.load_from_memory(toml_src, alib0::data::TOML(), alib0::Reporter(err)));
    EXPECT_EQ(parsed["name"].to<std::string_view>(), "alib0");
    EXPECT_EQ(parsed["port"].to<int>(), 8080);
    EXPECT_EQ(parsed["hex_id"].to<int>(), 255);
    EXPECT_TRUE(parsed["enabled"].to<bool>());
    EXPECT_EQ(parsed.jump("/inline/y").to<std::string_view>(), "ok");
    EXPECT_EQ(parsed.jump("/database/hosts/1").to<std::string_view>(), "10.0.0.1");
    EXPECT_EQ(parsed.jump("/plugins/0/id").to<std::string_view>(), "logger");
    EXPECT_EQ(parsed.jump("/plugins/1/level").to<int>(), 3);

    // 一条龙右值 IOContext 写出 + 跨页流式回读
    ASSERT_TRUE(parsed.dump(
        alib0::load_entry(fpath, alib0::Reporter::silent()).open(alib0::OpenMode::Write, alib0::IOBackend::Std, alib0::Reporter(err)),
        alib0::data::TOML(),
        alib0::Reporter(err)
    ));

    alib0::Data roundtrip;
    alib0::data::TOMLConfig tcfg;
    tcfg.page_size = 19;
    ASSERT_TRUE(roundtrip.load(
        alib0::load_entry(fpath).open(alib0::OpenMode::Read, alib0::IOBackend::Mmap, alib0::Reporter(err)),
        alib0::data::TOML(tcfg),
        alib0::Reporter(err)
    ));
    EXPECT_TRUE(roundtrip.equals(parsed, alib0::CompareStrategy::Strict));
    EXPECT_FALSE(err.has_error());

    std::filesystem::remove_all(dir);
}

TEST(Alib0Data, SIMDJSONWithRvalueIOContextAndStringView) {
    const auto dir = std::filesystem::temp_directory_path() / "alib0_data_simdjson_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto fpath = (dir / "simd.json").string();

    alib0::Data src;
    src["name"] = "simdjson_test";
    src["count"] = 987654321;
    src["ratio"] = 0.625;
    src["active"] = true;
    src["empty"].set_null();
    src["arr"] = {10, 20, 30};
    src["nested"]["msg"] = "hello\nworld";

    alib0::Error err;
    ASSERT_TRUE(src.dump(
        alib0::load_entry(fpath, alib0::Reporter::silent()).open(alib0::OpenMode::Write, alib0::IOBackend::Std, err),
        alib0::data::SIMDJSON(),
        err
    ));

    // 通过 IOContext（Mmap / Auto / Std）直接读入 padded_string 并解析
    for (auto backend : {alib0::IOBackend::Mmap, alib0::IOBackend::Auto, alib0::IOBackend::Std}) {
        alib0::Data loaded;
        ASSERT_TRUE(loaded.load(
            alib0::load_entry(fpath, err).open(alib0::OpenMode::Read, backend, err),
            alib0::data::SIMDJSON(),
            err
        ));
        EXPECT_TRUE(loaded.equals(src, alib0::CompareStrategy::Strict));
    }

    // 内存 string_view 解析 + 非法 JSON 报错检查
    alib0::Data bad;
    EXPECT_FALSE(bad.load_from_memory("{invalid json", alib0::data::SIMDJSON(), err));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorData::ParseError));

    std::filesystem::remove_all(dir);
}

TEST(Alib0Data, TomlStrictnessAndJsonFlatFloatPrecision) {
    alib0::Error err;

    // TOML Unicode 转义 + 多行行尾反斜杠折叠
    alib0::Data doc;
    ASSERT_TRUE(doc.load_from_memory(
        "zh = \"\\u4E2D\\u6587\"\n"
        "emoji = \"\\U0001F600\"\n"
        "ml = \"\"\"\n"
        "hello \\\n"
        "   world\"\"\"\n",
        alib0::data::TOML(),
        err
    ));
    EXPECT_EQ(doc["zh"].value().as_string_view(), "中文");
    EXPECT_EQ(doc["emoji"].value().as_string_view(), "\xF0\x9F\x98\x80");
    EXPECT_EQ(doc["ml"].value().as_string_view(), "hello world");

    // TOML 拒绝非法裸标量、数组缺逗号、重复键
    err.clear();
    EXPECT_FALSE(doc.load_from_memory("x = oops\n", alib0::data::TOML(), err));
    EXPECT_TRUE(err.has_error());

    err.clear();
    EXPECT_FALSE(doc.load_from_memory("a = [1 2]\n", alib0::data::TOML(), err));
    EXPECT_TRUE(err.has_error());

    err.clear();
    EXPECT_FALSE(doc.load_from_memory("a = 1\na = 2\n", alib0::data::TOML(), err));
    EXPECT_TRUE(err.has_error());

    // JSON / Flat float_precision
    alib0::Data num;
    num["pi"] = 3.1415926;
    alib0::data::JSONConfig jcfg;
    jcfg.compact_lines = true;
    jcfg.float_precision = 2;
    std::pmr::string jout;
    ASSERT_TRUE(num.dump(jout, alib0::data::JSON(jcfg)));
    EXPECT_EQ(jout, R"({"pi":3.14})");

    alib0::data::FlatConfig fcfg;
    fcfg.float_precision = 3;
    std::pmr::string fout;
    ASSERT_TRUE(num.dump(fout, alib0::data::Flat(fcfg)));
    EXPECT_EQ(fout, "pi=3.142");
}

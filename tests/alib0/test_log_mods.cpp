#include <alib0/extra/rotate_files_manager.h>
#include <alib0/log.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

    std::string read_file_all(const std::filesystem::path& p) {
        std::ifstream ifs(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }

    std::string read_tmp_stream(FILE* fp) {
        std::rewind(fp);
        std::string out;
        char buf[512];
        while (std::size_t n = std::fread(buf, 1, sizeof(buf), fp)) {
            out.append(buf, n);
        }
        return out;
    }

}

TEST(Alib0LogMods, ConsoleTargetPlainAndAnsiColor) {
    FILE* tmp = std::tmpfile();
    ASSERT_NE(tmp, nullptr);

    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);

        sys.add_mod<alib0::ConsoleTarget>("console", alib0::ConsoleConfig {
            .stream = tmp,
            .enable_color = true,
            .force_color = true
        });

        alib0::Logger log(sys, "TTY");
        log.info("green info");
        log.error("red error");
        sys.flush();

        const std::string out = read_tmp_stream(tmp);
        // 仅 [LEVEL] 段被着色并立即复位，正文不再被染成绿色/红色（对齐 alib5）
        EXPECT_NE(out.find("[\033[32mINFO\033[0m]"), std::string::npos);
        EXPECT_NE(out.find(": green info\n"), std::string::npos);
        EXPECT_NE(out.find("[\033[31mERROR\033[0m]"), std::string::npos);
        EXPECT_NE(out.find(": red error\n"), std::string::npos);
    }

    std::fclose(tmp);

    // 校验六分段自定义配色 + 内联标签不串色 + ConsoleBufferTarget
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);

        alib0::ConsoleConfig ccfg;
        ccfg.force_color = true;
        ccfg.head_color_schema = [](const alib0::LogRecord&) -> std::string_view { return "\033[35m"; };
        auto buf = sys.add_mod<alib0::ConsoleBufferTarget>("buf", ccfg);

        alib0::Logger log(sys, "MOD");
        log(alib0::LogLevel::Info) << "before " << alib0::lot::color(alib0::lot::Color::Cyan)
                                   << "cyan" << alib0::lot::reset_color() << " after" << alib0::endlog;
        sys.flush();

        const std::string line = buf->take();
        EXPECT_NE(line.find("[\033[32mINFO\033[0m]"), std::string::npos);
        EXPECT_NE(line.find("[\033[35mMOD\033[0m]"), std::string::npos);
        EXPECT_NE(line.find(": before \033[36mcyan\033[0m after\n"), std::string::npos);
    }
}

TEST(Alib0LogMods, RotateFileTargetSizeRotationAndErrors) {
    const auto dir = std::filesystem::temp_directory_path() / "alib0_rotate_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    // 1. 非法格式串报错且不崩溃
    {
        alib0::Error err;
        alib0::RotateFileTarget bad_fmt(
            alib0::RotateFileConfig { .filepath_fmt = "bad_{invalid}.log" },
            alib0::Reporter(err)
        );
        EXPECT_FALSE(bad_fmt.is_open());
        EXPECT_EQ(bad_fmt.rotate_count(), 0u);
        ASSERT_EQ(err.size(), 1u);
        EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorLog::FormatFailed));
    }

    // 2. 按大小自动轮转
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);

        alib0::Error err;
        alib0::RotateFileConfig rcfg;
        rcfg.filepath_fmt = (dir / "rot_{1}.log").string();
        rcfg.rotate_size = 64; // 每写满 64 字节即轮转
        rcfg.append = false;

        auto rot = sys.add_mod<alib0::RotateFileTarget>("rot", rcfg, alib0::Reporter(err));
        ASSERT_NE(rot, nullptr);
        EXPECT_FALSE(err.has_error());
        EXPECT_TRUE(rot->is_open());
        EXPECT_EQ(rot->rotate_count(), 1u);

        alib0::Logger log(sys, "Rot");
        for (int i = 0; i < 6; ++i) {
            log.info("payload-line-{}-0123456789abcdef", i);
        }
        sys.flush();
        EXPECT_GE(rot->rotate_count(), 3u);
    }

    EXPECT_TRUE(std::filesystem::exists(dir / "rot_0.log"));
    EXPECT_TRUE(std::filesystem::exists(dir / "rot_1.log"));
    EXPECT_TRUE(std::filesystem::exists(dir / "rot_2.log"));
    EXPECT_FALSE(read_file_all(dir / "rot_0.log").empty());

    // 预留的 RotateFilesManager 头文件可用性
    alib0::RotateFilesManager mgr({ .directory = dir.string(), .max_files = 2 });
    EXPECT_TRUE(mgr.sweep());

    std::filesystem::remove_all(dir);
}

TEST(Alib0LogMods, LevelFilterPredicate) {
    alib0::LogSystemConfig cfg;
    cfg.consumer_count = 0;
    alib0::LogSystem sys(cfg);

    std::vector<int> seen;
    sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) {
        seen.push_back(rec.level);
    });
    sys.add_mod<alib0::LevelFilter>("odd_only", alib0::LevelFilter::PredicateFn([](int lvl) {
        return (lvl % 2) == 1;
    }));

    alib0::Logger log(sys, "Lvl");
    log.log(0, "zero");
    log.log(1, "one");
    log.log(2, "two");
    log.log(3, "three");

    ASSERT_EQ(seen.size(), 2u);
    EXPECT_EQ(seen[0], 1);
    EXPECT_EQ(seen[1], 3);
}

TEST(Alib0LogMods, RegexFilterDropKeepRedactAndReDoS) {
    // 1. 编译错误经由 Reporter 上报
    {
        alib0::Error err;
        alib0::RegexFilter bad("[unclosed", alib0::RegexFilter::Mode::DropOnMatch, "[X]", alib0::Reporter(err));
        EXPECT_FALSE(bad.valid());
        ASSERT_EQ(err.size(), 1u);
        EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorLog::RegexCompileFailed));
    }

    // 2. MaskInPlace & Redact Sanitizer 模式：脱敏 IP
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);

        std::vector<std::string> bodies;
        sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) {
            bodies.emplace_back(rec.body);
        });
        sys.add_mod<alib0::RegexFilter>(
            "ip_mask",
            R"(\d+\.\d+\.\d+\.\d+)",
            alib0::RegexFilter::Mode::MaskInPlace
        );

        alib0::Logger log(sys, "Net");
        log.info("connect 192.168.1.10 -> 10.0.0.1 ok");
        log.info("no ip here");

        ASSERT_EQ(bodies.size(), 2u);
        EXPECT_EQ(bodies[0], "connect ************ -> ******** ok");
        EXPECT_EQ(bodies[1], "no ip here");
    }

    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);

        std::vector<std::string> bodies;
        sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) {
            bodies.emplace_back(rec.body);
        });
        sys.add_mod<alib0::RegexFilter>(
            "ip_redact",
            R"(\d+\.\d+\.\d+\.\d+)",
            alib0::RegexFilter::Mode::Redact,
            "[IP]"
        );

        alib0::Logger log(sys, "Net");
        log.info("connect 192.168.1.10 -> 10.0.0.1 ok");
        ASSERT_EQ(bodies.size(), 1u);
        EXPECT_EQ(bodies[0], "connect [IP] -> [IP] ok");
    }

    // 3. DropOnMatch & KeepOnMatch
    {
        alib0::RegexFilter f_keep("^(WARN|ERR):\\s+\\w+$", alib0::RegexFilter::Mode::KeepOnMatch);
        ASSERT_TRUE(f_keep.valid());
        EXPECT_TRUE(f_keep.matches("WARN: disk"));
        EXPECT_TRUE(f_keep.matches("ERR: net_01"));
        EXPECT_FALSE(f_keep.matches("INFO: ok"));
        EXPECT_FALSE(f_keep.matches("WARN: two words"));
    }

    // 4. 抗 ReDoS 线性时间验证
    {
        alib0::RegexFilter redos("(a+)+b", alib0::RegexFilter::Mode::DropOnMatch);
        ASSERT_TRUE(redos.valid());
        const std::string evil(40, 'a');
        EXPECT_FALSE(redos.matches(evil + "c"));
        EXPECT_TRUE(redos.matches(evil + "b"));
    }
}

TEST(Alib0LogMods, CredentialsFilterEmbedDfaSanitizeAndDrop) {
    // 1. 默认 MaskInPlace 模式（原地 std::memset '*'，零分配、等长）
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);

        std::vector<std::string> bodies;
        sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) {
            bodies.emplace_back(rec.body);
        });
        sys.add_mod<alib0::CredentialsFilter>("creds");

        alib0::Logger log(sys, "Auth");
        log.info("normal log message without secrets");
        log.info("openai=sk-proj-1234 done");
        log.info("query user=alice&api_key=secret99&page=1");
        log.info(R"({"password": "hunter2", "user": "bob"})");

        ASSERT_EQ(bodies.size(), 4u);
        EXPECT_EQ(bodies[0], "normal log message without secrets");
        EXPECT_EQ(bodies[1], "openai=************ done");
        EXPECT_EQ(bodies[2], "query user=alice&api_key=********&page=1");
        EXPECT_EQ(bodies[3], R"({"password": "*******", "user": "bob"})");
    }

    // 2. Redact 替换模式（[REDACTED]）
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);

        std::vector<std::string> bodies;
        sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) {
            bodies.emplace_back(rec.body);
        });
        sys.add_mod<alib0::CredentialsFilter>("creds_redact", alib0::CredentialsFilter::Mode::Redact);

        alib0::Logger log(sys, "Auth");
        log.info("normal log message without secrets");
        log.info("openai=sk-proj-AbCdEf1234567890 done");
        log.info("gh token ghp_0123456789abcdefXYZ!");
        log.info("aws AKIAIOSFODNN7EXAMPLE region=us");
        log.info("Authorization: Bearer eyJhbGciOiJIUzI1NiJ9.payload.sig");
        log.info("key:\n-----BEGIN RSA PRIVATE KEY-----\nMIIEowIBAAKCAQEA\n-----END RSA PRIVATE KEY-----\nend");
        log.info("query user=alice&api_key=super_secret_99&page=1");
        log.info(R"({"password": "hunter2", "user": "bob"})");

        ASSERT_EQ(bodies.size(), 8u);
        EXPECT_EQ(bodies[0], "normal log message without secrets");
        EXPECT_EQ(bodies[1], "openai=[REDACTED] done");
        EXPECT_EQ(bodies[2], "gh token [REDACTED]!");
        EXPECT_EQ(bodies[3], "aws [REDACTED] region=us");
        EXPECT_EQ(bodies[4], "Authorization: [REDACTED]");
        EXPECT_EQ(bodies[5], "key:\n[REDACTED]\nend");
        EXPECT_EQ(bodies[6], "query user=alice&api_key=[REDACTED]&page=1");
        EXPECT_EQ(bodies[7], R"({"password": "[REDACTED]", "user": "bob"})");
    }

    // 3. Drop 模式（pre_filter 直接拦截）
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);

        std::vector<std::string> bodies;
        sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) {
            bodies.emplace_back(rec.body);
        });
        sys.add_mod<alib0::CredentialsFilter>("creds_drop", alib0::CredentialsFilter::Mode::Drop);

        alib0::Logger log(sys, "Drop");
        EXPECT_TRUE(log.info("safe line"));
        EXPECT_FALSE(log.info("leak AIzaSyD1234567890abcdef"));
        EXPECT_FALSE(log.info("leak -----BEGIN OPENSSH PRIVATE KEY-----"));
        ASSERT_EQ(bodies.size(), 1u);
        EXPECT_EQ(bodies[0], "safe line");
    }
}

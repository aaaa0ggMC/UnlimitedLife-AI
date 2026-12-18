#include <alib0/log/rotate_files_manager.h>
#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <string>

namespace {

    struct TempDirGuard {
        std::filesystem::path dir;
        explicit TempDirGuard(std::string_view name) {
            dir = std::filesystem::temp_directory_path() / std::string(name);
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
            std::filesystem::create_directories(dir, ec);
        }
        ~TempDirGuard() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    };

    void write_file(const std::filesystem::path& p, std::string_view content) {
        std::FILE* fp = std::fopen(p.c_str(), "wb");
        ASSERT_NE(fp, nullptr);
        if (!content.empty()) {
            ASSERT_EQ(std::fwrite(content.data(), 1, content.size(), fp), content.size());
        }
        std::fclose(fp);
    }

}

TEST(Alib0RotateManager, RotateFileNamingParseAndIsolation) {
    const auto fmt = "logs/app_{0}_{1}.log";
    auto naming = alib0::RotateFileNaming::from_filepath_fmt(fmt);
    EXPECT_EQ(alib0::RotateFileNaming::directory_from_filepath_fmt(fmt), "logs");
    EXPECT_EQ(naming.prefix, "app_");
    EXPECT_EQ(naming.separator, "_");
    EXPECT_EQ(naming.extension, ".log");
    EXPECT_TRUE(naming.include_timestamp);
    EXPECT_EQ(naming.to_filepath_fmt("logs"), fmt);

    auto id1 = naming.match("app_1700000000_3.log");
    ASSERT_TRUE(id1.has_value());
    EXPECT_TRUE(id1->has_timestamp);
    EXPECT_TRUE(id1->has_index);
    EXPECT_EQ(id1->timestamp, 1700000000u);
    EXPECT_EQ(id1->rotate_index, 3u);
    EXPECT_FALSE(id1->is_compressed);

    auto id2 = naming.match("app_1700000000_4.log.gz");
    ASSERT_TRUE(id2.has_value());
    EXPECT_EQ(id2->rotate_index, 4u);
    EXPECT_TRUE(id2->is_compressed);

    // 隔离其他前缀与非法文件名
    EXPECT_FALSE(naming.match("audit_1700000000_1.log").has_value());
    EXPECT_FALSE(naming.match("app_notes.log").has_value());
    EXPECT_FALSE(naming.match("app_1700000000_1.txt").has_value());

    // 单序号格式（兼容默认 log_{1}.txt）
    auto simple = alib0::RotateFileNaming::from_filepath_fmt("log_{1}.txt");
    EXPECT_FALSE(simple.include_timestamp);
    auto sid = simple.match("log_12.txt.gz");
    ASSERT_TRUE(sid.has_value());
    EXPECT_EQ(sid->rotate_index, 12u);
    EXPECT_TRUE(sid->is_compressed);
}

TEST(Alib0RotateManager, MissingDirectoryReportedAtSweep) {
    TempDirGuard tmp("alib0_rfm_missing");
    alib0::RotateFilesManagerConfig cfg;
    cfg.directory = (tmp.dir / "missing").string();
    alib0::RotateFilesManager mgr(cfg);
    alib0::Error err;
    EXPECT_FALSE(mgr.sweep(err));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorIO::NotFound));
}

TEST(Alib0RotateManager, CompressEvictKeepActiveAndSymlinkSafe) {
    TempDirGuard tmp("alib0_rfm_live");
    const auto log_dir = tmp.dir / "logs";
    const auto outside_file = tmp.dir / "outside.log";
    std::filesystem::create_directories(log_dir);
    write_file(outside_file, "DO_NOT_DELETE");
    write_file(log_dir / "other.log", "unrelated-log");

#if !defined(_WIN32)
    // 伪装成受管日志名的软链接：必须被忽略，绝不删除或跟随！
    std::filesystem::create_symlink(outside_file, log_dir / "app_100_0.log");
#endif

    alib0::Error err;
    alib0::RotateFileNaming naming;
    naming.prefix = "app_";
    naming.extension = ".log";
    naming.include_timestamp = true;

    alib0::RotateFileConfig rcfg;
    rcfg.filepath_fmt = naming.to_filepath_fmt(log_dir.string());
    rcfg.rotate_size = 64; // 每次写入触发轮转

    alib0::RotateFileTarget target(rcfg, err);
    ASSERT_TRUE(target.is_open()) << std::format("{}", err);

    // 产出 5 个日志文件（4 个历史 + 1 个活跃）
    for (int i = 0; i < 4; ++i) {
        alib0::LogRecord rec;
        rec.body.assign(100, static_cast<char>('A' + i));
        target.write(rec);
        ASSERT_TRUE(target.force_rotate(err));
    }
    {
        alib0::LogRecord rec;
        rec.body.assign("active-log-content");
        target.write(rec);
        target.flush();
    }
    const std::string active_path = target.current_filepath();
    ASSERT_TRUE(std::filesystem::exists(active_path));

    auto mcfg = alib0::RotateFilesManagerConfig::from_rotate_config(rcfg, &target);
    mcfg.compress_archived = true;
    mcfg.max_files = 2;

    alib0::RotateFilesManager mgr(mcfg);
    alib0::RotateSweepStats stats {};
    ASSERT_TRUE(mgr.sweep(err, &stats)) << std::format("{}", err);

    EXPECT_EQ(stats.scanned, 4u);
    EXPECT_EQ(stats.compressed, 4u);
    EXPECT_EQ(stats.removed, 2u);
    EXPECT_EQ(stats.remaining_files, 2u);

    // 活跃文件、无关日志与软链接目标均完好
    EXPECT_TRUE(std::filesystem::exists(active_path));
    EXPECT_TRUE(std::filesystem::exists(log_dir / "other.log"));
    EXPECT_TRUE(std::filesystem::exists(outside_file));
#if !defined(_WIN32)
    EXPECT_TRUE(std::filesystem::is_symlink(log_dir / "app_100_0.log"));
#endif

    // 验证 pack_all 把剩余 2 个历史归档打包成 .tar.gz（到内存 Entry）
    auto packed = alib0::load_entry_from_memory();
    ASSERT_TRUE(mgr.pack_all(packed, {}, err)) << std::format("{}", err);
    const auto sp = packed.memory_span();
    ASSERT_GE(sp.size(), 18u);
    EXPECT_EQ(static_cast<unsigned char>(sp[0]), 0x1fu);
    EXPECT_EQ(static_cast<unsigned char>(sp[1]), 0x8bu);

    target.close();
}

TEST(Alib0RotateManager, MaxTotalBytesAndMaxAgeEviction) {
    TempDirGuard tmp("alib0_rfm_quotas");
    const std::string payload(1024, 'Z');

    write_file(tmp.dir / "srv_1000_0.log", payload);
    write_file(tmp.dir / "srv_1000_1.log", payload);
    write_file(tmp.dir / "srv_1000_2.log", payload);
    write_file(tmp.dir / "srv_1000_3.log", payload);

    // 把最旧文件的时间改到 2 小时前，验证 max_age_seconds 淘汰
    const auto old_time = std::filesystem::file_time_type::clock::now() - std::chrono::hours(2);
    std::filesystem::last_write_time(tmp.dir / "srv_1000_0.log", old_time);

    alib0::RotateFilesManagerConfig cfg;
    cfg.directory = tmp.dir.string();
    cfg.naming.prefix = "srv_";
    cfg.naming.extension = ".log";
    cfg.naming.include_timestamp = true;
    cfg.max_files = 0;
    cfg.max_age_seconds = 3600;   // 淘汰 0 号（2 小时前）
    cfg.max_total_bytes = 2048;   // 剩余 3 个共 3072B -> 再淘汰 1 号，保留 2 & 3 号

    alib0::Error err;
    alib0::RotateFilesManager mgr(cfg);
    alib0::RotateSweepStats stats {};
    ASSERT_TRUE(mgr.sweep(err, &stats)) << std::format("{}", err);

    EXPECT_EQ(stats.scanned, 4u);
    EXPECT_EQ(stats.removed, 2u);
    EXPECT_EQ(stats.remaining_files, 2u);
    EXPECT_EQ(stats.remaining_bytes, 2048u);
    EXPECT_FALSE(std::filesystem::exists(tmp.dir / "srv_1000_0.log"));
    EXPECT_FALSE(std::filesystem::exists(tmp.dir / "srv_1000_1.log"));
    EXPECT_TRUE(std::filesystem::exists(tmp.dir / "srv_1000_2.log"));
    EXPECT_TRUE(std::filesystem::exists(tmp.dir / "srv_1000_3.log"));
}

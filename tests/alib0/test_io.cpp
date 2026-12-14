#include <alib0/io.h>
#include <alib0/log.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <format>
#include <fstream>
#include <string>

namespace {

    struct TempDirGuard {
        std::filesystem::path dir;

        explicit TempDirGuard(std::string_view name)
            : dir(std::filesystem::temp_directory_path() / name) {
            std::filesystem::remove_all(dir);
            std::filesystem::create_directories(dir);
        }

        ~TempDirGuard() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    };

    void touch_file(const std::filesystem::path& p, std::string_view content) {
        std::ofstream ofs(p, std::ios::binary);
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

}

TEST(Alib0IO, EntryLoadAndReadOnlyMetadata) {
    TempDirGuard tmp("alib0_io_basic");
    const auto fpath = tmp.dir / "hello.txt";

    // 不存在路径：require_exists = true 上报 ErrorIO::NotFound
    alib0::Error err;
    auto missing = alib0::load_entry(fpath.string(), true, std::pmr::get_default_resource(), alib0::Reporter(err));
    EXPECT_TRUE(missing.invalid());
    EXPECT_FALSE(static_cast<bool>(missing));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorIO::NotFound));

    touch_file(fpath, "hello alib0!");
    err.clear();
    auto entry = alib0::load_entry(fpath.string(), true, std::pmr::get_default_resource(), alib0::Reporter(err));
    ASSERT_TRUE(entry.valid());
    EXPECT_FALSE(err.has_error());
    EXPECT_TRUE(entry.is_regular());
    EXPECT_EQ(entry.filename(), "hello.txt");
    EXPECT_EQ(entry.stem(), "hello");
    EXPECT_EQ(entry.extension(), ".txt");

    auto fsz = entry.file_size(alib0::Reporter(err));
    ASSERT_TRUE(fsz.has_value());
    EXPECT_EQ(*fsz, 12u);
    EXPECT_FALSE(entry.updated(alib0::Reporter(err)));

    // std::formatter & LogSelfForward
    EXPECT_NE(std::format("{}", entry).find("type=regular"), std::string::npos);

    alib0::LogSystemConfig lcfg;
    lcfg.consumer_count = 0;
    alib0::LogSystem sys(lcfg);
    std::string logged;
    sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) { logged = rec.body; });
    alib0::Logger log(sys, "IO");
    log << entry << alib0::endlog;
    EXPECT_NE(logged.find("hello.txt"), std::string::npos);
    EXPECT_NE(logged.find("type=regular"), std::string::npos);
}

TEST(Alib0IO, EntryDirectoryCacheOperatorBracketsAndCall) {
    TempDirGuard tmp("alib0_io_dir");
    std::filesystem::create_directories(tmp.dir / "sub" / "nested");
    touch_file(tmp.dir / "a.txt", "A");
    touch_file(tmp.dir / "sub" / "b.txt", "BB");
    touch_file(tmp.dir / "sub" / "nested" / "c.txt", "CCC");

    auto root = alib0::load_entry(tmp.dir.string());
    ASSERT_TRUE(root.is_directory());
    EXPECT_EQ(root.path.back(), alib0::io_path_sep);

    // operator() 按需探测（不扫描整目录）
    const auto& nested_c = root("sub/nested/c.txt");
    ASSERT_TRUE(nested_c.valid());
    EXPECT_EQ(nested_c.filename(), "c.txt");
    EXPECT_EQ(nested_c.file_size().value_or(0), 3u);
    EXPECT_TRUE(root("does/not/exist.txt").invalid());

    // operator[] 懒扫描目录并缓存
    EXPECT_EQ(root.elements_size(), 2u); // a.txt + sub/
    const auto& a = root["a.txt"];
    ASSERT_TRUE(a.valid());
    EXPECT_EQ(a.file_size().value_or(0), 1u);

    const auto& sub = root["sub"]; // 不带尾部 '/' 也能命中
    ASSERT_TRUE(sub.is_directory());
    EXPECT_EQ(sub["b.txt"].file_size().value_or(0), 2u);

    // 新增文件后 rescan 可见
    touch_file(tmp.dir / "new.txt", "NEW!");
    EXPECT_TRUE(root["new.txt"].invalid());
    root.rescan();
    EXPECT_EQ(root["new.txt"].file_size().value_or(0), 4u);
}

TEST(Alib0IO, TraverseFilesDepthAndIgnore) {
    TempDirGuard tmp("alib0_io_traverse");
    std::filesystem::create_directories(tmp.dir / "keep_dir" / "deep");
    std::filesystem::create_directories(tmp.dir / "skip_dir");
    touch_file(tmp.dir / "root.txt", "r");
    touch_file(tmp.dir / "keep_dir" / "mid.txt", "m");
    touch_file(tmp.dir / "keep_dir" / "deep" / "leaf.txt", "l");
    touch_file(tmp.dir / "skip_dir" / "ignored.txt", "x");

    alib0::TraverseConfig cfg1;
    cfg1.depth = 1;
    auto res1 = alib0::traverse_files(tmp.dir.string(), cfg1);
    ASSERT_EQ(res1.size(), 1u);
    EXPECT_EQ(res1.relative_path(res1.entries[0]), "root.txt");

    alib0::TraverseConfig cfg2;
    cfg2.depth = -1;
    cfg2.ignore.push_back([](std::string_view rel) {
        return rel.starts_with("skip_dir");
    });
    auto res2 = alib0::traverse_files(tmp.dir.string(), cfg2);
    EXPECT_EQ(res2.size(), 3u);

    alib0::Error err;
    auto bad = alib0::traverse_files((tmp.dir / "root.txt").string(), cfg1, std::pmr::get_default_resource(), alib0::Reporter(err));
    EXPECT_TRUE(bad.empty());
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorIO::NotDirectory));
}

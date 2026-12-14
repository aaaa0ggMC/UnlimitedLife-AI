#include <alib0/io.h>
#include <alib0/log.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <format>
#include <string>
#include <vector>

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

}

TEST(Alib0IO, EntryLoadReadWriteAndMetadata) {
    TempDirGuard tmp("alib0_io_basic");
    const std::string file_path = (tmp.dir / "hello.txt").string();

    // 不存在路径：require_exists = true 上报 ErrorIO::NotFound
    alib0::Error err;
    auto missing = alib0::load_entry(file_path, true, std::pmr::get_default_resource(), alib0::Reporter(err));
    EXPECT_TRUE(missing.invalid());
    EXPECT_FALSE(static_cast<bool>(missing));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorIO::NotFound));

    // 写入与读取
    err.clear();
    EXPECT_EQ(alib0::write_all(file_path, "hello alib0", false, alib0::Reporter(err)), 11u);
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(alib0::write_all(file_path, "!", true, alib0::Reporter(err)), 1u);

    auto entry = alib0::load_entry(file_path, true, std::pmr::get_default_resource(), alib0::Reporter(err));
    ASSERT_TRUE(entry.valid());
    EXPECT_TRUE(entry.is_regular());
    EXPECT_EQ(entry.filename(), "hello.txt");
    EXPECT_EQ(entry.stem(), "hello");
    EXPECT_EQ(entry.extension(), ".txt");

    auto fsz = entry.file_size(alib0::Reporter(err));
    ASSERT_TRUE(fsz.has_value());
    EXPECT_EQ(*fsz, 12u);

    std::string full;
    EXPECT_EQ(entry.read(full, 0, alib0::Reporter(err)), 12u);
    EXPECT_EQ(full, "hello alib0!");

    std::vector<std::byte> partial;
    EXPECT_EQ(entry.read(partial, 5, alib0::Reporter(err)), 5u);
    EXPECT_EQ(partial.size(), 5u);
    EXPECT_EQ(entry.read_string(5), "hello");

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
    alib0::write_all((tmp.dir / "a.txt").string(), "A");
    alib0::write_all((tmp.dir / "sub" / "b.txt").string(), "B");
    alib0::write_all((tmp.dir / "sub" / "nested" / "c.txt").string(), "C");

    auto root = alib0::load_entry(tmp.dir.string());
    ASSERT_TRUE(root.is_directory());
    EXPECT_EQ(root.path.back(), alib0::io_path_sep);

    // operator() 按需探测（不扫描整目录）
    const auto& nested_c = root("sub/nested/c.txt");
    ASSERT_TRUE(nested_c.valid());
    EXPECT_EQ(nested_c.read_string(), "C");
    EXPECT_TRUE(root("does/not/exist.txt").invalid());

    // operator[] 懒扫描目录并缓存
    EXPECT_EQ(root.elements_size(), 2u); // a.txt + sub/
    const auto& a = root["a.txt"];
    ASSERT_TRUE(a.valid());
    EXPECT_EQ(a.read_string(), "A");

    const auto& sub = root["sub"]; // 不带尾部 '/' 也能命中
    ASSERT_TRUE(sub.is_directory());
    EXPECT_EQ(sub["b.txt"].read_string(), "B");

    // 新增文件后 rescan 可见
    alib0::write_all((tmp.dir / "new.txt").string(), "NEW");
    EXPECT_TRUE(root["new.txt"].invalid());
    root.rescan();
    EXPECT_EQ(root["new.txt"].read_string(), "NEW");
}

TEST(Alib0IO, TraverseFilesDepthAndIgnore) {
    TempDirGuard tmp("alib0_io_traverse");
    std::filesystem::create_directories(tmp.dir / "keep_dir" / "deep");
    std::filesystem::create_directories(tmp.dir / "skip_dir");
    alib0::write_all((tmp.dir / "root.txt").string(), "r");
    alib0::write_all((tmp.dir / "keep_dir" / "mid.txt").string(), "m");
    alib0::write_all((tmp.dir / "keep_dir" / "deep" / "leaf.txt").string(), "l");
    alib0::write_all((tmp.dir / "skip_dir" / "ignored.txt").string(), "x");

    // 1. 深度 = 1
    alib0::TraverseConfig cfg1;
    cfg1.depth = 1;
    auto res1 = alib0::traverse_files(tmp.dir.string(), cfg1);
    ASSERT_EQ(res1.size(), 1u);
    EXPECT_EQ(res1.relative_path(res1.entries[0]), "root.txt");

    // 2. 全深度 + ignore skip_dir
    alib0::TraverseConfig cfg2;
    cfg2.depth = -1;
    cfg2.ignore.push_back([](std::string_view rel) {
        return rel.starts_with("skip_dir");
    });
    auto res2 = alib0::traverse_files(tmp.dir.string(), cfg2);
    EXPECT_EQ(res2.size(), 3u); // root.txt, keep_dir/mid.txt, keep_dir/deep/leaf.txt

    // 3. 非目录路径报错 ErrorIO::NotDirectory
    alib0::Error err;
    auto bad = alib0::traverse_files((tmp.dir / "root.txt").string(), cfg1, std::pmr::get_default_resource(), alib0::Reporter(err));
    EXPECT_TRUE(bad.empty());
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorIO::NotDirectory));
}

TEST(Alib0IO, EntryCreateAndRemoveLifecycle) {
    TempDirGuard tmp("alib0_io_mutate");
    alib0::Entry dir_entry;
    dir_entry.path.assign((tmp.dir / "x" / "y").string());

    alib0::Error err;
    EXPECT_TRUE(dir_entry.create_directories(alib0::Reporter(err)));
    EXPECT_FALSE(err.has_error());
    EXPECT_TRUE(dir_entry.is_directory());

    const std::string fp = std::string(dir_entry.path) + "f.bin";
    alib0::write_all(fp, "123456");
    auto f = alib0::load_entry(fp);
    EXPECT_TRUE(f.remove(alib0::Reporter(err)));
    EXPECT_TRUE(f.invalid());

    EXPECT_GE(dir_entry.remove_all(alib0::Reporter(err)), 1u);
    EXPECT_TRUE(dir_entry.invalid());
}

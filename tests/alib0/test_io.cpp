#include <alib0/dsl.h>
#include <alib0/io.h>
#include <alib0/log.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <thread>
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

    void touch_file(const std::filesystem::path& p, std::string_view content) {
        std::ofstream ofs(p, std::ios::binary);
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

}

TEST(Alib0IO, PolicyLoadLazyMetadataAndSharedInvalidation) {
    using namespace alib0;
    TempDirGuard tmp("alib0_io_lazy_stat");
    const auto path = tmp.dir / "a.txt";
    Error err;
    auto file = load_entry<source::Native>(path.string(), err);
    auto alias = file;
    ASSERT_TRUE(file.valid());
    EXPECT_EQ(file.filename(), "a.txt");
    EXPECT_EQ(file.cached_type(), EntryType::None);
    touch_file(path, "first");
    ASSERT_EQ(alias.size(err), 5u);
    EXPECT_EQ(file.cached_type(), EntryType::Regular);
    EXPECT_TRUE(file.update_time(err));
    touch_file(path, "different");
    EXPECT_EQ(file.size(err), 5u);
    ASSERT_TRUE(file.sync_metadata(err));
    EXPECT_EQ(alias.size(err), 9u);
    ASSERT_TRUE(file.open(OpenMode::Write, native::Sync{}, err).write_all("new", err));
    EXPECT_EQ(alias.size(err), 3u);
    auto mapped = file.open(native::Mmap{}, err);
    ASSERT_EQ(mapped.backend(), IOBackend::Mmap);
    EXPECT_EQ(mapped.mapped_span().size(), 3u);
    auto async = alias.open(native::Async{}, err);
    EXPECT_TRUE(async.is_async());
    EXPECT_EQ(async.get_text(err).value_or(""), "new");
    ASSERT_FALSE(err.has_error());
#if defined(__linux__)
    const auto strict_path = tmp.dir / "strict";
    touch_file(strict_path, "keep");
    auto strict = load_entry(strict_path.string()).open(OpenMode::Write, native::IOUring{}, err);
    if (strict) {
        EXPECT_EQ(strict.backend(), IOBackend::IOUring);
    } else {
        ASSERT_TRUE(err.has_error());
        EXPECT_EQ(err[0].code, static_cast<std::int64_t>(ErrorIO::BackendUnavailable));
        EXPECT_EQ(std::filesystem::file_size(strict_path), 4u);
        err.clear();
    }
#endif
    auto mem = load_entry<source::Memory>(EntryType::Regular, err);
    EXPECT_FALSE(mem.open(native::Sync{}, err));
    EXPECT_TRUE(err.has_error());
}

TEST(Alib0IO, LazyFilesShareLoadingAndRetry) {
    using namespace alib0;
    Error err;
    std::atomic<int> calls {0};
    auto file = load_entry<source::LazyMemory>(3u, [&](source::Buffer& data, Reporter) {
        calls.fetch_add(1, std::memory_order_relaxed);
        data.assign(3, std::byte{'z'});
        return true;
    }, err);
    EXPECT_EQ(file.size(err), 3u);
    EXPECT_TRUE(file.memory_span().empty());
    EXPECT_FALSE(file.is_materialized());
    EXPECT_EQ(calls.load(std::memory_order_relaxed), 0);
    {
        std::vector<std::jthread> readers;
        for (int i = 0; i < 8; ++i) readers.emplace_back([file] {
            EXPECT_EQ(file.open().memory_text(), "zzz");
        });
    }
    EXPECT_EQ(calls.load(std::memory_order_relaxed), 1);
    EXPECT_TRUE(file.is_materialized());
    auto lazy = load_entry<source::LazyMemory>(2u, [n = 1](source::Buffer& data, Reporter) mutable {
        data.assign(n++, std::byte{'x'});
        return true;
    });
    auto tar = load_entry<source::Memory>(EntryType::Regular);
    EXPECT_FALSE(lazy.copy_to(tar, transfer::Tar{}, err));
    EXPECT_TRUE(err.has_error());
    EXPECT_FALSE(lazy.is_materialized());
    EXPECT_TRUE(lazy.memory_span().empty());
    err.clear();
    ASSERT_TRUE(lazy.copy_to(tar, transfer::Tar{}, err));
    EXPECT_EQ(tar.memory_text().substr(512, 2), "xx");
    auto discard = load_entry<source::LazyMemory>(1u, [](source::Buffer&, Reporter) {
        ADD_FAILURE() << "truncate must not load previous content";
        return false;
    });
    ASSERT_TRUE(discard.open(OpenMode::Write, err).write_all("hello", err));
    EXPECT_EQ(discard.size(err), 5u);
    EXPECT_FALSE(err.has_error());
}

TEST(Alib0IO, ParentFollowsMountAndStopsAtRoot) {
    using namespace alib0;
    TempDirGuard tmp("alib0_io_parent");
    const auto disk = tmp.dir / "sandbox";
    std::filesystem::create_directories(disk / "sub");
    touch_file(disk / "sub/ok", "ok");
    auto mounted = load_entry(disk.string());
    auto root = load_entry<source::Memory>();
    root["one"] = mounted;
    root["two"] = mounted;
    auto one = root("one/sub/ok");
    auto two = root("two/sub/ok");
    ASSERT_TRUE(one.is_regular());
    EXPECT_EQ(one.parent().filename(), "sub");
    EXPECT_EQ(one.parent().parent().filename(), "one");
    EXPECT_EQ(two.parent().parent().filename(), "two");
    EXPECT_TRUE(one.parent().parent().parent().same_resource(root));
    EXPECT_FALSE(root.parent());
    EXPECT_FALSE(mounted.parent());
    EXPECT_EQ(mounted.filename(), "sandbox");
    EXPECT_EQ(one.native_path(), (disk / "sub/ok").string());
    for (auto key : {"..", "../", "..\\", ".", "a/b", "C:foo", "/", "\\"}) {
        EXPECT_FALSE(root[key]) << key;
        EXPECT_FALSE(mounted[key]) << key;
    }
    for (auto key : {"sub/../sub/ok", "sub\\..\\sub\\ok", "./sub/ok", "sub//../sub/ok", "../sandbox/sub/ok"}) {
        EXPECT_FALSE(mounted(key)) << key;
        EXPECT_FALSE(root(std::string("one/") + key)) << key;
    }
    auto anonymous = load_entry<source::MemoryView>("view");
    EXPECT_TRUE(anonymous.filename().empty());
    Entry kept;
    {
        auto dir = load_entry<source::Memory>();
        dir["alias"] = anonymous;
        kept = dir["alias"];
        EXPECT_TRUE(kept.parent().same_resource(dir));
    }
    EXPECT_FALSE(kept.parent());
    EXPECT_EQ(kept.filename(), "alias");
    EXPECT_EQ(kept.memory_text(), "view");
}

#if !defined(_WIN32)
TEST(Alib0IO, CachedNativeChildrenRejectReplacedDirectory) {
    using namespace alib0;
    TempDirGuard tmp("alib0_io_cache_boundary");
    const auto base = tmp.dir / "base";
    const auto outside = tmp.dir / "outside";
    std::filesystem::create_directories(base / "child");
    std::filesystem::create_directory(outside);
    touch_file(base / "child/file", "before");
    touch_file(outside / "file", "must survive");
    auto root = load_entry(base.string());
    auto child = root["child"];
    auto file = child["file"];
    ASSERT_TRUE(file.is_regular());
    std::filesystem::remove_all(base / "child");
    std::filesystem::create_directory_symlink(outside, base / "child");
    Error err;
    EXPECT_FALSE(root("child/file"));
    EXPECT_FALSE(file.open(OpenMode::Write, native::Sync{}, err));
    EXPECT_FALSE(file.rm(err));
    EXPECT_FALSE(child.create("other", EntryType::Regular, err));
    auto export_tree = load_entry<source::Memory>();
    ASSERT_TRUE(export_tree.create("child/other", EntryType::Regular));
    EXPECT_FALSE(export_tree.copy_to(root, transfer::Raw{}, err));
    std::filesystem::create_symlink(outside / "file", base / "link");
    auto dest = load_entry((base / "link").string());
    EXPECT_FALSE(load_entry<source::MemoryView>("bad").copy_to(dest, transfer::Raw{}, err));
    EXPECT_FALSE(std::filesystem::exists(outside / "other"));
    ASSERT_TRUE(std::filesystem::exists(outside / "file"));
    EXPECT_EQ(std::filesystem::file_size(outside / "file"), 12u);
}
#endif

TEST(Alib0IO, EntryLoadAndReadOnlyMetadata) {
    TempDirGuard tmp("alib0_io_basic");
    const auto fpath = tmp.dir / "hello.txt";

    // 缺失是正常的探测结果，依赖该节点的操作才报告错误。
    alib0::Error err;
    auto missing = alib0::load_entry(fpath.string(), err);
    EXPECT_TRUE(missing.valid());
    EXPECT_FALSE(missing.exists(err));
    EXPECT_EQ(missing.filename(), "hello.txt");
    EXPECT_TRUE(missing.sync_metadata(err));
    EXPECT_FALSE(err.has_error());
    EXPECT_FALSE(missing.file_size(err));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorIO::NotFound));

    touch_file(fpath, "hello alib0!");
    err.clear();
    auto entry = alib0::load_entry(fpath.string(), err);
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
    EXPECT_NE(std::format("{}", entry).find("type=Regular"), std::string::npos);

    alib0::LogSystemConfig lcfg;
    lcfg.consumer_count = 0;
    alib0::LogSystem sys(lcfg);
    std::string logged;
    sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) { logged = rec.body; });
    alib0::Logger log(sys, "IO");
    log << entry << alib0::endlog;
    EXPECT_NE(logged.find("hello.txt"), std::string::npos);
    EXPECT_NE(logged.find("type=Regular"), std::string::npos);
}

TEST(Alib0IO, DeferredMissingAndMetadataTransitions) {
    TempDirGuard tmp("alib0_io_refresh");
    const auto p = tmp.dir / "item";
    alib0::Error err;
    auto e = alib0::load_entry(p.string(), err);
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(e.elements_size(err), 0u);
    EXPECT_FALSE(e.updated(err));
    ASSERT_EQ(err.size(), 2u);
    for (const auto& record : err.records) {
        EXPECT_EQ(record.code, static_cast<std::int64_t>(alib0::ErrorIO::NotFound));
    }
    err.clear();
    ASSERT_TRUE(e.open(alib0::OpenMode::Write, alib0::IOBackend::Std, err).write_all("data", err));
    ASSERT_TRUE(e.sync_metadata(err));
    ASSERT_TRUE(e.is_regular());
    EXPECT_EQ(e.file_size(err), 4u);
    std::filesystem::remove(p);
    std::filesystem::create_directory(p);
    touch_file(p / "old", "cached");
    e.sync(err);
    ASSERT_TRUE(e.is_directory());
    EXPECT_TRUE(e("old"));
    e.ignore("old");
    ASSERT_TRUE(e.sync_metadata(err));
    EXPECT_FALSE(e["old"]);
    e.sync(err);
    EXPECT_TRUE(e["old"]);
    std::filesystem::remove_all(p);
    touch_file(p, "replaced");
    ASSERT_TRUE(e.sync_metadata(err));
    EXPECT_TRUE(e.is_regular());
    EXPECT_EQ(e.file_size(err), 8u);
    EXPECT_EQ(e.elements_size(err), 0u);
    std::filesystem::remove(p);
    e.sync(err);
    EXPECT_FALSE(e.exists(err));
    std::filesystem::create_directory(p);
    ASSERT_TRUE(e.sync_metadata(err));
    EXPECT_TRUE(e.is_directory());
    std::filesystem::remove(p);
    ASSERT_TRUE(e.sync_metadata(err));
    ASSERT_FALSE(e.exists(err));
    touch_file(p, "back");
    ASSERT_TRUE(e.sync_metadata(err));
    EXPECT_EQ(e.file_size(err), 4u);
    EXPECT_FALSE(err.has_error());
    EXPECT_TRUE(alib0::load_entry("", err).invalid());
    EXPECT_TRUE(err.has_error());
}

TEST(Alib0IO, RecursiveCreateAndCacheRefresh) {
    using enum alib0::EntryType;
    TempDirGuard tmp("alib0_io_create");
    alib0::Error err;
    auto dir = alib0::load_entry((tmp.dir / "a/b").string() + "///", err);
    ASSERT_TRUE(dir.create(Directory, err));
    ASSERT_TRUE(dir.create(Directory, err));
    EXPECT_EQ(dir.filename(), "b");
    EXPECT_EQ(dir.elements_size(err), 0u);
    ASSERT_TRUE(dir.create("nested//dir/data", Regular, err));
    EXPECT_TRUE(dir["nested"].is_directory());
    EXPECT_TRUE(dir("nested/dir/data").is_regular());
    touch_file(tmp.dir / "a/b/nested/dir/data", "preserve");
    ASSERT_TRUE(dir.create("nested/dir/data", Regular, err));
    EXPECT_EQ(dir("nested/dir/data").file_size(err), 8u);
    auto file = alib0::load_entry((tmp.dir / "other/deep/file").string(), err);
    ASSERT_TRUE(file.create(Regular, err));
    touch_file(tmp.dir / "other/deep/file", "keep");
    ASSERT_TRUE(file.create(Regular, err));
    EXPECT_EQ(file.file_size(err), 4u);
    EXPECT_FALSE(err.has_error());
    EXPECT_FALSE(file.create(Directory, err));
    EXPECT_FALSE(dir.create("bad/", Regular, err));
    EXPECT_FALSE(dir.create("../escape", Directory, err));
    EXPECT_FALSE(dir.create("/absolute", Directory, err));
    EXPECT_FALSE(dir.create("nested/dir/data", Directory, err));
    EXPECT_FALSE(dir.create("new", Symlink, err));
    EXPECT_FALSE(std::filesystem::exists(tmp.dir / "a/escape"));
    EXPECT_TRUE(err.has_error());
#if !defined(_WIN32)
    std::filesystem::create_directory_symlink(tmp.dir, tmp.dir / "a/b/link");
    EXPECT_FALSE(dir.create("link/outside", Regular, err));
    EXPECT_FALSE(std::filesystem::exists(tmp.dir / "outside"));
#endif
}

TEST(Alib0IO, MemoryTreeCreateLookupAndArchive) {
    using enum alib0::EntryType;
    TempDirGuard tmp("alib0_io_memory_create");
    alib0::Error err;
    auto root = alib0::load_entry<alib0::source::Memory>();
    ASSERT_TRUE(root.create("assets/shaders/cube.vert", Regular, err));
    ASSERT_TRUE(root.create("logs//empty///", Directory, err));
    ASSERT_TRUE(root["config"].create(Directory, err));
    ASSERT_TRUE(root("assets/shaders/cube.vert").open(alib0::OpenMode::Write).write_all("shader-source", err));
    ASSERT_TRUE(root.create("assets/shaders/cube.vert", Regular, err));
    root.sync(err);
    EXPECT_TRUE(root("logs/empty/").is_directory());
    EXPECT_EQ(root("assets/shaders/cube.vert").memory_text(), "shader-source");
    EXPECT_FALSE(root("no/such/file"));
    EXPECT_EQ(root.elements_size(err), 3u);
    auto tar = alib0::load_entry_from_memory();
    ASSERT_TRUE(root.copy_to(tar, alib0::transfer::Tar{}, err));
    EXPECT_TRUE(tar.memory_text().contains("logs/empty/"));
    EXPECT_TRUE(tar.memory_text().contains("assets/shaders/cube.vert"));
    EXPECT_TRUE(tar.memory_text().contains("shader-source"));
    EXPECT_FALSE(err.has_error());
    root["mounted"] = alib0::load_entry(tmp.dir.string(), err);
    EXPECT_FALSE(root.create("mounted/oops", Regular, err));
    EXPECT_FALSE(std::filesystem::exists(tmp.dir / "oops"));
    EXPECT_FALSE(root.create("assets/shaders/cube.vert/sub", Directory, err));
    EXPECT_FALSE(root.create("bad/../escape", Directory, err));
    EXPECT_FALSE(root("bad"));
    EXPECT_FALSE(root.create("name/", Regular, err));
    EXPECT_TRUE(err.has_error());
}

TEST(Alib0IO, EntryDirectoryCacheOperatorBracketsAndCall) {
    TempDirGuard tmp("alib0_io_dir");
    std::filesystem::create_directories(tmp.dir / "sub" / "nested");
    touch_file(tmp.dir / "a.txt", "A");
    touch_file(tmp.dir / "sub" / "b.txt", "BB");
    touch_file(tmp.dir / "sub" / "nested" / "c.txt", "CCC");

    auto root = alib0::load_entry(tmp.dir.string());
    ASSERT_TRUE(root.is_directory());
    EXPECT_EQ(root.native_path(), tmp.dir.string());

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
    auto bad = alib0::traverse_files((tmp.dir / "root.txt").string(), cfg1, err);
    EXPECT_TRUE(bad.empty());
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorIO::NotDirectory));
}

TEST(Alib0IO, IOContextStdReadWriteAndTryFetch) {
    TempDirGuard tmp("alib0_io_ctx_std");
    const auto fpath = tmp.dir / "data.bin";

    alib0::Error err;
    // 未创建文件时使用 Reporter::silent() 构造 Entry 并写入
    auto entry = alib0::load_entry(fpath.string(), alib0::Reporter::silent());
    EXPECT_FALSE(err.has_error());

    {
        auto wctx = entry.open(alib0::OpenMode::Write, alib0::IOBackend::Std, alib0::Reporter(err));
        ASSERT_TRUE(wctx.is_open());
        EXPECT_EQ(wctx.backend(), alib0::IOBackend::Std);
        EXPECT_FALSE(wctx.is_async());
        EXPECT_TRUE(wctx.write_all("Hello, IOContext!", alib0::Reporter(err)));
        EXPECT_TRUE(wctx.flush(alib0::Reporter(err)));
        wctx.close(alib0::Reporter(err));
        EXPECT_FALSE(wctx.is_open());
    }

    // 追加写
    {
        auto loaded = alib0::load_entry(fpath.string());
        auto actx = loaded.open(alib0::OpenMode::Append, alib0::IOBackend::Std, alib0::Reporter(err));
        ASSERT_TRUE(actx.is_open());
        auto req = actx.write(" +Appended", alib0::io_current_offset, alib0::Reporter(err));
        EXPECT_TRUE(req.is_immediate());
        auto res_opt = actx.try_fetch(req, alib0::Reporter(err));
        ASSERT_TRUE(res_opt.has_value());
        EXPECT_TRUE(res_opt->ok());
        EXPECT_EQ(res_opt->bytes, 10u);
    }

    // 同步读 + ReadWrite 随机覆盖 + formatter / self_forward
    {
        auto loaded = alib0::load_entry(fpath.string());
        auto rctx = loaded.open(alib0::OpenMode::ReadWrite, alib0::IOBackend::Std, alib0::Reporter(err));
        ASSERT_TRUE(rctx.is_open());
        EXPECT_EQ(rctx.size(alib0::Reporter(err)).value_or(0), 27u);

        auto text = rctx.read_all_text(err);
        ASSERT_TRUE(text.has_value());
        EXPECT_EQ(*text, "Hello, IOContext! +Appended");

        // 在偏移 7 处覆盖写入
        auto wreq = rctx.write("alib0_io!", 7, alib0::Reporter(err));
        auto wres = rctx.fetch(wreq, alib0::Reporter(err));
        EXPECT_TRUE(wres.ok());
        EXPECT_EQ(wres.bytes, 9u);

        std::array<std::byte, 9> buf {};
        auto rreq = rctx.read(buf, 7, alib0::Reporter(err));
        auto rres = rctx.try_fetch(rreq, alib0::Reporter(err));
        ASSERT_TRUE(rres.has_value());
        EXPECT_EQ(rres->bytes, 9u);
        EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(buf.data()), buf.size()), "alib0_io!");

        // std::formatter & StreamedContext duck-typed self_forward
        EXPECT_NE(std::format("{}", rctx).find("backend=Std"), std::string::npos);
        EXPECT_NE(std::format("{}", *rres).find("bytes=9"), std::string::npos);

        alib0::LogSystemConfig lcfg;
        lcfg.consumer_count = 0;
        alib0::LogSystem sys(lcfg);
        std::string logged;
        sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) { logged = rec.body; });
        alib0::Logger log(sys, "IO");
        log << rctx << " " << *rres << alib0::endlog;
        EXPECT_NE(logged.find("IOContext("), std::string::npos);
        EXPECT_NE(logged.find("IOResult("), std::string::npos);
    }
    EXPECT_FALSE(err.has_error());
}

TEST(Alib0IO, IOContextIOUringAndAutoConcurrentBatch) {
    TempDirGuard tmp("alib0_io_ctx_uring");
    const auto fpath = tmp.dir / "batch.bin";

    constexpr std::size_t kChunks = 16;
    constexpr std::size_t kChunkSize = 4096;
    std::string payload(kChunks * kChunkSize, '\0');
    for (std::size_t c = 0; c < kChunks; ++c) {
        std::memset(payload.data() + c * kChunkSize, static_cast<int>('A' + c), kChunkSize);
    }

    alib0::Error err;
    auto entry = alib0::load_entry(fpath.string(), alib0::Reporter::silent());
    {
        auto wctx = entry.open(alib0::OpenMode::Write, alib0::IOBackend::Auto, alib0::Reporter(err));
        ASSERT_TRUE(wctx.is_open());
        EXPECT_TRUE(wctx.is_async());
        EXPECT_TRUE(wctx.write_all(payload, alib0::Reporter(err)));
        EXPECT_TRUE(wctx.flush(alib0::Reporter(err)));
    }

    auto loaded = alib0::load_entry(fpath.string());
    auto rctx = loaded.open(alib0::OpenMode::Read, alib0::IOBackend::Auto, alib0::Reporter(err));
    ASSERT_TRUE(rctx.is_open());
    EXPECT_TRUE(rctx.is_async());
    EXPECT_EQ(rctx.size(alib0::Reporter(err)).value_or(0), payload.size());

    // 批量提交 16 个并发 4KiB 读请求
    std::vector<std::array<std::byte, kChunkSize>> bufs(kChunks);
    std::vector<alib0::IORequest> reqs;
    reqs.reserve(kChunks);
    for (std::size_t c = 0; c < kChunks; ++c) {
        reqs.push_back(rctx.read(bufs[c], c * kChunkSize, alib0::Reporter(err)));
        EXPECT_TRUE(reqs.back().valid());
        EXPECT_FALSE(reqs.back().is_immediate());
    }
    EXPECT_EQ(rctx.pending_count(), kChunks);

    // 乱序（逆序）通过 try_fetch + fetch 收割结果，验证乱序 CQE 处理正确
    for (std::size_t i = kChunks; i-- > 0;) {
        alib0::IOResult res;
        if (auto opt = rctx.try_fetch(reqs[i], alib0::Reporter(err)); opt.has_value()) {
            res = *opt;
        } else {
            res = rctx.fetch(reqs[i], alib0::Reporter(err));
        }
        EXPECT_TRUE(res.ok());
        EXPECT_EQ(res.bytes, kChunkSize);
        EXPECT_FALSE(reqs[i].valid());
        EXPECT_EQ(static_cast<char>(bufs[i][0]), static_cast<char>('A' + i));
        EXPECT_EQ(static_cast<char>(bufs[i][kChunkSize - 1]), static_cast<char>('A' + i));
    }
    EXPECT_EQ(rctx.pending_count(), 0u);
    EXPECT_FALSE(err.has_error());
}

TEST(Alib0IO, IOContextAsyncWorkerAndroidPath) {
    TempDirGuard tmp("alib0_io_ctx_worker");
    const auto fpath = tmp.dir / "worker.bin";

    alib0::Error err;
    auto entry = alib0::load_entry(fpath.string(), alib0::Reporter::silent());
    {
        auto wctx = entry.open(alib0::OpenMode::Write, alib0::IOBackend::AsyncWorker, alib0::Reporter(err));
        ASSERT_TRUE(wctx.is_open());
        EXPECT_EQ(wctx.backend(), alib0::IOBackend::AsyncWorker);
        EXPECT_TRUE(wctx.is_async());

        std::string s1 = "0123456789";
        std::string s2 = "ABCDEFGHIJ";
        auto r1 = wctx.write(s1, 0, alib0::Reporter(err));
        auto r2 = wctx.write(s2, 10, alib0::Reporter(err));
        EXPECT_EQ(wctx.fetch(r1, alib0::Reporter(err)).bytes, 10u);
        EXPECT_EQ(wctx.fetch(r2, alib0::Reporter(err)).bytes, 10u);
    }

    auto loaded = alib0::load_entry(fpath.string());
    auto rctx = loaded.open(alib0::OpenMode::Read, alib0::IOBackend::AsyncWorker, alib0::Reporter(err));
    ASSERT_TRUE(rctx.is_open());

    std::array<std::byte, 20> buf {};
    auto req = rctx.read(buf, 0, alib0::Reporter(err));
    std::optional<alib0::IOResult> res_opt;
    while (!(res_opt = rctx.try_fetch(req, alib0::Reporter(err))).has_value()) {
        std::this_thread::yield();
    }
    EXPECT_TRUE(res_opt->ok());
    EXPECT_EQ(res_opt->bytes, 20u);
    EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(buf.data()), 20), "0123456789ABCDEFGHIJ");
    EXPECT_FALSE(err.has_error());
}

TEST(Alib0IO, IOContextErrorHandling) {
    TempDirGuard tmp("alib0_io_ctx_err");
    alib0::Error err;

    // 1. 打开不存在的文件用于读取 -> ErrorIO::NotFound
    auto missing = alib0::load_entry((tmp.dir / "nope.txt").string(), err);
    auto ctx1 = missing.open(alib0::OpenMode::Read, alib0::IOBackend::Std, alib0::Reporter(err));
    EXPECT_FALSE(ctx1.is_open());
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorIO::NotFound));

    // 2. 打开目录 -> ErrorIO::InvalidArgument
    err.clear();
    auto dir_entry = alib0::load_entry(tmp.dir.string());
    auto ctx2 = dir_entry.open(alib0::OpenMode::Read, alib0::IOBackend::Std, alib0::Reporter(err));
    EXPECT_FALSE(ctx2.is_open());
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorIO::InvalidArgument));

    // 3. 只写上下文上读取 + 重复 fetch 已消费请求
    err.clear();
    auto target = alib0::load_entry((tmp.dir / "wonly.txt").string(), alib0::Reporter::silent());
    auto wctx = target.open(alib0::OpenMode::Write, alib0::IOBackend::Std, alib0::Reporter(err));
    ASSERT_TRUE(wctx.is_open());
    std::array<std::byte, 4> dummy {};
    auto bad_read = wctx.read(dummy, 0, alib0::Reporter(err));
    EXPECT_EQ(err[err.size() - 1].code, static_cast<std::int64_t>(alib0::ErrorIO::UnsupportedOperation));
    auto res1 = wctx.fetch(bad_read, alib0::Reporter(err));
    EXPECT_FALSE(res1.ok());
    auto res2 = wctx.fetch(bad_read, alib0::Reporter(err));
    EXPECT_FALSE(res2.ok());
    EXPECT_EQ(err[err.size() - 1].code, static_cast<std::int64_t>(alib0::ErrorIO::InvalidRequest));

#if !defined(__ANDROID__)
    // 4. 非 Android 平台请求 AndroidAsset -> ErrorIO::BackendUnavailable
    err.clear();
    auto ctx_android = target.open(alib0::OpenMode::Read, alib0::IOBackend::AndroidAsset, alib0::Reporter(err));
    EXPECT_FALSE(ctx_android.is_open());
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorIO::BackendUnavailable));
#endif
}

TEST(Alib0IO, IOContextGetAndTryGetAsyncSemantics) {
    TempDirGuard tmp("alib0_io_get_async");
    const auto fpath = tmp.dir / "payload.txt";
    std::string expected(32 * 1024 + 137, '\0');
    for (std::size_t i = 0; i < expected.size(); ++i) {
        expected[i] = static_cast<char>('a' + (i % 26));
    }
    touch_file(fpath, expected);
    auto entry = alib0::load_entry(fpath.string());
    alib0::Error err;

    // 1. 同步后端（Std / Mmap）：try_get_async 返回 nullopt，get 保证拿到完整数据
    for (auto b : {alib0::IOBackend::Std, alib0::IOBackend::Mmap}) {
        auto ctx = entry.open(alib0::OpenMode::Read, b, alib0::Reporter(err));
        ASSERT_TRUE(ctx.is_open());
        EXPECT_FALSE(ctx.try_get_async().has_value());
        auto text = ctx.get_text(err);
        ASSERT_TRUE(text.has_value());
        EXPECT_EQ(std::string_view(*text), expected);
    }

    // 2. 异步后端（Auto / AsyncWorker）：try_get_async 返回 Future，get 自动等待完整数据
    for (auto b : {alib0::IOBackend::Auto, alib0::IOBackend::AsyncWorker}) {
        auto ctx = entry.open(alib0::OpenMode::Read, b, alib0::Reporter(err));
        ASSERT_TRUE(ctx.is_open());
        ASSERT_TRUE(ctx.is_async());

        // try_get_text_async -> 非阻塞轮询 + get()
        auto fut_opt = ctx.try_get_text_async(err);
        ASSERT_TRUE(fut_opt.has_value());
        auto got_async = fut_opt->get(err);
        ASSERT_TRUE(got_async.has_value());
        EXPECT_EQ(std::string_view(*got_async), expected);

        // get() 自动等待异步结果
        auto got_sync = ctx.get(err);
        ASSERT_TRUE(got_sync.has_value());
        ASSERT_EQ(got_sync->size(), expected.size());
        EXPECT_EQ(std::memcmp(got_sync->data(), expected.data(), expected.size()), 0);

        // 提前析构未消费的 Future（验证析构自动等待，不悬空）
        {
            auto abandoned = ctx.try_get_async(err);
            ASSERT_TRUE(abandoned.has_value());
        }
        EXPECT_EQ(ctx.pending_count(), 0u);
    }
    EXPECT_FALSE(err.has_error());
}

TEST(Alib0IO, IOContextMmapZeroCopyAndPagedIterator) {
    TempDirGuard tmp("alib0_io_mmap_pages");
    const auto fpath = tmp.dir / "large.bin";
    constexpr std::size_t kSize = 100003; // 非页对齐大小，检验尾页处理
    std::string payload(kSize, '\0');
    for (std::size_t i = 0; i < kSize; ++i) {
        payload[i] = static_cast<char>((i * 31u + 7u) & 0xFFu);
    }
    touch_file(fpath, payload);

    // 0 字节空文件 Mmap 安全检查
    const auto empty_path = tmp.dir / "empty.bin";
    touch_file(empty_path, "");
    {
        auto empty_entry = alib0::load_entry(empty_path.string());
        auto mctx = empty_entry.open(alib0::OpenMode::Read, alib0::IOBackend::Mmap);
        ASSERT_TRUE(mctx.is_open());
        EXPECT_EQ(mctx.backend(), alib0::IOBackend::Mmap);
        EXPECT_TRUE(mctx.mapped_span().empty());
        std::size_t pages = 0;
        for (auto page : mctx) {
            (void)page;
            ++pages;
        }
        EXPECT_EQ(pages, 0u);
    }

    auto entry = alib0::load_entry(fpath.string());
    alib0::Error err;

    // 1. 验证 Mmap 零拷贝分页（每页指针直接落在 mapped_span 内）
    {
        auto mctx = entry.open(alib0::OpenMode::Read, alib0::IOBackend::Mmap, alib0::Reporter(err));
        ASSERT_TRUE(mctx.is_open());
        EXPECT_EQ(mctx.backend(), alib0::IOBackend::Mmap);
        const auto full = mctx.mapped_span();
        ASSERT_EQ(full.size(), kSize);

        std::string rebuilt;
        rebuilt.reserve(kSize);
        std::uint64_t expected_off = 0;
        auto range = mctx.pages(8192);
        for (auto it = range.begin(); it != range.end(); ++it) {
            auto page = *it;
            EXPECT_EQ(it.offset(), expected_off);
            EXPECT_EQ(page.data(), full.data() + expected_off); // 零拷贝断言
            rebuilt.append(reinterpret_cast<const char*>(page.data()), page.size());
            expected_off += page.size();
        }
        EXPECT_EQ(rebuilt, payload);
    }

    // 2. 全后端分页一致性 + 中途 break 提前析构测试（验证双缓冲预取安全释放）
    for (auto b : {alib0::IOBackend::Std, alib0::IOBackend::Mmap, alib0::IOBackend::Auto, alib0::IOBackend::AsyncWorker}) {
        auto ctx = entry.open(alib0::OpenMode::Read, b, alib0::Reporter(err));
        ASSERT_TRUE(ctx.is_open());

        std::string rebuilt;
        rebuilt.reserve(kSize);
        for (auto page : ctx.pages(8192)) {
            rebuilt.append(reinterpret_cast<const char*>(page.data()), page.size());
        }
        EXPECT_EQ(rebuilt, payload);

        // 中途 break（只读前 2 页，验证预取槽位无泄漏）
        std::size_t seen = 0;
        for (auto page : ctx.pages(4096)) {
            EXPECT_EQ(page.size(), 4096u);
            if (++seen == 2) {
                break;
            }
        }
        EXPECT_EQ(ctx.pending_count(), 0u);
    }

    // 3. Mmap ReadWrite 原地修改 + flush 持久化
    {
        auto rw = entry.open(alib0::OpenMode::ReadWrite, alib0::IOBackend::Mmap, alib0::Reporter(err));
        ASSERT_TRUE(rw.is_open());
        auto mut = rw.mapped_mut_span();
        ASSERT_EQ(mut.size(), kSize);
        mut[0] = std::byte{'Z'};
        mut[1] = std::byte{'!'};
        EXPECT_TRUE(rw.flush(alib0::Reporter(err)));
    }
    {
        auto verify = entry.open(alib0::OpenMode::Read, alib0::IOBackend::Std, alib0::Reporter(err));
        std::array<std::byte, 2> head {};
        auto req = verify.read(head, 0);
        EXPECT_EQ(verify.fetch(req).bytes, 2u);
        EXPECT_EQ(static_cast<char>(head[0]), 'Z');
        EXPECT_EQ(static_cast<char>(head[1]), '!');
    }
    EXPECT_FALSE(err.has_error());
}

TEST(Alib0IO, IOContextMemoryOwnedAndZeroCopyView) {
    alib0::Error err;

    // 1. 拥有型 Memory 读写、随机 seek 扩容、零拷贝视图与分页遍历
    auto mem = alib0::IOContext::from_memory(alib0::OpenMode::ReadWriteCreate);
    ASSERT_TRUE(mem.is_open());
    EXPECT_EQ(mem.backend(), alib0::IOBackend::Memory);
    EXPECT_FALSE(mem.is_async());
    EXPECT_EQ(mem.size(err), 0u);

    EXPECT_TRUE(mem.write_all("hello ", err));
    EXPECT_TRUE(mem.write_all("world!", err));
    EXPECT_EQ(mem.size(err), 12u);
    EXPECT_EQ(mem.memory_text(), "hello world!");

    // 随机覆盖中间字节
    auto wreq = mem.write("ALIB0", 6, err);
    EXPECT_EQ(mem.fetch(wreq, err).bytes, 5u);
    EXPECT_EQ(mem.memory_text(), "hello ALIB0!");

    // 零拷贝分页迭代（页指针直接落在底层 mem_buf 内）
    const auto full_span = mem.mapped_span();
    std::string rebuilt;
    for (auto page : mem.pages(5, err)) {
        EXPECT_GE(page.data(), full_span.data());
        EXPECT_LE(page.data() + page.size(), full_span.data() + full_span.size());
        rebuilt.append(reinterpret_cast<const char*>(page.data()), page.size());
    }
    EXPECT_EQ(rebuilt, "hello ALIB0!");

    // take_memory 移出所有权（零拷贝转移）
    auto taken = mem.take_memory();
    ASSERT_TRUE(taken.has_value());
    EXPECT_EQ(taken->size(), 12u);
    EXPECT_EQ(mem.size(err), 0u);

    // Append 模式追加
    auto app = alib0::IOContext::from_memory(std::move(*taken), alib0::OpenMode::Append);
    EXPECT_TRUE(app.write_all("++", err));
    EXPECT_EQ(app.memory_text(), "hello ALIB0!++");
    app.clear_memory();
    EXPECT_EQ(app.size(err), 0u);

    // 2. 只读零拷贝外部视图（禁止写入并上报 ErrorIO::UnsupportedOperation）
    const std::string src = "zero-copy-memory-view";
    auto view = alib0::IOContext::from_memory_view(src);
    ASSERT_TRUE(view.is_open());
    EXPECT_EQ(view.backend(), alib0::IOBackend::Memory);
    EXPECT_EQ(view.mapped_span().data(), reinterpret_cast<const std::byte*>(src.data()));
    EXPECT_EQ(view.memory_text(), src);
    auto txt = view.get_text(err);
    ASSERT_TRUE(txt.has_value());
    EXPECT_EQ(std::string_view(*txt), src);
    EXPECT_FALSE(view.take_memory().has_value());

    EXPECT_FALSE(err.has_error());
    auto bad_w = view.write("x", 0, err);
    EXPECT_FALSE(view.fetch(bad_w, err).ok());
    EXPECT_TRUE(err.has_error());
}

TEST(Alib0IO, EntryEscapeGuardsSymlinkSafetyAndRm) {
    TempDirGuard tmp("alib0_io_escape_guard");
    const auto outside_dir = tmp.dir / "outside";
    const auto sandbox_dir = tmp.dir / "sandbox";
    std::filesystem::create_directories(outside_dir);
    std::filesystem::create_directories(sandbox_dir / "nested");
    touch_file(outside_dir / "secret.txt", "DO_NOT_TOUCH");
    touch_file(sandbox_dir / "ok.txt", "inside");
    touch_file(sandbox_dir / "nested" / "leaf.txt", "leaf");

#if !defined(_WIN32)
    std::filesystem::create_directory_symlink(outside_dir, sandbox_dir / "escape_link");
#endif

    alib0::Error err;
    auto sandbox = alib0::load_entry(sandbox_dir.string(), err);
    ASSERT_TRUE(sandbox.valid());
    ASSERT_FALSE(err.has_error());

    // 1. operator[] 拦截各类路径逃逸，rm() 绝不碰盘
    for (std::string_view bad : {"..", ".", "../../../", "../outside", "/etc", "/tmp", "nested/leaf.txt"}) {
        err.clear();
        auto& hit = sandbox[bad];
        EXPECT_TRUE(hit.invalid()) << "operator[] should reject: " << bad;
        EXPECT_FALSE(hit.rm(err));
        EXPECT_TRUE(err.has_error());
    }

    // 2. operator() 拦截词法逃逸与绝对路径
    for (std::string_view bad : {"../../../", "../outside", "../outside/secret.txt", "/", "/etc/passwd"}) {
        err.clear();
        auto& hit = sandbox(bad);
        EXPECT_TRUE(hit.invalid()) << "operator() should reject: " << bad;
        EXPECT_FALSE(hit.rm(err));
        EXPECT_TRUE(err.has_error());
    }

    // 3. 显式拒绝删除根目录 "/"
    {
        err.clear();
        auto root_entry = alib0::load_entry("/", err);
        EXPECT_FALSE(root_entry.rm(err));
        EXPECT_TRUE(err.has_error());
    }

#if !defined(_WIN32)
    // 4. 软链接穿透逃逸拦截 + rm() 只删软链接本身，绝不删目标目录！
    EXPECT_TRUE(sandbox("escape_link/secret.txt").invalid());
    {
        err.clear();
        auto& link_entry = sandbox["escape_link"];
        ASSERT_TRUE(link_entry.valid());
        EXPECT_TRUE(link_entry.is_symlink());
        EXPECT_TRUE(link_entry.rm(err));
        EXPECT_FALSE(err.has_error());
        EXPECT_FALSE(std::filesystem::exists(sandbox_dir / "escape_link"));
        // 外部真实目录与文件必须完好无损！
        EXPECT_TRUE(std::filesystem::exists(outside_dir / "secret.txt"));
    }
#endif

    // 5. 合法子项 rm() 生效
    {
        err.clear();
        auto& ok_entry = sandbox["ok.txt"];
        ASSERT_TRUE(ok_entry.valid());
        EXPECT_TRUE(ok_entry.rm(err));
        EXPECT_FALSE(err.has_error());
        EXPECT_FALSE(std::filesystem::exists(sandbox_dir / "ok.txt"));
        EXPECT_FALSE(ok_entry.exists(err));
    }

    // 6. 拒绝目录 copy_to / move_to 到自身或其子目录
    {
        err.clear();
        auto child_dst = alib0::load_entry((sandbox_dir / "nested").string(), err);
        EXPECT_FALSE(sandbox.copy_to(child_dst, alib0::transfer::Raw{}, err));
        EXPECT_TRUE(err.has_error());

        err.clear();
        EXPECT_FALSE(sandbox.move_to(child_dst, alib0::transfer::Raw{}, err));
        EXPECT_TRUE(err.has_error());
        EXPECT_TRUE(std::filesystem::exists(sandbox_dir / "nested" / "leaf.txt"));
    }

    // 确认外部保护文件全程完好
    EXPECT_TRUE(std::filesystem::exists(outside_dir / "secret.txt"));
}

TEST(Alib0IO, EntryIgnoreSyncAndCrossMediaCopyMove) {
    TempDirGuard tmp("alib0_io_transfer");
    const auto src_dir = tmp.dir / "src";
    const auto dst_dir = tmp.dir / "dst";
    std::filesystem::create_directories(src_dir / "keep_sub");
    std::filesystem::create_directories(src_dir / "skip_sub");
    touch_file(src_dir / "keep.txt", "hello-alib0");
    touch_file(src_dir / "drop.tmp", "ignored-file");
    touch_file(src_dir / "keep_sub" / "nested.txt", "nested-data");
    touch_file(src_dir / "skip_sub" / "secret.txt", "ignored-dir");

    alib0::Error err;
    auto src = alib0::load_entry(src_dir.string(), err);
    ASSERT_TRUE(src.valid());

    // 1. ignore() 仅从视图剔除（不删盘），copy_to 自动跳过，sync() 可恢复
    src.ignore({"drop.tmp", "skip_sub"});
    EXPECT_TRUE(src["drop.tmp"].invalid());
    EXPECT_TRUE(src["skip_sub"].invalid());
    EXPECT_TRUE(std::filesystem::exists(src_dir / "drop.tmp"));

    auto dst = alib0::load_entry(dst_dir.string());
    ASSERT_TRUE(src.copy_to(dst, alib0::transfer::Raw{}, err)) << std::format("{}", err);
    EXPECT_TRUE(std::filesystem::exists(dst_dir / "keep.txt"));
    EXPECT_TRUE(std::filesystem::exists(dst_dir / "keep_sub" / "nested.txt"));
    EXPECT_FALSE(std::filesystem::exists(dst_dir / "drop.tmp"));
    EXPECT_FALSE(std::filesystem::exists(dst_dir / "skip_sub"));

    src.sync(err);
    EXPECT_TRUE(src["drop.tmp"].valid());
    EXPECT_TRUE(src["skip_sub"].valid());

    // 2. 跨媒介传输：Disk -> Memory -> Disk + 自定义 IsTransferMethod
    auto mem_dst = alib0::load_entry_from_memory();
    ASSERT_TRUE(src["keep.txt"].copy_to(mem_dst, alib0::transfer::Raw{}, err));
    EXPECT_EQ(mem_dst.memory_text(), "hello-alib0");

    // MemoryView -> Memory（自定义大写转换策略）
    struct UpperTransfer {
        bool transfer(const alib0::Entry& s, alib0::Entry& d, alib0::Reporter rep) const {
            auto rctx = s.open(alib0::OpenMode::Read, alib0::IOBackend::Auto, rep);
            auto wctx = d.open(alib0::OpenMode::Write, alib0::IOBackend::Std, rep);
            if (!rctx.is_open() || !wctx.is_open()) return false;
            for (auto page : rctx.pages(4, rep)) {
                std::string chunk(reinterpret_cast<const char*>(page.data()), page.size());
                for (char& c : chunk) {
                    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
                }
                if (!wctx.write_all(chunk, rep)) return false;
            }
            return wctx.flush(rep);
        }
    };
    static_assert(alib0::IsTransferMethod<UpperTransfer>);

    const std::string raw_msg = "cross-media-policy";
    auto mem_view = alib0::load_entry_from_memory_view(raw_msg);
    auto upper_mem = alib0::load_entry_from_memory();
    ASSERT_TRUE(mem_view.copy_to(upper_mem, UpperTransfer{}, err));
    EXPECT_EQ(upper_mem.memory_text(), "CROSS-MEDIA-POLICY");

    // Memory move_to Disk（传输后清空源内存缓冲）
    auto out_file = alib0::load_entry((tmp.dir / "from_mem.txt").string());
    ASSERT_TRUE(upper_mem.move_to(out_file, alib0::transfer::Raw{}, err));
    EXPECT_TRUE(upper_mem.invalid());
    auto verify_txt = out_file.open(alib0::OpenMode::Read).get_text(err);
    ASSERT_TRUE(verify_txt.has_value());
    EXPECT_EQ(std::string_view(*verify_txt), "CROSS-MEDIA-POLICY");
}

TEST(Alib0IO, OverflowAndMysteryStringHardening) {
    TempDirGuard tmp("alib0_io_hardening");
    const auto utf8_file = tmp.dir / "日志 测试 🚀.txt";
    touch_file(utf8_file, "utf8-ok");

    alib0::Error err;

    // 1. Memory 写回绕（UINT64_MAX - 1 + len）与超大稀疏偏移 OOM 拦截
    auto mem = alib0::IOContext::from_memory(alib0::OpenMode::ReadWriteCreate);
    ASSERT_TRUE(mem.write_all("seed", err));

    {
        err.clear();
        auto req = mem.write("wraparound", ~std::uint64_t{0} - 1, err);
        EXPECT_FALSE(mem.fetch(req, err).ok());
        EXPECT_TRUE(err.has_error());
        EXPECT_EQ(mem.memory_text(), "seed");
    }
    {
        err.clear();
        auto req = mem.write("oom", std::uint64_t{1} << 50, err);
        EXPECT_FALSE(mem.fetch(req, err).ok());
        EXPECT_TRUE(err.has_error());
        EXPECT_EQ(mem.memory_text(), "seed");
    }
    {
        err.clear();
        mem.set_memory_limit(16);
        EXPECT_EQ(mem.memory_limit(), 16u);
        auto req_ok = mem.write("0123456789ab", 4, err);
        EXPECT_TRUE(mem.fetch(req_ok, err).ok());
        EXPECT_EQ(mem.size(err), 16u);

        auto req_over = mem.write("!", 16, err);
        EXPECT_FALSE(mem.fetch(req_over, err).ok());
        EXPECT_TRUE(err.has_error());
        EXPECT_EQ(mem.size(err), 16u);
    }

    // 2. 内嵌 NUL 字节路径拦截
    {
        err.clear();
        const std::string nul_path = std::string(utf8_file.string()) + std::string("\0/../etc", 8);
        auto bad_entry = alib0::load_entry(nul_path, err);
        EXPECT_TRUE(bad_entry.invalid());
        EXPECT_TRUE(err.has_error());

        err.clear();
        const std::string nul_dir = tmp.dir.string() + std::string("\0/x", 2);
        auto td = alib0::traverse_files(nul_dir, {}, err);
        EXPECT_TRUE(td.empty());
        EXPECT_TRUE(err.has_error());
    }

    // 3. 怪异路径串拦截 + 合法 UTF-8/空格文件名正常访问
    {
        err.clear();
        auto dir_entry = alib0::load_entry(tmp.dir.string(), err);
        ASSERT_TRUE(dir_entry.valid());
        EXPECT_TRUE(dir_entry["..//"].invalid());
        EXPECT_TRUE(dir_entry["../"].invalid());
        EXPECT_TRUE(dir_entry[std::string_view("a\0b", 3)].invalid());
        EXPECT_TRUE(dir_entry("C:relative").invalid() || !std::filesystem::exists(tmp.dir / "C:relative"));

        auto& u8 = dir_entry["日志 测试 🚀.txt"];
        ASSERT_TRUE(u8.valid());
        auto txt = u8.open(alib0::OpenMode::Read).get_text(err);
        ASSERT_TRUE(txt.has_value());
        EXPECT_EQ(std::string_view(*txt), "utf8-ok");
    }
}

TEST(Alib0IO, TransferArchiveTarGzipAndTarGz) {
    static_assert(alib0::IsTransferMethod<alib0::transfer::TarGz>);

    TempDirGuard tmp("alib0_io_archive");
    const auto src_dir = tmp.dir / "bundle";
    std::filesystem::create_directories(src_dir / "logs");
    const std::string big_log(8192, 'A');
    touch_file(src_dir / "app.txt", "hello-tar-gz");
    touch_file(src_dir / "logs" / "2026.log", big_log);
    touch_file(src_dir / "ignore_me.tmp", "should-not-appear");

    alib0::Error err;
    auto dir_entry = alib0::load_entry(src_dir.string(), err);
    ASSERT_TRUE(dir_entry.valid());
    dir_entry.ignore("ignore_me.tmp");

    // 1. 纯 Tar（tar=true, gz=false）：校验 ustar 魔数与 512 字节对齐
    auto tar_out = alib0::load_entry((tmp.dir / "out.tar").string());
    ASSERT_TRUE(dir_entry.copy_to(tar_out, alib0::transfer::Tar{}, err)) << std::format("{}", err);
    const auto tar_bytes = tar_out.open(alib0::OpenMode::Read).get(err);
    ASSERT_TRUE(tar_bytes.has_value());
    EXPECT_EQ(tar_bytes->size() % 512u, 0u);
    EXPECT_GE(tar_bytes->size(), 2048u);
    const std::string_view tar_sv(reinterpret_cast<const char*>(tar_bytes->data()), tar_bytes->size());
    EXPECT_NE(tar_sv.find("ustar"), std::string_view::npos);
    EXPECT_NE(tar_sv.find("app.txt"), std::string_view::npos);
    EXPECT_NE(tar_sv.find("logs/2026.log"), std::string_view::npos);
    EXPECT_EQ(tar_sv.find("ignore_me.tmp"), std::string_view::npos);

    // 2. 纯 Gzip（tar=false, gz=true）：单文件压缩 + 拒绝裸压缩目录
    {
        err.clear();
        auto bad_gz = alib0::load_entry((tmp.dir / "bad.gz").string());
        EXPECT_FALSE(dir_entry.copy_to(bad_gz, alib0::transfer::Gzip{}, err));
        EXPECT_TRUE(err.has_error());
    }
    {
        err.clear();
        auto log_file = alib0::load_entry((src_dir / "logs" / "2026.log").string(), err);
        auto gz_mem = alib0::load_entry_from_memory();
        ASSERT_TRUE(log_file.copy_to(gz_mem, alib0::transfer::Gzip{}, err)) << std::format("{}", err);
        const auto sp = gz_mem.memory_span();
        ASSERT_GE(sp.size(), 18u);
        // RFC 1952 Gzip 魔数 0x1f 0x8b
        EXPECT_EQ(static_cast<unsigned char>(sp[0]), 0x1fu);
        EXPECT_EQ(static_cast<unsigned char>(sp[1]), 0x8bu);
        // 8192 个 'A' 压缩后应极小
        EXPECT_LT(sp.size(), 128u);
    }

    // 3. TarGz（tar=true, gz=true）：目录 -> 磁盘 .tar.gz & 内存，且拒绝写进源目录内部
    {
        err.clear();
        auto inside_dst = alib0::load_entry((src_dir / "loop.tar.gz").string());
        EXPECT_FALSE(dir_entry.copy_to(inside_dst, alib0::transfer::TarGz{}, err));
        EXPECT_TRUE(err.has_error());
    }
    {
        err.clear();
        auto tgz_out = alib0::load_entry((tmp.dir / "out.tar.gz").string());
        ASSERT_TRUE(dir_entry.copy_to(tgz_out, alib0::transfer::TarGz{}, err)) << std::format("{}", err);
        const auto tgz_bytes = tgz_out.open(alib0::OpenMode::Read).get(err);
        ASSERT_TRUE(tgz_bytes.has_value());
        ASSERT_GE(tgz_bytes->size(), 18u);
        EXPECT_EQ(static_cast<unsigned char>((*tgz_bytes)[0]), 0x1fu);
        EXPECT_EQ(static_cast<unsigned char>((*tgz_bytes)[1]), 0x8bu);
        // 压缩后远小于未压缩的 tar
        EXPECT_LT(tgz_bytes->size(), tar_bytes->size() / 4);

        // 也验证不带编码的归档策略退化为 Raw
        auto raw_mem = alib0::load_entry_from_memory();
        using PlainArchive = alib0::transfer::Archive<false, false>;
        ASSERT_TRUE(dir_entry["app.txt"].copy_to(raw_mem, PlainArchive{}, err));
        EXPECT_EQ(raw_mem.memory_text(), "hello-tar-gz");
    }
}

TEST(Alib0IO, TarMixedSourcesAcrossBufferBoundaries) {
    TempDirGuard tmp("alib0_io_tar_boundaries");
    const auto dir = tmp.dir / "mounted";
    std::filesystem::create_directories(dir / "nested");
    const std::string disk_data(65537, 'D');
    const std::string memory_data(65536, 'M');
    touch_file(dir / "nested/data", disk_data);
    touch_file(dir / "skip", "excluded");
#if !defined(_WIN32)
    std::filesystem::create_symlink(dir / "skip", dir / "alias");
#endif
    alib0::Error err;
    auto root = alib0::load_entry<alib0::source::Memory>();
    root["a"] = alib0::load_entry_from_memory_view("");
    root["b"] = alib0::load_entry_from_memory_view(memory_data);
    root["c"] = alib0::load_entry(dir.string(), err);
    root["c"].ignore("skip");
    for (const auto chunk : {0u, 257u, 65536u, 131072u}) {
        auto method = alib0::transfer::Tar{};
        method.chunk_size = chunk;
        auto out = alib0::load_entry_from_memory();
        ASSERT_TRUE(root.copy_to(out, method, err)) << std::format("{}", err);
        const auto tar = out.memory_text();
        ASSERT_EQ(tar.size(), 5 * 512 + memory_data.size() + 66048 + 1024);
        EXPECT_EQ(tar.substr(0, 2), std::string_view("a\0", 2));
        EXPECT_EQ(tar.substr(512, 2), std::string_view("b\0", 2));
        EXPECT_EQ(tar.substr(1024, memory_data.size()), memory_data);
        EXPECT_TRUE(tar.substr(1024 + memory_data.size()).starts_with("c/"));
        EXPECT_TRUE(tar.substr(1536 + memory_data.size()).starts_with("c/nested/"));
        EXPECT_TRUE(tar.substr(2048 + memory_data.size()).starts_with("c/nested/data"));
        EXPECT_EQ(tar.substr(2560 + memory_data.size(), disk_data.size()), disk_data);
        EXPECT_EQ(tar.substr(tar.size() - 1535), std::string(1535, '\0'));
    }
    EXPECT_FALSE(err.has_error());
}

TEST(Alib0IO, MemoryVirtualDirAssemblyAndExport) {
    TempDirGuard tmp("alib0_io_mem_vfs");
    const auto disk_src = tmp.dir / "readme.md";
    touch_file(disk_src, "# Mixed Mount");

    alib0::Error err;
    auto bundle = alib0::load_entry<alib0::source::Memory>();
    ASSERT_TRUE(bundle.is_memory());
    ASSERT_TRUE(bundle.is_directory());

    // 1. 挂载内存视图、嵌套内存目录与磁盘文件，并测试逃逸键拦截
    const std::string main_txt = "main-content";
    const std::string sub_json = R"({"ok":true})";
    bundle["main.txt"] = alib0::load_entry_from_memory_view(main_txt);
    bundle["drop.tmp"] = alib0::load_entry_from_memory_view("ignore-me");
    bundle["sub"] = alib0::load_entry<alib0::source::Memory>();
    bundle["sub"]["a.json"] = alib0::load_entry_from_memory_view(sub_json);
    bundle["readme.md"] = alib0::load_entry(disk_src.string(), err);

    EXPECT_TRUE(bundle["../../../"].invalid());
    EXPECT_TRUE(bundle[".."].invalid());

    // ignore + sync 无损恢复
    bundle.ignore("drop.tmp");
    EXPECT_TRUE(bundle["drop.tmp"].invalid());

    // 2. 导出为磁盘目录（transfer::Raw）
    auto out_dir = alib0::Entry::disk_path((tmp.dir / "exported").string(), err);
    ASSERT_TRUE(bundle.copy_to(out_dir, alib0::transfer::Raw{}, err)) << std::format("{}", err);
    EXPECT_TRUE(std::filesystem::exists(tmp.dir / "exported" / "main.txt"));
    EXPECT_TRUE(std::filesystem::exists(tmp.dir / "exported" / "sub" / "a.json"));
    EXPECT_TRUE(std::filesystem::exists(tmp.dir / "exported" / "readme.md"));
    EXPECT_FALSE(std::filesystem::exists(tmp.dir / "exported" / "drop.tmp"));

    // 3. 导出为内存 .tar.gz（transfer::TarGz）
    auto mem_tgz = alib0::load_entry_from_memory();
    ASSERT_TRUE(bundle.copy_to(mem_tgz, alib0::transfer::TarGz{}, err)) << std::format("{}", err);
    const auto sp = mem_tgz.memory_span();
    ASSERT_GE(sp.size(), 18u);
    EXPECT_EQ(static_cast<unsigned char>(sp[0]), 0x1fu);
    EXPECT_EQ(static_cast<unsigned char>(sp[1]), 0x8bu);

    // 4. sync 恢复 ignore 的内存子项，rm() 删除内存目录
    bundle.sync(err);
    EXPECT_TRUE(bundle["drop.tmp"].valid());
    EXPECT_TRUE(bundle.rm(err));
    EXPECT_TRUE(bundle.invalid());
}

TEST(Alib0IO, ReviewHardeningFixes) {
    TempDirGuard tmp("alib0_io_review_fixes");
    alib0::Error err;

    // 1. 内存文件自拷贝（共享 m_mem_buf）拦截，原数据不丢失
    {
        auto m1 = alib0::load_entry_from_memory();
        ASSERT_TRUE(m1.open(alib0::OpenMode::Write).write_all("preserve-me", err));
        alib0::Entry m2 = m1; // 拷贝共享同一 m_mem_buf
        EXPECT_FALSE(m1.copy_to(m2, alib0::transfer::Raw{}, err));
        EXPECT_TRUE(err.has_error());
        EXPECT_EQ(m1.memory_text(), "preserve-me");

        err.clear();
        EXPECT_FALSE(m1.copy_to(m2, alib0::transfer::Gzip{}, err));
        EXPECT_TRUE(err.has_error());
        EXPECT_EQ(m1.memory_text(), "preserve-me");
    }

    // 2. Memory 自写自身重叠视图（resize 扩容 + memmove）
    {
        err.clear();
        auto ctx = alib0::IOContext::from_memory(alib0::OpenMode::ReadWriteCreate);
        ASSERT_TRUE(ctx.write_all("ABCDEF", err));
        auto req = ctx.write(ctx.memory_span(), 3, err);
        EXPECT_TRUE(ctx.fetch(req, err).ok());
        EXPECT_EQ(ctx.memory_text(), "ABCABCDEF");
    }

    // 3. Std 后端 seek() 后连续读必须执行真实定位
    {
        err.clear();
        const auto fp = tmp.dir / "seek.txt";
        touch_file(fp, "0123456789");
        auto e = alib0::load_entry(fp.string(), err);
        auto ctx = e.open(alib0::OpenMode::Read, alib0::IOBackend::Std, err);
        std::array<std::byte, 3> b1 {};
        auto r1 = ctx.read(b1);
        ASSERT_EQ(ctx.fetch(r1, err).bytes, 3u);
        EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(b1.data()), 3), "012");

        ctx.seek(7);
        std::array<std::byte, 3> b2 {};
        auto r2 = ctx.read(b2);
        ASSERT_EQ(ctx.fetch(r2, err).bytes, 3u);
        EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(b2.data()), 3), "789");
        EXPECT_EQ(ctx.tell(), 10u);

        // 显式 SeekOrigin::Begin / Current / End + 下溢报错校验
        auto p_end = ctx.seek(-4, alib0::SeekOrigin::End, err);
        ASSERT_TRUE(p_end.has_value());
        EXPECT_EQ(*p_end, 6u);
        EXPECT_EQ(ctx.tell(), 6u);

        auto p_cur = ctx.seek(-2, alib0::SeekOrigin::Current, err);
        ASSERT_TRUE(p_cur.has_value());
        EXPECT_EQ(*p_cur, 4u);

        std::array<std::byte, 3> b3 {};
        auto r3 = ctx.read(b3);
        ASSERT_EQ(ctx.fetch(r3, err).bytes, 3u);
        EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(b3.data()), 3), "456");

        auto p_beg = ctx.seek(1, alib0::SeekOrigin::Begin, err);
        ASSERT_TRUE(p_beg.has_value());
        EXPECT_EQ(*p_beg, 1u);

        err.clear();
        EXPECT_FALSE(ctx.seek(-5, alib0::SeekOrigin::Current, err).has_value());
        EXPECT_TRUE(err.has_error());
        EXPECT_EQ(ctx.tell(), 1u);
    }

    // 4. 异步短文本（SSO <= 15 字节）Future 移动安全
    {
        err.clear();
        const auto fp = tmp.dir / "sso.txt";
        touch_file(fp, "hello");
        auto e = alib0::load_entry(fp.string(), err);
        auto ctx = e.open(alib0::OpenMode::Read, alib0::IOBackend::AsyncWorker, err);
        auto fut = ctx.try_get_text_async(err);
        ASSERT_TRUE(fut.has_value());
        auto moved_fut = std::move(*fut);
        auto got = moved_fut.get(err);
        ASSERT_TRUE(got.has_value());
        EXPECT_EQ(std::string_view(*got), "hello");
    }

    // 5. Memory 目录 rescan() 不清空挂载项，open() 拒绝目录，自后代 copy_to 拦截，过滤 move_to 拦截
    {
        err.clear();
        auto dir = alib0::load_entry<alib0::source::Memory>();
        dir["a.txt"] = alib0::load_entry_from_memory_view("aaa");
        dir["sub"] = alib0::load_entry<alib0::source::Memory>();
        dir.rescan(err);
        EXPECT_TRUE(dir["a.txt"].valid());

        auto bad_ctx = dir.open(alib0::OpenMode::Read, alib0::IOBackend::Memory, err);
        EXPECT_FALSE(bad_ctx.is_open());
        EXPECT_TRUE(err.has_error());

        err.clear();
        EXPECT_FALSE(dir.copy_to(dir["sub"], alib0::transfer::Raw{}, err));
        EXPECT_TRUE(err.has_error());

        err.clear();
        dir.ignore("a.txt");
        auto dst = alib0::load_entry<alib0::source::Memory>();
        EXPECT_FALSE(dir.move_to(dst, alib0::transfer::Raw{}, err));
        EXPECT_TRUE(err.has_error());
        dir.sync(err);
        EXPECT_TRUE(dir["a.txt"].valid());
    }

    // 6. Read 模式 Memory IOContext 禁止 take_memory / clear_memory
    {
        err.clear();
        std::pmr::vector<std::byte> init { std::byte{'X'}, std::byte{'Y'} };
        auto rctx = alib0::IOContext::from_memory(std::move(init), alib0::OpenMode::Read);
        EXPECT_FALSE(rctx.take_memory().has_value());
        rctx.clear_memory();
        EXPECT_EQ(rctx.memory_text(), "XY");
    }
}

TEST(Alib0IO, RejectHardLinkTransfersBeforeTruncation) {
    TempDirGuard tmp("alib0_io_hardlink_guard");
    const auto src_path = tmp.dir / "original";
    const auto dst_path = tmp.dir / "alias";
    touch_file(src_path, "preserve");
    std::error_code ec;
    std::filesystem::create_hard_link(src_path, dst_path, ec);
    if (ec) GTEST_SKIP() << ec.message();
    alib0::Error err;
    auto src = alib0::load_entry(src_path.string(), err);
    auto dst = alib0::load_entry(dst_path.string(), err);
    EXPECT_FALSE(src.move_to(dst, alib0::transfer::Raw{}, err));
    EXPECT_FALSE(src.copy_to(dst, alib0::transfer::Tar{}, err));
    EXPECT_EQ(std::filesystem::file_size(src_path), 8u);
    EXPECT_EQ(err.size(), 2u);
}

namespace {
    struct ShortInput {
        std::string_view remaining;
        std::vector<std::size_t> requests {};

        alib0::IOResult operator()(std::span<std::byte> dest) {
            requests.push_back(dest.size());
            const auto n = std::min({remaining.size(), dest.size(), std::size_t{2}});
            if (n) std::memcpy(dest.data(), remaining.data(), n);
            remaining.remove_prefix(n);
            return {.bytes = n};
        }
    };
}

TEST(Alib0IO, SequentialShortPagesRespectBudgetAndResume) {
    ShortInput input{"abcdefgh"};
    auto ctx = alib0::IOContext::from_stream(std::ref(input));
    alib0::Error err;
    auto empty = ctx.pages(4, err, nullptr, 0).begin();
    EXPECT_TRUE(empty.at_end());
    EXPECT_FALSE(empty.failed());
    EXPECT_TRUE(input.requests.empty());

    auto it = ctx.pages(4, err, nullptr, 5).begin();
    std::size_t consumed = 0;
    for (std::string_view expected : {"ab", "cd", "e"}) {
        ASSERT_FALSE(it.at_end());
        EXPECT_EQ(it.offset(), consumed);
        auto page = *it;
        EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(page.data()), page.size()), expected);
        consumed += expected.size();
        EXPECT_EQ(ctx.tell(), consumed);
        ++it;
    }
    EXPECT_TRUE(it.at_end());
    EXPECT_FALSE(it.failed());
    EXPECT_EQ(input.requests, (std::vector<std::size_t>{4, 3, 1}));
    EXPECT_EQ(input.remaining, "fgh");

    std::string tail;
    auto rest = ctx.pages(4, err, nullptr, 10).begin();
    for (; !rest.at_end(); ++rest) {
        EXPECT_EQ(rest.offset(), tail.size());
        tail.append(reinterpret_cast<const char*>((*rest).data()), (*rest).size());
    }
    EXPECT_EQ(tail, "fgh");
    EXPECT_EQ(ctx.tell(), 8u);
    EXPECT_FALSE(rest.failed());
    EXPECT_FALSE(err.has_error());
}

TEST(Alib0IO, SequentialReadFailureAtSentinel) {
    alib0::Error err;
    auto ctx = alib0::IOContext::from_stream([first = true](std::span<std::byte> dest) mutable -> alib0::IOResult {
        if (!std::exchange(first, false)) {
            return {.error_code = static_cast<std::int64_t>(alib0::ErrorIO::ReadFailed)};
        }
        dest.front() = std::byte{'a'};
        return {.bytes = 1};
    });
    auto it = ctx.pages(8, err).begin();
    ASSERT_EQ((*it).size(), 1u);
    ASSERT_FALSE(err.has_error());
    ++it;
    EXPECT_TRUE(it.at_end());
    EXPECT_TRUE(it.failed());
    EXPECT_EQ(ctx.tell(), 1u);
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorIO::ReadFailed));
}

TEST(Alib0IO, SequentialDslEventsCrossShortPages) {
    alib0::Error err;
    auto ctx = alib0::IOContext::from_stream(ShortInput{":Panel title=hello { :Child }"});
    std::string trace;
    ASSERT_TRUE(alib0::dsl::parse(ctx, [&](const alib0::dsl::Event& event) {
        switch (event.kind) {
        case alib0::dsl::EventKind::Begin: trace += '('; trace += event.name; break;
        case alib0::dsl::EventKind::Argument:
            trace += event.argument.key;
            trace += '=';
            trace += event.argument.value.as_string_view();
            break;
        case alib0::dsl::EventKind::End: trace += ')'; break;
        }
    }, err));
    EXPECT_EQ(trace, "(Paneltitle=hello(Child))");
    EXPECT_FALSE(err.has_error());
}

TEST(Alib0IO, LimitedPagesKeepZeroCopyAndBoundPrefetch) {
    TempDirGuard tmp("alib0_io_limited_pages");
    const auto path = tmp.dir / "pages";
    touch_file(path, "abcdefgh");
    alib0::Error err;
    auto entry = alib0::load_entry(path.string(), err);
    for (auto backend : {alib0::IOBackend::Memory, alib0::IOBackend::Mmap, alib0::IOBackend::AsyncWorker}) {
        auto ctx = backend == alib0::IOBackend::Memory ? alib0::IOContext::from_memory_view("abcdefgh")
            : entry.open(alib0::OpenMode::Read, backend, err);
        ASSERT_TRUE(ctx.is_open());
        for (std::size_t limit : {2u, 5u}) {
            std::string text;
            auto it = ctx.pages(3, err, nullptr, limit).begin();
            for (; !it.at_end(); ++it) {
                auto page = *it;
                if (!ctx.mapped_span().empty()) {
                    EXPECT_EQ(page.data(), ctx.mapped_span().data() + text.size());
                }
                text.append(reinterpret_cast<const char*>(page.data()), page.size());
            }
            EXPECT_FALSE(it.failed());
            EXPECT_EQ(text, std::string_view("abcdefgh").substr(0, limit));
        }
    }
    EXPECT_FALSE(err.has_error());
}

TEST(Alib0IO, FailedPageRemainsObservableAtSentinel) {
    TempDirGuard tmp("alib0_io_page_failure");
    const auto path = tmp.dir / "pages";
    touch_file(path, "abcdefgh");
    alib0::Error err;
    auto entry = alib0::load_entry(path.string(), err);
    auto ctx = entry.open(alib0::OpenMode::Read, alib0::IOBackend::Std, err);
    auto pages = ctx.pages(4, err);
    auto it = pages.begin();
    ASSERT_EQ((*it).size(), 4u);
    ctx.close(err);
    ++it;
    EXPECT_TRUE(it == pages.end());
    EXPECT_TRUE(it.failed());
}

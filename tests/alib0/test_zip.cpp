#include <alib0/io.h>
#include <gtest/gtest.h>

#if defined(ALIB0_HAS_ZLIB) && ALIB0_HAS_ZLIB
#include "../zip_fixture.h"
#include <fstream>
#include <thread>

namespace {
    using namespace alib0;
    namespace fs = std::filesystem;
    using zip_fixture::Builder;

    struct ZipTest : testing::Test {
        fs::path tmp = fs::temp_directory_path() / "alib0_zip_test";
        bool owns_tmp = false;
        void SetUp() override {
            owns_tmp = fs::create_directory(tmp);
            ASSERT_TRUE(owns_tmp);
        }
        void TearDown() override { if (owns_tmp) fs::remove_all(tmp); }
    };

    std::string sample() {
        Builder zip;
        zip.add("assets/资源.txt", "hello world", true, true);
        zip.add("assets/", "");
        zip.add("empty/", "");
        zip.add("empty.txt", "", true);
        zip.add("data.bin", std::string(131073, 'A'), true);
        zip.add("manifest", "stored");
        return zip.finish("comment");
    }

    TEST_F(ZipTest, MultipleArchivesAndExplicitLifetime) {
        static_assert(IsTransferMethod<transfer::UnzipLazy> && IsTransferMethod<transfer::Unzip>);
        static_assert(!std::is_default_constructible_v<transfer::UnzipLazy>);
        ArchiveContext ctx;
        auto lazy = transfer::UnzipLazy{ctx};
        auto root = load_entry<source::Memory>();
        auto alias = root;
        const auto path = tmp / "mod.jar";
        std::ofstream(path, std::ios::binary) << sample();
        ASSERT_TRUE(load_entry(path.string()).copy_to(root, lazy));
        auto file = alias("assets/资源.txt");
        ASSERT_TRUE(file.is_memory());
        EXPECT_TRUE(file.parent().parent().same_resource(root));
        EXPECT_EQ(file.size(), 11u);
        EXPECT_FALSE(file.is_materialized());
        EXPECT_TRUE(root["empty"].is_directory());
        EXPECT_EQ(root["empty.txt"].open().memory_span().size(), 0u);
        EXPECT_TRUE(root["empty.txt"].is_materialized());
        Builder other;
        other.add("manifest", "second");
        const auto bytes = other.finish();
        auto second = load_entry<source::Memory>();
        auto owned = load_entry<source::Memory>(EntryType::Regular);
        ASSERT_TRUE(owned.open(OpenMode::Write).write_all(bytes));
        ASSERT_TRUE(owned.copy_to(second, lazy));
        owned = Entry{};
        EXPECT_EQ(ctx.size(), 2u);
        EXPECT_EQ(second["manifest"].open().memory_text(), "second");
        EXPECT_EQ(file.open().memory_text(), "hello world");
        EXPECT_FALSE(root["manifest"].is_materialized());
        ctx.clear();
        EXPECT_TRUE(ctx.empty());
        EXPECT_EQ(file.open().memory_text(), "hello world");
        Error err;
        EXPECT_FALSE(root["manifest"].open(OpenMode::Read, err));
        ASSERT_TRUE(err.has_error());
        EXPECT_EQ(err[0].code, static_cast<std::int64_t>(ErrorIO::NotOpen));
        auto third = load_entry<source::Memory>();
        ASSERT_TRUE(load_entry(path.string()).copy_to(third, lazy));
        EXPECT_FALSE(root["manifest"].materialize(Reporter::silent()));
        EXPECT_EQ(third["manifest"].open().memory_text(), "stored");
    }

    TEST_F(ZipTest, ConcurrentReadsAndDestroyedContext) {
        const auto bytes = sample();
        Entry orphan;
        {
            ArchiveContext ctx;
            auto root = load_entry<source::Memory>();
            ASSERT_TRUE(load_entry<source::MemoryView>(bytes).copy_to(root, transfer::UnzipLazy{ctx}));
            orphan = root["manifest"];
            std::vector<std::jthread> readers;
            for (int i = 0; i < 12; ++i) {
                auto child = root(i % 2 ? "data.bin" : "assets/资源.txt");
                readers.emplace_back([child, i] {
                    auto io = child.open();
                    ASSERT_TRUE(io);
                    EXPECT_EQ(io.memory_text(), i % 2 ? std::string(131073, 'A') : "hello world");
                });
            }
        }
        EXPECT_FALSE(orphan.materialize(Reporter::silent()));
        EXPECT_FALSE(orphan.is_materialized());
    }

    TEST_F(ZipTest, IteratedChildrenRetainMountedParents) {
        ArchiveContext ctx;
        auto mods = load_entry<source::Memory>();
        mods["magic"] = load_entry<source::Memory>();
        auto& mod = mods["magic"];
        Builder b;
        b.add("assets/icons/item", "item");
        const auto bytes = b.finish();
        ASSERT_TRUE(load_entry<source::MemoryView>(bytes).copy_to(mod, transfer::UnzipLazy{ctx}));
        // 仅遍历，不通过路径查找刷新挂载链。
        const Entry& item = mod.begin()->second.begin()->second.begin()->second;
        auto root = item.parent().parent().parent();
        EXPECT_TRUE(root.same_resource(mod));
        EXPECT_EQ(root.filename(), "magic");
        EXPECT_TRUE(root.parent().same_resource(mods));
    }

    TEST_F(ZipTest, EagerMemoryAndDisk) {
        auto root = load_entry<source::Memory>();
        auto disk = load_entry((tmp / "output").string());
        {
            const auto bytes = sample();
            auto src = load_entry<source::MemoryView>(bytes);
            ASSERT_TRUE(src.copy_to(root, transfer::Unzip{}));
            ASSERT_TRUE(src.copy_to(disk, transfer::Unzip{}));
            EXPECT_FALSE(src.copy_to(disk, transfer::Unzip{}, Reporter::silent()));
            EXPECT_FALSE(src.copy_to(root, transfer::Unzip{}, Reporter::silent()));
        }
        EXPECT_TRUE(root["data.bin"].is_materialized());
        EXPECT_EQ(root["data.bin"].memory_text(), std::string(131073, 'A'));
        EXPECT_EQ(root["manifest"].memory_text(), "stored");
        EXPECT_TRUE(disk("empty").is_directory());
        EXPECT_EQ(disk("assets/资源.txt").open().get_text().value_or(""), "hello world");
        EXPECT_EQ(disk("data.bin").size(), 131073u);
    }

    TEST_F(ZipTest, CorruptBodyIsDeferredAndNeverPublished) {
        Builder zip;
        zip.add("good", "hello", true);
        zip.add("bad", "content");
        zip.local.back() ^= 1;
        const auto bytes = zip.finish();
        auto src = load_entry<source::MemoryView>(bytes);
        ArchiveContext ctx;
        auto root = load_entry<source::Memory>();
        ASSERT_TRUE(src.copy_to(root, transfer::UnzipLazy{ctx}));
        EXPECT_EQ(root["good"].open().memory_text(), "hello");
        Error err;
        EXPECT_FALSE(root["bad"].open(OpenMode::Read, err));
        EXPECT_TRUE(err.has_error());
        EXPECT_FALSE(root["bad"].is_materialized());
        EXPECT_TRUE(root["bad"].memory_span().empty());
        auto eager = load_entry<source::Memory>();
        auto disk = load_entry((tmp / "out").string());
        EXPECT_FALSE(src.copy_to(eager, transfer::Unzip{}, err));
        EXPECT_EQ(eager.elements_size(), 0u);
        EXPECT_FALSE(src.copy_to(disk, transfer::Unzip{}, err));
        EXPECT_FALSE(fs::exists(tmp / "out"));
    }

    TEST_F(ZipTest, MultiPageInputAndDescriptorValidation) {
        std::string payload(3 * io_default_page_size + 31, '\0');
        std::uint32_t state = 123;
        for (auto& byte : payload) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            byte = static_cast<char>(state);
        }
        Builder b;
        b.add("large", payload, true, true);
        ASSERT_GT(b.local.size(), io_default_page_size * 2);
        const auto path = tmp / "big.zip";
        std::ofstream(path, std::ios::binary) << b.finish();
        ArchiveContext ctx;
        auto dst = load_entry<source::Memory>();
        auto file = load_entry(path.string());
        EXPECT_FALSE(file.move_to(dst, transfer::UnzipLazy{ctx}, Reporter::silent()));
        ASSERT_TRUE(file.copy_to(dst, transfer::UnzipLazy{ctx}));
        EXPECT_EQ(dst["large"].open().memory_text(), payload);
        b.local.back() ^= 1;
        auto rejected = load_entry<source::Memory>();
        EXPECT_FALSE(load_entry<source::MemoryView>(b.finish()).copy_to(rejected, transfer::Unzip{}, Reporter::silent()));
        EXPECT_EQ(rejected.elements_size(), 0u);
    }

    TEST_F(ZipTest, RejectMalformedAndUnsafeArchives) {
        ArchiveContext ctx;
        auto root = load_entry<source::Memory>();
        auto reject = [&](std::string_view zip, transfer::ZipLimits limits = {}) {
            Error err;
            auto src = load_entry<source::MemoryView>(zip);
            EXPECT_FALSE(src.copy_to(root, transfer::UnzipLazy{ctx, limits}, err));
            EXPECT_TRUE(err.has_error());
            EXPECT_TRUE(ctx.empty());
            EXPECT_EQ(root.elements_size(), 0u);
        };
        for (auto name : {"../bad", "a/../../x", "x//y", "a/./b", "\\bad", "C:/bad", "/bad", "x\\..\\bad"}) {
            Builder b;
            b.add(name, "x");
            reject(b.finish());
        }
        Builder b;
        b.add("a/b", "data");
        reject(b.finish(), {.max_nodes = 1});
        reject(b.finish(), {.max_file_size = 3});
        reject(b.finish(), {.max_total_size = 3});
        reject(b.finish(), {.max_index_size = 8});
        b.central[41] = static_cast<char>(0120); // Unix symlink
        reject(b.finish());
        b.central[41] = 0;
        b.central[8] = 1;
        reject(b.finish());
        b.central[8] = 0;
        b.add("a", "conflict");
        reject(b.finish());
        Builder duplicate;
        duplicate.add("a", "1");
        duplicate.add("a", "2");
        reject(duplicate.finish());
        reject("not an archive");
        reject(sample().substr(0, 40));
        const auto empty = Builder{}.finish();
        ASSERT_TRUE(load_entry<source::MemoryView>(empty).copy_to(root, transfer::UnzipLazy{ctx}));
        EXPECT_EQ(root.elements_size(), 0u);
    }

    TEST_F(ZipTest, DiskRejectsTraversalAndExistingDestinations) {
        Builder bad;
        bad.add("../outside", "bad");
        auto dst = load_entry((tmp / "out").string());
        EXPECT_FALSE(load_entry<source::MemoryView>(bad.finish()).copy_to(dst, transfer::Unzip{}, Reporter::silent()));
        EXPECT_FALSE(fs::exists(tmp / "outside"));
        EXPECT_FALSE(fs::exists(tmp / "out"));
        ArchiveContext ctx;
        const auto bytes = sample();
        auto src = load_entry<source::MemoryView>(bytes);
        EXPECT_FALSE(src.copy_to(dst, transfer::UnzipLazy{ctx}, Reporter::silent()));
        EXPECT_TRUE(ctx.empty());
#if defined(__linux__)
        fs::create_directory(tmp / "outside");
        fs::create_directory_symlink(tmp / "outside", tmp / "out");
        EXPECT_FALSE(src.copy_to(dst, transfer::Unzip{}, Reporter::silent()));
        EXPECT_TRUE(fs::is_empty(tmp / "outside"));
#endif
    }
}
#endif

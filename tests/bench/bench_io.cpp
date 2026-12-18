#include <alib0/io.h>
#include <alib0/perf.h>

#include <array>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <vector>

int main() {
    const auto dir = std::filesystem::temp_directory_path() / "alib0_io_bench";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    for (int i = 0; i < 64; ++i) {
        std::ofstream ofs(dir / ("f_" + std::to_string(i) + ".txt"));
        ofs << "hi";
    }

    auto dir_entry = alib0::load_entry(dir.string());
    {
        auto missing = alib0::load_entry((dir / "missing").string());
        auto tree = alib0::load_entry<alib0::source::Memory>();
        const auto lazy = alib0::bench("Native handle (no stat)", 10000, 5, [&]() {
            return alib0::load_entry(missing.native_path()).valid();
        }, 50);
        auto file = alib0::load_entry((dir / "f_32.txt").string());
        const auto cached = alib0::bench("Native size (cached)", 10000, 5, [&]() {
            return file.size().value_or(0);
        }, 50);
        std::puts(std::format("Entry: {} B, IOContext: {} B\n{}{}", sizeof(alib0::Entry), sizeof(alib0::IOContext), lazy, cached).c_str());
        const auto sync = alib0::bench("Entry::sync_metadata (missing)", 10000, 5, [&]() {
            return missing.sync_metadata();
        }, 50);
        const auto create = alib0::bench("Memory FS create (existing)", 10000, 5, [&]() {
            return tree.create("assets/shaders/cube.vert", alib0::EntryType::Regular);
        }, 50);
        std::puts(std::format("{}{}", sync, create).c_str());
    }
    (void)dir_entry["f_32.txt"]; // warm scan_subs cache

    std::puts("=== 1. 子条目查询：Entry[\"f_32.txt\"] (透明哈希缓存) vs std::filesystem::exists ===");
    {
        auto r1 = alib0::bench("Entry[\"f_32.txt\"] cached lookup", 100000, 5, [&]() {
            return dir_entry["f_32.txt"].valid();
        }, 50);

        const auto p32 = dir / "f_32.txt";
        auto r2 = alib0::bench("std::filesystem::exists (syscall)", 20000, 5, [&]() {
            std::error_code ec;
            return std::filesystem::exists(p32, ec);
        }, 50);

        std::puts(std::format("{}{}", r1, r2).c_str());
    }

    std::puts("\n=== 2. 目录遍历：traverse_files (64 files) ===");
    {
        alib0::TraverseConfig cfg;
        cfg.depth = 1;
        auto r = alib0::bench("traverse_files (64 files, depth=1)", 2000, 5, [&]() {
            auto data = alib0::traverse_files(dir.string(), cfg);
            return data.size();
        }, 50);
        std::puts(std::format("{}", r).c_str());
    }

    // 准备 256 KiB 测试文件用于 IOContext 读写基准
    const auto io_file = dir / "bench_data.bin";
    {
        constexpr std::size_t kFileSize = 256 * 1024;
        std::string payload(kFileSize, 'X');
        auto entry = alib0::load_entry(io_file.string());
        auto wctx = entry.open(alib0::OpenMode::Write, alib0::IOBackend::Std);
        (void)wctx.write_all(payload);
    }
    auto file_entry = alib0::load_entry(io_file.string());

    std::puts("\n=== 3. 单次 4KiB 随机读：Std vs IOUring vs AsyncWorker ===");
    {
        std::array<std::byte, 4096> buf {};

        auto ctx_std = file_entry.open(alib0::OpenMode::Read, alib0::IOBackend::Std);
        auto r_std = alib0::bench("IOContext[Std] single 4KiB read", 20000, 5, [&]() {
            auto req = ctx_std.read(buf, 0);
            return ctx_std.fetch(req).bytes;
        }, 50);

        auto ctx_uring = file_entry.open(alib0::OpenMode::Read, alib0::IOBackend::Auto);
        auto r_uring = alib0::bench(
            std::format("IOContext[{}] single 4KiB read", alib0::io_backend_name(ctx_uring.backend())),
            20000, 5, [&]() {
                auto req = ctx_uring.read(buf, 0);
                return ctx_uring.fetch(req).bytes;
            }, 50
        );

        auto ctx_worker = file_entry.open(alib0::OpenMode::Read, alib0::IOBackend::AsyncWorker);
        auto r_worker = alib0::bench("IOContext[AsyncWorker] single 4KiB read", 5000, 5, [&]() {
            auto req = ctx_worker.read(buf, 0);
            return ctx_worker.fetch(req).bytes;
        }, 50);

        std::puts(std::format("{}{}{}", r_std, r_uring, r_worker).c_str());
    }

    std::puts("\n=== 4. 16x 并发 4KiB 批量读：Std(串行) vs IOUring(并发在途) vs AsyncWorker ===");
    {
        constexpr std::size_t kBatch = 16;
        std::vector<std::array<std::byte, 4096>> bufs(kBatch);
        std::vector<alib0::IORequest> reqs(kBatch);

        auto ctx_std = file_entry.open(alib0::OpenMode::Read, alib0::IOBackend::Std);
        auto r_std = alib0::bench("IOContext[Std] 16x 4KiB read", 5000, 5, [&]() {
            std::size_t sum = 0;
            for (std::size_t i = 0; i < kBatch; ++i) {
                auto req = ctx_std.read(bufs[i], i * 4096);
                sum += ctx_std.fetch(req).bytes;
            }
            return sum;
        }, 50);

        auto ctx_uring = file_entry.open(alib0::OpenMode::Read, alib0::IOBackend::Auto);
        auto r_uring = alib0::bench(
            std::format("IOContext[{}] 16x 4KiB batch", alib0::io_backend_name(ctx_uring.backend())),
            5000, 5, [&]() {
                for (std::size_t i = 0; i < kBatch; ++i) {
                    reqs[i] = ctx_uring.read(bufs[i], i * 4096);
                }
                std::size_t sum = 0;
                for (std::size_t i = 0; i < kBatch; ++i) {
                    sum += ctx_uring.fetch(reqs[i]).bytes;
                }
                return sum;
            }, 50
        );

        auto ctx_worker = file_entry.open(alib0::OpenMode::Read, alib0::IOBackend::AsyncWorker);
        auto r_worker = alib0::bench("IOContext[AsyncWorker] 16x 4KiB batch", 2000, 5, [&]() {
            for (std::size_t i = 0; i < kBatch; ++i) {
                reqs[i] = ctx_worker.read(bufs[i], i * 4096);
            }
            std::size_t sum = 0;
            for (std::size_t i = 0; i < kBatch; ++i) {
                sum += ctx_worker.fetch(reqs[i]).bytes;
            }
            return sum;
        }, 50);

        std::puts(std::format("{}{}{}", r_std, r_uring, r_worker).c_str());
    }

    std::puts("\n=== 5. 256KiB 整文件分页流式遍历 pages(4096)：Mmap(零拷贝) vs Std vs IOUring(双缓冲预取) vs AsyncWorker ===");
    {
        auto ctx_mmap = file_entry.open(alib0::OpenMode::Read, alib0::IOBackend::Mmap);
        auto r_mmap = alib0::bench("IOContext[Mmap] pages(4KiB) 256KiB", 10000, 5, [&]() {
            std::size_t acc = 0;
            for (auto page : ctx_mmap.pages(4096)) {
                acc += page.size() + static_cast<std::size_t>(page[0]);
            }
            return acc;
        }, 50);

        auto ctx_std = file_entry.open(alib0::OpenMode::Read, alib0::IOBackend::Std);
        auto r_std = alib0::bench("IOContext[Std] pages(4KiB) 256KiB", 2000, 5, [&]() {
            std::size_t acc = 0;
            for (auto page : ctx_std.pages(4096)) {
                acc += page.size() + static_cast<std::size_t>(page[0]);
            }
            return acc;
        }, 50);

        auto ctx_uring = file_entry.open(alib0::OpenMode::Read, alib0::IOBackend::Auto);
        auto r_uring = alib0::bench(
            std::format("IOContext[{}] pages(4KiB) 256KiB", alib0::io_backend_name(ctx_uring.backend())),
            1000, 5, [&]() {
                std::size_t acc = 0;
                for (auto page : ctx_uring.pages(4096)) {
                    acc += page.size() + static_cast<std::size_t>(page[0]);
                }
                return acc;
            }, 50
        );

        auto ctx_worker = file_entry.open(alib0::OpenMode::Read, alib0::IOBackend::AsyncWorker);
        auto r_worker = alib0::bench("IOContext[AsyncWorker] pages(4KiB) 256KiB", 1000, 5, [&]() {
            std::size_t acc = 0;
            for (auto page : ctx_worker.pages(4096)) {
                acc += page.size() + static_cast<std::size_t>(page[0]);
            }
            return acc;
        }, 50);

        std::puts(std::format("{}{}{}{}", r_mmap, r_std, r_uring, r_worker).c_str());
    }

    std::filesystem::remove_all(dir);
    return 0;
}

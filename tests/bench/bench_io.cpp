#include <alib0/io.h>
#include <alib0/perf.h>

#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>

int main() {
    const auto dir = std::filesystem::temp_directory_path() / "alib0_io_bench";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    for (int i = 0; i < 64; ++i) {
        std::ofstream ofs(dir / ("f_" + std::to_string(i) + ".txt"));
        ofs << "hi";
    }

    auto dir_entry = alib0::load_entry(dir.string());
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

    std::filesystem::remove_all(dir);
    return 0;
}

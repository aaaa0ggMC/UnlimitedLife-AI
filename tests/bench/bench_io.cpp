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

    const std::string payload(16 * 1024, 'K'); // 16 KiB file
    const std::string fpath = (dir / "sample_16k.bin").string();
    alib0::write_all(fpath, payload);

    for (int i = 0; i < 64; ++i) {
        alib0::write_all((dir / ("f_" + std::to_string(i) + ".txt")).string(), "hi");
    }

    auto entry = alib0::load_entry(fpath);
    auto dir_entry = alib0::load_entry(dir.string());
    (void)dir_entry["f_32.txt"]; // warm scan_subs cache

    std::puts("=== 1. 整文件读取 16 KiB：Entry::read (fopen/fread) vs std::ifstream ===");
    {
        std::string buf;
        auto r1 = alib0::bench("Entry::read (16 KiB)", 5000, 5, [&]() {
            buf.clear();
            return entry.read(buf);
        }, 50);

        auto r2 = alib0::bench("std::ifstream read (16 KiB)", 5000, 5, [&]() {
            std::ifstream ifs(fpath, std::ios::binary | std::ios::ate);
            const auto sz = static_cast<std::size_t>(ifs.tellg());
            buf.resize(sz);
            ifs.seekg(0);
            ifs.read(buf.data(), static_cast<std::streamsize>(sz));
            return buf.size();
        }, 50);

        std::puts(std::format("{}{}", r1, r2).c_str());
    }

    std::puts("\n=== 2. 子条目查询：Entry[\"f_32.txt\"] (透明哈希缓存) vs std::filesystem::exists ===");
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

    std::filesystem::remove_all(dir);
    return 0;
}

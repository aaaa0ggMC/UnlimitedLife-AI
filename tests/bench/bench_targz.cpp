#include "targz_baseline.h"
#include <alib0/io.h>
#include <alib0/perf.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <format>
#include <map>
#include <memory>
#include <print>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>
#include <zlib.h>

namespace {
    namespace fs = std::filesystem;
    using Files = std::map<std::string, std::string>;

    struct TempDir {
        fs::path path;
        TempDir() {
            auto pattern = (fs::temp_directory_path() / "bench_targz_XXXXXX").string();
            if (!mkdtemp(pattern.data())) throw std::runtime_error("mkdtemp failed");
            path = pattern;
        }
        ~TempDir() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };

    void save(const fs::path& path, std::string_view data) {
        std::ofstream file(path, std::ios::binary);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file.write(data.data(), data.size());
        file.close();
    }

    // 计时外读回 gzip，按预期文件列表核对 tar 头、校验和、正文和结束块。mtime 可不同。
    void verify(const fs::path& path, const Files& files) {
        std::unique_ptr<gzFile_s, decltype(&gzclose)> gz(gzopen(path.c_str(), "rb"), gzclose);
        if (!gz || gzdirect(gz.get())) throw std::runtime_error("invalid gzip");
        const auto read = [&](char* buf, int size) {
            if (gzread(gz.get(), buf, size) != size) throw std::runtime_error("truncated archive");
        };
        for (const auto& [name, data] : files) {
            char header[512];
            read(header, sizeof header);
            const auto sum = std::strtoul(header + 148, nullptr, 8);
            std::fill_n(header + 148, 8, ' ');
            unsigned actual = 0;
            for (unsigned char c : header) actual += c;
            if (sum != actual || std::string_view(header, strnlen(header, 100)) != name ||
                header[156] != '0' || std::strtoul(header + 124, nullptr, 8) != data.size()) {
                throw std::runtime_error("bad tar header: " + name);
            }
            std::string body((data.size() + 511) / 512 * 512, '\0');
            read(body.data(), body.size());
            if (!body.starts_with(data)) throw std::runtime_error("bad tar payload: " + name);
        }
        char end[1024];
        read(end, sizeof end);
        if (std::ranges::any_of(end, [](char b) { return b != 0; }) || gzread(gz.get(), end, 1) != 0 ||
            !gzeof(gz.get()) || gzclose(gz.release()) != Z_OK) throw std::runtime_error("bad archive end");
    }

    constexpr size_t rounds = 41;

    void run(std::string_view label, const Files& files) {
        TempDir tmp;
        const auto dir = tmp.path / "src";
        fs::create_directory(dir);
        const auto c_path = tmp.path / "c.tgz";
        const auto a_path = tmp.path / "alib.tgz";
        auto root = alib0::load_entry<alib0::source::Memory>();
        std::vector<tar_input> inputs;
        size_t bytes = 0;
        for (const auto& [name, data] : files) {
            bytes += data.size();
            save(dir / name, data);
            inputs.push_back({name.c_str(), data.data(), data.size()});
        }
        std::mt19937 rng(123);
        std::shuffle(inputs.begin(), inputs.end(), rng);
        // 两侧都从同一随机顺序开始，不能让 Memory FS 单独享受有序输入。
        for (const auto& input : inputs) {
            root[input.name] = alib0::load_entry_from_memory_view(std::string_view(input.data, input.size));
        }
        std::println("{}: {} files, {} bytes", label, inputs.size(), bytes);
        for (bool memory : {true, false}) {
            const auto raw = [&](bool check) {
                if (!memory) {
                    if (!tar_disk(dir.c_str(), c_path.c_str())) throw std::runtime_error("C disk");
                    return;
                }
                char* ptr = nullptr;
                size_t size = 0;
                const bool ok = tar_memory(inputs.data(), inputs.size(), &ptr, &size);
                std::unique_ptr<char, decltype(&std::free)> out(ptr, std::free);
                if (!ok) throw std::runtime_error("C memory");
                if (check) save(c_path, {ptr, size});
            };
            const auto lib = [&](bool check) {
                auto out = memory ? alib0::load_entry_from_memory() : alib0::load_entry(a_path.native());
                const bool ok = memory ? root.copy_to(out, alib0::transfer::TarGz{})
                                       : alib0::load_entry(dir.native()).copy_to(out, alib0::transfer::TarGz{});
                if (!ok) throw std::runtime_error("ALib0 archive");
                if (memory && check) save(a_path, out.memory_text());
            };
            raw(true);
            lib(true);
            verify(c_path, files);
            verify(a_path, files);

            // 每轮只测一个包，不用批次平均值掩盖尖刺。P95 使用 nearest rank。
            const auto time = [&](auto& fn) {
                return alib0::bench(label, 1, 1, [&] { fn(false); }, 0).results.front().average();
            };
            std::array<double, rounds> c {}, a {}, ratio {};
            for (size_t i = 0; i < c.size(); ++i) {
                if (i % 2) a[i] = time(lib);
                c[i] = time(raw);
                if (!(i % 2)) a[i] = time(lib);
                ratio[i] = (a[i] / c[i] - 1) * 100;
            }
            std::ranges::sort(c);
            std::ranges::sort(a);
            std::ranges::sort(ratio);
            constexpr size_t median = rounds / 2, p95 = (95 * rounds - 1) / 100;
            std::println("  {:6} C {:.3f}/{:.3f}/{:.3f} ms  ALib0 {:.3f}/{:.3f}/{:.3f} ms  paired {:+.1f}%  P95 gap {:+.1f}%",
                         memory ? "memory" : "files", c[median], c[p95], c.back(), a[median], a[p95], a.back(),
                         ratio[median], (a[p95] / c[p95] - 1) * 100);
        }
    }
}

int main() try {
    std::println("zlib {}, level 6, 64 KiB, {} rounds, P50/P95/max; temp: {}", zlibVersion(), rounds, fs::temp_directory_path().string());
    Files shaders;
    for (const auto& entry : fs::directory_iterator("examples/fog/shaders")) {
        if (!entry.is_regular_file()) continue;
        std::ifstream file(entry.path(), std::ios::binary);
        file.exceptions(std::ios::failbit | std::ios::badbit);
        auto& data = shaders[entry.path().filename().string()];
        data.resize(entry.file_size());
        file.read(data.data(), data.size());
    }
    if (shaders.empty()) throw std::runtime_error("no shaders");
    run("fog shaders", shaders);
    Files small;
    std::string text;
    for (int i = 0; i < 4096; ++i) {
        auto line = std::format("frame={} camera=perspective gpu_time={} us draw_calls={}\n", i, i % 353, i % 53);
        line.resize(256, ' ');
        small.emplace(std::format("{:04}.txt", i), line);
        text += line;
    }
    run("small logs", small);
    run("same logs merged", {{"merged.txt", text}});
    while (text.size() < 8 * 1024 * 1024) text += text;
    run("large log", {{"log.txt", text}});
    std::mt19937 rng(123);
    for (auto& c : text) c = static_cast<char>(rng() & 0xff);
    run("random", {{"random.bin", text}});
} catch (const std::exception& e) {
    std::println(stderr, "{}", e.what());
    return 1;
}

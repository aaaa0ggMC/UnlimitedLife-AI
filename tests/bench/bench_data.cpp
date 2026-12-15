#include <alib0/data.h>
#include <alib0/perf.h>
#include <alib0/storage/slot_pool.h>

#include <cstdio>
#include <filesystem>
#include <format>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

    // 对照组：模拟 alib5 的 LinearStorage (vector + index) Object 布局
    struct LinearStorageObject {
        alib0::SlotPool<alib0::Data, {.use_freelist = true, .use_scan_hint = true, .stable_address = false}> children;
        std::pmr::unordered_map<
            std::pmr::string,
            std::size_t,
            alib0::internal::TransparentStringHash,
            alib0::internal::TransparentStringEqual
        > mapper;

        explicit LinearStorageObject(std::pmr::memory_resource* mr = std::pmr::get_default_resource())
            : children(0, mr, mr), mapper(mr) {}

        alib0::Data& operator[](std::string_view key) {
            if (auto it = mapper.find(key); it != mapper.end()) {
                return children[it->second];
            }
            auto [idx, ref] = children.acquire();
            mapper.emplace(std::pmr::string(key, mapper.get_allocator().resource()), idx);
            return ref;
        }

        const alib0::Data* at_ptr(std::string_view key) const {
            auto it = mapper.find(key);
            if (it == mapper.end()) {
                return nullptr;
            }
            return &children[it->second];
        }
    };

}

int main() {
    constexpr int kKeys = 1000;
    std::vector<std::string> keys;
    keys.reserve(kKeys);
    for (int i = 0; i < kKeys; ++i) {
        keys.push_back("field_" + std::to_string(i));
    }

    std::puts("=== 1. Object 批量插入 1000 键：Hive vs LinearStorage (SlotPool) ===");
    {
        auto r_hive = alib0::bench("DataObject[Hive] insert 1000 keys", 2000, 5, [&]() {
            alib0::DataObject obj;
            for (int i = 0; i < kKeys; ++i) {
                obj[keys[i]] = i;
            }
            return obj.size();
        }, 50);

        auto r_ls = alib0::bench("Object[LinearStorage] insert 1000 keys", 2000, 5, [&]() {
            LinearStorageObject obj;
            for (int i = 0; i < kKeys; ++i) {
                obj[keys[i]] = i;
            }
            return obj.mapper.size();
        }, 50);

        std::puts(std::format("{}{}", r_hive, r_ls).c_str());
    }

    alib0::DataObject hive_obj;
    LinearStorageObject ls_obj;
    for (int i = 0; i < kKeys; ++i) {
        hive_obj[keys[i]] = i;
        ls_obj[keys[i]] = i;
    }

    std::puts("\n=== 2. Object 键值全遍历（1000 键）：Hive(直接 Data*) vs LinearStorage(额外 idx 寻址) ===");
    {
        auto r_hive = alib0::bench("DataObject[Hive] iterate 1000 keys", 20000, 5, [&]() {
            std::int64_t sum = 0;
            for (auto [k, v] : hive_obj) {
                sum += v.try_value()->raw_int();
            }
            return sum;
        }, 50);

        auto r_ls = alib0::bench("Object[LinearStorage] iterate 1000 keys", 20000, 5, [&]() {
            std::int64_t sum = 0;
            for (const auto& [k, idx] : ls_obj.mapper) {
                sum += ls_obj.children[idx].try_value()->raw_int();
            }
            return sum;
        }, 50);

        std::puts(std::format("{}{}", r_hive, r_ls).c_str());
    }

    std::puts("\n=== 3. Object 单键查找 at_ptr：Hive vs LinearStorage ===");
    {
        auto r_hive = alib0::bench("DataObject[Hive] at_ptr(\"field_500\")", 200000, 5, [&]() {
            return hive_obj.at_ptr("field_500")->try_value()->raw_int();
        }, 50);

        auto r_ls = alib0::bench("Object[LinearStorage] at_ptr(\"field_500\")", 200000, 5, [&]() {
            return ls_obj.at_ptr("field_500")->try_value()->raw_int();
        }, 50);

        std::puts(std::format("{}{}", r_hive, r_ls).c_str());
    }

    std::puts("\n=== 4. 无回溯流式 JSON：Mmap 分页解析 vs 内存解析（1000 键对象） ===");
    {
        alib0::Data root;
        for (int i = 0; i < kKeys; ++i) {
            root[keys[i]] = i;
        }
        alib0::data::JSONConfig jcfg;
        jcfg.compact_lines = true;
        jcfg.compact_spaces = true;
        auto json_text = root.dump_to_string(alib0::data::JSON(jcfg));

        const auto tmp_path = (std::filesystem::temp_directory_path() / "alib0_bench_json.json").string();
        (void)root.dump(
            alib0::load_entry(tmp_path, alib0::Reporter::silent()).open(alib0::OpenMode::Write, alib0::IOBackend::Std),
            alib0::data::JSON(jcfg)
        );
        auto entry = alib0::load_entry(tmp_path);

        auto r_mem = alib0::bench("RapidJSON::parse(string_view) 1000 keys", 2000, 5, [&]() {
            alib0::Data d;
            return d.load_from_memory(std::string_view(json_text), alib0::data::JSON(jcfg));
        }, 50);

        auto r_mmap = alib0::bench("RapidJSON::parse(IOContext[Mmap]) 1000 keys", 2000, 5, [&]() {
            alib0::Data d;
            return d.load(entry.open(alib0::OpenMode::Read, alib0::IOBackend::Mmap), alib0::data::JSON(jcfg));
        }, 50);

        auto r_simd_mem = alib0::bench("SIMDJSON::parse(string_view) 1000 keys", 2000, 5, [&]() {
            alib0::Data d;
            return d.load_from_memory(std::string_view(json_text), alib0::data::SIMDJSON());
        }, 50);

        auto r_simd_mmap = alib0::bench("SIMDJSON::parse(IOContext[Mmap]) 1000 keys", 2000, 5, [&]() {
            alib0::Data d;
            return d.load(entry.open(alib0::OpenMode::Read, alib0::IOBackend::Mmap), alib0::data::SIMDJSON());
        }, 50);

        auto r_dump = alib0::bench("RapidJSON::dump(pmr::string) 1000 keys", 2000, 5, [&]() {
            return root.dump_to_string(alib0::data::JSON(jcfg)).size();
        }, 50);

        std::puts(std::format("{}{}{}{}{}", r_mem, r_mmap, r_simd_mem, r_simd_mmap, r_dump).c_str());
        std::filesystem::remove(tmp_path);
    }

    return 0;
}

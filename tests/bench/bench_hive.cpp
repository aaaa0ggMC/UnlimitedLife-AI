#include <alib0/perf.h>
#include <alib0/storage.h>

#include <cstdio>
#include <deque>
#include <format>
#include <list>
#include <vector>

namespace {

    struct EntityData {
        std::uint64_t id = 0;
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;
        std::uint32_t flags = 0;
    };

}

int main() {
    constexpr std::size_t kCount = 10'000;

    std::puts("=== 1. 批量插入 10,000 个 EntityData (32B) ===");
    {
        auto r_hive = alib0::bench("Hive::emplace x10000", 200, 5, [&]() {
            alib0::Hive<EntityData> h;
            for (std::size_t i = 0; i < kCount; ++i) {
                h.emplace(i, 1.0, 2.0, 3.0, 7u);
            }
            return h.size();
        }, 50);

        auto r_deque = alib0::bench("std::deque::emplace_back x10000", 200, 5, [&]() {
            std::deque<EntityData> d;
            for (std::size_t i = 0; i < kCount; ++i) {
                d.emplace_back(EntityData{i, 1.0, 2.0, 3.0, 7u});
            }
            return d.size();
        }, 50);

        auto r_list = alib0::bench("std::list::emplace_back x10000", 200, 5, [&]() {
            std::list<EntityData> l;
            for (std::size_t i = 0; i < kCount; ++i) {
                l.emplace_back(EntityData{i, 1.0, 2.0, 3.0, 7u});
            }
            return l.size();
        }, 50);

        std::puts(std::format("{}{}{}", r_hive, r_deque, r_list).c_str());
    }

    std::puts("\n=== 2. 50% 稀疏遍历 (10,000 槽删去一半后遍历求和) ===");
    {
        alib0::Hive<EntityData> h;
        std::list<EntityData> l;
        std::deque<EntityData> d;
        for (std::size_t i = 0; i < kCount; ++i) {
            h.emplace(i, static_cast<double>(i), 2.0, 3.0, 7u);
            l.emplace_back(EntityData{i, static_cast<double>(i), 2.0, 3.0, 7u});
            if ((i & 1) == 0) {
                d.emplace_back(EntityData{i, static_cast<double>(i), 2.0, 3.0, 7u});
            }
        }
        for (auto it = h.begin(); it != h.end();) {
            if ((it->id & 1) != 0) it = h.erase(it);
            else ++it;
        }
        for (auto it = l.begin(); it != l.end();) {
            if ((it->id & 1) != 0) it = l.erase(it);
            else ++it;
        }

        auto r_hive_fe = alib0::bench("Hive::for_each (50% sparse)", 5000, 5, [&]() {
            double sum = 0.0;
            h.for_each([&](const EntityData& e) { sum += e.x; });
            return sum;
        }, 50);

        auto r_hive_it = alib0::bench("Hive range-for iterator (50% sparse)", 5000, 5, [&]() {
            double sum = 0.0;
            for (const auto& e : h) sum += e.x;
            return sum;
        }, 50);

        auto r_deque = alib0::bench("std::deque range-for (5000 dense)", 5000, 5, [&]() {
            double sum = 0.0;
            for (const auto& e : d) sum += e.x;
            return sum;
        }, 50);

        auto r_list = alib0::bench("std::list range-for (5000 nodes)", 5000, 5, [&]() {
            double sum = 0.0;
            for (const auto& e : l) sum += e.x;
            return sum;
        }, 50);

        std::puts(std::format("{}{}{}{}", r_hive_fe, r_hive_it, r_deque, r_list).c_str());
    }

    std::puts("\n=== 3. 稳态随机中段删除 + 插入 (每轮删 500 + 插 500，要求稳定指针) ===");
    {
        alib0::Hive<EntityData> h;
        std::vector<alib0::Hive<EntityData>::iterator> h_iters;
        h_iters.reserve(kCount);
        for (std::size_t i = 0; i < kCount; ++i) {
            h_iters.push_back(h.emplace(i, 1.0, 2.0, 3.0, 7u));
        }

        std::list<EntityData> l;
        std::vector<std::list<EntityData>::iterator> l_iters;
        l_iters.reserve(kCount);
        for (std::size_t i = 0; i < kCount; ++i) {
            l_iters.push_back(l.emplace(l.end(), EntityData{i, 1.0, 2.0, 3.0, 7u}));
        }

        std::size_t cursor = 0;
        auto r_hive = alib0::bench("Hive erase+emplace x500 (stable ptr)", 1000, 5, [&]() {
            for (std::size_t k = 0; k < 500; ++k) {
                const std::size_t p = (cursor + k * 17) % kCount;
                h.erase(h_iters[p]);
                h_iters[p] = h.emplace(p, 1.0, 2.0, 3.0, 7u);
            }
            cursor = (cursor + 500) % kCount;
            return h.size();
        }, 50);

        cursor = 0;
        auto r_list = alib0::bench("std::list erase+emplace x500 (stable ptr)", 1000, 5, [&]() {
            for (std::size_t k = 0; k < 500; ++k) {
                const std::size_t p = (cursor + k * 17) % kCount;
                l.erase(l_iters[p]);
                l_iters[p] = l.emplace(l.end(), EntityData{p, 1.0, 2.0, 3.0, 7u});
            }
            cursor = (cursor + 500) % kCount;
            return l.size();
        }, 50);

        std::puts(std::format("{}{}", r_hive, r_list).c_str());
    }

    return 0;
}

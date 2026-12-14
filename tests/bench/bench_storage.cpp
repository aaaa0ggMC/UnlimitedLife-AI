#include <alib0/perf.h>
#include <alib0/storage.h>

#include <cstdio>
#include <format>
#include <memory_resource>
#include <string>
#include <vector>

namespace {

    struct MockLogRecord {
        std::string_view header;
        std::string body;
        int level = 0;
        double timestamp_ms = 0.0;

        MockLogRecord() = default;
        MockLogRecord(std::string_view h, std::string_view b, int lvl, double ts)
            : header(h), body(b), level(lvl), timestamp_ms(ts) {}

        inline void reset(std::string_view h, std::string_view b, int lvl, double ts) {
            header = h;
            body.assign(b);
            level = lvl;
            timestamp_ms = ts;
        }
    };

    template<alib0::SlotPoolOptions Opts>
    void bench_batch_churn(std::string_view label, std::size_t pool_size, std::size_t batch_size) {
        alib0::SlotPool<MockLogRecord, Opts> pool(pool_size);
        std::vector<std::size_t> active;
        active.reserve(pool_size);

        // 预热填充整个池子（含 32B 非 SSO 字符串）
        constexpr std::string_view kPayload = "Worker 100 status: true [payload]";
        for (std::size_t i = 0; i < pool_size; ++i) {
            auto [idx, _] = pool.acquire("Bench", kPayload, 2, 12.34);
            active.push_back(idx);
        }

        // 先释放前 batch_size 个，再循环释放/申请 batch_size 个（模拟生产者-消费者批次流转）
        std::size_t cursor = 0;
        auto rs = alib0::bench(label, 5000, 5, [&]() {
            for (std::size_t k = 0; k < batch_size; ++k) {
                const std::size_t pos = (cursor + k) % pool_size;
                pool.release(active[pos]);
            }
            for (std::size_t k = 0; k < batch_size; ++k) {
                const std::size_t pos = (cursor + k) % pool_size;
                auto [idx, rec] = pool.acquire("Bench", kPayload, 2, 12.34);
                active[pos] = idx;
                alib0::do_not_optimize(rec.body.size());
            }
            cursor = (cursor + batch_size) % pool_size;
        }, 50);

        std::puts(std::format("{}", rs).c_str());
    }

    template<alib0::SlotPoolOptions Opts>
    void bench_sparse_tail_churn(std::string_view label, std::size_t pool_size) {
        alib0::SlotPool<MockLogRecord, Opts> pool(pool_size);
        constexpr std::string_view kPayload = "Worker 100 status: true [payload]";
        for (std::size_t i = 0; i < pool_size; ++i) {
            (void)pool.acquire("Bench", kPayload, 2, 12.34);
        }

        // 每次只释放并重用最末尾的 1 个槽位（99.99% 满，测试位图扫描最坏情况 vs freelist）
        const std::size_t tail = pool_size - 1;
        auto rs = alib0::bench(label, 50000, 5, [&]() {
            pool.release(tail);
            auto [idx, rec] = pool.acquire("Bench", kPayload, 2, 12.34);
            alib0::do_not_optimize(idx);
            alib0::do_not_optimize(rec.body.size());
        }, 50);

        std::puts(std::format("{}", rs).c_str());
    }

}

int main() {
    std::puts("=== 1. 小池批量流转 (pool=256, batch=128) ===");
    bench_batch_churn<{.use_freelist = true}>("SlotPool[Freelist=ON]          batch 128 / pool 256", 256, 128);
    bench_batch_churn<{.use_freelist = false, .use_scan_hint = true}>("SlotPool[Bitmap + Hint]        batch 128 / pool 256", 256, 128);
    bench_batch_churn<{.use_freelist = false, .use_scan_hint = false}>("SlotPool[Bitmap No-Hint]       batch 128 / pool 256", 256, 128);

    std::puts("\n=== 2. 中池批量流转 (pool=4096, batch=128) ===");
    bench_batch_churn<{.use_freelist = true}>("SlotPool[Freelist=ON]          batch 128 / pool 4096", 4096, 128);
    bench_batch_churn<{.use_freelist = false, .use_scan_hint = true}>("SlotPool[Bitmap + Hint]        batch 128 / pool 4096", 4096, 128);
    bench_batch_churn<{.use_freelist = false, .use_scan_hint = false}>("SlotPool[Bitmap No-Hint]       batch 128 / pool 4096", 4096, 128);

    std::puts("\n=== 3. 大池尾部稀疏单槽复用 (pool=65536, 99.998% 满，仅尾槽释放) ===");
    bench_sparse_tail_churn<{.use_freelist = true}>("SlotPool[Freelist=ON]          sparse tail / pool 65536", 65536);
    bench_sparse_tail_churn<{.use_freelist = false, .use_scan_hint = true}>("SlotPool[Bitmap + Hint]        sparse tail / pool 65536", 65536);
    bench_sparse_tail_churn<{.use_freelist = false, .use_scan_hint = false}>("SlotPool[Bitmap No-Hint]       sparse tail / pool 65536", 65536);

    std::puts("\n=== 4. 对照组：synchronized_pool_resource 分配+释放 128 个 33B pmr::string ===");
    {
        std::pmr::synchronized_pool_resource sync_pool;
        constexpr std::string_view kPayload = "Worker 100 status: true [payload]";
        auto rs = alib0::bench("std::pmr::synchronized_pool_resource x128 (single-thread)", 5000, 5, [&]() {
            std::vector<std::pmr::string> v;
            v.reserve(128);
            for (int i = 0; i < 128; ++i) {
                v.emplace_back(kPayload, &sync_pool);
            }
            alib0::do_not_optimize(v.size());
        }, 50);
        std::puts(std::format("{}", rs).c_str());
    }

    return 0;
}

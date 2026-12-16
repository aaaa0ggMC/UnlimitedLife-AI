#include <alib0/storage.h>
#include <alib0/internal/string_hash.h>
#include <alib0/perf.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <map>
#include <memory_resource>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

    struct ReusableItem {
        std::string payload;
        int value = 0;
        int* cleanup_counter = nullptr;

        ReusableItem() = default;
        ReusableItem(std::string_view s, int v, int* cc = nullptr)
            : payload(s), value(v), cleanup_counter(cc) {}

        void reset(std::string_view s, int v, int* cc = nullptr) {
            payload.assign(s);
            value = v;
            cleanup_counter = cc;
        }

        void cleanup() {
            if (cleanup_counter != nullptr) {
                ++(*cleanup_counter);
            }
        }
    };

    template<alib0::SlotPoolOptions Opts>
    void run_slot_pool_common_tests() {
        int cleanups = 0;
        alib0::SlotPool<ReusableItem, Opts> pool(16);

        const std::string long_str(128, 'X');
        auto [i0, r0] = pool.acquire(long_str, 10, &cleanups);
        auto [i1, r1] = pool.acquire("short", 20, &cleanups);
        EXPECT_EQ(i0, 0u);
        EXPECT_EQ(i1, 1u);
        EXPECT_EQ(pool.size(), 2u);
        EXPECT_EQ(pool.occupied_count(), 2u);
        EXPECT_EQ(pool.free_count(), 0u);
        EXPECT_TRUE(pool.is_occupied(0));
        EXPECT_FALSE(pool.is_free(0));

        const std::size_t cap0 = pool[0].payload.capacity();
        EXPECT_GE(cap0, 128u);

        alib0::Error err;
        EXPECT_TRUE(pool.release(0, alib0::Reporter(err)));
        EXPECT_FALSE(err.has_error());
        EXPECT_EQ(cleanups, 1);
        EXPECT_EQ(pool.occupied_count(), 1u);
        EXPECT_EQ(pool.free_count(), 1u);
        EXPECT_TRUE(pool.is_free(0));

        // Double free detection
        EXPECT_FALSE(pool.release(0, alib0::Reporter(err)));
        ASSERT_EQ(err.size(), 1u);
        EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorStorage::DoubleFree));

        // Out of bounds detection
        err.clear();
        EXPECT_FALSE(pool.release(99, alib0::Reporter(err)));
        ASSERT_EQ(err.size(), 1u);
        EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorStorage::OutOfBounds));

        // Reuse slot 0 via reset() preserving string capacity
        auto [i2, r2] = pool.acquire("reused", 30, &cleanups);
        EXPECT_EQ(i2, 0u);
        EXPECT_EQ(r2.payload, "reused");
        EXPECT_EQ(r2.value, 30);
        EXPECT_GE(r2.payload.capacity(), cap0);

        // for_each visits only occupied slots
        EXPECT_TRUE(pool.release(1));
        std::vector<std::size_t> visited;
        pool.for_each([&](std::size_t idx, ReusableItem& item) {
            visited.push_back(idx);
            EXPECT_EQ(item.value, 30);
        });
        ASSERT_EQ(visited.size(), 1u);
        EXPECT_EQ(visited[0], 0u);

        pool.clear();
        EXPECT_TRUE(pool.empty());
        EXPECT_EQ(pool.free_count(), 0u);
        EXPECT_EQ(cleanups, 3);
    }

}

TEST(Alib0Storage, BitSetCoreOperations) {
    alib0::BitSet bs(130);
    EXPECT_TRUE(bs.none());
    EXPECT_EQ(bs.count_1(), 0u);
    EXPECT_EQ(bs.count_0(130), 130u);

    bs.set(0);
    bs.set(63);
    bs.set(64);
    bs.set(129);
    EXPECT_FALSE(bs.none());
    EXPECT_TRUE(bs.test(0));
    EXPECT_TRUE(bs.test(63));
    EXPECT_TRUE(bs.test(64));
    EXPECT_TRUE(bs.test(129));
    EXPECT_FALSE(bs.test(65));
    EXPECT_EQ(bs.count_1(), 4u);
    EXPECT_EQ(bs.count_0(130), 126u);

    EXPECT_EQ(bs.find_next_1(0), 0u);
    EXPECT_EQ(bs.find_next_1(1), 63u);
    EXPECT_EQ(bs.find_next_1(64), 64u);
    EXPECT_EQ(bs.find_next_1(65), 129u);
    EXPECT_EQ(bs.find_next_1(130), std::nullopt);

    EXPECT_EQ(bs.find_next_0(0, 130), 1u);
    EXPECT_EQ(bs.find_next_0(63, 130), 65u);

    std::vector<std::size_t> ones;
    bs.for_each_1([&](std::size_t p) { ones.push_back(p); });
    ASSERT_EQ(ones.size(), 4u);
    EXPECT_EQ(ones[0], 0u);
    EXPECT_EQ(ones[1], 63u);
    EXPECT_EQ(ones[2], 64u);
    EXPECT_EQ(ones[3], 129u);

    alib0::Error err;
    EXPECT_FALSE(bs.reset(999, alib0::Reporter(err)));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorStorage::OutOfBounds));
}

TEST(Alib0Storage, SlotPoolWithFreelist) {
    run_slot_pool_common_tests<{.use_freelist = true}>();
}

TEST(Alib0Storage, SlotPoolBitmapWithHint) {
    run_slot_pool_common_tests<{.use_freelist = false, .use_scan_hint = true}>();
}

TEST(Alib0Storage, SlotPoolBitmapNoHint) {
    run_slot_pool_common_tests<{.use_freelist = false, .use_scan_hint = false}>();
}

TEST(Alib0Storage, SlotPoolStableAddressChunked) {
    run_slot_pool_common_tests<{.use_freelist = false, .use_scan_hint = true, .stable_address = true}>();

    // 验证跨块扩容时既有槽位地址保持不变
    alib0::SlotPool<ReusableItem, {.use_freelist = false, .use_scan_hint = true, .stable_address = true}> pool;
    auto [i0, r0] = pool.acquire("anchor", 777);
    const ReusableItem* addr0 = &r0;
    for (int i = 0; i < 600; ++i) {
        (void)pool.acquire("fill", i);
    }
    EXPECT_EQ(&pool[i0], addr0);
    EXPECT_EQ(addr0->payload, "anchor");
    EXPECT_EQ(addr0->value, 777);
}

TEST(Alib0Storage, SlotPoolExceptionSafetyAndLegacyCleanup) {
    struct ThrowingSlot {
        int value = 0;
        int* cleanup_count = nullptr;

        ThrowingSlot(int v, bool should_throw, int* cc = nullptr)
            : value(v), cleanup_count(cc) {
            if (should_throw) throw std::runtime_error("boom");
        }
        void d_cleanup() {
            if (cleanup_count) ++(*cleanup_count);
        }
    };

    int cleanups = 0;
    alib0::SlotPool<ThrowingSlot, {.use_freelist = true}> pool;
    auto [idx0, ref0] = pool.acquire(42, false, &cleanups);
    EXPECT_EQ(ref0.value, 42);
    ASSERT_TRUE(pool.release(idx0));
    EXPECT_EQ(cleanups, 1);
    EXPECT_EQ(pool.free_count(), 1u);

    // 复用槽位时构造函数抛异常，free_count 与 freelist 必须保持一致不损坏
    EXPECT_THROW((void)pool.acquire(99, true, &cleanups), std::runtime_error);
    EXPECT_EQ(pool.free_count(), 1u);
    EXPECT_TRUE(pool.is_free(idx0));

    // 后续再次 acquire 仍能安全复用 idx0
    auto [idx1, ref1] = pool.acquire(100, false, &cleanups);
    EXPECT_EQ(idx1, idx0);
    EXPECT_EQ(ref1.value, 100);
    EXPECT_EQ(pool.free_count(), 0u);
}

TEST(Alib0Storage, FlatMapCrudTombstonesTransparentAndCopyMove) {
    std::byte buf[64 * 1024];
    std::pmr::monotonic_buffer_resource mbr(buf, sizeof(buf));

    alib0::FlatMap<std::uint64_t, std::uint64_t> m(&mbr);
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.find_ptr(123), nullptr);

    constexpr std::uint64_t kN = 1000;
    for (std::uint64_t i = 0; i < kN; ++i) {
        auto [it, inserted] = m.try_emplace(i * 17 + 3, i * 100);
        EXPECT_TRUE(inserted);
        EXPECT_EQ(it->second, i * 100);
    }
    EXPECT_EQ(m.size(), kN);

    // 重复插入不覆盖
    {
        auto [it, inserted] = m.try_emplace(3, 999999);
        EXPECT_FALSE(inserted);
        EXPECT_EQ(it->second, 0u);
    }
    // insert_or_assign 覆盖
    {
        auto [it, inserted] = m.insert_or_assign(3, 4242);
        EXPECT_FALSE(inserted);
        EXPECT_EQ(it->second, 4242u);
    }

    // 大量删除 + 再插入（触发墓碑清理同容量重排）
    for (std::uint64_t i = 0; i < kN; i += 2) {
        EXPECT_TRUE(m.erase(i * 17 + 3));
        EXPECT_FALSE(m.erase(i * 17 + 3));
    }
    EXPECT_EQ(m.size(), kN / 2);
    for (std::uint64_t i = 0; i < kN; ++i) {
        auto* p = m.find_ptr(i * 17 + 3);
        if (i % 2 == 0) {
            EXPECT_EQ(p, nullptr);
        } else {
            ASSERT_NE(p, nullptr);
            EXPECT_EQ(*p, i * 100);
        }
    }

    // 拷贝与移动
    alib0::FlatMap<std::uint64_t, std::uint64_t> copy(m);
    EXPECT_EQ(copy.size(), m.size());
    alib0::FlatMap<std::uint64_t, std::uint64_t> moved(std::move(copy));
    EXPECT_EQ(moved.size(), m.size());
    EXPECT_TRUE(copy.empty());

    // 透明字符串查找
    alib0::FlatMap<
        std::pmr::string,
        int,
        alib0::internal::TransparentStringHash,
        alib0::internal::TransparentStringEqual
    > sm(&mbr);
    sm.try_emplace(std::pmr::string("alpha", &mbr), 1);
    sm.try_emplace(std::pmr::string("beta", &mbr), 2);
    ASSERT_NE(sm.find_ptr(std::string_view("alpha")), nullptr);
    EXPECT_EQ(*sm.find_ptr(std::string_view("alpha")), 1);
    EXPECT_EQ(sm.find_ptr(std::string_view("gamma")), nullptr);
    EXPECT_TRUE(sm.erase(std::string_view("beta")));
    EXPECT_EQ(sm.size(), 1u);
}

TEST(Alib0Storage, SparseGrid2DSignedUnsignedBoundsSwapAndPointerStability) {
    alib0::SparseGrid2D<std::string, std::int32_t> grid;
    EXPECT_TRUE(grid.empty());
    EXPECT_FALSE(grid.bounds().valid);

    auto [p0, ins0] = grid.try_emplace(-100, -50, "neg");
    EXPECT_TRUE(ins0);
    const std::string* stable_ptr = p0;

    // 批量写入触发 Hive 扩块与 FlatMap rehash，验证已有元素指针稳定不变
    for (std::int32_t i = 0; i < 400; ++i) {
        auto [p, ins] = grid.try_emplace(i, i * 2, "v" + std::to_string(i));
        EXPECT_TRUE(ins);
        EXPECT_EQ(*p, "v" + std::to_string(i));
    }
    EXPECT_EQ(grid.find(-100, -50), stable_ptr);
    EXPECT_EQ(*stable_ptr, "neg");

    auto b = grid.bounds();
    ASSERT_TRUE(b.valid);
    EXPECT_EQ(b.min_x, -100);
    EXPECT_EQ(b.max_x, 399);
    EXPECT_EQ(b.min_y, -50);
    EXPECT_EQ(b.max_y, 798);

    // 删除边界点触发惰性包围盒重算
    EXPECT_TRUE(grid.erase(-100, -50));
    b = grid.bounds();
    ASSERT_TRUE(b.valid);
    EXPECT_EQ(b.min_x, 0);
    EXPECT_EQ(b.min_y, 0);

    // 零值移动 swap_x / swap_y：验证指针原地不动、坐标互换
    const std::string* ptr_10 = grid.find(10, 20);
    const std::string* ptr_20 = grid.find(20, 40);
    ASSERT_NE(ptr_10, nullptr);
    ASSERT_NE(ptr_20, nullptr);
    grid.swap_x(10, 20);
    EXPECT_EQ(grid.find(20, 20), ptr_10);
    EXPECT_EQ(grid.find(10, 40), ptr_20);
    grid.swap_y(20, 40);
    EXPECT_EQ(grid.find(20, 40), ptr_10);
    EXPECT_EQ(grid.find(10, 20), ptr_20);

    // 移动后指针依旧稳定
    alib0::SparseGrid2D<std::string, std::int32_t> moved(std::move(grid));
    EXPECT_EQ(moved.find(20, 40), ptr_10);
    EXPECT_TRUE(grid.empty());
}

TEST(Alib0Storage, FlatMapAndSparseGridBenchmark) {
    constexpr std::uint64_t kCount = 4096;

    alib0::FlatMap<std::uint64_t, std::uint64_t> fm;
    std::pmr::unordered_map<std::uint64_t, std::uint64_t> um;
    fm.reserve(kCount);
    um.reserve(kCount);
    for (std::uint64_t i = 0; i < kCount; ++i) {
        const std::uint64_t k = (i << 32) | (i * 3 + 1);
        fm.try_emplace(k, i);
        um.try_emplace(k, i);
    }

    auto b_flat = alib0::bench("FlatMap lookup (4096 hit+miss)", 200, 3, [&]() {
        std::uint64_t acc = 0;
        for (std::uint64_t i = 0; i < kCount; ++i) {
            const std::uint64_t k_hit = (i << 32) | (i * 3 + 1);
            const std::uint64_t k_miss = (i << 32) | (i * 3 + 2);
            if (auto* p = fm.find_ptr(k_hit)) acc += *p;
            if (auto* p = fm.find_ptr(k_miss)) acc += *p;
        }
        alib0::do_not_optimize(acc);
    }, 5);

    auto b_umap = alib0::bench("pmr::unordered_map lookup (4096 hit+miss)", 200, 3, [&]() {
        std::uint64_t acc = 0;
        for (std::uint64_t i = 0; i < kCount; ++i) {
            const std::uint64_t k_hit = (i << 32) | (i * 3 + 1);
            const std::uint64_t k_miss = (i << 32) | (i * 3 + 2);
            if (auto it = um.find(k_hit); it != um.end()) acc += it->second;
            if (auto it = um.find(k_miss); it != um.end()) acc += it->second;
        }
        alib0::do_not_optimize(acc);
    }, 5);

    alib0::SparseGrid2D<std::uint64_t, std::int32_t> sg;
    std::pmr::map<std::pair<std::int32_t, std::int32_t>, std::uint64_t> pm;
    sg.reserve(kCount);
    for (std::int32_t r = 0; r < 64; ++r) {
        for (std::int32_t c = 0; c < 64; ++c) {
            sg.try_emplace(r, c, static_cast<std::uint64_t>(r * 64 + c));
            pm.try_emplace({ r, c }, static_cast<std::uint64_t>(r * 64 + c));
        }
    }

    auto b_grid = alib0::bench("SparseGrid2D 64x64 lookup+scan", 200, 3, [&]() {
        std::uint64_t acc = 0;
        sg.for_each([&](const auto& e) { acc += e.value; });
        for (std::int32_t r = 0; r < 64; ++r) {
            for (std::int32_t c = 0; c < 64; ++c) {
                if (auto* p = sg.find(r, c)) acc += *p;
            }
        }
        alib0::do_not_optimize(acc);
    }, 5);

    auto b_map = alib0::bench("pmr::map 64x64 lookup+scan", 200, 3, [&]() {
        std::uint64_t acc = 0;
        for (const auto& [k, v] : pm) acc += v;
        for (std::int32_t r = 0; r < 64; ++r) {
            for (std::int32_t c = 0; c < 64; ++c) {
                if (auto it = pm.find({ r, c }); it != pm.end()) acc += it->second;
            }
        }
        alib0::do_not_optimize(acc);
    }, 5);

    const auto c_flat = b_flat.calculate();
    const auto c_umap = b_umap.calculate();
    const auto c_grid = b_grid.calculate();
    const auto c_map  = b_map.calculate();
    std::printf(
        "\n[Bench] FlatMap=%.4f ms vs unordered_map=%.4f ms (%.2fx)\n"
        "[Bench] SparseGrid2D=%.4f ms vs pmr::map=%.4f ms (%.2fx)\n",
        c_flat.global_aver, c_umap.global_aver, c_umap.global_aver / std::max(c_flat.global_aver, 1e-9),
        c_grid.global_aver, c_map.global_aver,  c_map.global_aver  / std::max(c_grid.global_aver, 1e-9)
    );
    EXPECT_GT(c_flat.times, 0u);
    EXPECT_GT(c_grid.times, 0u);
}

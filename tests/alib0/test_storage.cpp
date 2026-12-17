#include <alib0/internal/handle_pool.h>
#include <alib0/storage.h>
#include <alib0/storage/string_hash.h>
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
        alib0::TransparentStringHash,
        alib0::TransparentStringEqual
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

TEST(Alib0Storage, HashMapHiveAndVectorModesCorrectness) {
    // 1. 验证 ContainerTraits::stable_address 编译期自动分发
    static_assert(alib0::HashMap<int, std::string>::stable_address);
    static_assert(std::same_as<alib0::HashMap<int, std::string>::slot_ref_type,
                               alib0::HashMap<int, std::string>::value_type*>);

    using VecHashMap = alib0::HashMap<
        int, std::string, alib0::FlatHash<int>, std::equal_to<int>, std::pmr::vector>;
    static_assert(!VecHashMap::stable_address);
    static_assert(std::same_as<VecHashMap::slot_ref_type, std::uint32_t>);

    // 2. Hive 模式：验证指针跨多次扩容/rehash 绝对稳定 + 删除/重插 + 拷贝/移动
    {
        alib0::HashMap<int, std::string> hm;
        auto [anchor, ins] = hm.try_emplace(42, "anchor_val");
        ASSERT_TRUE(ins);
        const std::string* anchor_ptr = anchor;

        for (int i = 0; i < 600; ++i) {
            if (i == 42) continue;
            auto [p, ok] = hm.try_emplace(i, "v" + std::to_string(i));
            EXPECT_TRUE(ok);
            EXPECT_EQ(*p, "v" + std::to_string(i));
        }
        EXPECT_EQ(hm.size(), 600u);
        EXPECT_EQ(hm.find_ptr(42), anchor_ptr);
        EXPECT_EQ(*anchor_ptr, "anchor_val");

        for (int i = 0; i < 600; i += 2) {
            if (i == 42) continue;
            EXPECT_TRUE(hm.erase(i));
        }
        EXPECT_EQ(hm.find_ptr(42), anchor_ptr);
        EXPECT_EQ(hm.size(), 301u);

        alib0::HashMap<int, std::string> copy(hm);
        EXPECT_EQ(copy.size(), hm.size());
        EXPECT_EQ(*copy.find_ptr(42), "anchor_val");

        alib0::HashMap<int, std::string> moved(std::move(hm));
        EXPECT_EQ(moved.find_ptr(42), anchor_ptr);
        EXPECT_TRUE(hm.empty());
    }

    // 3. Vector 模式：验证 swap-and-pop 删除后所有剩余元素索引全部正确 + 透明字符串查找
    {
        VecHashMap vm;
        for (int i = 0; i < 500; ++i) {
            vm.try_emplace(i, "s" + std::to_string(i));
        }
        EXPECT_EQ(vm.size(), 500u);

        // 交替删除前半/奇数项，充分压测 swap-and-pop 重映射
        for (int i = 0; i < 500; i += 2) {
            EXPECT_TRUE(vm.erase(i));
            EXPECT_FALSE(vm.erase(i));
        }
        EXPECT_EQ(vm.size(), 250u);
        EXPECT_EQ(vm.elements().size(), 250u);
        for (int i = 0; i < 500; ++i) {
            auto* p = vm.find_ptr(i);
            if (i % 2 == 0) {
                EXPECT_EQ(p, nullptr);
            } else {
                ASSERT_NE(p, nullptr);
                EXPECT_EQ(*p, "s" + std::to_string(i));
            }
        }

        // 透明字符串查找
        alib0::HashMap<
            std::pmr::string,
            int,
            alib0::TransparentStringHash,
            alib0::TransparentStringEqual,
            std::pmr::vector
        > svm;
        svm.try_emplace(std::pmr::string("hello"), 10);
        svm.try_emplace(std::pmr::string("world"), 20);
        ASSERT_NE(svm.find_ptr(std::string_view("hello")), nullptr);
        EXPECT_EQ(*svm.find_ptr(std::string_view("hello")), 10);
        EXPECT_TRUE(svm.erase(std::string_view("hello")));
        EXPECT_EQ(svm.find_ptr(std::string_view("hello")), nullptr);
        ASSERT_NE(svm.find_ptr(std::string_view("world")), nullptr);
        EXPECT_EQ(*svm.find_ptr(std::string_view("world")), 20);
    }
}

TEST(Alib0Storage, HashMapFourWayBenchmark) {
    struct BigPayload {
        std::uint64_t a { 0 };
        std::uint64_t b { 0 };
        std::uint64_t c { 0 };
        std::uint64_t d { 0 };
    };

    constexpr std::uint64_t kN = 16384;
    std::vector<std::uint64_t> keys(kN);
    std::vector<std::uint64_t> miss_keys(kN);
    for (std::uint64_t i = 0; i < kN; ++i) {
        keys[i] = (i * 2654435761ULL) ^ (i << 17);
        miss_keys[i] = keys[i] ^ 0x5555555555555555ULL;
    }

    using MapUmap = std::pmr::unordered_map<std::uint64_t, BigPayload>;
    using MapFlat = alib0::FlatMap<std::uint64_t, BigPayload>;
    using MapHive = alib0::HashMap<std::uint64_t, BigPayload>;
    using MapVec  = alib0::HashMap<std::uint64_t, BigPayload,
                                   alib0::FlatHash<std::uint64_t>,
                                   std::equal_to<std::uint64_t>,
                                   std::pmr::vector>;

    // 1. Insert 16384 (无 reserve，测真实扩容/分配开销)
    auto ins_umap = alib0::bench("Insert 16K: pmr::unordered_map", 30, 3, [&]() {
        MapUmap m;
        for (std::uint64_t i = 0; i < kN; ++i) m.try_emplace(keys[i], BigPayload{i, i, i, i});
        alib0::do_not_optimize(m.size());
    }, 5);
    auto ins_flat = alib0::bench("Insert 16K: FlatMap", 30, 3, [&]() {
        MapFlat m;
        for (std::uint64_t i = 0; i < kN; ++i) m.try_emplace(keys[i], BigPayload{i, i, i, i});
        alib0::do_not_optimize(m.size());
    }, 5);
    auto ins_hive = alib0::bench("Insert 16K: HashMap<Hive>", 30, 3, [&]() {
        MapHive m;
        for (std::uint64_t i = 0; i < kN; ++i) m.try_emplace(keys[i], BigPayload{i, i, i, i});
        alib0::do_not_optimize(m.size());
    }, 5);
    auto ins_vec = alib0::bench("Insert 16K: HashMap<vector>", 30, 3, [&]() {
        MapVec m;
        for (std::uint64_t i = 0; i < kN; ++i) m.try_emplace(keys[i], BigPayload{i, i, i, i});
        alib0::do_not_optimize(m.size());
    }, 5);

    // 预构建用于 Lookup 与 Iterate 基准
    MapUmap m_umap; MapFlat m_flat; MapHive m_hive; MapVec m_vec;
    m_umap.reserve(kN); m_flat.reserve(kN); m_hive.reserve(kN); m_vec.reserve(kN);
    for (std::uint64_t i = 0; i < kN; ++i) {
        m_umap.try_emplace(keys[i], BigPayload{i, i + 1, i + 2, i + 3});
        m_flat.try_emplace(keys[i], BigPayload{i, i + 1, i + 2, i + 3});
        m_hive.try_emplace(keys[i], BigPayload{i, i + 1, i + 2, i + 3});
        m_vec.try_emplace(keys[i], BigPayload{i, i + 1, i + 2, i + 3});
    }

    // 2. Lookup 16K Hit + 16K Miss
    auto lkp_umap = alib0::bench("Lookup 32K: pmr::unordered_map", 80, 3, [&]() {
        std::uint64_t acc = 0;
        for (std::uint64_t i = 0; i < kN; ++i) {
            if (auto it = m_umap.find(keys[i]); it != m_umap.end()) acc += it->second.a;
            if (auto it = m_umap.find(miss_keys[i]); it != m_umap.end()) acc += it->second.a;
        }
        alib0::do_not_optimize(acc);
    }, 5);
    auto lkp_flat = alib0::bench("Lookup 32K: FlatMap", 80, 3, [&]() {
        std::uint64_t acc = 0;
        for (std::uint64_t i = 0; i < kN; ++i) {
            if (auto* p = m_flat.find_ptr(keys[i])) acc += p->a;
            if (auto* p = m_flat.find_ptr(miss_keys[i])) acc += p->a;
        }
        alib0::do_not_optimize(acc);
    }, 5);
    auto lkp_hive = alib0::bench("Lookup 32K: HashMap<Hive>", 80, 3, [&]() {
        std::uint64_t acc = 0;
        for (std::uint64_t i = 0; i < kN; ++i) {
            if (auto* p = m_hive.find_ptr(keys[i])) acc += p->a;
            if (auto* p = m_hive.find_ptr(miss_keys[i])) acc += p->a;
        }
        alib0::do_not_optimize(acc);
    }, 5);
    auto lkp_vec = alib0::bench("Lookup 32K: HashMap<vector>", 80, 3, [&]() {
        std::uint64_t acc = 0;
        for (std::uint64_t i = 0; i < kN; ++i) {
            if (auto* p = m_vec.find_ptr(keys[i])) acc += p->a;
            if (auto* p = m_vec.find_ptr(miss_keys[i])) acc += p->a;
        }
        alib0::do_not_optimize(acc);
    }, 5);

    // 3. Full Iterate 16K
    auto itr_umap = alib0::bench("Iterate 16K: pmr::unordered_map", 200, 3, [&]() {
        std::uint64_t acc = 0;
        for (const auto& [k, v] : m_umap) acc += v.a + v.d;
        alib0::do_not_optimize(acc);
    }, 5);
    auto itr_flat = alib0::bench("Iterate 16K: FlatMap", 200, 3, [&]() {
        std::uint64_t acc = 0;
        for (const auto& [k, v] : m_flat) acc += v.a + v.d;
        alib0::do_not_optimize(acc);
    }, 5);
    auto itr_hive = alib0::bench("Iterate 16K: HashMap<Hive>", 200, 3, [&]() {
        std::uint64_t acc = 0;
        m_hive.for_each([&](const auto& kv) { acc += kv.second.a + kv.second.d; });
        alib0::do_not_optimize(acc);
    }, 5);
    auto itr_vec = alib0::bench("Iterate 16K: HashMap<vector>", 200, 3, [&]() {
        std::uint64_t acc = 0;
        m_vec.for_each([&](const auto& kv) { acc += kv.second.a + kv.second.d; });
        alib0::do_not_optimize(acc);
    }, 5);

    const auto show = [](const char* label,
                         const alib0::BenchmarkResults& u,
                         const alib0::BenchmarkResults& f,
                         const alib0::BenchmarkResults& h,
                         const alib0::BenchmarkResults& v) {
        const double tu = u.calculate().global_aver;
        const double tf = f.calculate().global_aver;
        const double th = h.calculate().global_aver;
        const double tv = v.calculate().global_aver;
        std::printf(
            "[4-Way %s]\n"
            "  pmr::unordered_map : %.4f ms (1.00x)\n"
            "  FlatMap            : %.4f ms (%.2fx)\n"
            "  HashMap<Hive>      : %.4f ms (%.2fx)\n"
            "  HashMap<vector>    : %.4f ms (%.2fx)\n",
            label,
            tu,
            tf, tu / std::max(tf, 1e-9),
            th, tu / std::max(th, 1e-9),
            tv, tu / std::max(tv, 1e-9)
        );
    };

    std::printf("\n");
    show("Insert 16K (32B payload)", ins_umap, ins_flat, ins_hive, ins_vec);
    show("Lookup 16K hit + 16K miss", lkp_umap, lkp_flat, lkp_hive, lkp_vec);
    show("Iterate 16K", itr_umap, itr_flat, itr_hive, itr_vec);
}

TEST(Alib0Storage, AuditHardeningRegressionTests) {
    // 1. 特征与只读契约静态断言
    static_assert(std::is_const_v<decltype(alib0::HashMap<int, int>::value_type::first)>);
    static_assert(alib0::is_stable_address_v<alib0::SlotPool<int, {.stable_address = true}>>);
    static_assert(!alib0::is_stable_address_v<alib0::SlotPool<int, {.stable_address = false}>>);

    // 2. 满载重复键不触发无效 rehash
    {
        alib0::FlatMap<int, int> fm;
        for (int i = 0; i < 6; ++i) fm.try_emplace(i, i * 10);
        ASSERT_EQ(fm.capacity(), 8u);
        auto [it, ins] = fm.try_emplace(0, 999);
        EXPECT_FALSE(ins);
        EXPECT_EQ(it->second, 0);
        EXPECT_EQ(fm.capacity(), 8u); // 未扩容！

        alib0::HashMap<int, int> hm;
        for (int i = 0; i < 6; ++i) hm.try_emplace(i, i * 10);
        ASSERT_EQ(hm.bucket_capacity(), 8u);
        auto [p, hins] = hm.try_emplace(0, 999);
        EXPECT_FALSE(hins);
        EXPECT_EQ(*p, 0);
        EXPECT_EQ(hm.bucket_capacity(), 8u); // 未扩容！
    }

    // 3. FlatMap rehash 强异常安全回滚（拷贝抛异常时旧表完好无损、无泄漏）
    {
        static int s_alive = 0;
        static int s_copies_left = 1000;
        struct ThrowOnCopy {
            int val;
            explicit ThrowOnCopy(int v) : val(v) { ++s_alive; }
            ThrowOnCopy(const ThrowOnCopy& o) : val(o.val) {
                if (--s_copies_left <= 0) throw std::runtime_error("rehash boom");
                ++s_alive;
            }
            ThrowOnCopy& operator=(const ThrowOnCopy&) = default;
            ~ThrowOnCopy() { --s_alive; }
        };
        {
            alib0::FlatMap<int, ThrowOnCopy> fm;
            for (int i = 0; i < 6; ++i) fm.try_emplace(i, i + 1);
            ASSERT_EQ(fm.size(), 6u);
            ASSERT_EQ(s_alive, 6);
            s_copies_left = 3; // 第 3 次拷贝时抛异常，触发 rehash 回滚
            EXPECT_THROW((void)fm.try_emplace(99, 100), std::runtime_error);
            EXPECT_EQ(fm.size(), 6u);
            EXPECT_EQ(s_alive, 6); // 无泄漏
            for (int i = 0; i < 6; ++i) {
                auto* p = fm.find_ptr(i);
                ASSERT_NE(p, nullptr);
                EXPECT_EQ(p->val, i + 1);
            }
        }
        EXPECT_EQ(s_alive, 0);
    }

    // 4. HashMap<pmr::vector> 跨不同 PMR resource 移动赋值安全迁移
    {
        std::byte buf_a[16 * 1024];
        std::byte buf_b[16 * 1024];
        std::pmr::monotonic_buffer_resource mbr_a(buf_a, sizeof(buf_a));
        std::pmr::monotonic_buffer_resource mbr_b(buf_b, sizeof(buf_b));

        using VecMap = alib0::HashMap<
            int, std::string, alib0::FlatHash<int>, std::equal_to<int>, std::pmr::vector>;
        VecMap a(&mbr_a);
        VecMap b(&mbr_b);
        a.try_emplace(1, "old_a");
        for (int i = 0; i < 64; ++i) {
            b.try_emplace(i, "from_b_" + std::to_string(i));
        }

        a = std::move(b);
        EXPECT_EQ(a.memory_resource(), &mbr_a);
        EXPECT_EQ(a.size(), 64u);
        EXPECT_TRUE(b.empty());
        for (int i = 0; i < 64; ++i) {
            auto* p = a.find_ptr(i);
            ASSERT_NE(p, nullptr);
            EXPECT_EQ(*p, "from_b_" + std::to_string(i));
        }
    }

    // 5. HashMap<vector> 支持不可移动赋值元素（destroy_at + construct_at 路径）
    {
        struct ConstMember {
            const int id;
            explicit ConstMember(int v) : id(v) {}
            ConstMember(ConstMember&&) noexcept = default;
            ConstMember& operator=(ConstMember&&) = delete;
        };
        alib0::HashMap<int, ConstMember, alib0::FlatHash<int>, std::equal_to<int>, std::pmr::vector> cm;
        for (int i = 0; i < 16; ++i) cm.try_emplace(i, i * 3);
        EXPECT_TRUE(cm.erase(0));
        EXPECT_TRUE(cm.erase(5));
        EXPECT_EQ(cm.size(), 14u);
        EXPECT_EQ(cm.find_ptr(0), nullptr);
        ASSERT_NE(cm.find_ptr(15), nullptr);
        EXPECT_EQ(cm.find_ptr(15)->id, 45);
    }

    // 6. Hive / HashMap / SparseGrid2D clear_keep_capacity 保留块容量 + SparseGrid2D 异常回滚
    {
        alib0::HashMap<int, int> hm;
        for (int i = 0; i < 128; ++i) hm.try_emplace(i, i);
        const std::size_t cap_before = hm.elements().capacity();
        const std::size_t bkt_before = hm.bucket_capacity();
        hm.clear_keep_capacity();
        EXPECT_TRUE(hm.empty());
        EXPECT_EQ(hm.elements().capacity(), cap_before);
        EXPECT_EQ(hm.bucket_capacity(), bkt_before);
        hm.try_emplace(7, 77);
        ASSERT_NE(hm.find_ptr(7), nullptr);
        EXPECT_EQ(*hm.find_ptr(7), 77);

        struct ThrowCtor {
            explicit ThrowCtor(bool boom) { if (boom) throw std::runtime_error("grid boom"); }
        };
        alib0::SparseGrid2D<ThrowCtor, std::int32_t> sg;
        EXPECT_THROW((void)sg.try_emplace(1, 2, true), std::runtime_error);
        EXPECT_TRUE(sg.empty());
        EXPECT_FALSE(sg.contains(1, 2));
        auto [p, ok] = sg.try_emplace(1, 2, false);
        EXPECT_TRUE(ok);
        EXPECT_NE(p, nullptr);
        sg.clear_keep_capacity();
        EXPECT_TRUE(sg.empty());
    }

    // 7. Astra v2 专项回归：H01/H05 SlotPool 移动归零 + cleanup，H07 拷贝构造中途异常零泄漏，M01/M03/M04/M08/M09
    {
        // M01 & M03 & M09
        EXPECT_GT(alib0::BitSet::word_count_for(std::numeric_limits<std::size_t>::max()), 0u);
        alib0::FlatMap<int, int> fm_ovf;
        EXPECT_THROW(fm_ovf.rehash(std::numeric_limits<std::size_t>::max()), std::length_error);
        static_assert(!std::is_assignable_v<alib0::SparseGrid2D<int>::Entry&, alib0::SparseGrid2D<int>::Entry&>);

        // M04: size==0 且 tombstones>0 时 clear() 必须清零墓碑，否则重插会提前 rehash
        alib0::FlatMap<int, int> fm_tomb;
        for (int i = 0; i < 6; ++i) fm_tomb.try_emplace(i, i);
        ASSERT_EQ(fm_tomb.capacity(), 8u);
        for (int i = 0; i < 6; ++i) EXPECT_TRUE(fm_tomb.erase(i));
        EXPECT_TRUE(fm_tomb.empty());
        fm_tomb.clear();
        for (int i = 100; i < 106; ++i) fm_tomb.try_emplace(i, i);
        EXPECT_EQ(fm_tomb.capacity(), 8u);

        // M08: 透明 FlatMap 调用 erase(iterator) 不被透明 erase(KeyLike) 抢占
        alib0::FlatMap<
            std::pmr::string,
            int,
            alib0::TransparentStringHash,
            alib0::TransparentStringEqual
        > tfm;
        tfm.try_emplace(std::pmr::string("k1"), 1);
        tfm.try_emplace(std::pmr::string("k2"), 2);
        auto it = tfm.find(std::string_view("k1"));
        ASSERT_NE(it, tfm.end());
        (void)tfm.erase(it);
        EXPECT_EQ(tfm.size(), 1u);
        EXPECT_EQ(tfm.find_ptr(std::string_view("k1")), nullptr);

        // H01 / H05: SlotPool 移动构造/赋值清零源 free_count 并触发目标 cleanup
        int cleaned = 0;
        struct TrackedSlot {
            int* counter;
            explicit TrackedSlot(int* c) : counter(c) {}
            void cleanup() noexcept { if (counter) ++(*counter); }
        };
        alib0::SlotPool<TrackedSlot> sp1;
        auto [s0, _r0] = sp1.acquire(&cleaned);
        auto [s1, _r1] = sp1.acquire(&cleaned);
        ASSERT_TRUE(sp1.release(s0));
        EXPECT_EQ(cleaned, 1);
        EXPECT_EQ(sp1.free_count(), 1u);

        alib0::SlotPool<TrackedSlot> sp2(std::move(sp1));
        EXPECT_EQ(sp1.free_count(), 0u);
        EXPECT_EQ(sp2.free_count(), 1u);

        alib0::SlotPool<TrackedSlot> sp3;
        (void)sp3.acquire(&cleaned);
        sp3 = std::move(sp2); // 应触发 sp3 原有活跃槽位的 cleanup
        EXPECT_EQ(cleaned, 2);
        EXPECT_EQ(sp2.free_count(), 0u);
        EXPECT_EQ(sp3.free_count(), 1u);

        // H07: FlatMap / HashMap 拷贝构造中途抛异常，委托构造保证析构执行、零泄漏
        static int s_alive_copy = 0;
        static int s_budget = 1000;
        struct ThrowCopy2 {
            int v;
            explicit ThrowCopy2(int x) : v(x) { ++s_alive_copy; }
            ThrowCopy2(const ThrowCopy2& o) : v(o.v) {
                if (--s_budget <= 0) throw std::runtime_error("copy ctor boom");
                ++s_alive_copy;
            }
            ThrowCopy2& operator=(const ThrowCopy2&) = default;
            ~ThrowCopy2() { --s_alive_copy; }
        };
        {
            using FmT = alib0::FlatMap<int, ThrowCopy2>;
            using HmT = alib0::HashMap<int, ThrowCopy2>;
            FmT src_fm;
            HmT src_hm;
            for (int i = 0; i < 10; ++i) {
                src_fm.try_emplace(i, i);
                src_hm.try_emplace(i, i);
            }
            ASSERT_EQ(s_alive_copy, 20);
            s_budget = 4;
            EXPECT_THROW((void)FmT(src_fm), std::runtime_error);
            EXPECT_EQ(s_alive_copy, 20); // 拷贝中途已构造的对象全部正确析构
            s_budget = 4;
            EXPECT_THROW((void)HmT(src_hm), std::runtime_error);
            EXPECT_EQ(s_alive_copy, 20);
        }
        EXPECT_EQ(s_alive_copy, 0);
    }
}

TEST(HandlePool, ReuseAndClearInvalidateBorrowers) {
    using Value = std::shared_ptr<int>;
    using Id = alib0::internal::Handle<Value>;
    static_assert(sizeof(Id) == 8);
    static_assert(!std::is_convertible_v<Id, alib0::internal::Handle<int>>);
    alib0::internal::HandlePool<Value> pool;
    EXPECT_EQ(pool.get({}), nullptr);
    EXPECT_FALSE(pool.erase({UINT64_MAX}));
    const auto first = pool.insert(std::make_shared<int>(42));
    std::weak_ptr<int> witness = *pool.get(first);
    EXPECT_TRUE(pool.erase(first));
    EXPECT_TRUE(witness.expired());
    EXPECT_FALSE(pool.erase(first));
    const auto next = pool.insert(std::make_shared<int>(7));
    EXPECT_EQ(first.index(), next.index());
    EXPECT_NE(first.generation(), next.generation());
    EXPECT_FALSE(pool.erase(first));
    EXPECT_EQ(**std::as_const(pool).get(next), 7);
    pool.clear();
    const auto last = pool.insert(std::make_shared<int>(8));
    EXPECT_EQ(pool.get(first), nullptr);
    EXPECT_EQ(pool.get(next), nullptr);
    EXPECT_EQ(**pool.get(last), 8);
}

TEST(HandlePool, SparseEraseAndLookupBench) {
    alib0::internal::HandlePool<int> pool;
    std::vector<alib0::internal::Handle<int>> ids;
    for (int i = 0; i < 512; ++i) ids.push_back(pool.insert(i));
    pool.for_each([&](auto id, int& value) {
        if (value % 2 == 0) { EXPECT_TRUE(pool.erase(id)); }
    });
    ASSERT_EQ(pool.size(), 256u);
    for (int i = 0; i < 256; ++i) (void)pool.insert(-1);
    for (int i = 0; i < 512; ++i) {
        if (i % 2) { EXPECT_EQ(*pool.get(ids[i]), i); }
        else { EXPECT_EQ(pool.get(ids[i]), nullptr); }
    }
    auto result = alib0::bench("HandlePool 256 live + 256 stale", 2000, 5, [&] {
        int sum = 0;
        for (auto id : ids)
            if (auto* value = pool.get(id)) sum += *value;
        alib0::do_not_optimize(sum);
    }, 10);
    std::puts(std::format("{}", result).c_str());
    pool.clear();
    EXPECT_EQ(pool.size(), 0u);
}

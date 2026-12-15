#include <alib0/storage.h>
#include <gtest/gtest.h>

#include <string>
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

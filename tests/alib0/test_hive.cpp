#include <alib0/storage.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

static_assert(std::bidirectional_iterator<alib0::Hive<int>::iterator>);
static_assert(std::bidirectional_iterator<alib0::Hive<int>::const_iterator>);

namespace {

    struct alignas(64) TrackedOverAligned {
        inline static int live_count = 0;

        int id = 0;
        std::string tag;

        TrackedOverAligned(int i, std::string t) : id(i), tag(std::move(t)) {
            ++live_count;
        }
        TrackedOverAligned(const TrackedOverAligned& o) : id(o.id), tag(o.tag) {
            ++live_count;
        }
        TrackedOverAligned(TrackedOverAligned&& o) noexcept : id(o.id), tag(std::move(o.tag)) {
            ++live_count;
        }
        ~TrackedOverAligned() {
            --live_count;
        }
    };

}

TEST(Alib0Hive, BasicEmplaceEraseAndPointerStability) {
    alib0::Hive<int> hive;
    EXPECT_TRUE(hive.empty());
    EXPECT_EQ(hive.size(), 0u);
    EXPECT_EQ(hive.begin(), hive.end());

    std::vector<int*> ptrs;
    std::vector<alib0::Hive<int>::iterator> iters;
    ptrs.reserve(500);
    iters.reserve(500);

    for (int i = 0; i < 500; ++i) {
        auto it = hive.emplace(i);
        ptrs.push_back(&(*it));
        iters.push_back(it);
    }
    EXPECT_EQ(hive.size(), 500u);
    EXPECT_GT(hive.block_count(), 1u);

    // 删除所有奇数元素，验证偶数元素指针与迭代器完全稳定
    for (int i = 1; i < 500; i += 2) {
        hive.erase(iters[static_cast<std::size_t>(i)]);
    }
    EXPECT_EQ(hive.size(), 250u);

    for (int i = 0; i < 500; i += 2) {
        EXPECT_EQ(*ptrs[static_cast<std::size_t>(i)], i);
        EXPECT_EQ(*iters[static_cast<std::size_t>(i)], i);
    }

    // 再次大量插入（复用空洞 + 扩容新块），既有偶数元素地址依然不变
    for (int i = 1000; i < 1600; ++i) {
        hive.emplace(i);
    }
    EXPECT_EQ(hive.size(), 850u);
    for (int i = 0; i < 500; i += 2) {
        EXPECT_EQ(*ptrs[static_cast<std::size_t>(i)], i);
    }
}

TEST(Alib0Hive, BidirectionalIterationAndForEach) {
    alib0::Hive<int, {.min_block_words = 1, .max_block_words = 2}> hive;
    for (int i = 0; i < 300; ++i) {
        hive.emplace(i);
    }

    // 删掉跨块边界的若干元素
    for (auto it = hive.begin(); it != hive.end();) {
        if ((*it % 3) == 0) {
            it = hive.erase(it);
        } else {
            ++it;
        }
    }
    EXPECT_EQ(hive.size(), 200u);

    std::vector<int> forward;
    for (int v : hive) {
        forward.push_back(v);
    }
    ASSERT_EQ(forward.size(), 200u);

    std::vector<int> backward;
    auto it = hive.end();
    while (it != hive.begin()) {
        --it;
        backward.push_back(*it);
    }
    std::reverse(backward.begin(), backward.end());
    EXPECT_EQ(forward, backward);

    std::vector<int> via_foreach;
    hive.for_each([&](int v) { via_foreach.push_back(v); });
    EXPECT_EQ(forward, via_foreach);
}

TEST(Alib0Hive, OverAlignedAndNonTrivialLifetime) {
    TrackedOverAligned::live_count = 0;
    {
        alib0::Hive<TrackedOverAligned> hive;
        std::vector<TrackedOverAligned*> ptrs;
        for (int i = 0; i < 200; ++i) {
            auto it = hive.emplace(i, "item_" + std::to_string(i));
            TrackedOverAligned* p = &(*it);
            EXPECT_EQ(reinterpret_cast<std::uintptr_t>(p) % 64u, 0u);
            ptrs.push_back(p);
        }
        EXPECT_EQ(TrackedOverAligned::live_count, 200);

        for (int i = 0; i < 100; ++i) {
            EXPECT_TRUE(hive.erase_ptr(ptrs[static_cast<std::size_t>(i * 2)]));
        }
        EXPECT_EQ(TrackedOverAligned::live_count, 100);

        alib0::Hive<TrackedOverAligned> moved(std::move(hive));
        EXPECT_TRUE(hive.empty());
        EXPECT_EQ(moved.size(), 100u);
        EXPECT_EQ(TrackedOverAligned::live_count, 100);

        // 移动后既有指针依然有效
        for (int i = 0; i < 100; ++i) {
            EXPECT_EQ(ptrs[static_cast<std::size_t>(i * 2 + 1)]->id, i * 2 + 1);
        }
    }
    EXPECT_EQ(TrackedOverAligned::live_count, 0);
}

TEST(Alib0Hive, GetIteratorAndErrorReporting) {
    alib0::Hive<int> hive;
    auto it1 = hive.emplace(10);
    auto it2 = hive.emplace(20);
    int* p1 = &(*it1);
    int* p2 = &(*it2);

    EXPECT_EQ(hive.get_iterator(p1), it1);
    EXPECT_EQ(hive.get_iterator(p2), it2);

    int foreign = 99;
    EXPECT_EQ(hive.get_iterator(&foreign), hive.end());

    alib0::Error err;
    EXPECT_FALSE(hive.erase_ptr(&foreign, alib0::Reporter(err)));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorHive::PointerNotFound));

    err.clear();
    EXPECT_EQ(hive.erase(hive.end(), alib0::Reporter(err)), hive.end());
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorHive::InvalidIterator));

    // 删除后重复删除应报错
    EXPECT_TRUE(hive.erase_ptr(p1));
    err.clear();
    EXPECT_EQ(hive.erase(it1, alib0::Reporter(err)), hive.end());
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorHive::InvalidIterator));
}

TEST(Alib0Hive, BlockTrimmingBehavior) {
    alib0::Hive<int, {.min_block_words = 1, .max_block_words = 1, .trim_empty_blocks = true}> trimmed;
    for (int i = 0; i < 200; ++i) {
        trimmed.emplace(i);
    }
    EXPECT_EQ(trimmed.block_count(), 4u);

    for (auto it = trimmed.begin(); it != trimmed.end();) {
        it = trimmed.erase(it);
    }
    EXPECT_TRUE(trimmed.empty());
    // 保留最后 1 块避免抖动，其余 3 块已归还
    EXPECT_EQ(trimmed.block_count(), 1u);
}

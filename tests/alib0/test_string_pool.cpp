#include <alib0/perf.h>
#include <alib0/storage/stable_string_view.h>
#include <alib0/storage/string_pool.h>
#include <alib0/internal/string_hash.h>

#include <gtest/gtest.h>

#include <concepts>
#include <memory_resource>
#include <string>
#include <unordered_set>
#include <vector>

TEST(StringPool, StableStringViewConstraints) {
    // 合法：编译期字符串字面量
    constexpr alib0::stable_string_view lit = "hello_ave0";
    EXPECT_EQ(lit, "hello_ave0");
    EXPECT_EQ(lit.size(), 10u);

    // 非法类型必须在编译期被显式拒绝
    static_assert(!std::constructible_from<alib0::stable_string_view, const std::string&>);
    static_assert(!std::constructible_from<alib0::stable_string_view, std::string&&>);
    static_assert(!std::constructible_from<alib0::stable_string_view, const std::pmr::string&>);
    static_assert(!std::constructible_from<alib0::stable_string_view, std::string_view>);
    static_assert(!std::constructible_from<alib0::stable_string_view, const char*>);
    static_assert(!std::constructible_from<alib0::stable_string_view, char*>);
    static_assert(!std::constructible_from<alib0::stable_string_view, std::nullptr_t>);

    // 可隐式转换为 std::string_view
    std::string_view sv = lit;
    EXPECT_EQ(sv, "hello_ave0");
}

TEST(StringPool, BasicInternDeduplicationAndPointerStability) {
    alib0::StringPool pool;
    EXPECT_TRUE(pool.empty());

    const auto empty_sv = pool.intern("");
    EXPECT_TRUE(empty_sv.empty());
    EXPECT_EQ(pool.size(), 0u);

    const std::string s1 = "default_font_regular_long_string_to_bypass_sso_1234567890";
    const auto v1 = pool.intern(s1);
    const auto v2 = pool.intern(std::string_view(s1));
    EXPECT_EQ(v1, s1);
    EXPECT_EQ(v1.data(), v2.data());
    EXPECT_EQ(pool.size(), 1u);

    // 触发多次 rehash，验证已驻留 string_view 指针绝对不变
    std::vector<std::string_view> views;
    views.reserve(5000);
    for (int i = 0; i < 5000; ++i) {
        std::string tmp = "resource_key_long_prefix_" + std::to_string(i) + "_suffix_payload";
        views.push_back(pool.intern(tmp));
    }
    EXPECT_EQ(pool.size(), 5001u);
    EXPECT_EQ(pool.find(s1).value().data(), v1.data());

    for (int i = 0; i < 5000; ++i) {
        std::string tmp = "resource_key_long_prefix_" + std::to_string(i) + "_suffix_payload";
        auto found = pool.find(tmp);
        ASSERT_TRUE(found.has_value());
        EXPECT_EQ(found->data(), views[static_cast<std::size_t>(i)].data());
    }

    // 移动后指针依然稳定
    alib0::StringPool moved = std::move(pool);
    EXPECT_TRUE(pool.empty());
    EXPECT_EQ(moved.size(), 5001u);
    EXPECT_EQ(moved.find(s1).value().data(), v1.data());
}

TEST(StringPool, PerfBenchmarkVsPmrUnorderedSet) {
    std::vector<std::string> keys;
    keys.reserve(4096);
    for (int i = 0; i < 4096; ++i) {
        keys.push_back("font_or_shader_sid_" + std::to_string(i % 512) + "_long_name_for_bench");
    }

    auto r_pool = alib0::bench("alib0::StringPool intern (4096 ops, 512 unique)", 20, 3, [&]() {
        alib0::StringPool pool;
        std::size_t acc = 0;
        for (const auto& k : keys) {
            acc += pool.intern(k).size();
        }
        return acc;
    }, 2);

    auto r_uset = alib0::bench("pmr::unordered_set intern (4096 ops, 512 unique)", 20, 3, [&]() {
        std::pmr::unordered_set<
            std::pmr::string,
            alib0::internal::TransparentStringHash,
            alib0::internal::TransparentStringEqual
        > set;
        std::size_t acc = 0;
        for (const auto& k : keys) {
            auto it = set.find(k);
            if (it == set.end()) {
                it = set.emplace(k).first;
            }
            acc += it->size();
        }
        return acc;
    }, 2);

    const auto info_pool = r_pool.calculate();
    const auto info_uset = r_uset.calculate();
    std::printf("[StringPool] alib0::StringPool=%.3f ms vs pmr::unordered_set=%.3f ms (%.2fx)\n",
                info_pool.global_aver, info_uset.global_aver,
                info_pool.global_aver > 0.0 ? info_uset.global_aver / info_pool.global_aver : 0.0);
    EXPECT_GT(info_pool.times, 0u);
    EXPECT_GT(info_uset.times, 0u);
}

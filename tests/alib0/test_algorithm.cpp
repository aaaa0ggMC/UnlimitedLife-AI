#include <alib0/algorithm.h>
#include <alib0/extra/table.h>
#include <alib0/perf.h>
#include <alib0/storage/hive.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <forward_list>
#include <list>
#include <random>
#include <string>
#include <vector>

namespace {

    std::vector<int> make_random_vec(std::size_t n, std::uint32_t seed = 42) {
        std::mt19937 rng(seed);
        std::uniform_int_distribution<int> dist(-100000, 100000);
        std::vector<int> out(n);
        for (auto& v : out) v = dist(rng);
        return out;
    }

} // namespace

TEST(Alib0Algorithm, ForwardBidirectionalAndRandomAccessSorts) {
    namespace srt = alib0::algo::sort;

    const std::vector<int> base = make_random_vec(120, 123);
    std::vector<int> asc = base;
    std::sort(asc.begin(), asc.end());
    std::vector<int> desc = asc;
    std::reverse(desc.begin(), desc.end());

    // 1. ForwardIterator (std::forward_list)
    {
        auto check_flist = [&](auto fn, bool rev) {
            std::forward_list<int> fl(base.begin(), base.end());
            fn(fl.begin(), fl.end(), std::less<>{}, rev);
            std::vector<int> got(fl.begin(), fl.end());
            EXPECT_EQ(got, rev ? desc : asc);
        };
        check_flist([](auto b, auto e, auto c, bool r) { srt::forward::selection(b, e, c, r); }, false);
        check_flist([](auto b, auto e, auto c, bool r) { srt::forward::selection(b, e, c, r); }, true);
        check_flist([](auto b, auto e, auto c, bool r) { srt::forward::bubble(b, e, c, r); }, false);
        check_flist([](auto b, auto e, auto c, bool r) { srt::forward::merge(b, e, c, r); }, false);
        check_flist([](auto b, auto e, auto c, bool r) { srt::forward::merge(b, e, c, r); }, true);
    }

    // 2. BidirectionalIterator (std::list & alib0::Hive)
    {
        auto check_list = [&](auto fn, bool rev) {
            std::list<int> lst(base.begin(), base.end());
            fn(lst.begin(), lst.end(), std::less<>{}, rev);
            std::vector<int> got(lst.begin(), lst.end());
            EXPECT_EQ(got, rev ? desc : asc);
        };
        check_list([](auto b, auto e, auto c, bool r) { srt::bidirectional::insertion(b, e, c, r); }, false);
        check_list([](auto b, auto e, auto c, bool r) { srt::bidirectional::insertion(b, e, c, r); }, true);
        check_list([](auto b, auto e, auto c, bool r) { srt::bidirectional::cocktail(b, e, c, r); }, false);
        check_list([](auto b, auto e, auto c, bool r) { srt::bidirectional::gnome(b, e, c, r); }, false);

        // Hive 也是双向迭代器
        alib0::Hive<int> hv;
        for (int v : base) hv.emplace(v);
        srt::bidirectional::insertion(hv.begin(), hv.end());
        std::vector<int> got(hv.begin(), hv.end());
        EXPECT_EQ(got, asc);
    }

    // 3. RandomAccessIterator (std::vector + 交换回调钩子 + 极端分布测试)
    {
        auto check_vec = [&](auto fn, bool rev) {
            std::vector<int> v = base;
            fn(v.begin(), v.end(), std::less<>{}, rev);
            EXPECT_EQ(v, rev ? desc : asc);
        };

        check_vec([](auto b, auto e, auto c, bool r) { srt::random_access::quick<srt::PartitionMedianThree>(b, e, c, r); }, false);
        check_vec([](auto b, auto e, auto c, bool r) { srt::random_access::quick<srt::PartitionMedianThree>(b, e, c, r); }, true);
        check_vec([](auto b, auto e, auto c, bool r) { srt::random_access::quick<srt::PartitionHoare>(b, e, c, r); }, false);
        check_vec([](auto b, auto e, auto c, bool r) { srt::random_access::quick<srt::PartitionLomuto>(b, e, c, r); }, false);
        check_vec([](auto b, auto e, auto c, bool r) { srt::random_access::heap(b, e, c, r); }, false);
        check_vec([](auto b, auto e, auto c, bool r) { srt::random_access::heap(b, e, c, r); }, true);
        check_vec([](auto b, auto e, auto c, bool r) { srt::random_access::shell(b, e, c, r); }, false);
        check_vec([](auto b, auto e, auto c, bool r) { srt::random_access::comb(b, e, c, r); }, false);
        check_vec([](auto b, auto e, auto c, bool r) { srt::random_access::odd_even(b, e, c, r); }, false);
        check_vec([](auto b, auto e, auto c, bool r) { srt::forward::merge(b, e, c, r); }, false);

        // 全等元素 + 逆序数组（验证 Introsort 不退化、不越界）
        std::vector<int> all_eq(500, 7);
        srt::quick(all_eq.begin(), all_eq.end());
        EXPECT_TRUE(std::is_sorted(all_eq.begin(), all_eq.end()));

        std::vector<int> rev_big(2000);
        for (int i = 0; i < 2000; ++i) rev_big[i] = 2000 - i;
        std::size_t swaps = 0;
        srt::quick(rev_big.begin(), rev_big.end(), std::less<>{}, false, [&](std::size_t, std::size_t) {
            ++swaps;
        });
        EXPECT_TRUE(std::is_sorted(rev_big.begin(), rev_big.end()));
        EXPECT_GT(swaps, 0u);
    }
}

TEST(Alib0Algorithm, SearchForwardRandomAccessAndBinary) {
    namespace srch = alib0::algo::search;

    // 1. 连续字节序列 memchr+memcmp 快路径 & KMP
    const std::string hay = "ababcabcacbab_target_xyz_ababcabcacbab";
    const std::string pat = "target";
    const std::string miss = "not_here";

    auto it_plain = srch::plain(hay.begin(), hay.end(), pat.begin(), pat.end());
    ASSERT_NE(it_plain, hay.end());
    EXPECT_EQ(std::distance(hay.begin(), it_plain), 14);
    EXPECT_EQ(srch::plain(hay.begin(), hay.end(), miss.begin(), miss.end()), hay.end());

    srch::KmpContext ctx(pat.begin(), pat.end());
    auto it_kmp = srch::kmp(hay.begin(), hay.end(), ctx);
    ASSERT_NE(it_kmp, hay.end());
    EXPECT_EQ(std::distance(hay.begin(), it_kmp), 14);
    EXPECT_EQ(srch::kmp(hay.begin(), hay.end(), miss.begin(), miss.end()), hay.end());

    // 2. ForwardIterator 主序列（std::forward_list）同时支持 plain 与 kmp
    std::forward_list<char> fl(hay.begin(), hay.end());
    auto fl_plain = srch::forward::plain(fl.begin(), fl.end(), pat.begin(), pat.end());
    ASSERT_NE(fl_plain, fl.end());
    EXPECT_EQ(std::distance(fl.begin(), fl_plain), 14);

    auto fl_kmp = srch::forward::kmp(fl.begin(), fl.end(), ctx);
    ASSERT_NE(fl_kmp, fl.end());
    EXPECT_EQ(std::distance(fl.begin(), fl_kmp), 14);

    // 3. RandomAccess 二分查找系列
    const std::vector<int> sorted = { 1, 2, 4, 4, 4, 7, 9, 12 };
    EXPECT_EQ(std::distance(sorted.begin(), srch::lower_bound(sorted.begin(), sorted.end(), 4)), 2);
    EXPECT_EQ(std::distance(sorted.begin(), srch::upper_bound(sorted.begin(), sorted.end(), 4)), 5);
    EXPECT_NE(srch::binary_search(sorted.begin(), sorted.end(), 7), sorted.end());
    EXPECT_EQ(srch::binary_search(sorted.begin(), sorted.end(), 5), sorted.end());
}

TEST(Alib0Algorithm, PerfBenchSortsAndSearches) {
    namespace srt = alib0::algo::sort;
    namespace srch = alib0::algo::search;

    const std::vector<int> data = make_random_vec(10'000, 999);
    std::vector<alib0::BenchmarkResults> results;

    results.push_back(alib0::bench("std::sort (10k)", 30, 5, [&]() {
        auto v = data;
        std::sort(v.begin(), v.end());
        alib0::do_not_optimize(v.front());
    }, 10));

    results.push_back(alib0::bench("algo::quick (10k)", 30, 5, [&]() {
        auto v = data;
        srt::quick(v.begin(), v.end());
        alib0::do_not_optimize(v.front());
    }, 10));

    results.push_back(alib0::bench("algo::merge (10k)", 30, 5, [&]() {
        auto v = data;
        srt::merge(v.begin(), v.end());
        alib0::do_not_optimize(v.front());
    }, 10));

    results.push_back(alib0::bench("algo::shell Ciura (10k)", 30, 5, [&]() {
        auto v = data;
        srt::shell(v.begin(), v.end());
        alib0::do_not_optimize(v.front());
    }, 10));

    results.push_back(alib0::bench("algo::heap (10k)", 30, 5, [&]() {
        auto v = data;
        srt::heap(v.begin(), v.end());
        alib0::do_not_optimize(v.front());
    }, 10));

    // 搜索基准：64 KiB 重复前缀文本
    std::string hay(65536, 'a');
    hay.replace(65000, 12, "aaaaabaaaaac");
    const std::string pat = "aaaaabaaaaac";
    srch::KmpContext kmp_ctx(pat.begin(), pat.end());

    results.push_back(alib0::bench("search::plain 64KiB", 200, 5, [&]() {
        auto it = srch::plain(hay.begin(), hay.end(), pat.begin(), pat.end());
        alib0::do_not_optimize(it);
    }, 10));

    results.push_back(alib0::bench("search::kmp 64KiB", 200, 5, [&]() {
        auto it = srch::kmp(hay.begin(), hay.end(), kmp_ctx);
        alib0::do_not_optimize(it);
    }, 10));

    auto tbl = alib0::table::make_table(results);
    std::printf("\n%s\n", tbl.str().c_str());
}

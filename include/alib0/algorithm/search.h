#pragma once

#include <alib0/algorithm/base.h>

#include <cstring>
#include <functional>
#include <iterator>
#include <memory_resource>
#include <type_traits>
#include <vector>

namespace alib0::algo::search {

    // =========================================================================
    // Forward Iterator 算法（同时自动针对 RandomAccess / Contiguous 走快路径）
    // =========================================================================
    namespace forward {

        /// 朴素模式匹配：支持任意 ForwardIterator；对连续字节序列自动启用 memchr + memcmp 快路径
        template<IsForwardIterator DataIt, IsForwardIterator PatIt>
            requires IsComparableIterators<DataIt, PatIt>
        [[nodiscard]] inline DataIt plain(
            DataIt data_begin,
            DataIt data_end,
            PatIt pat_begin,
            PatIt pat_end
        ) {
            if (pat_begin == pat_end) {
                return data_begin;
            }

            if constexpr (IsRandomAccessIterator<DataIt> && IsRandomAccessIterator<PatIt>) {
                const auto data_len = data_end - data_begin;
                const auto pat_len = pat_end - pat_begin;
                if (pat_len > data_len) {
                    return data_end;
                }

                // 连续单字节平凡类型快路径：memchr 定位首字节 + memcmp 验证剩余字节
                using V1 = std::remove_cv_t<std::iter_value_t<DataIt>>;
                using V2 = std::remove_cv_t<std::iter_value_t<PatIt>>;
                if constexpr (
                    IsContiguousIterator<DataIt> && IsContiguousIterator<PatIt> &&
                    sizeof(V1) == 1 && std::same_as<V1, V2> && std::is_trivially_copyable_v<V1>
                ) {
                    const auto* hay = reinterpret_cast<const unsigned char*>(std::to_address(data_begin));
                    const auto* needle = reinterpret_cast<const unsigned char*>(std::to_address(pat_begin));
                    const std::size_t hlen = static_cast<std::size_t>(data_len);
                    const std::size_t nlen = static_cast<std::size_t>(pat_len);
                    const std::size_t max_start = hlen - nlen;

                    std::size_t pos = 0;
                    while (pos <= max_start) {
                        const void* hit = std::memchr(hay + pos, needle[0], max_start - pos + 1);
                        if (hit == nullptr) {
                            return data_end;
                        }
                        const std::size_t found_off = static_cast<std::size_t>(static_cast<const unsigned char*>(hit) - hay);
                        if (nlen == 1 || std::memcmp(hay + found_off + 1, needle + 1, nlen - 1) == 0) {
                            return data_begin + static_cast<std::iter_difference_t<DataIt>>(found_off);
                        }
                        pos = found_off + 1;
                    }
                    return data_end;
                }

                const auto last_start = data_begin + (data_len - pat_len);
                for (DataIt it = data_begin; it <= last_start; ++it) {
                    if (*it != *pat_begin) {
                        continue;
                    }
                    DataIt d = it;
                    PatIt p = pat_begin;
                    ++d;
                    ++p;
                    while (p != pat_end && *d == *p) {
                        ++d;
                        ++p;
                    }
                    if (p == pat_end) {
                        return it;
                    }
                }
                return data_end;
            } else {
                // 通用 ForwardIterator 路径（零 std::distance 预扫描）
                for (DataIt it = data_begin; it != data_end; ++it) {
                    DataIt d = it;
                    PatIt p = pat_begin;
                    while (d != data_end && p != pat_end && *d == *p) {
                        ++d;
                        ++p;
                    }
                    if (p == pat_end) {
                        return it;
                    }
                    if (d == data_end) {
                        return data_end;
                    }
                }
                return data_end;
            }
        }

        /// KMP 模式预计算上下文（PMR 分配 next 前缀函数表，支持跨线程只读复用）
        template<IsRandomAccessIterator PatIt>
        struct KmpContext {
            std::pmr::vector<std::size_t> next;
            PatIt pattern_begin;
            PatIt pattern_end;

            KmpContext(
                PatIt begin,
                PatIt end,
                std::pmr::memory_resource* mem = std::pmr::get_default_resource()
            )
                : next(mem)
                , pattern_begin(begin)
                , pattern_end(end) {
                calculate();
            }

            void calculate() {
                const auto dist = std::distance(pattern_begin, pattern_end);
                const std::size_t n = (dist > 0) ? static_cast<std::size_t>(dist) : 0;
                next.assign(n, 0);
                if (n <= 1) {
                    return;
                }
                std::size_t j = 0;
                for (std::size_t i = 1; i < n; ++i) {
                    while (j > 0 && *(pattern_begin + static_cast<std::iter_difference_t<PatIt>>(i)) !=
                                    *(pattern_begin + static_cast<std::iter_difference_t<PatIt>>(j))) {
                        j = next[j - 1];
                    }
                    if (*(pattern_begin + static_cast<std::iter_difference_t<PatIt>>(i)) ==
                        *(pattern_begin + static_cast<std::iter_difference_t<PatIt>>(j))) {
                        ++j;
                    }
                    next[i] = j;
                }
            }
        };

        /// KMP O(N) 模式匹配：主序列仅要求 ForwardIterator（对 RandomAccessIterator 零回溯跟踪开销）
        template<IsForwardIterator DataIt, IsRandomAccessIterator PatIt>
            requires IsComparableIterators<DataIt, PatIt>
        [[nodiscard]] inline DataIt kmp(
            DataIt data_begin,
            DataIt data_end,
            const KmpContext<PatIt>& ctx
        ) {
            const std::size_t pat_size = ctx.next.size();
            if (pat_size == 0) {
                return data_begin;
            }

            if constexpr (IsRandomAccessIterator<DataIt>) {
                const auto data_len = data_end - data_begin;
                if (data_len < static_cast<std::iter_difference_t<DataIt>>(pat_size)) {
                    return data_end;
                }
                const std::size_t n = static_cast<std::size_t>(data_len);
                std::size_t j = 0;
                for (std::size_t i = 0; i < n;) {
                    if (*(data_begin + static_cast<std::iter_difference_t<DataIt>>(i)) ==
                        *(ctx.pattern_begin + static_cast<std::iter_difference_t<PatIt>>(j))) {
                        ++i;
                        ++j;
                        if (j == pat_size) {
                            return data_begin + static_cast<std::iter_difference_t<DataIt>>(i - j);
                        }
                    } else if (j > 0) {
                        j = ctx.next[j - 1];
                    } else {
                        ++i;
                    }
                }
                return data_end;
            } else {
                // ForwardIterator 主序列：维护同步窗口起点 match_start（严格 O(N)）
                DataIt it = data_begin;
                DataIt match_start = data_begin;
                std::size_t j = 0;
                while (it != data_end) {
                    if (*it == *(ctx.pattern_begin + static_cast<std::iter_difference_t<PatIt>>(j))) {
                        ++it;
                        ++j;
                        if (j == pat_size) {
                            return match_start;
                        }
                    } else if (j > 0) {
                        const std::size_t shift = j - ctx.next[j - 1];
                        std::advance(match_start, static_cast<std::iter_difference_t<DataIt>>(shift));
                        j = ctx.next[j - 1];
                    } else {
                        ++it;
                        match_start = it;
                    }
                }
                return data_end;
            }
        }

        template<IsForwardIterator DataIt, IsRandomAccessIterator PatIt>
            requires IsComparableIterators<DataIt, PatIt>
        [[nodiscard]] inline DataIt kmp(
            DataIt data_begin,
            DataIt data_end,
            PatIt pat_begin,
            PatIt pat_end,
            std::pmr::memory_resource* mem = std::pmr::get_default_resource()
        ) {
            return kmp(data_begin, data_end, KmpContext<PatIt>(pat_begin, pat_end, mem));
        }

    } // namespace forward

    // =========================================================================
    // Random Access Iterator 算法（二分查找系列）
    // =========================================================================
    namespace random_access {

        /// O(log N) 二分下界查找（首个满足 !comp(*it, value) 的位置）
        template<
            IsRandomAccessIterator Iter,
            class T,
            class CompareFn = std::less<>
        >
        [[nodiscard]] inline Iter lower_bound(
            Iter begin,
            Iter end,
            const T& value,
            CompareFn&& comp = std::less<>{}
        ) {
            auto count = end - begin;
            Iter first = begin;
            while (count > 0) {
                const auto half = count >> 1;
                const Iter mid = first + half;
                if (comp(*mid, value)) {
                    first = mid + 1;
                    count -= half + 1;
                } else {
                    count = half;
                }
            }
            return first;
        }

        /// O(log N) 二分上界查找（首个满足 comp(value, *it) 的位置）
        template<
            IsRandomAccessIterator Iter,
            class T,
            class CompareFn = std::less<>
        >
        [[nodiscard]] inline Iter upper_bound(
            Iter begin,
            Iter end,
            const T& value,
            CompareFn&& comp = std::less<>{}
        ) {
            auto count = end - begin;
            Iter first = begin;
            while (count > 0) {
                const auto half = count >> 1;
                const Iter mid = first + half;
                if (!comp(value, *mid)) {
                    first = mid + 1;
                    count -= half + 1;
                } else {
                    count = half;
                }
            }
            return first;
        }

        /// O(log N) 二分精确查找（命中返回对应迭代器，否则返回 end）
        template<
            IsRandomAccessIterator Iter,
            class T,
            class CompareFn = std::less<>
        >
        [[nodiscard]] inline Iter binary_search(
            Iter begin,
            Iter end,
            const T& value,
            CompareFn&& comp = std::less<>{}
        ) {
            Iter it = random_access::lower_bound(begin, end, value, comp);
            if (it != end && !comp(value, *it)) {
                return it;
            }
            return end;
        }

    } // namespace random_access

    // 顶层便捷导出
    using forward::plain;
    using forward::KmpContext;
    using forward::kmp;
    using random_access::lower_bound;
    using random_access::upper_bound;
    using random_access::binary_search;

} // namespace alib0::algo::search

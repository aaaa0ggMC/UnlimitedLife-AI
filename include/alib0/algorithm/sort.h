#pragma once

#include <alib0/algorithm/base.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <functional>
#include <iterator>
#include <memory_resource>
#include <type_traits>
#include <utility>
#include <vector>

namespace alib0::algo::sort {

    // =========================================================================
    // 1. Forward Iterator 排序算法（std::forward_list / list / Hive / vector）
    // =========================================================================
    namespace forward {

        /// 选择排序：O(N^2)，仅需 ForwardIterator
        template<
            IsForwardIterator Iter,
            IsCompareFn<std::iter_value_t<Iter>> CompareFn = std::less<>,
            IsSwapHook HookFn = std::nullptr_t
        >
        inline void selection(
            Iter begin,
            Iter end,
            CompareFn&& comp = std::less<>{},
            bool reverse = false,
            HookFn&& hook = nullptr
        ) {
            for (Iter i = begin; i != end; ++i) {
                Iter best = i;
                Iter j = i;
                ++j;
                for (; j != end; ++j) {
                    if (internal::ordered(comp, *j, *best, reverse)) {
                        best = j;
                    }
                }
                if (best != i) {
                    internal::swap_elems(begin, i, best, hook);
                }
            }
        }

        /// 冒泡排序：O(N^2)，提前终止，仅需 ForwardIterator
        template<
            IsForwardIterator Iter,
            IsCompareFn<std::iter_value_t<Iter>> CompareFn = std::less<>,
            IsSwapHook HookFn = std::nullptr_t
        >
        inline void bubble(
            Iter begin,
            Iter end,
            CompareFn&& comp = std::less<>{},
            bool reverse = false,
            HookFn&& hook = nullptr
        ) {
            if (begin == end) return;
            Iter limit = end;
            while (limit != begin) {
                Iter last_swap = begin;
                Iter cur = begin;
                Iter next = cur;
                ++next;
                while (next != limit) {
                    if (internal::ordered(comp, *next, *cur, reverse)) {
                        internal::swap_elems(begin, cur, next, hook);
                        last_swap = next;
                    }
                    cur = next;
                    ++next;
                }
                if (last_swap == begin) {
                    break;
                }
                limit = last_swap;
            }
        }

        /// 自底向上迭代式归并排序（100% 零递归，稳定排序 O(N log N)，PMR 辅助缓冲，支持 ForwardIterator）
        template<
            IsForwardIterator Iter,
            IsCompareFn<std::iter_value_t<Iter>> CompareFn = std::less<>
        >
        inline void merge(
            Iter begin,
            Iter end,
            CompareFn&& comp = std::less<>{},
            bool reverse = false,
            std::pmr::memory_resource* mem = std::pmr::get_default_resource()
        ) {
            const auto dist = std::distance(begin, end);
            if (dist <= 1) return;

            using ValueT = std::iter_value_t<Iter>;
            const std::size_t n = static_cast<std::size_t>(dist);

            if constexpr (IsRandomAccessIterator<Iter>) {
                std::pmr::vector<ValueT> buf(mem);
                buf.reserve(n);
                for (std::size_t width = 1; width < n; width <<= 1) {
                    for (std::size_t left = 0; left < n; left += (width << 1)) {
                        const std::size_t mid = std::min(left + width, n);
                        const std::size_t right = std::min(left + (width << 1), n);
                        if (mid >= right) continue;
                        // 已有序快路径：跳过整段归并
                        if (!internal::ordered(comp, *(begin + static_cast<std::iter_difference_t<Iter>>(mid)),
                                                     *(begin + static_cast<std::iter_difference_t<Iter>>(mid - 1)), reverse)) {
                            continue;
                        }
                        buf.clear();
                        std::size_t i = left;
                        std::size_t j = mid;
                        while (i < mid && j < right) {
                            auto& lhs = *(begin + static_cast<std::iter_difference_t<Iter>>(i));
                            auto& rhs = *(begin + static_cast<std::iter_difference_t<Iter>>(j));
                            if (internal::ordered(comp, rhs, lhs, reverse)) {
                                buf.push_back(std::move(rhs));
                                ++j;
                            } else {
                                buf.push_back(std::move(lhs));
                                ++i;
                            }
                        }
                        while (i < mid) {
                            buf.push_back(std::move(*(begin + static_cast<std::iter_difference_t<Iter>>(i++))));
                        }
                        while (j < right) {
                            buf.push_back(std::move(*(begin + static_cast<std::iter_difference_t<Iter>>(j++))));
                        }
                        for (std::size_t k = 0; k < buf.size(); ++k) {
                            *(begin + static_cast<std::iter_difference_t<Iter>>(left + k)) = std::move(buf[k]);
                        }
                    }
                }
            } else {
                // ForwardIterator 路径：一次性搬入连续 PMR 缓冲做自底向上归并再写回（避免 O(N log N) 次 std::advance）
                std::pmr::vector<ValueT> tmp(mem);
                tmp.reserve(n);
                for (Iter it = begin; it != end; ++it) {
                    tmp.push_back(std::move(*it));
                }
                merge(tmp.begin(), tmp.end(), comp, reverse, mem);
                std::size_t idx = 0;
                for (Iter it = begin; it != end; ++it, ++idx) {
                    *it = std::move(tmp[idx]);
                }
            }
        }

    } // namespace forward

    // =========================================================================
    // 2. Bidirectional Iterator 排序算法（std::list / Hive / deque / vector）
    // =========================================================================
    namespace bidirectional {

        /// 插入排序：O(N^2)，对近乎有序数据 O(N)；无 swap hook 时使用移动平移（减少 3× 写操作）
        template<
            IsBidirectionalIterator Iter,
            IsCompareFn<std::iter_value_t<Iter>> CompareFn = std::less<>,
            IsSwapHook HookFn = std::nullptr_t
        >
        inline void insertion(
            Iter begin,
            Iter end,
            CompareFn&& comp = std::less<>{},
            bool reverse = false,
            HookFn&& hook = nullptr
        ) {
            if (begin == end) return;
            Iter i = begin;
            ++i;
            for (; i != end; ++i) {
                if constexpr (std::same_as<std::remove_cvref_t<HookFn>, std::nullptr_t>) {
                    Iter prev = i;
                    --prev;
                    if (!internal::ordered(comp, *i, *prev, reverse)) {
                        continue;
                    }
                    auto key = std::move(*i);
                    Iter hole = i;
                    while (hole != begin) {
                        Iter p = hole;
                        --p;
                        if (!internal::ordered(comp, key, *p, reverse)) {
                            break;
                        }
                        *hole = std::move(*p);
                        hole = p;
                    }
                    *hole = std::move(key);
                } else {
                    Iter cur = i;
                    while (cur != begin) {
                        Iter prev = cur;
                        --prev;
                        if (!internal::ordered(comp, *cur, *prev, reverse)) {
                            break;
                        }
                        internal::swap_elems(begin, prev, cur, hook);
                        cur = prev;
                    }
                }
            }
        }

        /// 鸡尾酒排序（双向冒泡）：O(N^2)，需 BidirectionalIterator
        template<
            IsBidirectionalIterator Iter,
            IsCompareFn<std::iter_value_t<Iter>> CompareFn = std::less<>,
            IsSwapHook HookFn = std::nullptr_t
        >
        inline void cocktail(
            Iter begin,
            Iter end,
            CompareFn&& comp = std::less<>{},
            bool reverse = false,
            HookFn&& hook = nullptr
        ) {
            if (begin == end) return;
            Iter left = begin;
            Iter right = end;
            --right;
            if (left == right) return;

            while (left != right) {
                bool swapped = false;
                Iter new_right = left;
                for (Iter it = left; it != right;) {
                    Iter next = it;
                    ++next;
                    if (internal::ordered(comp, *next, *it, reverse)) {
                        internal::swap_elems(begin, it, next, hook);
                        swapped = true;
                        new_right = it;
                    }
                    it = next;
                }
                if (!swapped) break;
                right = new_right;
                if (left == right) break;

                swapped = false;
                Iter new_left = right;
                for (Iter it = right; it != left;) {
                    Iter prev = it;
                    --prev;
                    if (internal::ordered(comp, *it, *prev, reverse)) {
                        internal::swap_elems(begin, prev, it, hook);
                        swapped = true;
                        new_left = it;
                    }
                    it = prev;
                }
                if (!swapped) break;
                left = new_left;
            }
        }

        /// 地精排序：O(N^2)，需 BidirectionalIterator
        template<
            IsBidirectionalIterator Iter,
            IsCompareFn<std::iter_value_t<Iter>> CompareFn = std::less<>,
            IsSwapHook HookFn = std::nullptr_t
        >
        inline void gnome(
            Iter begin,
            Iter end,
            CompareFn&& comp = std::less<>{},
            bool reverse = false,
            HookFn&& hook = nullptr
        ) {
            if (begin == end) return;
            Iter cur = begin;
            ++cur;
            while (cur != end) {
                if (cur == begin) {
                    ++cur;
                    continue;
                }
                Iter prev = cur;
                --prev;
                if (internal::ordered(comp, *cur, *prev, reverse)) {
                    internal::swap_elems(begin, prev, cur, hook);
                    cur = prev;
                } else {
                    ++cur;
                }
            }
        }

    } // namespace bidirectional

    // =========================================================================
    // 3. Random Access Iterator 排序算法（vector / span / array / 裸指针）
    // =========================================================================
    namespace random_access {

        /// 迭代式堆排序：最坏 O(N log N)、原地 O(1) 额外空间（亦作为 Introsort 深度回退）
        template<
            IsRandomAccessIterator Iter,
            IsCompareFn<std::iter_value_t<Iter>> CompareFn = std::less<>,
            IsSwapHook HookFn = std::nullptr_t
        >
        inline void heap(
            Iter begin,
            Iter end,
            CompareFn&& comp = std::less<>{},
            bool reverse = false,
            HookFn&& hook = nullptr
        ) {
            const auto dist = end - begin;
            if (dist <= 1) return;
            const std::size_t n = static_cast<std::size_t>(dist);

            auto sift_down = [&](std::size_t root, std::size_t limit) {
                while (true) {
                    std::size_t child = (root << 1) + 1;
                    if (child >= limit) break;
                    if (child + 1 < limit &&
                        internal::ordered(comp, begin[child], begin[child + 1], reverse)) {
                        ++child;
                    }
                    if (!internal::ordered(comp, begin[root], begin[child], reverse)) {
                        break;
                    }
                    internal::swap_elems_idx(begin + root, begin + child, root, child, hook);
                    root = child;
                }
            };

            for (std::size_t start = n / 2; start-- > 0;) {
                sift_down(start, n);
            }
            for (std::size_t tail = n - 1; tail > 0; --tail) {
                internal::swap_elems_idx(begin, begin + tail, 0, tail, hook);
                sift_down(0, tail);
            }
        }

        /// 希尔排序（Ciura 增量序列）：大幅优于朴素 n/2 增量
        template<
            IsRandomAccessIterator Iter,
            IsCompareFn<std::iter_value_t<Iter>> CompareFn = std::less<>,
            IsSwapHook HookFn = std::nullptr_t
        >
        inline void shell(
            Iter begin,
            Iter end,
            CompareFn&& comp = std::less<>{},
            bool reverse = false,
            HookFn&& hook = nullptr
        ) {
            const auto dist = end - begin;
            if (dist <= 1) return;
            const std::size_t n = static_cast<std::size_t>(dist);

            // Ciura 经典最优经验序列 + 2.25x 外推
            static constexpr std::size_t kBaseGaps[] = {
                1, 4, 10, 23, 57, 132, 301, 701, 1750, 3937, 8858,
                19930, 44842, 100894, 227011, 510774, 1149241, 2585792
            };
            std::size_t gap_idx = 0;
            while (gap_idx + 1 < std::size(kBaseGaps) && kBaseGaps[gap_idx + 1] < n) {
                ++gap_idx;
            }

            for (std::size_t k = gap_idx + 1; k-- > 0;) {
                const std::size_t gap = kBaseGaps[k];
                for (std::size_t i = gap; i < n; ++i) {
                    if constexpr (std::same_as<std::remove_cvref_t<HookFn>, std::nullptr_t>) {
                        if (!internal::ordered(comp, begin[i], begin[i - gap], reverse)) {
                            continue;
                        }
                        auto key = std::move(begin[i]);
                        std::size_t j = i;
                        while (j >= gap && internal::ordered(comp, key, begin[j - gap], reverse)) {
                            begin[j] = std::move(begin[j - gap]);
                            j -= gap;
                        }
                        begin[j] = std::move(key);
                    } else {
                        for (std::size_t j = i; j >= gap && internal::ordered(comp, begin[j], begin[j - gap], reverse); j -= gap) {
                            internal::swap_elems_idx(begin + (j - gap), begin + j, j - gap, j, hook);
                        }
                    }
                }
            }
        }

        /// 梳排序（1.3 收缩因子）
        template<
            IsRandomAccessIterator Iter,
            IsCompareFn<std::iter_value_t<Iter>> CompareFn = std::less<>,
            IsSwapHook HookFn = std::nullptr_t
        >
        inline void comb(
            Iter begin,
            Iter end,
            CompareFn&& comp = std::less<>{},
            bool reverse = false,
            HookFn&& hook = nullptr
        ) {
            const auto dist = end - begin;
            if (dist <= 1) return;
            const std::size_t n = static_cast<std::size_t>(dist);

            std::size_t gap = n;
            bool swapped = true;
            while (gap > 1 || swapped) {
                gap = (gap * 10) / 13;
                if (gap < 1) gap = 1;
                swapped = false;
                for (std::size_t i = 0; i + gap < n; ++i) {
                    if (internal::ordered(comp, begin[i + gap], begin[i], reverse)) {
                        internal::swap_elems_idx(begin + i, begin + (i + gap), i, i + gap, hook);
                        swapped = true;
                    }
                }
            }
        }

        /// 奇偶排序
        template<
            IsRandomAccessIterator Iter,
            IsCompareFn<std::iter_value_t<Iter>> CompareFn = std::less<>,
            IsSwapHook HookFn = std::nullptr_t
        >
        inline void odd_even(
            Iter begin,
            Iter end,
            CompareFn&& comp = std::less<>{},
            bool reverse = false,
            HookFn&& hook = nullptr
        ) {
            const auto dist = end - begin;
            if (dist <= 1) return;
            const std::size_t n = static_cast<std::size_t>(dist);

            bool sorted = false;
            while (!sorted) {
                sorted = true;
                for (std::size_t i = 1; i + 1 < n; i += 2) {
                    if (internal::ordered(comp, begin[i + 1], begin[i], reverse)) {
                        internal::swap_elems_idx(begin + i, begin + (i + 1), i, i + 1, hook);
                        sorted = false;
                    }
                }
                for (std::size_t i = 0; i + 1 < n; i += 2) {
                    if (internal::ordered(comp, begin[i + 1], begin[i], reverse)) {
                        internal::swap_elems_idx(begin + i, begin + (i + 1), i, i + 1, hook);
                        sorted = false;
                    }
                }
            }
        }

        // ==================== 快速排序分区策略 ====================

        struct PartitionLomuto {
            template<IsRandomAccessIterator Iter, class CompareFn, class HookFn>
            static inline std::pair<std::size_t, std::size_t> partition(
                Iter base,
                std::size_t low,
                std::size_t high,
                CompareFn& comp,
                bool reverse,
                HookFn& hook
            ) {
                std::size_t i = low;
                for (std::size_t j = low; j < high; ++j) {
                    if (internal::ordered(comp, base[j], base[high], reverse)) {
                        if (i != j) {
                            internal::swap_elems_idx(base + i, base + j, i, j, hook);
                        }
                        ++i;
                    }
                }
                if (i != high) {
                    internal::swap_elems_idx(base + i, base + high, i, high, hook);
                }
                return { (i > low ? i - 1 : low), (i < high ? i + 1 : high) };
            }
        };

        struct PartitionHoare {
            template<IsRandomAccessIterator Iter, class CompareFn, class HookFn>
            static inline std::pair<std::size_t, std::size_t> partition(
                Iter base,
                std::size_t low,
                std::size_t high,
                CompareFn& comp,
                bool reverse,
                HookFn& hook
            ) {
                std::size_t pivot_idx = low + ((high - low) >> 1);
                std::size_t i = low;
                std::size_t j = high;
                while (true) {
                    while (internal::ordered(comp, base[i], base[pivot_idx], reverse)) {
                        ++i;
                    }
                    while (internal::ordered(comp, base[pivot_idx], base[j], reverse)) {
                        --j;
                    }
                    if (i >= j) {
                        return { j, j + 1 };
                    }
                    internal::swap_elems_idx(base + i, base + j, i, j, hook);
                    if (pivot_idx == i) {
                        pivot_idx = j;
                    } else if (pivot_idx == j) {
                        pivot_idx = i;
                    }
                    ++i;
                    --j;
                }
            }
        };

        struct PartitionMedianThree {
            template<IsRandomAccessIterator Iter, class CompareFn, class HookFn>
            static inline std::pair<std::size_t, std::size_t> partition(
                Iter base,
                std::size_t low,
                std::size_t high,
                CompareFn& comp,
                bool reverse,
                HookFn& hook
            ) {
                const std::size_t mid = low + ((high - low) >> 1);
                if (internal::ordered(comp, base[mid], base[low], reverse)) {
                    internal::swap_elems_idx(base + low, base + mid, low, mid, hook);
                }
                if (internal::ordered(comp, base[high], base[low], reverse)) {
                    internal::swap_elems_idx(base + low, base + high, low, high, hook);
                }
                if (internal::ordered(comp, base[high], base[mid], reverse)) {
                    internal::swap_elems_idx(base + mid, base + high, mid, high, hook);
                }
                return PartitionHoare::partition(base, low, high, comp, reverse, hook);
            }
        };

        /// 迭代式内省快排（100% 零递归、零堆分配定长栈、小区间切插入排序、深度超限回退堆排序保证最坏 O(N log N)）
        template<
            class PartitionMethod = PartitionMedianThree,
            IsRandomAccessIterator Iter,
            IsCompareFn<std::iter_value_t<Iter>> CompareFn = std::less<>,
            IsSwapHook HookFn = std::nullptr_t
        >
        inline void quick(
            Iter begin,
            Iter end,
            CompareFn&& comp = std::less<>{},
            bool reverse = false,
            HookFn&& hook = nullptr
        ) {
            const auto dist = end - begin;
            if (dist <= 1) return;
            const std::size_t n = static_cast<std::size_t>(dist);

            struct Frame {
                std::size_t low;
                std::size_t high;
                std::size_t depth_limit;
            };

            // 每次先压较大子区间，严格保证栈深 <= log2(N) <= 64，零堆分配！
            std::array<Frame, 128> stack {};
            std::size_t sp = 0;
            const std::size_t max_depth = 2 * static_cast<std::size_t>(std::bit_width(n));
            stack[sp++] = Frame { 0, n - 1, max_depth };

            while (sp > 0) {
                const Frame f = stack[--sp];
                if (f.low >= f.high) continue;

                const std::size_t len = f.high - f.low + 1;
                if (len <= algo_quick_insertion_threshold) {
                    bidirectional::insertion(begin + f.low, begin + f.high + 1, comp, reverse, hook);
                    continue;
                }
                if (f.depth_limit == 0) {
                    heap(begin + f.low, begin + f.high + 1, comp, reverse, hook);
                    continue;
                }

                const auto [left_end, right_begin] =
                    PartitionMethod::partition(begin, f.low, f.high, comp, reverse, hook);

                const bool has_left = (left_end > f.low && left_end <= f.high);
                const bool has_right = (right_begin < f.high && right_begin >= f.low);
                const std::size_t left_len = has_left ? (left_end - f.low) : 0;
                const std::size_t right_len = has_right ? (f.high - right_begin) : 0;

                // 先压较大区间，后压较小区间（栈顶优先处理较小区间）
                if (left_len >= right_len) {
                    if (has_left)  stack[sp++] = Frame { f.low, left_end, f.depth_limit - 1 };
                    if (has_right) stack[sp++] = Frame { right_begin, f.high, f.depth_limit - 1 };
                } else {
                    if (has_right) stack[sp++] = Frame { right_begin, f.high, f.depth_limit - 1 };
                    if (has_left)  stack[sp++] = Frame { f.low, left_end, f.depth_limit - 1 };
                }
            }
        }

    } // namespace random_access

    // 顶层便捷导出（既可按迭代器类别显式调用，也可直接在 alib0::algo::sort:: 下调用）
    using forward::selection;
    using forward::bubble;
    using forward::merge;
    using bidirectional::insertion;
    using bidirectional::cocktail;
    using bidirectional::gnome;
    using random_access::heap;
    using random_access::shell;
    using random_access::comb;
    using random_access::odd_even;
    using random_access::PartitionLomuto;
    using random_access::PartitionHoare;
    using random_access::PartitionMedianThree;
    using random_access::quick;

} // namespace alib0::algo::sort

#pragma once

#include <concepts>
#include <cstddef>
#include <functional>
#include <iterator>
#include <limits>
#include <type_traits>
#include <utility>

namespace alib0::algo {

    /// 未找到匹配项时的哨兵索引（登记于 REGISTRY.md）
    inline constexpr std::size_t algo_search_npos = std::numeric_limits<std::size_t>::max();

    /// 快速排序切换至插入排序的小区间阈值（登记于 REGISTRY.md）
    inline constexpr std::size_t algo_quick_insertion_threshold = 16;

    // ==================== 迭代器分类 Concepts ====================

    template<class T>
    concept IsForwardIterator = std::forward_iterator<T>;

    template<class T>
    concept IsBidirectionalIterator = std::bidirectional_iterator<T>;

    template<class T>
    concept IsRandomAccessIterator = std::random_access_iterator<T>;

    template<class T>
    concept IsContiguousIterator = std::contiguous_iterator<T>;

    /// 比较器概念：要求 `comp(a, b) -> bool`
    template<class Fn, class Elem>
    concept IsCompareFn = requires(Fn&& fn, const Elem& a, const Elem& b) {
        { std::forward<Fn>(fn)(a, b) } -> std::convertible_to<bool>;
    };

    /// 交换观测回调概念（nullptr_t 表示零开销禁用；否则为 `hook(std::size_t, std::size_t)`）
    template<class Fn>
    concept IsSwapHook =
        std::same_as<std::remove_cvref_t<Fn>, std::nullptr_t> ||
        requires(Fn&& fn, std::size_t i, std::size_t j) {
            std::forward<Fn>(fn)(i, j);
        };

    /// 双迭代器元素可比性概念（支持 `==` 与 `!=`）
    template<class It1, class It2>
    concept IsComparableIterators = requires(const It1& a, const It2& b) {
        { (*a) == (*b) } -> std::convertible_to<bool>;
        { (*a) != (*b) } -> std::convertible_to<bool>;
    };

    namespace internal {

        template<class CompareFn>
        [[nodiscard]] inline constexpr bool ordered(
            CompareFn& comp,
            const auto& a,
            const auto& b,
            bool reverse
        ) {
            return reverse ? static_cast<bool>(comp(b, a)) : static_cast<bool>(comp(a, b));
        }

        template<class Iter, class HookFn>
        inline void swap_elems(Iter base, Iter a, Iter b, HookFn& hook) {
            std::iter_swap(a, b);
            if constexpr (!std::same_as<std::remove_cvref_t<HookFn>, std::nullptr_t>) {
                hook(
                    static_cast<std::size_t>(std::distance(base, a)),
                    static_cast<std::size_t>(std::distance(base, b))
                );
            } else {
                (void)base;
            }
        }

        template<class Iter, class HookFn>
        inline void swap_elems_idx(Iter a, Iter b, std::size_t ia, std::size_t ib, HookFn& hook) {
            std::iter_swap(a, b);
            if constexpr (!std::same_as<std::remove_cvref_t<HookFn>, std::nullptr_t>) {
                hook(ia, ib);
            } else {
                (void)ia;
                (void)ib;
            }
        }

    } // namespace internal

} // namespace alib0::algo

#pragma once

#include <concepts>
#include <tuple>
#include <type_traits>
#include <utility>

namespace alib0::ecs {

    /// 轻量级稳定组件引用（基于 Hive 地址永不失效特性，仅 1 个裸指针，零双重间接寻址）
    template<class T>
    struct ComponentRef {
        T* ptr { nullptr };

        constexpr ComponentRef() noexcept = default;
        constexpr explicit ComponentRef(T* p) noexcept : ptr(p) {}

        [[nodiscard]] constexpr bool valid() const noexcept { return ptr != nullptr; }
        [[nodiscard]] constexpr explicit operator bool() const noexcept { return ptr != nullptr; }

        [[nodiscard]] constexpr T* get() const noexcept { return ptr; }
        [[nodiscard]] constexpr T* operator->() const noexcept { return ptr; }
        [[nodiscard]] constexpr T& operator*() const noexcept { return *ptr; }
        [[nodiscard]] constexpr operator T&() const noexcept { return *ptr; }

        [[nodiscard]] constexpr bool operator==(const ComponentRef&) const noexcept = default;
    };

    template<class T>
    using ref_t = ComponentRef<T>;

    /// 从组件引用 tuple 中按底层组件类型直接提取 T&（兼容 alib5::ecs::get<T>(tup)）
    template<class T, class... Ts>
    [[nodiscard]] constexpr T& get(std::tuple<ref_t<Ts>...>& tup) noexcept {
        return *std::get<ref_t<T>>(tup);
    }

    template<class T, class... Ts>
    [[nodiscard]] constexpr T& get(std::tuple<ref_t<Ts>...>&& tup) noexcept {
        return *std::get<ref_t<T>>(tup);
    }

    template<class T, class... Ts>
    [[nodiscard]] constexpr const T& get(const std::tuple<ref_t<Ts>...>& tup) noexcept {
        return *std::get<ref_t<T>>(tup);
    }

    /// 组件依赖栈与编译期循环依赖检测（使用 C++26 折叠表达式替代递归模板实例化）
    template<class... Ts>
    struct ComponentStack {
        template<class T>
        using add_t = ComponentStack<T, Ts...>;

        using deptup_t = std::tuple<ref_t<Ts>...>;

        /// 检测类型 T 在依赖栈中是否已出现超过 1 次（出现即构成循环依赖）
        template<class T>
        [[nodiscard]] static consteval bool check_cycle() noexcept {
            return ((std::same_as<T, Ts> ? 1 : 0) + ...) > 1;
        }

        /// 检测类型 T 是否已在当前依赖栈中出现
        template<class T>
        [[nodiscard]] static consteval bool contains() noexcept {
            return (std::same_as<T, Ts> || ...);
        }
    };

} // namespace alib0::ecs

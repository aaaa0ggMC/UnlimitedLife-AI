#pragma once

#include <compare>
#include <cstddef>
#include <format>
#include <functional>
#include <memory_resource>
#include <string>
#include <string_view>

namespace alib0 {

    class StringPool;

    /// 编译期/驻留期地址稳定的字符串视图。
    /// 仅允许从以下来源构造：
    ///   1. 编译期字符串字面量（consteval 校验，拒绝运行时栈数组）
    ///   2. alib0::StringPool::intern() / ave0::Context::intern()
    ///   3. 显式调用 stable_string_view::from_static_unchecked(...)
    /// 显式禁用 std::string / std::pmr::string / std::string_view / const char* 隐式构造。
    class stable_string_view {
    public:
        constexpr stable_string_view() noexcept = default;
        constexpr stable_string_view(const stable_string_view&) noexcept = default;
        constexpr stable_string_view& operator=(const stable_string_view&) noexcept = default;

        /// 仅接受编译期字符串字面量（N 包含结尾 '\0'）
        template<std::size_t N>
        consteval stable_string_view(const char (&lit)[N]) noexcept
            : m_view(lit, N > 0 ? N - 1 : 0) {}

        // 显式拒绝可能重分配或悬空的字符串类型（C++26 带原因的 = delete）
        stable_string_view(const std::string&) = delete(
            "std::string may reallocate or expire; pass a string literal or intern via alib0::StringPool / ave0::Context::intern()"
        );
        stable_string_view(std::string&&) = delete(
            "temporary std::string expires immediately; pass a string literal or intern via alib0::StringPool / ave0::Context::intern()"
        );
        stable_string_view(const std::pmr::string&) = delete(
            "std::pmr::string may reallocate or expire; intern via alib0::StringPool / ave0::Context::intern()"
        );
        stable_string_view(std::string_view) = delete(
            "std::string_view does not guarantee pointer stability; pass a string literal or intern via alib0::StringPool / ave0::Context::intern()"
        );
        template<class T>
            requires (std::same_as<std::remove_cvref_t<T>, const char*> || std::same_as<std::remove_cvref_t<T>, char*>)
        stable_string_view(T&&) = delete(
            "raw char*/const char* does not guarantee static lifetime; pass a string literal, StringPool::intern(), or stable_string_view::from_static_unchecked()"
        );
        stable_string_view(std::nullptr_t) = delete(
            "nullptr is not a valid stable_string_view"
        );

        /// 逃生舱：调用方自行保证 sv 指向静态存储期或长于使用方生命周期的内存
        [[nodiscard]] static constexpr stable_string_view from_static_unchecked(std::string_view sv) noexcept {
            return stable_string_view(TrustedTag {}, sv);
        }

        [[nodiscard]] constexpr std::string_view view() const noexcept { return m_view; }
        [[nodiscard]] constexpr operator std::string_view() const noexcept { return m_view; }

        [[nodiscard]] constexpr const char* data() const noexcept { return m_view.data(); }
        [[nodiscard]] constexpr std::size_t size() const noexcept { return m_view.size(); }
        [[nodiscard]] constexpr bool empty() const noexcept { return m_view.empty(); }
        [[nodiscard]] constexpr const char* begin() const noexcept { return m_view.data(); }
        [[nodiscard]] constexpr const char* end() const noexcept { return m_view.data() + m_view.size(); }

        [[nodiscard]] friend constexpr bool operator==(stable_string_view a, stable_string_view b) noexcept {
            return a.m_view == b.m_view;
        }
        template<class S>
            requires (!std::same_as<std::remove_cvref_t<S>, stable_string_view>
                   && std::convertible_to<const S&, std::string_view>)
        [[nodiscard]] friend constexpr bool operator==(stable_string_view a, const S& b) noexcept {
            return a.m_view == std::string_view(b);
        }
        [[nodiscard]] friend constexpr auto operator<=>(stable_string_view a, stable_string_view b) noexcept {
            return a.m_view <=> b.m_view;
        }

    private:
        friend class StringPool;

        struct TrustedTag {};
        constexpr stable_string_view(TrustedTag, std::string_view sv) noexcept : m_view(sv) {}

        std::string_view m_view {};
    };

} // namespace alib0

template<>
struct std::hash<alib0::stable_string_view> {
    [[nodiscard]] std::size_t operator()(alib0::stable_string_view s) const noexcept {
        return std::hash<std::string_view>{}(s.view());
    }
};

template<>
struct std::formatter<alib0::stable_string_view> : std::formatter<std::string_view> {
    auto format(alib0::stable_string_view s, std::format_context& ctx) const {
        return std::formatter<std::string_view>::format(s.view(), ctx);
    }
};

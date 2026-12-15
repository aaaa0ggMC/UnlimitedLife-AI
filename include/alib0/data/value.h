#pragma once

#include <alib0/error.h>
#include <alib0/reflect.h>

#include <charconv>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <format>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace alib0 {

    /// Data 模块错误码（以 ErrorXX 命名便于补全）
    enum class ErrorData : std::int64_t {
        Ok = 0,
        TypeMismatch = 5001,
        KeyNotFound = 5002,
        IndexOutOfRange = 5003,
        InvalidPath = 5004,
        ConversionFailed = 5005,
        ImplicitCastForbidden = 5006,
        ParseError = 5007,
        DumpError = 5008
    };

    /// 标量值比较时的浮点容差
    constexpr double data_value_compare_epsilon = 1e-12;

    /// 类字符串概念（可转换为 std::string_view 且非 nullptr_t）
    template<class T>
    concept IsDataStringLike =
        std::convertible_to<T, std::string_view> &&
        !std::same_as<std::remove_cvref_t<T>, std::nullptr_t>;

    /// 合法标量值概念（整型 / 浮点 / bool / 类字符串）
    template<class T>
    concept IsDataValue =
        std::integral<std::remove_cvref_t<T>> ||
        std::floating_point<std::remove_cvref_t<T>> ||
        std::same_as<std::remove_cvref_t<T>, bool> ||
        IsDataStringLike<T>;

    /// 标量值具体类型标签
    enum class ValueKind : std::uint8_t {
        String = 0,
        Int = 1,
        Float = 2,
        Bool = 3
    };

    [[nodiscard]] inline constexpr std::string_view value_kind_name(ValueKind k) noexcept {
        return enum_name(k);
    }

    /// 标量与节点比较策略（模糊度逐级放宽）
    enum class CompareStrategy : std::uint8_t {
        Strict = 0,     ///< 严格要求同类型且值相等
        BoolStrict = 1, ///< 允许 Int/Float 跨类型比较；Bool 仅匹配 0/1
        Lesser = 2,     ///< 允许类 C/C++ 隐式布尔转换
        Fuzzy = 3       ///< 允许字符串与数值间的跨类型等值比较
    };

    namespace internal {

        [[nodiscard]] std::optional<std::int64_t> parse_i64_exact(std::string_view sv) noexcept;
        [[nodiscard]] std::optional<double> parse_f64_exact(std::string_view sv) noexcept;
        [[nodiscard]] std::optional<bool> parse_bool_exact(std::string_view sv) noexcept;
        void format_scalar_to(std::pmr::string& out, std::int64_t v);
        void format_scalar_to(std::pmr::string& out, double v);
        void format_scalar_to(std::pmr::string& out, bool v);
        [[nodiscard]] bool compare_values_impl(
            ValueKind lk, std::string_view ls, std::int64_t li, double lf, bool lb,
            ValueKind rk, std::string_view rs, std::int64_t ri, double rf, bool rb,
            CompareStrategy strategy
        ) noexcept;

    } // namespace internal

    /// 动态标量值（带惰性字符串缓存，支持零拷贝 string_view；多线程 const 访问需外部加锁）
    struct CacheValue {
        using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

        inline explicit CacheValue(std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
            : m_str(mr) {}

        inline CacheValue(const allocator_type& alloc) noexcept
            : CacheValue(alloc.resource()) {}

        template<IsDataStringLike S>
            requires (!std::same_as<std::remove_cvref_t<S>, CacheValue>)
        inline CacheValue(S&& s, std::pmr::memory_resource* mr = std::pmr::get_default_resource())
            : m_str(std::string_view(s), mr)
            , m_kind(ValueKind::String)
            , m_dirty(false) {}

        template<class T>
            requires (IsDataValue<T> && !IsDataStringLike<T> && !std::same_as<std::remove_cvref_t<T>, CacheValue>)
        inline CacheValue(T val, std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
            : m_str(mr) {
            assign_scalar(val);
        }

        inline CacheValue(const CacheValue& other)
            : m_str(other.m_str)
            , m_kind(other.m_kind)
            , m_dirty(other.m_dirty)
            , m_num(other.m_num) {}

        inline CacheValue(const CacheValue& other, std::pmr::memory_resource* mr)
            : m_str(other.m_str, mr)
            , m_kind(other.m_kind)
            , m_dirty(other.m_dirty)
            , m_num(other.m_num) {}

        inline CacheValue(const CacheValue& other, const allocator_type& alloc)
            : CacheValue(other, alloc.resource()) {}

        inline CacheValue(CacheValue&& other) noexcept
            : m_str(std::move(other.m_str))
            , m_kind(other.m_kind)
            , m_dirty(other.m_dirty)
            , m_num(other.m_num) {
            other.m_kind = ValueKind::String;
            other.m_dirty = false;
            other.m_num.i64 = 0;
        }

        inline CacheValue(CacheValue&& other, std::pmr::memory_resource* mr)
            : m_str(std::move(other.m_str), mr)
            , m_kind(other.m_kind)
            , m_dirty(other.m_dirty)
            , m_num(other.m_num) {
            other.m_kind = ValueKind::String;
            other.m_dirty = false;
            other.m_num.i64 = 0;
        }

        inline CacheValue(CacheValue&& other, const allocator_type& alloc)
            : CacheValue(std::move(other), alloc.resource()) {}

        inline CacheValue& operator=(const CacheValue& other) {
            if (this == &other) {
                return *this;
            }
            m_str = other.m_str;
            m_kind = other.m_kind;
            m_dirty = other.m_dirty;
            m_num = other.m_num;
            return *this;
        }

        inline CacheValue& operator=(CacheValue&& other) noexcept {
            if (this == &other) {
                return *this;
            }
            m_str = std::move(other.m_str);
            m_kind = other.m_kind;
            m_dirty = other.m_dirty;
            m_num = other.m_num;
            other.m_kind = ValueKind::String;
            other.m_dirty = false;
            other.m_num.i64 = 0;
            return *this;
        }

        template<IsDataStringLike S>
            requires (!std::same_as<std::remove_cvref_t<S>, CacheValue>)
        inline CacheValue& operator=(S&& s) {
            m_str.assign(std::string_view(s));
            m_kind = ValueKind::String;
            m_dirty = false;
            m_num.i64 = 0;
            return *this;
        }

        template<class T>
            requires (IsDataValue<T> && !IsDataStringLike<T> && !std::same_as<std::remove_cvref_t<T>, CacheValue>)
        inline CacheValue& operator=(T val) noexcept {
            assign_scalar(val);
            return *this;
        }

        [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept {
            return m_str.get_allocator().resource();
        }

        [[nodiscard]] inline ValueKind kind() const noexcept { return m_kind; }
        [[nodiscard]] inline bool is_string() const noexcept { return m_kind == ValueKind::String; }
        [[nodiscard]] inline bool is_int() const noexcept { return m_kind == ValueKind::Int; }
        [[nodiscard]] inline bool is_float() const noexcept { return m_kind == ValueKind::Float; }
        [[nodiscard]] inline bool is_bool() const noexcept { return m_kind == ValueKind::Bool; }

        [[nodiscard]] inline std::int64_t raw_int() const noexcept { return m_num.i64; }
        [[nodiscard]] inline double raw_float() const noexcept { return m_num.f64; }
        [[nodiscard]] inline bool raw_bool() const noexcept { return m_num.b; }

        /// 同步内部标量到字符串缓存并返回 string_view
        [[nodiscard]] std::string_view as_string_view() const {
            if (m_dirty) {
                sync_to_string();
            }
            return std::string_view(m_str);
        }

        /// 安全类型转换（失败返回 nullopt）
        template<class T>
        [[nodiscard]] inline std::optional<T> try_to() const {
            using U = std::remove_cvref_t<T>;
            if constexpr (std::same_as<U, std::string_view>) {
                return as_string_view();
            } else if constexpr (std::same_as<U, std::string>) {
                const auto sv = as_string_view();
                return std::string(sv.data(), sv.size());
            } else if constexpr (std::same_as<U, std::pmr::string>) {
                return std::pmr::string(as_string_view(), get_allocator());
            } else if constexpr (std::same_as<U, bool>) {
                switch (m_kind) {
                case ValueKind::Bool:   return m_num.b;
                case ValueKind::Int:    return m_num.i64 != 0;
                case ValueKind::Float:  return std::abs(m_num.f64) > data_value_compare_epsilon;
                case ValueKind::String: return internal::parse_bool_exact(m_str);
                }
            } else if constexpr (std::integral<U>) {
                switch (m_kind) {
                case ValueKind::Int:    return static_cast<U>(m_num.i64);
                case ValueKind::Float:  return static_cast<U>(m_num.f64);
                case ValueKind::Bool:   return static_cast<U>(m_num.b ? 1 : 0);
                case ValueKind::String: {
                    if (auto v = internal::parse_i64_exact(m_str)) {
                        return static_cast<U>(*v);
                    }
                    return std::nullopt;
                }
                }
            } else if constexpr (std::floating_point<U>) {
                switch (m_kind) {
                case ValueKind::Float:  return static_cast<U>(m_num.f64);
                case ValueKind::Int:    return static_cast<U>(m_num.i64);
                case ValueKind::Bool:   return static_cast<U>(m_num.b ? 1.0 : 0.0);
                case ValueKind::String: {
                    if (auto v = internal::parse_f64_exact(m_str)) {
                        return static_cast<U>(*v);
                    }
                    return std::nullopt;
                }
                }
            } else {
                static_assert(!sizeof(U), "Unsupported target type for CacheValue::try_to<T>");
            }
            return std::nullopt;
        }

        /// 转换（失败经 Reporter 上报 ErrorData::ConversionFailed 并返回默认构造值）
        template<class T>
        [[nodiscard]] inline T to(Reporter rep = Reporter()) const {
            if (auto v = try_to<T>()) {
                return std::move(*v);
            }
            rep.report(
                ErrorData::ConversionFailed,
                "Failed to convert CacheValue({}) '{}' to target type '{}'",
                value_kind_name(m_kind),
                as_string_view(),
                reflect_type_name<T>()
            );
            return T{};
        }

        [[nodiscard]] inline bool equals(
            const CacheValue& other,
            CompareStrategy strategy = CompareStrategy::Strict
        ) const {
            const std::string_view ls = (m_kind == ValueKind::String) ? std::string_view(m_str) : std::string_view{};
            const std::string_view rs = (other.m_kind == ValueKind::String) ? std::string_view(other.m_str) : std::string_view{};
            return internal::compare_values_impl(
                m_kind, ls, m_num.i64, m_num.f64, m_num.b,
                other.m_kind, rs, other.m_num.i64, other.m_num.f64, other.m_num.b,
                strategy
            );
        }

        [[nodiscard]] inline bool operator==(const CacheValue& other) const {
            return equals(other, CompareStrategy::Strict);
        }

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            return std::move(ctx) << as_string_view();
        }

    private:
        union ScalarUnion {
            std::int64_t i64 = 0;
            double f64;
            bool b;
        };

        template<class T>
        inline void assign_scalar(T val) noexcept {
            using U = std::remove_cvref_t<T>;
            if constexpr (std::same_as<U, bool>) {
                m_kind = ValueKind::Bool;
                m_num.b = val;
            } else if constexpr (std::integral<U>) {
                m_kind = ValueKind::Int;
                m_num.i64 = static_cast<std::int64_t>(val);
            } else {
                m_kind = ValueKind::Float;
                m_num.f64 = static_cast<double>(val);
            }
            m_dirty = true;
        }

        void sync_to_string() const;

        mutable std::pmr::string m_str;
        ValueKind m_kind = ValueKind::String;
        mutable bool m_dirty = false;
        ScalarUnion m_num {};
    };

    /// const 线程安全标量值（无 mutable 缓存状态，适合多线程只读共享）
    struct ConstableValue {
        using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

        inline explicit ConstableValue(std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
            : m_mr(mr), m_storage(std::in_place_type<std::pmr::string>, mr) {}

        inline ConstableValue(const allocator_type& alloc) noexcept
            : ConstableValue(alloc.resource()) {}

        template<IsDataStringLike S>
            requires (!std::same_as<std::remove_cvref_t<S>, ConstableValue>)
        inline ConstableValue(S&& s, std::pmr::memory_resource* mr = std::pmr::get_default_resource())
            : m_mr(mr)
            , m_storage(std::in_place_type<std::pmr::string>, std::string_view(s), mr) {}

        template<class T>
            requires (IsDataValue<T> && !IsDataStringLike<T> && !std::same_as<std::remove_cvref_t<T>, ConstableValue>)
        inline ConstableValue(T val, std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
            : m_mr(mr) {
            assign_scalar(val);
        }

        inline ConstableValue(const ConstableValue& other)
            : m_mr(other.m_mr), m_storage(clone_storage(other.m_storage, other.m_mr)) {}

        inline ConstableValue(const ConstableValue& other, std::pmr::memory_resource* mr)
            : m_mr(mr), m_storage(clone_storage(other.m_storage, mr)) {}

        inline ConstableValue(const ConstableValue& other, const allocator_type& alloc)
            : ConstableValue(other, alloc.resource()) {}

        inline ConstableValue(ConstableValue&& other) noexcept
            : m_mr(other.m_mr), m_storage(std::move(other.m_storage)) {}

        inline ConstableValue(ConstableValue&& other, std::pmr::memory_resource* mr)
            : m_mr(mr)
            , m_storage(
                (other.m_mr == mr)
                    ? std::move(other.m_storage)
                    : clone_storage(other.m_storage, mr)
            ) {}

        inline ConstableValue(ConstableValue&& other, const allocator_type& alloc)
            : ConstableValue(std::move(other), alloc.resource()) {}

        inline ConstableValue& operator=(const ConstableValue& other) {
            if (this == &other) {
                return *this;
            }
            m_storage = clone_storage(other.m_storage, m_mr);
            return *this;
        }

        inline ConstableValue& operator=(ConstableValue&& other) noexcept {
            if (this == &other) {
                return *this;
            }
            if (m_mr == other.m_mr) {
                m_storage = std::move(other.m_storage);
            } else {
                m_storage = clone_storage(other.m_storage, m_mr);
            }
            return *this;
        }

        template<IsDataStringLike S>
            requires (!std::same_as<std::remove_cvref_t<S>, ConstableValue>)
        inline ConstableValue& operator=(S&& s) {
            m_storage.emplace<std::pmr::string>(std::string_view(s), m_mr);
            return *this;
        }

        template<class T>
            requires (IsDataValue<T> && !IsDataStringLike<T> && !std::same_as<std::remove_cvref_t<T>, ConstableValue>)
        inline ConstableValue& operator=(T val) noexcept {
            assign_scalar(val);
            return *this;
        }

        [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept { return m_mr; }
        [[nodiscard]] inline ValueKind kind() const noexcept {
            return static_cast<ValueKind>(m_storage.index());
        }
        [[nodiscard]] inline bool is_string() const noexcept { return kind() == ValueKind::String; }
        [[nodiscard]] inline bool is_int() const noexcept { return kind() == ValueKind::Int; }
        [[nodiscard]] inline bool is_float() const noexcept { return kind() == ValueKind::Float; }
        [[nodiscard]] inline bool is_bool() const noexcept { return kind() == ValueKind::Bool; }

        [[nodiscard]] std::pmr::string to_pmr_string(std::pmr::memory_resource* mr = nullptr) const;

        template<class T>
        [[nodiscard]] inline std::optional<T> try_to() const {
            using U = std::remove_cvref_t<T>;
            if constexpr (std::same_as<U, std::string_view>) {
                if (const auto* s = std::get_if<std::pmr::string>(&m_storage)) {
                    return std::string_view(*s);
                }
                return std::nullopt;
            } else if constexpr (std::same_as<U, std::pmr::string>) {
                return to_pmr_string(m_mr);
            } else if constexpr (std::same_as<U, std::string>) {
                const auto s = to_pmr_string(m_mr);
                return std::string(s.data(), s.size());
            } else if constexpr (std::same_as<U, bool>) {
                switch (kind()) {
                case ValueKind::Bool:   return std::get<bool>(m_storage);
                case ValueKind::Int:    return std::get<std::int64_t>(m_storage) != 0;
                case ValueKind::Float:  return std::abs(std::get<double>(m_storage)) > data_value_compare_epsilon;
                case ValueKind::String: return internal::parse_bool_exact(std::get<std::pmr::string>(m_storage));
                }
            } else if constexpr (std::integral<U>) {
                switch (kind()) {
                case ValueKind::Int:    return static_cast<U>(std::get<std::int64_t>(m_storage));
                case ValueKind::Float:  return static_cast<U>(std::get<double>(m_storage));
                case ValueKind::Bool:   return static_cast<U>(std::get<bool>(m_storage) ? 1 : 0);
                case ValueKind::String: {
                    if (auto v = internal::parse_i64_exact(std::get<std::pmr::string>(m_storage))) {
                        return static_cast<U>(*v);
                    }
                    return std::nullopt;
                }
                }
            } else if constexpr (std::floating_point<U>) {
                switch (kind()) {
                case ValueKind::Float:  return static_cast<U>(std::get<double>(m_storage));
                case ValueKind::Int:    return static_cast<U>(std::get<std::int64_t>(m_storage));
                case ValueKind::Bool:   return static_cast<U>(std::get<bool>(m_storage) ? 1.0 : 0.0);
                case ValueKind::String: {
                    if (auto v = internal::parse_f64_exact(std::get<std::pmr::string>(m_storage))) {
                        return static_cast<U>(*v);
                    }
                    return std::nullopt;
                }
                }
            } else {
                static_assert(!sizeof(U), "Unsupported target type for ConstableValue::try_to<T>");
            }
            return std::nullopt;
        }

        template<class T>
        [[nodiscard]] inline T to(Reporter rep = Reporter()) const {
            if (auto v = try_to<T>()) {
                return std::move(*v);
            }
            rep.report(
                ErrorData::ConversionFailed,
                "Failed to convert ConstableValue({}) to target type '{}'",
                value_kind_name(kind()),
                reflect_type_name<T>()
            );
            return T{};
        }

        [[nodiscard]] inline bool equals(
            const ConstableValue& other,
            CompareStrategy strategy = CompareStrategy::Strict
        ) const {
            const auto lk = kind();
            const auto rk = other.kind();
            const std::string_view ls = (lk == ValueKind::String) ? std::string_view(std::get<std::pmr::string>(m_storage)) : std::string_view{};
            const std::string_view rs = (rk == ValueKind::String) ? std::string_view(std::get<std::pmr::string>(other.m_storage)) : std::string_view{};
            const std::int64_t li = (lk == ValueKind::Int) ? std::get<std::int64_t>(m_storage) : 0;
            const std::int64_t ri = (rk == ValueKind::Int) ? std::get<std::int64_t>(other.m_storage) : 0;
            const double lf = (lk == ValueKind::Float) ? std::get<double>(m_storage) : 0.0;
            const double rf = (rk == ValueKind::Float) ? std::get<double>(other.m_storage) : 0.0;
            const bool lb = (lk == ValueKind::Bool) ? std::get<bool>(m_storage) : false;
            const bool rb = (rk == ValueKind::Bool) ? std::get<bool>(other.m_storage) : false;
            return internal::compare_values_impl(lk, ls, li, lf, lb, rk, rs, ri, rf, rb, strategy);
        }

        [[nodiscard]] inline bool operator==(const ConstableValue& other) const {
            return equals(other, CompareStrategy::Strict);
        }

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            switch (kind()) {
            case ValueKind::String: return std::move(ctx) << std::string_view(std::get<std::pmr::string>(m_storage));
            case ValueKind::Int:    return std::move(ctx) << std::get<std::int64_t>(m_storage);
            case ValueKind::Float:  return std::move(ctx) << std::get<double>(m_storage);
            case ValueKind::Bool:   return std::move(ctx) << std::get<bool>(m_storage);
            }
            return std::move(ctx);
        }

    private:
        using Storage = std::variant<std::pmr::string, std::int64_t, double, bool>;

        static inline Storage clone_storage(const Storage& src, std::pmr::memory_resource* mr) {
            return std::visit([mr](const auto& v) -> Storage {
                using U = std::remove_cvref_t<decltype(v)>;
                if constexpr (std::same_as<U, std::pmr::string>) {
                    return Storage(std::in_place_type<std::pmr::string>, v, mr);
                } else {
                    return Storage(v);
                }
            }, src);
        }

        template<class T>
        inline void assign_scalar(T val) noexcept {
            using U = std::remove_cvref_t<T>;
            if constexpr (std::same_as<U, bool>) {
                m_storage.emplace<bool>(val);
            } else if constexpr (std::integral<U>) {
                m_storage.emplace<std::int64_t>(static_cast<std::int64_t>(val));
            } else {
                m_storage.emplace<double>(static_cast<double>(val));
            }
        }

        std::pmr::memory_resource* m_mr = std::pmr::get_default_resource();
        Storage m_storage;
    };

    using DataValue = CacheValue;

}

template<>
struct std::formatter<alib0::CacheValue, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) { return ctx.begin(); }

    template<class FmtContext>
    typename FmtContext::iterator format(const alib0::CacheValue& v, FmtContext& ctx) const {
        return std::format_to(ctx.out(), "{}", v.as_string_view());
    }
};

template<>
struct std::formatter<alib0::ConstableValue, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) { return ctx.begin(); }

    template<class FmtContext>
    typename FmtContext::iterator format(const alib0::ConstableValue& v, FmtContext& ctx) const {
        return std::format_to(ctx.out(), "{}", v.to_pmr_string());
    }
};

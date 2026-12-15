#pragma once

#include <alib0/reflect.h>

#include <charconv>
#include <concepts>
#include <cstddef>
#include <memory>
#include <meta>
#include <optional>
#include <ranges>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace alib0 {

    /// 反射递归最大深度（防止自引用指针死循环）
    constexpr std::size_t log_reflect_max_depth = 16;

    namespace internal {

        template<class T>
        struct IsReflectOptionalHelper : std::false_type {};
        template<class U>
        struct IsReflectOptionalHelper<std::optional<U>> : std::true_type {};

        template<class T>
        concept IsReflectOptional = IsReflectOptionalHelper<std::remove_cvref_t<T>>::value;

        template<class T>
        struct IsReflectSmartPtrHelper : std::false_type {};
        template<class U, class D>
        struct IsReflectSmartPtrHelper<std::unique_ptr<U, D>> : std::true_type {};
        template<class U>
        struct IsReflectSmartPtrHelper<std::shared_ptr<U>> : std::true_type {};

        template<class T>
        concept IsReflectSmartPtr = IsReflectSmartPtrHelper<std::remove_cvref_t<T>>::value;

        template<class T>
        concept IsReflectMapLike = requires(const T& t) {
            typename T::key_type;
            typename T::mapped_type;
            t.begin();
            t.end();
        };

        template<class T>
        concept IsReflectTupleLike = requires {
            typename std::tuple_size<std::remove_cvref_t<T>>::type;
        } && !std::ranges::range<T>;

        inline void append_json_escaped(std::pmr::string& out, std::string_view sv) {
            out.push_back('"');
            for (char c : sv) {
                switch (c) {
                case '"':  out.append("\\\""); break;
                case '\\': out.append("\\\\"); break;
                case '\n': out.append("\\n");  break;
                case '\r': out.append("\\r");  break;
                case '\t': out.append("\\t");  break;
                default:   out.push_back(c);   break;
                }
            }
            out.push_back('"');
        }

        template<class ClassT, class LoggerT>
        inline void reflect_class_members(
            StreamedContext<LoggerT>& ctx,
            const ClassT& obj,
            std::size_t depth,
            bool& first
        ) {
            constexpr std::meta::access_context access = std::meta::access_context::unchecked();

            // 先展开基类成员
            static constexpr auto bases = std::define_static_array(
                std::meta::bases_of(^^ClassT, access)
            );
            template for (constexpr auto base : bases) {
                using BaseT = [:std::meta::type_of(base):];
                reflect_class_members<BaseT>(ctx, static_cast<const BaseT&>(obj), depth, first);
            }

            // 再展开当前类的非静态数据成员
            static constexpr auto members = std::define_static_array(
                std::meta::nonstatic_data_members_of(^^ClassT, access)
            );
            template for (constexpr auto member : members) {
                if constexpr (std::meta::has_identifier(member)) {
                    if (!first) {
                        ctx.cache_str.append(", ");
                    }
                    first = false;
                    ctx.cache_str.append(std::meta::identifier_of(member));
                    ctx.cache_str.append(": ");
                    (void)std::move(ctx).write_reflected(obj.[:member:], depth + 1, true);
                }
            }
        }

    } // namespace internal

    template<class LoggerT>
    template<class T>
    inline StreamedContext<LoggerT>&& StreamedContext<LoggerT>::write_reflected(
        T&& val,
        std::size_t depth,
        bool quote_str
    ) && {
        if (!context_valid) {
            return std::move(*this);
        }
        if (depth >= log_reflect_max_depth) {
            cache_str.append("<max_depth>");
            return std::move(*this);
        }

        using Decayed = std::remove_cvref_t<T>;

        // 1. 优先尊重已实现 SelfForward 的类型（嵌套字段遇到时直接止步）
        if constexpr (CanSelfForward<T, StreamedContext>) {
            return std::move(*this) << std::forward<T>(val);
        }
        // 2. 字符串类型（嵌套在结构体/容器内时自动加双引号）
        else if constexpr (IsLogStringLike<T>) {
            if (quote_str) {
                internal::append_json_escaped(cache_str, std::string_view(val));
            } else {
                cache_str.append(std::string_view(val));
            }
            return std::move(*this);
        }
        // 3. 任何具备 std::formatter 的类型直接止步并走快速 write 路径
        else if constexpr (std::formattable<Decayed, char>) {
            return std::move(*this).template write<T>(std::forward<T>(val));
        }
        // 4. 枚举类型：统一复用 C++26 alib0::enum_name 反射
        else if constexpr (std::is_enum_v<Decayed>) {
            const std::string_view name = enum_name(val, std::string_view{});
            if (!name.empty()) {
                cache_str.append(name);
            } else {
                cache_str.append(reflect_type_name<Decayed>());
                cache_str.push_back('(');
                char buf[32];
                const auto raw = static_cast<std::underlying_type_t<Decayed>>(val);
                const auto res = std::to_chars(buf, buf + sizeof(buf), raw);
                cache_str.append(buf, static_cast<std::size_t>(res.ptr - buf));
                cache_str.push_back(')');
            }
            return std::move(*this);
        }
        // 5. std::optional
        else if constexpr (internal::IsReflectOptional<Decayed>) {
            if (val.has_value()) {
                return std::move(*this).write_reflected(*val, depth + 1, true);
            }
            cache_str.append("null");
            return std::move(*this);
        }
        // 6. 智能指针 (unique_ptr / shared_ptr)
        else if constexpr (internal::IsReflectSmartPtr<Decayed>) {
            if (val != nullptr) {
                return std::move(*this).write_reflected(*val, depth + 1, true);
            }
            cache_str.append("null");
            return std::move(*this);
        }
        // 7. Map 类关联容器 -> {k: v, ...}
        else if constexpr (internal::IsReflectMapLike<Decayed>) {
            cache_str.push_back('{');
            bool first = true;
            for (const auto& [k, v] : val) {
                if (!first) {
                    cache_str.append(", ");
                }
                first = false;
                (void)std::move(*this).write_reflected(k, depth + 1, false);
                cache_str.append(": ");
                (void)std::move(*this).write_reflected(v, depth + 1, true);
            }
            cache_str.push_back('}');
            return std::move(*this);
        }
        // 8. 序列/集合/定长数组 Range -> [e0, e1, ...]
        else if constexpr (std::ranges::input_range<Decayed> || std::is_bounded_array_v<Decayed>) {
            cache_str.push_back('[');
            bool first = true;
            for (const auto& elem : val) {
                if (!first) {
                    cache_str.append(", ");
                }
                first = false;
                (void)std::move(*this).write_reflected(elem, depth + 1, true);
            }
            cache_str.push_back(']');
            return std::move(*this);
        }
        // 9. std::pair / std::tuple -> [e0, e1, ...]
        else if constexpr (internal::IsReflectTupleLike<Decayed>) {
            cache_str.push_back('[');
            [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                ((void)(
                    (Is > 0 ? (void)cache_str.append(", ") : (void)0),
                    (void)std::move(*this).write_reflected(std::get<Is>(val), depth + 1, true)
                ), ...);
            }(std::make_index_sequence<std::tuple_size_v<Decayed>>{});
            cache_str.push_back(']');
            return std::move(*this);
        }
        // 10. 类/结构体：C++26 <meta> 递归展开基类与非静态成员 -> {x: 5, y: 4}
        else if constexpr (std::meta::is_class_type(^^Decayed)) {
            cache_str.push_back('{');
            bool first = true;
            internal::reflect_class_members<Decayed>(*this, val, depth, first);
            cache_str.push_back('}');
            return std::move(*this);
        }
        // 11. 兜底：输出类型名占位
        else {
            cache_str.push_back('<');
            cache_str.append(reflect_type_name<Decayed>());
            cache_str.push_back('>');
            return std::move(*this);
        }
    }

}

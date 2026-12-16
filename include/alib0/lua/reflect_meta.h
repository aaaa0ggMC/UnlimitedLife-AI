#pragma once

/// @file alib0/lua/reflect_meta.h
/// @brief C++26 `<meta>` 静态反射注解解析、成员筛选与公开概念定义。
///
/// 所有 `std::meta::exception` 捕获均封装在 `[]() consteval { try { ... } catch ... }()` 中，
/// 严格保证编译期求值且不静默退化至运行时。

#include <alib0/attributes.h>
#include <alib0/data/kernel.h>
#include <alib0/lua/compat.h>

#include <array>
#include <concepts>
#include <cstddef>
#include <map>
#include <meta>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace alib0 {

    namespace lua {

        class Ref;
        class Object;
        class Table;
        class Function;
        class ExecutionContext;
        class StateView;
        class State;

        template<class T>
        struct RefPtr;

        /// 公开概念：可静态反射的枚举类型
        template<class T>
        concept ReflectedEnum = std::is_enum_v<std::remove_cvref_t<T>>;

    } // namespace lua

    namespace internal::lua {

        template<class T>
        struct is_std_optional : std::false_type {};
        template<class U>
        struct is_std_optional<std::optional<U>> : std::true_type {};

        template<class T>
        struct is_std_vector : std::false_type {};
        template<class U, class A>
        struct is_std_vector<std::vector<U, A>> : std::true_type {};

        template<class T>
        struct is_std_array : std::false_type {};
        template<class U, std::size_t N>
        struct is_std_array<std::array<U, N>> : std::true_type {};

        template<class T>
        struct is_std_tuple : std::false_type {};
        template<class... Ts>
        struct is_std_tuple<std::tuple<Ts...>> : std::true_type {};

        template<class T>
        struct is_std_map : std::false_type {};
        template<class K, class V, class C, class A>
        struct is_std_map<std::map<K, V, C, A>> : std::true_type {};
        template<class K, class V, class H, class E, class A>
        struct is_std_map<std::unordered_map<K, V, H, E, A>> : std::true_type {};

        template<class T>
        struct is_ref_ptr : std::false_type {};
        template<class U>
        struct is_ref_ptr<alib0::lua::RefPtr<U>> : std::true_type {};

        template<class T>
        inline constexpr bool is_string_like_v =
            std::same_as<std::remove_cvref_t<T>, std::string> ||
            std::same_as<std::remove_cvref_t<T>, std::string_view> ||
            std::same_as<std::remove_cvref_t<T>, std::pmr::string>;

        template<class T>
        inline constexpr bool is_lua_handle_v =
            std::same_as<std::remove_cvref_t<T>, alib0::lua::Ref> ||
            std::same_as<std::remove_cvref_t<T>, alib0::lua::Object> ||
            std::same_as<std::remove_cvref_t<T>, alib0::lua::Table> ||
            std::same_as<std::remove_cvref_t<T>, alib0::lua::Function> ||
            std::same_as<std::remove_cvref_t<T>, alib0::lua::ExecutionContext> ||
            std::same_as<std::remove_cvref_t<T>, alib0::lua::StateView> ||
            std::same_as<std::remove_cvref_t<T>, alib0::lua::State> ||
            std::same_as<std::remove_cvref_t<T>, alib0::lua::NilTag> ||
            is_ref_ptr<std::remove_cvref_t<T>>::value;

        template<class T>
        inline constexpr bool is_reflected_struct_v =
            std::is_class_v<std::remove_cvref_t<T>> &&
            !is_string_like_v<T> &&
            !is_lua_handle_v<T> &&
            !std::same_as<std::remove_cvref_t<T>, alib0::Data> &&
            !is_std_optional<std::remove_cvref_t<T>>::value &&
            !is_std_vector<std::remove_cvref_t<T>>::value &&
            !is_std_array<std::remove_cvref_t<T>>::value &&
            !is_std_tuple<std::remove_cvref_t<T>>::value &&
            !is_std_map<std::remove_cvref_t<T>>::value &&
            (!requires { &std::remove_cvref_t<T>::operator(); });

        // ==================== C++26 <meta> 注解编译期查询 ====================

        template<std::meta::info M>
        consteval bool has_skip_scope(alib0::attr::Scope scope) noexcept {
            return [scope]() consteval {
                try {
                    for (auto ann : std::meta::annotations_of(M)) {
                        if (std::meta::remove_cv(std::meta::type_of(ann)) == ^^alib0::attr::Skip) {
                            auto sk = std::meta::extract<alib0::attr::Skip>(ann);
                            if (alib0::attr::has_scope(sk.scope, scope)) {
                                return true;
                            }
                        }
                    }
                } catch (const std::meta::exception&) {
                }
                return false;
            }();
        }

        template<std::meta::info M>
        consteval bool has_skip_serialize() noexcept {
            return has_skip_scope<M>(alib0::attr::Scope::Serialize);
        }

        template<std::meta::info M>
        consteval bool has_skip_deserialize() noexcept {
            return has_skip_scope<M>(alib0::attr::Scope::Deserialize);
        }

        template<std::meta::info M>
        consteval bool has_skip_any() noexcept {
            return has_skip_serialize<M>() || has_skip_deserialize<M>();
        }

        template<std::meta::info M>
        consteval bool has_readonly_attr() noexcept {
            return []() consteval {
                try {
                    for (auto ann : std::meta::annotations_of(M)) {
                        if (std::meta::remove_cv(std::meta::type_of(ann)) == ^^alib0::lua::ReadonlyTag) {
                            return true;
                        }
                    }
                } catch (const std::meta::exception&) {
                }
                return false;
            }();
        }

        template<std::meta::info M>
        consteval bool has_required_attr() noexcept {
            return []() consteval {
                try {
                    for (auto ann : std::meta::annotations_of(M)) {
                        if (std::meta::remove_cv(std::meta::type_of(ann)) == ^^alib0::attr::RequiredTag) {
                            return true;
                        }
                    }
                } catch (const std::meta::exception&) {
                }
                return false;
            }();
        }

        template<std::meta::info M>
        [[nodiscard]] consteval std::string_view resolve_member_name() noexcept {
            std::string_view custom {};
            template for (
                constexpr auto ann :
                std::define_static_array([]() consteval {
                    try {
                        return std::meta::annotations_of(M);
                    } catch (const std::meta::exception&) {
                        return std::vector<std::meta::info>{};
                    }
                }())
            ) {
                constexpr auto t = std::meta::remove_cv(std::meta::type_of(ann));
                if constexpr (std::meta::has_template_arguments(t) &&
                              std::meta::template_of(t) == ^^alib0::attr::rename) {
                    constexpr auto r = std::meta::extract<typename[:t:]>(ann);
                    custom = std::define_static_string(r.view());
                }
            }
            if (!custom.empty()) {
                return custom;
            }
            return []() consteval -> std::string_view {
                try {
                    if (std::meta::has_identifier(M)) {
                        return std::meta::identifier_of(M);
                    }
                } catch (const std::meta::exception&) {
                }
                return {};
            }();
        }

        /// 若字段标记了 `[[=alib0::attr::default_val(...)]]`，在 Lua 表缺省时注入默认值
        template<std::meta::info M, class FieldT>
        inline bool apply_default_val_attr(FieldT& dst) {
            bool applied = false;
            template for (
                constexpr auto ann :
                std::define_static_array([]() consteval {
                    try {
                        return std::meta::annotations_of(M);
                    } catch (const std::meta::exception&) {
                        return std::vector<std::meta::info>{};
                    }
                }())
            ) {
                constexpr auto t = std::meta::remove_cv(std::meta::type_of(ann));
                if constexpr (std::meta::has_template_arguments(t) &&
                              std::meta::template_of(t) == ^^alib0::attr::default_val) {
                    constexpr auto dv = std::meta::extract<typename[:t:]>(ann);
                    using ValT = std::remove_cvref_t<decltype(dv.value)>;
                    using DstT = std::remove_cvref_t<FieldT>;
                    if constexpr (requires { dv.value.view(); } &&
                                  (std::same_as<DstT, std::string> || std::same_as<DstT, std::pmr::string>)) {
                        const auto sv = dv.value.view();
                        dst.assign(sv.data(), sv.size());
                        applied = true;
                    } else if constexpr (std::assignable_from<FieldT&, const ValT&>) {
                        dst = dv.value;
                        applied = true;
                    } else if constexpr (std::convertible_to<ValT, DstT>) {
                        dst = static_cast<DstT>(dv.value);
                        applied = true;
                    }
                }
            }
            return applied;
        }

        template<class T, std::meta::info Fn>
        consteval bool is_unique_bindable_method() noexcept {
            return []() consteval {
                try {
                    if (!std::meta::is_function(Fn) ||
                        std::meta::is_special_member_function(Fn) ||
                        std::meta::is_operator_function(Fn) ||
                        std::meta::is_static_member(Fn) ||
                        std::meta::is_template(Fn) ||
                        !std::meta::is_public(Fn) ||
                        !std::meta::has_identifier(Fn)) {
                        return false;
                    }
                    const std::string_view name = std::meta::identifier_of(Fn);
                    int count = 0;
                    for (auto m : std::meta::members_of(^^T, std::meta::access_context::current())) {
                        if (std::meta::is_function(m) &&
                            !std::meta::is_special_member_function(m) &&
                            !std::meta::is_operator_function(m) &&
                            std::meta::has_identifier(m) &&
                            std::meta::identifier_of(m) == name) {
                            ++count;
                        }
                    }
                    return count == 1;
                } catch (const std::meta::exception&) {
                    return false;
                }
            }();
        }

        template<class T>
        consteval std::string_view default_type_name() noexcept {
            return []() consteval -> std::string_view {
                try {
                    if (std::meta::has_identifier(^^T)) {
                        return std::meta::identifier_of(^^T);
                    }
                    return std::meta::display_string_of(^^T);
                } catch (const std::meta::exception&) {
                    return "UnknownType";
                }
            }();
        }

    } // namespace internal::lua

    namespace lua {

        /// 公开概念：可静态反射的 C++ 结构体/类（排除基础类型、容器、字符串与 Lua 句柄）
        template<class T>
        concept ReflectedStruct = alib0::internal::lua::is_reflected_struct_v<T>;

    } // namespace lua

} // namespace alib0

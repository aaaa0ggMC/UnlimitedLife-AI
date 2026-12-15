#pragma once

#include <alib0/data/attributes.h>
#include <alib0/data/kernel.h>
#include <alib0/data/validator.h>
#include <alib0/reflect.h>

#include <array>
#include <charconv>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <meta>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace alib0 {

    namespace internal {

        template<class T> struct IsStdOptional : std::false_type {};
        template<class U> struct IsStdOptional<std::optional<U>> : std::true_type {};

        template<class T> struct IsStdArray : std::false_type {};
        template<class U, std::size_t N> struct IsStdArray<std::array<U, N>> : std::true_type {};

        template<class T> struct IsDataSmartPtr : std::false_type {};
        template<class U, class D> struct IsDataSmartPtr<std::unique_ptr<U, D>> : std::true_type {};
        template<class U> struct IsDataSmartPtr<std::shared_ptr<U>> : std::true_type {};

        template<class T> struct IsRenameAttr : std::false_type {};
        template<std::size_t N> struct IsRenameAttr<attr::rename<N>> : std::true_type {};

        template<class T> struct IsAliasAttr : std::false_type {};
        template<std::size_t N> struct IsAliasAttr<attr::alias<N>> : std::true_type {};

        template<class T> struct IsRuleAttr : std::false_type {};
        template<std::size_t N> struct IsRuleAttr<attr::rule<N>> : std::true_type {};

        template<class T> struct IsCheckAttr : std::false_type {};
        template<std::size_t M, std::size_t A> struct IsCheckAttr<attr::check<M, A>> : std::true_type {};

        template<class T> struct IsDefaultValAttr : std::false_type {};
        template<class U> struct IsDefaultValAttr<attr::default_val<U>> : std::true_type {};

        template<class T> struct IsFixedString : std::false_type {};
        template<std::size_t N> struct IsFixedString<FixedString<N>> : std::true_type {};

        template<class T>
        concept IsDataMapLike = requires(const T& t) {
            typename T::key_type;
            typename T::mapped_type;
            t.begin();
            t.end();
            requires std::convertible_to<const typename T::key_type&, std::string_view>;
        };

        template<class T>
        concept IsDataDynamicSeq =
            std::ranges::input_range<T> &&
            !IsDataStringLike<T> &&
            !IsDataMapLike<T> &&
            !IsStdOptional<std::remove_cvref_t<T>>::value &&
            !IsStdArray<std::remove_cvref_t<T>>::value;

        inline bool iequals_ascii(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i) {
                char ca = a[i];
                char cb = b[i];
                if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
                if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
                if (ca != cb) return false;
            }
            return true;
        }

        template<class E>
            requires std::is_enum_v<E>
        inline std::optional<E> parse_enum_reflected(std::string_view name) noexcept {
            static constexpr auto items = std::define_static_array(std::meta::enumerators_of(^^E));
            // 1. 精确匹配
            template for (constexpr auto e : items) {
                if (name == std::meta::identifier_of(e)) {
                    return [:e:];
                }
            }
            // 2. ASCII 大小写不敏感回退
            template for (constexpr auto e : items) {
                if (iequals_ascii(name, std::meta::identifier_of(e))) {
                    return [:e:];
                }
            }
            return std::nullopt;
        }

        /// 编译期提取某个成员（或类）的注解摘要
        template<std::meta::info Entity>
        consteval bool entity_has_skip(attr::Scope scope) {
            static constexpr auto anns = std::define_static_array(std::meta::annotations_of(Entity));
            template for (constexpr auto ann : anns) {
                using AnnT = [:std::meta::remove_cv(std::meta::type_of(ann)):];
                if constexpr (std::same_as<AnnT, attr::Skip>) {
                    constexpr auto val = std::meta::extract<attr::Skip>(ann);
                    if (attr::has_scope(val.scope, scope)) {
                        return true;
                    }
                }
            }
            return false;
        }

        template<std::meta::info Entity>
        consteval bool entity_has_tag_type(std::meta::info tag_type) {
            static constexpr auto anns = std::define_static_array(std::meta::annotations_of(Entity));
            template for (constexpr auto ann : anns) {
                if (std::meta::remove_cv(std::meta::type_of(ann)) == tag_type) {
                    return true;
                }
            }
            return false;
        }

        template<std::meta::info Member>
        consteval std::string_view member_mapped_name() {
            static constexpr auto anns = std::define_static_array(std::meta::annotations_of(Member));
            template for (constexpr auto ann : anns) {
                using AnnT = [:std::meta::remove_cv(std::meta::type_of(ann)):];
                if constexpr (IsRenameAttr<AnnT>::value) {
                    static constexpr auto val = std::meta::extract<AnnT>(ann);
                    return val.view();
                }
            }
            return std::meta::identifier_of(Member);
        }

        inline void append_rule_part(std::string& dst, std::string_view part) {
            if (part.empty()) return;
            if (!dst.empty()) dst.append(" | ");
            dst.append(part);
        }

        inline void append_double_str(std::string& dst, double v) {
            char buf[64];
            const auto res = std::to_chars(buf, buf + sizeof(buf), v);
            dst.append(buf, static_cast<std::size_t>(res.ptr - buf));
        }

        // ==================== to_data 实现 ====================

        template<class T>
        inline Data to_data_impl(const T& val, std::pmr::memory_resource* mr);

        template<class ClassT>
        inline void to_data_class_members(const ClassT& obj, Data::Object& out_obj, std::pmr::memory_resource* mr) {
            constexpr auto access = std::meta::access_context::unchecked();

            static constexpr auto bases = std::define_static_array(std::meta::bases_of(^^ClassT, access));
            template for (constexpr auto base : bases) {
                using BaseT = [:std::meta::type_of(base):];
                to_data_class_members<BaseT>(static_cast<const BaseT&>(obj), out_obj, mr);
            }

            static constexpr auto members = std::define_static_array(std::meta::nonstatic_data_members_of(^^ClassT, access));
            template for (constexpr auto member : members) {
                if constexpr (std::meta::has_identifier(member) && !entity_has_skip<member>(attr::Scope::Serialize)) {
                    constexpr std::string_view key = member_mapped_name<member>();
                    constexpr bool omit_empty = entity_has_tag_type<member>(^^attr::OmitEmptyTag);
                    const auto& field = obj.[:member:];
                    using FieldT = std::remove_cvref_t<decltype(field)>;

                    if constexpr (omit_empty) {
                        if constexpr (IsDataStringLike<FieldT>) {
                            if (std::string_view(field).empty()) continue;
                        } else if constexpr (IsStdOptional<FieldT>::value) {
                            if (!field.has_value()) continue;
                        } else if constexpr (requires { field.empty(); }) {
                            if (field.empty()) continue;
                        }
                    }

                    Data child = to_data_impl(field, mr);
                    out_obj[key].rewrite(std::move(child));
                }
            }
        }

        template<class T>
        inline Data to_data_impl(const T& val, std::pmr::memory_resource* mr) {
            using U = std::remove_cvref_t<T>;
            if constexpr (std::same_as<U, Data>) {
                return Data(val, mr);
            } else if constexpr (std::is_enum_v<U>) {
                return Data(enum_name(val), mr);
            } else if constexpr (IsStdOptional<U>::value) {
                if (val.has_value()) {
                    return to_data_impl(*val, mr);
                }
                return Data(mr);
            } else if constexpr (IsDataSmartPtr<U>::value) {
                if (val != nullptr) {
                    return to_data_impl(*val, mr);
                }
                return Data(mr);
            } else if constexpr (IsDataValue<U>) {
                return Data(val, mr);
            } else if constexpr (IsDataMapLike<U>) {
                Data out(mr);
                auto& obj = out.set_object();
                obj.reserve(val.size());
                for (const auto& [k, v] : val) {
                    obj[std::string_view(k)].rewrite(to_data_impl(v, mr));
                }
                return out;
            } else if constexpr (IsStdArray<U>::value || IsDataDynamicSeq<U>) {
                Data out(mr);
                auto& arr = out.set_array();
                if constexpr (requires { val.size(); }) {
                    arr.reserve(val.size());
                }
                for (const auto& elem : val) {
                    arr.push_back(to_data_impl(elem, mr));
                }
                return out;
            } else if constexpr (std::meta::is_class_type(^^U)) {
                Data out(mr);
                auto& obj = out.set_object();
                to_data_class_members<U>(val, obj, mr);
                return out;
            } else {
                static_assert(!sizeof(U), "Unsupported type for alib0::to_data");
            }
        }

        // ==================== from_data 实现 ====================

        template<class T>
        inline bool from_data_impl(T& out, const Data& node, Reporter& rep);

        template<std::meta::info Member>
        inline const Data* find_member_in_object(const Data::Object& obj) noexcept {
            constexpr std::string_view primary = member_mapped_name<Member>();
            if (const Data* hit = obj.at_ptr(primary)) {
                return hit;
            }
            static constexpr auto anns = std::define_static_array(std::meta::annotations_of(Member));
            template for (constexpr auto ann : anns) {
                using AnnT = [:std::meta::remove_cv(std::meta::type_of(ann)):];
                if constexpr (IsAliasAttr<AnnT>::value) {
                    constexpr auto val = std::meta::extract<AnnT>(ann);
                    if (const Data* hit = obj.at_ptr(val.view())) {
                        return hit;
                    }
                }
            }
            return nullptr;
        }

        template<class ClassT>
        inline bool from_data_class_members(ClassT& out, const Data::Object& obj, Reporter& rep) {
            constexpr auto access = std::meta::access_context::unchecked();
            bool ok = true;

            static constexpr auto bases = std::define_static_array(std::meta::bases_of(^^ClassT, access));
            template for (constexpr auto base : bases) {
                using BaseT = [:std::meta::type_of(base):];
                if (!from_data_class_members<BaseT>(static_cast<BaseT&>(out), obj, rep)) {
                    ok = false;
                }
            }

            static constexpr auto members = std::define_static_array(std::meta::nonstatic_data_members_of(^^ClassT, access));
            template for (constexpr auto member : members) {
                if constexpr (std::meta::has_identifier(member) && !entity_has_skip<member>(attr::Scope::Deserialize)) {
                    if (const Data* child = find_member_in_object<member>(obj)) {
                        if (!from_data_impl(out.[:member:], *child, rep)) {
                            ok = false;
                        }
                    }
                }
            }
            return ok;
        }

        template<class T>
        inline bool from_data_impl(T& out, const Data& node, Reporter& rep) {
            using U = std::remove_cvref_t<T>;
            if constexpr (std::same_as<U, Data>) {
                out = Data(node, out.get_allocator());
                return true;
            } else if constexpr (std::is_enum_v<U>) {
                if (!node.is_value()) {
                    rep.report(ErrorData::TypeMismatch, "from_data: expected Value for enum '{}'", reflect_type_name<U>());
                    return false;
                }
                const auto& v = *node.try_value();
                if (v.is_string()) {
                    if (auto parsed = parse_enum_reflected<U>(v.as_string_view())) {
                        out = *parsed;
                        return true;
                    }
                    rep.report(ErrorData::ConversionFailed, "from_data: unknown enumerator '{}' for '{}'", v.as_string_view(), reflect_type_name<U>());
                    return false;
                }
                if (v.is_int()) {
                    out = static_cast<U>(v.raw_int());
                    return true;
                }
                rep.report(ErrorData::ConversionFailed, "from_data: cannot convert {} to enum '{}'", value_kind_name(v.kind()), reflect_type_name<U>());
                return false;
            } else if constexpr (IsStdOptional<U>::value) {
                if (node.is_null()) {
                    out.reset();
                    return true;
                }
                return from_data_impl(out.emplace(), node, rep);
            } else if constexpr (std::same_as<U, std::string>) {
                if (auto v = node.try_to<std::string>()) {
                    out = std::move(*v);
                    return true;
                }
                rep.report(ErrorData::TypeMismatch, "from_data: expected string, got {}", data_kind_name(node.kind()));
                return false;
            } else if constexpr (std::same_as<U, std::pmr::string>) {
                if (auto v = node.try_to<std::string_view>()) {
                    out.assign(*v);
                    return true;
                }
                rep.report(ErrorData::TypeMismatch, "from_data: expected string, got {}", data_kind_name(node.kind()));
                return false;
            } else if constexpr (std::same_as<U, bool> || std::integral<U> || std::floating_point<U>) {
                if (auto v = node.try_to<U>()) {
                    out = *v;
                    return true;
                }
                rep.report(ErrorData::ConversionFailed, "from_data: failed to convert {} to '{}'", data_kind_name(node.kind()), reflect_type_name<U>());
                return false;
            } else if constexpr (IsDataMapLike<U>) {
                if (!node.is_object()) {
                    rep.report(ErrorData::TypeMismatch, "from_data: expected Object for map, got {}", data_kind_name(node.kind()));
                    return false;
                }
                out.clear();
                bool ok = true;
                for (auto [k, v] : *node.try_object()) {
                    typename U::key_type key{std::string_view(k)};
                    auto& mapped = out[std::move(key)];
                    if (!from_data_impl(mapped, v, rep)) {
                        ok = false;
                    }
                }
                return ok;
            } else if constexpr (IsStdArray<U>::value) {
                if (!node.is_array()) {
                    rep.report(ErrorData::TypeMismatch, "from_data: expected Array for std::array, got {}", data_kind_name(node.kind()));
                    return false;
                }
                const auto& arr = *node.try_array();
                const std::size_t n = std::min(out.size(), arr.size());
                bool ok = true;
                for (std::size_t i = 0; i < n; ++i) {
                    if (!from_data_impl(out[i], arr.values[i], rep)) {
                        ok = false;
                    }
                }
                return ok;
            } else if constexpr (IsDataDynamicSeq<U> && requires(U& c) { c.clear(); c.emplace_back(); }) {
                if (!node.is_array()) {
                    rep.report(ErrorData::TypeMismatch, "from_data: expected Array for sequence, got {}", data_kind_name(node.kind()));
                    return false;
                }
                const auto& arr = *node.try_array();
                out.clear();
                if constexpr (requires { out.reserve(arr.size()); }) {
                    out.reserve(arr.size());
                }
                bool ok = true;
                for (const auto& elem : arr) {
                    auto& dst = out.emplace_back();
                    if (!from_data_impl(dst, elem, rep)) {
                        ok = false;
                    }
                }
                return ok;
            } else if constexpr (std::meta::is_class_type(^^U)) {
                if (!node.is_object()) {
                    rep.report(ErrorData::TypeMismatch, "from_data: expected Object for '{}', got {}", reflect_type_name<U>(), data_kind_name(node.kind()));
                    return false;
                }
                return from_data_class_members<U>(out, *node.try_object(), rep);
            } else {
                static_assert(!sizeof(U), "Unsupported type for alib0::from_data");
            }
        }

        // ==================== generate_schema 实现（输出统一 Validator DSL） ====================

        template<std::meta::info Entity>
        inline void append_entity_rule_annotations(std::string& rules) {
            static constexpr auto anns = std::define_static_array(std::meta::annotations_of(Entity));
            template for (constexpr auto ann : anns) {
                using AnnT = [:std::meta::remove_cv(std::meta::type_of(ann)):];
                if constexpr (std::same_as<AnnT, attr::OptionalTag>) {
                    append_rule_part(rules, "optional");
                } else if constexpr (std::same_as<AnnT, attr::RequiredTag>) {
                    append_rule_part(rules, "required");
                } else if constexpr (std::same_as<AnnT, attr::OverrideConflictTag>) {
                    append_rule_part(rules, "override");
                } else if constexpr (std::same_as<AnnT, attr::StrictTag>) {
                    append_rule_part(rules, "strict");
                } else if constexpr (std::same_as<AnnT, attr::min>) {
                    constexpr auto v = std::meta::extract<attr::min>(ann);
                    std::string p = "min(";
                    append_double_str(p, v.value);
                    p.push_back(')');
                    append_rule_part(rules, p);
                } else if constexpr (std::same_as<AnnT, attr::max>) {
                    constexpr auto v = std::meta::extract<attr::max>(ann);
                    std::string p = "max(";
                    append_double_str(p, v.value);
                    p.push_back(')');
                    append_rule_part(rules, p);
                } else if constexpr (std::same_as<AnnT, attr::range>) {
                    constexpr auto v = std::meta::extract<attr::range>(ann);
                    std::string p = "range(";
                    append_double_str(p, v.lo);
                    p.append(", ");
                    append_double_str(p, v.hi);
                    p.push_back(')');
                    append_rule_part(rules, p);
                } else if constexpr (IsCheckAttr<AnnT>::value) {
                    constexpr auto v = std::meta::extract<AnnT>(ann);
                    std::string p = "check(";
                    p.append(v.method.view());
                    if (v.has_arg) {
                        p.append(", \"");
                        p.append(v.arg.view());
                        p.push_back('"');
                    }
                    p.push_back(')');
                    append_rule_part(rules, p);
                } else if constexpr (IsRuleAttr<AnnT>::value) {
                    constexpr auto v = std::meta::extract<AnnT>(ann);
                    append_rule_part(rules, v.view());
                }
            }
        }

        template<std::meta::info Entity>
        inline std::optional<Data> extract_default_val_annotation(std::pmr::memory_resource* mr) {
            static constexpr auto anns = std::define_static_array(std::meta::annotations_of(Entity));
            template for (constexpr auto ann : anns) {
                using AnnT = [:std::meta::remove_cv(std::meta::type_of(ann)):];
                if constexpr (IsDefaultValAttr<AnnT>::value) {
                    constexpr auto v = std::meta::extract<AnnT>(ann);
                    using ValT = std::remove_cvref_t<decltype(v.value)>;
                    if constexpr (IsFixedString<ValT>::value) {
                        return Data(v.value.view(), mr);
                    } else if constexpr (std::is_enum_v<ValT>) {
                        return Data(enum_name(v.value), mr);
                    } else {
                        return Data(v.value, mr);
                    }
                }
            }
            return std::nullopt;
        }

        template<class T, std::meta::info Member = ^^void>
        inline Data generate_schema_impl(std::pmr::memory_resource* mr);

        template<class ClassT>
        inline void generate_schema_class_members(Data::Object& obj, std::pmr::memory_resource* mr) {
            constexpr auto access = std::meta::access_context::unchecked();

            static constexpr auto bases = std::define_static_array(std::meta::bases_of(^^ClassT, access));
            template for (constexpr auto base : bases) {
                using BaseT = [:std::meta::type_of(base):];
                generate_schema_class_members<BaseT>(obj, mr);
            }

            static constexpr auto members = std::define_static_array(std::meta::nonstatic_data_members_of(^^ClassT, access));
            template for (constexpr auto member : members) {
                if constexpr (std::meta::has_identifier(member) && !entity_has_skip<member>(attr::Scope::Schema)) {
                    constexpr std::string_view key = member_mapped_name<member>();
                    using FieldT = [:std::meta::remove_cvref(std::meta::type_of(member)):];
                    obj[key].rewrite(generate_schema_impl<FieldT, member>(mr));
                }
            }
        }

        template<class T, std::meta::info Member>
        inline Data generate_schema_impl(std::pmr::memory_resource* mr) {
            using U = std::remove_cvref_t<T>;
            constexpr bool has_member = (Member != ^^void);

            // std::optional<Inner>：自动附加 optional
            if constexpr (IsStdOptional<U>::value) {
                using Inner = typename U::value_type;
                Data sub = generate_schema_impl<Inner, Member>(mr);
                if (sub.is_value() && sub.try_value()->is_string()) {
                    std::string rules(sub.try_value()->as_string_view());
                    if (rules.find("optional") == std::string::npos) {
                        append_rule_part(rules, "optional");
                    }
                    sub = std::string_view(rules);
                } else if (sub.is_object()) {
                    std::string self_rules;
                    if (const Data* s = sub.try_object()->at_ptr(data_schema_self_key)) {
                        self_rules.assign(s->try_value()->as_string_view());
                    }
                    if (self_rules.find("optional") == std::string::npos) {
                        append_rule_part(self_rules, "optional");
                    }
                    (*sub.try_object())[data_schema_self_key] = std::string_view(self_rules);
                }
                return sub;
            }

            // std::array<Elem, N> -> ["$alib0_tuple", elem_schema x N]
            if constexpr (IsStdArray<U>::value) {
                using ElemT = typename U::value_type;
                constexpr std::size_t N = std::tuple_size_v<U>;
                Data out(mr);
                auto& arr = out.set_array();
                arr.reserve(N + 1);
                arr.push_back(data_schema_tuple_key);
                for (std::size_t i = 0; i < N; ++i) {
                    arr.push_back(generate_schema_impl<ElemT>(mr));
                }
                return out;
            }

            // 动态序列（std::vector 等）-> ["$alib0_list", [rules,] elem_schema]
            if constexpr (IsDataDynamicSeq<U>) {
                using ElemT = std::ranges::range_value_t<U>;
                Data out(mr);
                auto& arr = out.set_array();
                arr.push_back(data_schema_list_key);
                std::string list_rules;
                if constexpr (has_member) {
                    append_entity_rule_annotations<Member>(list_rules);
                }
                if (!list_rules.empty()) {
                    arr.push_back(std::string_view(list_rules));
                }
                arr.push_back(generate_schema_impl<ElemT>(mr));
                return out;
            }

            // Map 类关联容器 -> "object [| rules]"
            if constexpr (IsDataMapLike<U>) {
                std::string rules = "object";
                if constexpr (has_member) {
                    append_entity_rule_annotations<Member>(rules);
                }
                return Data(std::string_view(rules), mr);
            }

            // 枚举 -> "enum(A, B, C) [| rules]"
            if constexpr (std::is_enum_v<U>) {
                std::string rules = "enum(";
                static constexpr auto items = std::define_static_array(std::meta::enumerators_of(^^U));
                bool first = true;
                template for (constexpr auto e : items) {
                    if (!first) rules.append(", ");
                    first = false;
                    rules.append(std::meta::identifier_of(e));
                }
                rules.push_back(')');
                if constexpr (has_member) {
                    append_entity_rule_annotations<Member>(rules);
                    if (auto def = extract_default_val_annotation<Member>(mr)) {
                        Data out(mr);
                        auto& arr = out.set_array();
                        arr.push_back(std::string_view(rules));
                        arr.push_back(std::move(*def));
                        return out;
                    }
                }
                return Data(std::string_view(rules), mr);
            }

            // 标量值（bool / int / float / string）
            if constexpr (IsDataValue<U>) {
                std::string rules;
                if constexpr (std::same_as<U, bool>) {
                    rules = "bool";
                } else if constexpr (std::integral<U>) {
                    rules = "int";
                } else if constexpr (std::floating_point<U>) {
                    rules = "float";
                } else {
                    rules = "string";
                }
                if constexpr (has_member) {
                    append_entity_rule_annotations<Member>(rules);
                    if (auto def = extract_default_val_annotation<Member>(mr)) {
                        Data out(mr);
                        auto& arr = out.set_array();
                        arr.push_back(std::string_view(rules));
                        arr.push_back(std::move(*def));
                        return out;
                    }
                }
                return Data(std::string_view(rules), mr);
            }

            // 反射结构体/类 -> { "$alib0_self": ..., field: ... }
            if constexpr (std::meta::is_class_type(^^U)) {
                Data out(mr);
                auto& obj = out.set_object();
                std::string self_rules;
                append_entity_rule_annotations<std::meta::dealias(^^U)>(self_rules);
                if constexpr (has_member) {
                    append_entity_rule_annotations<Member>(self_rules);
                }
                if (!self_rules.empty()) {
                    obj[data_schema_self_key] = std::string_view(self_rules);
                }
                generate_schema_class_members<U>(obj, mr);
                return out;
            }

            return Data("any", mr);
        }

    } // namespace internal

    /// 将任意 C++ 结构体/容器/枚举序列化为 alib0::Data 树
    template<class T>
    [[nodiscard]] inline Data to_data(
        const T& val,
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) {
        return internal::to_data_impl(val, mr);
    }

    /// 将 alib0::Data 树反序列化填充到已有 C++ 对象（支持 rename/alias/skip_deserialize/enum）
    template<class T>
    inline bool from_data(T& out, const Data& root, Reporter rep = Reporter()) {
        return internal::from_data_impl(out, root, rep);
    }

    /// 从 alib0::Data 树构造并反序列化 C++ 对象
    template<class T>
    [[nodiscard]] inline T from_data(const Data& root, Reporter rep = Reporter()) {
        T obj {};
        (void)from_data(obj, root, rep);
        return obj;
    }

    /// 由 C++ 类型及其 [[=alib0::attr::...]] 注解自动生成统一 Validator DSL Schema
    template<class T>
    [[nodiscard]] inline Data generate_schema(
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) {
        return internal::generate_schema_impl<T>(mr);
    }

}

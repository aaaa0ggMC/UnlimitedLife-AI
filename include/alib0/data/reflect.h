#pragma once

#include <alib0/data/attributes.h>
#include <alib0/data/kernel.h>
#include <alib0/data/validator.h>
#include <alib0/reflect.h>

#include <algorithm>
#include <array>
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
        template<std::size_t... Ns> struct IsAliasAttr<attr::alias<Ns...>> : std::true_type {};

        template<class T> struct IsRuleAttr : std::false_type {};
        template<std::size_t N> struct IsRuleAttr<attr::rule<N>> : std::true_type {};

        template<class T> struct IsCheckAttr : std::false_type {};
        template<std::size_t M, std::size_t... As> struct IsCheckAttr<attr::check<M, As...>> : std::true_type {};

        template<class T> struct IsDefaultValAttr : std::false_type {};
        template<class U> struct IsDefaultValAttr<attr::default_val<U>> : std::true_type {};

        template<class T> struct IsElementAttr : std::false_type {};
        template<class... As> struct IsElementAttr<attr::element_attr<As...>> : std::true_type {};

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

        /// 将编译期反射实体上的注解打包为定长 std::array<std::meta::info, N>（便于 NTTP 透传）
        template<std::meta::info Entity>
        consteval auto entity_annotations_array() {
            constexpr auto span = std::define_static_array(std::meta::annotations_of(Entity));
            std::array<std::meta::info, span.size()> out {};
            if constexpr (span.size() > 0) {
                for (std::size_t i = 0; i < span.size(); ++i) {
                    out[i] = span[i];
                }
            }
            return out;
        }

        /// 编译期提取某个成员（或类）的跳过标记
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

        /// 判断成员是否可反射（有标识符且非引用类型）
        template<std::meta::info Member>
        consteval bool is_reflectable_member() {
            return std::meta::has_identifier(Member) &&
                   !std::meta::is_reference_type(std::meta::type_of(Member));
        }

        /// 从注解数组中提取 element_attr(...) 穿透注解（无则返回空数组）
        template<std::size_t N, std::array<std::meta::info, N> Anns>
        consteval auto extract_element_annotations() {
            constexpr std::size_t idx = []() consteval -> std::size_t {
                std::size_t found = N;
                std::size_t i = 0;
                template for (constexpr auto ann : Anns) {
                    using AnnT = [:std::meta::remove_cv(std::meta::type_of(ann)):];
                    if constexpr (IsElementAttr<AnnT>::value) {
                        if (found == N) {
                            found = i;
                        }
                    }
                    ++i;
                }
                return found;
            }();

            if constexpr (idx < N) {
                constexpr auto ann = Anns[idx];
                using AnnT = [:std::meta::remove_cv(std::meta::type_of(ann)):];
                constexpr auto elem = std::meta::extract<AnnT>(ann);
                return elem.to_reflections();
            } else {
                return std::array<std::meta::info, 0>{};
            }
        }

        // ==================== constexpr 字符串/数字/JSON 格式化工具 ====================

        constexpr void append_rule_part(std::string& dst, std::string_view part) {
            if (part.empty()) return;
            if (!dst.empty()) dst.append(" | ");
            dst.append(part);
        }

        constexpr void append_uint_str(std::string& dst, std::uint64_t v) {
            char buf[32] {};
            std::size_t len = 0;
            do {
                buf[len++] = static_cast<char>('0' + (v % 10));
                v /= 10;
            } while (v != 0);
            while (len > 0) {
                dst.push_back(buf[--len]);
            }
        }

        constexpr void append_int_str(std::string& dst, std::int64_t v) {
            if (v < 0) {
                dst.push_back('-');
                const std::uint64_t mag = static_cast<std::uint64_t>(-(v + 1)) + 1u;
                append_uint_str(dst, mag);
            } else {
                append_uint_str(dst, static_cast<std::uint64_t>(v));
            }
        }

        constexpr void append_double_str(std::string& dst, double v) {
            if (v == 0.0) {
                dst.push_back('0');
                return;
            }
            if (v < 0.0) {
                dst.push_back('-');
                v = -v;
            }
            // 整数范围内精确无小数点输出
            if (v < 9007199254740992.0) {
                const auto iv = static_cast<std::uint64_t>(v);
                if (static_cast<double>(iv) == v) {
                    append_uint_str(dst, iv);
                    return;
                }
                append_uint_str(dst, iv);
                double frac = v - static_cast<double>(iv);
                constexpr std::uint64_t scale = 1000000000ULL;
                std::uint64_t scaled = static_cast<std::uint64_t>(frac * static_cast<double>(scale) + 0.5);
                if (scaled >= scale) {
                    // 进位修正：退回并重排整数部分
                    dst.clear();
                    append_uint_str(dst, iv + 1);
                    return;
                }
                if (scaled > 0) {
                    dst.push_back('.');
                    char fbuf[9] {};
                    for (int i = 8; i >= 0; --i) {
                        fbuf[i] = static_cast<char>('0' + (scaled % 10));
                        scaled /= 10;
                    }
                    std::size_t end = 9;
                    while (end > 0 && fbuf[end - 1] == '0') {
                        --end;
                    }
                    dst.append(fbuf, end);
                }
                return;
            }
            // 超大浮点数回退到科学计数法
            int exp10 = 0;
            while (v >= 10.0) {
                v /= 10.0;
                ++exp10;
            }
            append_double_str(dst, v);
            dst.push_back('e');
            dst.push_back('+');
            append_int_str(dst, exp10);
        }

        constexpr void append_json_string(std::string& dst, std::string_view s) {
            dst.push_back('"');
            for (unsigned char c : s) {
                switch (c) {
                case '"':  dst.append("\\\""); break;
                case '\\': dst.append("\\\\"); break;
                case '\b': dst.append("\\b");  break;
                case '\f': dst.append("\\f");  break;
                case '\n': dst.append("\\n");  break;
                case '\r': dst.append("\\r");  break;
                case '\t': dst.append("\\t");  break;
                default:
                    if (c < 0x20) {
                        constexpr char hex[] = "0123456789abcdef";
                        dst.append("\\u00");
                        dst.push_back(hex[(c >> 4) & 0xF]);
                        dst.push_back(hex[c & 0xF]);
                    } else {
                        dst.push_back(static_cast<char>(c));
                    }
                    break;
                }
            }
            dst.push_back('"');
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
            constexpr std::size_t member_count = members.size();
            if constexpr (member_count > 0) {
                out_obj.reserve(out_obj.size() + member_count);
            }
            template for (constexpr auto member : members) {
                if constexpr (is_reflectable_member<member>() && !entity_has_skip<member>(attr::Scope::Serialize)) {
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

                    if constexpr (std::is_enum_v<FieldT>) {
                        out_obj[key] = enum_name(field);
                    } else if constexpr (IsDataValue<FieldT>) {
                        out_obj[key] = field;
                    } else {
                        Data child = to_data_impl(field, mr);
                        out_obj[key].rewrite(std::move(child));
                    }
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
                    const Data* matched = nullptr;
                    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                        ((matched == nullptr ? (matched = obj.at_ptr(val.template get<Is>())) : nullptr), ...);
                    }(std::make_index_sequence<AnnT::count>{});
                    if (matched != nullptr) {
                        return matched;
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
                if constexpr (is_reflectable_member<member>() && !entity_has_skip<member>(attr::Scope::Deserialize)) {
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

        // ==================== 共享 constexpr 注解规则拼接 ====================

        template<std::size_t N, std::array<std::meta::info, N> Anns>
        constexpr void append_rule_annotations(std::string& rules) {
            template for (constexpr auto ann : Anns) {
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
                    if constexpr (AnnT::arg_count > 0) {
                        [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                            (([&] {
                                p.append(", ");
                                append_json_string(p, v.template arg<Is>());
                            }()), ...);
                        }(std::make_index_sequence<AnnT::arg_count>{});
                    }
                    p.push_back(')');
                    append_rule_part(rules, p);
                } else if constexpr (IsRuleAttr<AnnT>::value) {
                    constexpr auto v = std::meta::extract<AnnT>(ann);
                    append_rule_part(rules, v.view());
                }
            }
        }

        template<std::size_t N, std::array<std::meta::info, N> Anns>
        inline std::optional<Data> extract_default_val_annotation(std::pmr::memory_resource* mr) {
            template for (constexpr auto ann : Anns) {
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

        template<std::size_t N, std::array<std::meta::info, N> Anns>
        constexpr bool append_default_val_json(std::string& dst) {
            bool found = false;
            template for (constexpr auto ann : Anns) {
                using AnnT = [:std::meta::remove_cv(std::meta::type_of(ann)):];
                if constexpr (IsDefaultValAttr<AnnT>::value) {
                    if (!found) {
                        constexpr auto v = std::meta::extract<AnnT>(ann);
                        using ValT = std::remove_cvref_t<decltype(v.value)>;
                        if constexpr (IsFixedString<ValT>::value) {
                            append_json_string(dst, v.value.view());
                        } else if constexpr (std::is_enum_v<ValT>) {
                            append_json_string(dst, enum_name(v.value));
                        } else if constexpr (std::same_as<ValT, bool>) {
                            dst.append(v.value ? "true" : "false");
                        } else if constexpr (std::integral<ValT>) {
                            if constexpr (std::signed_integral<ValT>) {
                                append_int_str(dst, static_cast<std::int64_t>(v.value));
                            } else {
                                append_uint_str(dst, static_cast<std::uint64_t>(v.value));
                            }
                        } else if constexpr (std::floating_point<ValT>) {
                            append_double_str(dst, static_cast<double>(v.value));
                        } else {
                            static_assert(!sizeof(ValT), "Unsupported default_val type for consteval schema JSON");
                        }
                        found = true;
                    }
                }
            }
            return found;
        }

        // ==================== 运行期 generate_schema<T>() 实现（返回 Data 树） ====================

        template<
            class T,
            std::size_t N = 0,
            std::array<std::meta::info, N> Anns = {},
            bool ForceOptional = false
        >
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
                if constexpr (is_reflectable_member<member>() && !entity_has_skip<member>(attr::Scope::Schema)) {
                    constexpr std::string_view key = member_mapped_name<member>();
                    using FieldT = [:std::meta::remove_cvref(std::meta::type_of(member)):];
                    constexpr auto member_anns = entity_annotations_array<member>();
                    obj[key].rewrite(generate_schema_impl<FieldT, member_anns.size(), member_anns, false>(mr));
                }
            }
        }

        template<class T, std::size_t N, std::array<std::meta::info, N> Anns, bool ForceOptional>
        inline Data generate_schema_impl(std::pmr::memory_resource* mr) {
            using U = std::remove_cvref_t<T>;

            if constexpr (IsStdOptional<U>::value) {
                using Inner = typename U::value_type;
                return generate_schema_impl<Inner, N, Anns, true>(mr);
            }

            if constexpr (IsStdArray<U>::value) {
                using ElemT = typename U::value_type;
                constexpr std::size_t Len = std::tuple_size_v<U>;
                constexpr auto elem_anns = extract_element_annotations<N, Anns>();
                Data out(mr);
                auto& arr = out.set_array();
                arr.reserve(Len + 1);
                arr.push_back(data_schema_tuple_key);
                for (std::size_t i = 0; i < Len; ++i) {
                    arr.push_back(generate_schema_impl<ElemT, elem_anns.size(), elem_anns, false>(mr));
                }
                return out;
            }

            if constexpr (IsDataDynamicSeq<U>) {
                using ElemT = std::ranges::range_value_t<U>;
                constexpr auto elem_anns = extract_element_annotations<N, Anns>();
                Data out(mr);
                auto& arr = out.set_array();
                arr.push_back(data_schema_list_key);
                std::string list_rules;
                append_rule_annotations<N, Anns>(list_rules);
                if constexpr (ForceOptional) {
                    if (list_rules.find("optional") == std::string::npos) {
                        append_rule_part(list_rules, "optional");
                    }
                }
                if (!list_rules.empty()) {
                    arr.push_back(std::string_view(list_rules));
                }
                arr.push_back(generate_schema_impl<ElemT, elem_anns.size(), elem_anns, false>(mr));
                return out;
            }

            if constexpr (IsDataMapLike<U>) {
                std::string rules = "object";
                append_rule_annotations<N, Anns>(rules);
                if constexpr (ForceOptional) {
                    if (rules.find("optional") == std::string::npos) {
                        append_rule_part(rules, "optional");
                    }
                }
                return Data(std::string_view(rules), mr);
            }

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
                append_rule_annotations<N, Anns>(rules);
                if constexpr (ForceOptional) {
                    if (rules.find("optional") == std::string::npos) {
                        append_rule_part(rules, "optional");
                    }
                }
                if (auto def = extract_default_val_annotation<N, Anns>(mr)) {
                    Data out(mr);
                    auto& arr = out.set_array();
                    arr.push_back(std::string_view(rules));
                    arr.push_back(std::move(*def));
                    return out;
                }
                return Data(std::string_view(rules), mr);
            }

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
                append_rule_annotations<N, Anns>(rules);
                if constexpr (ForceOptional) {
                    if (rules.find("optional") == std::string::npos) {
                        append_rule_part(rules, "optional");
                    }
                }
                if (auto def = extract_default_val_annotation<N, Anns>(mr)) {
                    Data out(mr);
                    auto& arr = out.set_array();
                    arr.push_back(std::string_view(rules));
                    arr.push_back(std::move(*def));
                    return out;
                }
                return Data(std::string_view(rules), mr);
            }

            if constexpr (std::meta::is_class_type(^^U)) {
                Data out(mr);
                auto& obj = out.set_object();
                std::string self_rules;
                constexpr auto class_anns = entity_annotations_array<std::meta::dealias(^^U)>();
                append_rule_annotations<class_anns.size(), class_anns>(self_rules);
                append_rule_annotations<N, Anns>(self_rules);
                if constexpr (ForceOptional) {
                    if (self_rules.find("optional") == std::string::npos) {
                        append_rule_part(self_rules, "optional");
                    }
                }
                if (!self_rules.empty()) {
                    obj[data_schema_self_key] = std::string_view(self_rules);
                }
                generate_schema_class_members<U>(obj, mr);
                return out;
            }

            return Data("any", mr);
        }

        // ==================== 编译期 consteval generate_schema_json<T>() 实现 ====================

        template<
            class T,
            std::size_t N = 0,
            std::array<std::meta::info, N> Anns = {},
            bool ForceOptional = false
        >
        consteval void append_schema_json_impl(std::string& out);

        template<class ClassT>
        consteval void append_schema_json_class_members(std::string& out, bool& first) {
            constexpr auto access = std::meta::access_context::unchecked();

            static constexpr auto bases = std::define_static_array(std::meta::bases_of(^^ClassT, access));
            template for (constexpr auto base : bases) {
                using BaseT = [:std::meta::type_of(base):];
                append_schema_json_class_members<BaseT>(out, first);
            }

            static constexpr auto members = std::define_static_array(std::meta::nonstatic_data_members_of(^^ClassT, access));
            template for (constexpr auto member : members) {
                if constexpr (is_reflectable_member<member>() && !entity_has_skip<member>(attr::Scope::Schema)) {
                    if (!first) out.push_back(',');
                    first = false;
                    constexpr std::string_view key = member_mapped_name<member>();
                    append_json_string(out, key);
                    out.push_back(':');
                    using FieldT = [:std::meta::remove_cvref(std::meta::type_of(member)):];
                    constexpr auto member_anns = entity_annotations_array<member>();
                    append_schema_json_impl<FieldT, member_anns.size(), member_anns, false>(out);
                }
            }
        }

        template<class T, std::size_t N, std::array<std::meta::info, N> Anns, bool ForceOptional>
        consteval void append_schema_json_impl(std::string& out) {
            using U = std::remove_cvref_t<T>;

            if constexpr (IsStdOptional<U>::value) {
                using Inner = typename U::value_type;
                append_schema_json_impl<Inner, N, Anns, true>(out);
                return;
            }

            if constexpr (IsStdArray<U>::value) {
                using ElemT = typename U::value_type;
                constexpr std::size_t Len = std::tuple_size_v<U>;
                constexpr auto elem_anns = extract_element_annotations<N, Anns>();
                out.push_back('[');
                append_json_string(out, data_schema_tuple_key);
                for (std::size_t i = 0; i < Len; ++i) {
                    out.push_back(',');
                    append_schema_json_impl<ElemT, elem_anns.size(), elem_anns, false>(out);
                }
                out.push_back(']');
                return;
            }

            if constexpr (IsDataDynamicSeq<U>) {
                using ElemT = std::ranges::range_value_t<U>;
                constexpr auto elem_anns = extract_element_annotations<N, Anns>();
                out.push_back('[');
                append_json_string(out, data_schema_list_key);
                std::string list_rules;
                append_rule_annotations<N, Anns>(list_rules);
                if constexpr (ForceOptional) {
                    if (list_rules.find("optional") == std::string::npos) {
                        append_rule_part(list_rules, "optional");
                    }
                }
                if (!list_rules.empty()) {
                    out.push_back(',');
                    append_json_string(out, list_rules);
                }
                out.push_back(',');
                append_schema_json_impl<ElemT, elem_anns.size(), elem_anns, false>(out);
                out.push_back(']');
                return;
            }

            if constexpr (IsDataMapLike<U>) {
                std::string rules = "object";
                append_rule_annotations<N, Anns>(rules);
                if constexpr (ForceOptional) {
                    if (rules.find("optional") == std::string::npos) {
                        append_rule_part(rules, "optional");
                    }
                }
                append_json_string(out, rules);
                return;
            }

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
                append_rule_annotations<N, Anns>(rules);
                if constexpr (ForceOptional) {
                    if (rules.find("optional") == std::string::npos) {
                        append_rule_part(rules, "optional");
                    }
                }
                std::string def_json;
                if (append_default_val_json<N, Anns>(def_json)) {
                    out.push_back('[');
                    append_json_string(out, rules);
                    out.push_back(',');
                    out.append(def_json);
                    out.push_back(']');
                } else {
                    append_json_string(out, rules);
                }
                return;
            }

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
                append_rule_annotations<N, Anns>(rules);
                if constexpr (ForceOptional) {
                    if (rules.find("optional") == std::string::npos) {
                        append_rule_part(rules, "optional");
                    }
                }
                std::string def_json;
                if (append_default_val_json<N, Anns>(def_json)) {
                    out.push_back('[');
                    append_json_string(out, rules);
                    out.push_back(',');
                    out.append(def_json);
                    out.push_back(']');
                } else {
                    append_json_string(out, rules);
                }
                return;
            }

            if constexpr (std::meta::is_class_type(^^U)) {
                out.push_back('{');
                bool first = true;
                std::string self_rules;
                constexpr auto class_anns = entity_annotations_array<std::meta::dealias(^^U)>();
                append_rule_annotations<class_anns.size(), class_anns>(self_rules);
                append_rule_annotations<N, Anns>(self_rules);
                if constexpr (ForceOptional) {
                    if (self_rules.find("optional") == std::string::npos) {
                        append_rule_part(self_rules, "optional");
                    }
                }
                if (!self_rules.empty()) {
                    append_json_string(out, data_schema_self_key);
                    out.push_back(':');
                    append_json_string(out, self_rules);
                    first = false;
                }
                append_schema_json_class_members<U>(out, first);
                out.push_back('}');
                return;
            }

            append_json_string(out, "any");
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

    /// 由 C++ 类型及其 [[=alib0::attr::...]] 注解自动生成统一 Validator DSL Schema（Data 树）
    template<class T>
    [[nodiscard]] inline Data generate_schema(
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) {
        return internal::generate_schema_impl<T>(mr);
    }

    /// 编译期（consteval）直接生成紧凑 JSON Schema 字符串并冻结至静态只读区（运行时 0 ns / 0 堆分配）
    template<class T>
    [[nodiscard]] consteval std::string_view generate_schema_json() {
        std::string json;
        internal::append_schema_json_impl<T>(json);
        return std::define_static_string(json);
    }

    /// 编译期预生成的静态 JSON Schema 视图常量
    template<class T>
    inline constexpr std::string_view schema_json_v = generate_schema_json<T>();

}

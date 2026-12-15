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

        /// 安全读取实体标识符（套 consteval lambda 捕获 std::meta::exception，防止静默退化到运行时）
        template<std::meta::info Entity>
        consteval std::string_view safe_identifier_of() {
            return []() consteval -> std::string_view {
                try {
                    return std::meta::identifier_of(Entity);
                } catch (const std::meta::exception&) {
                    return std::string_view{};
                }
            }();
        }

        /// 判断成员是否可反射（有标识符且非引用类型）
        template<std::meta::info Member>
        consteval bool is_reflectable_member() {
            return []() consteval -> bool {
                try {
                    return std::meta::has_identifier(Member) &&
                           !std::meta::is_reference_type(std::meta::type_of(Member));
                } catch (const std::meta::exception&) {
                    return false;
                }
            }();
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

        // ==================== 编译期 consteval generate_schema<T>() 实现 ====================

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

        // ==================== 编译期 consteval compile_schema<T>() 实现（直出 .rodata StaticSchema） ====================

        consteval void fail_static_schema_compile(const char* msg) {
            throw msg;
        }

        consteval StaticStrSlice freeze_static_str(std::string_view sv) {
            if (sv.empty()) return {};
            auto sp = std::define_static_array(sv);
            return StaticStrSlice{sp.data(), sp.size()};
        }

        template<class T>
        consteval StaticSlice<T> freeze_static_vec(const std::vector<T>& v) {
            if (v.empty()) return {};
            auto sp = std::define_static_array(v);
            return StaticSlice<T>{sp.data(), sp.size()};
        }

        consteval bool is_dsl_ws(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n';
        }

        consteval std::string to_lower_dsl(std::string_view sv) {
            std::string out;
            out.reserve(sv.size());
            for (char c : sv) {
                if (c >= 'A' && c <= 'Z') out.push_back(static_cast<char>(c - 'A' + 'a'));
                else out.push_back(c);
            }
            return out;
        }

        consteval std::optional<TypeConstraint> parse_static_type_name(std::string_view lower) noexcept {
            if (lower == "any")    return TypeConstraint::Any;
            if (lower == "null")   return TypeConstraint::Null;
            if (lower == "value")  return TypeConstraint::Value;
            if (lower == "string") return TypeConstraint::String;
            if (lower == "int" || lower == "integer") return TypeConstraint::Int;
            if (lower == "float" || lower == "double" || lower == "number") return TypeConstraint::Float;
            if (lower == "bool" || lower == "boolean") return TypeConstraint::Bool;
            if (lower == "array" || lower == "list") return TypeConstraint::Array;
            if (lower == "object" || lower == "map") return TypeConstraint::Object;
            return std::nullopt;
        }

        consteval std::optional<double> parse_consteval_double(std::string_view sv) noexcept {
            if (sv.empty()) return std::nullopt;
            std::size_t i = 0;
            bool neg = false;
            if (sv[i] == '-') {
                neg = true;
                ++i;
            } else if (sv[i] == '+') {
                ++i;
            }
            if (i >= sv.size()) return std::nullopt;

            double val = 0.0;
            bool has_digit = false;
            while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
                val = val * 10.0 + static_cast<double>(sv[i] - '0');
                has_digit = true;
                ++i;
            }
            if (i < sv.size() && sv[i] == '.') {
                ++i;
                double place = 0.1;
                while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
                    val += static_cast<double>(sv[i] - '0') * place;
                    place *= 0.1;
                    has_digit = true;
                    ++i;
                }
            }
            if (!has_digit) return std::nullopt;
            if (i < sv.size() && (sv[i] == 'e' || sv[i] == 'E')) {
                ++i;
                bool exp_neg = false;
                if (i < sv.size() && (sv[i] == '-' || sv[i] == '+')) {
                    exp_neg = (sv[i] == '-');
                    ++i;
                }
                int exp_val = 0;
                bool has_exp = false;
                while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
                    exp_val = exp_val * 10 + (sv[i] - '0');
                    has_exp = true;
                    ++i;
                }
                if (!has_exp) return std::nullopt;
                double factor = 1.0;
                for (int e = 0; e < exp_val; ++e) {
                    factor *= 10.0;
                }
                val = exp_neg ? (val / factor) : (val * factor);
            }
            if (i != sv.size()) return std::nullopt;
            return neg ? -val : val;
        }

        struct ConstevalNodeDraft {
            TypeConstraint type = TypeConstraint::Any;
            bool required = true;
            bool override_conflict = false;
            bool strict_object = false;
            bool is_tuple = false;
            bool has_min = false;
            bool has_max = false;
            double min_bound = 0.0;
            double max_bound = 0.0;
            StaticDefaultValue default_value {};
            std::vector<StaticStrSlice> enums;
            std::vector<StaticCheckCall> checks;
            std::vector<StaticChildEntry> children;
            std::vector<std::uint32_t> array_subs;
        };

        consteval void apply_static_rule_expr(std::string_view expr, ConstevalNodeDraft& draft) {
            std::size_t pos = 0;
            while (pos < expr.size()) {
                while (pos < expr.size() && (is_dsl_ws(expr[pos]) || expr[pos] == '|')) {
                    ++pos;
                }
                if (pos >= expr.size()) break;

                std::string name;
                while (pos < expr.size() && !is_dsl_ws(expr[pos]) && expr[pos] != '|' && expr[pos] != '(') {
                    name.push_back(expr[pos++]);
                }
                if (name.empty()) {
                    fail_static_schema_compile("alib0::compile_schema: unexpected '(' in rule expression");
                }
                while (pos < expr.size() && is_dsl_ws(expr[pos])) {
                    ++pos;
                }

                bool has_args = false;
                std::vector<std::string> args;
                if (pos < expr.size() && expr[pos] == '(') {
                    has_args = true;
                    ++pos;
                    bool closed = false;
                    while (pos < expr.size()) {
                        while (pos < expr.size() && (is_dsl_ws(expr[pos]) || expr[pos] == ',')) {
                            ++pos;
                        }
                        if (pos >= expr.size()) break;
                        if (expr[pos] == ')') {
                            ++pos;
                            closed = true;
                            break;
                        }
                        std::string tok;
                        if (expr[pos] == '"' || expr[pos] == '\'') {
                            const char q = expr[pos++];
                            bool end_q = false;
                            while (pos < expr.size()) {
                                const char c = expr[pos++];
                                if (c == '\\' && pos < expr.size()) {
                                    const char esc = expr[pos++];
                                    switch (esc) {
                                    case 'n': tok.push_back('\n'); break;
                                    case 'r': tok.push_back('\r'); break;
                                    case 't': tok.push_back('\t'); break;
                                    default:  tok.push_back(esc);  break;
                                    }
                                    continue;
                                }
                                if (c == q) {
                                    end_q = true;
                                    break;
                                }
                                tok.push_back(c);
                            }
                            if (!end_q) {
                                fail_static_schema_compile("alib0::compile_schema: unterminated string in rule()");
                            }
                        } else {
                            while (pos < expr.size() && !is_dsl_ws(expr[pos]) && expr[pos] != ',' && expr[pos] != ')') {
                                tok.push_back(expr[pos++]);
                            }
                        }
                        args.push_back(std::move(tok));
                    }
                    if (!closed) {
                        fail_static_schema_compile("alib0::compile_schema: unclosed '(' in rule()");
                    }
                }

                const std::string lower = to_lower_dsl(name);
                if (!has_args) {
                    if (auto tc = parse_static_type_name(lower)) {
                        draft.type = *tc;
                    } else if (lower == "required") {
                        draft.required = true;
                    } else if (lower == "optional") {
                        draft.required = false;
                    } else if (lower == "override" || lower == "override_conflict") {
                        draft.override_conflict = true;
                    } else if (lower == "strict") {
                        draft.strict_object = true;
                    } else {
                        fail_static_schema_compile("alib0::compile_schema: unknown directive in attr::rule");
                    }
                } else if (lower == "type") {
                    if (args.size() != 1) {
                        fail_static_schema_compile("alib0::compile_schema: type() expects 1 argument");
                    }
                    auto tc = parse_static_type_name(to_lower_dsl(args[0]));
                    if (!tc.has_value()) {
                        fail_static_schema_compile("alib0::compile_schema: unknown type in type()");
                    }
                    draft.type = *tc;
                } else if (lower == "min") {
                    if (args.size() != 1) fail_static_schema_compile("alib0::compile_schema: min() expects 1 argument");
                    auto v = parse_consteval_double(args[0]);
                    if (!v.has_value()) fail_static_schema_compile("alib0::compile_schema: invalid number in min()");
                    draft.has_min = true;
                    draft.min_bound = *v;
                } else if (lower == "max") {
                    if (args.size() != 1) fail_static_schema_compile("alib0::compile_schema: max() expects 1 argument");
                    auto v = parse_consteval_double(args[0]);
                    if (!v.has_value()) fail_static_schema_compile("alib0::compile_schema: invalid number in max()");
                    draft.has_max = true;
                    draft.max_bound = *v;
                } else if (lower == "range") {
                    if (args.size() != 2) fail_static_schema_compile("alib0::compile_schema: range() expects 2 arguments");
                    auto lo = parse_consteval_double(args[0]);
                    auto hi = parse_consteval_double(args[1]);
                    if (!lo.has_value() || !hi.has_value()) fail_static_schema_compile("alib0::compile_schema: invalid number in range()");
                    draft.has_min = true;
                    draft.has_max = true;
                    draft.min_bound = *lo;
                    draft.max_bound = *hi;
                } else if (lower == "enum") {
                    if (args.empty()) fail_static_schema_compile("alib0::compile_schema: enum() requires >= 1 item");
                    if (draft.type == TypeConstraint::Any || draft.type == TypeConstraint::Value) {
                        draft.type = TypeConstraint::String;
                    }
                    for (const auto& item : args) {
                        draft.enums.push_back(freeze_static_str(item));
                    }
                } else if (lower == "check" || lower == "validate") {
                    if (args.empty()) fail_static_schema_compile("alib0::compile_schema: check() requires method name");
                    std::vector<StaticStrSlice> call_args;
                    for (std::size_t i = 1; i < args.size(); ++i) {
                        call_args.push_back(freeze_static_str(args[i]));
                    }
                    draft.checks.push_back(StaticCheckCall{
                        freeze_static_str(args[0]),
                        freeze_static_vec(call_args)
                    });
                } else {
                    fail_static_schema_compile("alib0::compile_schema: unknown parameterized directive in attr::rule");
                }
            }
        }

        template<std::size_t N, std::array<std::meta::info, N> Anns>
        consteval void apply_static_annotations(ConstevalNodeDraft& draft) {
            template for (constexpr auto ann : Anns) {
                using AnnT = [:std::meta::remove_cv(std::meta::type_of(ann)):];
                if constexpr (std::same_as<AnnT, attr::OptionalTag>) {
                    draft.required = false;
                } else if constexpr (std::same_as<AnnT, attr::RequiredTag>) {
                    draft.required = true;
                } else if constexpr (std::same_as<AnnT, attr::OverrideConflictTag>) {
                    draft.override_conflict = true;
                } else if constexpr (std::same_as<AnnT, attr::StrictTag>) {
                    draft.strict_object = true;
                } else if constexpr (std::same_as<AnnT, attr::min>) {
                    constexpr auto v = std::meta::extract<attr::min>(ann);
                    draft.has_min = true;
                    draft.min_bound = v.value;
                } else if constexpr (std::same_as<AnnT, attr::max>) {
                    constexpr auto v = std::meta::extract<attr::max>(ann);
                    draft.has_max = true;
                    draft.max_bound = v.value;
                } else if constexpr (std::same_as<AnnT, attr::range>) {
                    constexpr auto v = std::meta::extract<attr::range>(ann);
                    draft.has_min = true;
                    draft.has_max = true;
                    draft.min_bound = v.lo;
                    draft.max_bound = v.hi;
                } else if constexpr (IsCheckAttr<AnnT>::value) {
                    constexpr auto v = std::meta::extract<AnnT>(ann);
                    std::vector<StaticStrSlice> call_args;
                    if constexpr (AnnT::arg_count > 0) {
                        [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                            (call_args.push_back(freeze_static_str(v.template arg<Is>())), ...);
                        }(std::make_index_sequence<AnnT::arg_count>{});
                    }
                    draft.checks.push_back(StaticCheckCall{
                        freeze_static_str(v.method.view()),
                        freeze_static_vec(call_args)
                    });
                } else if constexpr (IsRuleAttr<AnnT>::value) {
                    constexpr auto v = std::meta::extract<AnnT>(ann);
                    apply_static_rule_expr(v.view(), draft);
                } else if constexpr (IsDefaultValAttr<AnnT>::value) {
                    constexpr auto v = std::meta::extract<AnnT>(ann);
                    using ValT = std::remove_cvref_t<decltype(v.value)>;
                    if constexpr (IsFixedString<ValT>::value) {
                        draft.default_value.kind = StaticDefaultKind::String;
                        draft.default_value.str_val = freeze_static_str(v.value.view());
                    } else if constexpr (std::is_enum_v<ValT>) {
                        draft.default_value.kind = StaticDefaultKind::String;
                        draft.default_value.str_val = freeze_static_str(enum_name(v.value));
                    } else if constexpr (std::same_as<ValT, bool>) {
                        draft.default_value.kind = StaticDefaultKind::Bool;
                        draft.default_value.bool_val = v.value;
                    } else if constexpr (std::integral<ValT>) {
                        draft.default_value.kind = StaticDefaultKind::Int;
                        draft.default_value.int_val = static_cast<std::int64_t>(v.value);
                    } else if constexpr (std::floating_point<ValT>) {
                        draft.default_value.kind = StaticDefaultKind::Float;
                        draft.default_value.float_val = static_cast<double>(v.value);
                    } else {
                        static_assert(!sizeof(ValT), "Unsupported default_val type for compile_schema");
                    }
                }
            }
        }

        consteval StaticSchemaNode finalize_static_node(ConstevalNodeDraft& draft) {
            if (draft.has_min && draft.has_max && draft.min_bound > draft.max_bound) {
                fail_static_schema_compile("alib0::compile_schema: min bound is greater than max bound");
            }
            if (draft.default_value.has_value()) {
                bool type_ok = false;
                switch (draft.type) {
                case TypeConstraint::Any:
                case TypeConstraint::Value:  type_ok = true; break;
                case TypeConstraint::Bool:   type_ok = (draft.default_value.kind == StaticDefaultKind::Bool); break;
                case TypeConstraint::Int:    type_ok = (draft.default_value.kind == StaticDefaultKind::Int); break;
                case TypeConstraint::Float:  type_ok = (draft.default_value.kind == StaticDefaultKind::Float || draft.default_value.kind == StaticDefaultKind::Int); break;
                case TypeConstraint::String: type_ok = (draft.default_value.kind == StaticDefaultKind::String); break;
                default: type_ok = false; break;
                }
                if (!type_ok) {
                    fail_static_schema_compile("alib0::compile_schema: default_val type does not match field type");
                }
                if (!draft.enums.empty()) {
                    bool in_enum = false;
                    if (draft.default_value.kind == StaticDefaultKind::String) {
                        const std::string_view dv = draft.default_value.str_val.view();
                        for (const auto& e : draft.enums) {
                            if (e.view() == dv) {
                                in_enum = true;
                                break;
                            }
                        }
                    }
                    if (!in_enum) {
                        fail_static_schema_compile("alib0::compile_schema: default_val is not in enum set");
                    }
                }
            }

            // 按 key 字典序排序 children，供运行期 strict_object 二分查找
            std::ranges::sort(draft.children, [](const StaticChildEntry& a, const StaticChildEntry& b) {
                return a.key.view() < b.key.view();
            });
            for (std::size_t i = 1; i < draft.children.size(); ++i) {
                if (draft.children[i - 1].key.view() == draft.children[i].key.view()) {
                    fail_static_schema_compile("alib0::compile_schema: duplicate field key in reflected struct");
                }
            }

            StaticSchemaNode out {};
            out.type = draft.type;
            out.required = draft.required;
            out.override_conflict = draft.override_conflict;
            out.strict_object = draft.strict_object;
            out.is_tuple = draft.is_tuple;
            out.has_min = draft.has_min;
            out.has_max = draft.has_max;
            out.min_bound = draft.min_bound;
            out.max_bound = draft.max_bound;
            out.default_value = draft.default_value;
            out.enums = freeze_static_vec(draft.enums);
            out.checks = freeze_static_vec(draft.checks);
            out.children = freeze_static_vec(draft.children);
            out.array_subs = freeze_static_vec(draft.array_subs);
            return out;
        }

        struct StaticSchemaBuilder {
            std::vector<StaticSchemaNode> nodes;
        };

        template<
            class T,
            std::size_t N = 0,
            std::array<std::meta::info, N> Anns = {},
            bool ForceOptional = false
        >
        consteval std::uint32_t compile_schema_node(StaticSchemaBuilder& b);

        template<class ClassT>
        consteval void compile_schema_class_members(StaticSchemaBuilder& b, ConstevalNodeDraft& draft) {
            constexpr auto access = std::meta::access_context::unchecked();

            static constexpr auto bases = std::define_static_array(std::meta::bases_of(^^ClassT, access));
            template for (constexpr auto base : bases) {
                using BaseT = [:std::meta::type_of(base):];
                compile_schema_class_members<BaseT>(b, draft);
            }

            static constexpr auto members = std::define_static_array(std::meta::nonstatic_data_members_of(^^ClassT, access));
            template for (constexpr auto member : members) {
                if constexpr (is_reflectable_member<member>() && !entity_has_skip<member>(attr::Scope::Schema)) {
                    constexpr std::string_view key = member_mapped_name<member>();
                    using FieldT = [:std::meta::remove_cvref(std::meta::type_of(member)):];
                    constexpr auto member_anns = entity_annotations_array<member>();
                    const std::uint32_t child_idx =
                        compile_schema_node<FieldT, member_anns.size(), member_anns, false>(b);
                    draft.children.push_back(StaticChildEntry{freeze_static_str(key), child_idx});
                }
            }
        }

        template<class T, std::size_t N, std::array<std::meta::info, N> Anns, bool ForceOptional>
        consteval std::uint32_t compile_schema_node(StaticSchemaBuilder& b) {
            using U = std::remove_cvref_t<T>;

            if constexpr (IsStdOptional<U>::value) {
                using Inner = typename U::value_type;
                return compile_schema_node<Inner, N, Anns, true>(b);
            }

            const std::uint32_t my_idx = static_cast<std::uint32_t>(b.nodes.size());
            b.nodes.emplace_back();
            ConstevalNodeDraft draft {};

            if constexpr (IsStdArray<U>::value) {
                using ElemT = typename U::value_type;
                constexpr std::size_t Len = std::tuple_size_v<U>;
                constexpr auto elem_anns = extract_element_annotations<N, Anns>();
                draft.type = TypeConstraint::Array;
                draft.is_tuple = true;
                apply_static_annotations<N, Anns>(draft);
                draft.type = TypeConstraint::Array;
                if constexpr (ForceOptional) draft.required = false;
                for (std::size_t i = 0; i < Len; ++i) {
                    draft.array_subs.push_back(
                        compile_schema_node<ElemT, elem_anns.size(), elem_anns, false>(b)
                    );
                }
            } else if constexpr (IsDataDynamicSeq<U>) {
                using ElemT = std::ranges::range_value_t<U>;
                constexpr auto elem_anns = extract_element_annotations<N, Anns>();
                draft.type = TypeConstraint::Array;
                draft.is_tuple = false;
                apply_static_annotations<N, Anns>(draft);
                draft.type = TypeConstraint::Array;
                if constexpr (ForceOptional) draft.required = false;
                draft.array_subs.push_back(
                    compile_schema_node<ElemT, elem_anns.size(), elem_anns, false>(b)
                );
            } else if constexpr (IsDataMapLike<U>) {
                draft.type = TypeConstraint::Object;
                apply_static_annotations<N, Anns>(draft);
                if constexpr (ForceOptional) draft.required = false;
            } else if constexpr (std::is_enum_v<U>) {
                draft.type = TypeConstraint::String;
                static constexpr auto items = std::define_static_array(std::meta::enumerators_of(^^U));
                template for (constexpr auto e : items) {
                    draft.enums.push_back(freeze_static_str(std::meta::identifier_of(e)));
                }
                apply_static_annotations<N, Anns>(draft);
                if constexpr (ForceOptional) draft.required = false;
            } else if constexpr (IsDataValue<U>) {
                if constexpr (std::same_as<U, bool>) {
                    draft.type = TypeConstraint::Bool;
                } else if constexpr (std::integral<U>) {
                    draft.type = TypeConstraint::Int;
                } else if constexpr (std::floating_point<U>) {
                    draft.type = TypeConstraint::Float;
                } else {
                    draft.type = TypeConstraint::String;
                }
                apply_static_annotations<N, Anns>(draft);
                if constexpr (ForceOptional) draft.required = false;
            } else if constexpr (std::meta::is_class_type(^^U)) {
                draft.type = TypeConstraint::Object;
                constexpr auto class_anns = entity_annotations_array<std::meta::dealias(^^U)>();
                apply_static_annotations<class_anns.size(), class_anns>(draft);
                apply_static_annotations<N, Anns>(draft);
                if (draft.type != TypeConstraint::Any && draft.type != TypeConstraint::Object) {
                    fail_static_schema_compile("alib0::compile_schema: class type must remain Object or Any");
                }
                draft.type = TypeConstraint::Object;
                if constexpr (ForceOptional) draft.required = false;
                compile_schema_class_members<U>(b, draft);
            } else {
                draft.type = TypeConstraint::Any;
                apply_static_annotations<N, Anns>(draft);
                if constexpr (ForceOptional) draft.required = false;
            }

            b.nodes[my_idx] = finalize_static_node(draft);
            return my_idx;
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

    /// 编译期（consteval）直接生成紧凑 JSON Schema 字符串并冻结至静态只读区（运行时 0 ns / 0 堆分配）
    template<class T>
    [[nodiscard]] consteval std::string_view generate_schema() {
        std::string json;
        internal::append_schema_json_impl<T>(json);
        return std::define_static_string(json);
    }

    /// 编译期预生成的静态 JSON Schema 视图常量
    template<class T>
    inline constexpr std::string_view schema_v = generate_schema<T>();

    /// 编译期（consteval）直接编译并校验 Validator StaticSchema，固化至 .rodata（运行期 0 ns 编译、0 Schema 堆分配）
    template<class T>
    [[nodiscard]] consteval StaticSchema compile_schema() {
        return []() consteval -> StaticSchema {
            internal::StaticSchemaBuilder b;
            (void)internal::compile_schema_node<T>(b);
            return StaticSchema{internal::freeze_static_vec(b.nodes)};
        }();
    }

    /// 编译期预编译的 StaticSchema 常量（直接传入 Validator::validate(doc, compiled_schema_v<T>, rep)）
    template<class T>
    inline constexpr StaticSchema compiled_schema_v = compile_schema<T>();

}

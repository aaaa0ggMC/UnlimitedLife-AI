#pragma once

#include <alib0/data/kernel.h>
#include <alib0/error.h>
#include <alib0/internal/string_hash.h>
#include <alib0/reflect.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace alib0 {

    /// Schema 结构体自约束键名（带 $alib0_ 前缀避免与业务字段及外部 Schema 冲突）
    constexpr std::string_view data_schema_self_key = "$alib0_self";
    /// Schema 同质列表声明标记
    constexpr std::string_view data_schema_list_key = "$alib0_list";
    /// Schema 定长位置元组声明标记
    constexpr std::string_view data_schema_tuple_key = "$alib0_tuple";

    /// Validator 模块错误码（以 ErrorXX 命名便于补全）
    enum class ErrorValidator : std::int64_t {
        Ok = 0,
        SchemaSyntaxError = 6001,
        InvalidSchemaNode = 6002,
        MissingRequired = 6003,
        TypeMismatch = 6004,
        RangeViolation = 6005,
        EnumMismatch = 6006,
        UnknownKey = 6007,
        TupleSizeMismatch = 6008,
        CustomCheckFailed = 6009,
        MissingCheckMethod = 6010
    };

    /// Schema 节点类型约束
    enum class TypeConstraint : std::uint8_t {
        Any = 0,
        Null = 1,
        Value = 2,
        String = 3,
        Int = 4,
        Float = 5,
        Bool = 6,
        Array = 7,
        Object = 8
    };

    [[nodiscard]] inline constexpr std::string_view type_constraint_name(TypeConstraint t) noexcept {
        return enum_name(t);
    }

    /// 校验行为选项
    struct ValidateOptions {
        /// 为 true 时跳过缺失必填键检查（适合 C++ 结构体默认值兜底场景）
        bool ignore_missing = false;
        /// 为 true 时遇到首个错误立即停止；false 则收集全部错误
        bool stop_on_first = false;
    };

    // ==================== 编译期固化静态 Schema（StructuralType，驻留 .rodata） ====================

    /// 满足 StructuralType 的只读字符串切片（用于 std::define_static_array 嵌套固化）
    struct StaticStrSlice {
        const char* ptr = nullptr;
        std::size_t len = 0;

        [[nodiscard]] constexpr std::string_view view() const noexcept {
            return ptr != nullptr ? std::string_view(ptr, len) : std::string_view{};
        }
        [[nodiscard]] constexpr bool empty() const noexcept { return len == 0; }
    };

    /// 满足 StructuralType 的只读数组切片
    template<class T>
    struct StaticSlice {
        const T* ptr = nullptr;
        std::size_t len = 0;

        [[nodiscard]] constexpr std::span<const T> span() const noexcept {
            return ptr != nullptr ? std::span<const T>(ptr, len) : std::span<const T>{};
        }
        [[nodiscard]] constexpr bool empty() const noexcept { return len == 0; }
        [[nodiscard]] constexpr std::size_t size() const noexcept { return len; }
    };

    enum class StaticDefaultKind : std::uint8_t {
        None = 0,
        Bool = 1,
        Int = 2,
        Float = 3,
        String = 4
    };

    struct StaticDefaultValue {
        StaticDefaultKind kind = StaticDefaultKind::None;
        bool bool_val = false;
        std::int64_t int_val = 0;
        double float_val = 0.0;
        StaticStrSlice str_val {};

        [[nodiscard]] constexpr bool has_value() const noexcept {
            return kind != StaticDefaultKind::None;
        }

        [[nodiscard]] inline Data to_data(std::pmr::memory_resource* mr) const {
            switch (kind) {
            case StaticDefaultKind::Bool:   return Data(bool_val, mr);
            case StaticDefaultKind::Int:    return Data(int_val, mr);
            case StaticDefaultKind::Float:  return Data(float_val, mr);
            case StaticDefaultKind::String: return Data(str_val.view(), mr);
            case StaticDefaultKind::None:   return Data(mr);
            }
            return Data(mr);
        }

        /// 原地写入标量/字符串默认值，避免构造临时 Data 再移动
        inline void apply_to(Data& dst) const {
            switch (kind) {
            case StaticDefaultKind::Bool:   dst = bool_val; break;
            case StaticDefaultKind::Int:    dst = int_val; break;
            case StaticDefaultKind::Float:  dst = float_val; break;
            case StaticDefaultKind::String: dst = str_val.view(); break;
            case StaticDefaultKind::None:   dst.set_null(); break;
            }
        }
    };

    struct StaticCheckCall {
        StaticStrSlice method {};
        StaticSlice<StaticStrSlice> args {};
    };

    struct StaticChildEntry {
        StaticStrSlice key {};
        std::uint32_t node_idx = 0;
    };

    /// 编译期预编译的 Schema 节点（全扁平索引，无指针/哈希表/堆分配）
    struct StaticSchemaNode {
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
        StaticSlice<StaticStrSlice> enums {};
        StaticSlice<StaticCheckCall> checks {};
        /// 按 key 字典序编译期预排好序，支持二分查找
        StaticSlice<StaticChildEntry> children {};
        StaticSlice<std::uint32_t> array_subs {};
    };

    /// 编译期固化在 .rodata 的完整校验 Schema（nodes[0] 为根节点）
    struct StaticSchema {
        StaticSlice<StaticSchemaNode> nodes {};

        [[nodiscard]] constexpr bool empty() const noexcept { return nodes.empty(); }
        [[nodiscard]] constexpr std::size_t node_count() const noexcept { return nodes.size(); }
        [[nodiscard]] constexpr const StaticSchemaNode& root() const noexcept { return nodes.ptr[0]; }
    };

    /// 统一 DSL 的 Data Schema 校验器（编译期/加载期编译一次，运行期 const 线程安全校验）
    ///
    /// 统一 DSL 语法：
    /// - 标量规则串：`"int | required | range(1, 65535) | override"`（`|` 或空白分隔，大小写不敏感）
    /// - 带默认值：`["int | min(0)", 8080]`
    /// - 同质列表：`["$alib0_list", element_schema]` 或 `["$alib0_list", "min(1) | max(8)", element_schema]`
    /// - 定长元组：`["$alib0_tuple", elem0_schema, elem1_schema, ...]`
    /// - 对象规则：`{ "$alib0_self": "strict | min(1)", "field": ... }`
    /// - 指令集：`any|null|value|string|int|float|double|bool|array|object`、`type(T)`、
    ///           `required|optional|override|strict`、`min(N)`、`max(N)`、`range(A,B)`、
    ///           `enum(a, b, c)`、`check(fn, args...)`（别名 `validate(fn, args...)`）
    class Validator {
    public:
        using CheckFn = std::function<bool(Data& node, std::span<const std::string_view> args, Reporter rep)>;

        /// 动态 SchemaNode 池的 Hive 策略（首块 16 槽紧凑分配，避免小型 Schema 浪费内存，同时保证块内连续与指针稳定）
        static constexpr HiveOptions schema_hive_options { 1, 16, true, 16 };

        /// 自定义检查调用描述
        struct CheckCall {
            std::pmr::string method;
            std::pmr::vector<std::pmr::string> args;

            inline explicit CheckCall(std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
                : method(mr), args(mr) {}

            inline CheckCall(const CheckCall& other, std::pmr::memory_resource* mr)
                : method(other.method, mr), args(other.args, mr) {}

            CheckCall(const CheckCall&) = default;
            CheckCall(CheckCall&&) noexcept = default;
            CheckCall& operator=(const CheckCall&) = default;
            CheckCall& operator=(CheckCall&&) noexcept = default;
        };

        /// 编译后的 Schema 规则树节点
        struct SchemaNode {
            using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

            struct ChildEntry {
                std::pmr::string key;
                SchemaNode* node = nullptr;

                inline ChildEntry(std::string_view k, SchemaNode* n, std::pmr::memory_resource* mr)
                    : key(k, mr), node(n) {}
                inline ChildEntry(const ChildEntry& other, std::pmr::memory_resource* mr)
                    : key(other.key, mr), node(other.node) {}
                ChildEntry(const ChildEntry&) = default;
                ChildEntry(ChildEntry&&) noexcept = default;
                ChildEntry& operator=(const ChildEntry&) = default;
                ChildEntry& operator=(ChildEntry&&) noexcept = default;
            };

            TypeConstraint type = TypeConstraint::Any;
            bool required = true;
            bool override_conflict = false;
            bool strict_object = false;
            bool is_tuple = false;

            std::optional<double> min_bound {};
            std::optional<double> max_bound {};
            std::optional<Data> default_value {};

            std::pmr::unordered_set<
                std::pmr::string,
                internal::TransparentStringHash,
                internal::TransparentStringEqual
            > enums;

            std::pmr::vector<CheckCall> checks;

            /// 连续扁平子节点表（按 key 字典序排好序，零哈希表节点分配，支持顺序热遍历与 strict 二分查找）
            std::pmr::vector<ChildEntry> children;

            std::pmr::vector<SchemaNode*> array_subs;

            inline explicit SchemaNode(std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
                : enums(mr), checks(mr), children(mr), array_subs(mr) {}

            inline SchemaNode(const allocator_type& alloc) noexcept
                : SchemaNode(alloc.resource()) {}

            inline SchemaNode(const SchemaNode& other)
                : SchemaNode(other, other.enums.get_allocator().resource()) {}

            inline SchemaNode(const SchemaNode& other, std::pmr::memory_resource* mr)
                : type(other.type)
                , required(other.required)
                , override_conflict(other.override_conflict)
                , strict_object(other.strict_object)
                , is_tuple(other.is_tuple)
                , min_bound(other.min_bound)
                , max_bound(other.max_bound)
                , enums(other.enums, mr)
                , checks(mr)
                , children(mr)
                , array_subs(other.array_subs, mr) {
                if (other.default_value.has_value()) {
                    default_value.emplace(*other.default_value, mr);
                }
                checks.reserve(other.checks.size());
                for (const auto& c : other.checks) {
                    checks.emplace_back(c, mr);
                }
                children.reserve(other.children.size());
                for (const auto& ch : other.children) {
                    children.emplace_back(ch, mr);
                }
            }

            inline SchemaNode(const SchemaNode& other, const allocator_type& alloc)
                : SchemaNode(other, alloc.resource()) {}

            SchemaNode(SchemaNode&&) noexcept = default;
            SchemaNode& operator=(SchemaNode&&) noexcept = default;

            inline SchemaNode& operator=(const SchemaNode& other) {
                if (this == &other) {
                    return *this;
                }
                auto* mr = enums.get_allocator().resource();
                SchemaNode copy(other, mr);
                *this = std::move(copy);
                return *this;
            }

            inline void reset() noexcept {
                type = TypeConstraint::Any;
                required = true;
                override_conflict = false;
                strict_object = false;
                is_tuple = false;
                min_bound.reset();
                max_bound.reset();
                default_value.reset();
                enums.clear();
                checks.clear();
                children.clear();
                array_subs.clear();
            }
        };

        inline explicit Validator(std::pmr::memory_resource* mr = std::pmr::get_default_resource())
            : m_mr(mr), m_nodes(mr), m_checks(mr) {
            m_root = &(*m_nodes.emplace(m_mr));
        }

        Validator(const Validator&) = delete;
        Validator& operator=(const Validator&) = delete;
        Validator(Validator&&) noexcept = default;
        Validator& operator=(Validator&&) noexcept = default;

        /// 注册自定义检查钩子（供 DSL 中 `check(name, ...)` 调用）
        inline void register_check(std::string_view name, CheckFn fn) {
            m_checks.insert_or_assign(std::pmr::string(name, m_mr), std::move(fn));
        }

        /// 从 Data 文档编译 Schema（失败经由 Reporter 上报 ErrorValidator）
        bool compile(const Data& schema_doc, Reporter rep = Reporter());

        /// 从 JSON Schema 字符串编译（可直接配合编译期 `alib0::generate_schema<T>()` 使用）
        bool compile(std::string_view schema_json, Reporter rep = Reporter());

        /// 校验目标 Data（可原位注入默认值/冲突覆盖/自定义规范化；失败经由 Reporter 上报全部或首个错误）
        [[nodiscard]] bool validate(
            Data& doc,
            Reporter rep = Reporter(),
            ValidateOptions opts = ValidateOptions{}
        ) const;

        /// 直接使用编译期预编译的 StaticSchema 校验目标 Data（零 Schema 编译开销、零 Schema 堆分配）
        [[nodiscard]] bool validate(
            Data& doc,
            const StaticSchema& schema,
            Reporter rep = Reporter(),
            ValidateOptions opts = ValidateOptions{}
        ) const;

        [[nodiscard]] inline const SchemaNode& root() const noexcept { return *m_root; }
        [[nodiscard]] inline std::size_t node_count() const noexcept { return m_nodes.size(); }
        [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept { return m_mr; }

    private:
        std::pmr::memory_resource* m_mr;
        Hive<SchemaNode, schema_hive_options> m_nodes;
        SchemaNode* m_root = nullptr;
        std::pmr::unordered_map<
            std::pmr::string,
            CheckFn,
            internal::TransparentStringHash,
            internal::TransparentStringEqual
        > m_checks;
    };

}

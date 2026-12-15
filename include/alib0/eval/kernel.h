#pragma once

#include <alib0/error.h>
#include <alib0/internal/string_hash.h>

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace alib0 {

    /// Eval 模块错误码（以 ErrorXX 命名便于补全，码段 12xxx）
    enum class ErrorEval : std::int64_t {
        Ok = 0,
        ContextMismatch = 12001,  ///< 参与运算的 Symbol / Expression 所属 Context 不一致
        UnknownOperator = 12002,  ///< 执行期遇到未注册实现的运算符 ID
        InvalidSymbol = 12003,    ///< 无效符号 ID
        InvalidCacheSlot = 12004, ///< 无效缓存槽位下标
        ParseSyntaxError = 12005, ///< 表达式词法或语法错误
        UnknownFunction = 12006,  ///< 表达式引用了未注册函数
        InvalidArity = 12007,     ///< 函数或运算符参数个数不匹配
        InvalidDimension = 12008, ///< 多维求值切片或维度索引无效
        DivisionByZero = 12009    ///< 除零错误
    };

} // namespace alib0

namespace alib0::eval {

    /// 符号 / 运算符 / 槽位标识类型
    using SymbolId = std::uint32_t;
    using OpId = std::uint32_t;
    using SlotId = std::uint32_t;

    /// 无效符号或运算符 ID 哨兵（登记于 REGISTRY.md）
    inline constexpr std::uint32_t eval_invalid_id = 0;
    /// 有效符号与运算符 ID 起始基准（1-based；登记于 REGISTRY.md）
    inline constexpr std::uint32_t eval_id_base = 1;
    /// 缓存行默认预留余量（登记于 REGISTRY.md）
    inline constexpr std::uint32_t eval_cacheline_auto_expand = 4;
    /// 无效缓存槽位哨兵（登记于 REGISTRY.md）
    inline constexpr SlotId eval_invalid_slot = std::numeric_limits<SlotId>::max();

    /// 可求值标量类型概念（需支持默认构造、拷贝赋值与移动赋值；登记于 REGISTRY.md）
    template<class T>
    concept IsValueType =
        std::default_initializable<T> &&
        std::copy_constructible<T> &&
        std::movable<T> &&
        std::assignable_from<T&, const T&> &&
        std::assignable_from<T&, T&&>;

    /// 范围步进函数概念：`fn(ValueType& next_out, const ValueType& prev, const ValueType& end) -> bool`（登记于 REGISTRY.md）
    template<class Fn, class ValueType>
    concept IsEvalNextValueFn = requires(Fn&& fn, ValueType& out, const ValueType& prev, const ValueType& end) {
        { std::forward<Fn>(fn)(out, prev, end) } -> std::convertible_to<bool>;
    };

    /// 运算符操作数重排/交换策略
    enum class SwapStrategy : std::uint8_t {
        NotSwappable = 0, ///< 整体不可交换（如 pow / atan2）
        Full = 1,         ///< 整体可自由交换（如 a + b + c、a * b * c）
        ExceptFirst = 2   ///< 除首操作数外其余可交换（如 a - b - c、a / b / c）
    };

    /// 运算符元数据（名称、可追加融合性与交换策略）
    struct OpMeta {
        using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

        std::pmr::string name;
        OpId id { eval_invalid_id };
        bool m_appendable { false };
        SwapStrategy m_swappable { SwapStrategy::NotSwappable };

        explicit OpMeta(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
            : name(mem) {}

        OpMeta(const allocator_type& alloc)
            : OpMeta(alloc.resource()) {}

        OpMeta(const OpMeta& other, const allocator_type& alloc)
            : name(other.name, alloc.resource())
            , id(other.id)
            , m_appendable(other.m_appendable)
            , m_swappable(other.m_swappable) {}

        OpMeta(OpMeta&& other, const allocator_type& alloc)
            : name(std::move(other.name), alloc.resource())
            , id(other.id)
            , m_appendable(other.m_appendable)
            , m_swappable(other.m_swappable) {}

        OpMeta(const OpMeta&) = default;
        OpMeta(OpMeta&&) noexcept = default;
        OpMeta& operator=(const OpMeta&) = default;
        OpMeta& operator=(OpMeta&&) noexcept = default;

        inline OpMeta& swappable(SwapStrategy v = SwapStrategy::Full) noexcept {
            m_swappable = v;
            return *this;
        }

        inline OpMeta& appendable(bool v = true) noexcept {
            m_appendable = v;
            return *this;
        }

        [[nodiscard]] inline bool is_appendable() const noexcept { return m_appendable; }
        [[nodiscard]] inline SwapStrategy swap_strategy() const noexcept { return m_swappable; }
    };

    /// 上下文内持有的具名符号存储单元
    template<IsValueType ValueType>
    struct SymbolData {
        using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

        std::pmr::string name;
        SymbolId id { eval_invalid_id };
        ValueType value {};

        explicit SymbolData(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
            : name(mem) {}

        SymbolData(const allocator_type& alloc)
            : SymbolData(alloc.resource()) {}

        SymbolData(const SymbolData& other, const allocator_type& alloc)
            : name(other.name, alloc.resource())
            , id(other.id)
            , value(other.value) {}

        SymbolData(SymbolData&& other, const allocator_type& alloc)
            : name(std::move(other.name), alloc.resource())
            , id(other.id)
            , value(std::move(other.value)) {}

        SymbolData(const SymbolData&) = default;
        SymbolData(SymbolData&&) noexcept = default;
        SymbolData& operator=(const SymbolData&) = default;
        SymbolData& operator=(SymbolData&&) noexcept = default;
    };

    template<IsValueType ValueType>
    struct Context;

    /// 轻量符号句柄（仅持有 Context* + SymbolId，拷贝安全、绝不因符号表扩容悬垂）
    template<IsValueType ValueType = double>
    struct Symbol {
        Context<ValueType>* ctx { nullptr };
        SymbolId id { eval_invalid_id };

        constexpr Symbol() noexcept = default;
        constexpr Symbol(Context<ValueType>* c, SymbolId sid) noexcept : ctx(c), id(sid) {}

        [[nodiscard]] constexpr bool valid() const noexcept {
            return ctx != nullptr && id != eval_invalid_id;
        }

        [[nodiscard]] inline std::string_view name() const noexcept;
        [[nodiscard]] inline const ValueType& value() const noexcept;
        inline Symbol& set(ValueType v) noexcept;

        inline Symbol& operator=(ValueType v) noexcept {
            return set(std::move(v));
        }

        [[nodiscard]] constexpr bool operator==(const Symbol& rhs) const noexcept {
            return ctx == rhs.ctx && id == rhs.id;
        }
    };

    /// 延迟求值上下文：统一管理符号表与运算符元数据表
    template<IsValueType ValueType = double>
    struct Context {
        using value_type = ValueType;

        explicit Context(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
            : m_mem(mem ? mem : std::pmr::get_default_resource())
            , m_symbols(m_mem)
            , m_symbol_index(m_mem)
            , m_ops(m_mem)
            , m_op_index(m_mem) {}

        [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept {
            return m_mem;
        }

        /// 注册或获取已有符号，返回 Symbol 句柄
        [[nodiscard]] inline Symbol<ValueType> symbol(std::string_view sym_name, ValueType initial = ValueType {}) {
            if (auto it = m_symbol_index.find(sym_name); it != m_symbol_index.end()) {
                return Symbol<ValueType>(this, it->second);
            }
            const SymbolId new_id = eval_id_base + static_cast<SymbolId>(m_symbols.size());
            auto& slot = m_symbols.emplace_back();
            slot.name.assign(sym_name.data(), sym_name.size());
            slot.id = new_id;
            slot.value = std::move(initial);
            m_symbol_index.emplace(std::pmr::string(sym_name, m_mem), new_id);
            return Symbol<ValueType>(this, new_id);
        }

        [[nodiscard]] inline std::optional<Symbol<ValueType>> find_symbol(std::string_view sym_name) noexcept {
            if (auto it = m_symbol_index.find(sym_name); it != m_symbol_index.end()) {
                return Symbol<ValueType>(this, it->second);
            }
            return std::nullopt;
        }

        [[nodiscard]] inline bool has_symbol_id(SymbolId sid) const noexcept {
            return sid >= eval_id_base && (sid - eval_id_base) < m_symbols.size();
        }

        [[nodiscard]] inline SymbolData<ValueType>& symbol_data(SymbolId sid) noexcept {
            return m_symbols[sid - eval_id_base];
        }

        [[nodiscard]] inline const SymbolData<ValueType>& symbol_data(SymbolId sid) const noexcept {
            return m_symbols[sid - eval_id_base];
        }

        /// 设置符号当前值（按名查找；不存在时自动创建）
        inline Symbol<ValueType> set(std::string_view sym_name, ValueType val) {
            Symbol<ValueType> s = symbol(sym_name);
            m_symbols[s.id - eval_id_base].value = std::move(val);
            return s;
        }

        /// 注册或获取已有运算符 ID（1-based）
        [[nodiscard]] inline OpId emplace_op(std::string_view op_name) {
            if (auto it = m_op_index.find(op_name); it != m_op_index.end()) {
                return it->second;
            }
            const OpId new_id = eval_id_base + static_cast<OpId>(m_ops.size());
            auto& slot = m_ops.emplace_back();
            slot.name.assign(op_name.data(), op_name.size());
            slot.id = new_id;
            m_op_index.emplace(std::pmr::string(op_name, m_mem), new_id);
            return new_id;
        }

        [[nodiscard]] inline std::optional<OpId> find_op(std::string_view op_name) const noexcept {
            if (auto it = m_op_index.find(op_name); it != m_op_index.end()) {
                return it->second;
            }
            return std::nullopt;
        }

        [[nodiscard]] inline bool has_op_id(OpId oid) const noexcept {
            return oid >= eval_id_base && (oid - eval_id_base) < m_ops.size();
        }

        [[nodiscard]] inline OpMeta* op_meta(OpId oid) noexcept {
            if (!has_op_id(oid)) return nullptr;
            return &m_ops[oid - eval_id_base];
        }

        [[nodiscard]] inline const OpMeta* op_meta(OpId oid) const noexcept {
            if (!has_op_id(oid)) return nullptr;
            return &m_ops[oid - eval_id_base];
        }

        [[nodiscard]] inline OpMeta* op_meta(std::string_view op_name) noexcept {
            if (auto oid = find_op(op_name)) {
                return op_meta(*oid);
            }
            return nullptr;
        }

        [[nodiscard]] inline std::size_t symbol_count() const noexcept { return m_symbols.size(); }
        [[nodiscard]] inline std::size_t op_count() const noexcept { return m_ops.size(); }

    private:
        std::pmr::memory_resource* m_mem;
        std::pmr::vector<SymbolData<ValueType>> m_symbols;
        std::pmr::unordered_map<
            std::pmr::string,
            SymbolId,
            internal::TransparentStringHash,
            internal::TransparentStringEqual
        > m_symbol_index;
        std::pmr::vector<OpMeta> m_ops;
        std::pmr::unordered_map<
            std::pmr::string,
            OpId,
            internal::TransparentStringHash,
            internal::TransparentStringEqual
        > m_op_index;
    };

    template<IsValueType ValueType>
    inline std::string_view Symbol<ValueType>::name() const noexcept {
        if (!valid() || !ctx->has_symbol_id(id)) return {};
        return ctx->symbol_data(id).name;
    }

    template<IsValueType ValueType>
    inline const ValueType& Symbol<ValueType>::value() const noexcept {
        return ctx->symbol_data(id).value;
    }

    template<IsValueType ValueType>
    inline Symbol<ValueType>& Symbol<ValueType>::set(ValueType v) noexcept {
        if (valid() && ctx->has_symbol_id(id)) {
            ctx->symbol_data(id).value = std::move(v);
        }
        return *this;
    }

    /// 紧凑操作数类型标记（替代 std::variant 避免热路径 visit 开销）
    enum class OperandKind : std::uint8_t {
        Literal = 0,
        Symbol = 1,
        Slot = 2
    };

    /// 指令操作数：字面量 / 符号引用 / 缓存槽位引用
    template<IsValueType ValueType = double>
    struct Operand {
        OperandKind kind { OperandKind::Literal };
        std::uint32_t index { eval_invalid_id }; ///< SymbolId 或 SlotId
        ValueType literal {};

        constexpr Operand() noexcept = default;

        static constexpr Operand from_literal(ValueType v) noexcept {
            Operand o;
            o.kind = OperandKind::Literal;
            o.literal = std::move(v);
            return o;
        }

        static constexpr Operand from_symbol(SymbolId sid) noexcept {
            Operand o;
            o.kind = OperandKind::Symbol;
            o.index = sid;
            return o;
        }

        static constexpr Operand from_symbol(const Symbol<ValueType>& sym) noexcept {
            return from_symbol(sym.id);
        }

        static constexpr Operand from_slot(SlotId slot) noexcept {
            Operand o;
            o.kind = OperandKind::Slot;
            o.index = slot;
            return o;
        }
    };

    /// 单条计算指令：op(args...) -> cache[output_slot]
    template<IsValueType ValueType = double>
    struct Operation {
        using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

        OpId op_id { eval_invalid_id };
        SlotId output_slot { 0 };
        std::pmr::vector<Operand<ValueType>> args;

        explicit Operation(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
            : args(mem) {}

        Operation(const allocator_type& alloc)
            : Operation(alloc.resource()) {}

        Operation(const Operation& other, const allocator_type& alloc)
            : op_id(other.op_id)
            , output_slot(other.output_slot)
            , args(other.args, alloc.resource()) {}

        Operation(Operation&& other, const allocator_type& alloc)
            : op_id(other.op_id)
            , output_slot(other.output_slot)
            , args(std::move(other.args), alloc.resource()) {}

        Operation(const Operation&) = default;
        Operation(Operation&&) noexcept = default;
        Operation& operator=(const Operation&) = default;
        Operation& operator=(Operation&&) noexcept = default;
    };

    /// 可复用的扁平求值缓存行（热路径零堆分配）
    template<IsValueType ValueType = double>
    struct CacheLine {
        std::pmr::vector<ValueType> slots;
        std::pmr::vector<ValueType> input_buf;

        explicit CacheLine(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
            : slots(mem)
            , input_buf(mem) {}

        explicit CacheLine(const Context<ValueType>& ctx)
            : CacheLine(ctx.get_allocator()) {}

        inline void prepare(std::size_t slot_count) {
            if (slots.size() < slot_count) {
                slots.resize(slot_count + eval_cacheline_auto_expand, ValueType {});
            }
        }
    };

    template<IsValueType ValueType>
    struct Executor;

    /// 延迟求值表达式计算图（扁平指令序列，零递归合并与常量折叠）
    template<IsValueType ValueType = double>
    struct Expression {
        Context<ValueType>* ctx { nullptr };
        std::pmr::vector<Operation<ValueType>> ops;
        SlotId next_slot { 0 };
        Operand<ValueType> result {}; ///< 当 ops 为空时表示直接常量或单符号表达式

        explicit Expression(Context<ValueType>& c)
            : ctx(&c)
            , ops(c.get_allocator()) {}

        explicit Expression(Context<ValueType>& c, Operand<ValueType> direct)
            : ctx(&c)
            , ops(c.get_allocator())
            , result(std::move(direct)) {}

        [[nodiscard]] inline bool valid() const noexcept { return ctx != nullptr; }
        [[nodiscard]] inline bool is_direct() const noexcept { return ops.empty(); }
        [[nodiscard]] inline std::size_t op_count() const noexcept { return ops.size(); }
        [[nodiscard]] inline SlotId slot_count() const noexcept { return next_slot; }

        /// 构造常量表达式
        [[nodiscard]] static inline Expression constant(Context<ValueType>& c, ValueType v) {
            return Expression(c, Operand<ValueType>::from_literal(std::move(v)));
        }

        /// 构造单符号表达式
        [[nodiscard]] static inline Expression from_symbol(const Symbol<ValueType>& sym) {
            return Expression(*sym.ctx, Operand<ValueType>::from_symbol(sym.id));
        }

        /// 构造一条新指令表达式：op_id(args...)
        [[nodiscard]] static inline Expression make_op(
            Context<ValueType>& c,
            OpId op_id,
            std::span<const Operand<ValueType>> operands
        ) {
            Expression expr(c);
            auto& inst = expr.ops.emplace_back();
            inst.op_id = op_id;
            inst.output_slot = 0;
            inst.args.assign(operands.begin(), operands.end());
            expr.next_slot = 1;
            expr.result = Operand<ValueType>::from_slot(0);
            return expr;
        }

        [[nodiscard]] static inline Expression make_op(
            Context<ValueType>& c,
            OpId op_id,
            std::initializer_list<Operand<ValueType>> operands
        ) {
            return make_op(c, op_id, std::span<const Operand<ValueType>>(operands.begin(), operands.end()));
        }

        /// 将单个操作数（字面量或符号）附加到当前表达式的右侧（append_right=true）或左侧（append_right=false）
        /// 若尾部指令的运算符相同且允许融合（appendable / swappable），自动合并操作数减少指令数
        inline Expression& apply(
            OpId op_id,
            Operand<ValueType> rhs,
            bool append_right = true
        ) {
            if (!ctx) return *this;

            // 当前是直接常量/符号，升级为首条指令
            if (ops.empty()) {
                auto& inst = ops.emplace_back();
                inst.op_id = op_id;
                inst.output_slot = 0;
                if (append_right) {
                    inst.args.push_back(std::move(result));
                    inst.args.push_back(std::move(rhs));
                } else {
                    inst.args.push_back(std::move(rhs));
                    inst.args.push_back(std::move(result));
                }
                next_slot = 1;
                result = Operand<ValueType>::from_slot(0);
                return *this;
            }

            // 尝试基于代数属性融合到尾部同算子指令
            auto& tail = ops.back();
            const OpMeta* meta = ctx->op_meta(op_id);
            if (tail.op_id == op_id && meta != nullptr && meta->is_appendable()) {
                if (append_right) {
                    tail.args.push_back(std::move(rhs));
                    return *this;
                }
                if (meta->swap_strategy() == SwapStrategy::Full) {
                    tail.args.push_back(std::move(rhs));
                    return *this;
                }
            }

            // 无法融合：追加新指令，消费当前 result 槽位
            const SlotId out_slot = next_slot++;
            auto& inst = ops.emplace_back();
            inst.op_id = op_id;
            inst.output_slot = out_slot;
            if (append_right) {
                inst.args.push_back(result);
                inst.args.push_back(std::move(rhs));
            } else {
                inst.args.push_back(std::move(rhs));
                inst.args.push_back(result);
            }
            result = Operand<ValueType>::from_slot(out_slot);
            return *this;
        }

        /// 非递归线性合并另一条表达式：`*this = op_id(*this, rhs)`（自动重映射 rhs 缓存槽位并按需融合）
        inline bool merge(
            const Expression& rhs,
            OpId op_id,
            Reporter rep = Reporter::silent()
        ) {
            if (!ctx || !rhs.ctx || ctx != rhs.ctx) {
                rep.report(ErrorEval::ContextMismatch, "Cannot merge expressions belonging to different eval::Context instances");
                return false;
            }

            // rhs 为直接操作数：退化为 O(1) apply
            if (rhs.ops.empty()) {
                apply(op_id, rhs.result, true);
                return true;
            }

            // *this 为直接操作数：把 rhs 复制进来再在左侧套上 op_id
            if (ops.empty()) {
                const Operand<ValueType> lhs_direct = result;
                ops = rhs.ops;
                next_slot = rhs.next_slot;
                result = rhs.result;
                apply(op_id, lhs_direct, false);
                return true;
            }

            // 双方均有指令：将 rhs 指令线性拼接并按 slot_offset 重映射所有槽位引用（零递归）
            const SlotId slot_offset = next_slot;
            const Operand<ValueType> lhs_res = result;
            const std::size_t rhs_count = rhs.ops.size();
            ops.reserve(ops.size() + rhs_count + 1);

            for (std::size_t i = 0; i < rhs_count; ++i) {
                const auto& src = rhs.ops[i];
                auto& dst = ops.emplace_back();
                dst.op_id = src.op_id;
                dst.output_slot = src.output_slot + slot_offset;
                dst.args.reserve(src.args.size());
                for (const auto& arg : src.args) {
                    if (arg.kind == OperandKind::Slot) {
                        dst.args.push_back(Operand<ValueType>::from_slot(arg.index + slot_offset));
                    } else {
                        dst.args.push_back(arg);
                    }
                }
            }
            next_slot += rhs.next_slot;

            const Operand<ValueType> rhs_res = (rhs.result.kind == OperandKind::Slot)
                ? Operand<ValueType>::from_slot(rhs.result.index + slot_offset)
                : rhs.result;

            // 生成合并指令（若 lhs/rhs 尾部同属可融合全交换算子，还可做进一步融合）
            const SlotId out_slot = next_slot++;
            auto& join = ops.emplace_back();
            join.op_id = op_id;
            join.output_slot = out_slot;
            join.args.push_back(lhs_res);
            join.args.push_back(rhs_res);
            result = Operand<ValueType>::from_slot(out_slot);
            return true;
        }

        /// 迭代式常量折叠优化 Pass：将全字面量指令在编译期/准备期求值并向后续指令传播（零递归）
        bool fold_constants(const Executor<ValueType>& exec, Reporter rep = Reporter::silent());
    };

    /// 多维参数网格求值结果（支持按维度名与坐标值进行切片查询 `when(sym, val)`）
    template<IsValueType ValueType = double>
    struct DimensionalValue {
        struct DimInfo {
            using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

            SymbolId symbol_id { eval_invalid_id };
            std::pmr::string name;
            std::pmr::vector<ValueType> samples;
            std::size_t stride { 1 };

            explicit DimInfo(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
                : name(mem)
                , samples(mem) {}

            DimInfo(const allocator_type& alloc)
                : DimInfo(alloc.resource()) {}

            DimInfo(const DimInfo& other, const allocator_type& alloc)
                : symbol_id(other.symbol_id)
                , name(other.name, alloc.resource())
                , samples(other.samples, alloc.resource())
                , stride(other.stride) {}

            DimInfo(DimInfo&& other, const allocator_type& alloc)
                : symbol_id(other.symbol_id)
                , name(std::move(other.name), alloc.resource())
                , samples(std::move(other.samples), alloc.resource())
                , stride(other.stride) {}

            DimInfo(const DimInfo&) = default;
            DimInfo(DimInfo&&) noexcept = default;
            DimInfo& operator=(const DimInfo&) = default;
            DimInfo& operator=(DimInfo&&) noexcept = default;
        };

        std::pmr::memory_resource* mem;
        std::pmr::vector<DimInfo> dims;
        std::pmr::vector<ValueType> data;

        explicit DimensionalValue(std::pmr::memory_resource* mr = std::pmr::get_default_resource())
            : mem(mr ? mr : std::pmr::get_default_resource())
            , dims(mem)
            , data(mem) {}

        [[nodiscard]] inline std::size_t dim_count() const noexcept { return dims.size(); }
        [[nodiscard]] inline std::size_t total_size() const noexcept { return data.size(); }
        [[nodiscard]] inline std::span<const ValueType> values() const noexcept { return data; }

        /// 按各维度下标定位单个结果值
        [[nodiscard]] inline std::optional<ValueType> at(std::span<const std::size_t> indices) const noexcept {
            if (indices.size() != dims.size() || data.empty()) {
                return std::nullopt;
            }
            std::size_t flat = 0;
            for (std::size_t i = 0; i < dims.size(); ++i) {
                if (indices[i] >= dims[i].samples.size()) {
                    return std::nullopt;
                }
                flat += indices[i] * dims[i].stride;
            }
            if (flat >= data.size()) return std::nullopt;
            return data[flat];
        }

        [[nodiscard]] inline std::optional<ValueType> at(std::initializer_list<std::size_t> indices) const noexcept {
            return at(std::span<const std::size_t>(indices.begin(), indices.end()));
        }

        /// 固定某一维度的采样索引，返回降一维后的 DimensionalValue 切片（迭代零递归）
        [[nodiscard]] inline DimensionalValue slice_index(
            std::string_view dim_name,
            std::size_t sample_idx,
            Reporter rep = Reporter::silent()
        ) const {
            DimensionalValue out(mem);
            std::size_t target_dim = dims.size();
            for (std::size_t i = 0; i < dims.size(); ++i) {
                if (dims[i].name == dim_name) {
                    target_dim = i;
                    break;
                }
            }
            if (target_dim >= dims.size()) {
                rep.report(ErrorEval::InvalidDimension, "Dimension '{}' not found in DimensionalValue", dim_name);
                return out;
            }
            if (sample_idx >= dims[target_dim].samples.size()) {
                rep.report(ErrorEval::InvalidDimension, "Sample index {} out of range for dimension '{}'", sample_idx, dim_name);
                return out;
            }

            // 构建降维后的维度描述与步长
            std::size_t out_total = 1;
            for (std::size_t i = 0; i < dims.size(); ++i) {
                if (i == target_dim) continue;
                auto& d = out.dims.emplace_back();
                d.symbol_id = dims[i].symbol_id;
                d.name = dims[i].name;
                d.samples = dims[i].samples;
                out_total *= d.samples.size();
            }
            std::size_t s = 1;
            for (std::size_t i = out.dims.size(); i > 0; --i) {
                out.dims[i - 1].stride = s;
                s *= out.dims[i - 1].samples.size();
            }

            out.data.reserve(out_total);
            if (out.dims.empty()) {
                out.data.push_back(data[sample_idx * dims[target_dim].stride]);
                return out;
            }

            // 显式迭代里程表遍历剩余维度
            std::pmr::vector<std::size_t> coords(out.dims.size(), 0, mem);
            for (std::size_t step = 0; step < out_total; ++step) {
                std::size_t flat = sample_idx * dims[target_dim].stride;
                std::size_t ci = 0;
                for (std::size_t i = 0; i < dims.size(); ++i) {
                    if (i == target_dim) continue;
                    flat += coords[ci] * dims[i].stride;
                    ++ci;
                }
                out.data.push_back(data[flat]);

                // 里程表进位
                for (std::size_t k = out.dims.size(); k > 0; --k) {
                    ++coords[k - 1];
                    if (coords[k - 1] < out.dims[k - 1].samples.size()) {
                        break;
                    }
                    coords[k - 1] = 0;
                }
            }
            return out;
        }

        /// 按符号与目标采样值切片（浮点类型允许微小容差匹配）
        [[nodiscard]] inline DimensionalValue when(
            const Symbol<ValueType>& sym,
            const ValueType& val,
            Reporter rep = Reporter::silent()
        ) const {
            const std::string_view dname = sym.name();
            for (std::size_t i = 0; i < dims.size(); ++i) {
                if (dims[i].name == dname) {
                    for (std::size_t j = 0; j < dims[i].samples.size(); ++j) {
                        bool eq = false;
                        if constexpr (std::floating_point<ValueType>) {
                            eq = std::abs(dims[i].samples[j] - val) <= static_cast<ValueType>(1e-9);
                        } else {
                            eq = (dims[i].samples[j] == val);
                        }
                        if (eq) {
                            return slice_index(dname, j, rep);
                        }
                    }
                    rep.report(ErrorEval::InvalidDimension, "Target sample value not found in dimension '{}'", dname);
                    return DimensionalValue(mem);
                }
            }
            rep.report(ErrorEval::InvalidDimension, "Dimension '{}' not found in DimensionalValue", dname);
            return DimensionalValue(mem);
        }

        /// 0 维（全部维度已被 when 固定）时取出唯一标量值
        [[nodiscard]] inline std::optional<ValueType> scalar() const noexcept {
            if (dims.empty() && data.size() == 1) {
                return data[0];
            }
            return std::nullopt;
        }
    };

    /// 表达式执行器：扁平 O(1) 运算符分发表 + 可复用 CacheLine + 多维网格求值
    template<IsValueType ValueType = double>
    struct Executor {
        using OpFunc = std::function<void(std::span<const ValueType> args, ValueType& out)>;

        Context<ValueType>* ctx { nullptr };
        std::pmr::vector<OpFunc> funcs; ///< 按 OpId 直接下标索引（O(1) 零哈希）

        explicit Executor(Context<ValueType>& c)
            : ctx(&c)
            , funcs(c.get_allocator()) {
            funcs.emplace_back(); // slot 0 = eval_invalid_id
        }

        /// 注册或覆盖运算符实现，返回其 1-based OpId
        inline OpId emplace_operator(std::string_view op_name, OpFunc fn) {
            const OpId oid = ctx->emplace_op(op_name);
            if (funcs.size() <= oid) {
                funcs.resize(static_cast<std::size_t>(oid) + 1);
            }
            funcs[oid] = std::move(fn);
            return oid;
        }

        [[nodiscard]] inline bool has_operator(OpId oid) const noexcept {
            return oid >= eval_id_base && oid < funcs.size() && static_cast<bool>(funcs[oid]);
        }

        /// 在复用 CacheLine 上执行表达式（热路径零堆分配、O(1) 算子派发）
        [[nodiscard]] inline ValueType execute(
            const Expression<ValueType>& expr,
            CacheLine<ValueType>& cache,
            Reporter rep = Reporter::silent()
        ) const {
            if (!expr.valid() || expr.ctx != ctx) {
                rep.report(ErrorEval::ContextMismatch, "Expression context does not match Executor context");
                return ValueType {};
            }

            if (expr.ops.empty()) {
                if (expr.result.kind == OperandKind::Literal) {
                    return expr.result.literal;
                }
                if (expr.result.kind == OperandKind::Symbol) {
                    if (!ctx->has_symbol_id(expr.result.index)) {
                        rep.report(ErrorEval::InvalidSymbol, "Invalid symbol id {}", expr.result.index);
                        return ValueType {};
                    }
                    return ctx->symbol_data(expr.result.index).value;
                }
                return ValueType {};
            }

            cache.prepare(expr.next_slot);

            for (const auto& inst : expr.ops) {
                if (!has_operator(inst.op_id)) {
                    rep.report(ErrorEval::UnknownOperator, "Operator id {} has no registered implementation", inst.op_id);
                    return ValueType {};
                }
                cache.input_buf.clear();
                for (const auto& arg : inst.args) {
                    switch (arg.kind) {
                    case OperandKind::Literal:
                        cache.input_buf.push_back(arg.literal);
                        break;
                    case OperandKind::Symbol:
                        cache.input_buf.push_back(ctx->symbol_data(arg.index).value);
                        break;
                    case OperandKind::Slot:
                        cache.input_buf.push_back(cache.slots[arg.index]);
                        break;
                    }
                }
                funcs[inst.op_id](
                    std::span<const ValueType>(cache.input_buf.data(), cache.input_buf.size()),
                    cache.slots[inst.output_slot]
                );
            }

            if (expr.result.kind == OperandKind::Slot) {
                return cache.slots[expr.result.index];
            }
            if (expr.result.kind == OperandKind::Literal) {
                return expr.result.literal;
            }
            return ctx->symbol_data(expr.result.index).value;
        }

        /// 便捷重载：自动创建临时 CacheLine 执行
        [[nodiscard]] inline ValueType execute(
            const Expression<ValueType>& expr,
            Reporter rep = Reporter::silent()
        ) const {
            CacheLine<ValueType> cache(*ctx);
            return execute(expr, cache, rep);
        }

        /// 多维参数网格求值构建器（迭代里程表驱动，零递归，执行后自动恢复符号原值）
        struct RangeSweep {
            const Executor* exec { nullptr };
            std::pmr::vector<typename DimensionalValue<ValueType>::DimInfo> dims;

            explicit RangeSweep(const Executor& e)
                : exec(&e)
                , dims(e.ctx->get_allocator()) {}

            /// 使用自定义步进回调添加维度：`next_fn(out, prev, end) -> bool`
            template<IsEvalNextValueFn<ValueType> NextFn>
            RangeSweep& range(
                const Symbol<ValueType>& sym,
                ValueType begin,
                ValueType end,
                NextFn&& next_fn
            ) {
                auto& d = find_or_add_dim(sym);
                d.samples.clear();
                d.samples.push_back(begin);
                ValueType next_v {};
                while (static_cast<bool>(next_fn(next_v, d.samples.back(), end))) {
                    d.samples.push_back(std::move(next_v));
                    next_v = ValueType {};
                }
                return *this;
            }

            /// 算术类型等步长区间 `[begin, end]`
            RangeSweep& range(
                const Symbol<ValueType>& sym,
                ValueType begin,
                ValueType end,
                ValueType step
            ) requires (std::integral<ValueType> || std::floating_point<ValueType>) {
                auto& d = find_or_add_dim(sym);
                d.samples.clear();
                if (step == ValueType { 0 }) {
                    d.samples.push_back(begin);
                    return *this;
                }
                const bool asc = step > ValueType { 0 };
                for (ValueType cur = begin;
                     asc ? (cur <= end) : (cur >= end);
                     cur = static_cast<ValueType>(cur + step)) {
                    d.samples.push_back(cur);
                }
                return *this;
            }

            /// 直接指定离散采样点列表
            RangeSweep& values(const Symbol<ValueType>& sym, std::span<const ValueType> samples) {
                auto& d = find_or_add_dim(sym);
                d.samples.assign(samples.begin(), samples.end());
                return *this;
            }

            RangeSweep& values(const Symbol<ValueType>& sym, std::initializer_list<ValueType> samples) {
                return values(sym, std::span<const ValueType>(samples.begin(), samples.end()));
            }

            /// 在给定 CacheLine 上执行笛卡尔积网格求值（零递归）
            [[nodiscard]] DimensionalValue<ValueType> execute(
                const Expression<ValueType>& expr,
                CacheLine<ValueType>& cache,
                Reporter rep = Reporter::silent()
            ) const {
                DimensionalValue<ValueType> out(exec->ctx->get_allocator());
                if (dims.empty()) {
                    out.data.push_back(exec->execute(expr, cache, rep));
                    return out;
                }

                std::size_t total = 1;
                for (const auto& d : dims) {
                    if (d.samples.empty()) {
                        return out;
                    }
                    out.dims.push_back(d);
                    total *= d.samples.size();
                }

                // 计算行主序步长
                std::size_t s = 1;
                for (std::size_t i = out.dims.size(); i > 0; --i) {
                    out.dims[i - 1].stride = s;
                    s *= out.dims[i - 1].samples.size();
                }

                // 备份原符号值，求值结束后无损恢复
                std::pmr::vector<ValueType> saved(out.dims.size(), ValueType {}, exec->ctx->get_allocator());
                for (std::size_t i = 0; i < out.dims.size(); ++i) {
                    saved[i] = exec->ctx->symbol_data(out.dims[i].symbol_id).value;
                }

                out.data.reserve(total);
                std::pmr::vector<std::size_t> coords(out.dims.size(), 0, exec->ctx->get_allocator());

                for (std::size_t step = 0; step < total; ++step) {
                    for (std::size_t i = 0; i < out.dims.size(); ++i) {
                        exec->ctx->symbol_data(out.dims[i].symbol_id).value = out.dims[i].samples[coords[i]];
                    }
                    out.data.push_back(exec->execute(expr, cache, rep));

                    for (std::size_t k = out.dims.size(); k > 0; --k) {
                        ++coords[k - 1];
                        if (coords[k - 1] < out.dims[k - 1].samples.size()) {
                            break;
                        }
                        coords[k - 1] = 0;
                    }
                }

                // 恢复原符号值
                for (std::size_t i = 0; i < out.dims.size(); ++i) {
                    exec->ctx->symbol_data(out.dims[i].symbol_id).value = std::move(saved[i]);
                }
                return out;
            }

            [[nodiscard]] DimensionalValue<ValueType> execute(
                const Expression<ValueType>& expr,
                Reporter rep = Reporter::silent()
            ) const {
                CacheLine<ValueType> cache(*exec->ctx);
                return execute(expr, cache, rep);
            }

        private:
            typename DimensionalValue<ValueType>::DimInfo& find_or_add_dim(const Symbol<ValueType>& sym) {
                for (auto& d : dims) {
                    if (d.symbol_id == sym.id) {
                        return d;
                    }
                }
                auto& d = dims.emplace_back();
                d.symbol_id = sym.id;
                const std::string_view n = sym.name();
                d.name.assign(n.data(), n.size());
                return d;
            }
        };

        [[nodiscard]] inline RangeSweep sweep() const {
            return RangeSweep(*this);
        }
    };

    // ==================== Expression::fold_constants 实现 ====================

    template<IsValueType ValueType>
    inline bool Expression<ValueType>::fold_constants(const Executor<ValueType>& exec, Reporter rep) {
        if (!ctx || exec.ctx != ctx) {
            rep.report(ErrorEval::ContextMismatch, "fold_constants requires Executor bound to the same Context");
            return false;
        }
        if (ops.empty()) {
            return true;
        }

        std::pmr::memory_resource* mr = ctx->get_allocator();
        std::pmr::vector<std::optional<ValueType>> folded_slots(next_slot, std::nullopt, mr);
        std::pmr::vector<Operation<ValueType>> kept(mr);
        kept.reserve(ops.size());
        std::pmr::vector<ValueType> scratch_in(mr);

        for (auto& inst : ops) {
            bool all_const = true;
            for (auto& arg : inst.args) {
                if (arg.kind == OperandKind::Slot && arg.index < folded_slots.size() && folded_slots[arg.index].has_value()) {
                    arg = Operand<ValueType>::from_literal(*folded_slots[arg.index]);
                }
                if (arg.kind != OperandKind::Literal) {
                    all_const = false;
                }
            }

            if (all_const && exec.has_operator(inst.op_id)) {
                scratch_in.clear();
                for (const auto& arg : inst.args) {
                    scratch_in.push_back(arg.literal);
                }
                ValueType out_val {};
                exec.funcs[inst.op_id](
                    std::span<const ValueType>(scratch_in.data(), scratch_in.size()),
                    out_val
                );
                if (inst.output_slot < folded_slots.size()) {
                    folded_slots[inst.output_slot] = std::move(out_val);
                }
            } else {
                kept.push_back(std::move(inst));
            }
        }

        if (result.kind == OperandKind::Slot && result.index < folded_slots.size() && folded_slots[result.index].has_value()) {
            result = Operand<ValueType>::from_literal(*folded_slots[result.index]);
        }

        ops = std::move(kept);
        return true;
    }

} // namespace alib0::eval

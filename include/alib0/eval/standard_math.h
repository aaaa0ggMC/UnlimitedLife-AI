#pragma once

#include <alib0/eval/kernel.h>
#include <alib0/internal/scalar_parse.h>

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <numbers>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace alib0::eval::math {

    /// 标准数学运算符固定 OpId（与 get_executor 注册顺序严格对应；登记于 REGISTRY.md）
    inline constexpr OpId op_add   = 1;
    inline constexpr OpId op_sub   = 2;
    inline constexpr OpId op_mul   = 3;
    inline constexpr OpId op_div   = 4;
    inline constexpr OpId op_mod   = 5;
    inline constexpr OpId op_pow   = 6;
    inline constexpr OpId op_neg   = 7;
    inline constexpr OpId op_sin   = 8;
    inline constexpr OpId op_cos   = 9;
    inline constexpr OpId op_tan   = 10;
    inline constexpr OpId op_asin  = 11;
    inline constexpr OpId op_acos  = 12;
    inline constexpr OpId op_atan  = 13;
    inline constexpr OpId op_atan2 = 14;
    inline constexpr OpId op_sqrt  = 15;
    inline constexpr OpId op_cbrt  = 16;
    inline constexpr OpId op_exp   = 17;
    inline constexpr OpId op_log   = 18;
    inline constexpr OpId op_log2  = 19;
    inline constexpr OpId op_log10 = 20;
    inline constexpr OpId op_abs   = 21;
    inline constexpr OpId op_floor = 22;
    inline constexpr OpId op_ceil  = 23;
    inline constexpr OpId op_round = 24;
    inline constexpr OpId op_min   = 25;
    inline constexpr OpId op_max   = 26;
    inline constexpr OpId op_clamp = 27;

    /// 常用数学常量（登记于 REGISTRY.md）
    inline constexpr double math_pi  = std::numbers::pi_v<double>;
    inline constexpr double math_e   = std::numbers::e_v<double>;
    inline constexpr double math_tau = 2.0 * std::numbers::pi_v<double>;

    /// 构造标准数学求值上下文
    template<IsValueType ValueType = double>
    [[nodiscard]] inline Context<ValueType> get_context(
        std::pmr::memory_resource* mem = std::pmr::get_default_resource()
    ) {
        return Context<ValueType>(mem);
    }

    /// 构造并预注册四则运算、幂/取模、三角函数、指数对数、取整与 min/max/clamp 的执行器
    template<IsValueType ValueType = double>
    [[nodiscard]] inline Executor<ValueType> get_executor(Context<ValueType>& ctx) {
        Executor<ValueType> exec(ctx);

        auto reg = [&](std::string_view name, auto fn) {
            exec.emplace_operator(name, std::move(fn));
        };

        // 1..4: 四则运算（+ / * 支持多操作数融合与全交换）
        reg("+", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.empty()) { out = ValueType {}; return; }
            ValueType acc = vals[0];
            for (const auto& v : vals.subspan(1)) acc += v;
            out = acc;
        });
        reg("-", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.empty()) { out = ValueType {}; return; }
            ValueType acc = vals[0];
            for (const auto& v : vals.subspan(1)) acc -= v;
            out = acc;
        });
        reg("*", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.empty()) { out = ValueType {}; return; }
            ValueType acc = vals[0];
            for (const auto& v : vals.subspan(1)) acc *= v;
            out = acc;
        });
        reg("/", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.empty()) { out = ValueType {}; return; }
            ValueType acc = vals[0];
            for (const auto& v : vals.subspan(1)) acc /= v;
            out = acc;
        });

        // 5..7: mod / pow / neg
        reg("%", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.size() < 2) { out = ValueType {}; return; }
            if constexpr (std::floating_point<ValueType>) {
                out = std::fmod(vals[0], vals[1]);
            } else {
                out = static_cast<ValueType>(vals[0] % vals[1]);
            }
        });
        reg("^", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.size() < 2) { out = ValueType {}; return; }
            out = static_cast<ValueType>(std::pow(static_cast<double>(vals[0]), static_cast<double>(vals[1])));
        });
        reg("neg", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.empty()) { out = ValueType {}; return; }
            out = -vals[0];
        });

        // 8..24: 一元与二元初等数学函数
        reg("sin", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::sin(static_cast<double>(vals[0])));
        });
        reg("cos", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::cos(static_cast<double>(vals[0])));
        });
        reg("tan", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::tan(static_cast<double>(vals[0])));
        });
        reg("asin", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::asin(static_cast<double>(vals[0])));
        });
        reg("acos", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::acos(static_cast<double>(vals[0])));
        });
        reg("atan", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::atan(static_cast<double>(vals[0])));
        });
        reg("atan2", [](std::span<const ValueType> vals, ValueType& out) {
            out = (vals.size() < 2) ? ValueType {}
                : static_cast<ValueType>(std::atan2(static_cast<double>(vals[0]), static_cast<double>(vals[1])));
        });
        reg("sqrt", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::sqrt(static_cast<double>(vals[0])));
        });
        reg("cbrt", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::cbrt(static_cast<double>(vals[0])));
        });
        reg("exp", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::exp(static_cast<double>(vals[0])));
        });
        reg("log", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::log(static_cast<double>(vals[0])));
        });
        reg("log2", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::log2(static_cast<double>(vals[0])));
        });
        reg("log10", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::log10(static_cast<double>(vals[0])));
        });
        reg("abs", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.empty()) { out = ValueType {}; return; }
            if constexpr (std::floating_point<ValueType>) {
                out = std::fabs(vals[0]);
            } else if constexpr (std::signed_integral<ValueType>) {
                out = vals[0] < 0 ? static_cast<ValueType>(-vals[0]) : vals[0];
            } else {
                out = vals[0];
            }
        });
        reg("floor", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::floor(static_cast<double>(vals[0])));
        });
        reg("ceil", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::ceil(static_cast<double>(vals[0])));
        });
        reg("round", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? ValueType {} : static_cast<ValueType>(std::round(static_cast<double>(vals[0])));
        });

        // 25..27: min / max / clamp
        reg("min", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.empty()) { out = ValueType {}; return; }
            ValueType m = vals[0];
            for (const auto& v : vals.subspan(1)) {
                if (v < m) m = v;
            }
            out = m;
        });
        reg("max", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.empty()) { out = ValueType {}; return; }
            ValueType m = vals[0];
            for (const auto& v : vals.subspan(1)) {
                if (v > m) m = v;
            }
            out = m;
        });
        reg("clamp", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.size() < 3) { out = ValueType {}; return; }
            out = std::clamp(vals[0], vals[1], vals[2]);
        });

        // 设置代数交换与融合策略
        if (auto* m = ctx.op_meta(op_add)) m->swappable(SwapStrategy::Full).appendable(true);
        if (auto* m = ctx.op_meta(op_sub)) m->swappable(SwapStrategy::ExceptFirst).appendable(false);
        if (auto* m = ctx.op_meta(op_mul)) m->swappable(SwapStrategy::Full).appendable(true);
        if (auto* m = ctx.op_meta(op_div)) m->swappable(SwapStrategy::ExceptFirst).appendable(false);
        if (auto* m = ctx.op_meta(op_min)) m->swappable(SwapStrategy::Full).appendable(true);
        if (auto* m = ctx.op_meta(op_max)) m->swappable(SwapStrategy::Full).appendable(true);

        return exec;
    }

    namespace detail {

        template<IsValueType ValueType>
        [[nodiscard]] inline Expression<ValueType> to_expr(Context<ValueType>& ctx, const Expression<ValueType>& e) {
            return e;
        }

        template<IsValueType ValueType>
        [[nodiscard]] inline Expression<ValueType> to_expr(Context<ValueType>&, const Symbol<ValueType>& s) {
            return Expression<ValueType>::from_symbol(s);
        }

        template<IsValueType ValueType, std::convertible_to<ValueType> U>
        [[nodiscard]] inline Expression<ValueType> to_expr(Context<ValueType>& ctx, const U& v) {
            return Expression<ValueType>::constant(ctx, static_cast<ValueType>(v));
        }

        template<IsValueType ValueType>
        [[nodiscard]] inline Expression<ValueType> apply_unary(Expression<ValueType> x, OpId oid) {
            if (x.ops.empty()) {
                return Expression<ValueType>::make_op(*x.ctx, oid, { x.result });
            }
            const SlotId out_slot = x.next_slot++;
            auto& inst = x.ops.emplace_back();
            inst.op_id = oid;
            inst.output_slot = out_slot;
            inst.args.push_back(x.result);
            x.result = Operand<ValueType>::from_slot(out_slot);
            return x;
        }

        template<IsValueType ValueType>
        [[nodiscard]] inline Expression<ValueType> apply_binary(
            Expression<ValueType> lhs,
            const Expression<ValueType>& rhs,
            OpId oid
        ) {
            (void)lhs.merge(rhs, oid);
            return lhs;
        }

        template<IsValueType ValueType>
        [[nodiscard]] inline Expression<ValueType> apply_nary(
            Context<ValueType>& ctx,
            OpId oid,
            std::span<const Expression<ValueType>> parts
        ) {
            Expression<ValueType> out(ctx);
            std::pmr::vector<Operand<ValueType>> arg_ops(ctx.get_allocator());
            arg_ops.reserve(parts.size());

            for (const auto& p : parts) {
                if (p.ops.empty()) {
                    arg_ops.push_back(p.result);
                } else {
                    const SlotId off = out.next_slot;
                    for (const auto& src : p.ops) {
                        auto& dst = out.ops.emplace_back();
                        dst.op_id = src.op_id;
                        dst.output_slot = src.output_slot + off;
                        dst.args.reserve(src.args.size());
                        for (const auto& a : src.args) {
                            if (a.kind == OperandKind::Slot) {
                                dst.args.push_back(Operand<ValueType>::from_slot(a.index + off));
                            } else {
                                dst.args.push_back(a);
                            }
                        }
                    }
                    out.next_slot += p.next_slot;
                    arg_ops.push_back(
                        (p.result.kind == OperandKind::Slot)
                            ? Operand<ValueType>::from_slot(p.result.index + off)
                            : p.result
                    );
                }
            }

            const SlotId out_slot = out.next_slot++;
            auto& inst = out.ops.emplace_back();
            inst.op_id = oid;
            inst.output_slot = out_slot;
            inst.args.assign(arg_ops.begin(), arg_ops.end());
            out.result = Operand<ValueType>::from_slot(out_slot);
            return out;
        }

        template<IsValueType ValueType>
        [[nodiscard]] inline Expression<ValueType> make_binary_op(
            const Symbol<ValueType>& a,
            const Symbol<ValueType>& b,
            OpId oid
        ) {
            return Expression<ValueType>::make_op(
                *a.ctx, oid, { Operand<ValueType>::from_symbol(a), Operand<ValueType>::from_symbol(b) }
            );
        }

        template<IsValueType ValueType, std::convertible_to<ValueType> U>
        [[nodiscard]] inline Expression<ValueType> make_binary_op(
            const Symbol<ValueType>& a,
            const U& b,
            OpId oid
        ) {
            return Expression<ValueType>::make_op(
                *a.ctx, oid, { Operand<ValueType>::from_symbol(a), Operand<ValueType>::from_literal(static_cast<ValueType>(b)) }
            );
        }

        template<IsValueType ValueType, std::convertible_to<ValueType> U>
        [[nodiscard]] inline Expression<ValueType> make_binary_op(
            const U& a,
            const Symbol<ValueType>& b,
            OpId oid
        ) {
            return Expression<ValueType>::make_op(
                *b.ctx, oid, { Operand<ValueType>::from_literal(static_cast<ValueType>(a)), Operand<ValueType>::from_symbol(b) }
            );
        }

    } // namespace detail

    // ==================== C++ 符号运算符重载（+ - * / 一元 -） ====================

    template<IsValueType ValueType>
    [[nodiscard]] inline Expression<ValueType> operator-(const Symbol<ValueType>& a) {
        return Expression<ValueType>::make_op(*a.ctx, op_neg, { Operand<ValueType>::from_symbol(a) });
    }

    template<IsValueType ValueType>
    [[nodiscard]] inline Expression<ValueType> operator-(Expression<ValueType> a) {
        return detail::apply_unary(std::move(a), op_neg);
    }

    // Binary +
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator+(const Symbol<V>& a, const Symbol<V>& b) { return detail::make_binary_op(a, b, op_add); }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator+(const Symbol<V>& a, const U& b) { return detail::make_binary_op(a, b, op_add); }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator+(const U& a, const Symbol<V>& b) { return detail::make_binary_op(a, b, op_add); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator+(Expression<V> a, const Symbol<V>& b) { a.apply(op_add, Operand<V>::from_symbol(b), true); return a; }
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator+(const Symbol<V>& a, Expression<V> b) { b.apply(op_add, Operand<V>::from_symbol(a), false); return b; }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator+(Expression<V> a, const U& b) { a.apply(op_add, Operand<V>::from_literal(static_cast<V>(b)), true); return a; }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator+(const U& a, Expression<V> b) { b.apply(op_add, Operand<V>::from_literal(static_cast<V>(a)), false); return b; }
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator+(Expression<V> a, const Expression<V>& b) { return detail::apply_binary(std::move(a), b, op_add); }

    // Binary -
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator-(const Symbol<V>& a, const Symbol<V>& b) { return detail::make_binary_op(a, b, op_sub); }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator-(const Symbol<V>& a, const U& b) { return detail::make_binary_op(a, b, op_sub); }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator-(const U& a, const Symbol<V>& b) { return detail::make_binary_op(a, b, op_sub); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator-(Expression<V> a, const Symbol<V>& b) { a.apply(op_sub, Operand<V>::from_symbol(b), true); return a; }
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator-(const Symbol<V>& a, Expression<V> b) { b.apply(op_sub, Operand<V>::from_symbol(a), false); return b; }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator-(Expression<V> a, const U& b) { a.apply(op_sub, Operand<V>::from_literal(static_cast<V>(b)), true); return a; }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator-(const U& a, Expression<V> b) { b.apply(op_sub, Operand<V>::from_literal(static_cast<V>(a)), false); return b; }
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator-(Expression<V> a, const Expression<V>& b) { return detail::apply_binary(std::move(a), b, op_sub); }

    // Binary *
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator*(const Symbol<V>& a, const Symbol<V>& b) { return detail::make_binary_op(a, b, op_mul); }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator*(const Symbol<V>& a, const U& b) { return detail::make_binary_op(a, b, op_mul); }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator*(const U& a, const Symbol<V>& b) { return detail::make_binary_op(a, b, op_mul); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator*(Expression<V> a, const Symbol<V>& b) { a.apply(op_mul, Operand<V>::from_symbol(b), true); return a; }
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator*(const Symbol<V>& a, Expression<V> b) { b.apply(op_mul, Operand<V>::from_symbol(a), false); return b; }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator*(Expression<V> a, const U& b) { a.apply(op_mul, Operand<V>::from_literal(static_cast<V>(b)), true); return a; }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator*(const U& a, Expression<V> b) { b.apply(op_mul, Operand<V>::from_literal(static_cast<V>(a)), false); return b; }
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator*(Expression<V> a, const Expression<V>& b) { return detail::apply_binary(std::move(a), b, op_mul); }

    // Binary /
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator/(const Symbol<V>& a, const Symbol<V>& b) { return detail::make_binary_op(a, b, op_div); }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator/(const Symbol<V>& a, const U& b) { return detail::make_binary_op(a, b, op_div); }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator/(const U& a, const Symbol<V>& b) { return detail::make_binary_op(a, b, op_div); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator/(Expression<V> a, const Symbol<V>& b) { a.apply(op_div, Operand<V>::from_symbol(b), true); return a; }
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator/(const Symbol<V>& a, Expression<V> b) { b.apply(op_div, Operand<V>::from_symbol(a), false); return b; }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator/(Expression<V> a, const U& b) { a.apply(op_div, Operand<V>::from_literal(static_cast<V>(b)), true); return a; }
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator/(const U& a, Expression<V> b) { b.apply(op_div, Operand<V>::from_literal(static_cast<V>(a)), false); return b; }
    template<IsValueType V> [[nodiscard]] inline Expression<V> operator/(Expression<V> a, const Expression<V>& b) { return detail::apply_binary(std::move(a), b, op_div); }

    // ==================== C++ 数学函数 DSL（sin/cos/tan/sqrt/pow/exp/log/abs/min/max/clamp） ====================

    template<IsValueType V> [[nodiscard]] inline Expression<V> sin(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_sin, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> sin(Expression<V> x) { return detail::apply_unary(std::move(x), op_sin); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> cos(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_cos, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> cos(Expression<V> x) { return detail::apply_unary(std::move(x), op_cos); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> tan(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_tan, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> tan(Expression<V> x) { return detail::apply_unary(std::move(x), op_tan); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> asin(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_asin, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> asin(Expression<V> x) { return detail::apply_unary(std::move(x), op_asin); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> acos(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_acos, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> acos(Expression<V> x) { return detail::apply_unary(std::move(x), op_acos); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> atan(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_atan, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> atan(Expression<V> x) { return detail::apply_unary(std::move(x), op_atan); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> sqrt(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_sqrt, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> sqrt(Expression<V> x) { return detail::apply_unary(std::move(x), op_sqrt); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> cbrt(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_cbrt, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> cbrt(Expression<V> x) { return detail::apply_unary(std::move(x), op_cbrt); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> exp(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_exp, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> exp(Expression<V> x) { return detail::apply_unary(std::move(x), op_exp); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> log(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_log, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> log(Expression<V> x) { return detail::apply_unary(std::move(x), op_log); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> log2(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_log2, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> log2(Expression<V> x) { return detail::apply_unary(std::move(x), op_log2); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> log10(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_log10, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> log10(Expression<V> x) { return detail::apply_unary(std::move(x), op_log10); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> abs(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_abs, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> abs(Expression<V> x) { return detail::apply_unary(std::move(x), op_abs); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> floor(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_floor, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> floor(Expression<V> x) { return detail::apply_unary(std::move(x), op_floor); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> ceil(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_ceil, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> ceil(Expression<V> x) { return detail::apply_unary(std::move(x), op_ceil); }

    template<IsValueType V> [[nodiscard]] inline Expression<V> round(const Symbol<V>& x) { return Expression<V>::make_op(*x.ctx, op_round, { Operand<V>::from_symbol(x) }); }
    template<IsValueType V> [[nodiscard]] inline Expression<V> round(Expression<V> x) { return detail::apply_unary(std::move(x), op_round); }

    template<IsValueType V, class B> [[nodiscard]] inline Expression<V> pow(const Symbol<V>& a, const B& b) { return detail::apply_binary(Expression<V>::from_symbol(a), detail::to_expr(*a.ctx, b), op_pow); }
    template<IsValueType V, class B> [[nodiscard]] inline Expression<V> pow(Expression<V> a, const B& b) { auto* c = a.ctx; return detail::apply_binary(std::move(a), detail::to_expr(*c, b), op_pow); }

    template<IsValueType V, class B> [[nodiscard]] inline Expression<V> atan2(const Symbol<V>& y, const B& x) { return detail::apply_binary(Expression<V>::from_symbol(y), detail::to_expr(*y.ctx, x), op_atan2); }
    template<IsValueType V, class B> [[nodiscard]] inline Expression<V> atan2(Expression<V> y, const B& x) { auto* c = y.ctx; return detail::apply_binary(std::move(y), detail::to_expr(*c, x), op_atan2); }

    template<IsValueType V, class B> [[nodiscard]] inline Expression<V> min(const Symbol<V>& a, const B& b) { return detail::apply_binary(Expression<V>::from_symbol(a), detail::to_expr(*a.ctx, b), op_min); }
    template<IsValueType V, class B> [[nodiscard]] inline Expression<V> min(Expression<V> a, const B& b) { auto* c = a.ctx; return detail::apply_binary(std::move(a), detail::to_expr(*c, b), op_min); }

    template<IsValueType V, class B> [[nodiscard]] inline Expression<V> max(const Symbol<V>& a, const B& b) { return detail::apply_binary(Expression<V>::from_symbol(a), detail::to_expr(*a.ctx, b), op_max); }
    template<IsValueType V, class B> [[nodiscard]] inline Expression<V> max(Expression<V> a, const B& b) { auto* c = a.ctx; return detail::apply_binary(std::move(a), detail::to_expr(*c, b), op_max); }

    template<IsValueType V, class Lo, class Hi>
    [[nodiscard]] inline Expression<V> clamp(const Symbol<V>& x, const Lo& lo, const Hi& hi) {
        std::pmr::vector<Expression<V>> args(x.ctx->get_allocator());
        args.push_back(Expression<V>::from_symbol(x));
        args.push_back(detail::to_expr(*x.ctx, lo));
        args.push_back(detail::to_expr(*x.ctx, hi));
        return detail::apply_nary(*x.ctx, op_clamp, std::span<const Expression<V>>(args.data(), args.size()));
    }

    template<IsValueType V, class Lo, class Hi>
    [[nodiscard]] inline Expression<V> clamp(Expression<V> x, const Lo& lo, const Hi& hi) {
        auto* c = x.ctx;
        std::pmr::vector<Expression<V>> args(c->get_allocator());
        args.push_back(std::move(x));
        args.push_back(detail::to_expr(*c, lo));
        args.push_back(detail::to_expr(*c, hi));
        return detail::apply_nary(*c, op_clamp, std::span<const Expression<V>>(args.data(), args.size()));
    }

    // ==================== 迭代式 Shunting-Yard 科学计算器表达式解析器（零递归） ====================

    /// 将数学字符串表达式解析编译为 `Expression<ValueType>`（支持 `+ - * / % ^`、一元 `+/-`、括号、常量 `pi/e/tau`、变量、与全部标准数学函数）
    template<IsValueType ValueType = double>
        requires (std::integral<ValueType> || std::floating_point<ValueType>)
    [[nodiscard]] inline std::optional<Expression<ValueType>> parse(
        Context<ValueType>& ctx,
        std::string_view input,
        Reporter rep = Reporter::silent()
    ) {
        struct FuncInfo {
            std::string_view name;
            OpId op_id;
            std::uint8_t arity;
        };

        static constexpr FuncInfo kFuncs[] = {
            { "sin",   op_sin,   1 },
            { "cos",   op_cos,   1 },
            { "tan",   op_tan,   1 },
            { "asin",  op_asin,  1 },
            { "acos",  op_acos,  1 },
            { "atan",  op_atan,  1 },
            { "atan2", op_atan2, 2 },
            { "sqrt",  op_sqrt,  1 },
            { "cbrt",  op_cbrt,  1 },
            { "exp",   op_exp,   1 },
            { "log",   op_log,   1 },
            { "log2",  op_log2,  1 },
            { "log10", op_log10, 1 },
            { "abs",   op_abs,   1 },
            { "floor", op_floor, 1 },
            { "ceil",  op_ceil,  1 },
            { "round", op_round, 1 },
            { "pow",   op_pow,   2 },
            { "min",   op_min,   2 },
            { "max",   op_max,   2 },
            { "clamp", op_clamp, 3 }
        };

        enum class StackOpKind : std::uint8_t {
            Binary,
            UnaryNeg,
            UnaryPos,
            LParen,
            Function
        };

        struct StackOp {
            StackOpKind kind { StackOpKind::LParen };
            OpId op_id { eval_invalid_id };
            std::uint8_t prec { 0 };
            bool right_assoc { false };
            std::uint8_t expected_arity { 0 };
            std::uint8_t seen_args { 0 };
        };

        std::pmr::memory_resource* mr = ctx.get_allocator();
        std::pmr::vector<Expression<ValueType>> val_stack(mr);
        std::pmr::vector<StackOp> op_stack(mr);

        auto reduce_one = [&]() -> bool {
            if (op_stack.empty()) {
                rep.report(ErrorEval::ParseSyntaxError, "Unexpected empty operator stack");
                return false;
            }
            const StackOp top = op_stack.back();
            op_stack.pop_back();

            if (top.kind == StackOpKind::UnaryPos) {
                if (val_stack.empty()) {
                    rep.report(ErrorEval::ParseSyntaxError, "Missing operand for unary '+'");
                    return false;
                }
                return true;
            }
            if (top.kind == StackOpKind::UnaryNeg) {
                if (val_stack.empty()) {
                    rep.report(ErrorEval::ParseSyntaxError, "Missing operand for unary '-'");
                    return false;
                }
                val_stack.back() = detail::apply_unary(std::move(val_stack.back()), op_neg);
                return true;
            }
            if (top.kind == StackOpKind::Binary) {
                if (val_stack.size() < 2) {
                    rep.report(ErrorEval::ParseSyntaxError, "Missing operand for binary operator");
                    return false;
                }
                Expression<ValueType> rhs = std::move(val_stack.back());
                val_stack.pop_back();
                Expression<ValueType> lhs = std::move(val_stack.back());
                val_stack.pop_back();
                if (!lhs.merge(rhs, top.op_id, rep)) {
                    return false;
                }
                val_stack.push_back(std::move(lhs));
                return true;
            }
            if (top.kind == StackOpKind::Function) {
                if (top.seen_args != top.expected_arity) {
                    rep.report(
                        ErrorEval::InvalidArity,
                        "Function expected {} arguments, got {}",
                        top.expected_arity,
                        top.seen_args
                    );
                    return false;
                }
                if (val_stack.size() < top.expected_arity) {
                    rep.report(ErrorEval::ParseSyntaxError, "Insufficient operands for function call");
                    return false;
                }
                if (top.expected_arity == 1) {
                    val_stack.back() = detail::apply_unary(std::move(val_stack.back()), top.op_id);
                    return true;
                }
                std::pmr::vector<Expression<ValueType>> fn_args(mr);
                fn_args.reserve(top.expected_arity);
                const std::size_t base = val_stack.size() - top.expected_arity;
                for (std::size_t i = 0; i < top.expected_arity; ++i) {
                    fn_args.push_back(std::move(val_stack[base + i]));
                }
                val_stack.erase(val_stack.begin() + static_cast<std::ptrdiff_t>(base), val_stack.end());
                val_stack.push_back(detail::apply_nary(ctx, top.op_id, std::span<const Expression<ValueType>>(fn_args.data(), fn_args.size())));
                return true;
            }
            return true;
        };

        auto is_space = [](char c) noexcept {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n';
        };
        auto is_digit = [](char c) noexcept {
            return c >= '0' && c <= '9';
        };
        auto is_ident_start = [](char c) noexcept {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        };
        auto is_ident_char = [&](char c) noexcept {
            return is_ident_start(c) || is_digit(c);
        };

        std::size_t pos = 0;
        const std::size_t n = input.size();
        bool expect_operand = true;

        while (pos < n) {
            if (is_space(input[pos])) {
                ++pos;
                continue;
            }

            const char c = input[pos];

            // 1. 数字字面量（支持整数、小数、科学计数法）
            if (is_digit(c) || (c == '.' && pos + 1 < n && is_digit(input[pos + 1]))) {
                if (!expect_operand) {
                    rep.report(ErrorEval::ParseSyntaxError, "Unexpected number at position {}", pos);
                    return std::nullopt;
                }
                const std::size_t start = pos;
                bool seen_dot = false;
                while (pos < n && (is_digit(input[pos]) || (!seen_dot && input[pos] == '.'))) {
                    if (input[pos] == '.') seen_dot = true;
                    ++pos;
                }
                if (pos < n && (input[pos] == 'e' || input[pos] == 'E')) {
                    ++pos;
                    if (pos < n && (input[pos] == '+' || input[pos] == '-')) ++pos;
                    const std::size_t exp_start = pos;
                    while (pos < n && is_digit(input[pos])) ++pos;
                    if (pos == exp_start) {
                        rep.report(ErrorEval::ParseSyntaxError, "Malformed exponent at position {}", start);
                        return std::nullopt;
                    }
                }
                const std::string_view num_sv = input.substr(start, pos - start);
                auto parsed = alib0::internal::parse_f64_exact(num_sv);
                if (!parsed.has_value()) {
                    rep.report(ErrorEval::ParseSyntaxError, "Failed to parse numeric literal '{}'", num_sv);
                    return std::nullopt;
                }
                val_stack.push_back(Expression<ValueType>::constant(ctx, static_cast<ValueType>(*parsed)));
                expect_operand = false;
                continue;
            }

            // 2. 标识符（内置常量 / 函数调用 / 符号变量）
            if (is_ident_start(c)) {
                if (!expect_operand) {
                    rep.report(ErrorEval::ParseSyntaxError, "Unexpected identifier at position {}", pos);
                    return std::nullopt;
                }
                const std::size_t start = pos;
                while (pos < n && is_ident_char(input[pos])) ++pos;
                const std::string_view ident = input.substr(start, pos - start);

                // 跳过后续空白检查是否紧跟 '(' -> 函数调用
                std::size_t look = pos;
                while (look < n && is_space(input[look])) ++look;
                if (look < n && input[look] == '(') {
                    const FuncInfo* matched_fn = nullptr;
                    for (const auto& fi : kFuncs) {
                        if (fi.name == ident) {
                            matched_fn = &fi;
                            break;
                        }
                    }
                    if (!matched_fn) {
                        rep.report(ErrorEval::UnknownFunction, "Unknown math function '{}'", ident);
                        return std::nullopt;
                    }
                    op_stack.push_back(StackOp {
                        .kind = StackOpKind::Function,
                        .op_id = matched_fn->op_id,
                        .prec = 0,
                        .right_assoc = false,
                        .expected_arity = matched_fn->arity,
                        .seen_args = 0
                    });
                    op_stack.push_back(StackOp { .kind = StackOpKind::LParen });
                    pos = look + 1;
                    expect_operand = true;
                    continue;
                }

                // 内置数学常量
                if (ident == "pi" || ident == "PI") {
                    val_stack.push_back(Expression<ValueType>::constant(ctx, static_cast<ValueType>(math_pi)));
                } else if (ident == "e" || ident == "E") {
                    val_stack.push_back(Expression<ValueType>::constant(ctx, static_cast<ValueType>(math_e)));
                } else if (ident == "tau" || ident == "TAU") {
                    val_stack.push_back(Expression<ValueType>::constant(ctx, static_cast<ValueType>(math_tau)));
                } else {
                    const Symbol<ValueType> sym = ctx.symbol(ident);
                    val_stack.push_back(Expression<ValueType>::from_symbol(sym));
                }
                expect_operand = false;
                continue;
            }

            // 3. 左括号
            if (c == '(') {
                if (!expect_operand) {
                    rep.report(ErrorEval::ParseSyntaxError, "Unexpected '(' at position {}", pos);
                    return std::nullopt;
                }
                op_stack.push_back(StackOp { .kind = StackOpKind::LParen });
                ++pos;
                expect_operand = true;
                continue;
            }

            // 4. 逗号（函数参数分隔符）
            if (c == ',') {
                if (expect_operand) {
                    rep.report(ErrorEval::ParseSyntaxError, "Unexpected ',' at position {}", pos);
                    return std::nullopt;
                }
                while (!op_stack.empty() && op_stack.back().kind != StackOpKind::LParen) {
                    if (!reduce_one()) return std::nullopt;
                }
                if (op_stack.size() < 2 || op_stack[op_stack.size() - 2].kind != StackOpKind::Function) {
                    rep.report(ErrorEval::ParseSyntaxError, "Comma ',' outside function call at position {}", pos);
                    return std::nullopt;
                }
                ++op_stack[op_stack.size() - 2].seen_args;
                ++pos;
                expect_operand = true;
                continue;
            }

            // 5. 右括号
            if (c == ')') {
                if (expect_operand) {
                    rep.report(ErrorEval::ParseSyntaxError, "Unexpected ')' at position {}", pos);
                    return std::nullopt;
                }
                while (!op_stack.empty() && op_stack.back().kind != StackOpKind::LParen) {
                    if (!reduce_one()) return std::nullopt;
                }
                if (op_stack.empty() || op_stack.back().kind != StackOpKind::LParen) {
                    rep.report(ErrorEval::ParseSyntaxError, "Mismatched ')' at position {}", pos);
                    return std::nullopt;
                }
                op_stack.pop_back(); // 弹出 LParen
                if (!op_stack.empty() && op_stack.back().kind == StackOpKind::Function) {
                    ++op_stack.back().seen_args;
                    if (!reduce_one()) return std::nullopt;
                }
                ++pos;
                expect_operand = false;
                continue;
            }

            // 6. 运算符：一元 +/- 或二元 + - * / % ^
            if (c == '+' || c == '-' || c == '*' || c == '/' || c == '%' || c == '^') {
                StackOp incoming {};
                if (expect_operand && (c == '+' || c == '-')) {
                    incoming.kind = (c == '-') ? StackOpKind::UnaryNeg : StackOpKind::UnaryPos;
                    incoming.op_id = op_neg;
                    incoming.prec = 4;
                    incoming.right_assoc = true;
                } else {
                    if (expect_operand) {
                        rep.report(ErrorEval::ParseSyntaxError, "Unexpected operator '{}' at position {}", c, pos);
                        return std::nullopt;
                    }
                    incoming.kind = StackOpKind::Binary;
                    switch (c) {
                    case '+': incoming.op_id = op_add; incoming.prec = 1; incoming.right_assoc = false; break;
                    case '-': incoming.op_id = op_sub; incoming.prec = 1; incoming.right_assoc = false; break;
                    case '*': incoming.op_id = op_mul; incoming.prec = 2; incoming.right_assoc = false; break;
                    case '/': incoming.op_id = op_div; incoming.prec = 2; incoming.right_assoc = false; break;
                    case '%': incoming.op_id = op_mod; incoming.prec = 2; incoming.right_assoc = false; break;
                    case '^': incoming.op_id = op_pow; incoming.prec = 3; incoming.right_assoc = true;  break;
                    default: break;
                    }
                }

                while (!op_stack.empty()) {
                    const auto& top = op_stack.back();
                    if (top.kind == StackOpKind::LParen || top.kind == StackOpKind::Function) {
                        break;
                    }
                    const bool should_pop = incoming.right_assoc
                        ? (top.prec > incoming.prec)
                        : (top.prec >= incoming.prec);
                    if (!should_pop) {
                        break;
                    }
                    if (!reduce_one()) return std::nullopt;
                }

                op_stack.push_back(incoming);
                ++pos;
                expect_operand = true;
                continue;
            }

            rep.report(ErrorEval::ParseSyntaxError, "Unexpected character '{}' at position {}", c, pos);
            return std::nullopt;
        }

        if (expect_operand) {
            rep.report(ErrorEval::ParseSyntaxError, "Unexpected end of expression");
            return std::nullopt;
        }

        while (!op_stack.empty()) {
            if (op_stack.back().kind == StackOpKind::LParen) {
                rep.report(ErrorEval::ParseSyntaxError, "Unclosed '(' in expression");
                return std::nullopt;
            }
            if (!reduce_one()) return std::nullopt;
        }

        if (val_stack.size() != 1) {
            rep.report(ErrorEval::ParseSyntaxError, "Malformed expression: leftover operands");
            return std::nullopt;
        }

        return std::move(val_stack.back());
    }

    /// 便捷计算器接口：解析并立即求值（出错返回 nullopt）
    template<IsValueType ValueType = double>
        requires (std::integral<ValueType> || std::floating_point<ValueType>)
    [[nodiscard]] inline std::optional<ValueType> eval_expr(
        const Executor<ValueType>& exec,
        std::string_view expr_str,
        Reporter rep = Reporter::silent()
    ) {
        auto expr = parse<ValueType>(*exec.ctx, expr_str, rep);
        if (!expr.has_value()) {
            return std::nullopt;
        }
        return exec.execute(*expr, rep);
    }

} // namespace alib0::eval::math

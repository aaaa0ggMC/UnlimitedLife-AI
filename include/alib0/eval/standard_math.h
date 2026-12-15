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
#include <functional>
#include <simd>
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

    /// 触发 SIMD 归约（+ / * / min / max）的最小操作数阈值（登记于 REGISTRY.md）
    inline constexpr std::size_t eval_math_simd_threshold = 8;

    /// 标量数学类型扩展特征（内置整型/浮点开箱即用；自定义 BCD / 定点数等类型可特化此模板无缝接入 standard_math）
    template<class T>
    struct MathTraits {
        static constexpr bool is_signed = std::floating_point<T> || std::signed_integral<T>;

        [[nodiscard]] static constexpr T zero() noexcept { return T { 0 }; }
        [[nodiscard]] static constexpr T one() noexcept { return T { 1 }; }

        [[nodiscard]] static inline std::optional<T> parse_literal(std::string_view sv) noexcept {
            if constexpr (std::floating_point<T> || std::integral<T>) {
                if (auto v = alib0::internal::parse_f64_exact(sv)) {
                    return static_cast<T>(*v);
                }
            }
            return std::nullopt;
        }

        [[nodiscard]] static inline T from_double(double v) noexcept { return static_cast<T>(v); }
        [[nodiscard]] static inline double to_double(const T& v) noexcept { return static_cast<double>(v); }

        [[nodiscard]] static inline T neg(const T& v) noexcept { return static_cast<T>(-v); }
        [[nodiscard]] static inline T abs(const T& v) noexcept {
            if constexpr (std::floating_point<T>) return std::fabs(v);
            else if constexpr (std::signed_integral<T>) return v < T { 0 } ? static_cast<T>(-v) : v;
            else return v;
        }
        [[nodiscard]] static inline T mod(const T& a, const T& b) noexcept {
            if constexpr (std::floating_point<T>) return std::fmod(a, b);
            else return static_cast<T>(a % b);
        }
        [[nodiscard]] static inline T pow(const T& a, const T& b) noexcept { return from_double(std::pow(to_double(a), to_double(b))); }
        [[nodiscard]] static inline T sin(const T& v) noexcept { return from_double(std::sin(to_double(v))); }
        [[nodiscard]] static inline T cos(const T& v) noexcept { return from_double(std::cos(to_double(v))); }
        [[nodiscard]] static inline T tan(const T& v) noexcept { return from_double(std::tan(to_double(v))); }
        [[nodiscard]] static inline T asin(const T& v) noexcept { return from_double(std::asin(to_double(v))); }
        [[nodiscard]] static inline T acos(const T& v) noexcept { return from_double(std::acos(to_double(v))); }
        [[nodiscard]] static inline T atan(const T& v) noexcept { return from_double(std::atan(to_double(v))); }
        [[nodiscard]] static inline T atan2(const T& y, const T& x) noexcept { return from_double(std::atan2(to_double(y), to_double(x))); }
        [[nodiscard]] static inline T sqrt(const T& v) noexcept { return from_double(std::sqrt(to_double(v))); }
        [[nodiscard]] static inline T cbrt(const T& v) noexcept { return from_double(std::cbrt(to_double(v))); }
        [[nodiscard]] static inline T exp(const T& v) noexcept { return from_double(std::exp(to_double(v))); }
        [[nodiscard]] static inline T log(const T& v) noexcept { return from_double(std::log(to_double(v))); }
        [[nodiscard]] static inline T log2(const T& v) noexcept { return from_double(std::log2(to_double(v))); }
        [[nodiscard]] static inline T log10(const T& v) noexcept { return from_double(std::log10(to_double(v))); }
        [[nodiscard]] static inline T floor(const T& v) noexcept { return from_double(std::floor(to_double(v))); }
        [[nodiscard]] static inline T ceil(const T& v) noexcept { return from_double(std::ceil(to_double(v))); }
        [[nodiscard]] static inline T round(const T& v) noexcept { return from_double(std::round(to_double(v))); }
    };

    /// 标准数学值类型概念（支持四则、比较与 MathTraits<T>，兼容内置数值与自定义 BCD/定点数；登记于 REGISTRY.md）
    template<class T>
    concept IsMathValueType =
        IsValueType<T> &&
        requires(const T& a, const T& b, T& mut_a, std::string_view sv) {
            { a + b } -> std::convertible_to<T>;
            { a - b } -> std::convertible_to<T>;
            { a * b } -> std::convertible_to<T>;
            { a / b } -> std::convertible_to<T>;
            mut_a += b;
            mut_a *= b;
            { a < b } -> std::convertible_to<bool>;
            { a == b } -> std::convertible_to<bool>;
            { MathTraits<T>::zero() } -> std::convertible_to<T>;
            { MathTraits<T>::one() } -> std::convertible_to<T>;
            { MathTraits<T>::parse_literal(sv) } -> std::same_as<std::optional<T>>;
        };

    namespace simd_reduce {

        template<class T>
        concept IsSimdArithmetic =
            (std::floating_point<T> || std::integral<T>) &&
            !std::same_as<T, bool> &&
            requires { typename std::simd::vec<T>; };

        /// 多操作数加法归约（基于 C++26 <simd> 4 路并行累加，自动适配 SSE2/AVX2/AVX-512/NEON，零平台宏）
        template<IsValueType ValueType>
        [[nodiscard]] inline ValueType sum(std::span<const ValueType> vals) noexcept {
            const std::size_t n = vals.size();
            if (n == 0) return ValueType {};
            const ValueType* p = vals.data();

            if constexpr (IsSimdArithmetic<ValueType>) {
                if (n >= eval_math_simd_threshold) {
                    using V = std::simd::vec<ValueType>;
                    constexpr std::size_t W = V::size();
                    V a0(ValueType { 0 });
                    V a1(ValueType { 0 });
                    V a2(ValueType { 0 });
                    V a3(ValueType { 0 });
                    std::size_t i = 0;
                    for (; i + 4 * W <= n; i += 4 * W) {
                        a0 += V(std::span<const ValueType, W>(p + i, W));
                        a1 += V(std::span<const ValueType, W>(p + i + W, W));
                        a2 += V(std::span<const ValueType, W>(p + i + 2 * W, W));
                        a3 += V(std::span<const ValueType, W>(p + i + 3 * W, W));
                    }
                    a0 = (a0 + a1) + (a2 + a3);
                    for (; i + W <= n; i += W) {
                        a0 += V(std::span<const ValueType, W>(p + i, W));
                    }
                    ValueType acc = std::simd::reduce(a0);
                    for (; i < n; ++i) acc += p[i];
                    return acc;
                }
            }

            ValueType acc = p[0];
            for (std::size_t i = 1; i < n; ++i) acc += p[i];
            return acc;
        }

        /// 多操作数乘法归约（基于 C++26 <simd> 4 路并行累乘）
        template<IsValueType ValueType>
        [[nodiscard]] inline ValueType product(std::span<const ValueType> vals) noexcept {
            const std::size_t n = vals.size();
            if (n == 0) return ValueType {};
            const ValueType* p = vals.data();

            if constexpr (IsSimdArithmetic<ValueType>) {
                if (n >= eval_math_simd_threshold) {
                    using V = std::simd::vec<ValueType>;
                    constexpr std::size_t W = V::size();
                    V a0(ValueType { 1 });
                    V a1(ValueType { 1 });
                    V a2(ValueType { 1 });
                    V a3(ValueType { 1 });
                    std::size_t i = 0;
                    for (; i + 4 * W <= n; i += 4 * W) {
                        a0 *= V(std::span<const ValueType, W>(p + i, W));
                        a1 *= V(std::span<const ValueType, W>(p + i + W, W));
                        a2 *= V(std::span<const ValueType, W>(p + i + 2 * W, W));
                        a3 *= V(std::span<const ValueType, W>(p + i + 3 * W, W));
                    }
                    a0 = (a0 * a1) * (a2 * a3);
                    for (; i + W <= n; i += W) {
                        a0 *= V(std::span<const ValueType, W>(p + i, W));
                    }
                    ValueType acc = std::simd::reduce(a0, std::multiplies<>{});
                    for (; i < n; ++i) acc *= p[i];
                    return acc;
                }
            }

            ValueType acc = p[0];
            for (std::size_t i = 1; i < n; ++i) acc *= p[i];
            return acc;
        }

        /// 多操作数 min / max 归约（基于 C++26 <simd> 向量比较）
        template<bool IsMax, IsValueType ValueType>
        [[nodiscard]] inline ValueType minmax(std::span<const ValueType> vals) noexcept {
            const std::size_t n = vals.size();
            if (n == 0) return ValueType {};
            const ValueType* p = vals.data();

            if constexpr (IsSimdArithmetic<ValueType>) {
                using V = std::simd::vec<ValueType>;
                constexpr std::size_t W = V::size();
                if (n >= eval_math_simd_threshold && n >= 2 * W) {
                    V a0(std::span<const ValueType, W>(p, W));
                    V a1(std::span<const ValueType, W>(p + W, W));
                    std::size_t i = 2 * W;
                    for (; i + 2 * W <= n; i += 2 * W) {
                        if constexpr (IsMax) {
                            a0 = std::simd::max(a0, V(std::span<const ValueType, W>(p + i, W)));
                            a1 = std::simd::max(a1, V(std::span<const ValueType, W>(p + i + W, W)));
                        } else {
                            a0 = std::simd::min(a0, V(std::span<const ValueType, W>(p + i, W)));
                            a1 = std::simd::min(a1, V(std::span<const ValueType, W>(p + i + W, W)));
                        }
                    }
                    a0 = IsMax ? std::simd::max(a0, a1) : std::simd::min(a0, a1);
                    for (; i + W <= n; i += W) {
                        a0 = IsMax
                            ? std::simd::max(a0, V(std::span<const ValueType, W>(p + i, W)))
                            : std::simd::min(a0, V(std::span<const ValueType, W>(p + i, W)));
                    }
                    ValueType acc = IsMax ? std::simd::reduce_max(a0) : std::simd::reduce_min(a0);
                    for (; i < n; ++i) {
                        if constexpr (IsMax) { if (acc < p[i]) acc = p[i]; }
                        else { if (p[i] < acc) acc = p[i]; }
                    }
                    return acc;
                }
            }

            ValueType acc = p[0];
            for (std::size_t i = 1; i < n; ++i) {
                if constexpr (IsMax) { if (acc < p[i]) acc = p[i]; }
                else { if (p[i] < acc) acc = p[i]; }
            }
            return acc;
        }

    } // namespace simd_reduce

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

        // 1..4: 四则运算（+ / * 大规模操作数走 SIMD 归约，连减优先归约为 + (-x)）
        reg("+", [](std::span<const ValueType> vals, ValueType& out) {
            out = simd_reduce::sum(vals);
        });
        reg("-", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.empty()) { out = ValueType {}; return; }
            if (vals.size() == 1) { out = vals[0]; return; }
            // a - b - c - ... == a - sum(b, c, ...)：多减数同样受益于 SIMD 归约
            out = vals[0] - simd_reduce::sum(vals.subspan(1));
        });
        reg("*", [](std::span<const ValueType> vals, ValueType& out) {
            out = simd_reduce::product(vals);
        });
        reg("/", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.empty()) { out = ValueType {}; return; }
            if (vals.size() == 1) { out = vals[0]; return; }
            if constexpr (std::floating_point<ValueType>) {
                // a / b / c / ... == a / product(b, c, ...)
                out = vals[0] / simd_reduce::product(vals.subspan(1));
            } else {
                ValueType acc = vals[0];
                for (const auto& v : vals.subspan(1)) acc = acc / v;
                out = acc;
            }
        });

        // 5..7: mod / pow / neg（经由 MathTraits<ValueType> 兼容自定义 BCD / 定点数）
        reg("%", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.size() < 2) { out = MathTraits<ValueType>::zero(); return; }
            out = MathTraits<ValueType>::mod(vals[0], vals[1]);
        });
        reg("^", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.size() < 2) { out = MathTraits<ValueType>::zero(); return; }
            out = MathTraits<ValueType>::pow(vals[0], vals[1]);
        });
        reg("neg", [](std::span<const ValueType> vals, ValueType& out) {
            if (vals.empty()) { out = MathTraits<ValueType>::zero(); return; }
            out = MathTraits<ValueType>::neg(vals[0]);
        });

        // 8..24: 一元与二元初等数学函数
        reg("sin", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::sin(vals[0]);
        });
        reg("cos", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::cos(vals[0]);
        });
        reg("tan", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::tan(vals[0]);
        });
        reg("asin", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::asin(vals[0]);
        });
        reg("acos", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::acos(vals[0]);
        });
        reg("atan", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::atan(vals[0]);
        });
        reg("atan2", [](std::span<const ValueType> vals, ValueType& out) {
            out = (vals.size() < 2) ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::atan2(vals[0], vals[1]);
        });
        reg("sqrt", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::sqrt(vals[0]);
        });
        reg("cbrt", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::cbrt(vals[0]);
        });
        reg("exp", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::exp(vals[0]);
        });
        reg("log", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::log(vals[0]);
        });
        reg("log2", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::log2(vals[0]);
        });
        reg("log10", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::log10(vals[0]);
        });
        reg("abs", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::abs(vals[0]);
        });
        reg("floor", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::floor(vals[0]);
        });
        reg("ceil", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::ceil(vals[0]);
        });
        reg("round", [](std::span<const ValueType> vals, ValueType& out) {
            out = vals.empty() ? MathTraits<ValueType>::zero() : MathTraits<ValueType>::round(vals[0]);
        });

        // 25..27: min / max / clamp（min / max 支持 SIMD 向量归约）
        reg("min", [](std::span<const ValueType> vals, ValueType& out) {
            out = simd_reduce::minmax<false>(vals);
        });
        reg("max", [](std::span<const ValueType> vals, ValueType& out) {
            out = simd_reduce::minmax<true>(vals);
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
    template<IsValueType V, std::convertible_to<V> U> [[nodiscard]] inline Expression<V> operator-(Expression<V> a, const U& b) {
        if constexpr (std::floating_point<V> || std::signed_integral<V>) {
            a.apply(op_add, Operand<V>::from_literal(static_cast<V>(-static_cast<V>(b))), true);
        } else {
            a.apply(op_sub, Operand<V>::from_literal(static_cast<V>(b)), true);
        }
        return a;
    }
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
    template<IsMathValueType ValueType = double>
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
                auto parsed = MathTraits<ValueType>::parse_literal(num_sv);
                if (!parsed.has_value()) {
                    rep.report(ErrorEval::ParseSyntaxError, "Failed to parse numeric literal '{}'", num_sv);
                    return std::nullopt;
                }
                val_stack.push_back(Expression<ValueType>::constant(ctx, std::move(*parsed)));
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
                    val_stack.push_back(Expression<ValueType>::constant(ctx, MathTraits<ValueType>::from_double(math_pi)));
                } else if (ident == "e" || ident == "E") {
                    val_stack.push_back(Expression<ValueType>::constant(ctx, MathTraits<ValueType>::from_double(math_e)));
                } else if (ident == "tau" || ident == "TAU") {
                    val_stack.push_back(Expression<ValueType>::constant(ctx, MathTraits<ValueType>::from_double(math_tau)));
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

    /// 标准数学代数优化 Pass（迭代无递归）：
    /// 1. 连减改写为加上负数（`a - b` -> `a + (-b)`），浮点除以非零常量改写为乘倒数
    /// 2. 扁平化融合嵌套的 `+` / `*` / `min` / `max` 链为单条多操作数指令，触发 C++26 `<simd>` 归约
    /// 3. 合并单指令内所有字面量，消除 `+ 0` / `* 1` 恒等元与 `* 0` 零元吸收
    /// 4. 执行 `fold_constants` 常量折叠与死指令清理
    template<IsMathValueType ValueType = double>
    inline bool optimize_math(
        Expression<ValueType>& expr,
        const Executor<ValueType>& exec,
        Reporter rep = Reporter::silent()
    ) {
        if (!expr.valid() || expr.ctx != exec.ctx) {
            rep.report(ErrorEval::ContextMismatch, "optimize_math requires Expression and Executor from the same Context");
            return false;
        }
        if (expr.ops.empty()) {
            return true;
        }

        std::pmr::memory_resource* mr = expr.ctx->get_allocator();

        // Pass 1: 收集每个可融合加减链的正项与负项，改写为 (sum(pos) - sum(neg)) 彻底消除大量 op_neg，
        //         同时将浮点除以非零常量改写为乘倒数
        {
            const std::size_t orig_n = expr.ops.size();
            const std::size_t orig_slots = expr.next_slot;

            std::pmr::vector<std::size_t> use_count(orig_slots, 0, mr);
            std::pmr::vector<std::size_t> producer(orig_slots, std::numeric_limits<std::size_t>::max(), mr);
            for (std::size_t i = 0; i < orig_n; ++i) {
                const auto& inst = expr.ops[i];
                if (inst.output_slot < orig_slots) {
                    producer[inst.output_slot] = i;
                }
                for (const auto& arg : inst.args) {
                    if (arg.kind == OperandKind::Slot && arg.index < orig_slots) {
                        ++use_count[arg.index];
                    }
                }
            }
            if (expr.result.kind == OperandKind::Slot && expr.result.index < orig_slots) {
                ++use_count[expr.result.index];
            }

            std::pmr::vector<bool> consumed(orig_n, false, mr);
            std::pmr::vector<Operation<ValueType>> rewritten(mr);
            rewritten.reserve(orig_n);

            // 迭代展开以 inst_idx 为根的 +/- 树，拆分为 pos_terms 与 neg_terms（零递归）
            struct SignItem {
                Operand<ValueType> op;
                bool positive;
            };
            std::pmr::vector<SignItem> work(mr);
            std::pmr::vector<Operand<ValueType>> pos_terms(mr);
            std::pmr::vector<Operand<ValueType>> neg_terms(mr);

            // 仅对“链顶”（不被外层 +/- 单次消费的 +/- 节点）执行正负分桶
            auto is_addsub_root = [&](std::size_t idx) noexcept -> bool {
                const auto& inst = expr.ops[idx];
                if (inst.op_id != op_add && inst.op_id != op_sub) return false;
                if (inst.output_slot >= orig_slots || use_count[inst.output_slot] != 1) return true;
                if (expr.result.kind == OperandKind::Slot && expr.result.index == inst.output_slot) return true;
                for (std::size_t j = idx + 1; j < orig_n; ++j) {
                    const auto& user = expr.ops[j];
                    for (const auto& a : user.args) {
                        if (a.kind == OperandKind::Slot && a.index == inst.output_slot) {
                            return user.op_id != op_add && user.op_id != op_sub;
                        }
                    }
                }
                return true;
            };

            // 先标出会被某个加减链顶吸收的内部 +/- 节点
            for (std::size_t i = orig_n; i > 0; --i) {
                const std::size_t idx = i - 1;
                if (consumed[idx] || !is_addsub_root(idx)) continue;
                const auto& root = expr.ops[idx];
                if (root.op_id != op_add && root.op_id != op_sub) continue;

                // 仅当存在至少一个子 +/- 节点或减法时才有必要重组
                bool has_nested_or_sub = (root.op_id == op_sub);
                if (!has_nested_or_sub) {
                    for (const auto& a : root.args) {
                        if (a.kind == OperandKind::Slot && a.index < orig_slots && use_count[a.index] == 1) {
                            const std::size_t pidx = producer[a.index];
                            if (pidx < idx && (expr.ops[pidx].op_id == op_add || expr.ops[pidx].op_id == op_sub)) {
                                has_nested_or_sub = true;
                                break;
                            }
                        }
                    }
                }
                if (!has_nested_or_sub) continue;

                work.clear();
                for (const auto& a : root.args) {
                    work.push_back(SignItem { a, true });
                }
                if (root.op_id == op_sub) {
                    for (std::size_t k = 1; k < work.size(); ++k) {
                        work[k].positive = false;
                    }
                }
                while (!work.empty()) {
                    const SignItem cur = work.back();
                    work.pop_back();
                    if (cur.op.kind == OperandKind::Slot && cur.op.index < orig_slots && use_count[cur.op.index] == 1) {
                        const std::size_t pidx = producer[cur.op.index];
                        if (pidx < idx && !consumed[pidx]) {
                            const auto& prod = expr.ops[pidx];
                            if (prod.op_id == op_add || prod.op_id == op_sub) {
                                consumed[pidx] = true;
                                for (std::size_t k = 0; k < prod.args.size(); ++k) {
                                    const bool child_pos = (prod.op_id == op_add || k == 0) ? cur.positive : !cur.positive;
                                    work.push_back(SignItem { prod.args[k], child_pos });
                                }
                            }
                        }
                    }
                }
            }

            // 按拓扑顺序重建指令流
            for (std::size_t i = 0; i < orig_n; ++i) {
                if (consumed[i]) continue;
                auto& inst = expr.ops[i];

                if ((inst.op_id == op_add || inst.op_id == op_sub) && is_addsub_root(i)) {
                    work.clear();
                    pos_terms.clear();
                    neg_terms.clear();

                    for (std::size_t k = 0; k < inst.args.size(); ++k) {
                        const bool p = (inst.op_id == op_add || k == 0);
                        work.push_back(SignItem { inst.args[k], p });
                    }

                    while (!work.empty()) {
                        const SignItem cur = work.back();
                        work.pop_back();
                        if (cur.op.kind == OperandKind::Slot && cur.op.index < orig_slots && use_count[cur.op.index] == 1) {
                            const std::size_t pidx = producer[cur.op.index];
                            if (pidx < i && consumed[pidx]) {
                                const auto& prod = expr.ops[pidx];
                                for (std::size_t k = 0; k < prod.args.size(); ++k) {
                                    const bool child_pos = (prod.op_id == op_add || k == 0) ? cur.positive : !cur.positive;
                                    work.push_back(SignItem { prod.args[k], child_pos });
                                }
                                continue;
                            }
                        }
                        if (cur.positive) {
                            pos_terms.push_back(cur.op);
                        } else if (cur.op.kind == OperandKind::Literal && MathTraits<ValueType>::is_signed) {
                            pos_terms.push_back(Operand<ValueType>::from_literal(MathTraits<ValueType>::neg(cur.op.literal)));
                        } else {
                            neg_terms.push_back(cur.op);
                        }
                    }

                    if (neg_terms.empty()) {
                        auto& out_add = rewritten.emplace_back();
                        out_add.op_id = op_add;
                        out_add.output_slot = inst.output_slot;
                        out_add.args = std::move(pos_terms);
                        continue;
                    }

                    // 有正项与负项：pos_sum = +(pos...), neg_sum = +(neg...), out = pos_sum - neg_sum
                    Operand<ValueType> pos_op = Operand<ValueType>::from_literal(MathTraits<ValueType>::zero());
                    if (pos_terms.size() == 1) {
                        pos_op = pos_terms[0];
                    } else if (pos_terms.size() > 1) {
                        const SlotId ps = expr.next_slot++;
                        auto& pi = rewritten.emplace_back();
                        pi.op_id = op_add;
                        pi.output_slot = ps;
                        pi.args = std::move(pos_terms);
                        pos_op = Operand<ValueType>::from_slot(ps);
                    }

                    Operand<ValueType> neg_op = Operand<ValueType>::from_literal(MathTraits<ValueType>::zero());
                    if (neg_terms.size() == 1) {
                        neg_op = neg_terms[0];
                    } else if (neg_terms.size() > 1) {
                        const SlotId ns = expr.next_slot++;
                        auto& ni = rewritten.emplace_back();
                        ni.op_id = op_add;
                        ni.output_slot = ns;
                        ni.args = std::move(neg_terms);
                        neg_op = Operand<ValueType>::from_slot(ns);
                    }

                    auto& sub_inst = rewritten.emplace_back();
                    sub_inst.op_id = op_sub;
                    sub_inst.output_slot = inst.output_slot;
                    sub_inst.args.push_back(pos_op);
                    sub_inst.args.push_back(neg_op);
                    continue;
                }

                if constexpr (std::floating_point<ValueType>) {
                    if (inst.op_id == op_div && inst.args.size() == 2 &&
                        inst.args[1].kind == OperandKind::Literal &&
                        inst.args[1].literal != ValueType { 0 }) {
                        inst.op_id = op_mul;
                        inst.args[1].literal = static_cast<ValueType>(ValueType { 1 } / inst.args[1].literal);
                    }
                }
                rewritten.push_back(std::move(inst));
            }
            expr.ops = std::move(rewritten);
        }

        // Pass 2: 扁平化融合嵌套的同类全交换算子（+ / * / min / max）
        auto is_flattenable = [](OpId oid) noexcept {
            return oid == op_add || oid == op_mul || oid == op_min || oid == op_max;
        };

        {
            const std::size_t slot_n = expr.next_slot;
            std::pmr::vector<std::size_t> use_count(slot_n, 0, mr);
            std::pmr::vector<std::size_t> producer(slot_n, std::numeric_limits<std::size_t>::max(), mr);

            for (std::size_t i = 0; i < expr.ops.size(); ++i) {
                const auto& inst = expr.ops[i];
                if (inst.output_slot < slot_n) {
                    producer[inst.output_slot] = i;
                }
                for (const auto& arg : inst.args) {
                    if (arg.kind == OperandKind::Slot && arg.index < slot_n) {
                        ++use_count[arg.index];
                    }
                }
            }
            if (expr.result.kind == OperandKind::Slot && expr.result.index < slot_n) {
                ++use_count[expr.result.index];
            }

            std::pmr::vector<bool> dead(expr.ops.size(), false, mr);
            for (std::size_t i = 0; i < expr.ops.size(); ++i) {
                auto& inst = expr.ops[i];
                if (!is_flattenable(inst.op_id)) continue;

                std::pmr::vector<Operand<ValueType>> flat_args(mr);
                flat_args.reserve(inst.args.size());
                for (const auto& arg : inst.args) {
                    if (arg.kind == OperandKind::Slot && arg.index < slot_n && use_count[arg.index] == 1) {
                        const std::size_t pidx = producer[arg.index];
                        if (pidx < i && !dead[pidx] && expr.ops[pidx].op_id == inst.op_id) {
                            for (const auto& sub_arg : expr.ops[pidx].args) {
                                flat_args.push_back(sub_arg);
                            }
                            dead[pidx] = true;
                            continue;
                        }
                    }
                    flat_args.push_back(arg);
                }
                inst.args = std::move(flat_args);
            }

            std::pmr::vector<Operation<ValueType>> compacted(mr);
            compacted.reserve(expr.ops.size());
            for (std::size_t i = 0; i < expr.ops.size(); ++i) {
                if (!dead[i]) {
                    compacted.push_back(std::move(expr.ops[i]));
                }
            }
            expr.ops = std::move(compacted);
        }

        // Pass 3: 单指令内字面量归并 + 恒等元（+0 / *1）消除 + 零元（*0）吸收
        {
            const std::size_t slot_n = expr.next_slot;
            std::pmr::vector<std::optional<Operand<ValueType>>> replacements(slot_n, std::nullopt, mr);
            std::pmr::vector<Operation<ValueType>> kept(mr);
            kept.reserve(expr.ops.size());

            for (auto& inst : expr.ops) {
                for (auto& arg : inst.args) {
                    if (arg.kind == OperandKind::Slot && arg.index < slot_n && replacements[arg.index].has_value()) {
                        arg = *replacements[arg.index];
                    }
                }

                if (inst.op_id == op_add && inst.args.size() >= 2) {
                    ValueType lit_acc = MathTraits<ValueType>::zero();
                    bool has_lit = false;
                    std::pmr::vector<Operand<ValueType>> non_lits(mr);
                    non_lits.reserve(inst.args.size());
                    for (const auto& arg : inst.args) {
                        if (arg.kind == OperandKind::Literal) {
                            lit_acc = lit_acc + arg.literal;
                            has_lit = true;
                        } else {
                            non_lits.push_back(arg);
                        }
                    }
                    if (non_lits.empty()) {
                        replacements[inst.output_slot] = Operand<ValueType>::from_literal(lit_acc);
                        continue;
                    }
                    if (has_lit && !(lit_acc == MathTraits<ValueType>::zero())) {
                        non_lits.push_back(Operand<ValueType>::from_literal(lit_acc));
                    }
                    if (non_lits.size() == 1) {
                        replacements[inst.output_slot] = non_lits[0];
                        continue;
                    }
                    inst.args = std::move(non_lits);
                } else if (inst.op_id == op_mul && inst.args.size() >= 2) {
                    ValueType lit_acc = MathTraits<ValueType>::one();
                    bool has_lit = false;
                    std::pmr::vector<Operand<ValueType>> non_lits(mr);
                    non_lits.reserve(inst.args.size());
                    for (const auto& arg : inst.args) {
                        if (arg.kind == OperandKind::Literal) {
                            lit_acc = lit_acc * arg.literal;
                            has_lit = true;
                        } else {
                            non_lits.push_back(arg);
                        }
                    }
                    if (has_lit && lit_acc == MathTraits<ValueType>::zero()) {
                        replacements[inst.output_slot] = Operand<ValueType>::from_literal(MathTraits<ValueType>::zero());
                        continue;
                    }
                    if (non_lits.empty()) {
                        replacements[inst.output_slot] = Operand<ValueType>::from_literal(lit_acc);
                        continue;
                    }
                    if (has_lit && !(lit_acc == MathTraits<ValueType>::one())) {
                        non_lits.push_back(Operand<ValueType>::from_literal(lit_acc));
                    }
                    if (non_lits.size() == 1) {
                        replacements[inst.output_slot] = non_lits[0];
                        continue;
                    }
                    inst.args = std::move(non_lits);
                }

                kept.push_back(std::move(inst));
            }

            if (expr.result.kind == OperandKind::Slot && expr.result.index < slot_n && replacements[expr.result.index].has_value()) {
                expr.result = *replacements[expr.result.index];
            }
            expr.ops = std::move(kept);
        }

        // Pass 4: 全局常量折叠收尾
        return expr.fold_constants(exec, rep);
    }

    // ==================== 紧凑寄存器半字节码 VM（CompiledMath / compile_math） ====================

    /// 寄存器半字节码操作码（16 字节紧凑指令，4 条/缓存行，零 OperandKind 分支、零间接调用）
    enum class MathByteOp : std::uint8_t {
        Add2 = 0, Sub2, Mul2, Div2, Mod2, Pow2, Min2, Max2, Atan2,
        Neg, Sin, Cos, Tan, Asin, Acos, Atan, Sqrt, Cbrt, Exp, Log, Log2, Log10, Abs, Floor, Ceil, Round,
        Clamp3,
        SumN, SubN, ProdN, DivN, MinN, MaxN,
        Custom
    };

    /// 可复用的寄存器文件缓存（常量只装载一次，热路径仅刷新实际用到的符号寄存器）
    template<IsValueType ValueType = double>
    struct MathCache {
        std::pmr::vector<ValueType> regs;
        std::pmr::vector<ValueType> scratch;
        std::uint64_t bound_tag { 0 };

        explicit MathCache(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
            : regs(mem)
            , scratch(mem) {}

        explicit MathCache(const Context<ValueType>& ctx)
            : MathCache(ctx.get_allocator()) {}
    };

    /// 编译后的紧凑寄存器半字节码程序（内置算子走 switch 内联 + C++26 <simd>，自定义算子无缝回退 Executor）
    template<IsMathValueType ValueType = double>
    struct CompiledMath {
        struct Inst {
            MathByteOp op { MathByteOp::Add2 };
            std::uint8_t pad { 0 };
            std::uint16_t dst { 0 };
            std::uint16_t a { 0 };
            std::uint16_t b { 0 };
            std::uint16_t c { 0 };
            std::uint16_t count { 0 };
            std::uint32_t extra { 0 }; ///< 多参时为 extra_regs 起始偏移；Custom 时为 OpId
        };

        struct SymBinding {
            SymbolId sym_id { eval_invalid_id };
            std::uint16_t reg { 0 };
        };

        const Executor<ValueType>* exec { nullptr };
        std::pmr::vector<ValueType> consts;
        std::pmr::vector<SymBinding> sym_bindings;
        std::pmr::vector<Inst> code;
        std::pmr::vector<std::uint16_t> extra_regs;
        std::uint16_t total_regs { 0 };
        std::uint16_t result_reg { 0 };
        std::uint64_t tag { 0 };

        explicit CompiledMath(const Executor<ValueType>& e)
            : exec(&e)
            , consts(e.ctx->get_allocator())
            , sym_bindings(e.ctx->get_allocator())
            , code(e.ctx->get_allocator())
            , extra_regs(e.ctx->get_allocator()) {
            tag = reinterpret_cast<std::uintptr_t>(this) ^ 0x9E3779B97F4A7C15ULL;
        }

        [[nodiscard]] inline bool valid() const noexcept { return exec != nullptr; }
        [[nodiscard]] inline std::size_t inst_count() const noexcept { return code.size(); }

        /// 寄存器字节码执行热路径（零堆分配、零 OperandKind 分支、内置算子全内联）
        [[nodiscard]] inline ValueType run(MathCache<ValueType>& cache) const {
            if (!exec || total_regs == 0) return ValueType {};

            if (cache.bound_tag != tag || cache.regs.size() < total_regs) [[unlikely]] {
                cache.regs.resize(total_regs);
                for (std::size_t i = 0; i < consts.size(); ++i) {
                    cache.regs[i] = consts[i];
                }
                cache.bound_tag = tag;
            }

            ValueType* __restrict r = cache.regs.data();
            const auto& ctx = *exec->ctx;
            for (const auto& sb : sym_bindings) {
                r[sb.reg] = ctx.symbol_data(sb.sym_id).value;
            }

            for (const auto& inst : code) {
                switch (inst.op) {
                case MathByteOp::Add2:  r[inst.dst] = r[inst.a] + r[inst.b]; break;
                case MathByteOp::Sub2:  r[inst.dst] = r[inst.a] - r[inst.b]; break;
                case MathByteOp::Mul2:  r[inst.dst] = r[inst.a] * r[inst.b]; break;
                case MathByteOp::Div2:  r[inst.dst] = r[inst.a] / r[inst.b]; break;
                case MathByteOp::Mod2:  r[inst.dst] = MathTraits<ValueType>::mod(r[inst.a], r[inst.b]); break;
                case MathByteOp::Pow2:  r[inst.dst] = MathTraits<ValueType>::pow(r[inst.a], r[inst.b]); break;
                case MathByteOp::Min2:  r[inst.dst] = (r[inst.a] < r[inst.b]) ? r[inst.a] : r[inst.b]; break;
                case MathByteOp::Max2:  r[inst.dst] = (r[inst.b] < r[inst.a]) ? r[inst.a] : r[inst.b]; break;
                case MathByteOp::Atan2: r[inst.dst] = MathTraits<ValueType>::atan2(r[inst.a], r[inst.b]); break;

                case MathByteOp::Neg:   r[inst.dst] = MathTraits<ValueType>::neg(r[inst.a]); break;
                case MathByteOp::Sin:   r[inst.dst] = MathTraits<ValueType>::sin(r[inst.a]); break;
                case MathByteOp::Cos:   r[inst.dst] = MathTraits<ValueType>::cos(r[inst.a]); break;
                case MathByteOp::Tan:   r[inst.dst] = MathTraits<ValueType>::tan(r[inst.a]); break;
                case MathByteOp::Asin:  r[inst.dst] = MathTraits<ValueType>::asin(r[inst.a]); break;
                case MathByteOp::Acos:  r[inst.dst] = MathTraits<ValueType>::acos(r[inst.a]); break;
                case MathByteOp::Atan:  r[inst.dst] = MathTraits<ValueType>::atan(r[inst.a]); break;
                case MathByteOp::Sqrt:  r[inst.dst] = MathTraits<ValueType>::sqrt(r[inst.a]); break;
                case MathByteOp::Cbrt:  r[inst.dst] = MathTraits<ValueType>::cbrt(r[inst.a]); break;
                case MathByteOp::Exp:   r[inst.dst] = MathTraits<ValueType>::exp(r[inst.a]); break;
                case MathByteOp::Log:   r[inst.dst] = MathTraits<ValueType>::log(r[inst.a]); break;
                case MathByteOp::Log2:  r[inst.dst] = MathTraits<ValueType>::log2(r[inst.a]); break;
                case MathByteOp::Log10: r[inst.dst] = MathTraits<ValueType>::log10(r[inst.a]); break;
                case MathByteOp::Abs:   r[inst.dst] = MathTraits<ValueType>::abs(r[inst.a]); break;
                case MathByteOp::Floor: r[inst.dst] = MathTraits<ValueType>::floor(r[inst.a]); break;
                case MathByteOp::Ceil:  r[inst.dst] = MathTraits<ValueType>::ceil(r[inst.a]); break;
                case MathByteOp::Round: r[inst.dst] = MathTraits<ValueType>::round(r[inst.a]); break;

                case MathByteOp::Clamp3:
                    r[inst.dst] = std::clamp(r[inst.a], r[inst.b], r[inst.c]);
                    break;

                case MathByteOp::SumN:
                case MathByteOp::SubN:
                case MathByteOp::ProdN:
                case MathByteOp::DivN:
                case MathByteOp::MinN:
                case MathByteOp::MaxN: {
                    cache.scratch.clear();
                    const std::uint16_t* idxs = extra_regs.data() + inst.extra;
                    for (std::uint16_t k = 0; k < inst.count; ++k) {
                        cache.scratch.push_back(r[idxs[k]]);
                    }
                    const std::span<const ValueType> sp(cache.scratch.data(), cache.scratch.size());
                    if (inst.op == MathByteOp::SumN) {
                        r[inst.dst] = simd_reduce::sum(sp);
                    } else if (inst.op == MathByteOp::SubN) {
                        r[inst.dst] = sp[0] - simd_reduce::sum(sp.subspan(1));
                    } else if (inst.op == MathByteOp::ProdN) {
                        r[inst.dst] = simd_reduce::product(sp);
                    } else if (inst.op == MathByteOp::DivN) {
                        if constexpr (std::floating_point<ValueType>) {
                            r[inst.dst] = sp[0] / simd_reduce::product(sp.subspan(1));
                        } else {
                            ValueType acc = sp[0];
                            for (const auto& v : sp.subspan(1)) acc = acc / v;
                            r[inst.dst] = acc;
                        }
                    } else if (inst.op == MathByteOp::MinN) {
                        r[inst.dst] = simd_reduce::minmax<false>(sp);
                    } else {
                        r[inst.dst] = simd_reduce::minmax<true>(sp);
                    }
                    break;
                }

                case MathByteOp::Custom: {
                    cache.scratch.clear();
                    const std::uint16_t* idxs = extra_regs.data() + inst.a;
                    for (std::uint16_t k = 0; k < inst.count; ++k) {
                        cache.scratch.push_back(r[idxs[k]]);
                    }
                    if (exec->has_operator(inst.extra)) {
                        exec->funcs[inst.extra](
                            std::span<const ValueType>(cache.scratch.data(), cache.scratch.size()),
                            r[inst.dst]
                        );
                    }
                    break;
                }
                }
            }

            return r[result_reg];
        }

        [[nodiscard]] inline ValueType run() const {
            MathCache<ValueType> cache(*exec->ctx);
            return run(cache);
        }
    };

    /// 将 Expression 优化并降级编译为紧凑寄存器半字节码 `CompiledMath`
    template<IsMathValueType ValueType = double>
    [[nodiscard]] inline CompiledMath<ValueType> compile_math(
        Expression<ValueType> expr,
        const Executor<ValueType>& exec,
        Reporter rep = Reporter::silent()
    ) {
        CompiledMath<ValueType> prog(exec);
        if (!expr.valid() || expr.ctx != exec.ctx) {
            rep.report(ErrorEval::ContextMismatch, "compile_math requires Expression and Executor from the same Context");
            return prog;
        }

        (void)optimize_math(expr, exec, rep);

        std::pmr::memory_resource* mr = exec.ctx->get_allocator();

        // 1. 收集去重后的常量与符号，规划统一寄存器编号：[consts][symbols][temp_slots]
        auto add_const = [&](ValueType v) -> std::uint16_t {
            for (std::size_t i = 0; i < prog.consts.size(); ++i) {
                if (prog.consts[i] == v) return static_cast<std::uint16_t>(i);
            }
            const auto idx = static_cast<std::uint16_t>(prog.consts.size());
            prog.consts.push_back(v);
            return idx;
        };

        std::pmr::vector<SymbolId> unique_syms(mr);
        auto add_sym = [&](SymbolId sid) -> std::size_t {
            for (std::size_t i = 0; i < unique_syms.size(); ++i) {
                if (unique_syms[i] == sid) return i;
            }
            const std::size_t idx = unique_syms.size();
            unique_syms.push_back(sid);
            return idx;
        };

        auto scan_operand = [&](const Operand<ValueType>& o) {
            if (o.kind == OperandKind::Literal) (void)add_const(o.literal);
            else if (o.kind == OperandKind::Symbol) (void)add_sym(o.index);
        };

        for (const auto& inst : expr.ops) {
            for (const auto& arg : inst.args) scan_operand(arg);
        }
        scan_operand(expr.result);

        const std::uint16_t sym_base = static_cast<std::uint16_t>(prog.consts.size());
        prog.sym_bindings.reserve(unique_syms.size());
        for (std::size_t i = 0; i < unique_syms.size(); ++i) {
            prog.sym_bindings.push_back(typename CompiledMath<ValueType>::SymBinding {
                .sym_id = unique_syms[i],
                .reg = static_cast<std::uint16_t>(sym_base + i)
            });
        }

        std::uint16_t next_reg = static_cast<std::uint16_t>(sym_base + unique_syms.size());
        std::pmr::vector<std::uint16_t> slot_to_reg(expr.next_slot, std::numeric_limits<std::uint16_t>::max(), mr);

        auto resolve_reg = [&](const Operand<ValueType>& o) -> std::uint16_t {
            if (o.kind == OperandKind::Literal) return add_const(o.literal);
            if (o.kind == OperandKind::Symbol) return static_cast<std::uint16_t>(sym_base + add_sym(o.index));
            if (o.index < slot_to_reg.size() && slot_to_reg[o.index] != std::numeric_limits<std::uint16_t>::max()) {
                return slot_to_reg[o.index];
            }
            return 0;
        };

        prog.code.reserve(expr.ops.size());
        for (const auto& inst : expr.ops) {
            const std::uint16_t dst_reg = next_reg++;
            if (inst.output_slot < slot_to_reg.size()) {
                slot_to_reg[inst.output_slot] = dst_reg;
            }

            typename CompiledMath<ValueType>::Inst bi {};
            bi.dst = dst_reg;
            const std::size_t argc = inst.args.size();

            bool emitted = false;
            if (argc == 1) {
                bi.a = resolve_reg(inst.args[0]);
                switch (inst.op_id) {
                case op_neg:   bi.op = MathByteOp::Neg;   emitted = true; break;
                case op_sin:   bi.op = MathByteOp::Sin;   emitted = true; break;
                case op_cos:   bi.op = MathByteOp::Cos;   emitted = true; break;
                case op_tan:   bi.op = MathByteOp::Tan;   emitted = true; break;
                case op_asin:  bi.op = MathByteOp::Asin;  emitted = true; break;
                case op_acos:  bi.op = MathByteOp::Acos;  emitted = true; break;
                case op_atan:  bi.op = MathByteOp::Atan;  emitted = true; break;
                case op_sqrt:  bi.op = MathByteOp::Sqrt;  emitted = true; break;
                case op_cbrt:  bi.op = MathByteOp::Cbrt;  emitted = true; break;
                case op_exp:   bi.op = MathByteOp::Exp;   emitted = true; break;
                case op_log:   bi.op = MathByteOp::Log;   emitted = true; break;
                case op_log2:  bi.op = MathByteOp::Log2;  emitted = true; break;
                case op_log10: bi.op = MathByteOp::Log10; emitted = true; break;
                case op_abs:   bi.op = MathByteOp::Abs;   emitted = true; break;
                case op_floor: bi.op = MathByteOp::Floor; emitted = true; break;
                case op_ceil:  bi.op = MathByteOp::Ceil;  emitted = true; break;
                case op_round: bi.op = MathByteOp::Round; emitted = true; break;
                default: break;
                }
            } else if (argc == 2) {
                bi.a = resolve_reg(inst.args[0]);
                bi.b = resolve_reg(inst.args[1]);
                switch (inst.op_id) {
                case op_add:   bi.op = MathByteOp::Add2;  emitted = true; break;
                case op_sub:   bi.op = MathByteOp::Sub2;  emitted = true; break;
                case op_mul:   bi.op = MathByteOp::Mul2;  emitted = true; break;
                case op_div:   bi.op = MathByteOp::Div2;  emitted = true; break;
                case op_mod:   bi.op = MathByteOp::Mod2;  emitted = true; break;
                case op_pow:   bi.op = MathByteOp::Pow2;  emitted = true; break;
                case op_min:   bi.op = MathByteOp::Min2;  emitted = true; break;
                case op_max:   bi.op = MathByteOp::Max2;  emitted = true; break;
                case op_atan2: bi.op = MathByteOp::Atan2; emitted = true; break;
                default: break;
                }
            } else if (argc == 3 && inst.op_id == op_clamp) {
                bi.op = MathByteOp::Clamp3;
                bi.a = resolve_reg(inst.args[0]);
                bi.b = resolve_reg(inst.args[1]);
                bi.c = resolve_reg(inst.args[2]);
                emitted = true;
            } else if (argc >= 3) {
                const auto off = static_cast<std::uint32_t>(prog.extra_regs.size());
                for (const auto& arg : inst.args) {
                    prog.extra_regs.push_back(resolve_reg(arg));
                }
                bi.extra = off;
                bi.count = static_cast<std::uint16_t>(argc);
                switch (inst.op_id) {
                case op_add: bi.op = MathByteOp::SumN;  emitted = true; break;
                case op_sub: bi.op = MathByteOp::SubN;  emitted = true; break;
                case op_mul: bi.op = MathByteOp::ProdN; emitted = true; break;
                case op_div: bi.op = MathByteOp::DivN;  emitted = true; break;
                case op_min: bi.op = MathByteOp::MinN;  emitted = true; break;
                case op_max: bi.op = MathByteOp::MaxN;  emitted = true; break;
                default: break;
                }
            }

            if (!emitted) {
                const auto off = static_cast<std::uint16_t>(prog.extra_regs.size());
                for (const auto& arg : inst.args) {
                    prog.extra_regs.push_back(resolve_reg(arg));
                }
                bi.op = MathByteOp::Custom;
                bi.a = off;
                bi.count = static_cast<std::uint16_t>(argc);
                bi.extra = inst.op_id;
            }

            prog.code.push_back(bi);
        }

        prog.total_regs = next_reg;
        prog.result_reg = resolve_reg(expr.result);
        return prog;
    }

    /// 便捷计算器接口：解析并立即求值（出错返回 nullopt）
    template<IsMathValueType ValueType = double>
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

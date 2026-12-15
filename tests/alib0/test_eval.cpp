#include <alib0/eval.h>
#include <alib0/extra/table.h>
#include <alib0/perf.h>
#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <vector>

TEST(Alib0Eval, SymbolicDslFusionAndMathFunctions) {
    using namespace alib0::eval::math;

    auto ctx = get_context<double>();
    auto exec = get_executor(ctx);

    auto x = ctx.symbol("x", 0.0);
    auto y = ctx.symbol("y", 0.0);
    auto z = ctx.symbol("z", 0.0);

    // 1. 算子融合验证：x + y + z + 10 应融合为单条多操作数 + 指令
    auto sum_expr = x + y + z + 10.0;
    EXPECT_EQ(sum_expr.op_count(), 1u);
    EXPECT_EQ(sum_expr.ops[0].args.size(), 4u);

    x = 1.0;
    y = 2.0;
    z = 3.0;
    EXPECT_DOUBLE_EQ(exec.execute(sum_expr), 16.0);

    // 2. 复杂三角/幂/夹逼组合表达式 + 重复求值（无需重新构图）
    auto trig_expr = sin(x) * 2.0 + cos(y) - sqrt(pow(z, 2.0)) + clamp(x + y, 0.0, 2.5);
    alib0::eval::CacheLine<double> cache(ctx);

    x = math_pi / 2.0;
    y = 0.0;
    z = 4.0;
    // sin(pi/2)*2 + cos(0) - sqrt(16) + clamp(pi/2, 0, 2.5) = 2 + 1 - 4 + pi/2
    EXPECT_NEAR(exec.execute(trig_expr, cache), 2.0 + 1.0 - 4.0 + math_pi / 2.0, 1e-12);

    x = 0.0;
    y = math_pi;
    z = 3.0;
    // sin(0)*2 + cos(pi) - 3 + clamp(pi, 0, 2.5) = 0 - 1 - 3 + 2.5 = -1.5
    EXPECT_NEAR(exec.execute(trig_expr, cache), -1.5, 1e-12);

    // 3. 一元负号与 min/max/abs/atan2
    auto misc_expr = -x + abs(y - 10.0) + max(z, 5.0) + min(z, 2.0) + atan2(y, 1.0);
    x = 2.0;
    y = 3.0;
    z = 4.0;
    const double expected = -2.0 + 7.0 + 5.0 + 2.0 + std::atan2(3.0, 1.0);
    EXPECT_NEAR(exec.execute(misc_expr, cache), expected, 1e-12);
}

TEST(Alib0Eval, CalculatorStringParserAndConstantFolding) {
    using namespace alib0::eval::math;

    auto ctx = get_context<double>();
    auto exec = get_executor(ctx);
    alib0::Error err;

    // 1. 经典科学计算器表达式（优先级、右结合幂、一元负号、常量 pi/e、嵌套函数）
    auto r1 = eval_expr(exec, "1 + 2 * 3 - 4 / 2", alib0::Reporter(err));
    ASSERT_TRUE(r1.has_value());
    EXPECT_DOUBLE_EQ(*r1, 5.0);

    auto r2 = eval_expr(exec, "2 ^ 3 ^ 2", alib0::Reporter(err)); // 右结合: 2^(3^2) = 512
    ASSERT_TRUE(r2.has_value());
    EXPECT_DOUBLE_EQ(*r2, 512.0);

    auto r3 = eval_expr(exec, "sin(pi / 6) + cos(pi / 3) + log(e) + sqrt(16) + 1.5e2", alib0::Reporter(err));
    ASSERT_TRUE(r3.has_value());
    EXPECT_NEAR(*r3, 0.5 + 0.5 + 1.0 + 4.0 + 150.0, 1e-12);

    auto r4 = eval_expr(exec, "-(-3) * (2 + -5) + clamp(10, 0, 4) + pow(2, 5)", alib0::Reporter(err));
    ASSERT_TRUE(r4.has_value());
    EXPECT_NEAR(*r4, 3.0 * (-3.0) + 4.0 + 32.0, 1e-12);

    // 2. 带变量的表达式解析 + 常量折叠优化 Pass
    auto parsed = parse(ctx, "(2 + 3 * 4) + sin(0) + x * cos(0)", alib0::Reporter(err));
    ASSERT_TRUE(parsed.has_value());
    EXPECT_FALSE(err.has_error());

    const std::size_t before_ops = parsed->op_count();
    EXPECT_GT(before_ops, 2u);
    ASSERT_TRUE(parsed->fold_constants(exec, alib0::Reporter(err)));
    EXPECT_LT(parsed->op_count(), before_ops);

    ctx.set("x", 5.0);
    EXPECT_NEAR(exec.execute(*parsed), 19.0, 1e-12);

    // 纯常量表达式应被折叠为 0 条指令（直接字面量）
    auto pure_const = parse(ctx, "sin(pi / 2) * 10 + sqrt(81)", alib0::Reporter(err));
    ASSERT_TRUE(pure_const.has_value());
    ASSERT_TRUE(pure_const->fold_constants(exec));
    EXPECT_EQ(pure_const->op_count(), 0u);
    EXPECT_NEAR(exec.execute(*pure_const), 19.0, 1e-12);
}

TEST(Alib0Eval, MultiDimensionalSweepAndWhenSlicing) {
    using namespace alib0::eval::math;

    auto ctx = get_context<double>();
    auto exec = get_executor(ctx);

    auto x = ctx.symbol("x", 100.0);
    auto y = ctx.symbol("y", 200.0);
    auto expr = x * 10.0 + y;

    auto grid = exec.sweep()
        .range(x, 1.0, 3.0, 1.0)        // {1, 2, 3}
        .values(y, { 0.5, 1.5, 2.5, 3.5 }) // 4 个点
        .execute(expr);

    // 验证扫参后原符号值被无损恢复
    EXPECT_DOUBLE_EQ(x.value(), 100.0);
    EXPECT_DOUBLE_EQ(y.value(), 200.0);

    EXPECT_EQ(grid.dim_count(), 2u);
    EXPECT_EQ(grid.total_size(), 12u);

    // 按下标直接访问：(x=2.0 -> idx 1, y=2.5 -> idx 2) => 22.5
    auto v_idx = grid.at({ 1u, 2u });
    ASSERT_TRUE(v_idx.has_value());
    EXPECT_DOUBLE_EQ(*v_idx, 22.5);

    // 按 when(sym, val) 连续切片至标量
    alib0::Error err;
    auto sliced = grid.when(x, 3.0, alib0::Reporter(err));
    EXPECT_FALSE(err.has_error());
    EXPECT_EQ(sliced.dim_count(), 1u);
    EXPECT_EQ(sliced.total_size(), 4u);

    auto scalar_val = sliced.when(y, 1.5, alib0::Reporter(err)).scalar();
    ASSERT_TRUE(scalar_val.has_value());
    EXPECT_DOUBLE_EQ(*scalar_val, 31.5);
}

TEST(Alib0Eval, ErrorReporting) {
    using namespace alib0::eval::math;

    auto ctx1 = get_context<double>();
    auto ctx2 = get_context<double>();
    auto exec1 = get_executor(ctx1);
    alib0::Error err;

    // 1. 跨 Context 合并报错
    auto e1 = ctx1.symbol("a") + 1.0;
    auto e2 = ctx2.symbol("b") + 2.0;
    EXPECT_FALSE(e1.merge(e2, op_add, alib0::Reporter(err)));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorEval::ContextMismatch));

    // 2. 未知函数报错
    err.clear();
    EXPECT_FALSE(parse(ctx1, "unknown_fn(1)", alib0::Reporter(err)).has_value());
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorEval::UnknownFunction));

    // 3. 参数个数不匹配报错
    err.clear();
    EXPECT_FALSE(parse(ctx1, "pow(2, 3, 4)", alib0::Reporter(err)).has_value());
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorEval::InvalidArity));

    // 4. 括号未闭合报错
    err.clear();
    EXPECT_FALSE(parse(ctx1, "(1 + 2 * 3", alib0::Reporter(err)).has_value());
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorEval::ParseSyntaxError));
}

TEST(Alib0Eval, PerfBenchCompiledExecution) {
    using namespace alib0::eval::math;

    auto ctx = get_context<double>();
    auto exec = get_executor(ctx);

    auto expr_raw = parse(ctx, "(2 + 3 * 4) + sin(x) * 2.5 + cos(y) * 1.5 + sqrt(x * x + y * y)").value();
    auto expr_folded = expr_raw;
    ASSERT_TRUE(expr_folded.fold_constants(exec));

    auto x = ctx.symbol("x", 1.23);
    auto y = ctx.symbol("y", 4.56);
    alib0::eval::CacheLine<double> cache(ctx);

    std::vector<alib0::BenchmarkResults> results;
    results.push_back(alib0::bench("eval::execute (raw tape)", 20000, 5, [&]() {
        double v = exec.execute(expr_raw, cache);
        alib0::do_not_optimize(v);
    }, 15));

    results.push_back(alib0::bench("eval::execute (folded tape)", 20000, 5, [&]() {
        double v = exec.execute(expr_folded, cache);
        alib0::do_not_optimize(v);
    }, 15));

    results.push_back(alib0::bench("eval::math::parse (compile)", 5000, 5, [&]() {
        auto e = parse(ctx, "(2 + 3 * 4) + sin(x) * 2.5 + cos(y) * 1.5 + sqrt(x * x + y * y)");
        alib0::do_not_optimize(e->op_count());
    }, 15));

    (void)x;
    (void)y;
    auto tbl = alib0::table::make_table(results);
    std::printf("\n%s\n", tbl.str().c_str());
}

TEST(Alib0Eval, OptimizeMathRewriteFlattenAndSimdBench) {
    using namespace alib0::eval::math;

    auto ctx = get_context<double>();
    auto exec = get_executor(ctx);

    // 1. 校验连加连减正负分桶归并、字面量归并、恒等元消除与零元吸收
    (void)ctx.symbol("a", 10.0);
    (void)ctx.symbol("b", 4.0);
    (void)ctx.symbol("c", 2.0);

    auto e_mix = parse(ctx, "a + 2 - b + 3 - 5 + c / 2 + 0").value();
    const double raw_val = exec.execute(e_mix);
    ASSERT_TRUE(optimize_math(e_mix, exec));
    EXPECT_NEAR(exec.execute(e_mix), raw_val, 1e-12);
    // 2 + 3 - 5 + 0 = 0 被彻底消除！
    EXPECT_LE(e_mix.op_count(), 3u);

    auto e_zero = parse(ctx, "a * b * 0 * c").value();
    ASSERT_TRUE(optimize_math(e_zero, exec));
    EXPECT_EQ(e_zero.op_count(), 0u);
    EXPECT_DOUBLE_EQ(exec.execute(e_zero), 0.0);

    // 2. 64 项连加连减性能对比：未优化（63 条二元指令） vs optimize_math 融合 + C++26 <simd> 归约
    constexpr std::size_t kTerms = 64;
    std::vector<alib0::eval::Symbol<double>> syms;
    syms.reserve(kTerms);
    std::string chain_str;
    double expected = 0.0;
    for (std::size_t i = 0; i < kTerms; ++i) {
        std::string sname = "v" + std::to_string(i);
        const double val = static_cast<double>(i + 1) * 0.5;
        syms.push_back(ctx.symbol(sname, val));
        if (i == 0) {
            chain_str += sname;
            expected += val;
        } else if (i % 4 == 0) {
            chain_str += " - " + sname;
            expected -= val;
        } else {
            chain_str += " + " + sname;
            expected += val;
        }
    }

    auto expr_unopt = parse(ctx, chain_str).value();
    auto expr_opt = expr_unopt;
    ASSERT_TRUE(optimize_math(expr_opt, exec));

    alib0::eval::CacheLine<double> cache(ctx);
    EXPECT_NEAR(exec.execute(expr_unopt, cache), expected, 1e-10);
    EXPECT_NEAR(exec.execute(expr_opt, cache), expected, 1e-10);
    // 64 项交替连加连减被正负分桶为仅仅 3 条指令：sum(pos) - sum(neg)！
    EXPECT_EQ(expr_opt.op_count(), 3u);
    EXPECT_GT(expr_unopt.op_count(), 15u);

    // 3. 64 项纯连加 SIMD 归约（单条 64 操作数 op_add）
    std::string sum64_str;
    double expected_sum = 0.0;
    for (std::size_t i = 0; i < kTerms; ++i) {
        if (i > 0) sum64_str += " + ";
        sum64_str += "v" + std::to_string(i);
        expected_sum += static_cast<double>(i + 1) * 0.5;
    }
    auto expr_sum_unopt = parse(ctx, sum64_str).value();
    auto expr_sum_opt = expr_sum_unopt;
    ASSERT_TRUE(optimize_math(expr_sum_opt, exec));
    EXPECT_EQ(expr_sum_opt.op_count(), 1u);
    EXPECT_EQ(expr_sum_opt.ops[0].args.size(), kTerms);
    EXPECT_NEAR(exec.execute(expr_sum_opt, cache), expected_sum, 1e-10);

    std::vector<alib0::BenchmarkResults> bench_res;
    bench_res.push_back(alib0::bench("64-term add/sub (unoptimized)", 10000, 5, [&]() {
        double v = exec.execute(expr_unopt, cache);
        alib0::do_not_optimize(v);
    }, 15));
    bench_res.push_back(alib0::bench("64-term add/sub (optimize_math + <simd>)", 10000, 5, [&]() {
        double v = exec.execute(expr_opt, cache);
        alib0::do_not_optimize(v);
    }, 15));
    bench_res.push_back(alib0::bench("64-term sum (unoptimized)", 10000, 5, [&]() {
        double v = exec.execute(expr_sum_unopt, cache);
        alib0::do_not_optimize(v);
    }, 15));
    bench_res.push_back(alib0::bench("64-term sum (1 op + C++26 <simd>)", 10000, 5, [&]() {
        double v = exec.execute(expr_sum_opt, cache);
        alib0::do_not_optimize(v);
    }, 15));

    auto tbl = alib0::table::make_table(bench_res);
    std::printf("\n%s\n", tbl.str().c_str());
}

TEST(Alib0Eval, CompiledMathBytecodeVmAndCustomOpFallback) {
    using namespace alib0::eval::math;

    auto ctx = get_context<double>();
    auto exec = get_executor(ctx);

    // 注册自定义算子验证 Custom 回退
    const auto custom_op = exec.emplace_operator("square_sum", [](std::span<const double> a, double& out) {
        out = a[0] * a[0] + a[1] * a[1];
    });

    auto x = ctx.symbol("x", 1.23);
    auto y = ctx.symbol("y", 4.56);

    auto expr_arith = parse(ctx, "(2 + 3 * 4) + x * 2.5 + y * 1.5 + (x * x + y * y) / (x + y)").value();
    auto vm_arith = compile_math(expr_arith, exec);
    MathCache<double> mcache(ctx);

    const double expected_arith = (2.0 + 3.0 * 4.0) + 1.23 * 2.5 + 4.56 * 1.5 + (1.23 * 1.23 + 4.56 * 4.56) / (1.23 + 4.56);
    EXPECT_NEAR(vm_arith.run(mcache), expected_arith, 1e-12);

    // 修改符号值后再次运行（无需重新编译）
    x = 3.0;
    y = 4.0;
    const double expected2 = 14.0 + 7.5 + 6.0 + 25.0 / 7.0;
    EXPECT_NEAR(vm_arith.run(mcache), expected2, 1e-12);

    // 自定义算子回退验证：square_sum(x, y) + 10 = 9 + 16 + 10 = 35
    auto custom_expr = alib0::eval::Expression<double>::make_op(
        ctx, custom_op, { alib0::eval::Operand<double>::from_symbol(x), alib0::eval::Operand<double>::from_symbol(y) }
    ) + 10.0;
    auto vm_custom = compile_math(custom_expr, exec);
    EXPECT_DOUBLE_EQ(vm_custom.run(mcache), 35.0);

    // 对比 generic Executor vs CompiledMath 寄存器字节码
    alib0::eval::CacheLine<double> gcache(ctx);
    std::vector<alib0::BenchmarkResults> res;
    res.push_back(alib0::bench("Executor::execute (arith)", 50000, 5, [&]() {
        double v = exec.execute(expr_arith, gcache);
        alib0::do_not_optimize(v);
    }, 15));
    res.push_back(alib0::bench("CompiledMath::run (bytecode VM)", 50000, 5, [&]() {
        double v = vm_arith.run(mcache);
        alib0::do_not_optimize(v);
    }, 15));
    std::printf("\n%s\n", alib0::table::make_table(res).str().c_str());
}

namespace {

    /// 轻量定点数（精度 1e-4，用于验证 MathTraits<T> 接入 standard_math，确保 0.1 + 0.2 == 0.3 零浮点误差）
    struct FixedDec4 {
        static constexpr std::int64_t kScale = 10000;
        std::int64_t raw { 0 };

        constexpr FixedDec4() noexcept = default;
        constexpr explicit FixedDec4(std::int64_t r) noexcept : raw(r) {}

        static FixedDec4 from_int(std::int64_t v) noexcept { return FixedDec4(v * kScale); }

        FixedDec4 operator+(FixedDec4 r) const noexcept { return FixedDec4(raw + r.raw); }
        FixedDec4 operator-(FixedDec4 r) const noexcept { return FixedDec4(raw - r.raw); }
        FixedDec4 operator*(FixedDec4 r) const noexcept { return FixedDec4((raw * r.raw) / kScale); }
        FixedDec4 operator/(FixedDec4 r) const noexcept { return FixedDec4((raw * kScale) / r.raw); }
        FixedDec4 operator-() const noexcept { return FixedDec4(-raw); }
        FixedDec4& operator+=(FixedDec4 r) noexcept { raw += r.raw; return *this; }
        FixedDec4& operator*=(FixedDec4 r) noexcept { raw = (raw * r.raw) / kScale; return *this; }
        bool operator<(FixedDec4 r) const noexcept { return raw < r.raw; }
        bool operator==(const FixedDec4& r) const noexcept = default;
    };

} // namespace

template<>
struct alib0::eval::math::MathTraits<FixedDec4> {
    static constexpr bool is_signed = true;

    static constexpr FixedDec4 zero() noexcept { return FixedDec4(0); }
    static constexpr FixedDec4 one() noexcept { return FixedDec4(FixedDec4::kScale); }

    static std::optional<FixedDec4> parse_literal(std::string_view sv) noexcept {
        if (sv.empty()) return std::nullopt;
        std::int64_t int_part = 0;
        std::int64_t frac_part = 0;
        std::int64_t frac_scale = FixedDec4::kScale;
        bool in_frac = false;
        for (char c : sv) {
            if (c == '.') {
                if (in_frac) return std::nullopt;
                in_frac = true;
                continue;
            }
            if (c < '0' || c > '9') return std::nullopt;
            const int d = c - '0';
            if (!in_frac) {
                int_part = int_part * 10 + d;
            } else if (frac_scale > 1) {
                frac_scale /= 10;
                frac_part += d * frac_scale;
            }
        }
        return FixedDec4(int_part * FixedDec4::kScale + frac_part);
    }

    static FixedDec4 from_double(double v) noexcept { return FixedDec4(static_cast<std::int64_t>(std::llround(v * FixedDec4::kScale))); }
    static double to_double(FixedDec4 v) noexcept { return static_cast<double>(v.raw) / static_cast<double>(FixedDec4::kScale); }
    static FixedDec4 neg(FixedDec4 v) noexcept { return -v; }
    static FixedDec4 abs(FixedDec4 v) noexcept { return FixedDec4(v.raw < 0 ? -v.raw : v.raw); }
    static FixedDec4 mod(FixedDec4 a, FixedDec4 b) noexcept { return FixedDec4(a.raw % b.raw); }
    static FixedDec4 pow(FixedDec4 a, FixedDec4 b) noexcept { return from_double(std::pow(to_double(a), to_double(b))); }
    static FixedDec4 sin(FixedDec4 v) noexcept { return from_double(std::sin(to_double(v))); }
    static FixedDec4 cos(FixedDec4 v) noexcept { return from_double(std::cos(to_double(v))); }
    static FixedDec4 tan(FixedDec4 v) noexcept { return from_double(std::tan(to_double(v))); }
    static FixedDec4 asin(FixedDec4 v) noexcept { return from_double(std::asin(to_double(v))); }
    static FixedDec4 acos(FixedDec4 v) noexcept { return from_double(std::acos(to_double(v))); }
    static FixedDec4 atan(FixedDec4 v) noexcept { return from_double(std::atan(to_double(v))); }
    static FixedDec4 atan2(FixedDec4 y, FixedDec4 x) noexcept { return from_double(std::atan2(to_double(y), to_double(x))); }
    static FixedDec4 sqrt(FixedDec4 v) noexcept { return from_double(std::sqrt(to_double(v))); }
    static FixedDec4 cbrt(FixedDec4 v) noexcept { return from_double(std::cbrt(to_double(v))); }
    static FixedDec4 exp(FixedDec4 v) noexcept { return from_double(std::exp(to_double(v))); }
    static FixedDec4 log(FixedDec4 v) noexcept { return from_double(std::log(to_double(v))); }
    static FixedDec4 log2(FixedDec4 v) noexcept { return from_double(std::log2(to_double(v))); }
    static FixedDec4 log10(FixedDec4 v) noexcept { return from_double(std::log10(to_double(v))); }
    static FixedDec4 floor(FixedDec4 v) noexcept { return from_double(std::floor(to_double(v))); }
    static FixedDec4 ceil(FixedDec4 v) noexcept { return from_double(std::ceil(to_double(v))); }
    static FixedDec4 round(FixedDec4 v) noexcept { return from_double(std::round(to_double(v))); }
};

TEST(Alib0Eval, CustomDecimalViaMathTraitsExactArithmetic) {
    using namespace alib0::eval::math;

    auto ctx = get_context<FixedDec4>();
    auto exec = get_executor<FixedDec4>(ctx);
    auto x = ctx.symbol("x", MathTraits<FixedDec4>::parse_literal("0.1").value());

    // 精确十进制：0.1 + 0.2 == 0.3（绝无 double 0.30000000000000004 误差！）
    auto expr = parse<FixedDec4>(ctx, "x + 0.2 + 0.7 - 0.5").value();
    auto vm = compile_math<FixedDec4>(expr, exec);
    MathCache<FixedDec4> cache(ctx);

    EXPECT_EQ(vm.run(cache).raw, 5000); // 0.5000 精确相等
    x = MathTraits<FixedDec4>::parse_literal("0.25").value();
    EXPECT_EQ(vm.run(cache).raw, 6500); // 0.6500 精确相等
}

TEST(Alib0Eval, AdvancedMathComplexVectorMatrixAndTensor) {
    using namespace alib0::eval::adv;

    auto ctx = get_context();
    auto exec = get_executor(ctx);
    alib0::Error err;

    // 1. 复数运算（欧拉公式、负数开方、共轭、模长）
    auto z1 = eval_expr(exec, "(3 + 4i) * (1 - 2i)", alib0::Reporter(err));
    ASSERT_TRUE(z1.has_value());
    EXPECT_TRUE(z1->is_complex());
    EXPECT_NEAR(z1->complex_val.real(), 11.0, 1e-12);
    EXPECT_NEAR(z1->complex_val.imag(), -2.0, 1e-12);

    auto euler = eval_expr(exec, "exp(i * pi) + 1", alib0::Reporter(err));
    ASSERT_TRUE(euler.has_value());
    EXPECT_NEAR(std::abs(euler->as_complex()), 0.0, 1e-12);

    auto sq_neg = eval_expr(exec, "sqrt(-4)", alib0::Reporter(err));
    ASSERT_TRUE(sq_neg.has_value());
    EXPECT_TRUE(sq_neg->is_complex());
    EXPECT_NEAR(sq_neg->complex_val.imag(), 2.0, 1e-12);

    auto z_abs = eval_expr(exec, "abs(3 + 4i)", alib0::Reporter(err));
    ASSERT_TRUE(z_abs.has_value());
    EXPECT_NEAR(z_abs->as_real(), 5.0, 1e-12);

    // 2. 向量点积、叉积、模长与标量广播
    auto d = eval_expr(exec, "dot([1, 2, 3], [4, 5, 6])", alib0::Reporter(err));
    ASSERT_TRUE(d.has_value());
    EXPECT_DOUBLE_EQ(d->as_real(), 32.0);

    auto cr = eval_expr(exec, "cross([1, 0, 0], [0, 1, 0])", alib0::Reporter(err));
    ASSERT_TRUE(cr.has_value());
    ASSERT_EQ(cr->data.size(), 3u);
    EXPECT_DOUBLE_EQ(cr->data[0], 0.0);
    EXPECT_DOUBLE_EQ(cr->data[1], 0.0);
    EXPECT_DOUBLE_EQ(cr->data[2], 1.0);

    auto bcast = eval_expr(exec, "[1, 2, 3] * 2 + 1", alib0::Reporter(err));
    ASSERT_TRUE(bcast.has_value());
    ASSERT_EQ(bcast->data.size(), 3u);
    EXPECT_DOUBLE_EQ(bcast->data[0], 3.0);
    EXPECT_DOUBLE_EQ(bcast->data[1], 5.0);
    EXPECT_DOUBLE_EQ(bcast->data[2], 7.0);

    // 3. 矩阵乘法 @、行列式 det、逆矩阵 inv、转置 T、迹 trace
    auto mm = eval_expr(exec, "[[1, 2], [3, 4]] @ [[5, 6], [7, 8]]", alib0::Reporter(err));
    ASSERT_TRUE(mm.has_value());
    EXPECT_EQ(mm->shape, (std::vector<std::size_t>{ 2, 2 }));
    EXPECT_DOUBLE_EQ(mm->at(0, 0), 19.0);
    EXPECT_DOUBLE_EQ(mm->at(0, 1), 22.0);
    EXPECT_DOUBLE_EQ(mm->at(1, 0), 43.0);
    EXPECT_DOUBLE_EQ(mm->at(1, 1), 50.0);

    auto det_val = eval_expr(exec, "det([[4, 7], [2, 6]])", alib0::Reporter(err));
    ASSERT_TRUE(det_val.has_value());
    EXPECT_NEAR(det_val->as_real(), 10.0, 1e-12);

    ctx.set("A", MathObject::matrix(2, 2, { 4.0, 7.0, 2.0, 6.0 }));
    auto id_check = eval_expr(exec, "A @ inv(A)", alib0::Reporter(err));
    ASSERT_TRUE(id_check.has_value());
    EXPECT_NEAR(id_check->at(0, 0), 1.0, 1e-12);
    EXPECT_NEAR(id_check->at(0, 1), 0.0, 1e-12);
    EXPECT_NEAR(id_check->at(1, 0), 0.0, 1e-12);
    EXPECT_NEAR(id_check->at(1, 1), 1.0, 1e-12);

    // 4. 3D 张量与归约
    auto t3 = eval_expr(exec, "[[[1, 2], [3, 4]], [[5, 6], [7, 8]]]", alib0::Reporter(err));
    ASSERT_TRUE(t3.has_value());
    EXPECT_EQ(t3->shape, (std::vector<std::size_t>{ 2, 2, 2 }));

    auto t3_sum = eval_expr(exec, "sum([[[1, 2], [3, 4]], [[5, 6], [7, 8]]])", alib0::Reporter(err));
    ASSERT_TRUE(t3_sum.has_value());
    EXPECT_DOUBLE_EQ(t3_sum->as_real(), 36.0);
    EXPECT_FALSE(err.has_error());

    // 5. 性能基准（验证远低于 1 us 目标）
    auto e_complex = parse(ctx, "(z + 1i) * conj(z) + exp(z)").value();
    ctx.set("z", MathObject::complex(1.5, -0.5));
    auto e_mat = parse(ctx, "A @ transpose(A) + eye(2)").value();
    alib0::eval::CacheLine<MathObject> cache(ctx);

    std::vector<alib0::BenchmarkResults> adv_bench;
    adv_bench.push_back(alib0::bench("MathObject (complex expr)", 20000, 5, [&]() {
        auto v = exec.execute(e_complex, cache);
        alib0::do_not_optimize(v.complex_val);
    }, 15));
    adv_bench.push_back(alib0::bench("MathObject (2x2 A@T(A)+I)", 20000, 5, [&]() {
        auto v = exec.execute(e_mat, cache);
        alib0::do_not_optimize(v.data.size());
    }, 15));

    std::printf("\n%s\n", alib0::table::make_table(adv_bench).str().c_str());

    // 6. 连分数倒推分式与 pi 倍数符号化识别
    auto f_third = eval_expr(exec, "1 / 3 + 1 / 6", alib0::Reporter(err));
    ASSERT_TRUE(f_third.has_value());
    auto frac1 = f_third->to_fraction();
    ASSERT_TRUE(frac1.has_value());
    EXPECT_TRUE(frac1->exact);
    EXPECT_EQ(frac1->num, 1);
    EXPECT_EQ(frac1->den, 2);
    EXPECT_EQ(f_third->to_symbolic_string(), "1/2");

    auto f_seventh = eval_expr(exec, "-1 / 7", alib0::Reporter(err));
    ASSERT_TRUE(f_seventh.has_value());
    EXPECT_EQ(f_seventh->to_symbolic_string(), "-1/7");

    auto f_pi = eval_expr(exec, "asin(0.5)", alib0::Reporter(err));
    ASSERT_TRUE(f_pi.has_value());
    EXPECT_EQ(f_pi->to_symbolic_string(), "pi/6");

    auto inv_mat = eval_expr(exec, "inv([[2, 1], [1, 2]])", alib0::Reporter(err));
    ASSERT_TRUE(inv_mat.has_value());
    EXPECT_EQ(inv_mat->to_symbolic_string(), "[[2/3, -1/3], [-1/3, 2/3]]");
}

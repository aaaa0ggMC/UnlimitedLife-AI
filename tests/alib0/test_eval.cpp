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

#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace alib0 {

    /// 阻止编译器优化掉变量（防死代码消除）
    template<class T>
    inline __attribute__((always_inline)) void do_not_optimize(const T& value) noexcept {
#if defined(__GNUC__) || defined(__clang__)
        if constexpr (sizeof(T) <= sizeof(void*) && std::is_trivially_copyable_v<T>) {
            asm volatile("" : : "r,m"(value) : "memory");
        } else {
            asm volatile("" : : "g"(&value) : "memory");
        }
#else
        std::atomic_signal_fence(std::memory_order_acq_rel);
#endif
    }

    /// 编译器内存屏障
    inline __attribute__((always_inline)) void clobber_memory() noexcept {
#if defined(__GNUC__) || defined(__clang__)
        asm volatile("" : : : "memory");
#else
        std::atomic_signal_fence(std::memory_order_acq_rel);
#endif
    }

    /// 默认最低热身时长（ms）
    constexpr std::uint32_t warm_up_time_ms = 100;

    template<class T>
    concept IsValidBenchmarkFunction = requires(T& t) {
        t();
    };

    /// 将毫秒耗时归一化为合适单位（ns / us / ms / s）
    [[nodiscard]] inline std::pair<double, std::string_view> normalize_elapse(double ms) noexcept {
        if (ms < 1e-3) {
            return {ms * 1e6, "ns"};
        }
        if (ms < 1.0) {
            return {ms * 1e3, "us"};
        }
        if (ms < 1000.0) {
            return {ms, "ms"};
        }
        return {ms / 1000.0, "s"};
    }

    /// 单轮运行结果
    struct SingleBenchmarkResult {
        double time_sum { 0.0 };   ///< 本轮总耗时 (ms)
        std::uint32_t times { 0 }; ///< 本轮迭代次数

        [[nodiscard]] inline double average() const noexcept {
            return times > 0 ? time_sum / times : 0.0;
        }

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            std::format_to(std::back_inserter(ctx.cache_str), "{}", *this);
            return std::move(ctx);
        }
    };

    /// 多轮重复运行的汇总统计结果
    struct BenchmarkResults {
        std::string m_name;
        std::vector<SingleBenchmarkResult> results;
        std::size_t m_precision { 6 };

        struct CalculateInfo {
            double sum { 0.0 };
            double shortest_avg { std::numeric_limits<double>::max() };
            double longest_avg { 0.0 };
            std::uint64_t times { 0 };
            double stddev { 0.0 };
            double global_aver { 0.0 };
            double cv { 0.0 };
        };

        BenchmarkResults() = default;
        inline explicit BenchmarkResults(std::string_view name) : m_name(name) {}

        [[nodiscard]] CalculateInfo calculate() const noexcept;

        inline BenchmarkResults& name(std::string_view n) {
            m_name = n;
            return *this;
        }

        inline BenchmarkResults& precision(std::size_t prec) noexcept {
            m_precision = prec;
            return *this;
        }

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            std::format_to(std::back_inserter(ctx.cache_str), "{}", *this);
            return std::move(ctx);
        }
    };

    /// 简易可复用基准测试驱动（热身 + 多轮测量）
    template<IsValidBenchmarkFunction Function>
    struct Benchmark {
        Function func;

        inline explicit Benchmark(Function f) : func(std::move(f)) {}

        [[nodiscard]] inline BenchmarkResults run(
            std::uint32_t times,
            std::uint32_t repeat,
            std::uint32_t warmup_ms = warm_up_time_ms
        ) {
            BenchmarkResults rs;

            if (warmup_ms > 0) {
                const auto warm_start = std::chrono::steady_clock::now();
                while (std::chrono::duration<double, std::milli>(
                           std::chrono::steady_clock::now() - warm_start
                       ).count() < static_cast<double>(warmup_ms)) {
                    for (std::uint32_t i = 0; i < 100; ++i) {
                        invoke_once();
                    }
                }
            }

            rs.results.reserve(repeat);
            for (std::uint32_t i = 0; i < repeat; ++i) {
                rs.results.push_back(single_run(times));
            }
            return rs;
        }

    private:
        inline __attribute__((always_inline)) void invoke_once() {
            if constexpr (std::is_void_v<std::invoke_result_t<Function&>>) {
                func();
                clobber_memory();
            } else {
                auto r = func();
                do_not_optimize(r);
            }
        }

        inline SingleBenchmarkResult single_run(std::uint32_t times) {
            SingleBenchmarkResult result { 0.0, times };
            const auto st = std::chrono::steady_clock::now();
            for (std::uint32_t i = 0; i < times; ++i) {
                invoke_once();
            }
            const auto ed = std::chrono::steady_clock::now();
            result.time_sum = std::chrono::duration<double, std::milli>(ed - st).count();
            return result;
        }
    };

    /// 便捷基准测试入口
    template<IsValidBenchmarkFunction Function>
    [[nodiscard]] inline BenchmarkResults bench(
        std::string_view name,
        std::uint32_t times,
        std::uint32_t repeat,
        Function&& f,
        std::uint32_t warmup_ms = warm_up_time_ms
    ) {
        Benchmark<std::decay_t<Function>> b(std::forward<Function>(f));
        auto rs = b.run(times, repeat, warmup_ms);
        rs.name(name);
        return rs;
    }

}

template<>
struct std::formatter<alib0::SingleBenchmarkResult, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) {
        return ctx.begin();
    }

    template<class FmtContext>
    typename FmtContext::iterator format(
        const alib0::SingleBenchmarkResult& res,
        FmtContext& ctx
    ) const {
        return std::format_to(
            ctx.out(),
            "{:>12} : {:.6f} ms\n"
            "{:>12} : {}\n"
            "{:>12} : {:.6f} ms",
            "TimeCost", res.time_sum,
            "RunTimes", res.times,
            "Average", res.average()
        );
    }
};

template<>
struct std::formatter<alib0::BenchmarkResults, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) {
        return ctx.begin();
    }

    template<class FmtContext>
    typename FmtContext::iterator format(
        const alib0::BenchmarkResults& res,
        FmtContext& ctx
    ) const {
        if (res.results.empty()) {
            return ctx.out();
        }

        const auto info = res.calculate();
        const auto [sum_val, sum_unit] = alib0::normalize_elapse(info.sum);
        const auto [avg_val, avg_unit] = alib0::normalize_elapse(info.global_aver);
        const auto [min_val, min_unit] = alib0::normalize_elapse(info.shortest_avg);
        const auto [max_val, max_unit] = alib0::normalize_elapse(info.longest_avg);

        return std::format_to(
            ctx.out(),
            "\n-----------------------\n"
            "{}\n\n"
            "{:<16} : {:.{}f} {}\n"
            "{:<16} : {}\n"
            "{:<16} : {:.{}f} {}\n"
            "{:<16} : {:.{}f} {}\n"
            "{:<16} : {:.{}f} {}\n"
            "{:<16} : {:.{}f}\n"
            "{:<16} : {:.4f}%\n"
            "--------------------------------",
            res.m_name,
            "TimeCost", sum_val, res.m_precision, sum_unit,
            "RunTimes", info.times,
            "Average", avg_val, res.m_precision, avg_unit,
            "ShortestAvg", min_val, res.m_precision, min_unit,
            "LongestAvg", max_val, res.m_precision, max_unit,
            "Stddev", info.stddev, res.m_precision,
            "CV", info.cv
        );
    }
};

#pragma once

#include <ave0/error.h>

#include <alib0/clock.h>
#include <alib0/extra/table.h>
#include <alib0/log/targets.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <format>
#include <iterator>
#include <string>
#include <vector>

namespace ave0 {

    /// FPS 统计直方图桶数量
    inline constexpr usize ave0_fps_histogram_buckets = 6;

    /// 卡顿双判据默认阈值常量
    inline constexpr f64 ave0_stutter_mild_ratio     = 1.5;
    inline constexpr f64 ave0_stutter_mild_jitter_ms = 4.0;
    inline constexpr f64 ave0_stutter_hard_ratio     = 2.5;

    /// 高精度帧率与帧时间统计分析结果
    struct FPSResult {
        u64 total_frames { 0 };
        u64 sampled_frames { 0 };
        f64 total_time_ms { 0.0 };
        f64 avg_fps { 0.0 };
        f64 avg_frame_time_ms { 0.0 };
        f64 min_frame_time_ms { 0.0 };
        f64 max_frame_time_ms { 0.0 };

        // 分位数 (R-7 / NIST 线性插值)
        f64 p25 { 0.0 };
        f64 p50 { 0.0 };
        f64 p75 { 0.0 };
        f64 p90 { 0.0 };
        f64 p95 { 0.0 };
        f64 p99 { 0.0 };
        f64 p99_9 { 0.0 };
        f64 iqr { 0.0 };

        // 极端低帧
        f64 low_1pct_fps { 0.0 };
        f64 low_01pct_fps { 0.0 };
        f64 p99_fps { 0.0 };
        f64 p99_9_fps { 0.0 };

        // 统计矩
        f64 variance { 0.0 };
        f64 stddev { 0.0 };
        f64 cv_percent { 0.0 };
        f64 skewness { 0.0 };
        f64 kurtosis { 0.0 };

        // 平滑度与卡顿
        f64 avg_jitter_ms { 0.0 };
        f64 max_jitter_ms { 0.0 };
        u64 stutter_count { 0 };
        f64 smoothness_score { 0.0 };

        struct Bucket {
            f64 start_ms { 0.0 };
            f64 end_ms { 0.0 };
            usize count { 0 };
            f64 percentage { 0.0 };
            bool is_overflow { false };
        };

        std::array<Bucket, ave0_fps_histogram_buckets> buckets {};
        usize max_bucket_count { 1 };

        [[nodiscard]] alib0::table::Table to_table(
            alib0::table::TableConfig cfg = alib0::table::TableConfig::unicode_rounded()
        ) const {
            using namespace alib0::table;
            using alib0::lot::Color;
            using alib0::lot::Style;

            Table tbl(std::move(cfg));
            tbl.config.col_align = ColAlign::Left;

            if (sampled_frames == 0) {
                tbl[0][0] << alib0::lot::color(Color::Yellow) << "FPS Detective";
                tbl[0][1] << "No valid frame samples recorded";
                return tbl;
            }

            tbl[0][0] << alib0::lot::color(Color::Cyan, Color::None, Style::Bold) << "Metric";
            tbl[0][1] << alib0::lot::color(Color::Cyan, Color::None, Style::Bold) << "Value";
            tbl[0][2] << alib0::lot::color(Color::Cyan, Color::None, Style::Bold) << "Details";

            tbl[1][0] << alib0::lot::color(Color::Green) << "Frames & Duration";
            tbl[1][1] << std::format("{} frames", total_frames);
            tbl[1][2] << std::format("{:.2f} s ({:.1f} ms, {} sampled)", total_time_ms / 1000.0, total_time_ms, sampled_frames);

            tbl[2][0] << alib0::lot::color(Color::Green) << "Average FPS";
            tbl[2][1] << std::format("{:.2f} FPS", avg_fps);
            tbl[2][2] << std::format("Mean FT: {:.3f} ms", avg_frame_time_ms);

            tbl[3][0] << alib0::lot::color(Color::Green) << "Median (P50)";
            tbl[3][1] << std::format("{:.2f} FPS", p50 > 0.0 ? (1000.0 / p50) : 0.0);
            tbl[3][2] << std::format("P50 FT: {:.3f} ms", p50);

            tbl[4][0] << alib0::lot::color(Color::Yellow) << "1% Low FPS";
            tbl[4][1] << std::format("{:.2f} FPS", low_1pct_fps);
            tbl[4][2] << std::format("P99 FT: {:.3f} ms ({:.1f} FPS)", p99, p99_fps);

            tbl[5][0] << alib0::lot::color(Color::Yellow) << "0.1% Low FPS";
            tbl[5][1] << std::format("{:.2f} FPS", low_01pct_fps);
            tbl[5][2] << std::format("P99.9 FT: {:.3f} ms ({:.1f} FPS)", p99_9, p99_9_fps);

            tbl[6][0] << "Min / Max FT";
            tbl[6][1] << std::format("{:.3f} / {:.3f} ms", min_frame_time_ms, max_frame_time_ms);
            tbl[6][2] << std::format("Spread: {:.3f} ms", max_frame_time_ms - min_frame_time_ms);

            tbl[7][0] << "P25 / P75 / IQR";
            tbl[7][1] << std::format("{:.2f} / {:.2f} ms", p25, p75);
            tbl[7][2] << std::format("IQR: {:.3f} ms", iqr);

            tbl[8][0] << "Stddev & Jitter";
            tbl[8][1] << std::format("{:.3f} ms (CV {:.1f}%)", stddev, cv_percent);
            tbl[8][2] << std::format("Avg diff: {:.3f} ms | Spike: {:.3f} ms", avg_jitter_ms, max_jitter_ms);

            tbl[9][0] << alib0::lot::color(Color::Magenta) << "Smoothness";
            tbl[9][1] << std::format("{:.2f}%", smoothness_score);
            tbl[9][2] << std::format("{} stutters ({:.2f}%)", stutter_count,
                sampled_frames > 0 ? (static_cast<f64>(stutter_count) * 100.0 / static_cast<f64>(sampled_frames)) : 0.0);

            usize row = 10;
            constexpr f64 max_bar_cols = 18.0;
            for (const auto& b : buckets) {
                if (b.start_ms == 0.0 && b.end_ms == 0.0 && b.count == 0) continue;
                const auto bar_len = static_cast<usize>(
                    std::round(static_cast<f64>(b.count) * max_bar_cols / static_cast<f64>(max_bucket_count))
                );
                std::string bar;
                bar.reserve(bar_len * 3);
                for (usize j = 0; j < bar_len; ++j) bar += "█";

                if (b.is_overflow) {
                    tbl[row][0] << alib0::lot::color(Color::Red) << std::format("Tail [>{:.2f}ms]", b.start_ms);
                } else {
                    tbl[row][0] << std::format("Hist [{:.2f}-{:.2f}ms]", b.start_ms, b.end_ms);
                }
                tbl[row][1] << std::format("{:>5} ({:5.1f}%)", b.count, b.percentage);
                tbl[row][2] << bar;
                ++row;
            }
            return tbl;
        }
    };

    /// 高精度帧率侦探（支持实时时钟采样与确定性帧耗时注入）
    struct FPSDetective {
        using Result = FPSResult;

        u64 frames { 0 };
        alib0::Clock clock { false };
        std::deque<f64> timestamps;
        bool ignore_warmup_frame { true };

        explicit FPSDetective(bool ignore_warmup = true) noexcept
            : ignore_warmup_frame(ignore_warmup) {}

        inline void start()  noexcept { clock.start(); }
        inline void pause()  noexcept { clock.pause(); }
        inline void resume() noexcept { clock.resume(); }

        inline void reset() noexcept {
            clock.stop();
            frames = 0;
            timestamps.clear();
        }

        [[nodiscard]] inline bool is_running() const noexcept {
            return clock.status() == alib0::Clock::Status::Running;
        }

        inline bool next_frame(Reporter rep = Reporter::silent()) {
            if (!is_running()) {
                rep.report(ErrorAve::InvalidArgument,
                    "FPSDetective::next_frame() called while clock is not running");
                return false;
            }
            ++frames;
            timestamps.push_back(clock.now().first);
            return true;
        }

        /// 直接注入模拟时间戳（毫秒），便于确定性单元测试
        inline void push_timestamp_ms(f64 ts_ms) {
            ++frames;
            timestamps.push_back(ts_ms);
        }

        [[nodiscard]] FPSResult calc() const {
            FPSResult res {};
            res.total_frames = frames;
            if (timestamps.empty()) return res;

            std::vector<f64> deltas;
            deltas.reserve(timestamps.size());

            if (ignore_warmup_frame) {
                if (timestamps.size() < 2) return res;
                for (usize i = 1; i < timestamps.size(); ++i) {
                    deltas.push_back(timestamps[i] - timestamps[i - 1]);
                }
            } else {
                deltas.push_back(timestamps.front());
                for (usize i = 1; i < timestamps.size(); ++i) {
                    deltas.push_back(timestamps[i] - timestamps[i - 1]);
                }
            }

            res.sampled_frames = deltas.size();
            if (deltas.empty()) return res;

            f64 sum_time = 0.0;
            for (const f64 d : deltas) sum_time += d;
            res.total_time_ms = sum_time;

            const f64 n = static_cast<f64>(deltas.size());
            res.avg_fps = (sum_time > 0.0) ? (n * 1000.0 / sum_time) : 0.0;
            res.avg_frame_time_ms = sum_time / n;

            std::vector<f64> sorted = deltas;
            std::ranges::sort(sorted);

            const auto get_percentile = [&](f64 pct) -> f64 {
                if (sorted.size() == 1) return sorted.front();
                pct = std::clamp(pct, 0.0, 1.0);
                const f64 rank = pct * (n - 1.0);
                const auto low = static_cast<usize>(rank);
                const auto high = std::min(low + 1, sorted.size() - 1);
                const f64 weight = rank - static_cast<f64>(low);
                return sorted[low] * (1.0 - weight) + sorted[high] * weight;
            };

            res.min_frame_time_ms = sorted.front();
            res.max_frame_time_ms = sorted.back();
            res.p25   = get_percentile(0.25);
            res.p50   = get_percentile(0.50);
            res.p75   = get_percentile(0.75);
            res.p90   = get_percentile(0.90);
            res.p95   = get_percentile(0.95);
            res.p99   = get_percentile(0.99);
            res.p99_9 = get_percentile(0.999);
            res.iqr   = res.p75 - res.p25;

            res.p99_fps   = (res.p99 > 0.0)   ? (1000.0 / res.p99)   : 0.0;
            res.p99_9_fps = (res.p99_9 > 0.0) ? (1000.0 / res.p99_9) : 0.0;

            const auto calc_worst_avg = [&](f64 pct) -> f64 {
                usize count = std::max<usize>(1, static_cast<usize>(std::ceil(n * pct)));
                count = std::min(count, sorted.size());
                f64 sum = 0.0;
                for (usize i = sorted.size() - count; i < sorted.size(); ++i) sum += sorted[i];
                const f64 avg = sum / static_cast<f64>(count);
                return (avg > 0.0) ? (1000.0 / avg) : 0.0;
            };
            res.low_1pct_fps  = calc_worst_avg(0.01);
            res.low_01pct_fps = calc_worst_avg(0.001);

            f64 sum_sq = 0.0, sum_cube = 0.0, sum_quad = 0.0;
            for (const f64 dt : deltas) {
                const f64 diff = dt - res.avg_frame_time_ms;
                const f64 d2 = diff * diff;
                sum_sq   += d2;
                sum_cube += d2 * diff;
                sum_quad += d2 * d2;
            }
            res.variance   = (n > 1.0) ? (sum_sq / (n - 1.0)) : 0.0;
            res.stddev     = std::sqrt(res.variance);
            res.cv_percent = (res.avg_frame_time_ms > 0.0) ? (res.stddev / res.avg_frame_time_ms * 100.0) : 0.0;

            if (res.stddev > 1e-9) {
                const f64 s  = res.stddev;
                const f64 s3 = s * s * s;
                const f64 s4 = s3 * s;
                if (n >= 3.0) {
                    res.skewness = (n / ((n - 1.0) * (n - 2.0))) * (sum_cube / s3);
                } else {
                    res.skewness = (sum_cube / n) / s3;
                }
                if (n >= 4.0) {
                    const f64 term1 = (n * (n + 1.0)) / ((n - 1.0) * (n - 2.0) * (n - 3.0)) * (sum_quad / s4);
                    const f64 term2 = (3.0 * (n - 1.0) * (n - 1.0)) / ((n - 2.0) * (n - 3.0));
                    res.kurtosis = term1 - term2;
                } else {
                    res.kurtosis = (sum_quad / n) / s4 - 3.0;
                }
            }

            f64 sum_jitter = 0.0;
            for (usize i = 1; i < deltas.size(); ++i) {
                const f64 j = std::abs(deltas[i] - deltas[i - 1]);
                sum_jitter += j;
                if (j > res.max_jitter_ms) res.max_jitter_ms = j;
                if ((deltas[i] > ave0_stutter_mild_ratio * res.p50 && j > ave0_stutter_mild_jitter_ms) ||
                    (deltas[i] > ave0_stutter_hard_ratio * res.p50)) {
                    ++res.stutter_count;
                }
            }
            res.avg_jitter_ms = (deltas.size() > 1) ? (sum_jitter / static_cast<f64>(deltas.size() - 1)) : 0.0;
            res.smoothness_score = std::clamp(100.0 - (static_cast<f64>(res.stutter_count) * 100.0 / n), 0.0, 100.0);

            const f64 outlier_threshold = std::max(res.p99 * 1.5, res.p75 + 3.0 * res.iqr);
            const bool has_extreme_tail = (res.max_frame_time_ms > outlier_threshold) && (sorted.size() > 10);
            const f64 hist_upper = has_extreme_tail ? outlier_threshold : res.max_frame_time_ms;
            const usize regular_buckets = has_extreme_tail ? (ave0_fps_histogram_buckets - 1) : ave0_fps_histogram_buckets;
            const f64 range = hist_upper - res.min_frame_time_ms;
            const f64 step = (range > 0.0 && regular_buckets > 0) ? (range / static_cast<f64>(regular_buckets)) : 1.0;

            std::array<usize, ave0_fps_histogram_buckets> counts {};
            for (const f64 dt : deltas) {
                if (has_extreme_tail && dt >= hist_upper) {
                    ++counts[ave0_fps_histogram_buckets - 1];
                } else {
                    auto b = (step > 0.0) ? static_cast<usize>((dt - res.min_frame_time_ms) / step) : 0;
                    if (b >= regular_buckets) b = regular_buckets - 1;
                    ++counts[b];
                }
            }

            res.max_bucket_count = 1;
            for (usize i = 0; i < regular_buckets; ++i) {
                res.buckets[i] = FPSResult::Bucket {
                    .start_ms    = res.min_frame_time_ms + static_cast<f64>(i) * step,
                    .end_ms      = res.min_frame_time_ms + static_cast<f64>(i + 1) * step,
                    .count       = counts[i],
                    .percentage  = static_cast<f64>(counts[i]) * 100.0 / n,
                    .is_overflow = false
                };
                if (counts[i] > res.max_bucket_count) res.max_bucket_count = counts[i];
            }
            if (has_extreme_tail) {
                const usize last = ave0_fps_histogram_buckets - 1;
                res.buckets[last] = FPSResult::Bucket {
                    .start_ms    = hist_upper,
                    .end_ms      = res.max_frame_time_ms,
                    .count       = counts[last],
                    .percentage  = static_cast<f64>(counts[last]) * 100.0 / n,
                    .is_overflow = true
                };
                if (counts[last] > res.max_bucket_count) res.max_bucket_count = counts[last];
            }

            return res;
        }
    };

} // namespace ave0

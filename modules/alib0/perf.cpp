#include <alib0/perf.h>

#include <cmath>

namespace alib0 {

    BenchmarkResults::CalculateInfo BenchmarkResults::calculate() const noexcept {
        CalculateInfo c;
        if (results.empty()) {
            return c;
        }

        for (const auto& t : results) {
            c.sum += t.time_sum;
            c.times += t.times;
        }
        if (c.times == 0) {
            return c;
        }

        c.global_aver = c.sum / static_cast<double>(c.times);
        for (const auto& t : results) {
            const double this_aver = t.times > 0 ? t.time_sum / static_cast<double>(t.times) : 0.0;
            if (this_aver > c.longest_avg) {
                c.longest_avg = this_aver;
            }
            if (this_aver < c.shortest_avg) {
                c.shortest_avg = this_aver;
            }
            const double diff = this_aver - c.global_aver;
            c.stddev += diff * diff * static_cast<double>(t.times);
        }

        c.stddev = std::sqrt(c.stddev / static_cast<double>(c.times > 1 ? c.times - 1 : 1));
        c.cv = (c.global_aver != 0.0) ? (c.stddev / c.global_aver * 100.0) : 0.0;
        return c;
    }

}

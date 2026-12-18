#include <alib0/perf.h>
#include <aui0/layout.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace {
    using namespace aui0::layout;

    void measure(unsigned groups) {
        Engine e;
        e.set_style(e.root(), {.mode = Mode::Column});
        NodeId middle;
        for (unsigned g = 0; g < groups; ++g) {
            const auto row = e.add(e.root(), {.mode = Mode::Row, .height = Length::px(24), .gap = 4});
            for (unsigned j = 0; j < 5; ++j) {
                const auto cell = e.add(row, {.width = Length::fill()});
                if (g == groups / 2 && j == 2) middle = cell;
            }
        }
        Size viewport {1024, groups * 24.f};
        if (!e.update(viewport) || e.repaint().size() != 1 + 6 * groups) std::abort();
        std::printf("%u nodes (median, us)\n", 1 + 6 * groups);
        auto run = [&](const char* name, unsigned loops, auto prepare) {
            bool tick = false;
            auto step = [&] {
                tick = !tick;
                prepare(tick);
                if (!e.update(viewport)) std::abort();
                return e.repaint().size();
            };
            step();
            step();
            auto samples = alib0::Benchmark(step).run(loops, 9, 0).results;
            std::ranges::sort(samples, {}, &alib0::SingleBenchmarkResult::average);
            const auto stats = e.stats();
            std::printf("  %-14s %9.3f   measure %zu  arrange %zu  commit %zu  changes %zu  regions %zu  draws %zu\n",
                        name, samples[4].average() * 1000, stats.measured, stats.arranged, stats.committed,
                        e.changes().size(), e.damage().size(), e.repaint().size());
        };
        run("idle", 100000, [](bool) {});
        run("paint cell", 1000000 / groups, [&](bool) { e.invalidate_paint(middle); });
        run("move cell", 20000 / groups, [&](bool tick) {
            e.set_style(middle, {.width = Length::fill(), .x = tick ? 2.f : 0.f});
        });
        run("rotate cell", 20000 / groups, [&](bool tick) {
            e.set_style(middle, {.width = Length::fill(), .rotation = tick ? 15.f : -15.f});
        });
        run("resize cell", 20000 / groups, [&](bool tick) {
            e.set_style(middle, {.width = Length::px(tick ? 160 : 120)});
        });
        run("resize layer", 20000 / groups, [&](bool tick) { viewport.width = tick ? 1280 : 1024; });
    }
}

int main() {
    measure(100);
    measure(1000);
}

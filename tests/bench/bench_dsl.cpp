#include <alib0/internal/dsl_tree.h>
#include <alib0/data/json.h>
#include <alib0/extra/dsl_data.h>
#include <alib0/perf.h>
#include <alib0/storage/hive.h>
#include <rapidjson/document.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>

namespace {
    namespace dsl = alib0::dsl;
    using Vector = std::pmr::vector<dsl::Node>;
    using Hive = alib0::Hive<dsl::Node>;

    template<class Nodes>
    struct Tree {
        Nodes nodes;
        std::pmr::vector<dsl::Argument> args;

        explicit Tree(std::string_view source, bool reserve,
                      std::pmr::memory_resource* mr = std::pmr::get_default_resource())
            : nodes(mr), args(mr) {
            if (!alib0::internal::build_dsl_tree(source, nodes, args, alib0::Reporter::silent(), reserve)) {
                std::abort();
            }
        }

        template<bool Fast = false>
        std::uint64_t scan() const {
            std::uint64_t sum = 0;
            auto visit = [&](const dsl::Node& node) {
                sum = sum * 31 + node.name.size() + node.depth + node.subtree_end + node.first_argument + node.argument_count;
            };
            if constexpr (Fast) nodes.for_each(visit);
            else for (const auto& node : nodes) visit(node);
            return sum;
        }
    };

    // 预热后交错测量，减小频率变化造成的顺序偏差。每组报告整份文档的中位耗时。
    template<class... F>
    void compare(unsigned loops, F... tasks) {
        constexpr int count = sizeof...(F);
        constexpr int rounds = 11;
        std::array<std::array<double, rounds>, count> samples {};
        std::array<std::function<double()>, count> run {
            [&] { return alib0::Benchmark(tasks).run(loops, 1, 0).results.front().average() * 1000; }...
        };
        for (auto& f : run) f();
        for (int round = 0; round < rounds; ++round) {
            for (int i = 0; i < count; ++i) {
                const auto idx = (i + round) % count;
                samples[idx][round] = run[idx]();
            }
        }
        for (auto& set : samples) {
            std::ranges::sort(set);
            std::printf(" %9.3f", set[rounds / 2]);
        }
        std::puts("");
    }

    void compare_lexers(std::string_view name, std::string_view source, unsigned loops, bool expect_ok = true) {
        auto run = [&](bool simd) {
            unsigned events = 0;
            auto count = [&](const dsl::Event&) { ++events; };
            auto io = alib0::IOContext::from_memory_view(source);
            const bool ok = simd ? dsl::parse<true>(io, count) : dsl::parse(io, count);
            if (ok != expect_ok) std::abort();
            return events;
        };
        if (run(false) != run(true)) std::abort();
        std::printf("  %-12.*s %7zu bytes (scalar, SIMD): ", int(name.size()), name.data(), source.size());
        compare(loops, [&] { return run(false); }, [&] { return run(true); });
    }

    // 单独统计 Data 向目标 PMR 发出的请求，不在计时路径中计数。
    struct AllocationCount final : std::pmr::memory_resource {
        std::size_t calls = 0, bytes = 0;
        void* do_allocate(std::size_t n, std::size_t alignment) override {
            ++calls;
            bytes += n;
            return std::pmr::new_delete_resource()->allocate(n, alignment);
        }
        void do_deallocate(void* p, std::size_t n, std::size_t alignment) override {
            std::pmr::new_delete_resource()->deallocate(p, n, alignment);
        }
        bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override { return this == &other; }
    };

    void compare_data(std::string_view source, std::string_view json, const alib0::Data& expected, std::size_t nodes) {
        using alib0::data::JSON;
        using alib0::data::DSL;
        using Clock = std::chrono::steady_clock;
        constexpr unsigned rounds = 11;
        using Samples = std::array<double, rounds>;
        struct Case {
            const char* name;
            std::string_view text;
            bool dsl, same_shape;
            Samples load {}, destroy {}, total {};

            void parse(alib0::Data& d) const {
                if (!(dsl ? d.load_from_memory<DSL>(text) : d.load_from_memory<JSON>(text))) std::abort();
            }
        };
        // 同一 UI 的自然 JSON 与 DSL 不同构；另生成严格同构的 JSON，生成与校验不计时。
        const auto same = expected.dump_to_string(JSON({.compact_lines = true}));
        std::array cases { Case{"JSON UI", json, false, false}, Case{"DSL", source, true, true},
                           Case{"JSON same", same, false, true} };
        std::size_t capacity = 0;
        for (const auto& c : cases) {
            AllocationCount mr;
            alib0::Data d(&mr);
            c.parse(d);
            if (c.same_shape && d != expected) std::abort();
            std::size_t objects = 0, arrays = 0, values = 0;
            std::vector<const alib0::Data*> stack {&d};
            while (!stack.empty()) {
                const auto* node = stack.back();
                stack.pop_back();
                if (auto* obj = node->try_object()) {
                    ++objects;
                    for (auto [key, child] : *obj) stack.push_back(&child);
                } else if (auto* arr = node->try_array()) {
                    ++arrays;
                    for (auto& child : *arr) stack.push_back(&child);
                } else ++values;
            }
            if (objects != nodes) std::abort();
            std::printf("  %-10s %zu bytes, %zu objects, %zu arrays, %zu values, PMR: %zu calls, %zu bytes\n",
                        c.name, c.text.size(), objects, arrays, values, mr.calls, mr.bytes);
            capacity = std::max(capacity, mr.bytes + mr.calls * alignof(std::max_align_t));
        }
        auto median = [](Samples s) { std::ranges::sort(s); return s[rounds / 2]; };
        std::vector<std::byte> buffer;
        for (bool pooled : {false, true}) {
            if (pooled) buffer.resize(capacity);
            // 每组预热一次，轮换顺序。预分配 arena 的初始化和释放不计入 Data 的加载/析构。
            for (unsigned r = 0; r <= rounds; ++r) {
                for (unsigned i = 0; i < cases.size(); ++i) {
                    auto& c = cases[(i + r) % cases.size()];
                    std::pmr::monotonic_buffer_resource arena(buffer.data(), buffer.size(), std::pmr::null_memory_resource());
                    auto* mr = pooled ? &arena : std::pmr::get_default_resource();
                    Clock::time_point start, loaded;
                    {
                        alib0::Data d(mr);
                        start = Clock::now();
                        c.parse(d);
                        alib0::do_not_optimize(d);
                        loaded = Clock::now();
                    }
                    const auto end = Clock::now();
                    if (!r) continue;
                    using Us = std::chrono::duration<double, std::micro>;
                    c.load[r - 1] = Us(loaded - start).count();
                    c.destroy[r - 1] = Us(end - loaded).count();
                    c.total[r - 1] = Us(end - start).count();
                }
            }
            for (const auto& c : cases) {
                std::printf("  %-10s %-8s load %9.3f  destroy %9.3f  total %9.3f us\n", c.name,
                            pooled ? "arena" : "default", median(c.load), median(c.destroy), median(c.total));
            }
        }
    }

    void measure(unsigned groups) {
        std::string source = ":Window \"Inspector\" width=1280 {\n";
        std::string json = R"({"type":"Window","text":"Inspector","width":1280,"children":[)";
        for (unsigned i = 0; i < groups; ++i) {
            source += std::format(":Panel id=p{} padding=12 {{\n", i);
            source += R"(:Label "Transform" size=18
:RenderView renderer=scene refresh=60
:Slider "Scale" min=0.125 max=10 value=1.5
:Checkbox "可见" checked=true
:Button "重置 \"X\"" action=reset
}
)";
            if (i) json += ',';
            json += R"({"type":"Panel","id":"p)" + std::to_string(i) + R"(","padding":12,"children":[)"
                    R"({"type":"Label","text":"Transform","size":18},{"type":"RenderView","renderer":"scene","refresh":60},)"
                    R"({"type":"Slider","text":"Scale","min":0.125,"max":10,"value":1.5},{"type":"Checkbox","text":"可见","checked":true},)"
                    R"({"type":"Button","text":"重置 \"X\"","action":"reset"}]})";
        }
        source += "}\n";
        json += "]}";
        // Hive 预分配多个空块时从最后一个空块开始分配，不能保证先序；使用自然增长。
        Tree<Vector> vec(source, true);
        Tree<Hive> hive(source, false);
        if (vec.nodes.size() != groups * 6 + 1 || vec.scan() != hive.scan() || vec.scan() != hive.scan<true>()) std::abort();
        std::printf("%zu nodes, %zu DSL bytes, %zu JSON bytes (us)\n", vec.nodes.size(), source.size(), json.size());
        const unsigned loops = std::max(1u, 32000u / groups);
        compare_lexers("Inspector", source, loops);
        dsl::Document document;
        if (!document.parse(source)) std::abort();
        using alib0::data::DSL;
        const auto data = dsl::to_data(document);
        std::printf("  DSL Data (convert+free, load+free, dump, us): ");
        compare(std::max(1u, loops / 32),
            [&] { auto d = dsl::to_data(document); alib0::do_not_optimize(d); },
            [&] {
                alib0::Data d;
                if (!d.load_from_memory<DSL>(source)) std::abort();
                alib0::do_not_optimize(d);
            },
            [&] { return data.dump_to_string<DSL>().size(); });
        if (groups == 1000) compare_data(source, json, data, document.nodes().size());
        std::printf("  Read Slider max (lookup + try_to<int>, us):   ");
        compare(loops * 4, [&] {
            unsigned total = 0;
            for (const auto& node : document.nodes()) {
                if (node.name == "Slider") total += document.property(node, "max").try_to<int>().value();
            }
            return total;
        });
        std::printf("  Build+destroy (vector, reserved vector, Hive):");
        compare(loops,
            [&] { Tree<Vector> t(source, false); alib0::do_not_optimize(t); },
            [&] { Tree<Vector> t(source, true); alib0::do_not_optimize(t); },
            [&] { Tree<Hive> t(source, false); alib0::do_not_optimize(t); });
        // 在计时外预分配；每次先析构树再释放资源。禁止向上游回退，保证两者同等条件。
        std::vector<std::byte> buffer(source.size() * 12 + 4096);
        auto arena_build = [&]<class Nodes>(bool reserve) {
            std::pmr::monotonic_buffer_resource arena(buffer.data(), buffer.size(), std::pmr::null_memory_resource());
            Tree<Nodes> t(source, reserve, &arena);
            alib0::do_not_optimize(t);
        };
        std::printf("  Monotonic     (vector, reserved vector, Hive):");
        compare(loops,
            [&] { arena_build.template operator()<Vector>(false); },
            [&] { arena_build.template operator()<Vector>(true); },
            [&] { arena_build.template operator()<Hive>(false); });
        std::printf("  Node scan (vector, Hive iter, Hive for_each): ");
        compare(loops * 20, [&] { return vec.scan(); }, [&] { return hive.scan(); }, [&] { return hive.scan<true>(); });
        std::printf("  Parse (events, owned, borrowed, JSON DOM):    ");
        compare(loops,
            [&] {
                unsigned events = 0;
                auto io = alib0::IOContext::from_memory_view(source);
                if (!dsl::parse(io, [&](const auto&) { ++events; })) std::abort();
                return events;
            },
            [&] {
                dsl::Document doc;
                if (!doc.parse(source)) std::abort();
                alib0::do_not_optimize(doc);
            },
            [&] {
                dsl::Document doc;
                if (!doc.parse_borrowed(source)) std::abort();
                alib0::do_not_optimize(doc);
            },
            [&] {
                rapidjson::Document doc;
                doc.Parse(json.data(), json.size());
                if (doc.HasParseError()) std::abort();
                alib0::do_not_optimize(doc);
            });
        std::printf("  Owned parse + read all escaped labels:        ");
        compare(loops, [&] {
            dsl::Document doc;
            if (!doc.parse(source)) std::abort();
            std::size_t bytes = 0;
            for (const auto& node : doc.nodes()) {
                if (node.name != "Button") continue;
                const auto label = doc.positional(node, 0).to<std::string>();
                alib0::do_not_optimize(label);
                bytes += label.size();
            }
            return bytes;
        });
    }
}

int main() {
    for (auto groups : { 1u, 100u, 1000u }) measure(groups);
    const std::string body(1000, 'x');
    for (const auto* quote : {"\"", "'", "\"\"\"", ""}) {
        std::string source;
        for (int i = 0; i < 200; ++i) source += std::format(":Text {}{}{}\n", quote, body, quote);
        compare_lexers(*quote ? quote : "bare", source, 64);
    }
    // 首个转义非法，改变尾部长度以观察提前退出的成本。
    for (auto bytes : {1024u, 1024u * 1024u}) {
        std::string source = R"(:Text "\q")";
        source.resize(bytes, ' ');
        compare_lexers("early error", source, 65536u * 1024 / bytes, false);
    }
}

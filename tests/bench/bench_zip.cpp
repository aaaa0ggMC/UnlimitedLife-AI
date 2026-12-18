#include <alib0/io.h>
#include <alib0/perf.h>
#include "../zip_fixture.h"
#include <print>

int main() {
    using namespace alib0;
    zip_fixture::Builder builder;
    const std::string text(16384, 'x');
    for (int i = 0; i < 1024; ++i) builder.add(std::format("assets/{}.dat", i), text, true);
    const auto zip = builder.finish();
    const auto src = load_entry<source::MemoryView>(zip);
    for (int files : {0, 1, 1024}) {
        auto result = bench(std::format("ZIP: 1024 x 16 KiB, load {}", files), 3, 5, [&] {
            ArchiveContext ctx;
            auto dst = load_entry<source::Memory>();
            const bool ok = files == 1024 ? src.copy_to(dst, transfer::Unzip{})
                                          : src.copy_to(dst, transfer::UnzipLazy{ctx});
            if (!ok || (files && dst("assets/42.dat").open().memory_text() != text))
                throw std::runtime_error("ZIP benchmark verification failed");
            return dst("assets").elements_size();
        });
        std::println("{}", result);
    }
}

#define ALIB0_LOG_ENABLE_REFLECTION 1

#include <alib0/io.h>
#include <alib0/log.h>
#include <alib0/perf.h>
#include <alib0/reflect.h>

#include <cstdio>
#include <format>
#include <string>

namespace {

    struct Vec2 {
        int x;
        int y;
    };

    struct Transform {
        Vec2 pos;
        Vec2 scale;
        alib0::IOBackend backend;
    };

}

int main() {
    std::puts("=== 1. C++26 enum_name 反射查询开销 ===");
    {
        volatile int sink = 0;
        auto r = alib0::bench("alib0::enum_name(IOBackend)", 1000000, 5, [&]() {
            auto b = static_cast<alib0::IOBackend>(sink & 3);
            sink = sink + 1;
            return alib0::enum_name(b).size();
        }, 50);
        std::puts(std::format("{}", r).c_str());
    }

    std::puts("\n=== 2. StreamedContext C++26 反射输出 vs 手写流式输出 ===");
    {
        alib0::LogSystemConfig cfg;
        cfg.consumer_count = 0;
        alib0::LogSystem sys(cfg);
        std::size_t bytes = 0;
        sys.add_mod<alib0::CallbackTarget>("null", [&](alib0::LogRecord& rec) {
            bytes += rec.body.size();
        });
        alib0::Logger log(sys, "BENCH");

        const Transform tf{Vec2{12, 34}, Vec2{1, 2}, alib0::IOBackend::IOUring};

        auto r_refl = alib0::bench("StreamedContext reflected Transform", 200000, 5, [&]() {
            return log << tf << alib0::endlog;
        }, 50);

        auto r_manual = alib0::bench("StreamedContext manual Transform", 200000, 5, [&]() {
            return log << "{pos: {x: " << tf.pos.x << ", y: " << tf.pos.y
                       << "}, scale: {x: " << tf.scale.x << ", y: " << tf.scale.y
                       << "}, backend: " << alib0::enum_name(tf.backend) << "}" << alib0::endlog;
        }, 50);

        std::puts(std::format("{}{}", r_refl, r_manual).c_str());
        (void)bytes;
    }

    return 0;
}

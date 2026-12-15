#define ALIB0_LOG_ENABLE_REFLECTION 1

#include <alib0/io.h>
#include <alib0/log.h>
#include <alib0/reflect.h>
#include <gtest/gtest.h>

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

    enum class DemoColor {
        Red = 1,
        Green = 2,
        Blue = 3
    };

    struct Vec2 {
        int x;
        int y;
    };

    struct BaseMeta {
        int id;
    };

    struct CustomFormatted {
        int code;
    };

    struct CustomSelfForward {
        int tag;

        template<class Context>
        Context&& self_forward(Context&& ctx) const {
            return std::move(ctx) << "SF#" << tag;
        }
    };

    struct Player : BaseMeta {
        std::string name;
        Vec2 pos;
        DemoColor color;
        std::optional<Vec2> target_pos;
        std::optional<Vec2> empty_pos;
        std::vector<Vec2> path;
        std::map<std::string, int> stats;
        std::pair<int, std::string> badge;
        std::unique_ptr<Vec2> spawn;
        std::unique_ptr<Vec2> missing_ptr;
        CustomFormatted fmt_leaf;
        CustomSelfForward sf_leaf;
    };

    struct RecursiveNode {
        int value = 0;
        std::shared_ptr<RecursiveNode> next;
    };

}

template<>
struct std::formatter<CustomFormatted, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) { return ctx.begin(); }

    template<class FmtContext>
    typename FmtContext::iterator format(const CustomFormatted& v, FmtContext& ctx) const {
        return std::format_to(ctx.out(), "FMT<{}>", v.code);
    }
};

// 编译期验证 enum_name
static_assert(alib0::enum_name(DemoColor::Red) == "Red");
static_assert(alib0::enum_name(DemoColor::Blue) == "Blue");
static_assert(alib0::enum_name(static_cast<DemoColor>(99)) == "unknown");
static_assert(alib0::entry_type_name(alib0::EntryType::Regular) == "Regular");
static_assert(alib0::io_backend_name(alib0::IOBackend::IOUring) == "IOUring");
static_assert(alib0::open_mode_name(alib0::OpenMode::ReadWrite) == "ReadWrite");

TEST(Alib0Reflect, EnumNameCompileTimeAndRuntime) {
    EXPECT_EQ(alib0::enum_name(DemoColor::Green), "Green");
    EXPECT_EQ(alib0::enum_name(static_cast<DemoColor>(42), "N/A"), "N/A");
    EXPECT_EQ(alib0::enum_name(alib0::ErrorIO::NotFound), "NotFound");
    EXPECT_EQ(alib0::enum_name(alib0::ErrorLog::ContextAlreadyUsed), "ContextAlreadyUsed");
}

TEST(Alib0Reflect, StreamedContextSimpleStructAndEnum) {
    alib0::LogSystemConfig cfg;
    cfg.consumer_count = 0;
    alib0::LogSystem sys(cfg);
    std::string logged;
    sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) { logged = rec.body; });
    alib0::Logger log(sys, "REFL");

    Vec2 v{5, 4};
    log << v << alib0::endlog;
    EXPECT_EQ(logged, "{x: 5, y: 4}");

    log << DemoColor::Green << alib0::endlog;
    EXPECT_EQ(logged, "Green");

    log << static_cast<DemoColor>(99) << alib0::endlog;
    EXPECT_NE(logged.find("(99)"), std::string::npos);
}

TEST(Alib0Reflect, StreamedContextNestedJsonLikeAndFormatterStop) {
    alib0::LogSystemConfig cfg;
    cfg.consumer_count = 0;
    alib0::LogSystem sys(cfg);
    std::string logged;
    sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) { logged = rec.body; });
    alib0::Logger log(sys, "REFL");

    Player p;
    p.id = 7;
    p.name = "Alice";
    p.pos = Vec2{10, 20};
    p.color = DemoColor::Red;
    p.target_pos = Vec2{5, 6};
    p.empty_pos = std::nullopt;
    p.path = {Vec2{1, 2}, Vec2{3, 4}};
    p.stats = {{"hp", 99}, {"mp", 50}};
    p.badge = {1, "MVP"};
    p.spawn = std::make_unique<Vec2>(Vec2{3, 4});
    p.missing_ptr = nullptr;
    p.fmt_leaf = CustomFormatted{77};
    p.sf_leaf = CustomSelfForward{88};

    log << p << alib0::endlog;

    // stats / badge 具备 C++23/26 std::formatter，递归到此自动止步；
    // target_pos / empty_pos / path 的元素为非 formattable 的 Vec2，继续反射展开。
    const std::string expected =
        "{id: 7, name: \"Alice\", pos: {x: 10, y: 20}, color: Red, "
        "target_pos: {x: 5, y: 6}, empty_pos: null, "
        "path: [{x: 1, y: 2}, {x: 3, y: 4}], "
        "stats: {\"hp\": 99, \"mp\": 50}, badge: (1, \"MVP\"), "
        "spawn: {x: 3, y: 4}, missing_ptr: null, "
        "fmt_leaf: FMT<77>, sf_leaf: SF#88}";
    EXPECT_EQ(logged, expected);
}

TEST(Alib0Reflect, StreamedContextMaxDepthGuard) {
    alib0::LogSystemConfig cfg;
    cfg.consumer_count = 0;
    alib0::LogSystem sys(cfg);
    std::string logged;
    sys.add_mod<alib0::CallbackTarget>("cb", [&](alib0::LogRecord& rec) { logged = rec.body; });
    alib0::Logger log(sys, "REFL");

    auto node = std::make_shared<RecursiveNode>();
    node->value = 1;
    node->next = node; // 自环

    log << node << alib0::endlog;
    EXPECT_NE(logged.find("<max_depth>"), std::string::npos);

    // 打破自环防止内存泄漏
    node->next.reset();
}

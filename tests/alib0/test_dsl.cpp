#include <alib0/dsl.h>
#include <gtest/gtest.h>

#include <string>

namespace {
    namespace dsl = alib0::dsl;

    TEST(Alib0Dsl, ArgValueLookupDistinguishesMissingEmptyAndInvalid) {
        dsl::Document doc;
        ASSERT_TRUE(doc.parse(R"(:Button "重置" width=120 primary tag="" tag=blue scale=1.5 active=true size=12px)"));
        const auto& node = doc.nodes().front();
        EXPECT_EQ(doc.positional(node, 0).view(), "重置");
        EXPECT_EQ(doc.positional(node, 1).view(), "primary");
        EXPECT_FALSE(doc.positional(node, 2));
        EXPECT_EQ(doc.property(node, "width").try_to<int>(), 120);
        EXPECT_EQ(doc.property(node, "scale").to_or(0.0), 1.5);
        EXPECT_TRUE(doc.property(node, "active").to_or(false));
        EXPECT_TRUE(doc.property(node, "tag").valid());
        EXPECT_TRUE(doc.property(node, "tag").view().empty());
        EXPECT_EQ(doc.property(node, "tag", 1).view(), "blue");
        EXPECT_FALSE(doc.property(node, "tag", 2));
        EXPECT_EQ(doc.property(node, "height").to_or(36), 36);
        alib0::Error err;
        EXPECT_EQ(doc.property(node, "size").to<int>(err), 0);
        ASSERT_EQ(err.size(), 1u);
        EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorParser::ConversionFailed));
    }

    TEST(Alib0Dsl, EventOrderAndIndependentEqualsToken) {
        std::string actual;
        ASSERT_TRUE(dsl::parse(":A x k=v { :B k =v k= v k = v } :C", [&](const dsl::Event& ev) {
            switch (ev.kind) {
            case dsl::EventKind::Begin: actual += '('; actual += ev.name; break;
            case dsl::EventKind::Argument:
                actual += '[';
                actual += ev.argument.key;
                actual += '=';
                actual += ev.argument.text;
                actual += ']';
                break;
            case dsl::EventKind::End: actual += ')'; break;
            }
        }));
        EXPECT_EQ(actual, "(A[=x][k=v](B[k=v][k=v][k=v]))(C)");
    }

    TEST(Alib0Dsl, OrderedNodesAndMixedArguments) {
        dsl::Document doc;
        ASSERT_TRUE(doc.parse(R"(:Window "编辑器" width = 320px {
            :Button primary text="a=b" action= @reset :Button "";
            :Panel { :url https://example.org :address localhost:8080 };
        } :end tail)"));
        auto nodes = doc.nodes();
        ASSERT_EQ(nodes.size(), 7u);
        EXPECT_EQ(nodes[0].subtree_end, 6u);
        EXPECT_EQ(nodes[3].subtree_end, 6u);
        EXPECT_EQ(nodes[4].depth, 2u);
        EXPECT_EQ(nodes[6].depth, 0u);
        EXPECT_EQ(nodes[2].name, "Button");
        auto args = doc.arguments(nodes[1]);
        ASSERT_EQ(args.size(), 3u);
        EXPECT_TRUE(args[0].key.empty());
        EXPECT_EQ(args[0].text, "primary");
        EXPECT_EQ(args[1].key, "text");
        EXPECT_EQ(args[1].text, "a=b");
        EXPECT_EQ(args[2].text, "@reset");
        for (unsigned i : {2, 4, 5, 6}) ASSERT_EQ(nodes[i].argument_count, 1u);
        EXPECT_EQ(doc.arguments(nodes[2])[0].text, "");
        EXPECT_EQ(doc.arguments(nodes[4])[0].text, "https://example.org");
        EXPECT_EQ(doc.arguments(nodes[5])[0].text, "localhost:8080");
        EXPECT_EQ(doc.arguments(nodes[6])[0].text, "tail");
    }

    TEST(Alib0Dsl, RawInlinePreservesFinalNewlineAndBlockDedents) {
        dsl::Document doc;
        ASSERT_TRUE(doc.parse(R"dsl(:Label """Haha
AAA
BBB
""" text
 = """
    :Hello "World" {;}
      \n

    Goodbye
    """ "a\tb\n\"" """""")dsl"));
        ASSERT_EQ(doc.nodes().size(), 1u);
        auto args = doc.arguments(doc.nodes()[0]);
        ASSERT_EQ(args.size(), 4u);
        EXPECT_EQ(args[0].text, "Haha\nAAA\nBBB\n");
        EXPECT_EQ(args[0].kind, dsl::ValueKind::RawString);
        EXPECT_EQ(args[1].key, "text");
        EXPECT_EQ(args[1].text, ":Hello \"World\" {;}\n  \\n\n\nGoodbye");
        EXPECT_EQ(args[2].text, "a\tb\n\"");
        EXPECT_EQ(args[2].kind, dsl::ValueKind::String);
        EXPECT_TRUE(args[3].text.empty());
    }

    TEST(Alib0Dsl, CrLfAndEscapedValuesSurviveMoveAndInputDestruction) {
        dsl::Document doc;
        ASSERT_TRUE(doc.parse(std::string(":Text \"\"\"\r\n\tone\r\n\ttwo\r\n\t\"\"\" \"a\\rb\"")));
        auto moved = std::move(doc);
        ASSERT_EQ(moved.nodes().size(), 1u);
        auto args = moved.arguments(moved.nodes()[0]);
        ASSERT_EQ(args.size(), 2u);
        EXPECT_EQ(args[0].text, "one\r\ntwo");
        EXPECT_EQ(args[1].text, "a\rb");
    }

    TEST(Alib0Dsl, RejectsMalformedInputWithoutReplacingTree) {
        dsl::Document doc;
        ASSERT_TRUE(doc.parse(":original value"));
        for (const auto* bad : {"data", ":", ":A; data", "{", ":A {", ":A }", ":A {} more",
                                ":A = 1", ":A k=", ":A k==v", ":A k= :B", ":A k={}", ":A \"a\n\"",
                                ":A \"\\q\"", ":A \"unfinished", ":A \"\"\"unfinished",
                                ":A \"\"\"\n a\n  \"\"\"", ":A \"\"\"\na\"\"\""}) {
            alib0::Error err;
            EXPECT_FALSE(doc.parse(bad, err)) << bad;
            EXPECT_EQ(err.size(), 1u) << bad;
            ASSERT_EQ(doc.nodes().size(), 1u);
            EXPECT_EQ(doc.nodes()[0].name, "original");
        }
        alib0::Error err;
        EXPECT_FALSE(doc.parse(":A\r\n  \"\\q\"", err));
        ASSERT_EQ(err.size(), 1u);
        EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorDsl::InvalidEscape));
        EXPECT_TRUE(err[0].message.contains("2:4"));
        ASSERT_TRUE(doc.parse(""));
        EXPECT_TRUE(doc.nodes().empty());
    }

    TEST(Alib0Dsl, CallerOwnsResourceIncludingStringScratch) {
        const std::string input = ":Text \"a\\n" + std::string(256, 'x') + "\"";
        EXPECT_THROW((void)dsl::parse(input, [](const dsl::Event&) {}, alib0::Reporter::silent(),
                                      std::pmr::null_memory_resource()), std::bad_alloc);
        std::byte storage[8192];
        std::pmr::monotonic_buffer_resource arena(storage, sizeof storage, std::pmr::null_memory_resource());
        dsl::Document doc(&arena);
        ASSERT_TRUE(doc.parse(input));
        ASSERT_EQ(doc.nodes().size(), 1u);
        ASSERT_EQ(doc.nodes()[0].argument_count, 1u);
        EXPECT_EQ(doc.arguments(doc.nodes()[0])[0].text.size(), 258u);
    }

    TEST(Alib0Dsl, DeepTreeSurvivesGrowth) {
        std::string input;
        for (int i = 0; i < 20000; ++i) input += ":x{";
        input.append(20000, '}');
        dsl::Document doc;
        ASSERT_TRUE(doc.parse(input));
        ASSERT_EQ(doc.nodes().size(), 20000u);
        EXPECT_EQ(doc.nodes().back().depth, 19999u);
        for (const auto& node : doc.nodes()) ASSERT_EQ(node.subtree_end, 20000u);
    }
}

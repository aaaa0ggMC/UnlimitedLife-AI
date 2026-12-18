#include <alib0/dsl.h>
#include <alib0/io.h>
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>

#include <string>

namespace {
    namespace dsl = alib0::dsl;

    TEST(Alib0Dsl, SingleQuotedRawAndBlock) {
        dsl::Document doc;
        ASSERT_TRUE(doc.parse<true>(R"dsl(:Text 'C:\temp\file' "a\nb" 'a\nb' '"key" = {:x;}\' empty='' block='
    line 1
      line 2
    ')dsl"));
        const auto& node = doc.nodes().front();
        EXPECT_EQ(doc.positional(node, 0).as_string_view(), R"(C:\temp\file)");
        EXPECT_EQ(doc.positional(node, 1).to<std::string>(), "a\nb");
        EXPECT_EQ(doc.positional(node, 2).as_string_view(), R"(a\nb)");
        EXPECT_EQ(doc.positional(node, 3).as_string_view(), R"("key" = {:x;}\)");
        EXPECT_EQ(doc.property(node, "empty").kind(), dsl::ValueKind::RawString);
        EXPECT_EQ(doc.property(node, "block").to<std::string>(), "line 1\n  line 2");
        EXPECT_FALSE(doc.parse(":Text 'no closing quote"));
    }

    TEST(Alib0Dsl, ChunkedScannerMatchesScalarAcrossBoundaries) {
        auto trace = [](std::string_view input, bool simd) {
            std::vector<std::string> events;
            alib0::Error err;
            auto emit = [&](const dsl::Event& e) {
                events.push_back(std::format("{}:{}:{}:{}:{}", int(e.kind), e.name, e.argument.key,
                                             int(e.argument.value.kind()), e.argument.value.raw()));
            };
            auto io = alib0::IOContext::from_memory_view(input);
            const bool ok = simd ? dsl::parse<true>(io, emit, err) : dsl::parse(io, emit, err);
            if (!ok) events.push_back(std::format("{}:{}", err[0].code, err[0].message));
            return events;
        };
        for (int offset = 0; offset < 128; ++offset) {
            const std::string prefix = ":entry " + std::string(offset, 'x');
            const auto quoted = ":Text \"" + std::string(64 + offset, 'y');
            for (const auto* suffix : {"\"", "\\\"next\"", "\\x", "\r", "\n", ""}) {
                const auto text = quoted + suffix;
                EXPECT_EQ(trace(text, true), trace(text, false)) << offset;
            }
            for (const auto* suffix : {R"dsl(中文 :t k="a\"b\\" raw=':a={"}' :z """raw""";:a)dsl",
                                       "\v:x\f=bad", " :y k=\"oops\\q\"", " :z \"oops\r\n\"", " :z 'lost", ""}) {
                for (const auto& tail : {std::string{}, " :s '" + std::string(160, 'x') + "' :t k=\"end\""}) {
                    const auto text = prefix + suffix + tail;
                    EXPECT_EQ(trace(text, true), trace(text, false)) << offset;
                }
            }
        }
    }

    TEST(Alib0Dsl, ReusedFilePagesMatchContiguousInput) {
        const auto path = std::filesystem::temp_directory_path() /
            std::format("alib0-dsl-{}.txt", std::chrono::steady_clock::now().time_since_epoch().count());
        auto trace = [](alib0::IOContext& io, bool simd) {
            std::vector<std::string> result;
            alib0::Error error;
            auto emit = [&](const dsl::Event& e) {
                const auto& [key,value] = e.argument;
                result.push_back(std::format("{}:{}:{}:{}:{}:{}", int(e.kind), e.name, key,
                    int(value.kind()), value.raw(), value.to_or<std::string>("")));
            };
            const bool ok = simd ? dsl::parse<true>(io, emit, error) : dsl::parse(io, emit, error);
            if (!ok) result.push_back(std::format("{}:{}", error[0].code, error[0].message));
            return result;
        };
        auto check = [&](const std::string& text) {
            ASSERT_TRUE(std::ofstream(path, std::ios::binary) << text);
            auto memory = alib0::IOContext::from_memory_view(text);
            auto file = alib0::load_entry(path.string()).open(alib0::OpenMode::Read, alib0::IOBackend::Std);
            ASSERT_TRUE(file.is_open());
            const auto expected = trace(memory, false);
            EXPECT_EQ(trace(memory, true), expected);
            EXPECT_EQ(trace(file, false), expected);
            EXPECT_EQ(trace(file, true), expected);
        };
        constexpr auto page = alib0::io_default_page_size;
        for (std::string_view text : {":Tag 中文 key = \"a\\n\" empty=\"\" 'raw' \"\"\"abc\"\"\" tail",
                                      ":B \"\"\"\r\n  a\r\n  b\r\n  \"\"\"", ":B '\n  a\n b\n  '",
                                      ":X\r\n k=\"a\\q\"", ":X \"\"\"open\"\"", ":X key="}) {
            for (std::size_t split = 1; split <= text.size(); ++split) {
                SCOPED_TRACE(split);
                check(std::string(page - split, ' ') + std::string(text));
            }
        }
        check(":X " + std::string(page * 2, 'k') + " = '" + std::string(page * 3, 'v') + "' tail");
        // 报错点可能在已释放的页中，也可能在跨页 token 结束后的新页中。
        check(":X '\r\n bad\r\n  " + std::string(page * 2, 'x') + "\r\n  '");
        check(":X \"" + std::string(page * 2, 'x') + "\\q\"");
        check(":X '" + std::string(page * 2, 'x') + "'\r\n  }");
        check(":X " + std::string(page - 4, ' ') + "\r\n  }");
        check(":" + std::string(page * 2, 'a') + " k=\"unterminated");
        std::filesystem::remove(path);
    }

    TEST(Alib0Dsl, ClosedInputIsNotAnEmptyDocument) {
        alib0::IOContext io;
        alib0::Error err;
        EXPECT_FALSE(dsl::parse(io, [](const auto&) { ADD_FAILURE(); }, err));
        EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorIO::NotOpen));
        auto write_only = alib0::IOContext::from_memory(alib0::OpenMode::Write);
        EXPECT_FALSE(dsl::parse(write_only, [](const auto&) { ADD_FAILURE(); }));
    }

    TEST(Alib0Dsl, ValueLookupDistinguishesMissingEmptyAndInvalid) {
        dsl::Document doc;
        ASSERT_TRUE(doc.parse(R"(:Button "重置" width=120 primary tag="" tag=blue scale=1.5 active=true size=12px)"));
        const auto& node = doc.nodes().front();
        EXPECT_EQ(doc.positional(node, 0).as_string_view(), "重置");
        EXPECT_EQ(doc.positional(node, 1).as_string_view(), "primary");
        EXPECT_FALSE(doc.positional(node, 2));
        EXPECT_EQ(doc.property(node, "width").try_to<int>(), 120);
        EXPECT_EQ(doc.property(node, "scale").to_or(0.0), 1.5);
        EXPECT_TRUE(doc.property(node, "active").to_or(false));
        EXPECT_TRUE(doc.property(node, "tag").valid());
        EXPECT_TRUE(doc.property(node, "tag").as_string_view().empty());
        EXPECT_EQ(doc.property(node, "tag", 1).as_string_view(), "blue");
        EXPECT_FALSE(doc.property(node, "tag", 2));
        EXPECT_EQ(doc.property(node, "height").to_or(36), 36);
        alib0::Error err;
        EXPECT_EQ(doc.property(node, "size").to<int>(err), 0);
        ASSERT_EQ(err.size(), 1u);
        EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorDsl::ConversionFailed));
    }

    TEST(Alib0Dsl, EventOrderAndIndependentEqualsToken) {
        std::string actual;
        auto io = alib0::IOContext::from_memory_view(":A x k=v { :B k =v k= v k = v } :C");
        ASSERT_TRUE(dsl::parse(io, [&](const dsl::Event& ev) {
            switch (ev.kind) {
            case dsl::EventKind::Begin: actual += '('; actual += ev.name; break;
            case dsl::EventKind::Argument:
                actual += '[';
                actual += ev.argument.key;
                actual += '=';
                actual += ev.argument.value.as_string_view();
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
        EXPECT_EQ(args[0].value.raw(), "primary");
        EXPECT_EQ(args[1].key, "text");
        EXPECT_EQ(args[1].value.raw(), "a=b");
        EXPECT_EQ(args[2].value.raw(), "@reset");
        for (unsigned i : {2, 4, 5, 6}) ASSERT_EQ(nodes[i].argument_count, 1u);
        EXPECT_EQ(doc.arguments(nodes[2])[0].value.raw(), "");
        EXPECT_EQ(doc.arguments(nodes[4])[0].value.raw(), "https://example.org");
        EXPECT_EQ(doc.arguments(nodes[5])[0].value.raw(), "localhost:8080");
        EXPECT_EQ(doc.arguments(nodes[6])[0].value.raw(), "tail");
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
        EXPECT_EQ(args[0].value.as_string_view(), "Haha\nAAA\nBBB\n");
        EXPECT_EQ(args[0].value.kind(), dsl::ValueKind::RawString);
        EXPECT_EQ(args[1].key, "text");
        EXPECT_EQ(args[1].value.kind(), dsl::ValueKind::BlockString);
        EXPECT_TRUE(args[1].value.raw().starts_with("\n    :Hello"));
        EXPECT_FALSE(args[1].value.try_to<std::string_view>());
        EXPECT_EQ(args[1].value.to<std::string>(), ":Hello \"World\" {;}\n  \\n\n\nGoodbye");
        EXPECT_EQ(args[2].value.raw(), R"(a\tb\n\")");
        EXPECT_EQ(args[2].value.to<std::string>(), "a\tb\n\"");
        EXPECT_EQ(args[2].value.kind(), dsl::ValueKind::String);
        EXPECT_TRUE(args[3].value.as_string_view().empty());
    }

    TEST(Alib0Dsl, CrLfAndEscapedValuesSurviveMoveAndInputDestruction) {
        dsl::Document doc;
        ASSERT_TRUE(doc.parse(std::string(":Text \"\"\"\r\n\tone\r\n\ttwo\r\n\t\"\"\" \"a\\rb\"")));
        auto moved = std::move(doc);
        ASSERT_EQ(moved.nodes().size(), 1u);
        auto args = moved.arguments(moved.nodes()[0]);
        ASSERT_EQ(args.size(), 2u);
        EXPECT_EQ(args[0].value.to<std::string>(), "one\r\ntwo");
        EXPECT_EQ(args[1].value.to<std::string>(), "a\rb");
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

    TEST(Alib0Dsl, NoScratchUntilDecodedIntoCallerBuffer) {
        const std::string input = ":Text \"a\\n" + std::string(256, 'x') + "\"";
        dsl::Value captured;
        auto io = alib0::IOContext::from_memory_view(input);
        ASSERT_TRUE(dsl::parse(io, [&](const dsl::Event& event) {
            if (event.kind == dsl::EventKind::Argument) captured = event.argument.value;
        }));
        EXPECT_EQ(captured.raw().data(), input.data() + 7);
        EXPECT_FALSE(captured.try_to<std::string_view>());
        std::byte storage[8192];
        std::pmr::monotonic_buffer_resource arena(storage, sizeof storage, std::pmr::null_memory_resource());
        dsl::Document doc(&arena);
        ASSERT_TRUE(doc.parse(input));
        ASSERT_EQ(doc.nodes().size(), 1u);
        ASSERT_EQ(doc.nodes()[0].argument_count, 1u);
        auto value = doc.positional(doc.nodes()[0], 0);
        EXPECT_NE(value.raw().data(), captured.raw().data());
        std::pmr::string out(&arena);
        value.decode_to(out);
        EXPECT_EQ(out.size(), 258u);
        EXPECT_EQ(std::string_view(out), captured.to<std::string>());
    }

    TEST(Alib0Dsl, BorrowedSourceAndReloadLifetime) {
        const std::string input = R"(:Text label="aaa\"aaa" width=123)";
        dsl::Document doc;
        ASSERT_TRUE(doc.parse_borrowed<true>(input));
        auto label = doc.property(doc.nodes()[0], "label");
        EXPECT_EQ(label.raw().data(), input.data() + input.find("aaa"));
        EXPECT_EQ(label.to<std::string>(), "aaa\"aaa");
        EXPECT_FALSE(doc.parse_borrowed(":bad {"));
        EXPECT_EQ(doc.property(doc.nodes()[0], "width").to<int>(), 123);
        ASSERT_TRUE(doc.parse(R"(:source ":child 42")"));
        auto child = doc.positional(doc.nodes()[0], 0).raw();
        EXPECT_FALSE(doc.parse_borrowed(child));
        ASSERT_TRUE(doc.parse(child));
        EXPECT_EQ(doc.nodes()[0].name, "child");
    }

    TEST(Alib0Dsl, ScalarConversionsRespectTargetRangeAndBlockSyntax) {
        dsl::Document doc;
        ASSERT_TRUE(doc.parse(":A -1 256 \"true\" \"\"\"\n  42\n  \"\"\""));
        auto node = doc.nodes()[0];
        EXPECT_FALSE(doc.positional(node, 0).try_to<unsigned>());
        EXPECT_FALSE(doc.positional(node, 1).try_to<std::uint8_t>());
        EXPECT_TRUE(doc.positional(node, 2).to<bool>());
        EXPECT_EQ(doc.positional(node, 3).to<int>(), 42);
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

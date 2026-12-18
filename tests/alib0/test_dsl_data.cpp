#include <alib0/data.h>
#include <alib0/extra/dsl_data.h>
#include <gtest/gtest.h>

namespace {
    using alib0::Data;
    using alib0::data::DSL;
    static_assert(alib0::IsDataPolicy<DSL, Data>);

    TEST(Alib0DslData, DocumentDumpPreservesSourceThroughReloadAndMove) {
        alib0::dsl::Document doc;
        ASSERT_TRUE(doc.parse_borrowed(":comment old"));
        ASSERT_TRUE(doc.parse(std::string("  :comment 'a=b';\r\n")));
        EXPECT_FALSE(doc.parse_borrowed(":invalid {"));
        alib0::dsl::Document moved(std::move(doc));
        std::pmr::string out("prefix\n");
        moved.dump(out);
        EXPECT_EQ(out, "prefix\n  :comment 'a=b';\r\n");
        ASSERT_TRUE(moved.parse(""));
        EXPECT_TRUE(moved.source().empty());
    }

    TEST(Alib0DslData, OrderedCommentsMixedArgumentsAndOwnership) {
        std::pmr::monotonic_buffer_resource arena;
        Data converted(&arena), loaded(&arena);
        {
            const std::string input = R"dsl(:comment 'before = first'
                :Window {
                  :Button "a\nb" tag=1 middle tag="1" ''
                  :comment '按钮之间的注释'
                  :Button 'C:\tmp'
                }
                :comment after;)dsl";
            alib0::dsl::Document doc;
            ASSERT_TRUE(doc.parse_borrowed(input));
            EXPECT_EQ(doc.source().data(), input.data());
            EXPECT_EQ(std::string_view(doc.dump_to_string()), input);
            converted = alib0::to_data(doc, &arena);
            ASSERT_TRUE(loaded.load_from_memory<DSL>(input, DSL({.simd = true})));
        }
        ASSERT_EQ(loaded.size(), 3u);
        EXPECT_EQ(loaded[0]["name"].to<std::string_view>(), "comment");
        EXPECT_EQ(loaded[2]["name"].to<std::string_view>(), "comment");
        auto& children = loaded[1]["children"];
        ASSERT_EQ(children.size(), 3u);
        EXPECT_EQ(children[1]["args"][0].to<std::string_view>(), "按钮之间的注释");
        EXPECT_EQ(children[2]["args"][0].to<std::string_view>(), R"(C:\tmp)");
        auto& args = children[0]["args"];
        ASSERT_EQ(args.size(), 5u);
        EXPECT_EQ(args[0].to<std::string_view>(), "a\nb");
        EXPECT_EQ(args[1][0].to<std::string_view>(), "tag");
        EXPECT_TRUE(args[1][1].value().is_int());
        EXPECT_EQ(args[2].to<std::string_view>(), "middle");
        EXPECT_EQ(args[3][0].to<std::string_view>(), "tag");
        EXPECT_TRUE(args[3][1].value().is_string());
        EXPECT_EQ(args[3][1].get_allocator(), &arena);
        EXPECT_TRUE(args[4].to<std::string_view>().empty());
        EXPECT_EQ(converted.dump_to_string<DSL>(), loaded.dump_to_string<DSL>());
        args[1][1] = 42;
        Data again;
        ASSERT_TRUE(again.load_from_memory<DSL>(loaded.dump_to_string<DSL>()));
        EXPECT_EQ(again[1]["children"][0]["args"][1][1].to<int>(), 42);
        EXPECT_EQ(again.dump_to_string<DSL>(), loaded.dump_to_string<DSL>());
    }

    TEST(Alib0DslData, IoRoundTripAndLiteralKinds) {
        constexpr std::string_view input = R"dsl(:A 0 true null 1.0 "null" 9223372036854775808 "a\"\t\r\\" block='
  one
  two
  ' { :B })dsl";
        Data d;
        ASSERT_TRUE(d.load<DSL>(alib0::IOContext::from_memory_view(input)));
        auto file = alib0::IOContext::from_memory(alib0::OpenMode::ReadWriteCreate);
        ASSERT_TRUE(d.dump<DSL>(file));
        const auto text = file.get_text();
        ASSERT_TRUE(text);
        EXPECT_EQ(*text, d.dump_to_string<DSL>());
        Data again;
        ASSERT_TRUE(again.load_from_memory<DSL>(*text));
        const auto& args = again[0]["args"];
        ASSERT_EQ(args.size(), 8u);
        EXPECT_TRUE(args[0].value().is_int());
        EXPECT_TRUE(args[1].value().is_bool());
        EXPECT_TRUE(args[2].is_null());
        EXPECT_TRUE(args[3].value().is_float());
        EXPECT_EQ(args[4].to<std::string_view>(), "null");
        EXPECT_EQ(args[5].to<std::string_view>(), "9223372036854775808");
        EXPECT_EQ(args[6].to<std::string_view>(), "a\"\t\r\\");
        EXPECT_EQ(args[7][1].to<std::string_view>(), "one\ntwo");
    }

    TEST(Alib0DslData, InvalidInputAndInvalidTreeAreTransactional) {
        Data d;
        ASSERT_TRUE(d.load_from_memory<DSL>(":OK :B k=1"));
        alib0::Error error;
        EXPECT_FALSE(d.load_from_memory<DSL>(":Broken {", DSL{}, error));
        EXPECT_EQ(error[0].code, static_cast<std::int64_t>(alib0::ErrorDsl::Syntax));
        ASSERT_EQ(d.size(), 2u);
        std::pmr::string out("prefix");
        d[1]["args"][0][0] = ":bad";
        alib0::Error dump_error;
        EXPECT_FALSE(d.dump<DSL>(out, DSL{}, dump_error));
        EXPECT_EQ(dump_error[0].code, static_cast<std::int64_t>(alib0::ErrorData::DumpError));
        EXPECT_EQ(out, "prefix");
        ASSERT_TRUE(d.load_from_memory<DSL>(""));
        EXPECT_TRUE(d.is_array());
        EXPECT_TRUE(d.dump_to_string<DSL>().empty());
    }
}

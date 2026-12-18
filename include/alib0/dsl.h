#pragma once

#include <alib0/parser.h>

#include <cstdint>
#include <functional>
#include <memory_resource>
#include <span>
#include <string_view>
#include <vector>

namespace alib0 {

    enum class ErrorDsl : std::int64_t {
        Ok = 0,
        Syntax = 14001,
        UnterminatedString,
        InvalidEscape,
        InvalidIndent,
        TooLarge
    };

    namespace dsl {

        enum class ValueKind : std::uint8_t { Literal, String, RawString };

        struct Argument {
            std::string_view key;  ///< 空表示位置参数
            std::string_view text;
            ValueKind kind;

            /// 按需转换已解码的文本；显式空字符串仍是有效值。
            [[nodiscard]] constexpr ArgValue value() const noexcept { return ArgValue(text); }
        };

        enum class EventKind : std::uint8_t { Begin, Argument, End };

        struct Event {
            EventKind kind;
            std::string_view name {};  ///< 仅 Begin 有效
            Argument argument {};      ///< 仅 Argument 有效
        };

        /// 单遍解析。视图只保证在当前回调中有效；失败前已发出的事件不回滚。
        [[nodiscard]] bool parse(std::string_view source, std::function_ref<void(const Event&)> emit,
                                 Reporter rep = Reporter::silent(),
                                 std::pmr::memory_resource* scratch = std::pmr::get_default_resource());

        /// 节点按先序排列；从当前下标跳到 subtree_end 即可跳过整棵子树。
        struct Node {
            std::string_view name;
            std::uint32_t depth;
            std::uint32_t subtree_end;
            std::uint32_t first_argument;
            std::uint32_t argument_count;
        };

        /// 拥有所有文本。失败保留原树；成功替换后旧视图失效。调用方提供的资源须比文档长寿。
        class Document {
        public:
            explicit Document(std::pmr::memory_resource* mr = std::pmr::get_default_resource())
                : m_text(mr), m_nodes(mr), m_args(mr) {}

            Document(const Document&) = delete;
            Document& operator=(const Document&) = delete;
            Document(Document&&) noexcept = default;
            Document& operator=(Document&&) = delete;

            [[nodiscard]] bool parse(std::string_view source, Reporter rep = Reporter::silent());
            [[nodiscard]] std::span<const Node> nodes() const noexcept { return m_nodes; }
            [[nodiscard]] std::span<const Argument> arguments(const Node& node) const noexcept {
                return std::span(m_args).subspan(node.first_argument, node.argument_count);
            }

            /// 仅计入位置参数，命名参数不占下标。
            [[nodiscard]] ArgValue positional(const Node& node, std::size_t index) const noexcept {
                return property(node, {}, index);
            }

            /// 按源码顺序查找第 occurrence 个同名参数（从 0 开始）；空 key 匹配位置参数。
            [[nodiscard]] ArgValue property(const Node& node, std::string_view key,
                                            std::size_t occurrence = 0) const noexcept {
                for (const auto& arg : arguments(node)) {
                    if (arg.key != key) continue;
                    if (occurrence == 0) return arg.value();
                    --occurrence;
                }
                return ArgValue::none();
            }

        private:
            std::pmr::vector<char> m_text;
            std::pmr::vector<Node> m_nodes;
            std::pmr::vector<Argument> m_args;
        };

    } // namespace dsl
} // namespace alib0

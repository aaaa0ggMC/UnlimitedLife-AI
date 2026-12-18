#pragma once

#include <alib0/io/context.h>
#include <alib0/internal/scalar_parse.h>

#include <charconv>
#include <cstdint>
#include <functional>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace alib0 {

    class StringPool;

    enum class ErrorDsl : std::int64_t {
        Ok = 0,
        Syntax = 14001,
        UnterminatedString,
        InvalidEscape,
        InvalidIndent,
        TooLarge,
        MissingValue,
        ConversionFailed,
        InvalidBorrow
    };

    namespace dsl {

        struct Event;
        /// 从起点读取，失败前已发出的事件不回滚。文件分页时文本只在当前回调内有效。
        /// Memory / Mmap 直接借用连续输入。解析期间请勿修改或关闭输入。
        /// SIMD=true 时按需分块扫描，不分配整份源码的位图；不支持 SSE2 时回退到标量扫描。
        template<bool SIMD = false>
        [[nodiscard]] bool parse(IOContext& source, std::function_ref<void(const Event&)> emit,
                                 Reporter rep = Reporter::silent());

        /// 双引号处理转义；单引号和三双引号均为原始字符串，紧接换行时按块去缩进。
        enum class ValueKind : std::uint8_t { Missing, Literal, String, RawString, BlockString };

        /// 不拥有数据。raw() 保留引号内的源字节；to<string>() 才解码转义或移除块缩进。
        class Value {
        public:
            constexpr Value() noexcept = default;
            [[nodiscard]] constexpr bool valid() const noexcept { return m_kind != ValueKind::Missing; }
            [[nodiscard]] constexpr explicit operator bool() const noexcept { return valid(); }
            [[nodiscard]] constexpr ValueKind kind() const noexcept { return m_kind; }
            [[nodiscard]] constexpr std::string_view raw() const noexcept { return m_raw; }

            /// 将原始字节驻留到调用方的池中，保留类型和转义信息。
            [[nodiscard]] Value intern(StringPool& pool) const;

            /// 与 to<string_view>() 一致：需要解码时报告转换失败，请改用 to<string>()。
            [[nodiscard]] std::string_view as_string_view(Reporter rep = Reporter()) const {
                return to<std::string_view>(rep);
            }

            template<class T>
            [[nodiscard]] std::optional<T> try_to() const {
                if (!valid()) return std::nullopt;
                if constexpr (std::same_as<T, std::string_view>) {
                    return try_view();
                } else if constexpr (std::same_as<T, std::string> || std::same_as<T, std::pmr::string>) {
                    T result;
                    decode_to(result);
                    return result;
                } else {
                    const auto text = try_view();
                    // 非连续值必含换行、引号、反斜杠或控制字符，不可能是完整标量。
                    if (!text || text->empty()) return std::nullopt;
                    if constexpr (std::same_as<T, bool>) {
                        return internal::parse_bool_exact(*text);
                    } else {
                        T result {};
                        const auto end = text->data() + text->size();
                        const auto [ptr, ec] = std::from_chars(text->data(), end, result);
                        if (ec == std::errc{} && ptr == end) return result;
                        return std::nullopt;
                    }
                }
            }

            template<class T>
            [[nodiscard]] T to(Reporter rep = Reporter()) const {
                if (auto value = try_to<T>()) return std::move(*value);
                if (!valid()) rep.report(ErrorDsl::MissingValue, "missing DSL value");
                else rep.report(ErrorDsl::ConversionFailed, "cannot convert DSL value '{}'", m_raw);
                return T {};
            }

            template<class T>
            [[nodiscard]] T to_or(T fallback) const {
                return try_to<T>().value_or(std::move(fallback));
            }

            /// 输出到调用方的字符串，复用容量和分配器。输出不能与源缓冲区重叠。
            void decode_to(std::string& out) const;
            void decode_to(std::pmr::string& out) const;

        private:
            template<bool SIMD>
            friend bool parse(IOContext&, std::function_ref<void(const Event&)>, Reporter);
            [[nodiscard]] std::optional<std::string_view> try_view() const noexcept;
            constexpr Value(std::string_view text, ValueKind kind, bool escaped = false) noexcept
                : m_raw(text), m_kind(kind), m_escaped(escaped) {}

            std::string_view m_raw {};
            ValueKind m_kind { ValueKind::Missing };
            bool m_escaped {};
        };

        struct Argument {
            std::string_view key;  ///< 空表示位置参数
            Value value;
        };

        enum class EventKind : std::uint8_t { Begin, Argument, End };

        struct Event {
            EventKind kind;
            std::string_view name {};  ///< 仅 Begin 有效
            Argument argument {};      ///< 仅 Argument 有效
        };

        /// 节点按先序排列；从当前下标跳到 subtree_end 即可跳过整棵子树。
        struct Node {
            std::string_view name;
            std::uint32_t depth;
            std::uint32_t subtree_end;
            std::uint32_t first_argument;
            std::uint32_t argument_count;
        };

        /// 失败保留原树；成功替换后旧视图失效。调用方提供的资源须比文档长寿。
        class Document {
        public:
            explicit Document(std::pmr::memory_resource* mr = std::pmr::get_default_resource())
                : m_text(mr), m_nodes(mr), m_args(mr) {}

            Document(const Document&) = delete;
            Document& operator=(const Document&) = delete;
            Document(Document&&) noexcept = default;
            Document& operator=(Document&&) = delete;

            /// 默认复制整份源码一次，所有节点和参数引用副本。
            template<bool SIMD = false>
            [[nodiscard]] bool parse(std::string_view source, Reporter rep = Reporter::silent()) {
                return load<SIMD>(source, false, rep);
            }
            /// 借用模式：调用方保证源码在文档和派生视图使用期间存活、地址稳定、内容不变。
            template<bool SIMD = false>
            [[nodiscard]] bool parse_borrowed(std::string_view source, Reporter rep = Reporter::silent()) {
                return load<SIMD>(source, true, rep);
            }
            template<bool SIMD = false, class Alloc>
            bool parse_borrowed(std::basic_string<char, std::char_traits<char>, Alloc>&&,
                                Reporter = Reporter::silent()) = delete;
            /// Document 只读，直接导出原文可保留引号、空白、分号和块缩进。
            [[nodiscard]] std::string_view source() const noexcept {
                return m_text.empty() ? m_borrowed : std::string_view(m_text.data(), m_text.size());
            }
            /// 追加原文；借用模式下输出缓冲区不能与源码重叠。
            void dump(std::pmr::string& out) const { out.append(source()); }
            [[nodiscard]] std::pmr::string dump_to_string(std::pmr::memory_resource* mr = nullptr) const {
                return std::pmr::string(source(), mr ? mr : m_text.get_allocator().resource());
            }
            [[nodiscard]] std::span<const Node> nodes() const noexcept { return m_nodes; }
            [[nodiscard]] std::span<const Argument> arguments(const Node& node) const noexcept {
                return std::span(m_args).subspan(node.first_argument, node.argument_count);
            }

            /// 仅计入位置参数，命名参数不占下标。
            [[nodiscard]] Value positional(const Node& node, std::size_t index) const noexcept {
                return property(node, {}, index);
            }

            /// 按源码顺序查找第 occurrence 个同名参数（从 0 开始）；空 key 匹配位置参数。
            [[nodiscard]] Value property(const Node& node, std::string_view key,
                                         std::size_t occurrence = 0) const noexcept {
                for (const auto& arg : arguments(node)) {
                    if (arg.key != key) continue;
                    if (occurrence == 0) return arg.value;
                    --occurrence;
                }
                return {};
            }

        private:
            template<bool SIMD>
            bool load(std::string_view source, bool borrow, Reporter rep);
            std::pmr::vector<char> m_text;
            std::string_view m_borrowed {};
            std::pmr::vector<Node> m_nodes;
            std::pmr::vector<Argument> m_args;
        };

    } // namespace dsl
} // namespace alib0

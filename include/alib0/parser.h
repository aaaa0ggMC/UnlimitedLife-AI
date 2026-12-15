#pragma once

#include <alib0/error.h>
#include <alib0/internal/scalar_parse.h>
#include <alib0/reflect.h>
#include <alib0/storage/bitset.h>

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <iterator>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace alib0 {

    /// Parser 模块错误码（以 ErrorXX 命名便于补全）
    enum class ErrorParser : std::int64_t {
        Ok = 0,
        InvalidValue = 9001,
        ConversionFailed = 9002,
        UnterminatedQuote = 9003,
        OutOfRange = 9004
    };

    /// 轻量级参数值视图（API 风格与 alib0::CacheValue 严格统一：try_to<T> / to<T> / to_or<T> / as_string_view）
    struct ArgValue {
        std::string_view data {};
        bool present { false };

        constexpr ArgValue() noexcept = default;

        template<IsStringLike S>
            requires (!std::same_as<std::remove_cvref_t<S>, ArgValue>)
        constexpr ArgValue(S&& s) noexcept
            : data(std::string_view(s))
            , present(true) {}

        [[nodiscard]] static constexpr ArgValue none() noexcept {
            return ArgValue {};
        }

        [[nodiscard]] constexpr bool valid() const noexcept { return present; }
        [[nodiscard]] constexpr explicit operator bool() const noexcept { return present; }
        [[nodiscard]] constexpr std::string_view as_string_view() const noexcept { return data; }
        [[nodiscard]] constexpr std::string_view view() const noexcept { return data; }

        /// 安全类型转换（与 CacheValue::try_to<T> 完全一致，失败返回 nullopt）
        template<class T>
        [[nodiscard]] inline std::optional<T> try_to() const {
            if (!present) {
                return std::nullopt;
            }
            using U = std::remove_cvref_t<T>;
            if constexpr (std::same_as<U, std::string_view>) {
                return data;
            } else if constexpr (std::same_as<U, std::string>) {
                return std::string(data.data(), data.size());
            } else if constexpr (std::same_as<U, std::pmr::string>) {
                return std::pmr::string(data);
            } else if constexpr (std::same_as<U, bool>) {
                return internal::parse_bool_exact(data);
            } else if constexpr (std::integral<U>) {
                if (auto v = internal::parse_i64_exact(data)) {
                    return static_cast<U>(*v);
                }
                return std::nullopt;
            } else if constexpr (std::floating_point<U>) {
                if (auto v = internal::parse_f64_exact(data)) {
                    return static_cast<U>(*v);
                }
                return std::nullopt;
            } else {
                static_assert(!sizeof(U), "Unsupported target type for ArgValue::try_to<T>");
            }
            return std::nullopt;
        }

        /// 转换（与 CacheValue::to<T> 一致：失败经 Reporter 上报并返回 T{}）
        template<class T>
        [[nodiscard]] inline T to(Reporter rep = Reporter()) const {
            if (!present) {
                rep.report(ErrorParser::InvalidValue, "ArgValue::to<{}> called on empty/missing value", reflect_type_name<T>());
                return T {};
            }
            if (auto v = try_to<T>()) {
                return std::move(*v);
            }
            rep.report(
                ErrorParser::ConversionFailed,
                "Failed to convert ArgValue '{}' to target type '{}'",
                data,
                reflect_type_name<T>()
            );
            return T {};
        }

        /// 带默认回退的安全转换（缺失或解析失败时返回 default_val）
        template<class T>
        [[nodiscard]] inline T to_or(T default_val) const {
            if (auto v = try_to<T>()) {
                return std::move(*v);
            }
            return default_val;
        }

        /// 按分隔符切分为 `(key, optional_value)`（例如 `"--port=8080"` -> `("--port", "8080")`）
        [[nodiscard]] inline std::pair<ArgValue, ArgValue> split_kv(std::string_view sep = "=") const noexcept {
            if (!present) {
                return { ArgValue::none(), ArgValue::none() };
            }
            const std::size_t pos = data.find(sep);
            if (pos == std::string_view::npos) {
                return { *this, ArgValue::none() };
            }
            return {
                ArgValue(data.substr(0, pos)),
                ArgValue(data.substr(pos + sep.size()))
            };
        }

        [[nodiscard]] constexpr bool operator==(std::string_view rhs) const noexcept {
            return present && data == rhs;
        }

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            return std::move(ctx) << (present ? data : std::string_view("<invalid>"));
        }
    };

    /// 基于内联 64-bit 位图 + BitSet 回退的零搬迁 Token 流：支持任意中间位置 O(1) 抽离与轻量事务回滚
    class TokenStream {
    public:
        /// 轻量回溯快照（<= 64 token 时纯栈上 16 字节零堆分配）
        struct Checkpoint {
            std::size_t cursor { 0 };
            std::uint64_t inline_mask { 0 };
            std::optional<BitSet> large_mask;
        };

        explicit TokenStream(
            std::span<const std::string_view> tokens,
            std::pmr::memory_resource* mem = std::pmr::get_default_resource()
        )
            : m_tokens(tokens)
            , m_mem(mem) {
            if (m_tokens.size() > 64) {
                m_large_mask.emplace(m_tokens.size(), m_mem);
            }
        }

        [[nodiscard]] inline std::size_t total_size() const noexcept {
            return m_tokens.size();
        }

        [[nodiscard]] inline bool is_consumed(std::size_t idx) const noexcept {
            if (idx >= m_tokens.size()) return true;
            if (!m_large_mask.has_value()) {
                return ((m_inline_mask >> idx) & 1ULL) != 0ULL;
            }
            return m_large_mask->test(idx);
        }

        /// O(1) 标记任意位置（含中间位置）token 为已消费，零元素搬迁
        inline bool consume_at(std::size_t idx) noexcept {
            if (idx >= m_tokens.size()) return false;
            if (!m_large_mask.has_value()) {
                const std::uint64_t bit = 1ULL << idx;
                if ((m_inline_mask & bit) != 0ULL) return false;
                m_inline_mask |= bit;
            } else {
                if (m_large_mask->test(idx)) return false;
                m_large_mask->set(idx);
            }
            ++m_consumed_count;
            if (idx == m_cursor) {
                advance_cursor();
            }
            return true;
        }

        /// O(1) 抽离任意位置的未消费 token 并返回其 ArgValue
        [[nodiscard]] inline ArgValue take_at(std::size_t idx) noexcept {
            if (!consume_at(idx)) {
                return ArgValue::none();
            }
            return ArgValue(m_tokens[idx]);
        }

        /// 查找 >= from 的首个未消费下标（不存在返回 total_size()）
        [[nodiscard]] inline std::size_t next_unconsumed_from(std::size_t from) const noexcept {
            const std::size_t n = m_tokens.size();
            if (from >= n) return n;
            if (!m_large_mask.has_value()) {
                const std::uint64_t valid_mask = (n == 64) ? ~0ULL : ((1ULL << n) - 1ULL);
                const std::uint64_t avail = (~m_inline_mask) & valid_mask & (~0ULL << from);
                if (avail == 0ULL) return n;
                return static_cast<std::size_t>(std::countr_zero(avail));
            }
            if (auto hit = m_large_mask->find_next_0(from, n)) {
                return *hit;
            }
            return n;
        }

        [[nodiscard]] inline bool empty() const noexcept {
            return m_consumed_count >= m_tokens.size();
        }

        [[nodiscard]] inline std::size_t remaining_count() const noexcept {
            return m_tokens.size() - m_consumed_count;
        }

        [[nodiscard]] inline std::size_t cursor_index() const noexcept {
            return m_cursor;
        }

        /// 预读当前游标处的未消费 token（不推进）
        [[nodiscard]] inline ArgValue peek() const noexcept {
            if (m_cursor >= m_tokens.size()) {
                return ArgValue::none();
            }
            return ArgValue(m_tokens[m_cursor]);
        }

        /// 预读当前游标起第 offset 个未消费 token（offset=0 等价于 peek()）
        [[nodiscard]] inline ArgValue peek_n(std::size_t offset) const noexcept {
            std::size_t idx = m_cursor;
            for (std::size_t step = 0; step < offset; ++step) {
                if (idx >= m_tokens.size()) return ArgValue::none();
                idx = next_unconsumed_from(idx + 1);
            }
            if (idx >= m_tokens.size()) return ArgValue::none();
            return ArgValue(m_tokens[idx]);
        }

        /// 消费并返回当前游标处的 token
        [[nodiscard]] inline ArgValue next() noexcept {
            if (m_cursor >= m_tokens.size()) {
                return ArgValue::none();
            }
            const std::size_t idx = m_cursor;
            consume_at(idx);
            return ArgValue(m_tokens[idx]);
        }

        /// 若当前 token 等于 expected 则消费并返回 true
        [[nodiscard]] inline bool consume_if(std::string_view expected) noexcept {
            if (m_cursor < m_tokens.size() && m_tokens[m_cursor] == expected) {
                consume_at(m_cursor);
                return true;
            }
            return false;
        }

        /// 保存事务快照
        [[nodiscard]] inline Checkpoint checkpoint() const {
            Checkpoint cp { .cursor = m_cursor, .inline_mask = m_inline_mask, .large_mask = std::nullopt };
            if (m_large_mask.has_value()) {
                cp.large_mask.emplace(*m_large_mask);
            }
            return cp;
        }

        /// 回滚到指定事务快照
        inline void rollback(const Checkpoint& cp) {
            m_cursor = cp.cursor;
            m_inline_mask = cp.inline_mask;
            if (cp.large_mask.has_value()) {
                m_large_mask.emplace(*cp.large_mask);
                m_consumed_count = m_large_mask->count_1();
            } else {
                m_large_mask.reset();
                m_consumed_count = static_cast<std::size_t>(std::popcount(m_inline_mask));
            }
        }

        /// 迭代遍历所有未消费 token：`fn(std::size_t idx, std::string_view tok)`
        template<class Fn>
        inline void for_each_remaining(Fn&& fn) const {
            for (std::size_t idx = next_unconsumed_from(0); idx < m_tokens.size(); idx = next_unconsumed_from(idx + 1)) {
                fn(idx, m_tokens[idx]);
            }
        }

        /// 将所有未消费 token 收集到输出向量中（保持原始相对顺序）
        inline void collect_remains(std::pmr::vector<std::string_view>& out) const {
            out.clear();
            out.reserve(remaining_count());
            for_each_remaining([&](std::size_t, std::string_view sv) {
                out.push_back(sv);
            });
        }

        [[nodiscard]] inline std::span<const std::string_view> raw_tokens() const noexcept {
            return m_tokens;
        }

    private:
        inline void advance_cursor() noexcept {
            m_cursor = next_unconsumed_from(m_cursor);
        }

        std::span<const std::string_view> m_tokens;
        std::pmr::memory_resource* m_mem { std::pmr::get_default_resource() };
        std::size_t m_cursor { 0 };
        std::size_t m_consumed_count { 0 };
        std::uint64_t m_inline_mask { 0 };
        std::optional<BitSet> m_large_mask;
    };

    /// PMR 命令行词法解析器：支持单/双引号、反斜杠转义、空引号与 (argc, argv) 装载
    struct TokenParser {
        std::pmr::memory_resource* resource;
        std::pmr::string head;
        std::pmr::string arg_full;
        std::pmr::vector<std::pmr::string> tokens;
        std::pmr::vector<std::string_view> token_views;

        explicit TokenParser(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
            : resource(mem)
            , head(mem)
            , arg_full(mem)
            , tokens(mem)
            , token_views(mem) {}

        /// 解析完整命令行字符串；若引号未闭合则经由 Reporter 上报 ErrorParser::UnterminatedQuote 并返回 false
        bool parse(std::string_view cmd, Reporter rep = Reporter::silent());

        /// 从 main(argc, argv) 装载（skip_program_name=true 时自动剥离 argv[0]）
        void from_args(int argc, const char* const argv[], bool skip_program_name = false);

        [[nodiscard]] inline bool empty() const noexcept { return tokens.empty(); }
        [[nodiscard]] inline std::size_t size() const noexcept { return tokens.size(); }

        [[nodiscard]] inline bool match(std::string_view chead) const noexcept {
            return chead == head;
        }

        [[nodiscard]] inline bool match(std::span<const std::string_view> cheads) const noexcept {
            for (auto h : cheads) {
                if (h == head) return true;
            }
            return false;
        }

        [[nodiscard]] inline bool match(std::initializer_list<std::string_view> cheads) const noexcept {
            return match(std::span(cheads.begin(), cheads.end()));
        }

        /// 生成覆盖全部 token 的零拷贝 TokenStream（若 skip_head=true 则跳过 tokens[0]）
        [[nodiscard]] inline TokenStream stream(bool skip_head = false) const {
            if (skip_head && !token_views.empty()) {
                return TokenStream(std::span<const std::string_view>(token_views).subspan(1), resource);
            }
            return TokenStream(std::span<const std::string_view>(token_views), resource);
        }

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            std::format_to(std::back_inserter(ctx.cache_str), "TokenParser(head=\"{}\", tokens={})", head, tokens.size());
            return std::move(ctx);
        }

    private:
        void rebuild_views();
    };

} // namespace alib0

template<>
struct std::formatter<alib0::ArgValue, char> : std::formatter<std::string_view, char> {
    auto format(const alib0::ArgValue& v, std::format_context& ctx) const {
        return std::formatter<std::string_view, char>::format(v.valid() ? v.as_string_view() : "<invalid>", ctx);
    }
};

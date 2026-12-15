#pragma once

#include <alib0/io/context.h>

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <span>
#include <string>
#include <string_view>

namespace alib0::internal {

    /// 无回溯前向字节流读取器：统一封装 string_view 内存切片与 IOContext 分页迭代器
    class ByteStreamReader {
    public:
        inline explicit ByteStreamReader(std::string_view sv) noexcept
            : m_cur(reinterpret_cast<const std::byte*>(sv.data()), sv.size())
            , m_pos(0)
            , m_paged(false) {}

        inline explicit ByteStreamReader(
            IOContext& ctx,
            std::size_t page_size = io_default_page_size,
            std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
            Reporter rep = Reporter()
        )
            : m_paged(true)
            , m_it(ctx.pages(page_size, mr, rep).begin()) {
            load_page();
        }

        [[nodiscard]] inline bool eof() const noexcept {
            return m_pos >= m_cur.size();
        }

        [[nodiscard]] inline char peek() const noexcept {
            return eof() ? '\0' : static_cast<char>(m_cur[m_pos]);
        }

        inline char get() {
            if (eof()) {
                return '\0';
            }
            const char ch = static_cast<char>(m_cur[m_pos++]);
            if (ch == '\n') {
                ++m_line;
                m_col = 1;
            } else {
                ++m_col;
            }
            if (m_pos >= m_cur.size() && m_paged) {
                ++m_it;
                load_page();
            }
            return ch;
        }

        [[nodiscard]] inline std::size_t line() const noexcept { return m_line; }
        [[nodiscard]] inline std::size_t col() const noexcept { return m_col; }

    private:
        inline void load_page() {
            m_pos = 0;
            if (!m_it.at_end()) {
                m_cur = *m_it;
            } else {
                m_cur = {};
            }
        }

        std::span<const std::byte> m_cur {};
        std::size_t m_pos = 0;
        std::size_t m_line = 1;
        std::size_t m_col = 1;
        bool m_paged = false;
        IOPageIterator m_it {};
    };

    /// 带 16KiB 缓冲的输出槽：统一封装直接追加到 pmr::string 与分块写入 IOContext
    class BufferedDumpSink {
    public:
        static constexpr std::size_t kFlushThreshold = 16 * 1024;

        inline explicit BufferedDumpSink(std::pmr::string& target) noexcept
            : m_target(&target) {}

        inline explicit BufferedDumpSink(IOContext& ctx, Reporter rep = Reporter())
            : m_ctx(&ctx), m_rep(rep) {
            m_buf.reserve(kFlushThreshold);
        }

        inline void push(char c) {
            if (m_target != nullptr) {
                m_target->push_back(c);
                return;
            }
            m_buf.push_back(c);
            if (m_buf.size() >= kFlushThreshold) {
                flush();
            }
        }

        inline void append(std::string_view sv) {
            if (sv.empty()) {
                return;
            }
            if (m_target != nullptr) {
                m_target->append(sv);
                return;
            }
            if (m_buf.size() + sv.size() >= kFlushThreshold) {
                flush();
                if (sv.size() >= kFlushThreshold) {
                    if (!m_ctx->write_all(sv, m_rep)) {
                        m_ok = false;
                    }
                    return;
                }
            }
            m_buf.append(sv);
        }

        inline void append_repeat(char c, std::size_t count) {
            if (count == 0) {
                return;
            }
            if (m_target != nullptr) {
                m_target->append(count, c);
                return;
            }
            m_buf.append(count, c);
            if (m_buf.size() >= kFlushThreshold) {
                flush();
            }
        }

        inline bool flush() {
            if (m_ctx != nullptr && !m_buf.empty()) {
                if (!m_ctx->write_all(std::string_view(m_buf), m_rep)) {
                    m_ok = false;
                }
                m_buf.clear();
            }
            return m_ok;
        }

        [[nodiscard]] inline bool ok() const noexcept { return m_ok; }

    private:
        std::pmr::string* m_target = nullptr;
        IOContext* m_ctx = nullptr;
        Reporter m_rep {};
        std::string m_buf;
        bool m_ok = true;
    };

}

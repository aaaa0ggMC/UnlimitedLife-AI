#pragma once

#include <alib0/error.h>
#include <alib0/log/mod.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace alib0 {

    /// 默认敏感信息脱敏替换文案
    constexpr std::string_view log_redact_default_mask = "[REDACTED]";

    /// 级别过滤器（支持原子最小级别阈值或自定义谓词，在 pre_filter 阶段剪枝）
    struct LevelFilter : public LogFilter {
        using PredicateFn = std::move_only_function<bool(int)>;

        std::atomic<int> min_level;

        inline explicit LevelFilter(int min_lvl = static_cast<int>(LogLevel::Info)) noexcept
            : min_level(min_lvl) {}

        inline explicit LevelFilter(LogLevel min_lvl) noexcept
            : min_level(static_cast<int>(min_lvl)) {}

        inline explicit LevelFilter(PredicateFn pred)
            : min_level(static_cast<int>(LogLevel::Trace))
            , m_pred(std::move(pred)) {}

        inline void set_min_level(int lvl) noexcept {
            min_level.store(lvl, std::memory_order_relaxed);
        }

        inline void set_min_level(LogLevel lvl) noexcept {
            set_min_level(static_cast<int>(lvl));
        }

        [[nodiscard]] inline bool pre_filter(
            int level,
            std::string_view,
            const LogMsgConfig&
        ) override {
            if (m_pred) {
                return m_pred(level);
            }
            return level >= min_level.load(std::memory_order_relaxed);
        }

    private:
        PredicateFn m_pred;
    };

    namespace internal {
        struct SimpleRegex;
    }

    /// 正则过滤 / 脱敏器（内置线性时间 Thompson NFA，不使用 std::regex，无 ReDoS 风险）
    struct RegexFilter : public LogFilter {
        enum class Mode : std::uint8_t {
            DropOnMatch, ///< 命中则丢弃日志（pre_filter 阶段剪枝）
            KeepOnMatch, ///< 仅保留命中日志（pre_filter 阶段剪枝）
            MaskInPlace, ///< 广义 Sanitizer：原地 std::memset(mask_char) 覆盖命中区间（零分配）
            Redact       ///< 广义 Sanitizer：将命中子串替换为 replacement 后保留日志
        };

        Mode mode = Mode::DropOnMatch;
        char mask_char = '*';
        std::string replacement { log_redact_default_mask };

        explicit RegexFilter(
            std::string_view pattern,
            Mode m = Mode::DropOnMatch,
            std::string_view replace_with = log_redact_default_mask,
            Reporter rep = Reporter(),
            char mask_ch = '*'
        );
        ~RegexFilter() override;

        RegexFilter(const RegexFilter&) = delete;
        RegexFilter& operator=(const RegexFilter&) = delete;

        [[nodiscard]] bool valid() const noexcept;
        [[nodiscard]] bool matches(std::string_view text) const;

        bool pre_filter(int level, std::string_view raw_message, const LogMsgConfig& cfg) override;
        bool filter(LogRecord& record) override;

    private:
        std::unique_ptr<internal::SimpleRegex> m_regex;
    };

    /// 凭据 / 密钥脱敏过滤器（C++26 #embed 预构建 Aho-Corasick 全状态 DFA 查表，严格 O(N)）
    /// 覆盖常见 API Key（sk- / ghp_ / AKIA / AIza / xoxb- / Bearer）、RSA/EC/OPENSSH PEM 私钥及 KV 密钥字段
    struct CredentialsFilter : public LogFilter {
        enum class Mode : std::uint8_t {
            MaskInPlace, ///< 默认：原地 std::memset(mask_char) 覆盖凭据（零分配、不改变长度）
            Redact,      ///< 替换为定长 mask 文案（如 [REDACTED]，隐藏原长度）
            Drop         ///< 命中凭据直接丢弃整条日志
        };

        Mode mode = Mode::MaskInPlace;
        char mask_char = '*';
        std::string mask { log_redact_default_mask };

        inline explicit CredentialsFilter(
            Mode m = Mode::MaskInPlace,
            char mask_ch = '*',
            std::string_view mask_str = log_redact_default_mask
        ) : mode(m), mask_char(mask_ch), mask(mask_str) {}

        /// 静态高速检测接口（单字节单次 DFA 查表）
        [[nodiscard]] static bool contains_credential(std::string_view text) noexcept;

        /// 原地 std::memset 脱敏（零分配、单遍扫描），返回是否命中并修改
        static bool mask_in_place(char* data, std::size_t len, char mask_ch = '*') noexcept;

        /// 替换式脱敏，若未命中凭据返回 false 且不修改 out
        static bool sanitize(std::string_view text, std::pmr::string& out, std::string_view mask_str);

        bool pre_filter(int level, std::string_view raw_message, const LogMsgConfig& cfg) override;
        bool filter(LogRecord& record) override;
    };

}

#pragma once

#include <alib0/error.h>
#include <alib0/log/mod.h>

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace alib0 {

    /// 默认轮转文件命名格式（{0}: unix 时间戳, {1}: 轮转序号）
    constexpr std::string_view log_rotate_default_fmt = "log_{1}.txt";
    /// 默认轮转文件大小上限（4 MiB）
    constexpr std::uint64_t log_rotate_default_size = 4ULL * 1024ULL * 1024ULL;

    /// Console 专用内联颜色/样式标签构造与合并工具（仅由 ConsoleTarget 解释为 ANSI 转义序列）
    namespace lot {

        /// 标准与亮色 ANSI 16 色枚举（0 表示未指定/默认；与 alib5 保持完全一致并保留 LBlack 别名）
        enum class Color : std::uint8_t {
            None = 0,
            Black = 30, Red = 31, Green = 32, Yellow = 33, Blue = 34, Magenta = 35, Cyan = 36, Gray = 36, White = 37,
            LBlack = 90, LRed = 91, LGreen = 92, LYellow = 93, LBlue = 94, LMagenta = 95, LCyan = 96, LGray = 96, LWhite = 97
        };

        /// ANSI 样式位掩码（bit 0..7 与 alib5 逐位对齐，bit 8 为删除线扩展）
        enum class Style : std::uint16_t {
            None      = 0,
            Bold      = 1u << 0,
            Dim       = 1u << 1,
            Italic    = 1u << 2,
            Underline = 1u << 3,
            Blink     = 1u << 4,
            BlinkFast = 1u << 5,
            Reverse   = 1u << 6,
            Hidden    = 1u << 7,
            Strike    = 1u << 8
        };

        [[nodiscard]] constexpr Style operator|(Style a, Style b) noexcept {
            return static_cast<Style>(static_cast<std::uint16_t>(a) | static_cast<std::uint16_t>(b));
        }

        [[nodiscard]] constexpr Style operator&(Style a, Style b) noexcept {
            return static_cast<Style>(static_cast<std::uint16_t>(a) & static_cast<std::uint16_t>(b));
        }

        /// 构造 Console 颜色/样式 log_tag（fg/bg/style 全为 None 时 payload == 0 表示 RESET）
        [[nodiscard]] inline constexpr log_tag color(
            Color fg,
            Color bg = Color::None,
            Style style = Style::None,
            std::uint16_t cate_id = 0
        ) noexcept {
            if (fg == Color::None && bg == Color::None && style == Style::None) {
                return log_tag(cate_id, 0ULL);
            }
            const std::uint8_t fg_val = static_cast<std::uint8_t>(fg);
            const std::uint8_t bg_val = (bg == Color::None) ? 0u : static_cast<std::uint8_t>(static_cast<std::uint8_t>(bg) + 10u);
            const std::uint64_t payload =
                (static_cast<std::uint64_t>(static_cast<std::uint16_t>(style)) << 16) |
                (static_cast<std::uint64_t>(bg_val) << 8) |
                static_cast<std::uint64_t>(fg_val);
            return log_tag(cate_id, payload);
        }

        /// 构造 Console 样式重置 log_tag
        [[nodiscard]] inline constexpr log_tag reset_color(std::uint16_t cate_id = 0) noexcept {
            return log_tag(cate_id, 0ULL);
        }

        /// Console 颜色标签 payload 合并函数（可供 Table::register_tag_merger 等通用容器注册使用）
        [[nodiscard]] inline constexpr std::uint64_t merge_color_payload(
            std::uint64_t prev_payload,
            std::uint64_t next_payload
        ) noexcept {
            if (next_payload == 0ULL) {
                return 0ULL;
            }
            if (prev_payload == 0ULL) {
                return next_payload;
            }
            const std::uint64_t fg = ((next_payload & 0xFFULL) != 0ULL) ? (next_payload & 0xFFULL) : (prev_payload & 0xFFULL);
            const std::uint64_t bg = (((next_payload >> 8) & 0xFFULL) != 0ULL) ? ((next_payload >> 8) & 0xFFULL) : ((prev_payload >> 8) & 0xFFULL);
            const std::uint64_t st = ((prev_payload >> 16) | (next_payload >> 16)) & 0xFFFFULL;
            return (st << 16) | (bg << 8) | fg;
        }

    } // namespace lot

    /// ConsoleTarget 配置（对齐 alib5 六分段配色方案 + 内联标签渲染）
    struct ConsoleConfig {
        using ColorSchemaFn = std::string_view (*)(const LogRecord& record);

        FILE* stream = stdout;
        bool enable_color = true;
        bool force_color = false; ///< 为 true 时即使非 TTY 也输出 ANSI 颜色
        bool enable_inline_tags = true; ///< 是否将 LogRecord::tags 中的颜色标签渲染为 ANSI 序列
        std::uint16_t color_tag_category = 0; ///< 仅解析该 category 的 LogCustomTag

        /// 六分段配色方案：仅着色各自段并自动复位，不会把正文/表格染成级别颜色
        ColorSchemaFn head_color_schema = nullptr;
        ColorSchemaFn body_color_schema = nullptr;
        ColorSchemaFn time_color_schema = nullptr;
        ColorSchemaFn date_color_schema = nullptr;
        ColorSchemaFn thread_id_color_schema = nullptr;
        ColorSchemaFn level_color_schema = &default_level_color_schema;

        static std::string_view default_level_color(int level) noexcept;
        static std::string_view default_level_color_schema(const LogRecord& record) noexcept;
    };

    /// 控制台输出目标（支持 TTY 自动检测 ANSI 分段彩色输出，线程安全）
    struct ConsoleTarget : public LogTarget {
        ConsoleConfig cfg;
        bool support_color = false;

        explicit ConsoleTarget(ConsoleConfig config = ConsoleConfig{});
        explicit ConsoleTarget(FILE* target_stream);

        void write(LogRecord& record) override;
        void flush() override;

        /// 渲染单条日志的彩色字符串（供 ConsoleTarget 与缓冲目标复用）
        static void render_colored(std::string& out, const ConsoleConfig& cfg, LogRecord& record);

    private:
        static std::mutex s_console_mutex;
    };

    /// 内存字符串缓冲控制台目标（保留最近一条渲染后的日志文本，供测试/UI 捕获）
    struct ConsoleBufferTarget : public LogTarget {
        ConsoleConfig cfg;
        bool support_color = true;

        explicit ConsoleBufferTarget(ConsoleConfig config = ConsoleConfig{});

        void write(LogRecord& record) override;
        void flush() override {}

        [[nodiscard]] std::string take();
        [[nodiscard]] std::string last() const;

    private:
        mutable std::mutex m_mutex;
        std::string m_last;
    };

    /// 单文件输出目标（追加/覆盖、支持借用 FILE*、集成 alib0::Reporter，线程安全）
    struct FileTarget : public LogTarget {
        FileTarget() noexcept = default;
        explicit FileTarget(
            std::string_view path,
            bool append = true,
            Reporter rep = Reporter()
        );
        explicit FileTarget(FILE* borrowed_stream) noexcept;
        ~FileTarget() override;

        FileTarget(const FileTarget&) = delete;
        FileTarget& operator=(const FileTarget&) = delete;

        bool open(std::string_view path, bool append = true, Reporter rep = Reporter());
        [[nodiscard]] inline bool is_open() const noexcept { return m_file != nullptr; }
        [[nodiscard]] inline std::string_view path() const noexcept { return m_path; }

        void write(LogRecord& record) override;
        void flush() override;
        void close() override;

    private:
        mutable std::mutex m_mutex;
        FILE* m_file = nullptr;
        bool m_owns_file = true;
        std::string m_path;
        Reporter m_reporter { Reporter::Config {
            .abort = Reporter::Config::Skip,
            .exception = Reporter::Config::Skip,
            .output = Reporter::Config::Always,
            .output_target = stderr
        } };
    };

    /// 解析后的轮转日志文件身份信息
    struct RotateFileIdentity {
        std::uint64_t timestamp = 0;
        std::uint64_t rotate_index = 0;
        bool has_timestamp = false;
        bool has_index = false;
        bool is_compressed = false;
    };

    /// 轮转日志文件命名与匹配规则（供 RotateFileTarget 与 extra::RotateFilesManager 共用）
    struct RotateFileNaming {
        std::string prefix {};                   ///< 文件名前缀（为空时匹配目录下所有符合后缀的文件）
        std::string separator { "_" };           ///< 时间戳与轮转序号之间的分隔符（has_timestamp=true 时生效）
        std::string extension { ".log" };        ///< 原始日志后缀
        std::string archive_extension { ".gz" }; ///< 归档压缩后缀（拼接在 extension 之后，如 .log.gz）
        bool include_timestamp = true;           ///< 格式串是否包含 {0} 时间戳

        /// 生成标准化路径格式串（兼容 RotateFileConfig::filepath_fmt）
        [[nodiscard]] inline std::string to_filepath_fmt(std::string_view directory = {}) const {
            std::string out;
            if (!directory.empty()) {
                out.append(directory);
                if (out.back() != '/' && out.back() != '\\') {
                    out.push_back('/');
                }
            }
            out.append(prefix);
            if (include_timestamp) {
                out.append("{0}");
                out.append(separator);
            }
            out.append("{1}");
            out.append(extension);
            return out;
        }

        /// 从 RotateFileConfig::filepath_fmt（如 `"logs/app_{0}_{1}.log"` 或 `"logs/log_{1}.txt"`）反推命名规则
        [[nodiscard]] static inline RotateFileNaming from_filepath_fmt(
            std::string_view filepath_fmt,
            std::string_view archive_ext = ".gz"
        ) {
            RotateFileNaming naming;
            naming.archive_extension.assign(archive_ext);

            const std::size_t slash = filepath_fmt.find_last_of("/\\");
            const std::string_view fname = (slash == std::string_view::npos)
                ? filepath_fmt
                : filepath_fmt.substr(slash + 1);

            const std::size_t p0 = fname.find("{0}");
            const std::size_t p1 = fname.find("{1}");
            if (p0 != std::string_view::npos && p1 != std::string_view::npos && p0 < p1) {
                naming.include_timestamp = true;
                naming.prefix.assign(fname.substr(0, p0));
                naming.separator.assign(fname.substr(p0 + 3, p1 - (p0 + 3)));
                naming.extension.assign(fname.substr(p1 + 3));
            } else if (p1 != std::string_view::npos) {
                naming.include_timestamp = false;
                naming.prefix.assign(fname.substr(0, p1));
                naming.separator.clear();
                naming.extension.assign(fname.substr(p1 + 3));
            } else {
                naming.include_timestamp = false;
                const std::size_t dot = fname.rfind('.');
                if (dot != std::string_view::npos) {
                    naming.extension.assign(fname.substr(dot));
                }
            }
            return naming;
        }

        /// 从 filepath_fmt 提取目录部分（无目录前缀时返回 `"."`）
        [[nodiscard]] static inline std::string directory_from_filepath_fmt(std::string_view filepath_fmt) {
            const std::size_t slash = filepath_fmt.find_last_of("/\\");
            if (slash == std::string_view::npos) {
                return ".";
            }
            if (slash == 0) {
                return "/";
            }
            return std::string(filepath_fmt.substr(0, slash));
        }

        /// 匹配文件名并尝试解析 `(timestamp, rotate_index, is_compressed)`；不匹配返回 nullopt
        [[nodiscard]] inline std::optional<RotateFileIdentity> match(std::string_view filename) const noexcept {
            RotateFileIdentity id {};
            std::string_view body = filename;

            if (!archive_extension.empty() &&
                body.size() > extension.size() + archive_extension.size() &&
                body.ends_with(archive_extension)) {
                const std::string_view without_arch = body.substr(0, body.size() - archive_extension.size());
                if (without_arch.ends_with(extension)) {
                    id.is_compressed = true;
                    body = without_arch.substr(0, without_arch.size() - extension.size());
                } else {
                    return std::nullopt;
                }
            } else if (!extension.empty() && body.ends_with(extension)) {
                id.is_compressed = false;
                body = body.substr(0, body.size() - extension.size());
            } else {
                return std::nullopt;
            }

            if (!prefix.empty()) {
                if (!body.starts_with(prefix)) {
                    return std::nullopt;
                }
                body.remove_prefix(prefix.size());
            }

            if (include_timestamp) {
                std::uint64_t ts = 0;
                const auto r0 = std::from_chars(body.data(), body.data() + body.size(), ts);
                if (r0.ec == std::errc{} && r0.ptr != body.data()) {
                    std::string_view rest(r0.ptr, static_cast<std::size_t>((body.data() + body.size()) - r0.ptr));
                    if (rest.starts_with(separator)) {
                        rest.remove_prefix(separator.size());
                        std::uint64_t idx = 0;
                        const auto r1 = std::from_chars(rest.data(), rest.data() + rest.size(), idx);
                        if (r1.ec == std::errc{} && r1.ptr == rest.data() + rest.size()) {
                            id.timestamp = ts;
                            id.rotate_index = idx;
                            id.has_timestamp = true;
                            id.has_index = true;
                            return id;
                        }
                    }
                }
            } else {
                std::uint64_t idx = 0;
                const auto r1 = std::from_chars(body.data(), body.data() + body.size(), idx);
                if (r1.ec == std::errc{} && r1.ptr == body.data() + body.size()) {
                    id.rotate_index = idx;
                    id.has_index = true;
                    return id;
                }
            }

            // 显式指定 prefix 时必须严格符合数字命名模式；prefix 为空时放宽为按后缀 + mtime 纳管
            if (!prefix.empty()) {
                return std::nullopt;
            }
            return id;
        }
    };

    /// 轮转文件配置
    struct RotateFileConfig {
        /// 文件路径格式：{0} = unix 时间戳，{1} = 轮转序号（从 0 起）
        std::string filepath_fmt { log_rotate_default_fmt };
        /// 单文件大小上限（字节，0 表示不按大小轮转）
        std::uint64_t rotate_size = log_rotate_default_size;
        /// 时间轮转间隔（毫秒，<= 0 表示不按时间轮转）
        std::int64_t rotate_time_ms = -1;
        /// 是否以追加模式打开
        bool append = true;
    };

    /// 按大小/时间自动轮转的文件输出目标（线程安全，失败经由 Reporter 上报且不跳号）
    struct RotateFileTarget : public LogTarget {
        explicit RotateFileTarget(
            RotateFileConfig config = RotateFileConfig{},
            Reporter rep = Reporter()
        );
        ~RotateFileTarget() override;

        RotateFileTarget(const RotateFileTarget&) = delete;
        RotateFileTarget& operator=(const RotateFileTarget&) = delete;

        [[nodiscard]] std::string current_filepath() const;
        [[nodiscard]] std::uint64_t rotate_count() const noexcept;
        [[nodiscard]] std::uint64_t bytes_written() const noexcept;
        [[nodiscard]] bool is_open() const noexcept;

        /// 强制立即轮转到下一个文件
        bool force_rotate(Reporter rep = Reporter());

        void write(LogRecord& record) override;
        void flush() override;
        void close() override;

    private:
        mutable std::mutex m_mutex;
        RotateFileConfig m_config;
        Reporter m_reporter;
        FILE* m_file = nullptr;
        std::uint64_t m_rotate_index = 0;
        std::uint64_t m_bytes_written = 0;
        std::string m_current_path;
        std::timespec m_last_rotate_ts { -1, -1 };

        void close_unlocked() noexcept;
        bool should_rotate_unlocked() noexcept;
        bool open_next_unlocked(Reporter& rep);
    };

    /// 自定义回调输出目标（便于桥接外部系统或编写测试）
    struct CallbackTarget : public LogTarget {
        using CallbackFn = std::move_only_function<void(LogRecord&)>;

        inline explicit CallbackTarget(CallbackFn fn) : m_fn(std::move(fn)) {}

        inline void write(LogRecord& record) override {
            if (m_fn) {
                m_fn(record);
            }
        }

    private:
        CallbackFn m_fn;
    };

}

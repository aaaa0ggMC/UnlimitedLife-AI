#pragma once

#include <alib0/error.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace alib0 {

    struct Entry;
    enum class ErrorIO : std::int64_t;

    /// IOContext 默认异步队列深度
    constexpr std::uint32_t io_default_queue_depth = 64;

    /// 偏移量哨兵：表示沿用并推进内部顺序游标
    constexpr std::uint64_t io_current_offset = ~std::uint64_t{0};

    /// I/O 后端模型
    enum class IOBackend : std::uint8_t {
        Auto = 0,         ///< 按平台自动选择最佳异步后端（失败可回退）
        Std = 1,          ///< 标准 C FILE* (fopen/fread/fwrite/fclose)，同步
        IOUring = 2,      ///< Linux io_uring（内核真异步）
        WinAsync = 3,     ///< Windows Overlapped I/O（内核真异步）
        AsyncWorker = 4,  ///< 跨平台异步工作线程（POSIX/Android pread/pwrite）
        AndroidAsset = 5  ///< Android APK AAssetManager 只读资产后端
    };

    [[nodiscard]] inline constexpr std::string_view io_backend_name(IOBackend b) noexcept {
        switch (b) {
        case IOBackend::Auto:         return "auto";
        case IOBackend::Std:          return "std";
        case IOBackend::IOUring:      return "io_uring";
        case IOBackend::WinAsync:     return "win_async";
        case IOBackend::AsyncWorker:  return "async_worker";
        case IOBackend::AndroidAsset: return "android_asset";
        default:                      return "unknown";
        }
    }

    /// 文件打开模式
    enum class OpenMode : std::uint8_t {
        Read = 0,            ///< 只读打开已存在文件
        Write = 1,           ///< 只写打开（不存在则创建，存在则截断）
        Append = 2,          ///< 追加写打开（不存在则创建）
        ReadWrite = 3,       ///< 读写打开已存在文件（不截断）
        ReadWriteCreate = 4  ///< 读写打开（不存在则创建，存在则截断）
    };

    [[nodiscard]] inline constexpr std::string_view open_mode_name(OpenMode m) noexcept {
        switch (m) {
        case OpenMode::Read:            return "read";
        case OpenMode::Write:           return "write";
        case OpenMode::Append:          return "append";
        case OpenMode::ReadWrite:       return "read_write";
        case OpenMode::ReadWriteCreate: return "read_write_create";
        default:                        return "unknown";
        }
    }

    /// 打开 IOContext 的可选配置
    struct IOOpenOptions {
        OpenMode mode = OpenMode::Read;
        IOBackend backend = IOBackend::Auto;
        std::uint32_t queue_depth = io_default_queue_depth;
        /// 当请求的异步后端在运行期不可用（如容器/安卓 seccomp 拦截 io_uring）时是否允许回退
        bool allow_fallback = true;
        /// Android 平台可选 AAssetManager*（使用 void* 避免公共头文件依赖 NDK 头文件）
        void* android_asset_manager = nullptr;
    };

    /// 单次 I/O 操作类型
    enum class IOOpKind : std::uint8_t {
        None = 0,
        Read = 1,
        Write = 2
    };

    /// 单次 I/O 完成结果
    struct IOResult {
        std::size_t bytes = 0;
        std::int64_t error_code = 0; ///< 对应 ErrorIO 数值（0 表示 ErrorIO::Ok）
        int sys_errno = 0;           ///< 底层平台错误码（errno / GetLastError）
        bool eof = false;            ///< 非空读取返回 0 字节时为 true

        [[nodiscard]] inline constexpr bool ok() const noexcept {
            return error_code == 0;
        }
        [[nodiscard]] inline constexpr explicit operator bool() const noexcept {
            return ok();
        }
        [[nodiscard]] inline constexpr ErrorIO error() const noexcept {
            return static_cast<ErrorIO>(error_code);
        }

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            return std::move(ctx)
                << "IOResult(bytes=" << bytes
                << ", ok=" << (ok() ? "true" : "false")
                << ", eof=" << (eof ? "true" : "false")
                << ", errno=" << sys_errno << ')';
        }
    };

    /// 已提交的 I/O 请求句柄（仅移动，防止重复 fetch）
    struct IORequest {
        static constexpr std::uint32_t invalid_slot = ~std::uint32_t{0};

        std::uint32_t slot = invalid_slot;
        std::uint32_t generation = 0;
        IOOpKind kind = IOOpKind::None;
        bool immediate = false;
        IOResult immediate_result {};

        constexpr IORequest() noexcept = default;
        IORequest(const IORequest&) = delete;
        IORequest& operator=(const IORequest&) = delete;

        inline constexpr IORequest(IORequest&& other) noexcept
            : slot(std::exchange(other.slot, invalid_slot))
            , generation(std::exchange(other.generation, 0))
            , kind(std::exchange(other.kind, IOOpKind::None))
            , immediate(std::exchange(other.immediate, false))
            , immediate_result(std::exchange(other.immediate_result, IOResult{})) {}

        inline constexpr IORequest& operator=(IORequest&& other) noexcept {
            if (this == &other) {
                return *this;
            }
            slot = std::exchange(other.slot, invalid_slot);
            generation = std::exchange(other.generation, 0);
            kind = std::exchange(other.kind, IOOpKind::None);
            immediate = std::exchange(other.immediate, false);
            immediate_result = std::exchange(other.immediate_result, IOResult{});
            return *this;
        }

        [[nodiscard]] inline constexpr bool valid() const noexcept {
            return kind != IOOpKind::None && (immediate || slot != invalid_slot);
        }
        [[nodiscard]] inline constexpr explicit operator bool() const noexcept {
            return valid();
        }
        [[nodiscard]] inline constexpr bool is_immediate() const noexcept {
            return immediate;
        }

        inline constexpr void reset() noexcept {
            slot = invalid_slot;
            generation = 0;
            kind = IOOpKind::None;
            immediate = false;
            immediate_result = {};
        }
    };

    /// 文件读写上下文（通过 Entry::open 产生，支持同步与多平台异步后端）
    class IOContext {
    public:
        IOContext() noexcept;
        ~IOContext();

        IOContext(const IOContext&) = delete;
        IOContext& operator=(const IOContext&) = delete;

        IOContext(IOContext&& other) noexcept;
        IOContext& operator=(IOContext&& other) noexcept;

        /// 通过 Entry 打开读写上下文
        [[nodiscard]] static IOContext open(
            const Entry& entry,
            const IOOpenOptions& opts = IOOpenOptions{},
            Reporter rep = Reporter()
        );

        [[nodiscard]] bool is_open() const noexcept;
        [[nodiscard]] inline explicit operator bool() const noexcept { return is_open(); }

        [[nodiscard]] IOBackend backend() const noexcept;
        [[nodiscard]] OpenMode mode() const noexcept;
        [[nodiscard]] bool is_async() const noexcept;
        [[nodiscard]] std::string_view path() const noexcept;

        /// 查询当前打开文件的字节大小
        [[nodiscard]] std::optional<std::uint64_t> size(Reporter rep = Reporter()) const;

        /// 顺序读写游标查询/设置
        [[nodiscard]] std::uint64_t cursor() const noexcept;
        void seek(std::uint64_t offset) noexcept;

        /// 当前仍在执行中的异步请求数量（同步后端恒为 0）
        [[nodiscard]] std::size_t pending_count() const noexcept;

        /// 发起读操作（同步后端立即执行；异步后端立即提交至内核/工作线程，不阻塞）
        [[nodiscard]] IORequest read(
            std::span<std::byte> buf,
            std::uint64_t offset = io_current_offset,
            Reporter rep = Reporter()
        );

        /// 发起写操作（同步后端立即执行；异步后端立即提交至内核/工作线程，不阻塞）
        [[nodiscard]] IORequest write(
            std::span<const std::byte> data,
            std::uint64_t offset = io_current_offset,
            Reporter rep = Reporter()
        );

        [[nodiscard]] inline IORequest write(
            std::string_view text,
            std::uint64_t offset = io_current_offset,
            Reporter rep = Reporter()
        ) {
            return write(
                std::span<const std::byte>(
                    reinterpret_cast<const std::byte*>(text.data()),
                    text.size()
                ),
                offset,
                rep
            );
        }

        /// 阻塞获取请求结果（对症下药：同步后端零开销直接返回；异步后端等待内核/线程完成）
        [[nodiscard]] IOResult fetch(IORequest& req, Reporter rep = Reporter());

        /// 非阻塞尝试获取请求结果（对症下药：同步后端立即返回；异步后端非阻塞轮询，未完成返回 nullopt）
        [[nodiscard]] std::optional<IOResult> try_fetch(IORequest& req, Reporter rep = Reporter());

        /// 非阻塞收割已完成的异步事件（返回本次收割数量）
        std::size_t poll(Reporter rep = Reporter());

        /// 阻塞等待所有在途异步请求完成
        void wait_all(Reporter rep = Reporter());

        /// 刷盘（fflush / fsync / FlushFileBuffers）
        bool flush(Reporter rep = Reporter());

        /// 显式关闭（会先等待所有在途请求完成）
        void close(Reporter rep = Reporter());

        /// 便捷整文件读取（二进制）
        [[nodiscard]] std::optional<std::pmr::vector<std::byte>> read_all_bytes(
            std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
            Reporter rep = Reporter()
        );

        /// 便捷整文件读取（文本）
        [[nodiscard]] std::optional<std::pmr::string> read_all_text(
            std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
            Reporter rep = Reporter()
        );

        /// 便捷整块写入（循环写完所有字节）
        bool write_all(std::span<const std::byte> data, Reporter rep = Reporter());

        inline bool write_all(std::string_view text, Reporter rep = Reporter()) {
            return write_all(
                std::span<const std::byte>(
                    reinterpret_cast<const std::byte*>(text.data()),
                    text.size()
                ),
                rep
            );
        }

        /// Duck-typed SelfForward：不依赖任何 log 头文件
        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            return std::move(ctx)
                << "IOContext(path=\"" << path()
                << "\", backend=" << io_backend_name(backend())
                << ", mode=" << open_mode_name(mode())
                << ", open=" << (is_open() ? "true" : "false") << ')';
        }

    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };

}

template<>
struct std::formatter<alib0::IOResult, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) {
        return ctx.begin();
    }

    template<class FmtContext>
    typename FmtContext::iterator format(const alib0::IOResult& r, FmtContext& ctx) const {
        return std::format_to(
            ctx.out(),
            "IOResult(bytes={}, ok={}, eof={}, errno={})",
            r.bytes,
            r.ok(),
            r.eof,
            r.sys_errno
        );
    }
};

template<>
struct std::formatter<alib0::IOContext, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) {
        return ctx.begin();
    }

    template<class FmtContext>
    typename FmtContext::iterator format(const alib0::IOContext& io, FmtContext& ctx) const {
        return std::format_to(
            ctx.out(),
            "IOContext(path=\"{}\", backend={}, mode={}, open={})",
            io.path(),
            alib0::io_backend_name(io.backend()),
            alib0::open_mode_name(io.mode()),
            io.is_open()
        );
    }
};

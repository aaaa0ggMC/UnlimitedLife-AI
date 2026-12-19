#pragma once

#include <alib0/error.h>
#include <alib0/reflect.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <limits>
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

    /// IOContext 分页迭代默认页大小（64 KiB）
    constexpr std::size_t io_default_page_size = 64 * 1024;

    /// IOBackend::Mixed 切换异步后端的文件大小阈值（256 KiB：小文件走 Std 省去内核队列建拆开销，大文件走 Auto 异步）
    constexpr std::uint64_t io_mixed_async_threshold = 256 * 1024;

    /// 偏移量哨兵：表示沿用并推进内部顺序游标
    constexpr std::uint64_t io_current_offset = ~std::uint64_t{0};

    /// I/O 后端模型
    enum class IOBackend : std::uint8_t {
        Auto = 0,         ///< 按平台自动选择最佳异步后端（失败可回退）
        Std = 1,          ///< 标准 C FILE* (fopen/fread/fwrite/fclose)，同步
        IOUring = 2,      ///< Linux io_uring（内核真异步）
        WinAsync = 3,     ///< Windows Overlapped I/O（内核真异步）
        AsyncWorker = 4,  ///< 跨平台异步工作线程（POSIX/Android pread/pwrite）
        AndroidAsset = 5, ///< Android APK AAssetManager 只读资产后端
        Mmap = 6,         ///< 操作系统内存映射（POSIX/Android mmap / Windows CreateFileMapping，零拷贝分页）
        Memory = 7,       ///< 内存缓冲后端（支持拥有型 std::pmr::vector<std::byte> 读写，或零拷贝外部只读视图）
        Mixed = 8,        ///< 混合智能后端：只读小文件（<= io_mixed_async_threshold）走 Std 避开异步队列建拆，大文件走 Auto 异步
        Sequential = 9    ///< 未知长度的阻塞顺序输入
    };

    [[nodiscard]] inline constexpr std::string_view io_backend_name(IOBackend b) noexcept {
        return enum_name(b);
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
        return enum_name(m);
    }

    /// 游标定位基准（对齐标准 SEEK_SET / SEEK_CUR / SEEK_END，便于媒体流/二进制解码器对接）
    enum class SeekOrigin : std::uint8_t {
        Begin   = 0,
        Current = 1,
        End     = 2
    };

    /// 打开 IOContext 的可选配置
    struct IOOpenOptions {
        OpenMode mode = OpenMode::Read;
        IOBackend backend = IOBackend::Mixed;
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

    class IOContext;

    /// 轻量值类型异步数据 Future（稳定堆地址防 SSO/移动悬空，析构自动等待在途 I/O）
    template<class BufferT>
    class IODataFuture {
    public:
        IODataFuture() noexcept = default;
        IODataFuture(const IODataFuture&) = delete;
        IODataFuture& operator=(const IODataFuture&) = delete;

        inline IODataFuture(IODataFuture&& other) noexcept
            : m_ctx(std::exchange(other.m_ctx, nullptr))
            , m_buf(std::move(other.m_buf))
            , m_done(std::exchange(other.m_done, 0))
            , m_total(std::exchange(other.m_total, 0))
            , m_req(std::move(other.m_req))
            , m_finished(std::exchange(other.m_finished, true)) {}

        inline IODataFuture& operator=(IODataFuture&& other) noexcept {
            if (this == &other) {
                return *this;
            }
            drain_before_destroy();
            m_ctx = std::exchange(other.m_ctx, nullptr);
            m_buf = std::move(other.m_buf);
            m_done = std::exchange(other.m_done, 0);
            m_total = std::exchange(other.m_total, 0);
            m_req = std::move(other.m_req);
            m_finished = std::exchange(other.m_finished, true);
            return *this;
        }

        inline ~IODataFuture() {
            drain_before_destroy();
        }

        [[nodiscard]] inline bool valid() const noexcept {
            return m_ctx != nullptr && m_buf != nullptr && !m_finished;
        }
        [[nodiscard]] inline explicit operator bool() const noexcept {
            return valid();
        }

        /// 阻塞等待完整数据并返回（自动处理短读续传）
        [[nodiscard]] std::optional<BufferT> get(Reporter rep = Reporter());

        /// 非阻塞尝试获取完整数据（未就绪返回 nullopt）
        [[nodiscard]] std::optional<BufferT> try_get(Reporter rep = Reporter());

    private:
        friend class IOContext;

        inline IODataFuture(
            IOContext* ctx,
            std::unique_ptr<BufferT> buf,
            std::size_t total,
            IORequest&& req
        ) noexcept
            : m_ctx(ctx)
            , m_buf(std::move(buf))
            , m_done(0)
            , m_total(total)
            , m_req(std::move(req))
            , m_finished(false) {}

        void drain_before_destroy() noexcept;

        IOContext* m_ctx = nullptr;
        std::unique_ptr<BufferT> m_buf {};
        std::size_t m_done = 0;
        std::size_t m_total = 0;
        IORequest m_req {};
        bool m_finished = true;
    };

    using IOBytesFuture = IODataFuture<std::pmr::vector<std::byte>>;
    using IOTextFuture = IODataFuture<std::pmr::string>;

    /// 分页迭代器结束哨兵
    struct IOPageSentinel {};

    /// 大文件分页迭代器（Mmap 零拷贝滑动窗口；异步后端双缓冲预取；Std 单缓冲复用）
    class IOPageIterator {
    public:
        using value_type = std::span<const std::byte>;
        using difference_type = std::ptrdiff_t;

        IOPageIterator() noexcept;
        ~IOPageIterator();
        IOPageIterator(const IOPageIterator&) = delete;
        IOPageIterator& operator=(const IOPageIterator&) = delete;
        IOPageIterator(IOPageIterator&& other) noexcept;
        IOPageIterator& operator=(IOPageIterator&& other) noexcept;

        [[nodiscard]] std::span<const std::byte> operator*() const noexcept;
        [[nodiscard]] std::uint64_t offset() const noexcept;
        [[nodiscard]] bool at_end() const noexcept;
        [[nodiscard]] bool failed() const noexcept;

        IOPageIterator& operator++();
        void operator++(int) { ++(*this); }

        [[nodiscard]] inline bool operator==(IOPageSentinel) const noexcept { return at_end(); }
        [[nodiscard]] inline bool operator!=(IOPageSentinel) const noexcept { return !at_end(); }

    private:
        friend class IOContext;
        friend struct IOPageRange;

        struct State;
        std::unique_ptr<State> m_state;

        explicit IOPageIterator(std::unique_ptr<State> state) noexcept;
    };

    /// 分页视图范围（支持 range-for：`for (auto page : ctx.pages(4096))`）
    struct IOPageRange {
        IOContext* ctx = nullptr;
        std::size_t page_size = io_default_page_size;
        std::pmr::memory_resource* mr = std::pmr::get_default_resource();
        Reporter rep {};
        std::size_t maximum_count = std::numeric_limits<std::size_t>::max();

        [[nodiscard]] IOPageIterator begin() const;
        [[nodiscard]] inline IOPageSentinel end() const noexcept { return {}; }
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

        /// 创建拥有型内存读写上下文（底层 std::pmr::vector<std::byte>，支持随机/顺序读写与自动扩容）
        [[nodiscard]] static IOContext from_memory(
            OpenMode mode = OpenMode::ReadWriteCreate,
            std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
            std::string_view virtual_path = "<memory>"
        );

        /// 用已有字节缓冲创建拥有型内存读写上下文（支持 Read / Write / Append / ReadWrite / ReadWriteCreate）
        [[nodiscard]] static IOContext from_memory(
            std::pmr::vector<std::byte> initial_data,
            OpenMode mode = OpenMode::ReadWrite,
            std::string_view virtual_path = "<memory>"
        );

        /// 用共享字节缓冲创建拥有型内存读写上下文（供 Memory Entry 复用同一底层缓冲，写入立即可见）
        [[nodiscard]] static IOContext from_shared_memory(
            std::shared_ptr<std::pmr::vector<std::byte>> shared_buf,
            OpenMode mode = OpenMode::ReadWrite,
            std::string_view virtual_path = "<memory>"
        );

        /// 创建零拷贝只读内存视图上下文（外部缓冲生命周期须覆盖 IOContext）
        [[nodiscard]] static IOContext from_memory_view(
            std::span<const std::byte> view,
            std::string_view virtual_path = "<memory_view>"
        );

        [[nodiscard]] static inline IOContext from_memory_view(
            std::string_view text,
            std::string_view virtual_path = "<memory_view>"
        ) {
            return from_memory_view(
                std::span<const std::byte>(
                    reinterpret_cast<const std::byte*>(text.data()),
                    text.size()
                ),
                virtual_path
            );
        }

        /// 持有阻塞读取回调；成功返回实际字节数（允许短读，0 表示 EOF），失败设置 error_code。
        /// 仅支持从当前游标读取，不支持 size() 或定位。
        [[nodiscard]] static IOContext from_stream(
            std::move_only_function<IOResult(std::span<std::byte>)> reader,
            std::string_view virtual_path = "<stream>"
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
        [[nodiscard]] inline std::uint64_t tell() const noexcept { return cursor(); }
        void seek(std::uint64_t offset) noexcept;
        /// 显式带基准与越界校验的游标定位（成功返回新绝对偏移，未打开或下溢/溢出时通过 Reporter 报错并返回 nullopt）
        [[nodiscard]] std::optional<std::uint64_t> seek(
            std::int64_t offset,
            SeekOrigin origin,
            Reporter rep = Reporter()
        );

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

        /// 内存映射/内存缓冲只读视图（IOBackend::Mmap 与 IOBackend::Memory 有效，零拷贝直接访问底层字节）
        [[nodiscard]] std::span<const std::byte> mapped_span() const noexcept;
        [[nodiscard]] std::span<std::byte> mapped_mut_span() noexcept;

        /// 内存缓冲便捷视图与所有权操作（仅 IOBackend::Memory 有效）
        [[nodiscard]] inline std::span<const std::byte> memory_span() const noexcept {
            return mapped_span();
        }
        [[nodiscard]] inline std::string_view memory_text() const noexcept {
            const auto sp = mapped_span();
            return sp.empty()
                ? std::string_view{}
                : std::string_view(reinterpret_cast<const char*>(sp.data()), sp.size());
        }
        /// 移出拥有的底层缓冲（仅拥有型 IOBackend::Memory 有效；移出后缓冲清空、游标归零）
        [[nodiscard]] std::optional<std::pmr::vector<std::byte>> take_memory();
        /// 清空拥有型内存缓冲并归零游标（保留已分配容量便于复用）
        void clear_memory() noexcept;
        /// 设置/查询拥有型内存缓冲最大字节上限（0 表示仅受容器 max_size 限制）
        void set_memory_limit(std::size_t max_bytes) noexcept;
        [[nodiscard]] std::size_t memory_limit() const noexcept;

        /// 显式关闭（会先等待所有在途请求完成）
        void close(Reporter rep = Reporter());

        /// 核心整文件读取（保证拿到完整数据：异步后端自动提交并等待完成，同步/Mmap 直接读取）
        [[nodiscard]] inline std::optional<std::pmr::vector<std::byte>> get(
            Reporter rep = Reporter(),
            std::pmr::memory_resource* mr = std::pmr::get_default_resource()
        ) {
            return read_all_bytes(rep, mr);
        }

        [[nodiscard]] inline std::optional<std::pmr::string> get_text(
            Reporter rep = Reporter(),
            std::pmr::memory_resource* mr = std::pmr::get_default_resource()
        ) {
            return read_all_text(rep, mr);
        }

        /// 异步尝试获取整文件 Future（仅异步后端返回有值 Future；同步/Mmap 后端返回 nullopt）
        [[nodiscard]] std::optional<IOBytesFuture> try_get_async(
            Reporter rep = Reporter(),
            std::pmr::memory_resource* mr = std::pmr::get_default_resource()
        );

        [[nodiscard]] std::optional<IOTextFuture> try_get_text_async(
            Reporter rep = Reporter(),
            std::pmr::memory_resource* mr = std::pmr::get_default_resource()
        );

        /// 分页流式遍历（不将整个大文件载入内存；Mmap 零拷贝、异步后端双缓冲预取）
        /// maximum_count 为总字节上限，默认读至 EOF，0 不读取。顺序流从当前游标开始，页偏移相对此次遍历起点。
        [[nodiscard]] inline IOPageRange pages(
            std::size_t page_size = io_default_page_size,
            Reporter rep = Reporter(),
            std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
            std::size_t maximum_count = std::numeric_limits<std::size_t>::max()
        ) {
            return IOPageRange{this, page_size, mr, rep, maximum_count};
        }

        [[nodiscard]] inline IOPageIterator begin() { return pages().begin(); }
        [[nodiscard]] inline IOPageSentinel end() noexcept { return {}; }

        /// 便捷整文件读取（二进制）
        [[nodiscard]] std::optional<std::pmr::vector<std::byte>> read_all_bytes(
            Reporter rep = Reporter(),
            std::pmr::memory_resource* mr = std::pmr::get_default_resource()
        );

        /// 便捷整文件读取（文本）
        [[nodiscard]] std::optional<std::pmr::string> read_all_text(
            Reporter rep = Reporter(),
            std::pmr::memory_resource* mr = std::pmr::get_default_resource()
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

    // ==================== IODataFuture Template Implementation ====================

    template<class BufferT>
    inline void IODataFuture<BufferT>::drain_before_destroy() noexcept {
        if (m_ctx != nullptr && m_req.valid()) {
            (void)m_ctx->fetch(m_req, Reporter::silent());
        }
        m_finished = true;
    }

    template<class BufferT>
    inline std::optional<BufferT> IODataFuture<BufferT>::get(Reporter rep) {
        if (!valid()) {
            return std::nullopt;
        }
        while (m_done < m_total) {
            if (!m_req.valid()) {
                auto span = std::span<std::byte>(
                    reinterpret_cast<std::byte*>(m_buf->data() + m_done),
                    m_total - m_done
                );
                m_req = m_ctx->read(span, m_done, rep);
            }
            const auto res = m_ctx->fetch(m_req, rep);
            if (!res.ok()) {
                m_finished = true;
                return std::nullopt;
            }
            if (res.bytes == 0) {
                m_buf->resize(m_done);
                break;
            }
            m_done += res.bytes;
        }
        m_finished = true;
        return std::move(*m_buf);
    }

    template<class BufferT>
    inline std::optional<BufferT> IODataFuture<BufferT>::try_get(Reporter rep) {
        if (!valid()) {
            return std::nullopt;
        }
        if (m_done >= m_total) {
            m_finished = true;
            return std::move(*m_buf);
        }
        if (m_req.valid()) {
            auto opt = m_ctx->try_fetch(m_req, rep);
            if (!opt.has_value()) {
                return std::nullopt;
            }
            if (!opt->ok()) {
                m_finished = true;
                return std::nullopt;
            }
            if (opt->bytes == 0) {
                m_buf->resize(m_done);
                m_finished = true;
                return std::move(*m_buf);
            }
            m_done += opt->bytes;
        }
        if (m_done >= m_total) {
            m_finished = true;
            return std::move(*m_buf);
        }
        // 短读续传：提交下一段异步读并返回 nullopt 等待下一次轮询
        auto span = std::span<std::byte>(
            reinterpret_cast<std::byte*>(m_buf->data() + m_done),
            m_total - m_done
        );
        m_req = m_ctx->read(span, m_done, rep);
        return std::nullopt;
    }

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

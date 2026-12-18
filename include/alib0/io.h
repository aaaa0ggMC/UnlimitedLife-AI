#pragma once

#include <alib0/error.h>
#include <alib0/storage/string_hash.h>
#include <alib0/io/context.h>
#include <alib0/reflect.h>
#include <alib0/storage/hash_map.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <initializer_list>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace alib0 {

#if defined(_WIN32)
    constexpr char io_path_sep = '\\';
#else
    constexpr char io_path_sep = '/';
#endif

    /// IO 模块错误码（以 ErrorXX 命名便于补全）
    enum class ErrorIO : std::int64_t {
        Ok = 0,
        NotFound = 4001,
        NotDirectory = 4002,
        FilesystemError = 4003,
        InvalidArgument = 4004,
        OpenFailed = 4005,
        NotOpen = 4006,
        BackendUnavailable = 4007,
        ReadFailed = 4008,
        WriteFailed = 4009,
        FlushFailed = 4010,
        InvalidRequest = 4011,
        UnsupportedOperation = 4012
    };

    /// 文件系统条目类型（对齐 std::filesystem::file_type）
    enum class EntryType : std::int8_t {
        NotFound  = -1,
        None      = 0,
        Regular   = 1,
        Directory = 2,
        Symlink   = 3,
        Block     = 4,
        Character = 5,
        Fifo      = 6,
        Socket    = 7,
        Unknown   = 8
    };

    [[nodiscard]] inline constexpr std::string_view entry_type_name(EntryType t) noexcept {
        return enum_name(t);
    }

    /// Entry 数据来源媒介
    enum class EntrySource : std::uint8_t {
        Disk = 0,   ///< 本地文件系统路径
        Memory = 1  ///< 内存缓冲（拥有型 pmr::vector<byte> 或零拷贝外部视图）
    };

    [[nodiscard]] inline constexpr std::string_view entry_source_name(EntrySource s) noexcept {
        return enum_name(s);
    }

    struct Entry;
    struct TraverseConfig;
    struct TraverseData;
    namespace internal { struct ZipImport; }

    /// 持有延迟归档的读取会话。可复用；挂载、clear 和析构需由调用者串行管理。
    /// clear 后已加载的内存文件独立可用，未加载的文件再次读取将报告 NotOpen。
    class ArchiveContext {
    public:
        ArchiveContext() = default;
        ArchiveContext(const ArchiveContext&) = delete;
        ArchiveContext& operator=(const ArchiveContext&) = delete;
        [[nodiscard]] std::size_t size() const noexcept { return archives.size(); }
        [[nodiscard]] bool empty() const noexcept { return archives.empty(); }
        void clear() noexcept { archives.clear(); }
    private:
        friend struct internal::ZipImport;
        // 仅持有会话，各格式的加载器使用类型化弱引用。
        std::vector<std::shared_ptr<void>> archives;
    };

    /// Entry 传输策略 Concept（零虚函数，可扩展 Raw / Tar / Zip / Zstd / Encrypt 等）
    template<class M>
    concept IsTransferMethod = requires(const M& m, const Entry& src, Entry& dst, Reporter rep) {
        { m.transfer(src, dst, rep) } -> std::same_as<bool>;
    };

    namespace transfer {

        /// 默认原样流式传输策略（支持 Disk <-> Disk、Disk <-> Memory、Memory <-> Memory 及目录迭代拷贝）
        struct Raw {
            std::size_t chunk_size = io_default_page_size;
            bool overwrite = true;

            [[nodiscard]] bool transfer(const Entry& src, Entry& dst, Reporter rep = Reporter()) const;
        };

        template<bool TarEnabled, bool GzipEnabled>
        struct Archive {
            int gzip_level = 6;
            std::size_t chunk_size = io_default_page_size;
            bool overwrite = true;
            [[nodiscard]] bool transfer(const Entry& src, Entry& dst, Reporter rep = {}) const;
        };

        using Tar = Archive<true, false>;
        using Gzip = Archive<false, true>;
        using TarGz = Archive<true, true>;

        /// 每个 ZIP 的预算，按声明的未压缩大小计算。节点数包含隐式父目录。
        struct ZipLimits {
            std::size_t max_nodes = 100'000;
            std::uint64_t max_file_size = 512ull << 20;
            std::uint64_t max_total_size = 4ull << 30;
            std::size_t max_index_size = 64u << 20;
        };

        /// ZIP/JAR → 空内存目录。保持源数据不变，MemoryView 的外部字节由调用者保活。
        struct UnzipLazy {
            ArchiveContext& context;
            ZipLimits limits {};
            [[nodiscard]] bool transfer(const Entry& src, Entry& dst, Reporter rep = {}) const;
        };

        /// 校验并解压到空内存目录，或在已有父目录下新建磁盘目录，不保留读取会话。
        struct Unzip {
            ZipLimits limits {};
            [[nodiscard]] bool transfer(const Entry& src, Entry& dst, Reporter rep = {}) const;
        };
    }

    namespace source {
        using Buffer = std::pmr::vector<std::byte>;
        struct Native {
            static Entry load(std::string_view path, Reporter rep = {},
                              std::pmr::memory_resource* mr = std::pmr::get_default_resource());
            static Entry load(std::string_view path, std::pmr::memory_resource* mr, Reporter rep = {});
        };
        struct Memory {
            /// 无参数创建目录；传 Regular 创建空文件，传 Buffer 接管正文。
            static Entry load(Reporter rep = {});
            static Entry load(std::pmr::memory_resource* mr, Reporter rep = {});
            static Entry load(EntryType type, Reporter rep = {});
            static Entry load(EntryType type, std::pmr::memory_resource* mr, Reporter rep = {});
            static Entry load(Buffer data, Reporter rep = {});
        };
        /// 借用外部字节，调用者须保证其生命周期覆盖 Entry 及所有打开的上下文。
        struct MemoryView {
            static Entry load(std::span<const std::byte> data, Reporter rep = {});
            static Entry load(std::string_view text, Reporter rep = {});
        };
        struct LazyMemory {
            using Loader = std::move_only_function<bool(Buffer&, Reporter)>;
            static Entry load(std::optional<std::uint64_t> size, Loader loader, Reporter rep = {});
        };
    }

    namespace native {
        struct Sync { IOContext open(const Entry&, OpenMode, Reporter) const; };
        struct Mmap { IOContext open(const Entry&, OpenMode, Reporter) const; };
        struct Async {
            std::uint32_t queue_depth = io_default_queue_depth;
            IOContext open(const Entry&, OpenMode, Reporter) const;
        };
        struct IOUring {
            std::uint32_t queue_depth = io_default_queue_depth;
            bool allow_fallback = false;
            IOContext open(const Entry&, OpenMode, Reporter) const;
        };
    }

    template<class P>
    concept IsAccessPolicy = requires(const P& policy, const Entry& e, OpenMode mode, Reporter rep) {
        { policy.open(e, mode, rep) } -> std::same_as<IOContext>;
    };

    namespace internal { struct Resource; struct Directory; struct Binding; }

    /// 共享资源句柄。路径与挂载名分离；仅目录按需分配子项缓存。
    struct Entry {
        using SubMap = HashMap<std::pmr::string, Entry, TransparentStringHash, TransparentStringEqual>;
        Entry() noexcept = default;
        Entry(const Entry& other) noexcept : m_resource(other.m_resource), m_binding(other.m_binding) {}
        Entry(Entry&& other) noexcept;
        Entry& operator=(const Entry& other);
        Entry& operator=(Entry&& other);

        [[nodiscard]] std::pmr::memory_resource* get_allocator() const noexcept;
        /// 未挂载时为来源名称，挂载后为该目录项的逻辑名称。磁盘操作使用 native_path()。
        [[nodiscard]] std::string_view path() const noexcept;
        [[nodiscard]] std::string_view native_path() const noexcept;
        /// 沿发起查询的目录关系返回父句柄。根、已释放的父目录返回空，不猜测磁盘路径。
        [[nodiscard]] Entry parent() const noexcept;
        [[nodiscard]] bool same_resource(const Entry& other) const noexcept {
            return m_resource && m_resource == other.m_resource;
        }
        /// 句柄有效不代表原生路径存在。valid/filename/格式化均不产生 IO。
        [[nodiscard]] bool valid() const noexcept;
        [[nodiscard]] bool invalid() const noexcept { return !valid(); }
        [[nodiscard]] explicit operator bool() const noexcept { return valid(); }
        [[nodiscard]] EntryType cached_type() const noexcept;
        [[nodiscard]] EntryType type(Reporter rep = {}) const;
        [[nodiscard]] bool exists(Reporter rep = {}) const;
        [[nodiscard]] bool is_directory(Reporter rep = {}) const { return type(rep) == EntryType::Directory; }
        [[nodiscard]] bool is_regular(Reporter rep = {}) const { return type(rep) == EntryType::Regular; }
        [[nodiscard]] bool is_symlink(Reporter rep = {}) const { return type(rep) == EntryType::Symlink; }
        [[nodiscard]] EntrySource source() const noexcept;
        [[nodiscard]] bool is_memory() const noexcept { return source() == EntrySource::Memory; }
        [[nodiscard]] bool is_disk() const noexcept { return source() == EntrySource::Disk; }
        [[nodiscard]] std::optional<std::filesystem::file_time_type> update_time(Reporter rep = {}) const;
        [[nodiscard]] std::optional<std::uint64_t> size(Reporter rep = {}) const { return file_size(rep); }
        [[nodiscard]] bool is_materialized() const noexcept;
        /// 对延迟内存文件执行加载。失败不发布部分数据，可重试。
        bool materialize(Reporter rep = {}) const;
        /// 只查看已存在的字节，不触发加载。
        [[nodiscard]] std::span<const std::byte> memory_span() const noexcept;

        [[nodiscard]] inline std::string_view memory_text() const noexcept {
            const auto sp = memory_span();
            return sp.empty()
                ? std::string_view{}
                : std::string_view(reinterpret_cast<const char*>(sp.data()), sp.size());
        }

        /// 提取文件名 / 扩展名 / 主干名（零分配 string_view）
        [[nodiscard]] std::string_view filename() const noexcept;
        [[nodiscard]] std::string_view extension() const noexcept;
        [[nodiscard]] std::string_view stem() const noexcept;

        /// 查询文件大小（失败经由 Reporter 上报并返回 nullopt）
        [[nodiscard]] std::optional<std::uint64_t> file_size(Reporter rep = Reporter()) const;

        /// 检查磁盘修改时间是否变化（若变化则同步更新 last_write 并返回 true）
        bool updated(Reporter rep = Reporter());

        /// 刷新自身类型和时间戳；不存在也是成功的探测。类型变化使磁盘子项引用失效。
        bool sync_metadata(Reporter rep = Reporter()) const;
        /// 在使用缓存的磁盘节点执行 IO 前复查原生目录链，不跟随被替换的链接。
        [[nodiscard]] bool check_access(Reporter rep = {}) const;

        /// 强制重新扫描子目录缓存
        void rescan(Reporter rep = Reporter()) const;

        /// 刷新元数据、清除 ignore 并重新扫描磁盘目录。内存目录保留挂载项。
        void sync(Reporter rep = Reporter());

        /// 创建自身（Regular / Directory），自动补齐父目录。已有同类型节点保持原样，不截断文件。
        bool create(EntryType kind, Reporter rep = Reporter());

        /// 在当前目录下逐级创建相对路径。拒绝 ..、绝对路径及穿过软链接或内存树的磁盘挂载点。
        /// 末尾分隔符仅允许用于目录；成功后请重新获取磁盘子项引用。
        bool create(std::string_view rel_path, EntryType kind, Reporter rep = Reporter());

        /// 从当前目录视图中剔除指定子项（不删盘，copy_to / move_to / 遍历均跳过；恢复请调用 sync()）
        void ignore(std::string_view key);
        void ignore(std::initializer_list<std::string_view> keys);
        [[nodiscard]] bool is_ignored_key(std::string_view key) const noexcept;

        /// 显式删除真实文件/目录（或清空内存 Entry）：拒绝删空路径/根目录，软链接只删链接本身不穿透目标
        bool rm(Reporter rep = Reporter());

        /// 按指定 TransferMethod 复制到目标 Entry（默认 transfer::Raw；严格防目录复制到自身子目录）
        template<IsTransferMethod Method = transfer::Raw>
        bool copy_to(
            Entry& dst,
            const Method& method = Method{},
            Reporter rep = Reporter()
        ) const {
            return method.transfer(*this, dst, rep);
        }

        /// 按指定 TransferMethod 移动到目标 Entry（先传输成功再 rm 源；严禁在存在 ignore() 过滤项时整体移动以免丢数据）
        template<IsTransferMethod Method = transfer::Raw>
        bool move_to(
            Entry& dst,
            const Method& method = Method{},
            Reporter rep = Reporter()
        ) {
            if constexpr (std::same_as<Method, transfer::UnzipLazy>) {
                rep.report(ErrorIO::UnsupportedOperation, "UnzipLazy requires copy_to; the archive is still in use");
                return false;
            }
            if (is_directory(rep) && has_ignored()) {
                rep.report(
                    ErrorIO::UnsupportedOperation,
                    "Entry::move_to refused on directory '{}' with active ignore() filters (would delete uncopied entries); use copy_to() or sync() first",
                    path()
                );
                return false;
            }
            if (!method.transfer(*this, dst, rep)) {
                return false;
            }
            return rm(rep);
        }

        [[nodiscard]] std::size_t elements_size(Reporter rep = {}) const;
        [[nodiscard]] const SubMap& children(Reporter rep = {}) const;
        inline auto begin() const { return children().cbegin(); }
        inline auto end() const { return children().cend(); }
        inline auto cbegin() const { return begin(); }
        inline auto cend() const { return end(); }

        /// 懒扫描目录并按直接子项名称查询（严禁 .. / 路径分隔符逃逸）
        [[nodiscard]] const Entry& operator[](std::string_view name) const;
        [[nodiscard]] Entry& operator[](std::string_view name);

        /// 按相对路径探测（磁盘按需缓存；内存逐级查询，不插入缺失节点）
        [[nodiscard]] const Entry& operator()(std::string_view rel_path) const;
        [[nodiscard]] Entry& operator()(std::string_view rel_path);

        /// 由此 Entry 产生 IOContext（自动适配 Disk 与 Memory 来源）
        [[nodiscard]] IOContext open(
            const IOOpenOptions& opts,
            Reporter rep = Reporter()
        ) const;

        [[nodiscard]] inline IOContext open(
            OpenMode mode = OpenMode::Read,
            IOBackend backend = IOBackend::Mixed,
            Reporter rep = Reporter()
        ) const {
            IOOpenOptions opts;
            opts.mode = mode;
            opts.backend = backend;
            return open(opts, rep);
        }

        [[nodiscard]] IOContext open(OpenMode mode, Reporter rep) const {
            return open(mode, IOBackend::Mixed, rep);
        }
        template<IsAccessPolicy P>
        [[nodiscard]] IOContext open(OpenMode mode, const P& policy, Reporter rep = {}) const {
            return policy.open(*this, mode, rep);
        }
        template<IsAccessPolicy P>
        [[nodiscard]] IOContext open(const P& policy, Reporter rep = {}) const {
            return policy.open(*this, OpenMode::Read, rep);
        }

        /// Duck-typed SelfForward：不依赖任何 log 头文件，引入 log.h 后自动对接 StreamedContext
        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            return std::move(ctx)
                << "Entry(path=\"" << path()
                << "\", type=" << entry_type_name(cached_type()) << ')';
        }

        /// 声明一个待写入的磁盘目标路径（拒绝内嵌 NUL 字节；不要求磁盘上已存在）
        [[nodiscard]] static Entry disk_path(
            std::string_view path,
            Reporter rep = Reporter(),
            std::pmr::memory_resource* mr = std::pmr::get_default_resource()
        );

        static const Entry& invalid_entry() noexcept;

    private:
        friend struct source::Native;
        friend struct source::Memory;
        friend struct source::MemoryView;
        friend struct source::LazyMemory;
        friend struct transfer::Raw;
        friend struct internal::ZipImport;
        void adopt_children(Entry& staged);
        friend class IOContext;
        friend Entry load_entry_from_memory(source::Buffer, std::string_view);
        friend Entry load_entry_from_memory_view(std::span<const std::byte>, std::string_view);
        explicit Entry(std::shared_ptr<internal::Resource> resource, std::string_view name = {});
        std::shared_ptr<internal::Resource> m_resource;
        std::shared_ptr<const internal::Binding> m_binding;
        void bind_child(Entry& child, std::string_view name) const;
        // 仅目录容器内的槽位持有；拷贝出容器的句柄不借用父目录生命周期。
        internal::Resource* m_parent = nullptr;
        internal::Directory& directory() const;
        bool has_ignored() const noexcept;
        static Entry& mutable_invalid_entry() noexcept;
        void invalidate_children() const;
        void invalidate_metadata() const noexcept;
        void scan_subs(Reporter rep = {}) const;
    };

    /// 参数（含末尾的可选 Reporter）交由具体来源做重载解析。
    template<class Source = source::Native, class... Args>
        requires requires(Args&&... args) {
            { Source::load(std::forward<Args>(args)...) } -> std::same_as<Entry>;
        }
    [[nodiscard]] inline Entry load_entry(Args&&... args) {
        return Source::load(std::forward<Args>(args)...);
    }

    [[nodiscard]] Entry load_entry_from_memory(source::Buffer data, std::string_view name = {});
    [[nodiscard]] inline Entry load_entry_from_memory(
        std::pmr::memory_resource* mr = std::pmr::get_default_resource(), std::string_view name = {}
    ) {
        return load_entry_from_memory(source::Buffer(mr ? mr : std::pmr::get_default_resource()), name);
    }
    [[nodiscard]] Entry load_entry_from_memory_view(std::span<const std::byte> data, std::string_view name = {});
    [[nodiscard]] inline Entry load_entry_from_memory_view(std::string_view text, std::string_view name = {}) {
        return load_entry_from_memory_view(std::as_bytes(std::span(text)), name);
    }

    /// 目录遍历结果
    struct TraverseData {
        std::pmr::string root_absolute;
        std::pmr::vector<Entry> entries;

        inline explicit TraverseData(std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
            : root_absolute(mr), entries(mr) {}

        [[nodiscard]] inline std::string_view relative_path(const Entry& entry) const noexcept {
            if (entry.path().size() >= root_absolute.size() &&
                std::string_view(entry.path()).starts_with(root_absolute)) {
                return std::string_view(entry.path()).substr(root_absolute.size());
            }
            return std::string_view(entry.path());
        }

        [[nodiscard]] inline std::size_t size() const noexcept { return entries.size(); }
        [[nodiscard]] inline bool empty() const noexcept { return entries.empty(); }
        inline auto begin() noexcept { return entries.begin(); }
        inline auto end() noexcept { return entries.end(); }
        inline auto begin() const noexcept { return entries.cbegin(); }
        inline auto end() const noexcept { return entries.cend(); }
    };

    /// 目录遍历配置
    struct TraverseConfig {
        /// 遍历深度（< 0 表示不限深度，1 表示仅直接子项）
        int depth = -1;
        /// 忽略谓词列表（入参为相对 root_absolute 的路径，返回 true 则跳过且不递归进入）
        std::vector<std::function<bool(std::string_view)>> ignore;
        /// 保留哪些 EntryType（默认仅 Regular）
        std::vector<EntryType> keep { EntryType::Regular };
    };

    /// 按 BFS 层级遍历目录
    [[nodiscard]] TraverseData traverse_files(
        std::string_view root_path,
        const TraverseConfig& cfg = TraverseConfig{},
        Reporter rep = Reporter(),
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    );

}

/// std::formatter 支持
template<>
struct std::formatter<alib0::Entry, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) {
        return ctx.begin();
    }

    template<class FmtContext>
    typename FmtContext::iterator format(const alib0::Entry& e, FmtContext& ctx) const {
        return std::format_to(
            ctx.out(),
            "Entry(path=\"{}\", type={})",
            e.path(),
            alib0::entry_type_name(e.cached_type())
        );
    }
};

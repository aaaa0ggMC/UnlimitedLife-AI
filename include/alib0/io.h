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

        /// 组合式归档/压缩流式传输策略（POSIX ustar Tar + RFC 1952 Gzip，支持任意 bool tar / bool gz 组合）
        /// - tar=false, gz=false : 原样拷贝（等价 Raw）
        /// - tar=true,  gz=false : 纯 POSIX ustar .tar（零外部依赖，支持目录/单文件/内存）
        /// - tar=false, gz=true  : 纯流式 .gz（支持单文件/内存；目录须开启 tar=true）
        /// - tar=true,  gz=true  : 流式 .tar.gz（边打包边压缩，O(1) 恒定内存）
        struct Archive {
            bool tar = true;
            bool gz = true;
            int gzip_level = 6; ///< 压缩级别 1..9（仅 gz=true 生效）
            std::size_t chunk_size = io_default_page_size;
            bool overwrite = true;

            [[nodiscard]] bool transfer(const Entry& src, Entry& dst, Reporter rep = Reporter()) const;
        };

        inline constexpr Archive Tar   { .tar = true,  .gz = false };
        inline constexpr Archive Gzip  { .tar = false, .gz = true  };
        inline constexpr Archive TarGz { .tar = true,  .gz = true  };

    } // namespace transfer

    /// 加载路径元数据快照。路径不存在时静默返回 NotFound，读取/枚举时才报错；非法路径及系统错误立即上报。
    [[nodiscard]] Entry load_entry(
        std::string_view path,
        Reporter rep = Reporter(),
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    );

    /// 创建拥有型内存 Entry（空缓冲，可作为 copy_to / open(Write) 目标）
    [[nodiscard]] Entry load_entry_from_memory(
        std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
        std::string_view virtual_path = "<memory>"
    );

    /// 用已有字节缓冲创建拥有型内存 Entry
    [[nodiscard]] Entry load_entry_from_memory(
        std::pmr::vector<std::byte> data,
        std::string_view virtual_path = "<memory>"
    );

    /// 创建零拷贝只读内存视图 Entry（外部缓冲生命周期须覆盖 Entry 及由其打开的 IOContext）
    [[nodiscard]] Entry load_entry_from_memory_view(
        std::span<const std::byte> view,
        std::string_view virtual_path = "<memory_view>"
    );

    [[nodiscard]] Entry load_entry_from_memory_view(
        std::string_view text,
        std::string_view virtual_path = "<memory_view>"
    );

    /// 文件系统只读元信息核心结构（支持目录懒扫描缓存、透明查找与元数据查询）
    struct Entry {
        using allocator_type = std::pmr::polymorphic_allocator<std::byte>;
        using SubMap = HashMap<
            std::pmr::string,
            Entry,
            TransparentStringHash,
            TransparentStringEqual
        >;

        std::pmr::string path;
        EntryType type = EntryType::NotFound;
        std::filesystem::file_time_type last_write {};

        inline explicit Entry(std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
            : path(mr)
            , m_subs(mr)
            , m_flat_subs(mr)
            , m_ignored(mr) {}

        inline Entry(const allocator_type& alloc) noexcept
            : Entry(alloc.resource()) {}

        inline Entry(const Entry& other)
            : path(other.path)
            , type(other.type)
            , last_write(other.last_write)
            , m_source(other.m_source)
            , m_mem_buf(other.m_mem_buf)
            , m_mem_view_ptr(other.m_mem_view_ptr)
            , m_mem_view_size(other.m_mem_view_size)
            , m_mem_owned(other.m_mem_owned)
            , m_subs(other.m_subs)
            , m_flat_subs(other.m_flat_subs)
            , m_ignored(other.m_ignored)
            , m_scanned(other.m_scanned) {}

        inline Entry(const Entry& other, std::pmr::memory_resource* mr)
            : path(other.path, mr)
            , type(other.type)
            , last_write(other.last_write)
            , m_source(other.m_source)
            , m_mem_buf(other.m_mem_buf)
            , m_mem_view_ptr(other.m_mem_view_ptr)
            , m_mem_view_size(other.m_mem_view_size)
            , m_mem_owned(other.m_mem_owned)
            , m_subs(other.m_subs, mr)
            , m_flat_subs(other.m_flat_subs, mr)
            , m_ignored(other.m_ignored, mr)
            , m_scanned(other.m_scanned) {}

        inline Entry(const Entry& other, const allocator_type& alloc)
            : Entry(other, alloc.resource()) {}

        inline Entry(Entry&& other) noexcept
            : path(std::move(other.path))
            , type(other.type)
            , last_write(other.last_write)
            , m_source(other.m_source)
            , m_mem_buf(std::move(other.m_mem_buf))
            , m_mem_view_ptr(other.m_mem_view_ptr)
            , m_mem_view_size(other.m_mem_view_size)
            , m_mem_owned(other.m_mem_owned)
            , m_subs(std::move(other.m_subs))
            , m_flat_subs(std::move(other.m_flat_subs))
            , m_ignored(std::move(other.m_ignored))
            , m_scanned(other.m_scanned) {}

        inline Entry(Entry&& other, std::pmr::memory_resource* mr)
            : path(std::move(other.path), mr)
            , type(other.type)
            , last_write(other.last_write)
            , m_source(other.m_source)
            , m_mem_buf(std::move(other.m_mem_buf))
            , m_mem_view_ptr(other.m_mem_view_ptr)
            , m_mem_view_size(other.m_mem_view_size)
            , m_mem_owned(other.m_mem_owned)
            , m_subs(std::move(other.m_subs), mr)
            , m_flat_subs(std::move(other.m_flat_subs), mr)
            , m_ignored(std::move(other.m_ignored), mr)
            , m_scanned(other.m_scanned) {}

        inline Entry(Entry&& other, const allocator_type& alloc)
            : Entry(std::move(other), alloc.resource()) {}

        inline Entry& operator=(const Entry& other) {
            if (this == &other) {
                return *this;
            }
            path = other.path;
            type = other.type;
            last_write = other.last_write;
            m_source = other.m_source;
            m_mem_buf = other.m_mem_buf;
            m_mem_view_ptr = other.m_mem_view_ptr;
            m_mem_view_size = other.m_mem_view_size;
            m_mem_owned = other.m_mem_owned;
            m_subs = other.m_subs;
            m_flat_subs = other.m_flat_subs;
            m_ignored = other.m_ignored;
            m_scanned = other.m_scanned;
            return *this;
        }

        inline Entry& operator=(Entry&& other) noexcept {
            if (this == &other) {
                return *this;
            }
            path = std::move(other.path);
            type = other.type;
            last_write = other.last_write;
            m_source = other.m_source;
            m_mem_buf = std::move(other.m_mem_buf);
            m_mem_view_ptr = other.m_mem_view_ptr;
            m_mem_view_size = other.m_mem_view_size;
            m_mem_owned = other.m_mem_owned;
            m_subs = std::move(other.m_subs);
            m_flat_subs = std::move(other.m_flat_subs);
            m_ignored = std::move(other.m_ignored);
            m_scanned = other.m_scanned;
            return *this;
        }

        [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept {
            return path.get_allocator().resource();
        }

        [[nodiscard]] inline bool invalid() const noexcept {
            return type == EntryType::NotFound || path.empty();
        }
        [[nodiscard]] inline bool valid() const noexcept { return !invalid(); }
        [[nodiscard]] inline explicit operator bool() const noexcept { return valid(); }

        [[nodiscard]] inline bool is_directory() const noexcept { return type == EntryType::Directory; }
        [[nodiscard]] inline bool is_regular() const noexcept { return type == EntryType::Regular; }
        [[nodiscard]] inline bool is_symlink() const noexcept { return type == EntryType::Symlink; }
        [[nodiscard]] inline EntrySource source() const noexcept { return m_source; }
        [[nodiscard]] inline bool is_memory() const noexcept { return m_source == EntrySource::Memory; }
        [[nodiscard]] inline bool is_disk() const noexcept { return m_source == EntrySource::Disk; }

        /// 内存 Entry 只读视图（仅 EntrySource::Memory 有效）
        [[nodiscard]] inline std::span<const std::byte> memory_span() const noexcept {
            if (m_source != EntrySource::Memory) {
                return {};
            }
            if (m_mem_owned) {
                return m_mem_buf
                    ? std::span<const std::byte>(m_mem_buf->data(), m_mem_buf->size())
                    : std::span<const std::byte>{};
            }
            return m_mem_view_ptr != nullptr
                ? std::span<const std::byte>(m_mem_view_ptr, m_mem_view_size)
                : std::span<const std::byte>{};
        }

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
        bool sync_metadata(Reporter rep = Reporter());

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
            if (is_directory() && !m_ignored.empty()) {
                rep.report(
                    ErrorIO::UnsupportedOperation,
                    "Entry::move_to refused on directory '{}' with active ignore() filters (would delete uncopied entries); use copy_to() or sync() first",
                    std::string_view(path)
                );
                return false;
            }
            if (!method.transfer(*this, dst, rep)) {
                return false;
            }
            return rm(rep);
        }

        [[nodiscard]] inline std::size_t elements_size(Reporter rep = Reporter()) const {
            scan_subs(rep);
            return m_subs.size();
        }

        inline auto begin() const { scan_subs(); return m_subs.cbegin(); }
        inline auto end() const { if (valid()) scan_subs(); return m_subs.cend(); }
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

        /// Duck-typed SelfForward：不依赖任何 log 头文件，引入 log.h 后自动对接 StreamedContext
        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            return std::move(ctx)
                << "Entry(path=\"" << std::string_view(path)
                << "\", type=" << entry_type_name(type) << ')';
        }

        /// 创建内存虚拟目录（EntrySource::Memory + EntryType::Directory，支持 [] 挂载子项与 copy_to 导出/打包）
        [[nodiscard]] static Entry memory_dir(
            std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
            std::string_view virtual_path = "<memory_dir>"
        );

        /// 声明一个待写入的磁盘目标路径（拒绝内嵌 NUL 字节；不要求磁盘上已存在）
        [[nodiscard]] static Entry disk_path(
            std::string_view path,
            Reporter rep = Reporter(),
            std::pmr::memory_resource* mr = std::pmr::get_default_resource()
        );

        static const Entry& invalid_entry() noexcept;

    private:
        friend Entry load_entry_from_memory(std::pmr::memory_resource*, std::string_view);
        friend Entry load_entry_from_memory(std::pmr::vector<std::byte>, std::string_view);
        friend Entry load_entry_from_memory_view(std::span<const std::byte>, std::string_view);
        friend struct transfer::Raw;
        friend struct transfer::Archive;

        using IgnoredSet = std::pmr::unordered_set<
            std::pmr::string,
            TransparentStringHash,
            TransparentStringEqual
        >;

        EntrySource m_source = EntrySource::Disk;
        std::shared_ptr<std::pmr::vector<std::byte>> m_mem_buf {};
        const std::byte* m_mem_view_ptr = nullptr;
        std::size_t m_mem_view_size = 0;
        bool m_mem_owned = false;

        mutable SubMap m_subs;
        mutable SubMap m_flat_subs;
        IgnoredSet m_ignored;
        mutable bool m_scanned = false;

        static Entry& mutable_invalid_entry() noexcept;
        void invalidate_children();
        void scan_subs(Reporter rep = Reporter()) const;
    };

    [[nodiscard]] inline Entry load_entry_from_memory_view(
        std::string_view text,
        std::string_view virtual_path
    ) {
        return load_entry_from_memory_view(
            std::span<const std::byte>(
                reinterpret_cast<const std::byte*>(text.data()),
                text.size()
            ),
            virtual_path
        );
    }

    /// 目录遍历结果
    struct TraverseData {
        std::pmr::string root_absolute;
        std::pmr::vector<Entry> entries;

        inline explicit TraverseData(std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
            : root_absolute(mr), entries(mr) {}

        [[nodiscard]] inline std::string_view relative_path(const Entry& entry) const noexcept {
            if (entry.path.size() >= root_absolute.size() &&
                std::string_view(entry.path).starts_with(root_absolute)) {
                return std::string_view(entry.path).substr(root_absolute.size());
            }
            return std::string_view(entry.path);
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
            std::string_view(e.path),
            alib0::entry_type_name(e.type)
        );
    }
};

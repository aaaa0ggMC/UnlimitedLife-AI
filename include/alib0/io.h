#pragma once

#include <alib0/error.h>
#include <alib0/internal/string_hash.h>
#include <alib0/io/context.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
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
        switch (t) {
        case EntryType::NotFound:  return "not_found";
        case EntryType::None:      return "none";
        case EntryType::Regular:   return "regular";
        case EntryType::Directory: return "directory";
        case EntryType::Symlink:   return "symlink";
        case EntryType::Block:     return "block";
        case EntryType::Character: return "character";
        case EntryType::Fifo:      return "fifo";
        case EntryType::Socket:    return "socket";
        case EntryType::Unknown:   return "unknown";
        default:                   return "unknown";
        }
    }

    struct Entry;
    struct TraverseConfig;
    struct TraverseData;

    /// 加载指定路径的只读 Entry 元信息（require_exists=true 且路径不存在时上报 ErrorIO::NotFound）
    [[nodiscard]] Entry load_entry(
        std::string_view path,
        bool require_exists = true,
        std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
        Reporter rep = Reporter()
    );

    /// 文件系统只读元信息核心结构（支持目录懒扫描缓存、透明查找与元数据查询）
    struct Entry {
        using allocator_type = std::pmr::polymorphic_allocator<std::byte>;
        using SubMap = std::pmr::unordered_map<
            std::pmr::string,
            Entry,
            internal::TransparentStringHash,
            internal::TransparentStringEqual
        >;

        std::pmr::string path;
        EntryType type = EntryType::NotFound;
        std::filesystem::file_time_type last_write {};

        inline explicit Entry(std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
            : path(mr)
            , m_subs(mr)
            , m_flat_subs(mr) {}

        inline Entry(const allocator_type& alloc) noexcept
            : Entry(alloc.resource()) {}

        inline Entry(const Entry& other)
            : path(other.path)
            , type(other.type)
            , last_write(other.last_write)
            , m_subs(other.m_subs)
            , m_flat_subs(other.m_flat_subs)
            , m_scanned(other.m_scanned) {}

        inline Entry(const Entry& other, std::pmr::memory_resource* mr)
            : path(other.path, mr)
            , type(other.type)
            , last_write(other.last_write)
            , m_subs(other.m_subs, mr)
            , m_flat_subs(other.m_flat_subs, mr)
            , m_scanned(other.m_scanned) {}

        inline Entry(const Entry& other, const allocator_type& alloc)
            : Entry(other, alloc.resource()) {}

        inline Entry(Entry&& other) noexcept
            : path(std::move(other.path))
            , type(other.type)
            , last_write(other.last_write)
            , m_subs(std::move(other.m_subs))
            , m_flat_subs(std::move(other.m_flat_subs))
            , m_scanned(other.m_scanned) {}

        inline Entry(Entry&& other, std::pmr::memory_resource* mr)
            : path(std::move(other.path), mr)
            , type(other.type)
            , last_write(other.last_write)
            , m_subs(std::move(other.m_subs), mr)
            , m_flat_subs(std::move(other.m_flat_subs), mr)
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
            m_subs = other.m_subs;
            m_flat_subs = other.m_flat_subs;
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
            m_subs = std::move(other.m_subs);
            m_flat_subs = std::move(other.m_flat_subs);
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

        /// 提取文件名 / 扩展名 / 主干名（零分配 string_view）
        [[nodiscard]] std::string_view filename() const noexcept;
        [[nodiscard]] std::string_view extension() const noexcept;
        [[nodiscard]] std::string_view stem() const noexcept;

        /// 查询文件大小（失败经由 Reporter 上报并返回 nullopt）
        [[nodiscard]] std::optional<std::uint64_t> file_size(Reporter rep = Reporter()) const;

        /// 检查磁盘修改时间是否变化（若变化则同步更新 last_write 并返回 true）
        bool updated(Reporter rep = Reporter());

        /// 强制重新扫描子目录缓存
        void rescan(Reporter rep = Reporter()) const;

        [[nodiscard]] inline std::size_t elements_size() const {
            scan_subs();
            return m_subs.size();
        }

        inline auto begin() const { scan_subs(); return m_subs.cbegin(); }
        inline auto end() const { scan_subs(); return m_subs.cend(); }
        inline auto cbegin() const { return begin(); }
        inline auto cend() const { return end(); }

        /// 懒扫描目录并按名称查询子条目（自动兼容目录末尾分隔符）
        [[nodiscard]] const Entry& operator[](std::string_view name) const;

        /// 不触发整目录扫描，直接按相对路径按需探测并缓存
        [[nodiscard]] const Entry& operator()(std::string_view rel_path) const;

        /// 由此 Entry 产生 IOContext（支持 Std / IOUring / WinAsync / AsyncWorker / AndroidAsset）
        [[nodiscard]] inline IOContext open(
            const IOOpenOptions& opts,
            Reporter rep = Reporter()
        ) const {
            return IOContext::open(*this, opts, rep);
        }

        [[nodiscard]] inline IOContext open(
            OpenMode mode = OpenMode::Read,
            IOBackend backend = IOBackend::Auto,
            Reporter rep = Reporter()
        ) const {
            IOOpenOptions opts;
            opts.mode = mode;
            opts.backend = backend;
            return IOContext::open(*this, opts, rep);
        }

        /// Duck-typed SelfForward：不依赖任何 log 头文件，引入 log.h 后自动对接 StreamedContext
        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            return std::move(ctx)
                << "Entry(path=\"" << std::string_view(path)
                << "\", type=" << entry_type_name(type) << ')';
        }

        static const Entry& invalid_entry() noexcept;

    private:
        mutable SubMap m_subs;
        mutable SubMap m_flat_subs;
        mutable bool m_scanned = false;

        void scan_subs(Reporter rep = Reporter()) const;
    };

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
        std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
        Reporter rep = Reporter()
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

#pragma once

#include <alib0/error.h>
#include <alib0/log/streamed_context.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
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
        NotRegularFile = 4003,
        OpenFailed = 4004,
        ReadFailed = 4005,
        WriteFailed = 4006,
        FilesystemError = 4007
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

    /// 可接收原始字节读取的可调整大小缓冲区概念（std::string / std::pmr::string / std::vector<char|byte|uint8_t>）
    template<class T>
    concept IsByteBuffer = requires(T& buf, std::size_t n) {
        { buf.resize(n) };
        { buf.data() };
        { buf.size() } -> std::convertible_to<std::size_t>;
        requires sizeof(std::remove_pointer_t<decltype(buf.data())>) == 1;
    };

    namespace internal {
        struct IoStringHash {
            using is_transparent = void;
            [[nodiscard]] inline std::size_t operator()(std::string_view sv) const noexcept {
                return std::hash<std::string_view>{}(sv);
            }
            [[nodiscard]] inline std::size_t operator()(const std::pmr::string& s) const noexcept {
                return std::hash<std::string_view>{}(s);
            }
        };

        struct IoStringEqual {
            using is_transparent = void;
            [[nodiscard]] inline bool operator()(std::string_view a, std::string_view b) const noexcept {
                return a == b;
            }
        };

        std::size_t read_file_raw(
            std::string_view path,
            void* dst,
            std::size_t max_bytes,
            Reporter& rep
        );

        std::optional<std::size_t> probe_file_size(std::string_view path, Reporter& rep);

        std::size_t write_file_raw(
            std::string_view path,
            const void* src,
            std::size_t bytes,
            bool append,
            Reporter& rep
        );
    }

    struct Entry;
    struct TraverseConfig;
    struct TraverseData;

    /// 加载指定路径的 Entry（require_exists=true 且路径不存在时经由 Reporter 上报 ErrorIO::NotFound）
    [[nodiscard]] Entry load_entry(
        std::string_view path,
        bool require_exists = true,
        std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
        Reporter rep = Reporter()
    );

    /// 文件系统条目核心结构（支持目录懒扫描缓存、透明查找、快速文件读写与元数据查询）
    struct Entry {
        using allocator_type = std::pmr::polymorphic_allocator<std::byte>;
        using SubMap = std::pmr::unordered_map<
            std::pmr::string,
            Entry,
            internal::IoStringHash,
            internal::IoStringEqual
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

        /// 读取文件内容到任意字节缓冲（read_count == 0 表示读取整个文件）
        template<IsByteBuffer Buf>
        inline std::size_t read(
            Buf& output,
            std::size_t read_count = 0,
            Reporter rep = Reporter()
        ) const {
            if (invalid()) {
                rep.report(ErrorIO::NotFound, "Entry::read called on invalid entry");
                return 0;
            }
            std::size_t to_read = read_count;
            if (to_read == 0) {
                auto sz = internal::probe_file_size(path, rep);
                if (!sz.has_value()) {
                    return 0;
                }
                to_read = *sz;
            }
            const std::size_t old_size = output.size();
            output.resize(old_size + to_read);
            if (to_read == 0) {
                return 0;
            }
            const std::size_t actual = internal::read_file_raw(
                path,
                reinterpret_cast<std::byte*>(output.data()) + old_size,
                to_read,
                rep
            );
            output.resize(old_size + actual);
            return actual;
        }

        /// 便捷读取：返回 pmr::string
        [[nodiscard]] inline std::pmr::string read_string(
            std::size_t read_count = 0,
            std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
            Reporter rep = Reporter()
        ) const {
            std::pmr::string out(mr);
            read(out, read_count, rep);
            return out;
        }

        /// 写入字节流到文件
        inline std::size_t write_all(
            std::span<const std::byte> data,
            bool append = false,
            Reporter rep = Reporter()
        ) const {
            if (path.empty()) {
                rep.report(ErrorIO::NotFound, "Entry::write_all called with empty path");
                return 0;
            }
            return internal::write_file_raw(path, data.data(), data.size(), append, rep);
        }

        /// 写入字符串视图到文件
        inline std::size_t write_all(
            std::string_view text,
            bool append = false,
            Reporter rep = Reporter()
        ) const {
            return write_all(
                std::span<const std::byte>(reinterpret_cast<const std::byte*>(text.data()), text.size()),
                append,
                rep
            );
        }

        /// 若目录不存在则递归创建（并刷新当前 Entry 元数据）
        bool create_directories(Reporter rep = Reporter());
        /// 删除当前文件或空目录
        bool remove(Reporter rep = Reporter());
        /// 递归删除当前路径及全部子项
        std::uint64_t remove_all(Reporter rep = Reporter());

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

    /// 便捷整文件读取
    template<IsByteBuffer Buf>
    inline std::size_t read_all(
        std::string_view path,
        Buf& output,
        std::size_t read_count = 0,
        Reporter rep = Reporter()
    ) {
        Entry e = load_entry(path, true, std::pmr::get_default_resource(), rep);
        if (e.invalid()) {
            return 0;
        }
        return e.read(output, read_count, rep);
    }

    [[nodiscard]] inline std::pmr::string read_all(
        std::string_view path,
        std::size_t read_count = 0,
        std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
        Reporter rep = Reporter()
    ) {
        std::pmr::string out(mr);
        read_all(path, out, read_count, rep);
        return out;
    }

    /// 便捷整文件写入
    inline std::size_t write_all(
        std::string_view path,
        std::string_view text,
        bool append = false,
        Reporter rep = Reporter()
    ) {
        return internal::write_file_raw(path, text.data(), text.size(), append, rep);
    }

    inline std::size_t write_all(
        std::string_view path,
        std::span<const std::byte> data,
        bool append = false,
        Reporter rep = Reporter()
    ) {
        return internal::write_file_raw(path, data.data(), data.size(), append, rep);
    }

}

/// StreamedContext 非侵入式支持：log << entry << endlog
template<>
struct alib0::LogSelfForward<alib0::Entry> {
    static constexpr bool enabled = true;

    template<class Context>
    static inline Context&& forward(Context&& ctx, const alib0::Entry& e) {
        return std::move(ctx)
            << "Entry(path=\"" << std::string_view(e.path)
            << "\", type=" << alib0::entry_type_name(e.type) << ')';
    }
};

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

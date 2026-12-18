#include "io_transfer.h"

#include <array>
#include <cerrno>
#include <deque>
#include <fstream>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace alib0 {

    namespace {
        inline EntryType from_fs_type(std::filesystem::file_type ft) noexcept {
            switch (ft) {
            case std::filesystem::file_type::not_found: return EntryType::NotFound;
            case std::filesystem::file_type::none:      return EntryType::None;
            case std::filesystem::file_type::regular:   return EntryType::Regular;
            case std::filesystem::file_type::directory: return EntryType::Directory;
            case std::filesystem::file_type::symlink:   return EntryType::Symlink;
            case std::filesystem::file_type::block:     return EntryType::Block;
            case std::filesystem::file_type::character: return EntryType::Character;
            case std::filesystem::file_type::fifo:      return EntryType::Fifo;
            case std::filesystem::file_type::socket:    return EntryType::Socket;
            default:                                    return EntryType::Unknown;
            }
        }

        inline void ensure_trailing_sep(std::pmr::string& p) {
            if (!p.empty() && p.back() != '/' && p.back() != '\\') {
                p.push_back(io_path_sep);
            }
        }

        inline std::string_view strip_trailing_sep(std::string_view sv) noexcept {
            while (sv.size() > 1 && (sv.back() == '/' || sv.back() == '\\')) {
                sv.remove_suffix(1);
            }
            return sv;
        }

        /// 判断直接子项名称是否合法（禁止 . / .. / 路径分隔符 / NUL 字符，防止目录逃逸）
        inline bool is_safe_direct_child_name(std::string_view name) noexcept {
            if (name.empty()) return false;
            if (name.find('\0') != std::string_view::npos) return false;
            // 允许目录键末尾最多带一个 '/' 或 '\\'
            if (name.size() > 1 && (name.back() == '/' || name.back() == '\\')) {
                name.remove_suffix(1);
            }
            if (name.empty() || name == "." || name == "..") return false;
            if (name.find('/') != std::string_view::npos || name.find('\\') != std::string_view::npos) {
                return false;
            }
            return true;
        }

        /// 判断候选路径是否安全位于 base_dir 之内（含等于自身检查）
        inline bool is_path_within_dir(
            const std::filesystem::path& candidate,
            const std::filesystem::path& base_dir,
            bool allow_equal
        ) {
            const auto rel = candidate.lexically_relative(base_dir);
            if (rel.empty()) {
                return false;
            }
            const std::string rel_str = rel.generic_string();
            if (rel_str == ".") {
                return allow_equal;
            }
            if (rel_str == ".." || rel_str.starts_with("../")) {
                return false;
            }
            return true;
        }

        /// 判断路径是否为文件系统根目录（严禁 rm 删除根目录）
        inline bool is_filesystem_root(const std::filesystem::path& p) {
            if (p.empty()) return true;
            std::error_code ec;
            const auto norm = p.lexically_normal();
            if (norm == norm.root_path() || norm == norm.root_name()) {
                return true;
            }
            const auto canon = std::filesystem::weakly_canonical(norm, ec);
            if (!ec && (canon == canon.root_path() || canon == canon.root_name())) {
                return true;
            }
            return false;
        }
    }

    // ==================== Entry ====================

    const Entry& Entry::invalid_entry() noexcept {
        static const Entry s_invalid;
        return s_invalid;
    }

    Entry& Entry::mutable_invalid_entry() noexcept {
        static thread_local Entry tl_invalid;
        tl_invalid.path.clear();
        tl_invalid.type = EntryType::NotFound;
        tl_invalid.m_source = EntrySource::Disk;
        tl_invalid.m_mem_buf.reset();
        tl_invalid.m_mem_view_ptr = nullptr;
        tl_invalid.m_mem_view_size = 0;
        tl_invalid.m_mem_owned = false;
        return tl_invalid;
    }

    Entry Entry::memory_dir(
        std::pmr::memory_resource* mr,
        std::string_view virtual_path
    ) {
        Entry entry(mr ? mr : std::pmr::get_default_resource());
        entry.path.assign(virtual_path);
        entry.type = EntryType::Directory;
        entry.m_source = EntrySource::Memory;
        entry.m_mem_owned = true;
        entry.m_scanned = true;
        return entry;
    }

    Entry Entry::disk_path(
        std::string_view path,
        Reporter rep,
        std::pmr::memory_resource* mr
    ) {
        return load_entry(path, rep, mr);
    }

    Entry load_entry(
        std::string_view path,
        Reporter rep,
        std::pmr::memory_resource* mr
    ) {
        Entry entry(mr ? mr : std::pmr::get_default_resource());
        entry.path.assign(path);
        if (!entry.sync_metadata(rep)) entry.path.clear();
        return entry;
    }

    void Entry::invalidate_children() {
        m_subs.clear();
        m_flat_subs.clear();
        m_scanned = false;
    }

    namespace internal {
        // 去掉目录标记再查询，以便识别原目录被替换为文件或软链接的情况；保留根路径。
        static std::filesystem::path metadata_path(std::string_view name) {
            std::filesystem::path p(name);
            if (!p.has_filename() && p.has_relative_path()) return p.parent_path();
            return p;
        }
    }

    bool Entry::sync_metadata(Reporter rep) {
        if (is_memory()) return true;
        if (path.empty() || path.contains('\0')) {
            rep.report(ErrorIO::InvalidArgument, "Entry::sync_metadata: empty path or embedded NUL");
            return false;
        }
        const auto p = internal::metadata_path(path);
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(p, ec);
        if (ec && ec != std::errc::no_such_file_or_directory) {
            rep.report(ErrorIO::FilesystemError, "Cannot inspect '{}': {}", std::string_view(path), ec.message());
            return false;
        }
        const auto next = ec ? EntryType::NotFound : from_fs_type(status.type());
        std::filesystem::file_time_type stamp {};
        if (next != EntryType::NotFound) {
            stamp = std::filesystem::last_write_time(p, ec);
            if (ec && next != EntryType::Symlink) {
                rep.report(ErrorIO::FilesystemError, "Cannot get timestamp of '{}': {}", std::string_view(path), ec.message());
                return false;
            }
            if (next == EntryType::Directory) {
                ensure_trailing_sep(path);
            } else if (!is_directory() && (path.ends_with('/') || path.ends_with(io_path_sep))) {
                rep.report(ErrorIO::NotDirectory, "Expected a directory at '{}'", std::string_view(path));
                return false;
            }
        }
        // 删除旧目录时也移除自动补上的分隔符，后续该路径可以重新变为普通文件。
        if (is_directory() && next != EntryType::Directory) path.assign(p.string());
        if (type != next && (is_directory() || next == EntryType::Directory)) invalidate_children();
        type = next;
        last_write = stamp;
        return true;
    }

    Entry load_entry_from_memory(
        std::pmr::memory_resource* mr,
        std::string_view virtual_path
    ) {
        std::pmr::vector<std::byte> buf(mr ? mr : std::pmr::get_default_resource());
        return load_entry_from_memory(std::move(buf), virtual_path);
    }

    Entry load_entry_from_memory(
        std::pmr::vector<std::byte> data,
        std::string_view virtual_path
    ) {
        auto* mr = data.get_allocator().resource();
        Entry entry(mr);
        entry.path.assign(virtual_path);
        entry.type = EntryType::Regular;
        entry.m_source = EntrySource::Memory;
        entry.m_mem_owned = true;
        entry.m_mem_buf = std::make_shared<std::pmr::vector<std::byte>>(std::move(data));
        return entry;
    }

    Entry load_entry_from_memory_view(
        std::span<const std::byte> view,
        std::string_view virtual_path
    ) {
        Entry entry;
        entry.path.assign(virtual_path);
        entry.type = EntryType::Regular;
        entry.m_source = EntrySource::Memory;
        entry.m_mem_owned = false;
        entry.m_mem_view_ptr = view.data();
        entry.m_mem_view_size = view.size();
        return entry;
    }

    std::string_view Entry::filename() const noexcept {
        std::string_view sv(path);
        while (sv.size() > 1 && (sv.back() == '/' || sv.back() == '\\')) {
            sv.remove_suffix(1);
        }
        const std::size_t pos = sv.find_last_of("/\\");
        return (pos == std::string_view::npos) ? sv : sv.substr(pos + 1);
    }

    std::string_view Entry::extension() const noexcept {
        const std::string_view fn = filename();
        const std::size_t dot = fn.rfind('.');
        if (dot == std::string_view::npos || dot == 0) {
            return {};
        }
        return fn.substr(dot);
    }

    std::string_view Entry::stem() const noexcept {
        const std::string_view fn = filename();
        const std::size_t dot = fn.rfind('.');
        if (dot == std::string_view::npos || dot == 0) {
            return fn;
        }
        return fn.substr(0, dot);
    }

    std::optional<std::uint64_t> Entry::file_size(Reporter rep) const {
        if (invalid()) {
            rep.report(ErrorIO::NotFound, "Entry::file_size: '{}' not found", std::string_view(path));
            return std::nullopt;
        }
        if (m_source == EntrySource::Memory) {
            return static_cast<std::uint64_t>(memory_span().size());
        }
        std::error_code ec;
        const auto sz = std::filesystem::file_size(std::filesystem::path(std::string_view(path)), ec);
        if (ec) {
            rep.report(
                ErrorIO::FilesystemError,
                "Failed to query file_size for '{}': {}",
                std::string_view(path),
                ec.message()
            );
            return std::nullopt;
        }
        return static_cast<std::uint64_t>(sz);
    }

    bool Entry::updated(Reporter rep) {
        if (invalid()) {
            rep.report(ErrorIO::NotFound, "Entry::updated: '{}' not found", std::string_view(path));
            return false;
        }
        if (is_memory()) return false;
        std::error_code ec;
        const auto t = std::filesystem::last_write_time(std::filesystem::path(std::string_view(path)), ec);
        if (ec) {
            rep.report(
                ErrorIO::FilesystemError,
                "Failed to query last_write_time for '{}': {}",
                std::string_view(path),
                ec.message()
            );
            return false;
        }
        if (t != last_write) {
            last_write = t;
            return true;
        }
        return false;
    }

    bool Entry::is_ignored_key(std::string_view key) const noexcept {
        if (m_ignored.empty()) return false;
        if (m_ignored.contains(key)) return true;
        const std::string_view trimmed = strip_trailing_sep(key);
        return trimmed != key && m_ignored.contains(trimmed);
    }

    void Entry::scan_subs(Reporter rep) const {
        if (invalid()) {
            rep.report(ErrorIO::NotFound, "Cannot enumerate missing entry '{}'", std::string_view(path));
            return;
        }
        if (m_scanned) {
            return;
        }
        if (m_source != EntrySource::Disk || type != EntryType::Directory) {
            m_scanned = true;
            return;
        }
        m_scanned = true;
        m_subs.clear();

        TraverseConfig cfg;
        cfg.depth = 1;
        cfg.keep = {
            EntryType::Regular, EntryType::Directory, EntryType::Symlink,
            EntryType::Block,   EntryType::Character, EntryType::Fifo,
            EntryType::Socket,  EntryType::Unknown
        };
        auto data = traverse_files(path, cfg, rep, get_allocator());
        for (auto& sub : data.entries) {
            const std::string_view rel = data.relative_path(sub);
            if (is_ignored_key(rel)) {
                continue;
            }
            std::pmr::string key(rel, get_allocator());
            m_subs.emplace(std::move(key), std::move(sub));
        }
    }

    void Entry::rescan(Reporter rep) const {
        if (m_source != EntrySource::Disk) {
            return;
        }
        m_scanned = false;
        m_flat_subs.clear();
        scan_subs(rep);
    }

    void Entry::sync(Reporter rep) {
        if (!sync_metadata(rep)) return;
        m_ignored.clear();
        if (is_disk() && is_directory()) {
            rescan(rep);
        }
    }

    namespace internal {
        static std::string_view take_component(std::string_view& rest) noexcept {
            const auto end = rest.find_first_of("/\\");
            const auto part = rest.substr(0, end);
            const auto next = rest.find_first_not_of("/\\", end);
            rest = next == std::string_view::npos ? std::string_view{} : rest.substr(next);
            return part;
        }

        static bool safe_relative_path(std::string_view rest) noexcept {
            if (rest.empty() || rest.front() == '/' || rest.front() == '\\' || rest.contains(':')) return false;
            while (!rest.empty()) {
                if (!is_safe_direct_child_name(take_component(rest))) return false;
            }
            return true;
        }

        static bool valid_creation(std::string_view path, EntryType kind, Reporter rep) {
            if (path.empty() || path.contains('\0') ||
                (kind != EntryType::Directory && kind != EntryType::Regular) ||
                (kind == EntryType::Regular && (path.back() == '/' || path.back() == '\\'))) {
                rep.report(ErrorIO::InvalidArgument, "Entry::create: invalid path or type for '{}'", path);
                return false;
            }
            return true;
        }

#if !defined(_WIN32)
        // 按目录句柄逐级创建，不沿中间软链接写到根目录之外。
        static bool create_beneath(const std::filesystem::path& root, std::string_view rest, EntryType kind, Reporter rep) {
            constexpr int flags = O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC
#if defined(O_PATH)
                | O_PATH;
#else
                | O_RDONLY;
#endif
            struct Directory {
                int fd;
                ~Directory() { if (fd >= 0) ::close(fd); }
            } parent { ::open(root.c_str(), flags) };
            const auto fail = [&](int code) {
                rep.report(ErrorIO::FilesystemError, "Cannot create '{}' below '{}': {}", rest, root.string(),
                           std::error_code(code, std::generic_category()).message());
                return false;
            };
            if (parent.fd < 0) return fail(errno);
            while (!rest.empty()) {
                auto tail = rest;
                const std::string name(take_component(tail));
                if (tail.empty() && kind == EntryType::Regular) {
                    const int fd = ::openat(parent.fd, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
                    if (fd >= 0) return ::close(fd) == 0 || fail(errno);
                    if (errno != EEXIST) return fail(errno);
                    struct stat st {};
                    if (::fstatat(parent.fd, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) return fail(errno);
                    return S_ISREG(st.st_mode) || fail(EEXIST);
                }
                if (::mkdirat(parent.fd, name.c_str(), 0777) != 0 && errno != EEXIST) return fail(errno);
                const int child = ::openat(parent.fd, name.c_str(), flags);
                if (child < 0) return fail(errno);
                ::close(parent.fd);
                parent.fd = child;
                rest = tail;
            }
            return true;
        }
#endif
    }

    bool Entry::create(EntryType kind, Reporter rep) {
        if (!internal::valid_creation(path, kind, rep) || !sync_metadata(rep)) return false;
        if (type == kind) return true;
        if (valid()) {
            rep.report(ErrorIO::InvalidArgument, "Entry::create: type conflict at '{}'", std::string_view(path));
            return false;
        }
        if (is_memory()) {
            *this = kind == EntryType::Directory ? memory_dir(get_allocator(), path)
                                                  : load_entry_from_memory(get_allocator(), path);
            return true;
        }
        const auto p = internal::metadata_path(path);
        const auto dirs = kind == EntryType::Directory ? p : p.parent_path();
        std::error_code ec;
        if (!dirs.empty()) std::filesystem::create_directories(dirs, ec);
        if (ec) {
            rep.report(ErrorIO::FilesystemError, "Cannot create '{}': {}", dirs.string(), ec.message());
            return false;
        }
        if (kind == EntryType::Regular) {
            // 并发创建时也绝不截断；最终以刷新后的节点类型判断是否成功。
            std::ofstream file(p, std::ios::binary | std::ios::noreplace);
        }
        if (!sync_metadata(rep)) return false;
        if (type == kind) return true;
        rep.report(ErrorIO::FilesystemError, "Entry::create failed for '{}'", std::string_view(path));
        return false;
    }

    bool Entry::create(std::string_view rel_path, EntryType kind, Reporter rep) {
        if (!internal::valid_creation(rel_path, kind, rep)) return false;
        if (!internal::safe_relative_path(rel_path) || is_ignored_key(rel_path)) {
            rep.report(ErrorIO::InvalidArgument, "Entry::create: invalid relative path '{}'", rel_path);
            return false;
        }
        if (!is_directory()) {
            rep.report(invalid() ? ErrorIO::NotFound : ErrorIO::NotDirectory,
                       "Entry::create requires a directory: '{}'", std::string_view(path));
            return false;
        }
        auto rest = rel_path;
        if (is_memory()) {
            Entry* dir = this;
            while (!rest.empty()) {
                const auto name = internal::take_component(rest);
                auto& child = (*dir)[name];
                if (!child.is_memory()) {
                    rep.report(ErrorIO::InvalidArgument, "Entry::create: ignored or mounted node '{}'", name);
                    return false;
                }
                if (!child.create(rest.empty() ? kind : EntryType::Directory, rep)) return false;
                dir = &child;
            }
            return true;
        }
        if (is_ignored_key(internal::take_component(rest))) {
            rep.report(ErrorIO::InvalidArgument, "Entry::create: ignored parent of '{}'", rel_path);
            return false;
        }
        if (path.empty() || path.contains('\0')) {
            rep.report(ErrorIO::InvalidArgument, "Entry::create: invalid directory path");
            return false;
        }
        auto base = internal::metadata_path(path);
#if defined(_WIN32)
        if (!sync_metadata(rep) || !is_directory()) return false;
        rest = rel_path;
        while (!rest.empty()) {
            base /= internal::take_component(rest);
            auto child = load_entry(base.string(), rep, get_allocator());
            if (child.path.empty() || !child.create(rest.empty() ? kind : EntryType::Directory, rep)) return false;
        }
#else
        if (!internal::create_beneath(base, rel_path, kind, rep)) return false;
#endif
        invalidate_children();
        if (!sync_metadata(rep)) return false;
        if (is_directory()) return true;
        rep.report(ErrorIO::NotDirectory, "Entry::create: directory '{}' changed during creation", std::string_view(path));
        return false;
    }

    void Entry::ignore(std::string_view key) {
        const std::string_view trimmed = strip_trailing_sep(key);
        if (trimmed.empty()) return;
        // 先独立拷贝 key，避免 key 借用自 m_subs 内部字符串导致 erase 后悬空
        std::pmr::string owned(trimmed, get_allocator());
        m_ignored.emplace(owned);
        if (m_source == EntrySource::Disk) {
            m_subs.erase(owned);
            std::pmr::string with_sep(owned, get_allocator());
            with_sep.push_back(io_path_sep);
            m_subs.erase(with_sep);
            m_flat_subs.erase(owned);
            m_flat_subs.erase(with_sep);
        }
    }

    void Entry::ignore(std::initializer_list<std::string_view> keys) {
        for (std::string_view k : keys) {
            ignore(k);
        }
    }

    bool Entry::rm(Reporter rep) {
        if (invalid()) {
            rep.report(ErrorIO::NotFound, "Entry::rm called on invalid entry");
            return false;
        }
        if (m_source == EntrySource::Memory) {
            if (!m_mem_owned) {
                rep.report(ErrorIO::UnsupportedOperation, "Entry::rm not permitted on read-only memory view '{}'", std::string_view(path));
                return false;
            }
            if (m_mem_buf) {
                m_mem_buf->clear();
            }
            m_subs.clear();
            m_flat_subs.clear();
            m_ignored.clear();
            type = EntryType::NotFound;
            return true;
        }

        const auto fs_path = internal::metadata_path(path);
        if (is_filesystem_root(fs_path)) {
            rep.report(ErrorIO::InvalidArgument, "Entry::rm refused to delete filesystem root '{}'", std::string_view(path));
            return false;
        }

        std::error_code ec;
        const auto lst = std::filesystem::symlink_status(fs_path, ec);
        if (ec || lst.type() == std::filesystem::file_type::not_found) {
            if (is_directory()) path.assign(fs_path.string());
            type = EntryType::NotFound;
            invalidate_children();
            rep.report(ErrorIO::NotFound, "Entry::rm target '{}' not found", std::string_view(path));
            return false;
        }

        // 软链接只删链接本身，绝不跟随删除目标目录！
        if (lst.type() == std::filesystem::file_type::symlink) {
            const bool removed = std::filesystem::remove(fs_path, ec);
            if (ec || !removed) {
                rep.report(ErrorIO::FilesystemError, "Entry::rm symlink '{}' failed: {}", std::string_view(path), ec.message());
                return false;
            }
        } else if (lst.type() == std::filesystem::file_type::directory) {
            std::filesystem::remove_all(fs_path, ec);
            if (ec) {
                rep.report(ErrorIO::FilesystemError, "Entry::rm directory '{}' failed: {}", std::string_view(path), ec.message());
                return false;
            }
        } else {
            const bool removed = std::filesystem::remove(fs_path, ec);
            if (ec || !removed) {
                rep.report(ErrorIO::FilesystemError, "Entry::rm file '{}' failed: {}", std::string_view(path), ec.message());
                return false;
            }
        }

        if (is_directory()) path.assign(fs_path.string());
        type = EntryType::NotFound;
        invalidate_children();
        return true;
    }

    const Entry& Entry::operator[](std::string_view name) const {
        if (!is_safe_direct_child_name(name) || type != EntryType::Directory) {
            return invalid_entry();
        }
        const std::string_view trimmed = strip_trailing_sep(name);
        if (is_ignored_key(trimmed)) {
            return invalid_entry();
        }
        if (m_source == EntrySource::Memory) {
            if (auto it = m_subs.find(trimmed); it != m_subs.end()) {
                return it->second;
            }
            return invalid_entry();
        }
        if (!m_scanned) {
            scan_subs();
        }
        if (auto it = m_subs.find(name); it != m_subs.end()) {
            return it->second;
        }
        if (name.back() != '/' && name.back() != '\\') {
            std::pmr::string key(name, get_allocator());
            key.push_back(io_path_sep);
            if (auto it = m_subs.find(key); it != m_subs.end()) {
                return it->second;
            }
        }
        return invalid_entry();
    }

    Entry& Entry::operator[](std::string_view name) {
        if (!is_safe_direct_child_name(name) || type != EntryType::Directory) {
            return mutable_invalid_entry();
        }
        const std::string_view trimmed = strip_trailing_sep(name);
        if (is_ignored_key(trimmed)) {
            return mutable_invalid_entry();
        }
        if (m_source == EntrySource::Memory) {
            if (auto* p = m_subs.find_ptr(trimmed)) {
                return *p;
            }
            auto [ptr, _] = m_subs.try_emplace(std::pmr::string(trimmed, get_allocator()), get_allocator());
            ptr->m_source = EntrySource::Memory;
            ptr->path.assign(trimmed);
            return *ptr;
        }
        if (!m_scanned) {
            scan_subs();
        }
        if (auto* p = m_subs.find_ptr(name)) {
            return *p;
        }
        if (name.back() != '/' && name.back() != '\\') {
            std::pmr::string key(name, get_allocator());
            key.push_back(io_path_sep);
            if (auto* p = m_subs.find_ptr(key)) {
                return *p;
            }
        }
        return mutable_invalid_entry();
    }

    const Entry& Entry::operator()(std::string_view rel_path) const {
        if (is_memory()) {
            if (!internal::safe_relative_path(rel_path) || is_ignored_key(rel_path)) return invalid_entry();
            const Entry* dir = this;
            while (!rel_path.empty()) {
                if (!dir->is_memory() || !dir->is_directory()) return invalid_entry();
                dir = &(*dir)[internal::take_component(rel_path)];
            }
            return *dir;
        }
        if (rel_path.empty() || rel_path.find('\0') != std::string_view::npos ||
            type != EntryType::Directory || m_source != EntrySource::Disk) {
            return invalid_entry();
        }
        if (rel_path.front() == '/' || rel_path.front() == '\\') {
            return invalid_entry();
        }
        const std::filesystem::path rel_fs(rel_path);
        if (rel_fs.is_absolute() || rel_fs.has_root_name() || rel_fs.has_root_directory()) {
            return invalid_entry();
        }
        if (is_ignored_key(rel_path)) {
            return invalid_entry();
        }
        if (m_scanned && is_safe_direct_child_name(rel_path)) {
            if (const Entry& hit = (*this)[rel_path]; hit.valid()) {
                return hit;
            }
        }
        if (auto it = m_flat_subs.find(rel_path); it != m_flat_subs.end()) {
            return it->second;
        }

        const std::filesystem::path root_fs = std::filesystem::path(std::string_view(path)).lexically_normal();
        const std::filesystem::path combined = (root_fs / rel_fs).lexically_normal();
        // 1. 词法级逃逸拦截（阻止 "../../../" 等逃出当前目录）
        if (!is_path_within_dir(combined, root_fs, false)) {
            return invalid_entry();
        }
        // 2. 规范路径逃逸拦截（阻止软链接穿透到目录树之外）
        std::error_code ec;
        const auto canon_root = std::filesystem::weakly_canonical(root_fs, ec);
        if (ec) {
            return invalid_entry();
        }
        const auto lst = std::filesystem::symlink_status(combined, ec);
        if (ec || lst.type() == std::filesystem::file_type::not_found) {
            return invalid_entry();
        }
        if (lst.type() != std::filesystem::file_type::symlink) {
            const auto canon_target = std::filesystem::weakly_canonical(combined, ec);
            if (ec || !is_path_within_dir(canon_target, canon_root, false)) {
                return invalid_entry();
            }
        } else {
            // 软链接父目录必须仍在目录树内
            const auto canon_parent = std::filesystem::weakly_canonical(combined.parent_path(), ec);
            if (ec || !is_path_within_dir(canon_parent, canon_root, true)) {
                return invalid_entry();
            }
        }

        Entry probed = load_entry(combined.string(), Reporter::silent(), get_allocator());
        if (probed.invalid()) {
            return invalid_entry();
        }
        std::pmr::string key(rel_path, get_allocator());
        auto [ptr, _] = m_flat_subs.emplace(std::move(key), std::move(probed));
        return *ptr;
    }

    Entry& Entry::operator()(std::string_view rel_path) {
        const Entry& res = static_cast<const Entry*>(this)->operator()(rel_path);
        if (res.invalid()) {
            return mutable_invalid_entry();
        }
        return const_cast<Entry&>(res);
    }

    IOContext Entry::open(const IOOpenOptions& opts, Reporter rep) const {
        if (is_directory()) {
            rep.report(ErrorIO::InvalidArgument, "Entry::open cannot open directory '{}' as byte stream", std::string_view(path));
            return IOContext{};
        }
        if (m_source == EntrySource::Memory) {
            if (invalid()) {
                rep.report(ErrorIO::NotFound, "Entry::open called on invalid memory entry '{}'", std::string_view(path));
                return IOContext{};
            }
            if (m_mem_owned) {
                if (!m_mem_buf) {
                    rep.report(ErrorIO::NotFound, "Entry::open called on empty owned memory entry '{}'", std::string_view(path));
                    return IOContext{};
                }
                return IOContext::from_shared_memory(m_mem_buf, opts.mode, std::string_view(path));
            }
            if (opts.mode != OpenMode::Read) {
                rep.report(
                    ErrorIO::UnsupportedOperation,
                    "Read-only memory view Entry '{}' cannot be opened in mode '{}'",
                    std::string_view(path),
                    open_mode_name(opts.mode)
                );
                return IOContext{};
            }
            return IOContext::from_memory_view(memory_span(), std::string_view(path));
        }
        return IOContext::open(*this, opts, rep);
    }

    // ==================== transfer::Raw（100% 迭代式跨媒介流式传输） ====================

    namespace transfer {

        namespace {

            inline bool memory_entries_alias(const Entry& src, const Entry& dst) noexcept {
                if (&src == &dst) {
                    return true;
                }
                if (!src.is_memory() || !dst.is_memory()) {
                    return false;
                }
                const auto s_sp = src.memory_span();
                const auto d_sp = dst.memory_span();
                if (s_sp.data() == nullptr || d_sp.data() == nullptr) {
                    return false;
                }
                const std::byte* s_beg = s_sp.data();
                const std::byte* s_end = s_beg + s_sp.size();
                const std::byte* d_beg = d_sp.data();
                const std::byte* d_end = d_beg + d_sp.size();
                if (s_beg == d_beg) {
                    return true;
                }
                return (s_beg < d_end) && (d_beg < s_end);
            }

            /// 统一非递归单文件/内存流式复制（含自拷贝别名检测、覆盖检查与分页错误传播）
            bool copy_regular_stream(
                const Entry& src,
                Entry& dst,
                std::size_t chunk_size,
                bool overwrite,
                Reporter& rep
            ) {
                if (src.is_disk() && !src.is_regular()) {
                    rep.report(
                        ErrorIO::UnsupportedOperation,
                        "transfer::Raw: refusing to transfer non-regular disk entry '{}' (type={})",
                        std::string_view(src.path),
                        entry_type_name(src.type)
                    );
                    return false;
                }
                if (dst.is_disk() && dst.path.empty()) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Raw: destination disk entry has empty path");
                    return false;
                }
                if (dst.is_directory()) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Raw: cannot copy regular entry into directory '{}'", std::string_view(dst.path));
                    return false;
                }
                if (memory_entries_alias(src, dst)) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Raw: source and destination alias the same memory buffer '{}'", std::string_view(src.path));
                    return false;
                }
                if (!alib0::internal::check_transfer_destination(src, dst, overwrite, rep)) return false;

                IOContext rctx = src.open(OpenMode::Read, IOBackend::Mixed, rep);
                if (!rctx.is_open()) {
                    return false;
                }
                IOContext wctx = dst.open(OpenMode::Write, IOBackend::Std, rep);
                if (!wctx.is_open()) {
                    return false;
                }

                const std::size_t pg = (chunk_size > 0) ? chunk_size : io_default_page_size;
                if (!alib0::internal::transfer_pages(rctx, pg, rep, [&](auto page) {
                    return wctx.write_all(page, rep);
                })) return false;
                if (!wctx.flush(rep)) {
                    return false;
                }
                wctx.close(rep);

                dst.type = EntryType::Regular;
                if (dst.is_disk()) {
                    std::error_code lw_ec;
                    dst.last_write = std::filesystem::last_write_time(std::filesystem::path{std::string_view(dst.path)}, lw_ec);
                }
                return true;
            }

            /// 迭代检查 target 是否为 root 的自身或后代内存目录（防止遍历期间破坏结构）
            bool is_memory_tree_related(const Entry& root, const Entry& target) {
                std::vector<const Entry*> stack;
                stack.reserve(16);
                stack.push_back(&root);
                while (!stack.empty()) {
                    const Entry* cur = stack.back();
                    stack.pop_back();
                    if (cur == &target) {
                        return true;
                    }
                    if (cur->is_memory() && cur->is_directory()) {
                        for (const auto& [_, child] : *cur) {
                            stack.push_back(&child);
                        }
                    }
                }
                return false;
            }

            /// 统一非递归迭代复制磁盘目录树（用于 Disk->Disk 以及 Memory 目录中挂载的 Disk 子目录）
            bool copy_disk_dir_iterative(
                const Entry& src_root_entry,
                const std::filesystem::path& src_root,
                const std::filesystem::path& dst_root,
                bool apply_top_ignore,
                std::size_t chunk_size,
                bool overwrite,
                Reporter& rep
            ) {
                std::error_code ec;
                const auto canon_src = std::filesystem::weakly_canonical(src_root, ec);
                if (ec) {
                    rep.report(ErrorIO::FilesystemError, "transfer::Raw: failed to canonicalize '{}': {}", src_root.string(), ec.message());
                    return false;
                }
                const auto canon_dst = std::filesystem::weakly_canonical(dst_root, ec);
                if (ec) {
                    rep.report(ErrorIO::FilesystemError, "transfer::Raw: failed to canonicalize '{}': {}", dst_root.string(), ec.message());
                    return false;
                }
                if (is_path_within_dir(canon_dst, canon_src, true)) {
                    rep.report(
                        ErrorIO::InvalidArgument,
                        "transfer::Raw: refusing to copy/move directory '{}' into itself or its descendant '{}'",
                        src_root.string(),
                        dst_root.string()
                    );
                    return false;
                }

                std::filesystem::create_directories(dst_root, ec);
                if (ec) {
                    rep.report(ErrorIO::FilesystemError, "transfer::Raw: create_directories('{}') failed: {}", dst_root.string(), ec.message());
                    return false;
                }

                struct DirJob {
                    std::filesystem::path cur_src;
                    std::filesystem::path cur_dst;
                    bool is_top;
                };

                std::vector<DirJob> stack;
                stack.reserve(32);
                stack.push_back(DirJob{src_root, dst_root, apply_top_ignore});

                while (!stack.empty()) {
                    DirJob job = std::move(stack.back());
                    stack.pop_back();

                    std::filesystem::directory_iterator it(job.cur_src, ec);
                    if (ec) {
                        rep.report(ErrorIO::FilesystemError, "transfer::Raw: directory_iterator('{}') failed: {}", job.cur_src.string(), ec.message());
                        return false;
                    }
                    const std::filesystem::directory_iterator end_it;
                    while (it != end_it) {
                        const auto& dirent = *it;
                        const std::string fname = dirent.path().filename().string();
                        const bool ignored = job.is_top && src_root_entry.is_ignored_key(fname);
                        if (!ignored) {
                            const auto lst = dirent.symlink_status(ec);
                            if (ec) {
                                rep.report(ErrorIO::FilesystemError, "transfer::Raw: symlink_status('{}') failed: {}", dirent.path().string(), ec.message());
                                return false;
                            }
                            if (lst.type() != std::filesystem::file_type::symlink) {
                                const std::filesystem::path next_dst = job.cur_dst / fname;
                                if (lst.type() == std::filesystem::file_type::directory) {
                                    std::filesystem::create_directories(next_dst, ec);
                                    if (ec) {
                                        rep.report(ErrorIO::FilesystemError, "transfer::Raw: create_directories('{}') failed: {}", next_dst.string(), ec.message());
                                        return false;
                                    }
                                    stack.push_back(DirJob{dirent.path(), next_dst, false});
                                } else if (lst.type() == std::filesystem::file_type::regular) {
                                    Entry child_src(src_root_entry.get_allocator());
                                    child_src.path.assign(dirent.path().string());
                                    child_src.type = EntryType::Regular;
                                    Entry child_dst = Entry::disk_path(next_dst.string(), rep, src_root_entry.get_allocator());
                                    if (!copy_regular_stream(child_src, child_dst, chunk_size, overwrite, rep)) {
                                        return false;
                                    }
                                }
                            }
                        }
                        it.increment(ec);
                        if (ec) {
                            rep.report(ErrorIO::FilesystemError, "transfer::Raw: directory_iterator::increment('{}') failed: {}", job.cur_src.string(), ec.message());
                            return false;
                        }
                    }
                }
                return true;
            }

        } // namespace

        bool Raw::transfer(const Entry& src, Entry& dst, Reporter rep) const {
            if (src.invalid()) {
                rep.report(ErrorIO::NotFound, "transfer::Raw: source entry is invalid");
                return false;
            }

            // 1. 单文件 / 内存 -> 单文件 / 内存
            if (!src.is_directory()) {
                return copy_regular_stream(src, dst, chunk_size, overwrite, rep);
            }

            // 2. 内存虚拟目录 -> 磁盘目录 / 内存虚拟目录（100% 迭代栈，零递归）
            if (src.is_memory()) {
                if (dst.is_memory() && !dst.is_directory()) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Raw: cannot copy memory directory into non-directory memory entry '{}'", std::string_view(dst.path));
                    return false;
                }
                if (dst.is_disk() && dst.path.empty()) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Raw: destination disk directory has empty path");
                    return false;
                }

                if (dst.is_disk()) {
                    std::error_code ec;
                    const std::filesystem::path dst_root = std::filesystem::path{std::string_view(dst.path)}.lexically_normal();
                    std::filesystem::create_directories(dst_root, ec);
                    if (ec) {
                        rep.report(ErrorIO::FilesystemError, "transfer::Raw: create_directories('{}') failed: {}", dst_root.string(), ec.message());
                        return false;
                    }

                    struct MemToDiskJob {
                        const Entry* mem_dir;
                        std::filesystem::path cur_dst;
                    };
                    std::vector<MemToDiskJob> stack;
                    stack.reserve(16);
                    stack.push_back(MemToDiskJob{&src, dst_root});

                    while (!stack.empty()) {
                        MemToDiskJob job = std::move(stack.back());
                        stack.pop_back();

                        for (const auto& [k, child] : job.mem_dir->m_subs) {
                            const std::string_view key_sv(k);
                            if (job.mem_dir->is_ignored_key(key_sv) || child.invalid()) {
                                continue;
                            }
                            if (!is_safe_direct_child_name(key_sv)) {
                                rep.report(ErrorIO::InvalidArgument, "transfer::Raw: unsafe child name '{}' in memory dir", key_sv);
                                return false;
                            }
                            const std::filesystem::path next_dst = job.cur_dst / std::string(strip_trailing_sep(key_sv));
                            if (child.is_directory()) {
                                if (child.is_memory()) {
                                    std::filesystem::create_directories(next_dst, ec);
                                    if (ec) {
                                        rep.report(ErrorIO::FilesystemError, "transfer::Raw: create_directories('{}') failed: {}", next_dst.string(), ec.message());
                                        return false;
                                    }
                                    stack.push_back(MemToDiskJob{&child, next_dst});
                                } else {
                                    const auto sub_src_root = std::filesystem::path{std::string_view(child.path)}.lexically_normal();
                                    if (!copy_disk_dir_iterative(child, sub_src_root, next_dst, true, chunk_size, overwrite, rep)) {
                                        return false;
                                    }
                                }
                            } else {
                                if (child.is_disk() && !child.is_regular()) {
                                    continue;
                                }
                                Entry file_dst = Entry::disk_path(next_dst.string(), rep, dst.get_allocator());
                                if (!copy_regular_stream(child, file_dst, chunk_size, overwrite, rep)) {
                                    return false;
                                }
                            }
                        }
                    }

                    dst.type = EntryType::Directory;
                    ensure_trailing_sep(dst.path);
                    dst.m_scanned = false;
                    dst.m_subs.clear();
                    dst.m_flat_subs.clear();
                    return true;
                }

                // Memory dir -> Memory dir（先检查祖先/后代关系，再显式迭代栈深拷贝）
                if (is_memory_tree_related(src, dst) || is_memory_tree_related(dst, src)) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Raw: source and destination memory directories overlap (self/ancestor/descendant)");
                    return false;
                }
                struct MemToMemJob {
                    const Entry* sdir;
                    Entry* ddir;
                };
                std::vector<MemToMemJob> stack;
                stack.reserve(16);
                stack.push_back(MemToMemJob{&src, &dst});
                while (!stack.empty()) {
                    const auto job = stack.back();
                    stack.pop_back();
                    for (const auto& [k, child] : job.sdir->m_subs) {
                        const std::string_view key_sv(k);
                        if (job.sdir->is_ignored_key(key_sv) || child.invalid()) {
                            continue;
                        }
                        if (child.is_directory()) {
                            if (!child.is_memory()) {
                                rep.report(ErrorIO::UnsupportedOperation, "transfer::Raw: cannot deep-copy mounted disk directory '{}' into memory dir", std::string_view(child.path));
                                return false;
                            }
                            auto& sub_dst = (*job.ddir)[key_sv];
                            sub_dst = Entry::memory_dir(dst.get_allocator(), key_sv);
                            stack.push_back(MemToMemJob{&child, &sub_dst});
                        } else {
                            auto& sub_dst = (*job.ddir)[key_sv];
                            sub_dst = load_entry_from_memory(dst.get_allocator(), key_sv);
                            if (!copy_regular_stream(child, sub_dst, chunk_size, overwrite, rep)) {
                                return false;
                            }
                        }
                    }
                }
                return true;
            }

            // 3. 磁盘目录 -> 磁盘目录
            if (!dst.is_disk() || dst.path.empty()) {
                rep.report(ErrorIO::UnsupportedOperation, "transfer::Raw: directory transfer requires a disk destination path");
                return false;
            }
            const std::filesystem::path src_root = std::filesystem::path{std::string_view(src.path)}.lexically_normal();
            const std::filesystem::path dst_root = std::filesystem::path{std::string_view(dst.path)}.lexically_normal();
            if (!copy_disk_dir_iterative(src, src_root, dst_root, true, chunk_size, overwrite, rep)) {
                return false;
            }
            dst.type = EntryType::Directory;
            ensure_trailing_sep(dst.path);
            dst.m_scanned = false;
            dst.m_subs.clear();
            dst.m_flat_subs.clear();
            return true;
        }

    } // namespace transfer

    // ==================== traverse_files ====================

    TraverseData traverse_files(
        std::string_view root_path,
        const TraverseConfig& cfg,
        Reporter rep,
        std::pmr::memory_resource* mr
    ) {
        TraverseData ret(mr);
        if (root_path.empty()) {
            rep.report(ErrorIO::NotFound, "traverse_files called with empty path");
            return ret;
        }
        if (root_path.find('\0') != std::string_view::npos) {
            rep.report(ErrorIO::InvalidArgument, "traverse_files rejected path containing embedded NUL byte");
            return ret;
        }

        std::error_code ec;
        std::filesystem::path root(root_path);
        if (root.is_relative()) {
            root = std::filesystem::current_path(ec) / root;
        }
        root = root.lexically_normal();
        ret.root_absolute.assign(root.string());
        ensure_trailing_sep(ret.root_absolute);

        if (!std::filesystem::is_directory(root, ec)) {
            rep.report(
                ErrorIO::NotDirectory,
                "traverse_files target '{}' is not a directory",
                std::string_view(ret.root_absolute)
            );
            return ret;
        }

        std::array<bool, 10> allow {};
        for (EntryType t : cfg.keep) {
            const int idx = static_cast<int>(t) + 1;
            if (idx >= 0 && idx < static_cast<int>(allow.size())) {
                allow[static_cast<std::size_t>(idx)] = true;
            }
        }

        int cur_depth = 0;
        std::deque<std::filesystem::path> cur_layer;
        std::deque<std::filesystem::path> next_layer;
        cur_layer.push_back(root);

        while (!cur_layer.empty() && (cfg.depth < 0 || cur_depth < cfg.depth)) {
            for (const auto& dir_path : cur_layer) {
                std::error_code dir_ec;
                std::filesystem::directory_iterator it(
                    dir_path,
                    std::filesystem::directory_options::skip_permission_denied,
                    dir_ec
                );
                if (dir_ec) {
                    rep.report(
                        ErrorIO::FilesystemError,
                        "Failed to open directory '{}': {}",
                        dir_path.string(),
                        dir_ec.message()
                    );
                    continue;
                }

                for (const auto& dirent : it) {
                    std::error_code st_ec;
                    const auto sym_st = dirent.symlink_status(st_ec);
                    if (st_ec) {
                        rep.report(
                            ErrorIO::FilesystemError,
                            "Failed to stat '{}': {}",
                            dirent.path().string(),
                            st_ec.message()
                        );
                        continue;
                    }

                    Entry entry(mr);
                    entry.type = from_fs_type(sym_st.type());
                    entry.path.assign(dirent.path().string());
                    if (entry.type == EntryType::Directory) {
                        ensure_trailing_sep(entry.path);
                    }
                    std::error_code lw_ec;
                    entry.last_write = dirent.last_write_time(lw_ec);

                    bool ignored = false;
                    const std::string_view rel = ret.relative_path(entry);
                    for (const auto& pred : cfg.ignore) {
                        if (pred && pred(rel)) {
                            ignored = true;
                            break;
                        }
                    }
                    if (ignored) {
                        continue;
                    }

                    if (entry.type == EntryType::Directory &&
                        (cfg.depth < 0 || cur_depth + 1 < cfg.depth)) {
                        next_layer.push_back(dirent.path());
                    }

                    const int idx = static_cast<int>(entry.type) + 1;
                    if (idx >= 0 && idx < static_cast<int>(allow.size()) &&
                        allow[static_cast<std::size_t>(idx)]) {
                        ret.entries.emplace_back(std::move(entry));
                    }
                }
            }
            cur_layer.swap(next_layer);
            next_layer.clear();
            ++cur_depth;
        }

        return ret;
    }

}

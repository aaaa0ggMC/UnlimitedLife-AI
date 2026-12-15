#include <alib0/io.h>

#include <array>
#include <deque>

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

    Entry load_entry(
        std::string_view path,
        Reporter rep,
        std::pmr::memory_resource* mr
    ) {
        Entry entry(mr);
        entry.path.assign(path);

        if (path.empty()) {
            entry.type = EntryType::NotFound;
            rep.report(ErrorIO::NotFound, "load_entry called with empty path");
            return entry;
        }
        if (path.find('\0') != std::string_view::npos) {
            entry.path.clear();
            entry.type = EntryType::NotFound;
            rep.report(ErrorIO::InvalidArgument, "load_entry rejected path containing embedded NUL byte");
            return entry;
        }

        std::error_code ec;
        const std::filesystem::path fs_path(path);
        const auto lst = std::filesystem::symlink_status(fs_path, ec);
        if (ec || lst.type() == std::filesystem::file_type::not_found) {
            entry.type = EntryType::NotFound;
            rep.report(
                ErrorIO::NotFound,
                "Path '{}' not found: {}",
                path,
                ec ? ec.message() : std::string("no such file or directory")
            );
            return entry;
        }

        entry.type = from_fs_type(lst.type());
        if (entry.type == EntryType::Directory) {
            ensure_trailing_sep(entry.path);
        }
        std::error_code lw_ec;
        entry.last_write = std::filesystem::last_write_time(fs_path, lw_ec);
        return entry;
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
            rep.report(ErrorIO::NotFound, "Entry::file_size called on invalid entry");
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
            return false;
        }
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
        if (m_scanned) {
            return;
        }
        m_scanned = true;
        m_subs.clear();

        if (m_source != EntrySource::Disk || type != EntryType::Directory) {
            return;
        }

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
        m_scanned = false;
        m_flat_subs.clear();
        scan_subs(rep);
    }

    void Entry::sync(Reporter rep) {
        m_ignored.clear();
        rescan(rep);
    }

    void Entry::ignore(std::string_view key) {
        const std::string_view trimmed = strip_trailing_sep(key);
        if (trimmed.empty()) return;
        m_ignored.emplace(trimmed);
        if (auto it = m_subs.find(trimmed); it != m_subs.end()) {
            m_subs.erase(it);
        }
        std::pmr::string with_sep(trimmed, get_allocator());
        with_sep.push_back(io_path_sep);
        if (auto it = m_subs.find(with_sep); it != m_subs.end()) {
            m_subs.erase(it);
        }
        if (auto it = m_flat_subs.find(trimmed); it != m_flat_subs.end()) {
            m_flat_subs.erase(it);
        }
        if (auto it = m_flat_subs.find(with_sep); it != m_flat_subs.end()) {
            m_flat_subs.erase(it);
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
            type = EntryType::NotFound;
            return true;
        }

        const std::filesystem::path fs_path{std::string_view(path)};
        if (is_filesystem_root(fs_path)) {
            rep.report(ErrorIO::InvalidArgument, "Entry::rm refused to delete filesystem root '{}'", std::string_view(path));
            return false;
        }

        std::error_code ec;
        const auto lst = std::filesystem::symlink_status(fs_path, ec);
        if (ec || lst.type() == std::filesystem::file_type::not_found) {
            type = EntryType::NotFound;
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

        type = EntryType::NotFound;
        m_subs.clear();
        m_flat_subs.clear();
        m_scanned = false;
        return true;
    }

    const Entry& Entry::operator[](std::string_view name) const {
        if (!is_safe_direct_child_name(name) || type != EntryType::Directory || m_source != EntrySource::Disk) {
            return invalid_entry();
        }
        if (is_ignored_key(name)) {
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
        if (!is_safe_direct_child_name(name) || type != EntryType::Directory || m_source != EntrySource::Disk) {
            return mutable_invalid_entry();
        }
        if (is_ignored_key(name)) {
            return mutable_invalid_entry();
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
        return mutable_invalid_entry();
    }

    const Entry& Entry::operator()(std::string_view rel_path) const {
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
        auto [it, _] = m_flat_subs.emplace(std::move(key), std::move(probed));
        return it->second;
    }

    Entry& Entry::operator()(std::string_view rel_path) {
        const Entry& res = static_cast<const Entry*>(this)->operator()(rel_path);
        if (res.invalid()) {
            return mutable_invalid_entry();
        }
        return const_cast<Entry&>(res);
    }

    IOContext Entry::open(const IOOpenOptions& opts, Reporter rep) const {
        if (m_source == EntrySource::Memory) {
            if (m_mem_owned) {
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

        bool Raw::transfer(const Entry& src, Entry& dst, Reporter rep) const {
            if (src.invalid()) {
                rep.report(ErrorIO::NotFound, "transfer::Raw: source entry is invalid");
                return false;
            }

            // 1. 单文件 / 内存 -> 单文件 / 内存（统一走 IOContext 分页流式拷贝）
            if (!src.is_directory()) {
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
                if (dst.is_disk() && dst.is_directory()) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Raw: cannot copy regular entry into directory '{}'", std::string_view(dst.path));
                    return false;
                }
                if (dst.is_disk() && src.is_disk()) {
                    std::error_code ec;
                    const auto cs = std::filesystem::weakly_canonical(std::filesystem::path(std::string_view(src.path)), ec);
                    const auto cd = std::filesystem::weakly_canonical(std::filesystem::path(std::string_view(dst.path)), ec);
                    if (!ec && cs == cd) {
                        rep.report(ErrorIO::InvalidArgument, "transfer::Raw: source and destination refer to the same file '{}'", std::string_view(src.path));
                        return false;
                    }
                    if (!overwrite && std::filesystem::exists(std::filesystem::path(std::string_view(dst.path)), ec)) {
                        rep.report(ErrorIO::InvalidArgument, "transfer::Raw: destination '{}' already exists", std::string_view(dst.path));
                        return false;
                    }
                }

                IOContext rctx = src.open(OpenMode::Read, IOBackend::Auto, rep);
                if (!rctx.is_open()) {
                    return false;
                }
                IOContext wctx = dst.open(OpenMode::Write, IOBackend::Std, rep);
                if (!wctx.is_open()) {
                    return false;
                }

                const std::size_t pg = (chunk_size > 0) ? chunk_size : io_default_page_size;
                for (auto page : rctx.pages(pg, rep)) {
                    if (!wctx.write_all(page, rep)) {
                        return false;
                    }
                }
                if (!wctx.flush(rep)) {
                    return false;
                }
                wctx.close(rep);

                if (dst.is_disk()) {
                    dst.type = EntryType::Regular;
                    std::error_code lw_ec;
                    dst.last_write = std::filesystem::last_write_time(std::filesystem::path(std::string_view(dst.path)), lw_ec);
                } else {
                    dst.type = EntryType::Regular;
                }
                return true;
            }

            // 2. 目录 -> 目录（仅 Disk -> Disk，严格防移动到自身子目录 + 显式迭代栈 + 尊重 ignore()）
            if (!dst.is_disk() || dst.path.empty()) {
                rep.report(ErrorIO::UnsupportedOperation, "transfer::Raw: directory transfer requires a disk destination path");
                return false;
            }

            std::error_code ec;
            const std::filesystem::path src_root = std::filesystem::path(std::string_view(src.path)).lexically_normal();
            const std::filesystem::path dst_root = std::filesystem::path(std::string_view(dst.path)).lexically_normal();
            const auto canon_src = std::filesystem::weakly_canonical(src_root, ec);
            if (ec) {
                rep.report(ErrorIO::FilesystemError, "transfer::Raw: failed to canonicalize '{}': {}", std::string_view(src.path), ec.message());
                return false;
            }
            const auto canon_dst = std::filesystem::weakly_canonical(dst_root, ec);
            if (ec) {
                rep.report(ErrorIO::FilesystemError, "transfer::Raw: failed to canonicalize '{}': {}", std::string_view(dst.path), ec.message());
                return false;
            }
            if (is_path_within_dir(canon_dst, canon_src, true)) {
                rep.report(
                    ErrorIO::InvalidArgument,
                    "transfer::Raw: refusing to copy/move directory '{}' into itself or its descendant '{}'",
                    std::string_view(src.path),
                    std::string_view(dst.path)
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
            stack.push_back(DirJob{src_root, dst_root, true});

            const std::size_t pg = (chunk_size > 0) ? chunk_size : io_default_page_size;

            while (!stack.empty()) {
                DirJob job = std::move(stack.back());
                stack.pop_back();

                std::filesystem::directory_iterator it(job.cur_src, ec);
                if (ec) {
                    rep.report(ErrorIO::FilesystemError, "transfer::Raw: directory_iterator('{}') failed: {}", job.cur_src.string(), ec.message());
                    return false;
                }
                for (const auto& dirent : it) {
                    const std::string fname = dirent.path().filename().string();
                    if (job.is_top && src.is_ignored_key(fname)) {
                        continue;
                    }
                    const auto lst = dirent.symlink_status(ec);
                    if (ec) {
                        rep.report(ErrorIO::FilesystemError, "transfer::Raw: symlink_status('{}') failed: {}", dirent.path().string(), ec.message());
                        return false;
                    }
                    // 不跟随软链接，防止软链接穿透目录树
                    if (lst.type() == std::filesystem::file_type::symlink) {
                        continue;
                    }
                    const std::filesystem::path next_dst = job.cur_dst / fname;
                    if (lst.type() == std::filesystem::file_type::directory) {
                        std::filesystem::create_directories(next_dst, ec);
                        if (ec) {
                            rep.report(ErrorIO::FilesystemError, "transfer::Raw: create_directories('{}') failed: {}", next_dst.string(), ec.message());
                            return false;
                        }
                        stack.push_back(DirJob{dirent.path(), next_dst, false});
                    } else if (lst.type() == std::filesystem::file_type::regular) {
                        Entry child_src = load_entry(dirent.path().string(), rep, src.get_allocator());
                        Entry child_dst(dst.get_allocator());
                        child_dst.path.assign(next_dst.string());
                        child_dst.type = EntryType::NotFound;

                        IOContext rctx = child_src.open(OpenMode::Read, IOBackend::Auto, rep);
                        if (!rctx.is_open()) return false;
                        IOContext wctx = child_dst.open(OpenMode::Write, IOBackend::Std, rep);
                        if (!wctx.is_open()) return false;
                        for (auto page : rctx.pages(pg, rep)) {
                            if (!wctx.write_all(page, rep)) return false;
                        }
                        if (!wctx.flush(rep)) return false;
                    }
                }
            }

            dst.type = EntryType::Directory;
            ensure_trailing_sep(dst.path);
            dst.sync(Reporter::silent());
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

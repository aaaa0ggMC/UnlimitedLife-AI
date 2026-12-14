#include <alib0/io.h>

#include <array>
#include <cerrno>
#include <cstdio>
#include <deque>

namespace alib0 {

    namespace internal {

        std::optional<std::size_t> probe_file_size(std::string_view path, Reporter& rep) {
            std::error_code ec;
            const auto sz = std::filesystem::file_size(std::filesystem::path(path), ec);
            if (ec) {
                rep.report(
                    ErrorIO::FilesystemError,
                    "Failed to query file_size for '{}': {}",
                    path,
                    ec.message()
                );
                return std::nullopt;
            }
            return static_cast<std::size_t>(sz);
        }

        std::size_t read_file_raw(
            std::string_view path,
            void* dst,
            std::size_t max_bytes,
            Reporter& rep
        ) {
            std::string path_z(path);
            FILE* fp = std::fopen(path_z.c_str(), "rb");
            if (fp == nullptr) {
                const int err_no = errno;
                rep.report(
                    ErrorIO::OpenFailed,
                    "Failed to open '{}' for reading: {}",
                    path,
                    errno_to_string(err_no)
                );
                return 0;
            }

            const std::size_t n = std::fread(dst, 1, max_bytes, fp);
            if (n < max_bytes && std::ferror(fp) != 0) {
                const int err_no = errno;
                rep.report(
                    ErrorIO::ReadFailed,
                    "Failed while reading '{}': {}",
                    path,
                    errno_to_string(err_no)
                );
            }
            std::fclose(fp);
            return n;
        }

        std::size_t write_file_raw(
            std::string_view path,
            const void* src,
            std::size_t bytes,
            bool append,
            Reporter& rep
        ) {
            std::string path_z(path);
            FILE* fp = std::fopen(path_z.c_str(), append ? "ab" : "wb");
            if (fp == nullptr) {
                const int err_no = errno;
                rep.report(
                    ErrorIO::OpenFailed,
                    "Failed to open '{}' for writing: {}",
                    path,
                    errno_to_string(err_no)
                );
                return 0;
            }

            std::size_t written = 0;
            if (bytes > 0) {
                written = std::fwrite(src, 1, bytes, fp);
                if (written != bytes) {
                    const int err_no = errno;
                    rep.report(
                        ErrorIO::WriteFailed,
                        "Failed while writing '{}': {}",
                        path,
                        errno_to_string(err_no)
                    );
                }
            }
            std::fclose(fp);
            return written;
        }

    }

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
    }

    // ==================== Entry ====================

    const Entry& Entry::invalid_entry() noexcept {
        static const Entry s_invalid;
        return s_invalid;
    }

    Entry load_entry(
        std::string_view path,
        bool require_exists,
        std::pmr::memory_resource* mr,
        Reporter rep
    ) {
        Entry entry(mr);
        entry.path.assign(path);

        if (path.empty()) {
            entry.type = EntryType::NotFound;
            if (require_exists) {
                rep.report(ErrorIO::NotFound, "load_entry called with empty path");
            }
            return entry;
        }

        std::error_code ec;
        const auto st = std::filesystem::status(std::filesystem::path(path), ec);
        if (ec || st.type() == std::filesystem::file_type::not_found) {
            entry.type = EntryType::NotFound;
            if (require_exists) {
                rep.report(
                    ErrorIO::NotFound,
                    "Path '{}' not found: {}",
                    path,
                    ec ? ec.message() : std::string("no such file or directory")
                );
            }
            return entry;
        }

        entry.type = from_fs_type(st.type());
        if (entry.type == EntryType::Directory) {
            ensure_trailing_sep(entry.path);
        }
        std::error_code lw_ec;
        entry.last_write = std::filesystem::last_write_time(std::filesystem::path(path), lw_ec);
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
        auto sz = internal::probe_file_size(path, rep);
        if (!sz.has_value()) {
            return std::nullopt;
        }
        return static_cast<std::uint64_t>(*sz);
    }

    bool Entry::updated(Reporter rep) {
        if (invalid()) {
            return false;
        }
        std::error_code ec;
        const auto t = std::filesystem::last_write_time(std::filesystem::path(path), ec);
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

    void Entry::scan_subs(Reporter rep) const {
        if (m_scanned) {
            return;
        }
        m_scanned = true;
        m_subs.clear();

        if (type != EntryType::Directory) {
            return;
        }

        TraverseConfig cfg;
        cfg.depth = 1;
        cfg.keep = {
            EntryType::Regular, EntryType::Directory, EntryType::Symlink,
            EntryType::Block,   EntryType::Character, EntryType::Fifo,
            EntryType::Socket,  EntryType::Unknown
        };
        auto data = traverse_files(path, cfg, get_allocator(), rep);
        for (auto& sub : data.entries) {
            std::pmr::string key(data.relative_path(sub), get_allocator());
            m_subs.emplace(std::move(key), std::move(sub));
        }
    }

    void Entry::rescan(Reporter rep) const {
        m_scanned = false;
        m_flat_subs.clear();
        scan_subs(rep);
    }

    const Entry& Entry::operator[](std::string_view name) const {
        if (name.empty() || type != EntryType::Directory) {
            return invalid_entry();
        }
        if (!m_scanned) {
            scan_subs();
        }
        if (auto it = m_subs.find(name); it != m_subs.end()) {
            return it->second;
        }
        // 目录条目在缓存中以路径分隔符结尾，自动补齐一次查找
        if (name.back() != '/' && name.back() != '\\') {
            std::pmr::string key(name, get_allocator());
            key.push_back(io_path_sep);
            if (auto it = m_subs.find(key); it != m_subs.end()) {
                return it->second;
            }
        }
        return invalid_entry();
    }

    const Entry& Entry::operator()(std::string_view rel_path) const {
        if (rel_path.empty() || type != EntryType::Directory) {
            return invalid_entry();
        }
        if (m_scanned) {
            if (const Entry& hit = (*this)[rel_path]; hit.valid()) {
                return hit;
            }
        }
        if (auto it = m_flat_subs.find(rel_path); it != m_flat_subs.end()) {
            return it->second;
        }

        std::filesystem::path combined{std::string_view(path)};
        combined /= std::filesystem::path(rel_path);
        const std::string norm = combined.lexically_normal().string();

        Entry probed = load_entry(norm, false, get_allocator());
        if (probed.invalid()) {
            return invalid_entry();
        }
        std::pmr::string key(rel_path, get_allocator());
        auto [it, _] = m_flat_subs.emplace(std::move(key), std::move(probed));
        return it->second;
    }

    bool Entry::create_directories(Reporter rep) {
        if (path.empty()) {
            rep.report(ErrorIO::NotFound, "Entry::create_directories called with empty path");
            return false;
        }
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(std::string_view(path)), ec);
        if (ec) {
            rep.report(
                ErrorIO::FilesystemError,
                "Failed to create directories '{}': {}",
                std::string_view(path),
                ec.message()
            );
            return false;
        }
        type = EntryType::Directory;
        ensure_trailing_sep(path);
        std::error_code lw_ec;
        last_write = std::filesystem::last_write_time(std::filesystem::path(std::string_view(path)), lw_ec);
        return true;
    }

    bool Entry::remove(Reporter rep) {
        if (path.empty()) {
            return false;
        }
        std::error_code ec;
        const bool ok = std::filesystem::remove(std::filesystem::path(std::string_view(path)), ec);
        if (ec) {
            rep.report(
                ErrorIO::FilesystemError,
                "Failed to remove '{}': {}",
                std::string_view(path),
                ec.message()
            );
            return false;
        }
        if (ok) {
            type = EntryType::NotFound;
            m_subs.clear();
            m_flat_subs.clear();
            m_scanned = false;
        }
        return ok;
    }

    std::uint64_t Entry::remove_all(Reporter rep) {
        if (path.empty()) {
            return 0;
        }
        std::error_code ec;
        const auto count = std::filesystem::remove_all(std::filesystem::path(std::string_view(path)), ec);
        if (ec) {
            rep.report(
                ErrorIO::FilesystemError,
                "Failed to remove_all '{}': {}",
                std::string_view(path),
                ec.message()
            );
            return 0;
        }
        type = EntryType::NotFound;
        m_subs.clear();
        m_flat_subs.clear();
        m_scanned = false;
        return static_cast<std::uint64_t>(count);
    }

    // ==================== traverse_files ====================

    TraverseData traverse_files(
        std::string_view root_path,
        const TraverseConfig& cfg,
        std::pmr::memory_resource* mr,
        Reporter rep
    ) {
        TraverseData ret(mr);
        if (root_path.empty()) {
            rep.report(ErrorIO::NotFound, "traverse_files called with empty path");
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

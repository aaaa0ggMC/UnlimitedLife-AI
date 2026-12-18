#include "io_transfer.h"

#include <array>
#include <atomic>
#include <mutex>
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
            if (name.empty() || name == "." || name == ".." || name.contains(':')) return false;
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

    namespace internal {
        struct Binding {
            std::pmr::string name;
            std::weak_ptr<Resource> parent;
            std::shared_ptr<const Binding> previous;
            Binding(std::string_view name, std::pmr::memory_resource* mr) : name(name, mr) {}
        };
        struct Directory {
            Entry::SubMap subs, flat;
            std::pmr::unordered_set<std::pmr::string, TransparentStringHash, TransparentStringEqual> ignored;
            bool scanned = false;
            explicit Directory(std::pmr::memory_resource* mr) : subs(mr), flat(mr), ignored(mr) {}
        };

        static std::filesystem::path metadata_path(std::string_view name) {
            std::filesystem::path p(name);
            if (!p.has_filename() && p.has_relative_path()) return p.parent_path();
            return p;
        }

        template<class T, class... Args>
        auto allocate(std::pmr::memory_resource* mr, Args&&... args) {
            return std::allocate_shared<T>(std::pmr::polymorphic_allocator<T>(mr), std::forward<Args>(args)...);
        }

        struct Resource {
            std::pmr::memory_resource* mr;
            const EntrySource source;
            std::atomic<EntryType> kind;
            std::shared_ptr<Directory> dir;

            Resource(std::pmr::memory_resource* mr, EntrySource src, EntryType type)
                : mr(mr), source(src), kind(type) {}
            virtual ~Resource() = default;
            virtual std::string_view location() const noexcept { return {}; }
            virtual IOContext open(const Entry& entry, const IOOpenOptions& opts, Reporter rep) = 0;
            virtual std::optional<std::uint64_t> size(Reporter) { return std::nullopt; }
            virtual bool refresh(Reporter) { return true; }
            virtual void invalidate() noexcept {}
            virtual std::optional<std::filesystem::file_time_type> stamp() const { return std::nullopt; }
            virtual std::span<const std::byte> bytes() const noexcept { return {}; }
            virtual bool ready() const noexcept { return true; }
            virtual bool materialize(Reporter) { return true; }
            virtual bool clear() { return false; }
        };

        struct NativeResource final : Resource {
            std::pmr::string path;
            std::size_t depth = 0;
            mutable std::mutex mutex;
            std::optional<std::uint64_t> length;
            std::optional<std::filesystem::file_time_type> modified;

            NativeResource(std::string_view name, std::pmr::memory_resource* mr)
                : Resource(mr, EntrySource::Disk, EntryType::None), path(name, mr) {}
            std::string_view location() const noexcept override { return path; }
            IOContext open(const Entry& entry, const IOOpenOptions& opts, Reporter rep) override {
                return IOContext::open(entry, opts, rep);
            }
            void invalidate() noexcept override { kind.store(EntryType::None, std::memory_order_release); }
            std::optional<std::uint64_t> size(Reporter) override {
                std::lock_guard lock(mutex);
                return length;
            }
            std::optional<std::filesystem::file_time_type> stamp() const override {
                std::lock_guard lock(mutex);
                return modified;
            }
            bool refresh(Reporter rep) override {
                const auto p = metadata_path(path);
                std::error_code ec;
                EntryType next = EntryType::NotFound;
                std::optional<std::uint64_t> bytes;
                std::optional<std::filesystem::file_time_type> time;
#if defined(__linux__)
                struct stat st {};
                if (::lstat(p.c_str(), &st) == 0) {
                    if (S_ISREG(st.st_mode)) {
                        next = EntryType::Regular;
                        bytes = st.st_size;
                    } else if (S_ISDIR(st.st_mode)) next = EntryType::Directory;
                    else if (S_ISLNK(st.st_mode)) next = EntryType::Symlink;
                    else if (S_ISBLK(st.st_mode)) next = EntryType::Block;
                    else if (S_ISCHR(st.st_mode)) next = EntryType::Character;
                    else if (S_ISFIFO(st.st_mode)) next = EntryType::Fifo;
                    else if (S_ISSOCK(st.st_mode)) next = EntryType::Socket;
                    else next = EntryType::Unknown;
                    using namespace std::chrono;
                    time = file_clock::from_sys(sys_seconds(seconds(st.st_mtim.tv_sec)) + nanoseconds(st.st_mtim.tv_nsec));
                } else if (errno != ENOENT) ec = std::error_code(errno, std::generic_category());
#else
                next = from_fs_type(std::filesystem::symlink_status(p, ec).type());
                if (ec == std::errc::no_such_file_or_directory) {
                    ec.clear();
                    next = EntryType::NotFound;
                }
                if (!ec && next == EntryType::Regular) bytes = std::filesystem::file_size(p, ec);
                if (!ec && next != EntryType::NotFound && next != EntryType::Symlink)
                    time = std::filesystem::last_write_time(p, ec);
#endif
                if (ec) {
                    rep.report(ErrorIO::FilesystemError, "Cannot inspect '{}': {}", path, ec.message());
                    return false;
                }
                if (next != EntryType::Directory && next != EntryType::NotFound &&
                    (path.ends_with('/') || path.ends_with(io_path_sep))) {
                    rep.report(ErrorIO::NotDirectory, "Expected a directory at '{}'", path);
                    return false;
                }
                std::lock_guard lock(mutex);
                const auto old = kind.load(std::memory_order_relaxed);
                if (old != next && dir && (old == EntryType::Directory || next == EntryType::Directory)) {
                    dir->subs.clear();
                    dir->flat.clear();
                    dir->scanned = false;
                }
                length = bytes;
                modified = time;
                kind.store(next, std::memory_order_release);
                return true;
            }
        };

        struct MemoryDirectory final : Resource {
            explicit MemoryDirectory(std::pmr::memory_resource* mr)
                : Resource(mr, EntrySource::Memory, EntryType::Directory) {}
            IOContext open(const Entry&, const IOOpenOptions&, Reporter rep) override {
                rep.report(ErrorIO::InvalidArgument, "Cannot open a directory as a stream");
                return {};
            }
            bool clear() override { dir.reset(); return true; }
        };

        struct ViewResource final : Resource {
            std::span<const std::byte> view;
            explicit ViewResource(std::span<const std::byte> data)
                : Resource(std::pmr::get_default_resource(), EntrySource::Memory, EntryType::Regular), view(data) {}
            std::span<const std::byte> bytes() const noexcept override { return view; }
            std::optional<std::uint64_t> size(Reporter) override { return view.size(); }
            IOContext open(const Entry& entry, const IOOpenOptions& opts, Reporter rep) override {
                if (opts.mode != OpenMode::Read) {
                    rep.report(ErrorIO::UnsupportedOperation, "Cannot write to borrowed memory");
                    return {};
                }
                return IOContext::from_memory_view(view, entry.path());
            }
        };

        struct OwnedResource : Resource, std::enable_shared_from_this<OwnedResource> {
            source::Buffer buffer;
            explicit OwnedResource(source::Buffer data)
                : Resource(data.get_allocator().resource(), EntrySource::Memory, EntryType::Regular), buffer(std::move(data)) {}
            std::span<const std::byte> bytes() const noexcept override {
                return ready() ? std::span<const std::byte>(buffer) : std::span<const std::byte>{};
            }
            bool clear() override { buffer.clear(); return true; }
            std::optional<std::uint64_t> size(Reporter) override { return buffer.size(); }
            IOContext open(const Entry& entry, const IOOpenOptions& opts, Reporter) override {
                return IOContext::from_shared_memory({shared_from_this(), &buffer}, opts.mode, entry.path());
            }
        };

        // 锁和加载器只存在于延迟文件。并发只读打开共享一次成功的加载，失败可重试。
        struct LazyResource final : OwnedResource {
            std::mutex mutex;
            std::atomic<bool> loaded {false};
            const std::optional<std::uint64_t> expected;
            source::LazyMemory::Loader loader;
            LazyResource(std::optional<std::uint64_t> size, source::LazyMemory::Loader fn)
                : OwnedResource({}), expected(size), loader(std::move(fn)) {}
            bool ready() const noexcept override { return loaded.load(std::memory_order_acquire); }
            std::optional<std::uint64_t> size(Reporter rep) override {
                if (!ready() && expected) return expected;
                if (!materialize(rep)) return std::nullopt;
                return buffer.size();
            }
            bool materialize(Reporter rep) override {
                if (ready()) return true;
                std::lock_guard lock(mutex);
                if (ready()) return true;
                source::Buffer temp(mr);
                if (!loader(temp, rep)) return false;
                if (expected && temp.size() != *expected) {
                    rep.report(ErrorIO::ReadFailed, "Lazy file: expected {} bytes, got {}", *expected, temp.size());
                    return false;
                }
                buffer = std::move(temp);
                loader = nullptr;
                loaded.store(true, std::memory_order_release);
                return true;
            }
            bool clear() override {
                std::lock_guard lock(mutex);
                loader = nullptr;
                buffer.clear();
                loaded.store(true, std::memory_order_release);
                return true;
            }
            IOContext open(const Entry& entry, const IOOpenOptions& opts, Reporter rep) override {
                if (opts.mode == OpenMode::Write || opts.mode == OpenMode::ReadWriteCreate) clear();
                else if (!materialize(rep)) return {};
                return OwnedResource::open(entry, opts, rep);
            }
        };
    }

    Entry::Entry(std::shared_ptr<internal::Resource> resource, std::string_view name)
        : m_resource(std::move(resource)) {
        if (!name.empty()) m_binding = internal::allocate<internal::Binding>(get_allocator(), name, get_allocator());
    }

    Entry::Entry(Entry&& other) noexcept : m_resource(std::move(other.m_resource)), m_binding(other.m_binding) {}

    Entry& Entry::operator=(const Entry& other) {
        if (this == &other) return *this;
        if (m_parent && m_parent->source != EntrySource::Memory) {
            Reporter{}.report(ErrorIO::UnsupportedOperation, "Only memory directories allow mounting");
            return *this;
        }
        // 目录槽位的名字不随被挂载的资源改变。禁止产生共享所有权环。
        if (m_parent && other.is_memory() && other.is_directory()) {
            std::vector<const Entry*> stack {&other};
            std::unordered_set<const internal::Resource*> visited;
            while (!stack.empty()) {
                auto* node = stack.back()->m_resource.get();
                stack.pop_back();
                if (node == m_parent) {
                    Reporter{}.report(ErrorIO::InvalidArgument, "Mount would introduce a directory cycle");
                    return *this;
                }
                if (!node || !node->dir || !visited.insert(node).second) continue;
                for (const auto& [_, child] : node->dir->subs)
                    if (child.is_memory() && child.is_directory()) stack.push_back(&child);
            }
        }
        if (!m_parent) m_binding = other.m_binding;
        m_resource = other.m_resource;
        return *this;
    }

    Entry& Entry::operator=(Entry&& other) {
        if (this != &other) {
            if (m_parent) return *this = static_cast<const Entry&>(other);
            m_binding = other.m_binding;
            m_resource = std::move(other.m_resource);
        }
        return *this;
    }

    std::pmr::memory_resource* Entry::get_allocator() const noexcept {
        if (m_resource) return m_resource->mr;
        return m_parent ? m_parent->mr : std::pmr::get_default_resource();
    }

    std::string_view Entry::native_path() const noexcept {
        return m_resource ? m_resource->location() : std::string_view{};
    }

    std::string_view Entry::path() const noexcept {
        return m_binding ? std::string_view(m_binding->name) : native_path();
    }

    void Entry::bind_child(Entry& child, std::string_view name) const {
        if (child.m_binding && child.m_binding->previous == m_binding && child.m_parent == m_resource.get()) return;
        if (is_disk() && !child.m_parent) {
            auto& native = static_cast<internal::NativeResource&>(*child.m_resource);
            native.depth = static_cast<const internal::NativeResource&>(*m_resource).depth + 1;
        }
        auto binding = internal::allocate<internal::Binding>(get_allocator(), name, get_allocator());
        binding->parent = m_resource;
        binding->previous = m_binding;
        child.m_binding = std::move(binding);
        child.m_parent = m_resource.get();
    }

    Entry Entry::parent() const noexcept {
        Entry result;
        if (valid() && m_binding) {
            result.m_resource = m_binding->parent.lock();
            if (result.m_resource) result.m_binding = m_binding->previous;
        }
        return result;
    }

    bool Entry::valid() const noexcept { return m_resource != nullptr; }

    namespace internal {
        // 不依赖父句柄是否仍存活；允许 rm 删除末端链接本身。
        static bool check_chain(const Resource& resource, bool include_leaf, Reporter rep) {
            if (resource.source != EntrySource::Disk) return true;
            const auto& native = static_cast<const NativeResource&>(resource);
            if (!native.depth) return true;
            auto path = metadata_path(native.path);
            for (std::size_t i = 0; i <= native.depth; ++i, path = path.parent_path()) {
                if (!i && !include_leaf) continue;
                std::error_code ec;
                const auto status = std::filesystem::symlink_status(path, ec);
                if (!i && ec == std::errc::no_such_file_or_directory) continue;
                if (ec || std::filesystem::is_symlink(status) || (i && !std::filesystem::is_directory(status))) {
                    rep.report(ErrorIO::InvalidArgument, "Unsafe or unavailable VFS path '{}'", path.string());
                    return false;
                }
            }
            return true;
        }
    }

    bool Entry::check_access(Reporter rep) const {
        if (!m_resource) {
            rep.report(ErrorIO::InvalidArgument, "No resource bound to '{}'", path());
            return false;
        }
        if (is_disk() && m_binding && !static_cast<const internal::NativeResource&>(*m_resource).depth) {
            std::error_code ec;
            const auto status = std::filesystem::symlink_status(internal::metadata_path(native_path()), ec);
            if (std::filesystem::is_symlink(status) || (ec && ec != std::errc::no_such_file_or_directory)) {
                rep.report(ErrorIO::InvalidArgument, "Unsafe mounted path '{}'", native_path());
                return false;
            }
        }
        return internal::check_chain(*m_resource, true, rep);
    }

    EntrySource Entry::source() const noexcept {
        if (m_resource) return m_resource->source;
        return m_parent ? m_parent->source : EntrySource::Disk;
    }

    EntryType Entry::cached_type() const noexcept {
        return m_resource ? m_resource->kind.load(std::memory_order_acquire) : EntryType::NotFound;
    }

    EntryType Entry::type(Reporter rep) const {
        const auto cached = cached_type();
        if (cached != EntryType::None) return cached;
        return sync_metadata(rep) ? cached_type() : EntryType::None;
    }

    bool Entry::exists(Reporter rep) const {
        const auto t = type(rep);
        return t != EntryType::None && t != EntryType::NotFound;
    }

    bool Entry::sync_metadata(Reporter rep) const {
        if (!m_resource) {
            rep.report(ErrorIO::NotFound, "Cannot inspect an empty handle");
            return false;
        }
        return internal::check_chain(*m_resource, false, rep) && m_resource->refresh(rep);
    }

    std::optional<std::filesystem::file_time_type> Entry::update_time(Reporter rep) const {
        if (!exists(rep)) return std::nullopt;
        return m_resource->stamp();
    }

    std::optional<std::uint64_t> Entry::file_size(Reporter rep) const {
        const auto t = type(rep);
        if (t == EntryType::Regular) return m_resource->size(rep);
        if (t != EntryType::None)
            rep.report(t == EntryType::NotFound ? ErrorIO::NotFound : ErrorIO::UnsupportedOperation,
                       "Cannot query size of '{}' ({})", path(), entry_type_name(t));
        return std::nullopt;
    }

    bool Entry::updated(Reporter rep) {
        if (is_memory()) return false;
        const auto old = m_resource ? m_resource->stamp() : std::nullopt;
        if (!sync_metadata(rep)) return false;
        if (!exists(rep)) {
            rep.report(ErrorIO::NotFound, "Entry::updated: '{}' not found", path());
            return false;
        }
        return old && old != m_resource->stamp();
    }

    bool Entry::is_materialized() const noexcept { return is_memory() && valid() && m_resource->ready(); }

    bool Entry::materialize(Reporter rep) const {
        if (!is_memory() || !is_regular(rep)) {
            rep.report(ErrorIO::UnsupportedOperation, "materialize requires a memory file");
            return false;
        }
        return m_resource->materialize(rep);
    }

    std::span<const std::byte> Entry::memory_span() const noexcept {
        return m_resource ? m_resource->bytes() : std::span<const std::byte>{};
    }

    const Entry& Entry::invalid_entry() noexcept {
        static const Entry invalid;
        return invalid;
    }

    Entry& Entry::mutable_invalid_entry() noexcept {
        static thread_local Entry invalid;
        invalid = Entry{};
        return invalid;
    }

    Entry source::Memory::load(EntryType type, std::pmr::memory_resource* mr, Reporter rep) {
        if (!mr) mr = std::pmr::get_default_resource();
        if (type == EntryType::Directory) return Entry(internal::allocate<internal::MemoryDirectory>(mr, mr));
        if (type == EntryType::Regular) return load_entry_from_memory(mr);
        rep.report(ErrorIO::InvalidArgument, "Unsupported Memory node type");
        return {};
    }

    Entry source::Memory::load(EntryType type, Reporter rep) {
        return load(type, std::pmr::get_default_resource(), rep);
    }

    Entry Entry::disk_path(std::string_view name, Reporter rep, std::pmr::memory_resource* mr) {
        return load_entry(name, rep, mr);
    }

    Entry source::Native::load(std::string_view name, Reporter rep, std::pmr::memory_resource* mr) {
        if (name.empty() || name.contains('\0')) {
            rep.report(ErrorIO::InvalidArgument, "Native: empty path or embedded NUL");
            return {};
        }
        if (!mr) mr = std::pmr::get_default_resource();
        return Entry(internal::allocate<internal::NativeResource>(mr, name, mr));
    }

    Entry source::Native::load(std::string_view name, std::pmr::memory_resource* mr, Reporter rep) {
        return load(name, rep, mr);
    }

    Entry load_entry_from_memory(source::Buffer data, std::string_view name) {
        auto* mr = data.get_allocator().resource();
        return Entry(internal::allocate<internal::OwnedResource>(mr, std::move(data)), name);
    }

    Entry load_entry_from_memory_view(std::span<const std::byte> data, std::string_view name) {
        return Entry(std::make_shared<internal::ViewResource>(data), name);
    }

    Entry source::Memory::load(Reporter rep) { return load(EntryType::Directory, rep); }
    Entry source::Memory::load(std::pmr::memory_resource* mr, Reporter rep) { return load(EntryType::Directory, mr, rep); }
    Entry source::Memory::load(Buffer data, Reporter) { return load_entry_from_memory(std::move(data)); }
    Entry source::MemoryView::load(std::span<const std::byte> data, Reporter) { return load_entry_from_memory_view(data); }
    Entry source::MemoryView::load(std::string_view text, Reporter) { return load_entry_from_memory_view(text); }
    Entry source::LazyMemory::load(std::optional<std::uint64_t> size, Loader loader, Reporter rep) {
        if (!loader) {
            rep.report(ErrorIO::InvalidArgument, "LazyMemory requires a loader");
            return {};
        }
        return Entry(std::make_shared<internal::LazyResource>(size, std::move(loader)));
    }

    internal::Directory& Entry::directory() const {
        auto& dir = m_resource->dir;
        if (!dir) dir = internal::allocate<internal::Directory>(get_allocator(), get_allocator());
        return *dir;
    }

    void Entry::adopt_children(Entry& staged) {
        // 暂存树尚未发布，Binding 均由 bind_child 创建。原地修正首层，
        // 保留后代 previous 引用的同一对象，直接遍历也能沿挂载链返回目标。
        if (!staged.m_resource->dir) return;
        for (auto& [_, child] : staged.m_resource->dir->subs) {
            auto binding = std::const_pointer_cast<internal::Binding>(child.m_binding);
            binding->parent = m_resource;
            binding->previous = m_binding;
            child.m_parent = m_resource.get();
        }
        m_resource->dir = std::move(staged.m_resource->dir);
    }

    void Entry::invalidate_metadata() const noexcept {
        if (m_resource) m_resource->invalidate();
    }

    void Entry::invalidate_children() const {
        if (!m_resource || !m_resource->dir) return;
        auto& dir = *m_resource->dir;
        dir.subs.clear();
        dir.flat.clear();
        dir.scanned = false;
    }

    bool Entry::has_ignored() const noexcept {
        return m_resource && m_resource->dir && !m_resource->dir->ignored.empty();
    }

    const Entry::SubMap& Entry::children(Reporter rep) const {
        scan_subs(rep);
        static const SubMap empty;
        return m_resource && m_resource->dir && (is_memory() || m_resource->dir->scanned) ? m_resource->dir->subs : empty;
    }

    std::size_t Entry::elements_size(Reporter rep) const { return children(rep).size(); }

    std::string_view Entry::filename() const noexcept {
        std::string_view sv(path());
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

    bool Entry::is_ignored_key(std::string_view key) const noexcept {
        if (!has_ignored()) return false;
        const auto& ignored = m_resource->dir->ignored;
        return ignored.contains(key) || ignored.contains(strip_trailing_sep(key));
    }

    void Entry::scan_subs(Reporter rep) const {
        const auto t = type(rep);
        if (t == EntryType::NotFound) {
            rep.report(ErrorIO::NotFound, "Cannot enumerate missing entry '{}'", path());
            return;
        }
        if (t != EntryType::Directory || is_memory()) return;
        auto& dir = directory();
        if (dir.scanned) return;
        if (!check_access(rep)) return;
        std::error_code ec;
        SubMap subs(get_allocator());
        for (std::filesystem::directory_iterator it(native_path(), ec), end; !ec && it != end; it.increment(ec)) {
            const auto name = it->path().filename().string();
            if (!is_safe_direct_child_name(name) || is_ignored_key(name)) continue;
            auto child = load_entry(it->path().string(), get_allocator(), rep);
            subs.emplace(std::pmr::string(name, get_allocator()), std::move(child));
        }
        if (ec) {
            rep.report(ErrorIO::FilesystemError, "Cannot enumerate '{}': {}", native_path(), ec.message());
            return;
        }
        dir.subs = std::move(subs);
        for (auto& [name, child] : dir.subs) bind_child(child, name);
        dir.scanned = true;
    }

    void Entry::rescan(Reporter rep) const {
        if (!is_disk()) return;
        invalidate_children();
        scan_subs(rep);
    }

    void Entry::sync(Reporter rep) {
        if (!sync_metadata(rep)) return;
        if (has_ignored()) directory().ignored.clear();
        if (is_disk() && is_directory(rep)) rescan(rep);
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
        if (is_memory()) {
            if (!valid()) {
                *this = load_entry<source::Memory>(kind, get_allocator(), rep);
                return valid();
            }
            if (type(rep) == kind) return true;
            rep.report(ErrorIO::InvalidArgument, "Entry::create: type conflict at '{}'", path());
            return false;
        }
        if (!internal::valid_creation(native_path(), kind, rep) || !check_access(rep) || !sync_metadata(rep)) return false;
        if (type(rep) == kind) return true;
        if (exists(rep)) {
            rep.report(ErrorIO::InvalidArgument, "Entry::create: type conflict at '{}'", path());
            return false;
        }
        const auto p = internal::metadata_path(native_path());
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
        if (type(rep) == kind) return true;
        rep.report(ErrorIO::FilesystemError, "Entry::create failed for '{}'", path());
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
                       "Entry::create requires a directory: '{}'", path());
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
        if (native_path().empty()) {
            rep.report(ErrorIO::InvalidArgument, "Entry::create: invalid directory path");
            return false;
        }
        if (!check_access(rep)) return false;
        auto base = internal::metadata_path(native_path());
#if defined(_WIN32)
        if (!sync_metadata(rep) || !is_directory()) return false;
        rest = rel_path;
        while (!rest.empty()) {
            base /= internal::take_component(rest);
            auto child = load_entry(base.string(), rep, get_allocator());
            if (child.invalid() || !child.create(rest.empty() ? kind : EntryType::Directory, rep)) return false;
        }
#else
        if (!internal::create_beneath(base, rel_path, kind, rep)) return false;
#endif
        invalidate_children();
        if (!sync_metadata(rep)) return false;
        if (is_directory()) return true;
        rep.report(ErrorIO::NotDirectory, "Entry::create: directory '{}' changed during creation", path());
        return false;
    }

    void Entry::ignore(std::string_view key) {
        const std::string_view trimmed = strip_trailing_sep(key);
        if (trimmed.empty()) return;
        // 先独立拷贝 key，避免 key 借用自 m_subs 内部字符串导致 erase 后悬空
        std::pmr::string owned(trimmed, get_allocator());
        if (!is_directory()) return;
        auto& dir = directory();
        dir.ignored.emplace(owned);
        if (is_disk()) {
            dir.subs.erase(owned);
            dir.flat.erase(owned);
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
        if (is_memory()) {
            if (!m_resource->clear()) {
                rep.report(ErrorIO::UnsupportedOperation, "Cannot remove borrowed memory");
                return false;
            }
            m_resource.reset();
            return true;
        }

        if (!internal::check_chain(*m_resource, false, rep)) return false;
        const auto fs_path = internal::metadata_path(native_path());
        if (is_filesystem_root(fs_path)) {
            rep.report(ErrorIO::InvalidArgument, "Entry::rm refused to delete filesystem root '{}'", path());
            return false;
        }

        std::error_code ec;
        const auto lst = std::filesystem::symlink_status(fs_path, ec);
        if (ec || lst.type() == std::filesystem::file_type::not_found) {
            m_resource->kind.store(EntryType::NotFound, std::memory_order_release);
            invalidate_children();
            rep.report(ErrorIO::NotFound, "Entry::rm target '{}' not found", path());
            return false;
        }

        // 软链接只删链接本身，绝不跟随删除目标目录！
        if (lst.type() == std::filesystem::file_type::symlink) {
            const bool removed = std::filesystem::remove(fs_path, ec);
            if (ec || !removed) {
                rep.report(ErrorIO::FilesystemError, "Entry::rm symlink '{}' failed: {}", path(), ec.message());
                return false;
            }
        } else if (lst.type() == std::filesystem::file_type::directory) {
            std::filesystem::remove_all(fs_path, ec);
            if (ec) {
                rep.report(ErrorIO::FilesystemError, "Entry::rm directory '{}' failed: {}", path(), ec.message());
                return false;
            }
        } else {
            const bool removed = std::filesystem::remove(fs_path, ec);
            if (ec || !removed) {
                rep.report(ErrorIO::FilesystemError, "Entry::rm file '{}' failed: {}", path(), ec.message());
                return false;
            }
        }

        m_resource->kind.store(EntryType::NotFound, std::memory_order_release);
        invalidate_children();
        return true;
    }

    const Entry& Entry::operator[](std::string_view name) const {
        if (!is_safe_direct_child_name(name) || !is_directory() || is_ignored_key(name)) return invalid_entry();
        const auto key = strip_trailing_sep(name);
        scan_subs();
        if (auto* child = directory().subs.find_ptr(key)) {
            bind_child(*child, key);
            return *child;
        }
        return invalid_entry();
    }

    Entry& Entry::operator[](std::string_view name) {
        if (!is_safe_direct_child_name(name) || is_ignored_key(name)) return mutable_invalid_entry();
        const auto key = strip_trailing_sep(name);
        if (is_memory()) {
            if (!is_directory()) return mutable_invalid_entry();
            auto& subs = directory().subs;
            auto* child = subs.find_ptr(key);
            if (!child) child = subs.try_emplace(std::pmr::string(key, get_allocator())).first;
            bind_child(*child, key);
            return *child;
        }
        auto& child = std::as_const(*this)[key];
        return child.valid() ? const_cast<Entry&>(child) : mutable_invalid_entry();
    }

    const Entry& Entry::operator()(std::string_view rel_path) const {
        if (!internal::safe_relative_path(rel_path) || is_ignored_key(rel_path)) return invalid_entry();
        const Entry* dir = this;
        while (!rel_path.empty()) {
            const auto part = internal::take_component(rel_path);
            if (!dir->is_directory() || dir->is_ignored_key(part)) return invalid_entry();
            if (dir->is_memory()) {
                dir = &(*dir)[part];
                continue;
            }
            if (!dir->check_access(Reporter::silent())) return invalid_entry();
            auto& cache = dir->directory();
            Entry* child = cache.subs.find_ptr(part);
            if (!child) child = cache.flat.find_ptr(part);
            if (!child) {
                const auto p = std::filesystem::path(dir->native_path()) / part;
                auto entry = load_entry(p.string(), dir->get_allocator(), Reporter::silent());
                if (!entry.exists(Reporter::silent())) return invalid_entry();
                child = cache.flat.emplace(std::pmr::string(part, dir->get_allocator()), std::move(entry)).first;
            }
            dir->bind_child(*child, part);
            dir = child;
        }
        return *dir;
    }

    Entry& Entry::operator()(std::string_view rel_path) {
        const Entry& res = static_cast<const Entry*>(this)->operator()(rel_path);
        if (res.invalid()) {
            return mutable_invalid_entry();
        }
        return const_cast<Entry&>(res);
    }

    IOContext Entry::open(const IOOpenOptions& opts, Reporter rep) const {
        if (!valid()) {
            rep.report(ErrorIO::NotFound, "Cannot open an empty handle");
            return {};
        }
        return m_resource->open(*this, opts, rep);
    }

    namespace internal {
        static IOContext open_native(const Entry& file, IOOpenOptions opts, Reporter rep) {
            if (!file.is_disk()) {
                rep.report(ErrorIO::UnsupportedOperation, "Native access requires a native resource");
                return {};
            }
            return file.open(opts, rep);
        }
    }

    IOContext native::Sync::open(const Entry& e, OpenMode mode, Reporter rep) const {
        return internal::open_native(e, {.mode = mode, .backend = IOBackend::Std}, rep);
    }
    IOContext native::Mmap::open(const Entry& e, OpenMode mode, Reporter rep) const {
        return internal::open_native(e, {.mode = mode, .backend = IOBackend::Mmap, .allow_fallback = false}, rep);
    }
    IOContext native::Async::open(const Entry& e, OpenMode mode, Reporter rep) const {
        return internal::open_native(e, {.mode = mode, .backend = IOBackend::Auto, .queue_depth = queue_depth}, rep);
    }
    IOContext native::IOUring::open(const Entry& e, OpenMode mode, Reporter rep) const {
        return internal::open_native(e, {.mode = mode, .backend = IOBackend::IOUring, .queue_depth = queue_depth,
                                         .allow_fallback = allow_fallback}, rep);
    }


    namespace transfer {

        namespace {

            inline bool memory_entries_alias(const Entry& src, const Entry& dst) noexcept {
                if (&src == &dst || src.same_resource(dst)) {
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
                        std::string_view(src.native_path()),
                        entry_type_name(src.type(rep))
                    );
                    return false;
                }
                if (dst.is_disk() && dst.native_path().empty()) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Raw: destination disk entry has empty path");
                    return false;
                }
                if (dst.is_directory()) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Raw: cannot copy regular entry into directory '{}'", std::string_view(dst.native_path()));
                    return false;
                }
                if (memory_entries_alias(src, dst)) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Raw: source and destination alias the same memory buffer '{}'", std::string_view(src.native_path()));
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
                    if (cur == &target || cur->same_resource(target)) {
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
                                    if (!internal::check_output_node(next_dst, rep)) return false;
                                    std::filesystem::create_directories(next_dst, ec);
                                    if (ec) {
                                        rep.report(ErrorIO::FilesystemError, "transfer::Raw: create_directories('{}') failed: {}", next_dst.string(), ec.message());
                                        return false;
                                    }
                                    stack.push_back(DirJob{dirent.path(), next_dst, false});
                                } else if (lst.type() == std::filesystem::file_type::regular) {
                                    auto child_src = load_entry(dirent.path().string(), rep, src_root_entry.get_allocator());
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
            if (!src.exists(rep)) {
                rep.report(ErrorIO::NotFound, "transfer::Raw: source entry is invalid");
                return false;
            }

            if (!src.check_access(rep) || !dst.check_access(rep)) return false;
            // 1. 单文件 / 内存 -> 单文件 / 内存
            if (!src.is_directory()) {
                return copy_regular_stream(src, dst, chunk_size, overwrite, rep);
            }
            if (dst.is_disk() && !internal::check_output_node(internal::metadata_path(dst.native_path()), rep)) return false;

            // 2. 内存虚拟目录 -> 磁盘目录 / 内存虚拟目录（100% 迭代栈，零递归）
            if (src.is_memory()) {
                if (dst.is_memory() && !dst.is_directory()) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Raw: cannot copy memory directory into non-directory memory entry '{}'", std::string_view(dst.native_path()));
                    return false;
                }
                if (dst.is_disk() && dst.native_path().empty()) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Raw: destination disk directory has empty path");
                    return false;
                }

                if (dst.is_disk()) {
                    std::error_code ec;
                    const std::filesystem::path dst_root = std::filesystem::path{std::string_view(dst.native_path())}.lexically_normal();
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

                        for (const auto& [k, child] : job.mem_dir->children(rep)) {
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
                                if (!internal::check_output_node(next_dst, rep)) return false;
                                if (child.is_memory()) {
                                    std::filesystem::create_directories(next_dst, ec);
                                    if (ec) {
                                        rep.report(ErrorIO::FilesystemError, "transfer::Raw: create_directories('{}') failed: {}", next_dst.string(), ec.message());
                                        return false;
                                    }
                                    stack.push_back(MemToDiskJob{&child, next_dst});
                                } else {
                                    if (!child.check_access(rep)) return false;
                                    const auto sub_src_root = std::filesystem::path{std::string_view(child.native_path())}.lexically_normal();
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

                    dst.invalidate_children();
                    if (!dst.sync_metadata(rep)) return false;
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
                    for (const auto& [k, child] : job.sdir->children(rep)) {
                        const std::string_view key_sv(k);
                        if (job.sdir->is_ignored_key(key_sv) || child.invalid()) {
                            continue;
                        }
                        if (child.is_directory()) {
                            if (!child.is_memory()) {
                                rep.report(ErrorIO::UnsupportedOperation, "transfer::Raw: cannot deep-copy mounted disk directory '{}' into memory dir", std::string_view(child.native_path()));
                                return false;
                            }
                            auto& sub_dst = (*job.ddir)[key_sv];
                            sub_dst = load_entry<source::Memory>(dst.get_allocator(), rep);
                            stack.push_back(MemToMemJob{&child, &sub_dst});
                        } else {
                            auto& sub_dst = (*job.ddir)[key_sv];
                            sub_dst = load_entry<source::Memory>(EntryType::Regular, dst.get_allocator(), rep);
                            if (!copy_regular_stream(child, sub_dst, chunk_size, overwrite, rep)) {
                                return false;
                            }
                        }
                    }
                }
                return true;
            }

            // 3. 磁盘目录 -> 磁盘目录
            if (!dst.is_disk() || dst.native_path().empty()) {
                rep.report(ErrorIO::UnsupportedOperation, "transfer::Raw: directory transfer requires a disk destination path");
                return false;
            }
            const std::filesystem::path src_root = std::filesystem::path{std::string_view(src.native_path())}.lexically_normal();
            const std::filesystem::path dst_root = std::filesystem::path{std::string_view(dst.native_path())}.lexically_normal();
            if (!copy_disk_dir_iterative(src, src_root, dst_root, true, chunk_size, overwrite, rep)) {
                return false;
            }
            dst.invalidate_children();
            if (!dst.sync_metadata(rep)) return false;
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

                    const auto type = from_fs_type(sym_st.type());
                    auto name = dirent.path().string();
                    if (type == EntryType::Directory) name += io_path_sep;
                    auto entry = load_entry(name, mr, rep);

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

                    if (type == EntryType::Directory &&
                        (cfg.depth < 0 || cur_depth + 1 < cfg.depth)) {
                        next_layer.push_back(dirent.path());
                    }

                    const int idx = static_cast<int>(type) + 1;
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

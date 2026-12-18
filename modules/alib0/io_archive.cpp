#include "io_transfer.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#if !defined(_WIN32)
    #include <fcntl.h>
    #include <sys/stat.h>
    #include <unistd.h>
#endif

#if defined(ALIB0_HAS_ZLIB) && ALIB0_HAS_ZLIB
    #include <zlib.h>
    #define ALIB0_INTERNAL_ZLIB_ENABLED 1
#else
    #define ALIB0_INTERNAL_ZLIB_ENABLED 0
#endif

namespace alib0 {

    namespace internal {

        constexpr std::size_t kTarBlockSize = 512;

        inline bool is_path_within_dir_local(
            const std::filesystem::path& candidate,
            const std::filesystem::path& base_dir,
            bool allow_equal
        ) {
            const auto rel = candidate.lexically_relative(base_dir);
            if (rel.empty()) return false;
            const std::string s = rel.generic_string();
            if (s == ".") return allow_equal;
            if (s == ".." || s.starts_with("../")) return false;
            return true;
        }

        inline std::uint64_t current_unix_seconds() noexcept {
            const auto now = std::chrono::system_clock::now();
            const auto secs = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
            return secs > 0 ? static_cast<std::uint64_t>(secs) : 0ULL;
        }

        inline std::uint64_t file_time_to_unix_seconds(std::filesystem::file_time_type ft) noexcept {
            if (ft == std::filesystem::file_time_type{}) {
                return current_unix_seconds();
            }
            const auto sys_now = std::chrono::system_clock::now();
            const auto file_now = std::filesystem::file_time_type::clock::now();
            const auto sys_tp = std::chrono::time_point_cast<std::chrono::seconds>(sys_now + (ft - file_now));
            const auto secs = sys_tp.time_since_epoch().count();
            return secs > 0 ? static_cast<std::uint64_t>(secs) : 0ULL;
        }

        inline void write_octal(char* dst, std::size_t width, std::uint64_t val) noexcept {
            // 末尾留 1 字节 '\0'，其余填前导 '0'
            dst[width - 1] = '\0';
            for (std::size_t i = width - 1; i-- > 0;) {
                dst[i] = static_cast<char>('0' + (val & 7ULL));
                val >>= 3;
            }
        }

        /// 将归档内相对路径拆分为 ustar 的 prefix(<=155) 与 name(<=100)
        inline bool split_ustar_path(
            std::string_view rel_path,
            std::string_view& out_prefix,
            std::string_view& out_name
        ) noexcept {
            out_prefix = {};
            out_name = {};
            if (rel_path.empty()) return false;
            if (rel_path.size() <= 100) {
                out_name = rel_path;
                return true;
            }
            if (rel_path.size() > 256) {
                return false;
            }
            // 在允许范围内找合适的 '/' 拆分点
            const std::size_t max_prefix = std::min<std::size_t>(155, rel_path.size() - 1);
            for (std::size_t pos = max_prefix; pos > 0; --pos) {
                if (rel_path[pos] == '/') {
                    const std::string_view pfx = rel_path.substr(0, pos);
                    const std::string_view nm = rel_path.substr(pos + 1);
                    if (!pfx.empty() && !nm.empty() && pfx.size() <= 155 && nm.size() <= 100) {
                        out_prefix = pfx;
                        out_name = nm;
                        return true;
                    }
                }
            }
            return false;
        }

        /// 构造标准 POSIX.1-1988 ustar 512 字节头块
        inline bool build_ustar_header(
            std::array<std::byte, kTarBlockSize>& hdr,
            std::string_view rel_path,
            char typeflag,
            std::uint64_t file_size,
            std::uint64_t mtime_sec,
            std::uint32_t mode,
            Reporter& rep
        ) {
            // ustar 11 位八进制字段（size 与 mtime）上限为 2^33 - 1
            constexpr std::uint64_t kMaxUstarOctal = (1ULL << 33) - 1ULL;
            if (file_size > kMaxUstarOctal) {
                rep.report(
                    ErrorIO::UnsupportedOperation,
                    "transfer::Archive: entry '{}' size {} exceeds POSIX ustar 8 GiB limit",
                    rel_path,
                    file_size
                );
                return false;
            }
            if (mtime_sec > kMaxUstarOctal) {
                mtime_sec = kMaxUstarOctal;
            }

            std::string_view prefix;
            std::string_view name;
            if (!split_ustar_path(rel_path, prefix, name)) {
                rep.report(
                    ErrorIO::InvalidArgument,
                    "transfer::Archive: path '{}' exceeds POSIX ustar 255-byte name/prefix limit",
                    rel_path
                );
                return false;
            }

            hdr.fill(std::byte{0});
            char* raw = reinterpret_cast<char*>(hdr.data());

            std::memcpy(raw + 0, name.data(), name.size());
            write_octal(raw + 100, 8, mode);
            write_octal(raw + 108, 8, 0);
            write_octal(raw + 116, 8, 0);
            write_octal(raw + 124, 12, file_size);
            write_octal(raw + 136, 12, mtime_sec);
            std::memset(raw + 148, ' ', 8); // 校验和占位
            raw[156] = typeflag;
            std::memcpy(raw + 257, "ustar", 6); // 含结尾 '\0'
            raw[263] = '0';
            raw[264] = '0';
            std::memcpy(raw + 265, "root", 5);
            std::memcpy(raw + 297, "root", 5);
            write_octal(raw + 329, 8, 0);
            write_octal(raw + 337, 8, 0);
            if (!prefix.empty()) {
                std::memcpy(raw + 345, prefix.data(), prefix.size());
            }

            // 头仅有 512 字节，累加器不必扩展到 64 位。跳过两段必为零的保留区。
            std::uint32_t chksum = 0;
            for (std::size_t i = 0; i < 157; ++i) {
                chksum += static_cast<unsigned char>(hdr[i]);
            }
            for (std::size_t i = 257; i < 345 + prefix.size(); ++i) {
                chksum += static_cast<unsigned char>(hdr[i]);
            }
            write_octal(raw + 148, 7, chksum);
            raw[155] = ' ';
            return true;
        }

        /// 流式输出槽：gz=false 直写 IOContext；gz=true 经 zlib RFC 1952 Gzip 流式压缩写入 IOContext
        class ArchiveSink {
        public:
            ArchiveSink(IOContext& wctx, bool enable_gz, int level) noexcept
                : m_wctx(wctx), m_gz(enable_gz), m_level(level) {}

            ~ArchiveSink() {
#if ALIB0_INTERNAL_ZLIB_ENABLED
                if (m_zinit) {
                    deflateEnd(&m_zs);
                    m_zinit = false;
                }
#endif
            }

            bool init(Reporter& rep) {
                if (!m_gz) {
                    return true;
                }
#if ALIB0_INTERNAL_ZLIB_ENABLED
                const int lvl = std::clamp(m_level, 1, 9);
                std::memset(&m_zs, 0, sizeof(m_zs));
                // windowBits = 15 + 16 启用标准 RFC 1952 Gzip 封装
                const int rc = deflateInit2(
                    &m_zs,
                    lvl,
                    Z_DEFLATED,
                    15 + 16,
                    8,
                    Z_DEFAULT_STRATEGY
                );
                if (rc != Z_OK) {
                    rep.report(ErrorIO::WriteFailed, "transfer::Archive: deflateInit2 failed (rc={})", rc);
                    return false;
                }
                m_zinit = true;
                m_out_buf.resize(64 * 1024);
                return true;
#else
                rep.report(ErrorIO::BackendUnavailable, "transfer::Archive: gzip requested but built without zlib (ALIB0_HAS_ZLIB=0)");
                return false;
#endif
            }

            bool write(std::span<const std::byte> data, Reporter& rep) {
                // 将相邻的小块（头、短正文、补零）合并。大块直接传递，不复制到暂存区。
                if (data.empty()) return true;
                if (data.size() >= io_default_page_size) return drain(rep) && emit(data, rep);
                if (!m_pending) m_pending = std::make_unique_for_overwrite<std::byte[]>(io_default_page_size);
                if (data.size() > io_default_page_size - m_used && !drain(rep)) return false;
                std::memcpy(m_pending.get() + m_used, data.data(), data.size());
                m_used += data.size();
                return true;
            }

        private:
            bool drain(Reporter& rep) {
                if (m_used == 0) return true;
                const auto count = m_used;
                m_used = 0;
                return emit({m_pending.get(), count}, rep);
            }

            bool emit(std::span<const std::byte> data, Reporter& rep) {
                if (data.empty()) {
                    return true;
                }
                if (!m_gz) {
                    return m_wctx.write_all(data, rep);
                }
#if ALIB0_INTERNAL_ZLIB_ENABLED
                std::size_t off = 0;
                constexpr std::size_t kMaxChunk = static_cast<std::size_t>(std::numeric_limits<uInt>::max());
                while (off < data.size()) {
                    const std::size_t step = std::min(data.size() - off, kMaxChunk);
                    m_zs.next_in = reinterpret_cast<Bytef*>(const_cast<std::byte*>(data.data() + off));
                    m_zs.avail_in = static_cast<uInt>(step);
                    while (m_zs.avail_in > 0) {
                        m_zs.next_out = reinterpret_cast<Bytef*>(m_out_buf.data());
                        m_zs.avail_out = static_cast<uInt>(m_out_buf.size());
                        const int rc = deflate(&m_zs, Z_NO_FLUSH);
                        if (rc == Z_STREAM_ERROR) {
                            rep.report(ErrorIO::WriteFailed, "transfer::Archive: zlib deflate stream error");
                            return false;
                        }
                        const std::size_t produced = m_out_buf.size() - m_zs.avail_out;
                        if (produced > 0) {
                            if (!m_wctx.write_all(std::span<const std::byte>(m_out_buf.data(), produced), rep)) {
                                return false;
                            }
                        }
                    }
                    off += step;
                }
                return true;
#else
                (void)rep;
                return false;
#endif
            }

        public:
            bool finish(Reporter& rep) {
                if (!drain(rep)) return false;
                if (!m_gz) {
                    return m_wctx.flush(rep);
                }
#if ALIB0_INTERNAL_ZLIB_ENABLED
                if (!m_zinit) {
                    return false;
                }
                m_zs.next_in = nullptr;
                m_zs.avail_in = 0;
                for (;;) {
                    m_zs.next_out = reinterpret_cast<Bytef*>(m_out_buf.data());
                    m_zs.avail_out = static_cast<uInt>(m_out_buf.size());
                    const int rc = deflate(&m_zs, Z_FINISH);
                    if (rc != Z_OK && rc != Z_STREAM_END) {
                        rep.report(ErrorIO::WriteFailed, "transfer::Archive: zlib deflate finish failed (rc={})", rc);
                        return false;
                    }
                    const std::size_t produced = m_out_buf.size() - m_zs.avail_out;
                    if (produced > 0) {
                        if (!m_wctx.write_all(std::span<const std::byte>(m_out_buf.data(), produced), rep)) {
                            return false;
                        }
                    }
                    if (rc == Z_STREAM_END) {
                        break;
                    }
                }
                deflateEnd(&m_zs);
                m_zinit = false;
                return m_wctx.flush(rep);
#else
                (void)rep;
                return false;
#endif
            }

        private:
            IOContext& m_wctx;
            std::unique_ptr<std::byte[]> m_pending;
            std::size_t m_used = 0;
            bool m_gz = false;
            int m_level = 6;
#if ALIB0_INTERNAL_ZLIB_ENABLED
            z_stream m_zs {};
            bool m_zinit = false;
            std::vector<std::byte> m_out_buf;
#endif
        };

        template<class WriteContent>
        bool write_tar_member(
            ArchiveSink& sink,
            std::string_view rel_path,
            std::uint64_t fsize,
            std::uint64_t mtime,
            WriteContent&& write_content,
            Reporter& rep
        ) {
            std::array<std::byte, kTarBlockSize> hdr {};
            if (!build_ustar_header(hdr, rel_path, '0', fsize, mtime, 0644u, rep)) {
                return false;
            }
            if (!sink.write(hdr, rep)) {
                return false;
            }

            if (fsize && !write_content()) return false;
            const auto rem = fsize % kTarBlockSize;
            static constexpr std::array<std::byte, kTarBlockSize> padding {};
            return !rem || sink.write(std::span(padding).first(kTarBlockSize - rem), rep);
        }

        // 每次归档只分配一个读缓冲；内存条目直接借用原始字节。
        class TarReader {
        public:
            TarReader(ArchiveSink& sink, std::size_t page_size, Reporter rep)
                : sink(sink), page_size(page_size), rep(rep) {}

            bool write(const Entry& entry, std::string_view name) {
                if (entry.is_disk()) return entry.check_access(rep) && write_disk(std::filesystem::path(entry.native_path()), name);
                if (!entry.is_materialized() && !entry.materialize(rep)) return false;
                auto data = entry.memory_span();
                return write_tar_member(sink, name, data.size(), memory_time, [&] {
                    while (!data.empty()) {
                        const auto n = std::min(page_size, data.size());
                        if (!sink.write(data.first(n), rep)) return false;
                        data = data.subspan(n);
                    }
                    return true;
                }, rep);
            }

            bool write_disk(const std::filesystem::path& path, std::string_view name) {
#if !defined(_WIN32)
                // 在打开后的同一描述符上读取一次元数据，避免按路径反复查询和跟随被替换的软链接。
                struct File {
                    int fd;
                    ~File() { if (fd >= 0) ::close(fd); }
                } file { ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK) };
                struct stat st {};
                if (file.fd < 0 || ::fstat(file.fd, &st) != 0) {
                    const auto ec = std::error_code(errno, std::generic_category());
                    rep.report(ErrorIO::OpenFailed, "Archive: cannot open '{}': {}", path.string(), ec.message());
                    return false;
                }
                if (!S_ISREG(st.st_mode) || st.st_size < 0) {
                    rep.report(ErrorIO::UnsupportedOperation, "Archive: not a regular file '{}'", path.string());
                    return false;
                }
                const auto size = static_cast<std::uint64_t>(st.st_size);
                const auto stamp = st.st_mtime > 0 ? static_cast<std::uint64_t>(st.st_mtime) : 0;
                return write_tar_member(sink, name, size, stamp, [&] {
                    const auto capacity = std::min(page_size, io_default_page_size);
                    if (!buffer) buffer = std::make_unique_for_overwrite<std::byte[]>(capacity);
                    auto left = size;
                    while (left) {
                        const auto n = ::read(file.fd, buffer.get(), std::min<std::uint64_t>(left, capacity));
                        if (n < 0 && errno == EINTR) continue;
                        if (n <= 0) {
                            rep.report(ErrorIO::ReadFailed, "Archive: incomplete read of '{}' ({} bytes left)", name, left);
                            return false;
                        }
                        if (!sink.write({buffer.get(), static_cast<std::size_t>(n)}, rep)) return false;
                        left -= n;
                    }
                    return true;
                }, rep);
#else
                auto entry = load_entry(path.string(), rep);
                const auto size = entry.file_size(rep);
                if (!size) return false;
                return write_tar_member(sink, name, *size, file_time_to_unix_seconds(entry.update_time(rep).value_or(std::filesystem::file_time_type{})), [&] {
                    auto in = entry.open(OpenMode::Read, IOBackend::Mixed, rep);
                    if (!in.is_open()) return false;
                    std::uint64_t written = 0;
                    if (!internal::transfer_pages(in, page_size, rep, [&](auto page) {
                        written += page.size();
                        return sink.write(page, rep);
                    })) return false;
                    if (written == *size) return true;
                    rep.report(ErrorIO::ReadFailed, "Archive: size changed while reading '{}'", name);
                    return false;
                }, rep);
#endif
            }

        private:
            ArchiveSink& sink;
            std::size_t page_size;
            Reporter rep;
            const std::uint64_t memory_time = current_unix_seconds();
            std::unique_ptr<std::byte[]> buffer;
        };

        inline bool write_tar_directory(
            ArchiveSink& sink,
            std::string_view rel_path,
            std::uint64_t mtime,
            Reporter& rep
        ) {
            std::string dir_name(rel_path);
            if (dir_name.empty() || dir_name.back() != '/') {
                dir_name.push_back('/');
            }
            std::array<std::byte, kTarBlockSize> hdr {};
            if (!build_ustar_header(hdr, dir_name, '5', 0, mtime, 0755u, rep)) {
                return false;
            }
            return sink.write(hdr, rep);
        }

        // 目录树和内存树挂载的磁盘目录共用同一条迭代遍历路径。
        static bool write_disk_tree(ArchiveSink& sink, TarReader& reader, const Entry& root,
                                    std::string prefix, Reporter& rep) {
            struct Job {
                std::filesystem::path path;
                std::string prefix;
            };
            std::vector<Job> stack;
            stack.push_back({std::filesystem::path(root.native_path()), std::move(prefix)});
            bool top = true;
            while (!stack.empty()) {
                auto job = std::move(stack.back());
                stack.pop_back();
                std::error_code ec;
                std::vector<std::pair<std::string, std::filesystem::file_type>> items;
                for (std::filesystem::directory_iterator it(job.path, ec), end; !ec && it != end; it.increment(ec)) {
                    auto name = it->path().filename().string();
                    if (top && root.is_ignored_key(name)) continue;
                    // 优先用目录迭代器已缓存的类型，常规文件在打开时才查询大小和时间戳。
                    if (it->is_symlink(ec)) continue;
                    if (ec) break;
                    if (it->is_regular_file(ec)) items.emplace_back(std::move(name), std::filesystem::file_type::regular);
                    else if (!ec && it->is_directory(ec)) items.emplace_back(std::move(name), std::filesystem::file_type::directory);
                    if (ec) break;
                }
                if (ec) {
                    rep.report(ErrorIO::FilesystemError, "Cannot enumerate '{}': {}", job.path.string(), ec.message());
                    return false;
                }
                top = false;
                std::sort(items.begin(), items.end());
                const auto first_child = stack.size();
                for (const auto& [name, type] : items) {
                    auto path = job.path / name;
                    const auto rel = job.prefix.empty() ? name : job.prefix + '/' + name;
                    if (type == std::filesystem::file_type::directory) {
                        const auto stamp = std::filesystem::last_write_time(path, ec);
                        if (ec) {
                            rep.report(ErrorIO::FilesystemError, "Cannot stat '{}': {}", path.string(), ec.message());
                            return false;
                        }
                        if (!write_tar_directory(sink, rel, file_time_to_unix_seconds(stamp), rep)) return false;
                        stack.push_back({std::move(path), rel});
                    } else if (!reader.write_disk(path, rel)) return false;
                }
                std::reverse(stack.begin() + first_child, stack.end());
            }
            return true;
        }

    } // namespace internal

    namespace transfer {

        template<bool tar, bool gz>
        bool Archive<tar, gz>::transfer(const Entry& src, Entry& dst, Reporter rep) const {
            using namespace alib0::internal;
            if constexpr (!tar && !gz) {
                Raw raw { .chunk_size = chunk_size, .overwrite = overwrite };
                return raw.transfer(src, dst, rep);
            }

            if (!src.exists(rep)) {
                rep.report(ErrorIO::NotFound, "transfer::Archive: source entry is invalid");
                return false;
            }
            if (!src.check_access(rep) || !dst.check_access(rep)) return false;
            if (dst.is_disk() && dst.native_path().empty()) {
                rep.report(ErrorIO::InvalidArgument, "transfer::Archive: destination disk entry has empty path");
                return false;
            }
            if (dst.is_disk() && dst.is_directory()) {
                rep.report(ErrorIO::InvalidArgument, "transfer::Archive: destination '{}' must be a file or memory entry, not a directory", std::string_view(dst.native_path()));
                return false;
            }
            if (!tar && src.is_directory()) {
                rep.report(ErrorIO::UnsupportedOperation, "transfer::Archive: gzip without tar (tar=false, gz=true) cannot compress a directory; enable tar=true");
                return false;
            }
            if (!src.is_directory() && src.is_disk() && !src.is_regular()) {
                rep.report(ErrorIO::UnsupportedOperation, "transfer::Archive: refusing to archive non-regular disk entry '{}'", std::string_view(src.native_path()));
                return false;
            }

            if (gz) {
#if !ALIB0_INTERNAL_ZLIB_ENABLED
                rep.report(ErrorIO::BackendUnavailable, "transfer::Archive: gzip requested but built without zlib (ALIB0_HAS_ZLIB=0)");
                return false;
#endif
            }
            if (src.is_memory() && dst.is_memory()) {
                const auto s_sp = src.memory_span();
                const auto d_sp = dst.memory_span();
                if (src.same_resource(dst) || &src == &dst ||
                    (s_sp.data() != nullptr && d_sp.data() != nullptr &&
                     (s_sp.data() == d_sp.data() ||
                      (s_sp.data() < d_sp.data() + d_sp.size() && d_sp.data() < s_sp.data() + s_sp.size())))) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Archive: source and destination alias the same memory buffer '{}'", std::string_view(src.native_path()));
                    return false;
                }
            }

            // 防护：磁盘目标文件不得覆盖源文件或落在源目录树内部
            if (!alib0::internal::check_transfer_destination(src, dst, overwrite, rep)) return false;
            if (dst.is_disk() && src.is_disk() && src.is_directory()) {
                std::error_code ec;
                const auto root = std::filesystem::weakly_canonical(std::filesystem::path{std::string_view(src.native_path())}, ec);
                if (!ec) {
                    const auto dest = std::filesystem::weakly_canonical(std::filesystem::path{std::string_view(dst.native_path())}, ec);
                    if (!ec && is_path_within_dir_local(dest, root, true)) {
                        rep.report(ErrorIO::InvalidArgument, "Archive destination is inside source directory");
                        return false;
                    }
                }
                if (ec) {
                    rep.report(ErrorIO::FilesystemError, "Cannot resolve archive paths: {}", ec.message());
                    return false;
                }
            }

            IOContext wctx = dst.open(OpenMode::Write, IOBackend::Std, rep);
            if (!wctx.is_open()) {
                return false;
            }

            ArchiveSink sink(wctx, gz, gzip_level);
            if (!sink.init(rep)) {
                return false;
            }

            const std::size_t pg = (chunk_size > 0) ? chunk_size : io_default_page_size;
            TarReader reader(sink, pg, rep);

            if (!tar) {
                // 纯 Gzip（单文件 / 内存 -> 单文件 / 内存）
                IOContext rctx = src.open(OpenMode::Read, IOBackend::Mixed, rep);
                if (!rctx.is_open()) {
                    return false;
                }
                if (!alib0::internal::transfer_pages(rctx, pg, rep, [&](auto page) {
                    return sink.write(page, rep);
                })) return false;
            } else if (!src.is_directory()) {
                // Tar(+Gz) 单文件 / 内存条目
                std::string_view entry_name = src.filename();
                if (entry_name.empty() || entry_name == "<memory>" || entry_name == "<memory_view>") {
                    entry_name = "data.bin";
                }
                if (!reader.write(src, entry_name)) {
                    return false;
                }
            } else if (src.is_memory()) {
                // Tar(+Gz) 内存虚拟目录树：100% 显式迭代栈（支持混挂 Memory 与 Disk 子文件），确定性字典序输出
                struct MemTarJob {
                    const Entry* dir;
                    std::string rel_prefix;
                };
                std::vector<MemTarJob> stack;
                stack.reserve(16);
                stack.push_back(MemTarJob{&src, {}});

                while (!stack.empty()) {
                    MemTarJob job = std::move(stack.back());
                    stack.pop_back();

                    std::vector<std::pair<std::string_view, const Entry*>> items;
                    items.reserve(job.dir->children(rep).size());
                    for (const auto& [k, child] : job.dir->children(rep)) {
                        const std::string_view key_sv(k);
                        if (job.dir->is_ignored_key(key_sv) || child.invalid()) {
                            continue;
                        }
                        items.emplace_back(key_sv, &child);
                    }
                    const auto by_name = [](const auto& a, const auto& b) { return a.first < b.first; };
                    if (!std::is_sorted(items.begin(), items.end(), by_name)) {
                        std::sort(items.begin(), items.end(), by_name);
                    }

                    std::vector<MemTarJob> sub_dirs;
                    for (const auto& [key_sv, child_ptr] : items) {
                        const Entry& child = *child_ptr;
                        if (job.rel_prefix.empty() && child.is_regular()) {
                            if (!reader.write(child, key_sv)) return false;
                            continue;
                        }
                        const std::string rel = job.rel_prefix.empty()
                            ? std::string(key_sv)
                            : (job.rel_prefix + "/" + std::string(key_sv));
                        if (child.is_directory()) {
                            if (child.is_memory()) {
                                if (!write_tar_directory(sink, rel, current_unix_seconds(), rep)) {
                                    return false;
                                }
                                sub_dirs.push_back(MemTarJob{&child, rel});
                            } else {
                                // 内存目录中挂载了真实磁盘子目录：迭代展开该磁盘目录
                                if (!write_tar_directory(sink, rel, file_time_to_unix_seconds(child.update_time(rep).value_or(std::filesystem::file_time_type{})), rep)) {
                                    return false;
                                }
                                if (!child.check_access(rep) || !write_disk_tree(sink, reader, child, rel, rep)) return false;
                            }
                        } else {
                            if (child.is_disk() && !child.is_regular()) {
                                continue;
                            }
                            if (!reader.write(child, rel)) {
                                return false;
                            }
                        }
                    }

                    for (std::size_t i = sub_dirs.size(); i-- > 0;) {
                        stack.push_back(std::move(sub_dirs[i]));
                    }
                }

            } else {
                if (!write_disk_tree(sink, reader, src, {}, rep)) return false;
            }
            if (tar) {
                static constexpr std::array<std::byte, kTarBlockSize * 2> kEofBlocks {};
                if (!sink.write(kEofBlocks, rep)) {
                    return false;
                }
            }

            if (!sink.finish(rep)) {
                return false;
            }
            wctx.close(rep);

            return true;
        }

        template struct Archive<true, true>;
        template struct Archive<true, false>;
        template struct Archive<false, true>;
        template struct Archive<false, false>;

    } // namespace transfer

}

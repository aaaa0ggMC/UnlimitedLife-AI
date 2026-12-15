#include <alib0/io.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#if defined(ALIB0_HAS_ZLIB) && ALIB0_HAS_ZLIB
    #include <zlib.h>
    #define ALIB0_INTERNAL_ZLIB_ENABLED 1
#else
    #define ALIB0_INTERNAL_ZLIB_ENABLED 0
#endif

namespace alib0 {

    namespace {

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

            std::uint64_t chksum = 0;
            for (std::size_t i = 0; i < kTarBlockSize; ++i) {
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

            bool finish(Reporter& rep) {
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
            bool m_gz = false;
            int m_level = 6;
#if ALIB0_INTERNAL_ZLIB_ENABLED
            z_stream m_zs {};
            bool m_zinit = false;
            std::vector<std::byte> m_out_buf;
#endif
        };

        inline bool write_tar_regular_file(
            ArchiveSink& sink,
            const Entry& file_entry,
            std::string_view rel_path,
            std::size_t page_size,
            Reporter& rep
        ) {
            const auto sz_opt = file_entry.file_size(rep);
            if (!sz_opt.has_value()) {
                return false;
            }
            const std::uint64_t fsize = *sz_opt;
            const std::uint64_t mtime = file_entry.is_disk()
                ? file_time_to_unix_seconds(file_entry.last_write)
                : current_unix_seconds();

            std::array<std::byte, kTarBlockSize> hdr {};
            if (!build_ustar_header(hdr, rel_path, '0', fsize, mtime, 0644u, rep)) {
                return false;
            }
            if (!sink.write(hdr, rep)) {
                return false;
            }

            if (fsize > 0) {
                IOContext rctx = file_entry.open(OpenMode::Read, IOBackend::Mixed, rep);
                if (!rctx.is_open()) {
                    return false;
                }
                std::uint64_t written = 0;
                auto pages = rctx.pages(page_size, rep);
                for (auto it = pages.begin(); it != pages.end(); ++it) {
                    const auto page = *it;
                    if (!sink.write(page, rep)) {
                        return false;
                    }
                    if (it.failed()) {
                        return false;
                    }
                    written += page.size();
                }
                if (written != fsize) {
                    rep.report(
                        ErrorIO::ReadFailed,
                        "transfer::Archive: entry '{}' size changed during read ({} vs {})",
                        rel_path,
                        written,
                        fsize
                    );
                    return false;
                }
                const std::size_t rem = static_cast<std::size_t>(fsize % kTarBlockSize);
                if (rem != 0) {
                    static constexpr std::array<std::byte, kTarBlockSize> kZeroPad {};
                    if (!sink.write(std::span<const std::byte>(kZeroPad.data(), kTarBlockSize - rem), rep)) {
                        return false;
                    }
                }
            }
            return true;
        }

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

    } // namespace

    namespace transfer {

        bool Archive::transfer(const Entry& src, Entry& dst, Reporter rep) const {
            if (!tar && !gz) {
                Raw raw { .chunk_size = chunk_size, .overwrite = overwrite };
                return raw.transfer(src, dst, rep);
            }

            if (src.invalid()) {
                rep.report(ErrorIO::NotFound, "transfer::Archive: source entry is invalid");
                return false;
            }
            if (dst.is_disk() && dst.path.empty()) {
                rep.report(ErrorIO::InvalidArgument, "transfer::Archive: destination disk entry has empty path");
                return false;
            }
            if (dst.is_disk() && dst.is_directory()) {
                rep.report(ErrorIO::InvalidArgument, "transfer::Archive: destination '{}' must be a file or memory entry, not a directory", std::string_view(dst.path));
                return false;
            }
            if (!tar && src.is_directory()) {
                rep.report(ErrorIO::UnsupportedOperation, "transfer::Archive: gzip without tar (tar=false, gz=true) cannot compress a directory; enable tar=true");
                return false;
            }
            if (!src.is_directory() && src.is_disk() && !src.is_regular()) {
                rep.report(ErrorIO::UnsupportedOperation, "transfer::Archive: refusing to archive non-regular disk entry '{}'", std::string_view(src.path));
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
                if (&src == &dst ||
                    (s_sp.data() != nullptr && d_sp.data() != nullptr &&
                     (s_sp.data() == d_sp.data() ||
                      (s_sp.data() < d_sp.data() + d_sp.size() && d_sp.data() < s_sp.data() + s_sp.size())))) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Archive: source and destination alias the same memory buffer '{}'", std::string_view(src.path));
                    return false;
                }
            }

            // 防护：磁盘目标文件不得覆盖源文件或落在源目录树内部
            if (dst.is_disk() && src.is_disk()) {
                std::error_code ec;
                const auto src_p = std::filesystem::path(std::string_view(src.path)).lexically_normal();
                const auto dst_p = std::filesystem::path(std::string_view(dst.path)).lexically_normal();
                const auto canon_src = std::filesystem::weakly_canonical(src_p, ec);
                const auto canon_dst = std::filesystem::weakly_canonical(dst_p, ec);
                if (!ec) {
                    if (src.is_directory()) {
                        if (is_path_within_dir_local(canon_dst, canon_src, true)) {
                            rep.report(
                                ErrorIO::InvalidArgument,
                                "transfer::Archive: refusing to write archive '{}' inside source directory '{}'",
                                std::string_view(dst.path),
                                std::string_view(src.path)
                            );
                            return false;
                        }
                    } else if (canon_src == canon_dst) {
                        rep.report(ErrorIO::InvalidArgument, "transfer::Archive: source and destination refer to the same file '{}'", std::string_view(src.path));
                        return false;
                    }
                }
                if (!overwrite && std::filesystem::exists(dst_p, ec)) {
                    rep.report(ErrorIO::InvalidArgument, "transfer::Archive: destination '{}' already exists", std::string_view(dst.path));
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

            if (!tar) {
                // 纯 Gzip（单文件 / 内存 -> 单文件 / 内存）
                IOContext rctx = src.open(OpenMode::Read, IOBackend::Mixed, rep);
                if (!rctx.is_open()) {
                    return false;
                }
                auto pages = rctx.pages(pg, rep);
                for (auto it = pages.begin(); it != pages.end(); ++it) {
                    if (!sink.write(*it, rep)) {
                        return false;
                    }
                    if (it.failed()) {
                        return false;
                    }
                }
            } else if (!src.is_directory()) {
                // Tar(+Gz) 单文件 / 内存条目
                std::string_view entry_name = src.filename();
                if (entry_name.empty() || entry_name == "<memory>" || entry_name == "<memory_view>") {
                    entry_name = "data.bin";
                }
                if (!write_tar_regular_file(sink, src, entry_name, pg, rep)) {
                    return false;
                }
                static constexpr std::array<std::byte, kTarBlockSize * 2> kEofBlocks {};
                if (!sink.write(kEofBlocks, rep)) {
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
                    items.reserve(job.dir->m_subs.size());
                    for (const auto& [k, child] : job.dir->m_subs) {
                        const std::string_view key_sv(k);
                        if (job.dir->is_ignored_key(key_sv) || child.invalid()) {
                            continue;
                        }
                        items.emplace_back(key_sv, &child);
                    }
                    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
                        return a.first < b.first;
                    });

                    std::vector<MemTarJob> sub_dirs;
                    for (const auto& [key_sv, child_ptr] : items) {
                        const Entry& child = *child_ptr;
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
                                if (!write_tar_directory(sink, rel, file_time_to_unix_seconds(child.last_write), rep)) {
                                    return false;
                                }
                                struct SubDiskJob {
                                    std::filesystem::path abs_dir;
                                    std::string rel_prefix;
                                };
                                std::vector<SubDiskJob> dstack;
                                dstack.push_back(SubDiskJob{
                                    std::filesystem::path(std::string_view(child.path)).lexically_normal(),
                                    rel
                                });
                                std::error_code ec;
                                while (!dstack.empty()) {
                                    SubDiskJob djob = std::move(dstack.back());
                                    dstack.pop_back();
                                    std::vector<std::filesystem::directory_entry> ditems;
                                    std::filesystem::directory_iterator dit(djob.abs_dir, ec);
                                    if (ec) {
                                        rep.report(ErrorIO::FilesystemError, "transfer::Archive: directory_iterator('{}') failed: {}", djob.abs_dir.string(), ec.message());
                                        return false;
                                    }
                                    for (const auto& de : dit) ditems.push_back(de);
                                    std::sort(ditems.begin(), ditems.end(), [](const auto& a, const auto& b) {
                                        return a.path().filename().generic_string() < b.path().filename().generic_string();
                                    });
                                    std::vector<SubDiskJob> next_ds;
                                    for (const auto& de : ditems) {
                                        const auto lst = de.symlink_status(ec);
                                        if (ec || lst.type() == std::filesystem::file_type::symlink) continue;
                                        const std::string fn = de.path().filename().generic_string();
                                        const std::string sub_rel = djob.rel_prefix + "/" + fn;
                                        if (lst.type() == std::filesystem::file_type::directory) {
                                            std::error_code lw_ec;
                                            if (!write_tar_directory(sink, sub_rel, file_time_to_unix_seconds(std::filesystem::last_write_time(de.path(), lw_ec)), rep)) {
                                                return false;
                                            }
                                            next_ds.push_back(SubDiskJob{de.path(), sub_rel});
                                        } else if (lst.type() == std::filesystem::file_type::regular) {
                                            Entry disk_f = load_entry(de.path().string(), rep, src.get_allocator());
                                            if (disk_f.invalid() || !write_tar_regular_file(sink, disk_f, sub_rel, pg, rep)) {
                                                return false;
                                            }
                                        }
                                    }
                                    for (std::size_t i = next_ds.size(); i-- > 0;) {
                                        dstack.push_back(std::move(next_ds[i]));
                                    }
                                }
                            }
                        } else {
                            if (child.is_disk() && !child.is_regular()) {
                                continue;
                            }
                            if (!write_tar_regular_file(sink, child, rel, pg, rep)) {
                                return false;
                            }
                        }
                    }

                    for (std::size_t i = sub_dirs.size(); i-- > 0;) {
                        stack.push_back(std::move(sub_dirs[i]));
                    }
                }

                static constexpr std::array<std::byte, kTarBlockSize * 2> kEofBlocks {};
                if (!sink.write(kEofBlocks, rep)) {
                    return false;
                }
            } else {
                // Tar(+Gz) 目录树：100% 显式迭代栈（严禁递归），自动尊重 ignore()，不跟随软链接
                struct TarDirJob {
                    std::filesystem::path abs_dir;
                    std::string rel_prefix;
                    bool is_top;
                };

                std::vector<TarDirJob> stack;
                stack.reserve(32);
                stack.push_back(TarDirJob{
                    std::filesystem::path(std::string_view(src.path)).lexically_normal(),
                    {},
                    true
                });

                std::error_code ec;
                while (!stack.empty()) {
                    TarDirJob job = std::move(stack.back());
                    stack.pop_back();

                    std::vector<std::pair<std::string, std::filesystem::directory_entry>> items;
                    std::filesystem::directory_iterator it(job.abs_dir, ec);
                    if (ec) {
                        rep.report(ErrorIO::FilesystemError, "transfer::Archive: directory_iterator('{}') failed: {}", job.abs_dir.string(), ec.message());
                        return false;
                    }
                    const std::filesystem::directory_iterator end_it;
                    while (it != end_it) {
                        items.emplace_back(it->path().filename().generic_string(), *it);
                        it.increment(ec);
                        if (ec) {
                            rep.report(ErrorIO::FilesystemError, "transfer::Archive: directory_iterator::increment('{}') failed: {}", job.abs_dir.string(), ec.message());
                            return false;
                        }
                    }
                    // 确定性字典序输出（预先提取排序键避免重复构造临时 string）
                    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
                        return a.first < b.first;
                    });

                    std::vector<TarDirJob> sub_dirs;
                    for (const auto& [fname, dirent] : items) {
                        if (job.is_top && src.is_ignored_key(fname)) {
                            continue;
                        }
                        const auto lst = dirent.symlink_status(ec);
                        if (ec) {
                            rep.report(ErrorIO::FilesystemError, "transfer::Archive: symlink_status('{}') failed: {}", dirent.path().string(), ec.message());
                            return false;
                        }
                        if (lst.type() == std::filesystem::file_type::symlink) {
                            continue;
                        }
                        const std::string rel = job.rel_prefix.empty() ? fname : (job.rel_prefix + "/" + fname);
                        if (lst.type() == std::filesystem::file_type::directory) {
                            std::error_code lw_ec;
                            const auto ft = std::filesystem::last_write_time(dirent.path(), lw_ec);
                            if (!write_tar_directory(sink, rel, file_time_to_unix_seconds(ft), rep)) {
                                return false;
                            }
                            sub_dirs.push_back(TarDirJob{dirent.path(), rel, false});
                        } else if (lst.type() == std::filesystem::file_type::regular) {
                            Entry child(src.get_allocator());
                            child.path.assign(dirent.path().string());
                            child.type = EntryType::Regular;
                            std::error_code lw_ec;
                            child.last_write = dirent.last_write_time(lw_ec);
                            if (!write_tar_regular_file(sink, child, rel, pg, rep)) {
                                return false;
                            }
                        }
                    }

                    // 逆序入栈以保持字典序 DFS 遍历
                    for (std::size_t i = sub_dirs.size(); i-- > 0;) {
                        stack.push_back(std::move(sub_dirs[i]));
                    }
                }

                static constexpr std::array<std::byte, kTarBlockSize * 2> kEofBlocks {};
                if (!sink.write(kEofBlocks, rep)) {
                    return false;
                }
            }

            if (!sink.finish(rep)) {
                return false;
            }
            wctx.close(rep);

            dst.type = EntryType::Regular;
            if (dst.is_disk()) {
                std::error_code lw_ec;
                dst.last_write = std::filesystem::last_write_time(std::filesystem::path(std::string_view(dst.path)), lw_ec);
            }
            return true;
        }

    } // namespace transfer

}

#include <alib0/io.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <mutex>
#include <unordered_set>

#if defined(ALIB0_HAS_ZLIB) && ALIB0_HAS_ZLIB
#include <zlib.h>
#endif

namespace alib0::internal {
#if defined(ALIB0_HAS_ZLIB) && ALIB0_HAS_ZLIB
    namespace zip {
        using Bytes = std::span<const std::byte>;

        // 调用处须先验证整个固定长度字段所在的头部。
        inline std::uint16_t u16(Bytes b, std::size_t at) {
            return std::to_integer<unsigned>(b[at]) | (std::to_integer<unsigned>(b[at + 1]) << 8);
        }
        inline std::uint32_t u32(Bytes b, std::size_t at) {
            return u16(b, at) | (std::uint32_t(u16(b, at + 2)) << 16);
        }

        static bool invalid(Reporter rep, std::string_view why) {
            rep.report(ErrorIO::ReadFailed, "Invalid ZIP: {}", why);
            return false;
        }

        static bool safe_name(std::string_view path) {
            if (path.empty() || path.size() > 4096 || path.contains('\\') || path.contains(':') || path.contains('\0'))
                return false;
            unsigned depth = 0;
            while (true) {
                const auto slash = path.find('/');
                const auto part = path.substr(0, slash);
                if (++depth > 128 || part.empty() || part == "." || part == "..") return false;
#if defined(_WIN32)
                if (part.ends_with('.') || part.ends_with(' ') || part.find_first_of("<>\"|?*") != part.npos) return false;
                std::string stem(part.substr(0, part.find('.')));
                for (char& c : stem) if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
                if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
                    (stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")))) return false;
#endif
                if (slash == path.npos) return true;
                path.remove_prefix(slash + 1);
            }
        }

        struct Record {
            std::string name;
            std::uint32_t offset, end, packed, size, crc;
            std::uint16_t method, flags;
            bool directory;
        };

        static bool parse_record(Bytes& index, Record& r, Reporter rep) {
            if (index.size() < 46 || u32(index, 0) != 0x02014b50) return invalid(rep, "central header");
            const auto name_size = u16(index, 28);
            const std::size_t length = 46u + name_size + u16(index, 30) + u16(index, 32);
            if (index.size() < length) return invalid(rep, "truncated central record");
            r.flags = u16(index, 8);
            r.method = u16(index, 10);
            r.crc = u32(index, 16);
            r.packed = u32(index, 20);
            r.size = u32(index, 24);
            r.offset = u32(index, 42);
            // 只接受普通 ZIP32，允许 DEFLATE 选项、数据描述符及 UTF-8 标记。
            if ((r.flags & ~0x080e) || (!r.method && (r.flags & 6)) || (r.method != 0 && r.method != 8) || u16(index, 34) != 0 ||
                r.packed == 0xffffffff || r.size == 0xffffffff || r.offset == 0xffffffff) {
                rep.report(ErrorIO::UnsupportedOperation, "Unsupported ZIP method, flags, ZIP64 or multi-disk archive");
                return false;
            }
            if (!r.method && r.packed != r.size) return invalid(rep, "stored size mismatch");
            std::string_view name(reinterpret_cast<const char*>(index.data() + 46), name_size);
            r.directory = name.ends_with('/');
            if (r.directory) name.remove_suffix(1);
            const auto attr = u32(index, 38);
            const auto kind = (attr >> 16) & 0170000u;
            if (!safe_name(name) || (kind && kind != (r.directory ? 0040000u : 0100000u)) ||
                (r.directory && (r.size || r.crc)) || (!r.directory && (attr & 0x10))) {
                rep.report(ErrorIO::InvalidArgument, "Unsafe ZIP name or unsupported node type");
                return false;
            }
            r.name = name;
            index = index.subspan(length);
            return true;
        }
    }

    struct ZipArchive {
        IOContext file;
        std::mutex mutex;
        std::uint64_t length = 0;
        std::vector<zip::Record> records;

        bool read_at(std::uint64_t offset, std::span<std::byte> dst, Reporter rep) {
            if (offset > length || dst.size() > length - offset) return zip::invalid(rep, "offset outside archive");
            // 同一会话只串行化 IO，解压器和 CRC 是每次加载独立的。
            std::lock_guard lock(mutex);
            while (!dst.empty()) {
                auto request = file.read(dst, offset, rep);
                const auto result = file.fetch(request, rep);
                if (!result.ok()) return false;
                if (!result.bytes) return zip::invalid(rep, "unexpected EOF");
                offset += result.bytes;
                dst = dst.subspan(result.bytes);
            }
            return true;
        }

        bool open(const Entry& src, const transfer::ZipLimits& limits, Reporter rep) {
            using namespace zip;
            if (!src.is_regular(rep)) {
                rep.report(ErrorIO::InvalidArgument, "Unzip requires a regular input file");
                return false;
            }
            file = src.open(OpenMode::Read, IOBackend::Std, rep);
            if (!file) return false;
            const auto n = file.size(rep);
            if (!n) return false;
            length = *n;
            if (length < 22) return invalid(rep, "missing end record");
            // 无注释时只读取末尾 22 字节；有注释时才回溯最大注释区间。
            std::vector<std::byte> tail(22);
            if (!read_at(length - 22, tail, rep)) return false;
            if (u32(tail, 0) != 0x06054b50 || u16(tail, 20)) {
                tail.resize(std::min<std::uint64_t>(length, 22 + 65535));
                if (!read_at(length - tail.size(), tail, rep)) return false;
            }
            Bytes end(tail);
            for (std::size_t i = tail.size() - 22;; --i) {
                if (u32(tail, i) == 0x06054b50 && u16(tail, i + 20) == tail.size() - i - 22) {
                    end = end.subspan(i);
                    break;
                }
                if (!i) return invalid(rep, "missing end record");
            }
            const auto count = u16(end, 10);
            const auto index_size = u32(end, 12);
            const auto index_offset = u32(end, 16);
            if (u32(end, 4) || u16(end, 8) != count || count == 0xffff ||
                index_size == 0xffffffff || index_offset == 0xffffffff) {
                rep.report(ErrorIO::UnsupportedOperation, "ZIP64 and multi-disk ZIP are not supported");
                return false;
            }
            if (std::uint64_t(index_offset) + index_size != length - end.size() || index_size < count * 46u ||
                index_size > limits.max_index_size || count > limits.max_nodes)
                return invalid(rep, "central directory bounds or budget");
            std::vector<std::byte> storage(index_size);
            if (!read_at(index_offset, storage, rep)) return false;
            Bytes index(storage);
            records.resize(count);
            std::uint64_t total = 0;
            for (auto& r : records) {
                if (!parse_record(index, r, rep)) return false;
                total += r.size;
                if (r.size > limits.max_file_size || total > limits.max_total_size)
                    return invalid(rep, "uncompressed size exceeds budget");
            }
            if (!index.empty()) return invalid(rep, "inconsistent record count");
            // 以相邻本地头的位置限制数据区；懒加载时不为每个文件读取本地头。
            std::ranges::sort(records, {}, &Record::offset);
            auto bound = index_offset;
            for (auto it = records.rbegin(); it != records.rend(); ++it) {
                it->end = bound;
                if (std::uint64_t(it->offset) + 30 + it->name.size() + it->directory + it->packed > bound)
                    return invalid(rep, "overlapping records");
                bound = it->offset;
            }
            // 先完整检查命名空间，再写目标。目录可以在子文件之后显式出现。
            std::unordered_set<std::string_view> names, directories;
            for (const auto& r : records) {
                if (!names.insert(r.name).second) return invalid(rep, "duplicate path");
                if (r.directory) directories.insert(r.name);
            }
            std::size_t nodes = names.size();
            for (const auto& r : records) {
                std::string_view path(r.name);
                for (auto pos = path.find('/'); pos != path.npos; pos = path.find('/', pos + 1)) {
                    const auto parent = path.substr(0, pos);
                    if (directories.contains(parent)) continue;
                    if (names.contains(parent)) return invalid(rep, "file/directory conflict");
                    if (++nodes > limits.max_nodes) return invalid(rep, "node budget exceeded");
                    directories.insert(parent);
                }
            }
            return true;
        }

        bool data_offset(const zip::Record& r, std::uint64_t& offset, Reporter rep) {
            using namespace zip;
            std::array<std::byte, 30> header;
            if (!read_at(r.offset, header, rep)) return false;
            const auto name_size = u16(header, 26);
            offset = std::uint64_t(r.offset) + header.size() + name_size + u16(header, 28);
            if (u32(header, 0) != 0x04034b50 || u16(header, 6) != r.flags || u16(header, 8) != r.method ||
                name_size != r.name.size() + r.directory || offset + r.packed > r.end ||
                (!(r.flags & 8) && (u32(header, 14) != r.crc || u32(header, 18) != r.packed || u32(header, 22) != r.size)))
                return invalid(rep, "inconsistent local header");
            std::string name(name_size, '\0');
            if (!read_at(std::uint64_t(r.offset) + header.size(), std::as_writable_bytes(std::span(name)), rep)) return false;
            if (r.directory ? name != r.name + '/' : name != r.name) return invalid(rep, "inconsistent local name");
            if (r.flags & 8) {
                // 流式写入器在正文之后给出大小和 CRC，签名可选；CRC 也可能恰好等于签名。
                std::array<std::byte, 16> desc;
                const auto start = offset + r.packed;
                const auto n = std::min<std::uint64_t>(desc.size(), r.end - start);
                if (n < 12) return invalid(rep, "truncated data descriptor");
                if (!read_at(start, std::span(desc).first(n), rep)) return false;
                const auto matches = [&](std::size_t at) {
                    return u32(desc, at) == r.crc && u32(desc, at + 4) == r.packed && u32(desc, at + 8) == r.size;
                };
                if (!matches(0) && !(n == 16 && u32(desc, 0) == 0x08074b50 && matches(4)))
                    return invalid(rep, "inconsistent data descriptor");
            }
            return true;
        }

        template<class Write>
        bool extract(const zip::Record& r, Write&& write, Reporter rep) {
            std::uint64_t offset;
            if (!data_offset(r, offset, rep)) return false;
            std::array<std::byte, io_default_page_size> in, out;
            std::uint32_t left = r.packed, produced = 0;
            uLong crc = crc32(0, Z_NULL, 0);
            auto emit = [&](zip::Bytes data) {
                if (data.size() > r.size - produced) return zip::invalid(rep, "output exceeds declared size");
                if (data.empty()) return true;
                produced += static_cast<std::uint32_t>(data.size());
                crc = crc32(crc, reinterpret_cast<const Bytef*>(data.data()), static_cast<uInt>(data.size()));
                return write(data);
            };
            z_stream z {};
            if (r.method && inflateInit2(&z, -MAX_WBITS) != Z_OK) return zip::invalid(rep, "inflate initialization");
            struct Cleanup {
                z_stream& z;
                ~Cleanup() { if (z.state) inflateEnd(&z); }
            } cleanup {z};
            for (;;) {
                if (!z.avail_in && left) {
                    const auto n = std::min<std::uint32_t>(left, in.size());
                    if (!read_at(offset, std::span(in).first(n), rep)) return false;
                    offset += n;
                    left -= n;
                    if (!r.method) {
                        if (!emit(std::span(in).first(n))) return false;
                        continue;
                    }
                    z.next_in = reinterpret_cast<Bytef*>(in.data());
                    z.avail_in = n;
                }
                if (!r.method) break;
                z.next_out = reinterpret_cast<Bytef*>(out.data());
                z.avail_out = out.size();
                const int rc = inflate(&z, Z_NO_FLUSH);
                if (rc != Z_OK && rc != Z_STREAM_END) return zip::invalid(rep, "incomplete or invalid DEFLATE stream");
                if (!emit(std::span(out).first(out.size() - z.avail_out))) return false;
                if (rc == Z_STREAM_END) break;
            }
            if (left || z.avail_in || produced != r.size || crc != r.crc) {
                rep.report(ErrorIO::ReadFailed, "ZIP size or CRC mismatch for '{}'", r.name);
                return false;
            }
            return true;
        }

        bool load(std::size_t id, source::Buffer& data, Reporter rep) {
            return extract(records[id], [&](zip::Bytes chunk) {
                data.insert(data.end(), chunk.begin(), chunk.end());
                return true;
            }, rep);
        }
    };

    struct ZipImport {
        static bool build_tree(const std::shared_ptr<ZipArchive>& archive, Entry& root, bool lazy, Reporter rep) {
            for (std::size_t i = 0; i < archive->records.size(); ++i) {
                const auto& r = archive->records[i];
                std::string_view path = r.name;
                Entry* dir = &root;
                for (;;) {
                    const auto slash = path.find('/');
                    auto& entry = (*dir)[path.substr(0, slash)];
                    if (slash == path.npos && !r.directory) {
                        if (entry) return zip::invalid(rep, "file/directory conflict");
                        if (lazy) {
                            entry = load_entry<source::LazyMemory>(r.size,
                                [weak = std::weak_ptr(archive), i](source::Buffer& bytes, Reporter error) {
                                    auto session = weak.lock();
                                    if (!session) {
                                        error.report(ErrorIO::NotOpen, "ZIP archive context expired");
                                        return false;
                                    }
                                    return session->load(i, bytes, error);
                                }, rep);
                        } else {
                            source::Buffer data(root.get_allocator());
                            if (!archive->load(i, data, rep)) return false;
                            entry = load_entry<source::Memory>(std::move(data), rep);
                        }
                        break;
                    }
                    if (!entry.create(EntryType::Directory, rep)) return false;
                    if (slash == path.npos) {
                        if (!archive->extract(r, [](zip::Bytes) { return true; }, rep)) return false;
                        break;
                    }
                    path.remove_prefix(slash + 1);
                    dir = &entry;
                }
            }
            return true;
        }

        static bool run(const Entry& src, Entry& dst, const transfer::ZipLimits& limits,
                        ArchiveContext* context, Reporter rep) {
            if (!dst.valid() || src.same_resource(dst) ||
                (dst.is_memory() ? (!dst.is_directory(rep) || dst.elements_size(rep) || dst.has_ignored())
                                 : (context || !dst.check_access(rep) || !dst.sync_metadata(rep) || dst.exists(rep)))) {
                rep.report(ErrorIO::InvalidArgument, "Unzip requires an empty memory directory or a new disk directory (eager only)");
                return false;
            }
            auto archive = std::make_shared<ZipArchive>();
            if (!archive->open(src, limits, rep)) return false;
            if (dst.is_disk()) return export_disk(*archive, dst, rep);
            auto staged = load_entry<source::Memory>(dst.get_allocator(), rep);
            if (!build_tree(archive, staged, context != nullptr, rep)) return false;
            if (context) context->archives.push_back(archive);
            dst.adopt_children(staged);
            return true;
        }

        static bool export_disk(ZipArchive& archive, Entry& dst, Reporter rep) {
            namespace fs = std::filesystem;
            const fs::path root(dst.native_path());
            std::error_code ec;
            if (!fs::create_directory(root, ec)) {
                rep.report(ErrorIO::WriteFailed, "Cannot create fresh extraction directory '{}': {}", root.string(), ec.message());
                return false;
            }
            struct Rollback {
                const fs::path& root;
                bool committed = false;
                ~Rollback() {
                    std::error_code ignored;
                    if (!committed) fs::remove_all(root, ignored);
                }
            } rollback {root};
            for (const auto& r : archive.records) {
                const auto path = root / r.name;
                fs::create_directories(r.directory ? path : path.parent_path(), ec);
                if (ec) {
                    rep.report(ErrorIO::WriteFailed, "Cannot create ZIP directory: {}", ec.message());
                    return false;
                }
                if (r.directory) {
                    if (!archive.extract(r, [](zip::Bytes) { return true; }, rep)) return false;
                    continue;
                }
                std::ofstream out(path, std::ios::binary | std::ios::noreplace);
                if (!out) {
                    rep.report(ErrorIO::WriteFailed, "Cannot create ZIP output '{}'", r.name);
                    return false;
                }
                if (!archive.extract(r, [&](zip::Bytes bytes) {
                    out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                    if (!out) rep.report(ErrorIO::WriteFailed, "Failed writing '{}'", r.name);
                    return bool(out);
                }, rep)) return false;
                out.close();
                if (!out) {
                    rep.report(ErrorIO::WriteFailed, "Failed closing '{}'", r.name);
                    return false;
                }
            }
            if (!dst.sync_metadata(rep)) return false;
            rollback.committed = true;
            return true;
        }
    };
#else
    struct ZipImport {
        static bool run(const Entry&, Entry&, const transfer::ZipLimits&, ArchiveContext*, Reporter rep) {
            rep.report(ErrorIO::BackendUnavailable, "ZIP support requires zlib");
            return false;
        }
    };
#endif
}

namespace alib0::transfer {
    bool UnzipLazy::transfer(const Entry& src, Entry& dst, Reporter rep) const {
        return internal::ZipImport::run(src, dst, limits, &context, rep);
    }

    bool Unzip::transfer(const Entry& src, Entry& dst, Reporter rep) const {
        return internal::ZipImport::run(src, dst, limits, nullptr, rep);
    }
}

#include <alib0/log/rotate_files_manager.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <vector>

namespace alib0 {

    namespace {

        struct ManagedFile {
            Entry entry;
            std::string filename;
            RotateFileIdentity id {};
            std::uint64_t bytes = 0;
            std::filesystem::file_time_type mtime {};
        };

        inline std::string_view extract_filename(std::string_view p) noexcept {
            while (p.size() > 1 && (p.back() == '/' || p.back() == '\\')) {
                p.remove_suffix(1);
            }
            const std::size_t slash = p.find_last_of("/\\");
            return (slash == std::string_view::npos) ? p : p.substr(slash + 1);
        }

        /// 旧文件排在前面（优先淘汰最旧日志）
        inline bool older_first(const ManagedFile& a, const ManagedFile& b) noexcept {
            if (a.id.has_timestamp && b.id.has_timestamp && a.id.timestamp != b.id.timestamp) {
                return a.id.timestamp < b.id.timestamp;
            }
            if (a.id.has_index && b.id.has_index && a.id.rotate_index != b.id.rotate_index) {
                return a.id.rotate_index < b.id.rotate_index;
            }
            if (a.mtime != b.mtime) {
                return a.mtime < b.mtime;
            }
            return a.filename < b.filename;
        }

        bool collect_managed_files(
            const RotateFilesManagerConfig& cfg,
            std::string_view active_filepath,
            std::vector<ManagedFile>& out,
            Reporter& rep
        ) {
            out.clear();
            if (cfg.directory.empty()) {
                rep.report(ErrorIO::InvalidArgument, "RotateFilesManager: directory is empty");
                return false;
            }

            Entry dir = load_entry(cfg.directory, rep);
            if (!dir.exists(rep)) {
                if (!dir.path().empty()) {
                    rep.report(ErrorIO::NotFound, "RotateFilesManager: '{}' not found", cfg.directory);
                }
                return false;
            }
            if (!dir.is_directory()) {
                rep.report(ErrorIO::NotDirectory, "RotateFilesManager: '{}' is not a directory", cfg.directory);
                return false;
            }

            std::string target_active;
            std::string_view active_name;
            if (!active_filepath.empty()) {
                active_name = extract_filename(active_filepath);
            } else if (cfg.target != nullptr) {
                target_active = cfg.target->current_filepath();
                active_name = extract_filename(target_active);
            }

            for (const auto& [k, sub] : dir) {
                // 只管理真实普通文件，绝不跟随软链接或子目录
                if (!sub.is_regular()) {
                    continue;
                }
                const std::string_view fname = extract_filename(std::string_view(k));
                if (!active_name.empty() && fname == active_name) {
                    continue;
                }
                const auto id_opt = cfg.naming.match(fname);
                if (!id_opt.has_value()) {
                    continue;
                }
                const auto fsz = sub.file_size(Reporter::silent());
                ManagedFile mf;
                mf.entry = sub;
                mf.filename.assign(fname);
                mf.id = *id_opt;
                mf.bytes = fsz.value_or(0);
                mf.mtime = sub.update_time(rep).value_or(std::filesystem::file_time_type{});
                out.push_back(std::move(mf));
            }
            return true;
        }

    } // namespace

    bool RotateFilesManager::sweep(Reporter rep, RotateSweepStats* out_stats) {
        return sweep(std::string_view{}, rep, out_stats);
    }

    bool RotateFilesManager::sweep(
        std::string_view active_filepath,
        Reporter rep,
        RotateSweepStats* out_stats
    ) {
        RotateSweepStats stats {};
        std::vector<ManagedFile> files;
        if (!collect_managed_files(config, active_filepath, files, rep)) {
            if (out_stats != nullptr) *out_stats = stats;
            return false;
        }
        stats.scanned = files.size();

        bool all_ok = true;

        // 阶段 1：对未压缩的历史文件执行流式 Gzip 归档（传输成功后再删原文件）
        if (config.compress_archived && !config.naming.archive_extension.empty()) {
            const transfer::Gzip gz_policy {
                .gzip_level = config.gzip_level,
                .chunk_size = io_default_page_size,
                .overwrite = false
            };

            for (auto& mf : files) {
                if (mf.id.is_compressed) {
                    continue;
                }
                std::string gz_path(mf.entry.native_path());
                gz_path.append(config.naming.archive_extension);

                Entry gz_dst = Entry::disk_path(gz_path, rep);
                if (gz_dst.exists(rep)) {
                    // 目标 .gz 已存在则跳过，避免覆盖已有归档
                    continue;
                }
                if (mf.entry.move_to(gz_dst, gz_policy, rep)) {
                    mf.entry = std::move(gz_dst);
                    mf.filename.append(config.naming.archive_extension);
                    mf.id.is_compressed = true;
                    mf.bytes = mf.entry.file_size(Reporter::silent()).value_or(0);
                    mf.mtime = mf.entry.update_time(rep).value_or(std::filesystem::file_time_type{});
                    ++stats.compressed;
                } else {
                    all_ok = false;
                }
            }
        }

        // 阶段 2：按时间/轮转序号由旧到新排序
        std::sort(files.begin(), files.end(), older_first);

        // 阶段 3：按 max_age_seconds 淘汰过期文件
        std::vector<ManagedFile> kept;
        kept.reserve(files.size());
        const auto now_ft = std::filesystem::file_time_type::clock::now();

        for (auto& mf : files) {
            bool expired = false;
            if (config.max_age_seconds > 0 && mf.mtime != std::filesystem::file_time_type{}) {
                const auto age_sec = std::chrono::duration_cast<std::chrono::seconds>(now_ft - mf.mtime).count();
                if (age_sec > config.max_age_seconds) {
                    expired = true;
                }
            }
            if (expired) {
                if (mf.entry.rm(rep)) {
                    ++stats.removed;
                } else {
                    all_ok = false;
                    kept.push_back(std::move(mf));
                }
            } else {
                kept.push_back(std::move(mf));
            }
        }

        // 阶段 4：按 max_files 与 max_total_bytes 配额从最旧开始淘汰
        std::uint64_t total_bytes = 0;
        for (const auto& mf : kept) {
            total_bytes += mf.bytes;
        }

        std::size_t start_idx = 0;
        while (start_idx < kept.size()) {
            const std::size_t remain_cnt = kept.size() - start_idx;
            const bool over_count = (config.max_files > 0) && (remain_cnt > config.max_files);
            const bool over_bytes = (config.max_total_bytes > 0) && (total_bytes > config.max_total_bytes);
            if (!over_count && !over_bytes) {
                break;
            }
            auto& victim = kept[start_idx];
            if (victim.entry.rm(rep)) {
                total_bytes -= victim.bytes;
                ++stats.removed;
            } else {
                all_ok = false;
            }
            ++start_idx;
        }

        stats.remaining_files = kept.size() - start_idx;
        stats.remaining_bytes = total_bytes;
        if (out_stats != nullptr) {
            *out_stats = stats;
        }
        return all_ok;
    }

    bool RotateFilesManager::pack_all(
        Entry& dst_archive,
        std::string_view active_filepath,
        Reporter rep
    ) const {
        std::vector<ManagedFile> files;
        if (!collect_managed_files(config, active_filepath, files, rep)) {
            return false;
        }
        std::sort(files.begin(), files.end(), older_first);

        Entry bundle = load_entry<source::Memory>(dst_archive.get_allocator(), rep);
        for (const auto& mf : files) {
            bundle[mf.filename] = mf.entry;
        }
        const transfer::TarGz tgz_policy {
            .gzip_level = config.gzip_level,
            .chunk_size = io_default_page_size,
            .overwrite = true
        };
        return bundle.copy_to(dst_archive, tgz_policy, rep);
    }

}

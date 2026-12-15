#pragma once

#include <alib0/error.h>
#include <alib0/io.h>
#include <alib0/log/targets.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace alib0 {

    /// 单次清扫/归档统计结果
    struct RotateSweepStats {
        std::size_t scanned = 0;         ///< 命中命名规则的受管文件总数（不含活跃文件）
        std::size_t compressed = 0;      ///< 本次压缩为归档文件数量
        std::size_t removed = 0;         ///< 本次因过期/配额淘汰删除的文件数量
        std::size_t remaining_files = 0; ///< 清扫后剩余受管历史文件数量（不含活跃文件）
        std::uint64_t remaining_bytes = 0; ///< 清扫后剩余受管历史文件总字节数
    };

    /// 轮转日志文件管理器配置
    struct RotateFilesManagerConfig {
        std::string directory;
        RotateFileNaming naming {};        ///< 命名与匹配规则（prefix 为空时按 extension + mtime 管理整个目录）
        std::uint32_t max_files = 16;      ///< 允许保留的历史文件上限（0 表示不限）
        std::uint64_t max_total_bytes = 0; ///< 允许保留的历史文件总字节上限（0 表示不限）
        std::int64_t max_age_seconds = 0;  ///< 允许保留的最大文件存活秒数（<= 0 表示不限）
        bool compress_archived = false;    ///< 是否将非活跃旧日志流式 Gzip 压缩为 `<name><archive_ext>`
        int gzip_level = 6;                ///< Gzip 压缩级别（1..9）
        const RotateFileTarget* target = nullptr; ///< 可选绑定：自动跳过 `target->current_filepath()`

        /// 直接从 RotateFileConfig 派生同源配置（共享目录与命名规则）
        [[nodiscard]] static inline RotateFilesManagerConfig from_rotate_config(
            const RotateFileConfig& rcfg,
            const RotateFileTarget* target_ptr = nullptr
        ) {
            RotateFilesManagerConfig cfg;
            cfg.directory = RotateFileNaming::directory_from_filepath_fmt(rcfg.filepath_fmt);
            cfg.naming = RotateFileNaming::from_filepath_fmt(rcfg.filepath_fmt);
            cfg.target = target_ptr;
            return cfg;
        }
    };

    /// 管理 RotateFileTarget 产出的历史日志文件（跳过活跃文件、Gzip 归档、按数量/总大小/时长淘汰、打包导出）
    class RotateFilesManager {
    public:
        RotateFilesManagerConfig config;

        inline explicit RotateFilesManager(RotateFilesManagerConfig cfg = {})
            : config(std::move(cfg)) {}

        /// 扫描目录并执行归档压缩与过期/配额清理（自动跳过 config.target 的当前活跃文件）
        bool sweep(Reporter rep = Reporter(), RotateSweepStats* out_stats = nullptr);

        /// 扫描目录并显式指定需跳过的活跃文件路径（文件名或完整路径均可）
        bool sweep(
            std::string_view active_filepath,
            Reporter rep = Reporter(),
            RotateSweepStats* out_stats = nullptr
        );

        /// 将当前所有受管历史日志文件通过 Memory VFS + TarGz 一键流式打包到目标 Entry（磁盘或内存）
        bool pack_all(
            Entry& dst_archive,
            std::string_view active_filepath = {},
            Reporter rep = Reporter()
        ) const;
    };

}

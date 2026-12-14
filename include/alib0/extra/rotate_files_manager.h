#pragma once

#include <alib0/error.h>
#include <cstdint>
#include <string>

namespace alib0 {

    /// @brief 预留：轮转日志文件管理器配置（后续依赖文件系统扫描、定时调度与压缩模块）
    struct RotateFilesManagerConfig {
        std::string directory;
        std::uint32_t max_files = 16;
        std::uint64_t max_total_bytes = 0; ///< 0 表示不限制总大小
        bool compress_archived = false;
    };

    /// @brief 预留接口：管理 RotateFileTarget 产出的历史日志文件（清理/配额/归档压缩）
    /// @note 待后续文件系统与调度组件就绪后补全实现
    struct RotateFilesManager {
        RotateFilesManagerConfig config;

        inline explicit RotateFilesManager(RotateFilesManagerConfig cfg = {})
            : config(std::move(cfg)) {}

        inline bool sweep(Reporter rep = Reporter()) {
            (void)rep;
            return true;
        }
    };

}

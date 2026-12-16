#pragma once

#include <age0/error.h>

namespace age0 {

    /// 脏标记基类（含单调递增版本号，源自 AGE DirtyMarker，供下游组件按版本懒惰重算缓存）
    struct DirtyMarker {
        bool dirty { true };
        u64  version { 1 };

        inline void dm_mark() noexcept {
            ++version;
            dirty = true;
        }

        inline void dm_clear() noexcept {
            dirty = false;
        }

        [[nodiscard]] inline bool dm_check() const noexcept {
            return dirty;
        }

        /// 当 version 相对 cached 发生变化时更新 cached 并返回 true
        [[nodiscard]] inline bool dm_version(u64& cached) const noexcept {
            if (cached == version) return false;
            cached = version;
            return true;
        }
    };

} // namespace age0

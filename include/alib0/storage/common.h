#pragma once

#include <alib0/error.h>

#include <concepts>
#include <cstdint>
#include <utility>

namespace alib0 {

    /// 存储模块错误码（以 ErrorXX 命名便于补全）
    enum class ErrorStorage : std::int64_t {
        Ok = 0,
        OutOfBounds = 2001,
        DoubleFree = 2002,
        NoFreeSlot = 2003
    };

    /// 槽位回收时若支持 cleanup() 或遗留 d_cleanup() 则自动触发
    template<class T>
    concept StorageCleanable = requires(T& t) {
        t.cleanup();
    } || requires(T& t) {
        t.d_cleanup();
    };

    namespace internal {
        template<class T>
        inline void invoke_storage_cleanup(T& t) {
            if constexpr (requires { t.cleanup(); }) {
                t.cleanup();
            } else if constexpr (requires { t.d_cleanup(); }) {
                t.d_cleanup();
            }
        }
    }

    /// 槽位复用时若支持 reset(Args...) 则原地重置（保留内部缓冲 capacity）
    template<class T, class... Args>
    concept StorageResettable = requires(T& t, Args&&... args) {
        t.reset(std::forward<Args>(args)...);
    };

}

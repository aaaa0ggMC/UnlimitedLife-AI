#pragma once

#include <alib0/error.h>
#include <alib0/types.h>

#include <cstdint>

namespace age0 {

    using alib0::i8;
    using alib0::i16;
    using alib0::i32;
    using alib0::i64;
    using alib0::u8;
    using alib0::u16;
    using alib0::u32;
    using alib0::u64;
    using alib0::usize;
    using alib0::f32;
    using alib0::f64;

    using alib0::Error;
    using alib0::Reporter;

    /// AGE0 游戏引擎专有错误码（码段 30xxx，统一接入 alib0::Error / Reporter）
    enum class ErrorAge : std::int64_t {
        Ok = 0,
        InvalidArgument     = 30001,
        NotInitialized      = 30002,
        AlreadyCreated      = 30003,
        BackendInitFailed   = 30004,
        WindowCreateFailed  = 30005,
        SurfaceCreateFailed = 30006,
        SwapchainFailed     = 30007,
        ImageCreateFailed   = 30008,
        RenderTargetFailed  = 30009,
        FrameFailed         = 30010,
        ReadbackFailed      = 30011,
        NotSupported        = 30012
    };

} // namespace age0

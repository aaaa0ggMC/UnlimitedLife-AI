#pragma once

#include <age0/error.h>

#include <cstdint>

namespace age0 {

    /// AGE0 音频子系统专有错误码（码段 31xxx，统一接入 alib0::Error / Reporter）
    enum class ErrorAudio : std::int64_t {
        Ok = 0,
        InvalidArgument   = 31001,
        NotInitialized    = 31002,
        AlreadyCreated    = 31003,
        DeviceInitFailed  = 31004,
        ClipLoadFailed    = 31005,
        ClipNotFound      = 31006,
        BusNotFound       = 31007,
        VoiceNotFound     = 31008,
        VoiceLimitReached = 31009,
        DecodeFailed      = 31010,
        IoFailed          = 31011,
        DspFailed         = 31012,
        NotSupported      = 31013
    };

} // namespace age0

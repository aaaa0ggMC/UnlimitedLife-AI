#pragma once

#include <age0/audio/error.h>
#include <age0/types.h>

#include <algorithm>
#include <cmath>
#include <string_view>

namespace age0 {

    /// 音频资源/总线/声道轻量句柄（不暴露任何 miniaudio 类型）
    using AudioClipId  = u64;
    using AudioBusId   = u64;
    using AudioVoiceId = u64;

    /// 无效音频句柄哨兵常量（登记于 REGISTRY.md）
    inline constexpr AudioClipId  kInvalidAudioClipId  = 0;
    inline constexpr AudioBusId   kInvalidAudioBusId   = 0;
    inline constexpr AudioVoiceId kInvalidAudioVoiceId = 0;

    /// 内置默认混音总线 ID（登记于 REGISTRY.md）
    inline constexpr AudioBusId kMasterBusId  = 1;
    inline constexpr AudioBusId kMusicBusId   = 2;
    inline constexpr AudioBusId kSfxBusId     = 3;
    inline constexpr AudioBusId kUiBusId      = 4;
    inline constexpr AudioBusId kVoiceBusId   = 5;
    inline constexpr AudioBusId kAmbientBusId = 6;

    /// 音频引擎默认配置常量（登记于 REGISTRY.md）
    inline constexpr u32   age0_audio_default_sample_rate      = 48000;
    inline constexpr u32   age0_audio_default_channels         = 2;
    inline constexpr u32   age0_audio_default_max_voices       = 64;
    inline constexpr u32   age0_audio_max_listeners            = 4;
    inline constexpr usize age0_audio_auto_predecode_threshold = 256u * 1024u;

    /// 音频解码策略（底层 IO 方式由用户传入的 alib0::IOContext 决定：Mmap / IOUring / Memory / Std / AndroidAsset）
    enum class AudioDecodeMode : u8 {
        Auto      = 0, ///< Mmap 零拷贝按需解码；小文件（<= 256 KiB）预解码为共享 PCM；大文件按需流式解码
        Predecode = 1, ///< 强制一次性预解码为共享 f32 PCM（高频短音效零解码开销并发）
        OnDemand  = 2  ///< 强制持有 IOContext 按需解码（长 BGM/语音零大块 PCM 内存占用）
    };

    /// 声道播放状态
    enum class AudioStatus : u8 {
        Invalid = 0,
        Stopped = 1,
        Playing = 2,
        Paused  = 3
    };

    [[nodiscard]] inline constexpr std::string_view audio_status_name(AudioStatus s) noexcept {
        switch (s) {
            case AudioStatus::Stopped: return "Stopped";
            case AudioStatus::Playing: return "Playing";
            case AudioStatus::Paused:  return "Paused";
            case AudioStatus::Invalid: return "Invalid";
        }
        return "Invalid";
    }

    /// 3D 空间距离衰减模型
    enum class AudioAttenuation : u8 {
        None        = 0,
        Inverse     = 1,
        Linear      = 2,
        Exponential = 3
    };

    /// 内置程序化波形类型
    enum class AudioWaveform : u8 {
        Sine       = 0,
        Square     = 1,
        Triangle   = 2,
        Sawtooth   = 3,
        WhiteNoise = 4
    };

    /// 分贝转线性增益（dB <= -80 时静音归零）
    [[nodiscard]] inline f32 db_to_linear(f32 db) noexcept {
        if (db <= -80.0f) return 0.0f;
        return std::pow(10.0f, db / 20.0f);
    }

    /// 线性增益转分贝（<= 1e-4 时钳制为 -80 dB）
    [[nodiscard]] inline f32 linear_to_db(f32 linear) noexcept {
        if (linear <= 1e-4f) return -80.0f;
        return 20.0f * std::log10(linear);
    }

    /// 音频引擎创建规格
    struct AudioEngineCreateInfo {
        u32  sample_rate    { age0_audio_default_sample_rate };
        u32  channels       { age0_audio_default_channels };
        u32  max_voices     { age0_audio_default_max_voices };
        u32  listener_count { 1 };
        f32  master_volume  { 1.0f };
        bool headless       { false }; ///< 无头模式（不打开物理声卡，支持 render_frames() 离屏混音与 CI 单测）
    };

    /// 已注册音频剪辑的只读元信息
    struct AudioClipInfo {
        u32             sample_rate  { 0 };
        u32             channels     { 0 };
        u64             frame_count  { 0 };
        f64             duration_sec { 0.0 };
        AudioDecodeMode decode_mode  { AudioDecodeMode::Predecode };
        bool            valid        { false };
    };

    /// 播放参数（2D 与 3D 空间音频统一配置）
    struct AudioPlayParams {
        AudioBusId       bus            { kSfxBusId };
        f32              volume         { 1.0f };
        f32              pitch          { 1.0f };
        f32              pan            { 0.0f }; ///< 2D 声像 [-1.0 左, +1.0 右]
        bool             loop           { false };
        bool             paused         { false };
        bool             spatial        { false };
        i32              priority       { 0 };    ///< 数值越大越不易被 Voice Stealing 抢占
        f32              fade_in_sec    { 0.0f };

        // 3D 空间参数（spatial == true 时生效）
        vec3             position       { 0.0f, 0.0f, 0.0f };
        vec3             velocity       { 0.0f, 0.0f, 0.0f };
        vec3             direction      { 0.0f, 0.0f, -1.0f };
        AudioAttenuation attenuation    { AudioAttenuation::Inverse };
        f32              min_distance   { 1.0f };
        f32              max_distance   { 64.0f };
        f32              rolloff        { 1.0f };
        f32              doppler_factor { 1.0f };
        f32              cone_inner_deg { 360.0f };
        f32              cone_outer_deg { 360.0f };
        f32              cone_outer_gain{ 0.0f };
    };

    /// 程序化音频波形生成规格（用于 UI 提示音、合成器与离线测试）
    struct AudioProceduralSpec {
        AudioWaveform waveform         { AudioWaveform::Sine };
        f32           frequency_hz     { 440.0f };
        f32           end_frequency_hz { 0.0f }; ///< >0 时做线性扫频（Chirp）
        f32           duration_sec     { 0.5f };
        f32           amplitude        { 0.5f };
        u32           sample_rate      { age0_audio_default_sample_rate };
        u32           channels         { 1 };
        f32           fade_in_sec      { 0.005f };
        f32           fade_out_sec     { 0.01f };
        u32           seed             { 0x12345678u }; ///< WhiteNoise 确定性随机种子
    };

    /// 音频引擎运行时统计
    struct AudioStats {
        u32  active_voices { 0 };
        u32  max_voices    { 0 };
        u32  loaded_clips  { 0 };
        u32  bus_count     { 0 };
        u64  total_played  { 0 };
        u64  total_stolen  { 0 };
        u32  sample_rate   { 0 };
        u32  channels      { 0 };
        bool headless      { false };
    };

} // namespace age0

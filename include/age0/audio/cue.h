#pragma once

#include <age0/audio/types.h>

#include <vector>

namespace age0 {

    /// 音效提示组（随机变体挑选 + 音高/音量微抖动 + 冷却节流，消除脚步/打击“机关枪重复感”）
    struct AudioCue {
        std::vector<AudioClipId> clips {};
        AudioBusId bus { kSfxBusId };
        vec2 volume_range { 1.0f, 1.0f }; ///< [min, max] 随机音量倍率
        vec2 pitch_range  { 1.0f, 1.0f }; ///< [min, max] 随机音高倍率
        f32  min_interval_sec { 0.0f };   ///< 最小触发冷却间隔（秒），防同帧密集叠加爆音
        bool avoid_repeat     { true };   ///< 多变体时避免连续两次抽到同一条 Clip
        bool spatial          { false };
        i32  priority         { 0 };

        // 内部调度状态（由 AudioEngine::play_cue 自动维护）
        usize last_index     { ~usize{0} };
        f64   last_play_time { -1e9 };
    };

} // namespace age0

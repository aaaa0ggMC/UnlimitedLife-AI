#include "internal/audio_state.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace age0::internal {

void generate_procedural_pcm(const AudioProceduralSpec& spec, std::vector<f32>& out_pcm) {
    const u32 sr = std::max<u32>(spec.sample_rate, 8000u);
    const u32 ch = std::clamp<u32>(spec.channels, 1u, 2u);
    const f32 dur = std::max<f32>(spec.duration_sec, 0.001f);
    const usize frame_count = std::max<usize>(1u, static_cast<usize>(std::llround(dur * static_cast<f32>(sr))));

    out_pcm.resize(frame_count * ch);

    const f32 f0 = std::max<f32>(spec.frequency_hz, 1.0f);
    const f32 f1 = (spec.end_frequency_hz > 0.0f) ? spec.end_frequency_hz : f0;
    const f32 amp = std::clamp(spec.amplitude, 0.0f, 1.0f);

    const usize fade_in_frames  = static_cast<usize>(std::max(0.0f, spec.fade_in_sec) * static_cast<f32>(sr));
    const usize fade_out_frames = static_cast<usize>(std::max(0.0f, spec.fade_out_sec) * static_cast<f32>(sr));

    f64 phase = 0.0;
    u64 rng = (static_cast<u64>(spec.seed) << 32) | 0x9E3779B9ULL;
    const f64 inv_sr = 1.0 / static_cast<f64>(sr);
    const f64 denom = (frame_count > 1) ? static_cast<f64>(frame_count - 1) : 1.0;

    for (usize i = 0; i < frame_count; ++i) {
        const f64 t = static_cast<f64>(i) / denom;
        const f64 freq = static_cast<f64>(f0) + (static_cast<f64>(f1) - static_cast<f64>(f0)) * t;
        phase += freq * inv_sr;
        phase -= std::floor(phase);

        f32 sample = 0.0f;
        switch (spec.waveform) {
            case AudioWaveform::Sine:
                sample = static_cast<f32>(std::sin(2.0 * std::numbers::pi_v<f64> * phase));
                break;
            case AudioWaveform::Square:
                sample = (phase < 0.5) ? 1.0f : -1.0f;
                break;
            case AudioWaveform::Triangle:
                sample = static_cast<f32>(4.0 * std::abs(phase - 0.5) - 1.0);
                break;
            case AudioWaveform::Sawtooth:
                sample = static_cast<f32>(2.0 * phase - 1.0);
                break;
            case AudioWaveform::WhiteNoise: {
                // SplitMix64 确定性白噪声
                rng += 0x9E3779B97F4A7C15ULL;
                u64 z = rng;
                z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
                z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
                z ^= (z >> 31);
                const f64 unit = static_cast<f64>(z >> 11) * (1.0 / 9007199254740992.0);
                sample = static_cast<f32>(unit * 2.0 - 1.0);
                break;
            }
        }

        // 平滑淡入淡出包络避免首尾爆音
        f32 env = 1.0f;
        if (fade_in_frames > 0 && i < fade_in_frames) {
            env *= static_cast<f32>(i) / static_cast<f32>(fade_in_frames);
        }
        if (fade_out_frames > 0 && (frame_count - 1 - i) < fade_out_frames) {
            env *= static_cast<f32>(frame_count - 1 - i) / static_cast<f32>(fade_out_frames);
        }

        const f32 out_val = sample * amp * env;
        for (u32 c = 0; c < ch; ++c) {
            out_pcm[i * ch + c] = out_val;
        }
    }
}

ma_attenuation_model to_ma_attenuation(AudioAttenuation model) noexcept {
    switch (model) {
        case AudioAttenuation::None:        return ma_attenuation_model_none;
        case AudioAttenuation::Inverse:     return ma_attenuation_model_inverse;
        case AudioAttenuation::Linear:      return ma_attenuation_model_linear;
        case AudioAttenuation::Exponential: return ma_attenuation_model_exponential;
    }
    return ma_attenuation_model_inverse;
}

} // namespace age0::internal

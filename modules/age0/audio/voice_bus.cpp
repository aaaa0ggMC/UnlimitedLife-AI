#include "internal/audio_state.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/constants.hpp>

namespace age0 {

namespace internal {

namespace {

    // Freeverb 经典质数延迟长度（按 44100 Hz 基准缩放，右声道加 23 采样立体声去相关）
    constexpr std::array<usize, SchroederReverbNode::kNumCombs>   kCombTunings    = { 1116, 1188, 1277, 1356 };
    constexpr std::array<usize, SchroederReverbNode::kNumAllpass> kAllpassTunings = { 556, 441 };
    constexpr usize kStereoSpread = 23;

    void reverb_process_pcm_frames(
        ma_node* pNode,
        const float** ppFramesIn,
        ma_uint32* pFrameCountIn,
        float** ppFramesOut,
        ma_uint32* pFrameCountOut
    ) {
        auto* rev = reinterpret_cast<SchroederReverbNode*>(pNode);
        const u32 frames = std::min(*pFrameCountIn, *pFrameCountOut);
        const u32 ch = std::min<u32>(rev->channels, SchroederReverbNode::kMaxChannels);
        const float* in  = ppFramesIn[0];
        float*       out = ppFramesOut[0];

        const f32 room = std::clamp(rev->room_size.load(std::memory_order_relaxed), 0.0f, 0.96f);
        const f32 damp = std::clamp(rev->damping.load(std::memory_order_relaxed), 0.0f, 0.95f);
        const f32 wet  = std::clamp(rev->wet.load(std::memory_order_relaxed), 0.0f, 1.0f);
        const f32 dry  = 1.0f - wet * 0.5f;
        const f32 feedback = 0.28f + room * 0.68f;
        const f32 damp1 = damp * 0.6f;
        const f32 damp2 = 1.0f - damp1;

        for (u32 f = 0; f < frames; ++f) {
            const usize base_idx = static_cast<usize>(f) * rev->channels;
            // 输入混合为单声道激励（避免极偏声源混响失衡）
            f32 mono_in = 0.0f;
            for (u32 c = 0; c < ch; ++c) {
                mono_in += in[base_idx + c];
            }
            mono_in *= (ch > 1 ? 0.5f : 1.0f) * 0.25f;

            for (u32 c = 0; c < ch; ++c) {
                f32 acc = 0.0f;
                for (usize i = 0; i < SchroederReverbNode::kNumCombs; ++i) {
                    auto& cb = rev->combs[c][i];
                    const f32 delayed = cb.buf[cb.pos];
                    cb.filter_store = delayed * damp2 + cb.filter_store * damp1;
                    cb.buf[cb.pos] = mono_in + cb.filter_store * feedback;
                    if (++cb.pos >= cb.buf.size()) cb.pos = 0;
                    acc += delayed;
                }
                f32 ap_sig = acc;
                for (usize i = 0; i < SchroederReverbNode::kNumAllpass; ++i) {
                    auto& ap = rev->allpasses[c][i];
                    const f32 delayed = ap.buf[ap.pos];
                    ap.buf[ap.pos] = ap_sig + delayed * 0.5f;
                    ap_sig = delayed - ap_sig;
                    if (++ap.pos >= ap.buf.size()) ap.pos = 0;
                }
                out[base_idx + c] = in[base_idx + c] * dry + ap_sig * wet;
            }
            for (u32 c = ch; c < rev->channels; ++c) {
                out[base_idx + c] = in[base_idx + c];
            }
        }
        *pFrameCountOut = frames;
    }

    constexpr ma_node_vtable kReverbNodeVtable = {
        reverb_process_pcm_frames,
        nullptr,
        1, // 1 input bus
        1, // 1 output bus
        0  // flags
    };

} // namespace

bool SchroederReverbNode::init(ma_node_graph* graph, u32 ch, u32 sr, f32 room, f32 damp, f32 wet_mix) {
    uninit();
    channels    = std::max<u32>(ch, 1u);
    sample_rate = std::max<u32>(sr, 8000u);
    set_params(room, damp, wet_mix);

    const f64 scale = static_cast<f64>(sample_rate) / 44100.0;
    const u32 active_ch = std::min<u32>(channels, kMaxChannels);
    for (u32 c = 0; c < active_ch; ++c) {
        const usize spread = (c == 1) ? kStereoSpread : 0u;
        for (usize i = 0; i < kNumCombs; ++i) {
            const usize len = std::max<usize>(16u, static_cast<usize>(std::llround((kCombTunings[i] + spread) * scale)));
            combs[c][i].buf.assign(len, 0.0f);
            combs[c][i].pos = 0;
            combs[c][i].filter_store = 0.0f;
        }
        for (usize i = 0; i < kNumAllpass; ++i) {
            const usize len = std::max<usize>(16u, static_cast<usize>(std::llround((kAllpassTunings[i] + spread) * scale)));
            allpasses[c][i].buf.assign(len, 0.0f);
            allpasses[c][i].pos = 0;
        }
    }

    ma_node_config cfg = ma_node_config_init();
    cfg.vtable          = &kReverbNodeVtable;
    cfg.pInputChannels  = &channels;
    cfg.pOutputChannels = &channels;
    if (ma_node_init(graph, &cfg, nullptr, &base) != MA_SUCCESS) {
        return false;
    }
    initialized = true;
    return true;
}

void SchroederReverbNode::uninit() noexcept {
    if (initialized) {
        ma_node_uninit(&base, nullptr);
        initialized = false;
    }
    for (auto& ch_combs : combs) {
        for (auto& cb : ch_combs) cb.buf.clear();
    }
    for (auto& ch_aps : allpasses) {
        for (auto& ap : ch_aps) ap.buf.clear();
    }
}

void SchroederReverbNode::set_params(f32 room, f32 damp, f32 wet_mix) noexcept {
    room_size.store(std::clamp(room, 0.0f, 0.96f), std::memory_order_relaxed);
    damping.store(std::clamp(damp, 0.0f, 0.95f), std::memory_order_relaxed);
    wet.store(std::clamp(wet_mix, 0.0f, 1.0f), std::memory_order_relaxed);
}

void AudioBusNode::apply_gain() noexcept {
    if (!group_inited) return;
    const f32 effective = muted ? 0.0f : std::max(0.0f, volume);
    ma_sound_group_set_volume(&group, effective);
}

void AudioBusNode::uninit_all() noexcept {
    if (reverb_enabled) {
        reverb.uninit();
        reverb_enabled = false;
    }
    if (delay_enabled) {
        ma_delay_node_uninit(&delay, nullptr);
        delay_enabled = false;
    }
    if (hpf_enabled) {
        ma_hpf_node_uninit(&hpf, nullptr);
        hpf_enabled = false;
    }
    if (lpf_enabled) {
        ma_lpf_node_uninit(&lpf, nullptr);
        lpf_enabled = false;
    }
    if (group_inited) {
        ma_sound_group_uninit(&group);
        group_inited = false;
    }
}

void AudioVoiceSlot::uninit() noexcept {
    if (sound_inited) {
        ma_sound_stop(&sound);
        ma_sound_uninit(&sound);
        sound_inited = false;
    }
    if (decoder_inited) {
        ma_decoder_uninit(&decoder);
        decoder_inited = false;
    }
    if (pcm_ref_inited) {
        ma_audio_buffer_ref_uninit(&pcm_ref);
        pcm_ref_inited = false;
    }
    io_cursor.clip.reset();
    clip.reset();
}

} // namespace internal

// ==================== AudioBus 公共接口 ====================

bool AudioBus::valid() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return false;
    std::lock_guard lock(st->mutex);
    return st->find_bus_locked(m_id) != nullptr;
}

std::string_view AudioBus::name() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return {};
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    return b ? std::string_view(b->name) : std::string_view{};
}

AudioBusId AudioBus::parent_id() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return kInvalidAudioBusId;
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    return b ? b->parent_id : kInvalidAudioBusId;
}

void AudioBus::set_volume(f32 linear) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* b = st->find_bus_locked(m_id)) {
        b->volume = std::max(0.0f, linear);
        b->fading = false;
        b->apply_gain();
    }
}

f32 AudioBus::volume() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return 0.0f;
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    return b ? b->volume : 0.0f;
}

void AudioBus::fade_to(f32 target_volume, f32 duration_sec) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    if (!b) return;
    const f32 clamped = std::max(0.0f, target_volume);
    if (duration_sec <= 1e-4f) {
        b->volume = clamped;
        b->fading = false;
        b->apply_gain();
        return;
    }
    b->fade_start    = b->volume;
    b->fade_target   = clamped;
    b->fade_duration = duration_sec;
    b->fade_elapsed  = 0.0f;
    b->fading        = true;
}

void AudioBus::set_mute(bool muted) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* b = st->find_bus_locked(m_id)) {
        b->muted = muted;
        b->apply_gain();
    }
}

bool AudioBus::muted() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return false;
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    return b ? b->muted : false;
}

void AudioBus::set_paused(bool paused) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* b = st->find_bus_locked(m_id)) {
        b->paused = paused;
        if (paused) {
            (void)ma_sound_group_stop(&b->group);
        } else {
            (void)ma_sound_group_start(&b->group);
        }
    }
}

bool AudioBus::paused() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return false;
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    return b ? b->paused : false;
}

void AudioBus::set_pitch(f32 pitch) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* b = st->find_bus_locked(m_id)) {
        b->pitch = std::clamp(pitch, 0.05f, 8.0f);
        ma_sound_group_set_pitch(&b->group, b->pitch);
    }
}

f32 AudioBus::pitch() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return 1.0f;
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    return b ? b->pitch : 1.0f;
}

bool AudioBus::set_lowpass(f32 cutoff_hz, u32 order, Reporter rep) {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) {
        rep.report(ErrorAudio::NotInitialized, "AudioBus::set_lowpass: AudioEngine not initialized");
        return false;
    }
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    if (!b) {
        rep.report(ErrorAudio::BusNotFound, "AudioBus::set_lowpass: bus not found");
        return false;
    }
    const u32 ch = ma_engine_get_channels(&st->engine);
    const u32 sr = ma_engine_get_sample_rate(&st->engine);
    const f64 clamped_hz = std::clamp<f64>(cutoff_hz, 20.0, static_cast<f64>(sr) * 0.48);
    const u32 ord = std::clamp<u32>(order, 1u, 8u);

    if (b->lpf_enabled) {
        const ma_lpf_config cfg = ma_lpf_config_init(ma_format_f32, ch, sr, clamped_hz, ord);
        if (ma_lpf_node_reinit(&cfg, &b->lpf) != MA_SUCCESS) {
            rep.report(ErrorAudio::DspFailed, "AudioBus::set_lowpass: ma_lpf_node_reinit failed");
            return false;
        }
        return true;
    }

    const ma_lpf_node_config cfg = ma_lpf_node_config_init(ch, sr, clamped_hz, ord);
    if (ma_lpf_node_init(ma_engine_get_node_graph(&st->engine), &cfg, nullptr, &b->lpf) != MA_SUCCESS) {
        rep.report(ErrorAudio::DspFailed, "AudioBus::set_lowpass: ma_lpf_node_init failed");
        return false;
    }
    b->lpf_enabled = true;
    st->rewire_bus_chain_locked(*b);
    return true;
}

void AudioBus::clear_lowpass() noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    if (!b || !b->lpf_enabled) return;
    b->lpf_enabled = false;
    st->rewire_bus_chain_locked(*b);
    ma_lpf_node_uninit(&b->lpf, nullptr);
}

bool AudioBus::set_highpass(f32 cutoff_hz, u32 order, Reporter rep) {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) {
        rep.report(ErrorAudio::NotInitialized, "AudioBus::set_highpass: AudioEngine not initialized");
        return false;
    }
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    if (!b) {
        rep.report(ErrorAudio::BusNotFound, "AudioBus::set_highpass: bus not found");
        return false;
    }
    const u32 ch = ma_engine_get_channels(&st->engine);
    const u32 sr = ma_engine_get_sample_rate(&st->engine);
    const f64 clamped_hz = std::clamp<f64>(cutoff_hz, 20.0, static_cast<f64>(sr) * 0.48);
    const u32 ord = std::clamp<u32>(order, 1u, 8u);

    if (b->hpf_enabled) {
        const ma_hpf_config cfg = ma_hpf_config_init(ma_format_f32, ch, sr, clamped_hz, ord);
        if (ma_hpf_node_reinit(&cfg, &b->hpf) != MA_SUCCESS) {
            rep.report(ErrorAudio::DspFailed, "AudioBus::set_highpass: ma_hpf_node_reinit failed");
            return false;
        }
        return true;
    }

    const ma_hpf_node_config cfg = ma_hpf_node_config_init(ch, sr, clamped_hz, ord);
    if (ma_hpf_node_init(ma_engine_get_node_graph(&st->engine), &cfg, nullptr, &b->hpf) != MA_SUCCESS) {
        rep.report(ErrorAudio::DspFailed, "AudioBus::set_highpass: ma_hpf_node_init failed");
        return false;
    }
    b->hpf_enabled = true;
    st->rewire_bus_chain_locked(*b);
    return true;
}

void AudioBus::clear_highpass() noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    if (!b || !b->hpf_enabled) return;
    b->hpf_enabled = false;
    st->rewire_bus_chain_locked(*b);
    ma_hpf_node_uninit(&b->hpf, nullptr);
}

bool AudioBus::set_delay(f32 delay_sec, f32 decay, f32 wet, Reporter rep) {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) {
        rep.report(ErrorAudio::NotInitialized, "AudioBus::set_delay: AudioEngine not initialized");
        return false;
    }
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    if (!b) {
        rep.report(ErrorAudio::BusNotFound, "AudioBus::set_delay: bus not found");
        return false;
    }
    if (b->delay_enabled) {
        b->delay_enabled = false;
        st->rewire_bus_chain_locked(*b);
        ma_delay_node_uninit(&b->delay, nullptr);
    }
    const u32 ch = ma_engine_get_channels(&st->engine);
    const u32 sr = ma_engine_get_sample_rate(&st->engine);
    const u32 delay_frames = std::max<u32>(1u, static_cast<u32>(std::clamp(delay_sec, 0.005f, 2.0f) * static_cast<f32>(sr)));
    ma_delay_node_config cfg = ma_delay_node_config_init(ch, sr, delay_frames, std::clamp(decay, 0.0f, 0.95f));
    cfg.delay.wet = std::clamp(wet, 0.0f, 1.0f);
    cfg.delay.dry = 1.0f;
    if (ma_delay_node_init(ma_engine_get_node_graph(&st->engine), &cfg, nullptr, &b->delay) != MA_SUCCESS) {
        rep.report(ErrorAudio::DspFailed, "AudioBus::set_delay: ma_delay_node_init failed");
        return false;
    }
    b->delay_enabled = true;
    st->rewire_bus_chain_locked(*b);
    return true;
}

void AudioBus::clear_delay() noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    if (!b || !b->delay_enabled) return;
    b->delay_enabled = false;
    st->rewire_bus_chain_locked(*b);
    ma_delay_node_uninit(&b->delay, nullptr);
}

bool AudioBus::set_reverb(f32 room_size, f32 damping, f32 wet, Reporter rep) {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) {
        rep.report(ErrorAudio::NotInitialized, "AudioBus::set_reverb: AudioEngine not initialized");
        return false;
    }
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    if (!b) {
        rep.report(ErrorAudio::BusNotFound, "AudioBus::set_reverb: bus not found");
        return false;
    }
    if (b->reverb_enabled) {
        b->reverb.set_params(room_size, damping, wet);
        return true;
    }
    const u32 ch = ma_engine_get_channels(&st->engine);
    const u32 sr = ma_engine_get_sample_rate(&st->engine);
    if (!b->reverb.init(ma_engine_get_node_graph(&st->engine), ch, sr, room_size, damping, wet)) {
        rep.report(ErrorAudio::DspFailed, "AudioBus::set_reverb: reverb node init failed");
        return false;
    }
    b->reverb_enabled = true;
    st->rewire_bus_chain_locked(*b);
    return true;
}

void AudioBus::clear_reverb() noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    auto* b = st->find_bus_locked(m_id);
    if (!b || !b->reverb_enabled) return;
    b->reverb_enabled = false;
    st->rewire_bus_chain_locked(*b);
    b->reverb.uninit();
}

void AudioBus::clear_effects() noexcept {
    clear_lowpass();
    clear_highpass();
    clear_delay();
    clear_reverb();
}

// ==================== AudioVoice 公共接口 ====================

bool AudioVoice::valid() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return false;
    std::lock_guard lock(st->mutex);
    return st->find_voice_locked(m_id) != nullptr;
}

AudioStatus AudioVoice::status() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return AudioStatus::Invalid;
    std::lock_guard lock(st->mutex);
    auto* v = st->find_voice_locked(m_id);
    if (!v || !v->sound_inited) return AudioStatus::Invalid;
    if (ma_sound_is_playing(&v->sound)) return AudioStatus::Playing;
    if (v->paused && !ma_sound_at_end(&v->sound)) return AudioStatus::Paused;
    return AudioStatus::Stopped;
}

void AudioVoice::play() noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        v->paused = false;
        v->stop_after_fade = false;
        (void)ma_sound_start(&v->sound);
    }
}

void AudioVoice::pause() noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        v->paused = true;
        (void)ma_sound_stop(&v->sound);
    }
}

void AudioVoice::stop() noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        v->paused = false;
        v->fading = false;
        v->stop_after_fade = false;
        (void)ma_sound_stop(&v->sound);
        (void)ma_sound_seek_to_pcm_frame(&v->sound, 0);
    }
}

void AudioVoice::stop_with_fade(f32 fade_out_sec) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    auto* v = st->find_voice_locked(m_id);
    if (!v || !v->sound_inited) return;
    if (fade_out_sec <= 1e-4f) {
        v->paused = false;
        v->fading = false;
        v->stop_after_fade = false;
        (void)ma_sound_stop(&v->sound);
        return;
    }
    v->fade_start      = v->volume;
    v->fade_target     = 0.0f;
    v->fade_duration   = fade_out_sec;
    v->fade_elapsed    = 0.0f;
    v->fading          = true;
    v->stop_after_fade = true;
}

void AudioVoice::set_volume(f32 linear) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        v->volume = std::max(0.0f, linear);
        v->fading = false;
        ma_sound_set_volume(&v->sound, v->volume);
    }
}

f32 AudioVoice::volume() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return 0.0f;
    std::lock_guard lock(st->mutex);
    auto* v = st->find_voice_locked(m_id);
    return v ? v->volume : 0.0f;
}

void AudioVoice::fade_to(f32 target_volume, f32 duration_sec) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    auto* v = st->find_voice_locked(m_id);
    if (!v || !v->sound_inited) return;
    const f32 clamped = std::max(0.0f, target_volume);
    if (duration_sec <= 1e-4f) {
        v->volume = clamped;
        v->fading = false;
        ma_sound_set_volume(&v->sound, v->volume);
        return;
    }
    v->fade_start      = v->volume;
    v->fade_target     = clamped;
    v->fade_duration   = duration_sec;
    v->fade_elapsed    = 0.0f;
    v->fading          = true;
    v->stop_after_fade = false;
}

void AudioVoice::set_pitch(f32 pitch) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        v->pitch = std::clamp(pitch, 0.05f, 8.0f);
        ma_sound_set_pitch(&v->sound, v->pitch);
    }
}

f32 AudioVoice::pitch() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return 1.0f;
    std::lock_guard lock(st->mutex);
    auto* v = st->find_voice_locked(m_id);
    return v ? v->pitch : 1.0f;
}

void AudioVoice::set_pan(f32 pan) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        v->pan = std::clamp(pan, -1.0f, 1.0f);
        ma_sound_set_pan(&v->sound, v->pan);
    }
}

f32 AudioVoice::pan() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return 0.0f;
    std::lock_guard lock(st->mutex);
    auto* v = st->find_voice_locked(m_id);
    return v ? v->pan : 0.0f;
}

void AudioVoice::set_looping(bool loop) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        v->looping = loop;
        ma_sound_set_looping(&v->sound, loop ? MA_TRUE : MA_FALSE);
    }
}

bool AudioVoice::is_looping() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return false;
    std::lock_guard lock(st->mutex);
    auto* v = st->find_voice_locked(m_id);
    return v ? v->looping : false;
}

f64 AudioVoice::tell_sec() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return 0.0;
    std::lock_guard lock(st->mutex);
    auto* v = st->find_voice_locked(m_id);
    if (!v || !v->sound_inited) return 0.0;
    float sec = 0.0f;
    if (ma_sound_get_cursor_in_seconds(&v->sound, &sec) != MA_SUCCESS) return 0.0;
    return static_cast<f64>(sec);
}

f64 AudioVoice::duration_sec() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return 0.0;
    std::lock_guard lock(st->mutex);
    auto* v = st->find_voice_locked(m_id);
    if (!v || !v->sound_inited) return 0.0;
    float sec = 0.0f;
    if (ma_sound_get_length_in_seconds(&v->sound, &sec) == MA_SUCCESS && sec > 0.0f) {
        return static_cast<f64>(sec);
    }
    return v->clip ? v->clip->info.duration_sec : 0.0;
}

bool AudioVoice::seek_sec(f64 sec, Reporter rep) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) {
        rep.report(ErrorAudio::NotInitialized, "AudioVoice::seek_sec: AudioEngine not initialized");
        return false;
    }
    std::lock_guard lock(st->mutex);
    auto* v = st->find_voice_locked(m_id);
    if (!v || !v->sound_inited) {
        rep.report(ErrorAudio::VoiceNotFound, "AudioVoice::seek_sec: voice not found");
        return false;
    }
    const f64 clamped = std::max(0.0, sec);
    const u32 sr = (v->clip && v->clip->info.sample_rate > 0)
        ? v->clip->info.sample_rate
        : ma_engine_get_sample_rate(&st->engine);
    const ma_uint64 frame = static_cast<ma_uint64>(std::llround(clamped * static_cast<f64>(sr)));
    if (ma_sound_seek_to_pcm_frame(&v->sound, frame) != MA_SUCCESS) {
        rep.report(ErrorAudio::IoFailed, "AudioVoice::seek_sec: ma_sound_seek_to_pcm_frame failed");
        return false;
    }
    return true;
}

void AudioVoice::set_spatial(bool enabled) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        v->spatial = enabled;
        ma_sound_set_spatialization_enabled(&v->sound, enabled ? MA_TRUE : MA_FALSE);
    }
}

void AudioVoice::set_position(vec3 pos) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        ma_sound_set_position(&v->sound, pos.x, pos.y, pos.z);
    }
}

vec3 AudioVoice::position() const noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return vec3(0.0f);
    std::lock_guard lock(st->mutex);
    auto* v = st->find_voice_locked(m_id);
    if (!v || !v->sound_inited) return vec3(0.0f);
    const ma_vec3f p = ma_sound_get_position(&v->sound);
    return vec3(p.x, p.y, p.z);
}

void AudioVoice::set_velocity(vec3 vel) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        ma_sound_set_velocity(&v->sound, vel.x, vel.y, vel.z);
    }
}

void AudioVoice::set_direction(vec3 dir) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        ma_sound_set_direction(&v->sound, dir.x, dir.y, dir.z);
    }
}

void AudioVoice::set_attenuation(AudioAttenuation model, f32 min_dist, f32 max_dist, f32 rolloff) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        ma_sound_set_attenuation_model(&v->sound, internal::to_ma_attenuation(model));
        ma_sound_set_min_distance(&v->sound, std::max(0.01f, min_dist));
        ma_sound_set_max_distance(&v->sound, std::max(min_dist + 0.01f, max_dist));
        ma_sound_set_rolloff(&v->sound, std::max(0.0f, rolloff));
    }
}

void AudioVoice::set_cone(f32 inner_deg, f32 outer_deg, f32 outer_gain) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        const f32 inner_rad = glm::radians(std::clamp(inner_deg, 0.0f, 360.0f));
        const f32 outer_rad = glm::radians(std::clamp(outer_deg, inner_deg, 360.0f));
        ma_sound_set_cone(&v->sound, inner_rad, outer_rad, std::clamp(outer_gain, 0.0f, 1.0f));
    }
}

void AudioVoice::set_doppler_factor(f32 factor) noexcept {
    auto st = m_engine.lock();
    if (!st || !st->engine_inited) return;
    std::lock_guard lock(st->mutex);
    if (auto* v = st->find_voice_locked(m_id); v && v->sound_inited) {
        ma_sound_set_doppler_factor(&v->sound, std::max(0.0f, factor));
    }
}

} // namespace age0

#include "internal/audio_state.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/constants.hpp>

namespace age0 {

namespace internal {

namespace {

    ma_result io_decoder_on_read(
        ma_decoder* pDecoder,
        void* pBufferOut,
        size_t bytesToRead,
        size_t* pBytesRead
    ) noexcept try {
        if (pBytesRead) *pBytesRead = 0;
        auto* cur = static_cast<IoDecoderCursor*>(pDecoder->pUserData);
        if (!cur || !cur->clip || !pBufferOut) return MA_ERROR;
        auto& rec = *cur->clip;
        auto* dst = static_cast<std::byte*>(pBufferOut);
        usize copied = 0;
        while (copied < bytesToRead && cur->offset < rec.io_byte_size) {
            // Only a cache miss touches the shared stream. Allocation happens at decoder creation.
            if (cur->offset < cur->page_start || cur->offset - cur->page_start >= cur->page_size) {
                std::lock_guard lock(rec.io_mutex);
                cur->page_size = 0;
                const auto n = std::min<u64>(cur->page.size(), rec.io_byte_size - cur->offset);
                auto req = rec.io.read(std::span(cur->page).first(n), cur->offset, Reporter::silent());
                const auto res = rec.io.fetch(req, Reporter::silent());
                if (!res.ok() || !res.bytes) return MA_IO_ERROR;
                cur->page_start = cur->offset;
                cur->page_size = res.bytes;
            }
            const usize pos = static_cast<usize>(cur->offset - cur->page_start);
            const usize n = std::min(bytesToRead - copied, cur->page_size - pos);
            std::memcpy(dst + copied, cur->page.data() + pos, n);
            copied += n;
            cur->offset += n;
            if (pBytesRead) *pBytesRead = copied;
        }
        return copied || !bytesToRead ? MA_SUCCESS : MA_AT_END;
    } catch (...) {
        return MA_IO_ERROR;
    }

    ma_result io_decoder_on_seek(ma_decoder* decoder, ma_int64 delta, ma_seek_origin origin) noexcept {
        auto* cur = static_cast<IoDecoderCursor*>(decoder->pUserData);
        if (!cur || !cur->clip) return MA_ERROR;
        const u64 size = cur->clip->io_byte_size;
        u64 base = 0;
        if (origin == ma_seek_origin_current) base = cur->offset;
        else if (origin == ma_seek_origin_end) base = size;
        else if (origin != ma_seek_origin_start) return MA_BAD_SEEK;
        if (delta < 0) {
            const auto back = u64{0} - static_cast<u64>(delta);
            if (back > base) return MA_BAD_SEEK;
            cur->offset = base - back;
        } else {
            if (static_cast<u64>(delta) > size - base) return MA_BAD_SEEK;
            cur->offset = base + static_cast<u64>(delta);
        }
        return MA_SUCCESS;
    }

    bool init_decoder_for_clip(
        const std::shared_ptr<AudioClipRecord>& clip,
        IoDecoderCursor& cursor,
        ma_decoder& out_decoder,
        u32 target_sr
    ) {
        const ma_decoder_config dec_cfg = ma_decoder_config_init(ma_format_f32, 0, target_sr);
        const auto mapped = clip->io.mapped_span();
        if (!mapped.empty()) {
            // Mmap / Memory 后端：零拷贝无锁内存解码（Mmap 由 OS 内核按需自动分片缺页）
            return ma_decoder_init_memory(mapped.data(), mapped.size(), &dec_cfg, &out_decoder) == MA_SUCCESS;
        }
        cursor.page.resize(std::min<u64>(clip->io_byte_size, 32 * 1024));
        cursor.clip   = clip;
        cursor.offset = 0;
        return ma_decoder_init(io_decoder_on_read, io_decoder_on_seek, &cursor, &dec_cfg, &out_decoder) == MA_SUCCESS;
    }

    std::string resolve_unique_clip_name_locked(
        const AudioEngineState& st,
        std::string_view name,
        NameConflictPolicy conflict,
        AudioClipId& out_existing,
        Reporter rep
    ) {
        out_existing = kInvalidAudioClipId;
        if (name.empty()) return {};

        const auto it = st.clip_by_name.find(name);
        if (it == st.clip_by_name.end()) {
            return std::string(name);
        }
        if (conflict == NameConflictPolicy::ReuseExisting) {
            out_existing = it->second;
            return {};
        }
        if (conflict == NameConflictPolicy::Error) {
            rep.report(ErrorAudio::AlreadyCreated, "AudioClip name '{}' already exists", name);
            return {};
        }
        for (u32 suffix = 2;; ++suffix) {
            std::string candidate = std::string(name) + "#" + std::to_string(suffix);
            if (st.clip_by_name.find(candidate) == st.clip_by_name.end()) {
                return candidate;
            }
        }
    }

    // Commit both indexes under the same lock. Decoding may have raced another loader.
    AudioClipId publish_clip_locked(AudioEngineState& st, const std::shared_ptr<AudioClipRecord>& rec,
                                    std::string_view name, NameConflictPolicy conflict, Reporter rep) {
        AudioClipId existing = kInvalidAudioClipId;
        rec->name = resolve_unique_clip_name_locked(st, name, conflict, existing, rep);
        if (!name.empty() && rec->name.empty()) return existing;
        const auto id = st.next_clip_id++;
        rec->id = id;
        st.clips.emplace(id, rec);
        try {
            if (!rec->name.empty()) st.clip_by_name.emplace(rec->name, id);
        } catch (...) {
            st.clips.erase(id);
            throw;
        }
        return id;
    }

} // namespace

void AudioEngineState::shutdown() noexcept {
    std::lock_guard lock(mutex);
    // 严格逆序销毁：Voices -> Buses -> Engine -> Clips（确保所有 decoder 在 IOContext 释放前停止）
    for (auto& v : voices) {
        if (v) v->uninit();
    }
    voices.clear();
    current_music_voice = kInvalidAudioVoiceId;

    // 先销毁非 Master 子总线，再销毁 Master 总线
    for (auto& [bid, bus] : buses) {
        if (bid != kMasterBusId && bus) {
            bus->uninit_all();
        }
    }
    if (auto it = buses.find(kMasterBusId); it != buses.end() && it->second) {
        it->second->uninit_all();
    }
    buses.clear();
    bus_by_name.clear();

    if (engine_inited) {
        ma_engine_uninit(&engine);
        engine_inited = false;
    }

    clips.clear();
    clip_by_name.clear();
}

AudioBusNode* AudioEngineState::find_bus_locked(AudioBusId id) noexcept {
    auto it = buses.find(id);
    return (it != buses.end()) ? it->second.get() : nullptr;
}

AudioVoiceSlot* AudioEngineState::find_voice_locked(AudioVoiceId id) noexcept {
    if (id == kInvalidAudioVoiceId) return nullptr;
    for (auto& v : voices) {
        if (v && v->id == id) return v.get();
    }
    return nullptr;
}

ma_node* AudioEngineState::resolve_bus_parent_input_locked(const AudioBusNode& bus) noexcept {
    if (bus.parent_id != kInvalidAudioBusId) {
        if (auto* parent = find_bus_locked(bus.parent_id); parent && parent->group_inited) {
            return &parent->group;
        }
    }
    return ma_engine_get_endpoint(&engine);
}

void AudioEngineState::rewire_bus_chain_locked(AudioBusNode& bus) noexcept {
    if (!engine_inited || !bus.group_inited) return;
    ma_node* tail = &bus.group;
    auto attach = [&](ma_node* next) {
        (void)ma_node_attach_output_bus(tail, 0, next, 0);
        tail = next;
    };
    if (bus.lpf_enabled)    attach(&bus.lpf);
    if (bus.hpf_enabled)    attach(&bus.hpf);
    if (bus.delay_enabled)  attach(&bus.delay);
    if (bus.reverb_enabled) attach(&bus.reverb.base);
    (void)ma_node_attach_output_bus(tail, 0, resolve_bus_parent_input_locked(bus), 0);
}

void AudioEngineState::reclaim_finished_voices_locked() noexcept {
    std::erase_if(voices, [&](std::unique_ptr<AudioVoiceSlot>& v) {
        if (!v || !v->sound_inited) return true;
        if (v->one_shot && !v->paused && !v->looping && ma_sound_at_end(&v->sound)) {
            if (current_music_voice == v->id) current_music_voice = kInvalidAudioVoiceId;
            v->uninit();
            return true;
        }
        return false;
    });
}

bool AudioEngineState::ensure_voice_capacity_locked(i32 incoming_priority) noexcept {
    reclaim_finished_voices_locked();
    const u32 cap = std::max<u32>(config.max_voices, 1u);
    if (voices.size() < cap) return true;

    // 按优先级抢占（Voice Stealing）：先挑已停止的非活跃槽位，再挑优先级 <= incoming 的最老最低优先级槽位
    usize victim_idx = ~usize{0};
    for (usize i = 0; i < voices.size(); ++i) {
        auto& v = voices[i];
        if (!v || !v->sound_inited || (!ma_sound_is_playing(&v->sound) && !v->paused)) {
            victim_idx = i;
            break;
        }
    }
    if (victim_idx == ~usize{0}) {
        i32 best_prio  = incoming_priority;
        u64 best_order = ~u64{0};
        for (usize i = 0; i < voices.size(); ++i) {
            auto& v = voices[i];
            if (!v || v->id == current_music_voice) continue;
            if (v->priority <= incoming_priority &&
                (v->priority < best_prio || (v->priority == best_prio && v->start_order < best_order))) {
                best_prio  = v->priority;
                best_order = v->start_order;
                victim_idx = i;
            }
        }
    }
    if (victim_idx == ~usize{0}) {
        return false;
    }
    if (current_music_voice == voices[victim_idx]->id) {
        current_music_voice = kInvalidAudioVoiceId;
    }
    voices[victim_idx]->uninit();
    voices.erase(voices.begin() + static_cast<std::ptrdiff_t>(victim_idx));
    ++total_stolen;
    return true;
}

u64 AudioEngineState::next_rand_u64_locked() noexcept {
    rng_state += 0x9E3779B97F4A7C15ULL;
    u64 z = rng_state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

f32 AudioEngineState::rand_range_locked(f32 lo, f32 hi) noexcept {
    if (hi <= lo) return lo;
    const f64 u = static_cast<f64>(next_rand_u64_locked() >> 11) * (1.0 / 9007199254740992.0);
    return lo + static_cast<f32>(u * static_cast<f64>(hi - lo));
}

} // namespace internal

// ==================== AudioEngine 公共接口 ====================

AudioEngine::~AudioEngine() {
    destroy();
}

AudioEngine::AudioEngine(AudioEngine&& other) noexcept = default;
AudioEngine& AudioEngine::operator=(AudioEngine&& other) noexcept = default;

bool AudioEngine::create(const AudioEngineCreateInfo& info, Reporter rep) {
    if (valid()) {
        rep.report(ErrorAudio::AlreadyCreated, "AudioEngine::create called on an already initialized engine");
        return false;
    }
    auto st = std::make_shared<internal::AudioEngineState>();
    st->config = info;
    st->config.sample_rate    = std::max<u32>(info.sample_rate, 8000u);
    st->config.channels       = std::clamp<u32>(info.channels, 1u, 8u);
    st->config.max_voices     = std::clamp<u32>(info.max_voices, 1u, 512u);
    st->config.listener_count = std::clamp<u32>(info.listener_count, 1u, age0_audio_max_listeners);

    ma_engine_config cfg = ma_engine_config_init();
    cfg.channels      = st->config.channels;
    cfg.sampleRate    = st->config.sample_rate;
    cfg.listenerCount = st->config.listener_count;
    cfg.noDevice      = st->config.headless ? MA_TRUE : MA_FALSE;

    const ma_result res = ma_engine_init(&cfg, &st->engine);
    if (res != MA_SUCCESS) {
        rep.report(ErrorAudio::DeviceInitFailed, "AudioEngine::create: ma_engine_init failed (ma_result={})", static_cast<int>(res));
        return false;
    }
    st->engine_inited = true;

    // 初始化默认内置总线树：Master -> { Music, Sfx, Ui, Voice, Ambient }
    auto add_builtin_bus = [&](AudioBusId id, AudioBusId parent_id, std::string_view bus_name) -> bool {
        auto node = std::make_unique<internal::AudioBusNode>();
        node->id        = id;
        node->parent_id = parent_id;
        node->name      = std::string(bus_name);
        node->volume    = (id == kMasterBusId) ? std::max(0.0f, st->config.master_volume) : 1.0f;

        ma_sound_group* parent_grp = nullptr;
        if (parent_id != kInvalidAudioBusId) {
            if (auto* p = st->find_bus_locked(parent_id)) {
                parent_grp = &p->group;
            }
        }
        if (ma_sound_group_init(&st->engine, MA_SOUND_FLAG_NO_SPATIALIZATION, parent_grp, &node->group) != MA_SUCCESS) {
            return false;
        }
        node->group_inited = true;
        node->apply_gain();
        st->rewire_bus_chain_locked(*node);
        st->bus_by_name.emplace(node->name, id);
        st->buses.emplace(id, std::move(node));
        return true;
    };

    if (!add_builtin_bus(kMasterBusId,  kInvalidAudioBusId, "Master") ||
        !add_builtin_bus(kMusicBusId,   kMasterBusId,       "Music")  ||
        !add_builtin_bus(kSfxBusId,     kMasterBusId,       "Sfx")    ||
        !add_builtin_bus(kUiBusId,      kMasterBusId,       "Ui")     ||
        !add_builtin_bus(kVoiceBusId,   kMasterBusId,       "Voice")  ||
        !add_builtin_bus(kAmbientBusId, kMasterBusId,       "Ambient")) {
        st->shutdown();
        rep.report(ErrorAudio::DeviceInitFailed, "AudioEngine::create: failed to initialize default audio buses");
        return false;
    }

    // 默认监听器在原点朝向 -Z、上方向 +Y（对齐 age0/GLM 右手坐标系）
    for (u32 i = 0; i < st->config.listener_count; ++i) {
        ma_engine_listener_set_position(&st->engine, i, 0.0f, 0.0f, 0.0f);
        ma_engine_listener_set_direction(&st->engine, i, 0.0f, 0.0f, -1.0f);
        ma_engine_listener_set_world_up(&st->engine, i, 0.0f, 1.0f, 0.0f);
        ma_engine_listener_set_velocity(&st->engine, i, 0.0f, 0.0f, 0.0f);
    }

    m_state = std::move(st);
    return true;
}

void AudioEngine::destroy() noexcept {
    if (m_state) {
        m_state->shutdown();
        m_state.reset();
    }
}

bool AudioEngine::valid() const noexcept {
    return m_state && m_state->engine_inited;
}

AudioClipId AudioEngine::load_clip(
    std::string_view name,
    alib0::IOContext&& io,
    AudioDecodeMode decode_mode,
    Reporter rep,
    NameConflictPolicy conflict
) {
    if (!valid()) {
        rep.report(ErrorAudio::NotInitialized, "AudioEngine::load_clip: engine not initialized");
        return kInvalidAudioClipId;
    }
    if (!io.is_open()) {
        rep.report(ErrorAudio::IoFailed, "AudioEngine::load_clip: IOContext is not open");
        return kInvalidAudioClipId;
    }

    // 先检查名称冲突（避免 ReuseExisting 时做无用解码）
    std::string resolved_name;
    u32 engine_sr = 0;
    {
        std::lock_guard lock(m_state->mutex);
        AudioClipId existing = kInvalidAudioClipId;
        resolved_name = internal::resolve_unique_clip_name_locked(*m_state, name, conflict, existing, rep);
        if (existing != kInvalidAudioClipId) return existing;
        if (!name.empty() && resolved_name.empty()) return kInvalidAudioClipId;
        engine_sr = ma_engine_get_sample_rate(&m_state->engine);
    }

    const auto opt_size = io.size(rep);
    if (!opt_size || *opt_size == 0) {
        rep.report(ErrorAudio::ClipLoadFailed, "AudioEngine::load_clip: empty or unreadable audio stream '{}'", name);
        return kInvalidAudioClipId;
    }
    const u64 byte_size = *opt_size;

    // 按 Auto 策略决定是预解码共享 PCM 还是直接持有 IOContext 按需解码
    AudioDecodeMode actual_mode = decode_mode;
    if (actual_mode == AudioDecodeMode::Auto) {
        if (io.backend() == alib0::IOBackend::Mmap) {
            actual_mode = AudioDecodeMode::OnDemand;
        } else if (byte_size <= age0_audio_auto_predecode_threshold) {
            actual_mode = AudioDecodeMode::Predecode;
        } else {
            actual_mode = AudioDecodeMode::OnDemand;
        }
    }

    auto rec = std::make_shared<internal::AudioClipRecord>();
    const std::string requested_name(name);
    rec->io           = std::move(io);
    rec->io_byte_size = byte_size;
    rec->uses_io      = true;

    // 探测音频元信息（并按需完整预解码）
    internal::IoDecoderCursor probe_cur {};
    ma_decoder probe_dec {};
    if (!internal::init_decoder_for_clip(rec, probe_cur, probe_dec, engine_sr)) {
        rep.report(ErrorAudio::DecodeFailed, "AudioEngine::load_clip: failed to decode audio format for '{}'", name);
        return kInvalidAudioClipId;
    }

    std::unique_ptr<ma_decoder, decltype(&ma_decoder_uninit)> probe_guard(&probe_dec, ma_decoder_uninit);
    const u32 ch = probe_dec.outputChannels;
    const u32 sr = probe_dec.outputSampleRate;
    ma_uint64 total_frames = 0;
    (void)ma_decoder_get_length_in_pcm_frames(&probe_dec, &total_frames);

    if (actual_mode == AudioDecodeMode::Predecode) {
        std::vector<f32> pcm;
        if (ch && total_frames > 0 && total_frames <= pcm.max_size() / ch) {
            pcm.reserve(static_cast<usize>(total_frames) * ch);
        }
        std::array<f32, 4096> chunk {};
        const ma_uint64 chunk_frames = chunk.size() / std::max<u32>(ch, 1u);
        for (;;) {
            ma_uint64 frames_read = 0;
            const ma_result r = ma_decoder_read_pcm_frames(&probe_dec, chunk.data(), chunk_frames, &frames_read);
            if (frames_read > 0) {
                pcm.insert(pcm.end(), chunk.data(), chunk.data() + frames_read * ch);
            }
            if (r != MA_SUCCESS && r != MA_AT_END) {
                rep.report(ErrorAudio::DecodeFailed, "PCM decode failed ({})", static_cast<int>(r));
                return kInvalidAudioClipId;
            }
            if (r == MA_AT_END || frames_read < chunk_frames) {
                break;
            }
        }
        probe_guard.reset();

        if (pcm.empty()) {
            rep.report(ErrorAudio::DecodeFailed, "AudioEngine::load_clip: decoded 0 PCM frames for '{}'", name);
            return kInvalidAudioClipId;
        }
        rec->pcm_samples = std::move(pcm);
        rec->io          = alib0::IOContext{}; // 预解码完毕，立即释放文件句柄
        rec->uses_io     = false;
        total_frames     = rec->pcm_samples.size() / std::max<u32>(ch, 1u);
    } else {
        probe_guard.reset();
    }

    rec->info = AudioClipInfo {
        .sample_rate  = sr,
        .channels     = ch,
        .frame_count  = total_frames,
        .duration_sec = sr > 0 ? static_cast<f64>(total_frames) / static_cast<f64>(sr) : 0.0,
        .decode_mode  = actual_mode,
        .valid        = true
    };

    std::lock_guard lock(m_state->mutex);
    return internal::publish_clip_locked(*m_state, rec, requested_name, conflict, rep);
}

AudioClipId AudioEngine::load_clip(
    std::string_view name,
    const alib0::Entry& entry,
    AudioDecodeMode decode_mode,
    const alib0::IOOpenOptions& open_opts,
    Reporter rep,
    NameConflictPolicy conflict
) {
    if (!entry.valid()) {
        rep.report(ErrorAudio::IoFailed, "AudioEngine::load_clip: invalid alib0::Entry for '{}'", name);
        return kInvalidAudioClipId;
    }
    auto io = entry.open(open_opts, rep);
    if (!io.is_open()) {
        return kInvalidAudioClipId;
    }
    return load_clip(name, std::move(io), decode_mode, rep, conflict);
}

AudioClipId AudioEngine::register_pcm_clip(
    std::string_view name,
    std::span<const f32> interleaved_pcm,
    u32 sample_rate,
    u32 channels,
    Reporter rep,
    NameConflictPolicy conflict
) {
    if (!valid()) {
        rep.report(ErrorAudio::NotInitialized, "AudioEngine::register_pcm_clip: engine not initialized");
        return kInvalidAudioClipId;
    }
    if (interleaved_pcm.empty() || sample_rate < 8000 || channels == 0 || channels > 8 ||
        (interleaved_pcm.size() % channels) != 0) {
        rep.report(ErrorAudio::InvalidArgument, "AudioEngine::register_pcm_clip: invalid PCM buffer or format");
        return kInvalidAudioClipId;
    }

    auto rec = std::make_shared<internal::AudioClipRecord>();
    rec->pcm_samples.assign(interleaved_pcm.begin(), interleaved_pcm.end());
    rec->uses_io     = false;

    const u64 frames = rec->pcm_samples.size() / channels;
    rec->info = AudioClipInfo {
        .sample_rate  = sample_rate,
        .channels     = channels,
        .frame_count  = frames,
        .duration_sec = static_cast<f64>(frames) / static_cast<f64>(sample_rate),
        .decode_mode  = AudioDecodeMode::Predecode,
        .valid        = true
    };

    std::lock_guard lock(m_state->mutex);
    return internal::publish_clip_locked(*m_state, rec, name, conflict, rep);
}

AudioClipId AudioEngine::create_procedural_clip(
    std::string_view name,
    const AudioProceduralSpec& spec,
    Reporter rep,
    NameConflictPolicy conflict
) {
    std::vector<f32> pcm;
    internal::generate_procedural_pcm(spec, pcm);
    const u32 sr = std::max<u32>(spec.sample_rate, 8000u);
    const u32 ch = std::clamp<u32>(spec.channels, 1u, 2u);
    return register_pcm_clip(name, pcm, sr, ch, rep, conflict);
}

bool AudioEngine::unload_clip(AudioClipId id) noexcept {
    if (!valid() || id == kInvalidAudioClipId) return false;
    std::lock_guard lock(m_state->mutex);
    auto it = m_state->clips.find(id);
    if (it == m_state->clips.end()) return false;
    if (it->second && !it->second->name.empty()) {
        m_state->clip_by_name.erase(it->second->name);
    }
    m_state->clips.erase(id);
    return true;
}

AudioClipId AudioEngine::find_clip(std::string_view name) const noexcept {
    if (!valid() || name.empty()) return kInvalidAudioClipId;
    std::lock_guard lock(m_state->mutex);
    const auto it = m_state->clip_by_name.find(name);
    return (it != m_state->clip_by_name.end()) ? it->second : kInvalidAudioClipId;
}

AudioClipInfo AudioEngine::clip_info(AudioClipId id) const noexcept {
    if (!valid() || id == kInvalidAudioClipId) return {};
    std::lock_guard lock(m_state->mutex);
    const auto it = m_state->clips.find(id);
    return (it != m_state->clips.end() && it->second) ? it->second->info : AudioClipInfo{};
}

AudioBus AudioEngine::create_bus(std::string_view name, AudioBusId parent, Reporter rep) {
    if (!valid()) {
        rep.report(ErrorAudio::NotInitialized, "AudioEngine::create_bus: engine not initialized");
        return {};
    }
    if (name.empty()) {
        rep.report(ErrorAudio::InvalidArgument, "AudioEngine::create_bus: empty bus name");
        return {};
    }
    std::lock_guard lock(m_state->mutex);
    if (m_state->bus_by_name.find(name) != m_state->bus_by_name.end()) {
        rep.report(ErrorAudio::AlreadyCreated, "AudioEngine::create_bus: bus '{}' already exists", name);
        return {};
    }
    auto* parent_node = m_state->find_bus_locked(parent);
    if (!parent_node) {
        rep.report(ErrorAudio::BusNotFound, "AudioEngine::create_bus: parent bus {} not found", parent);
        return {};
    }

    auto node = std::make_unique<internal::AudioBusNode>();
    node->id        = m_state->next_bus_id++;
    node->parent_id = parent;
    node->name      = std::string(name);
    if (ma_sound_group_init(&m_state->engine, MA_SOUND_FLAG_NO_SPATIALIZATION, &parent_node->group, &node->group) != MA_SUCCESS) {
        rep.report(ErrorAudio::DspFailed, "AudioEngine::create_bus: ma_sound_group_init failed for '{}'", name);
        return {};
    }
    node->group_inited = true;
    node->apply_gain();
    m_state->rewire_bus_chain_locked(*node);

    const AudioBusId id = node->id;
    m_state->bus_by_name.emplace(node->name, id);
    m_state->buses.emplace(id, std::move(node));
    return AudioBus(m_state, id);
}

AudioBus AudioEngine::bus(AudioBusId id) const noexcept {
    if (!valid() || id == kInvalidAudioBusId) return {};
    std::lock_guard lock(m_state->mutex);
    return m_state->find_bus_locked(id) ? AudioBus(m_state, id) : AudioBus{};
}

AudioBus AudioEngine::find_bus(std::string_view name) const noexcept {
    if (!valid() || name.empty()) return {};
    std::lock_guard lock(m_state->mutex);
    const auto it = m_state->bus_by_name.find(name);
    return (it != m_state->bus_by_name.end()) ? AudioBus(m_state, it->second) : AudioBus{};
}

void AudioEngine::set_master_volume(f32 linear) noexcept {
    master_bus().set_volume(linear);
}

f32 AudioEngine::master_volume() const noexcept {
    return master_bus().volume();
}

namespace {

    AudioVoice play_impl(
        const std::shared_ptr<internal::AudioEngineState>& st,
        AudioClipId clip_id,
        const AudioPlayParams& params,
        bool one_shot,
        Reporter rep
    ) {
        if (!st || !st->engine_inited) {
            rep.report(ErrorAudio::NotInitialized, "AudioEngine::play: engine not initialized");
            return {};
        }
        std::lock_guard lock(st->mutex);
        auto clip_it = st->clips.find(clip_id);
        if (clip_it == st->clips.end() || !clip_it->second) {
            rep.report(ErrorAudio::ClipNotFound, "AudioEngine::play: clip {} not found", clip_id);
            return {};
        }
        auto* bus_node = st->find_bus_locked(params.bus);
        if (!bus_node) {
            bus_node = st->find_bus_locked(kMasterBusId);
        }
        if (!bus_node || !bus_node->group_inited) {
            rep.report(ErrorAudio::BusNotFound, "AudioEngine::play: target bus {} not found", params.bus);
            return {};
        }
        if (!st->ensure_voice_capacity_locked(params.priority)) {
            rep.report(ErrorAudio::VoiceLimitReached, "AudioEngine::play: max voices ({}) reached", st->config.max_voices);
            return {};
        }

        auto slot = std::make_unique<internal::AudioVoiceSlot>();
        slot->id          = st->next_voice_id++;
        slot->clip        = clip_it->second;
        slot->bus_id      = bus_node->id;
        slot->one_shot    = one_shot;
        slot->paused      = params.paused;
        slot->looping     = params.loop;
        slot->spatial     = params.spatial;
        slot->priority    = params.priority;
        slot->start_order = st->next_order++;
        slot->volume      = std::max(0.0f, params.volume);
        slot->pitch       = std::clamp(params.pitch, 0.05f, 8.0f);
        slot->pan         = std::clamp(params.pan, -1.0f, 1.0f);

        ma_data_source* src = nullptr;
        if (!slot->clip->uses_io) {
            const u64 frames = slot->clip->pcm_samples.size() / std::max<u32>(slot->clip->info.channels, 1u);
            if (ma_audio_buffer_ref_init(
                    ma_format_f32,
                    slot->clip->info.channels,
                    slot->clip->pcm_samples.data(),
                    frames,
                    &slot->pcm_ref) != MA_SUCCESS) {
                rep.report(ErrorAudio::DecodeFailed, "AudioEngine::play: ma_audio_buffer_ref_init failed");
                return {};
            }
            slot->pcm_ref.sampleRate = slot->clip->info.sample_rate;
            slot->pcm_ref_inited = true;
            slot->uses_decoder   = false;
            src = &slot->pcm_ref;
        } else {
            const u32 sr = ma_engine_get_sample_rate(&st->engine);
            if (!internal::init_decoder_for_clip(slot->clip, slot->io_cursor, slot->decoder, sr)) {
                rep.report(ErrorAudio::DecodeFailed, "AudioEngine::play: on-demand decoder init failed");
                return {};
            }
            slot->decoder_inited = true;
            slot->uses_decoder   = true;
            src = &slot->decoder;
        }

        const ma_uint32 flags = params.spatial ? 0u : static_cast<ma_uint32>(MA_SOUND_FLAG_NO_SPATIALIZATION);
        if (ma_sound_init_from_data_source(&st->engine, src, flags, &bus_node->group, &slot->sound) != MA_SUCCESS) {
            slot->uninit();
            rep.report(ErrorAudio::DeviceInitFailed, "AudioEngine::play: ma_sound_init_from_data_source failed");
            return {};
        }
        slot->sound_inited = true;

        ma_sound_set_pitch(&slot->sound, slot->pitch);
        ma_sound_set_looping(&slot->sound, slot->looping ? MA_TRUE : MA_FALSE);

        if (params.fade_in_sec > 1e-4f) {
            slot->fade_start    = 0.0f;
            slot->fade_target   = slot->volume;
            slot->fade_duration = params.fade_in_sec;
            slot->fade_elapsed  = 0.0f;
            slot->fading        = true;
            slot->volume        = 0.0f;
            ma_sound_set_volume(&slot->sound, 0.0f);
        } else {
            ma_sound_set_volume(&slot->sound, slot->volume);
        }

        if (params.spatial) {
            ma_sound_set_spatialization_enabled(&slot->sound, MA_TRUE);
            ma_sound_set_position(&slot->sound, params.position.x, params.position.y, params.position.z);
            ma_sound_set_velocity(&slot->sound, params.velocity.x, params.velocity.y, params.velocity.z);
            ma_sound_set_direction(&slot->sound, params.direction.x, params.direction.y, params.direction.z);
            ma_sound_set_attenuation_model(&slot->sound, internal::to_ma_attenuation(params.attenuation));
            ma_sound_set_min_distance(&slot->sound, std::max(0.01f, params.min_distance));
            ma_sound_set_max_distance(&slot->sound, std::max(params.min_distance + 0.01f, params.max_distance));
            ma_sound_set_rolloff(&slot->sound, std::max(0.0f, params.rolloff));
            ma_sound_set_doppler_factor(&slot->sound, std::max(0.0f, params.doppler_factor));
            const f32 inner_rad = glm::radians(std::clamp(params.cone_inner_deg, 0.0f, 360.0f));
            const f32 outer_rad = glm::radians(std::clamp(params.cone_outer_deg, params.cone_inner_deg, 360.0f));
            ma_sound_set_cone(&slot->sound, inner_rad, outer_rad, std::clamp(params.cone_outer_gain, 0.0f, 1.0f));
        } else {
            ma_sound_set_spatialization_enabled(&slot->sound, MA_FALSE);
            ma_sound_set_pan(&slot->sound, slot->pan);
        }

        if (!params.paused) {
            (void)ma_sound_start(&slot->sound);
        }

        const AudioVoiceId vid = slot->id;
        st->voices.push_back(std::move(slot));
        ++st->total_played;
        return AudioVoice(st, vid);
    }

} // namespace

AudioVoice AudioEngine::play(AudioClipId clip, const AudioPlayParams& params, Reporter rep) {
    return play_impl(m_state, clip, params, /*one_shot=*/false, rep);
}

AudioVoice AudioEngine::play_one_shot(AudioClipId clip, const AudioPlayParams& params, Reporter rep) {
    return play_impl(m_state, clip, params, /*one_shot=*/true, rep);
}

AudioVoice AudioEngine::play_cue(AudioCue& cue, const vec3* world_pos, Reporter rep) {
    if (!valid()) {
        rep.report(ErrorAudio::NotInitialized, "AudioEngine::play_cue: engine not initialized");
        return {};
    }
    if (cue.clips.empty()) {
        rep.report(ErrorAudio::InvalidArgument, "AudioEngine::play_cue: cue has no clips");
        return {};
    }

    AudioClipId chosen = kInvalidAudioClipId;
    AudioPlayParams params {};
    {
        std::lock_guard lock(m_state->mutex);
        if (cue.min_interval_sec > 0.0f &&
            (m_state->elapsed_sec - cue.last_play_time) < static_cast<f64>(cue.min_interval_sec)) {
            return {};
        }
        usize idx = 0;
        if (cue.clips.size() > 1) {
            idx = static_cast<usize>(m_state->next_rand_u64_locked() % cue.clips.size());
            if (cue.avoid_repeat && idx == cue.last_index) {
                idx = (idx + 1u) % cue.clips.size();
            }
        }
        cue.last_index     = idx;
        cue.last_play_time = m_state->elapsed_sec;
        chosen             = cue.clips[idx];

        params.bus      = cue.bus;
        params.volume   = m_state->rand_range_locked(cue.volume_range.x, cue.volume_range.y);
        params.pitch    = m_state->rand_range_locked(cue.pitch_range.x, cue.pitch_range.y);
        params.spatial  = cue.spatial || (world_pos != nullptr);
        params.priority = cue.priority;
        if (world_pos) {
            params.position = *world_pos;
        }
    }
    return play_one_shot(chosen, params, rep);
}

AudioVoice AudioEngine::play_music(AudioClipId clip, f32 fade_in_sec, f32 volume, bool loop, Reporter rep) {
    return crossfade_music(clip, fade_in_sec, volume, loop, rep);
}

AudioVoice AudioEngine::crossfade_music(AudioClipId next_clip, f32 fade_sec, f32 volume, bool loop, Reporter rep) {
    if (!valid()) {
        rep.report(ErrorAudio::NotInitialized, "AudioEngine::crossfade_music: engine not initialized");
        return {};
    }
    AudioVoiceId old_music = kInvalidAudioVoiceId;
    {
        std::lock_guard lock(m_state->mutex);
        old_music = m_state->current_music_voice;
    }
    if (old_music != kInvalidAudioVoiceId) {
        AudioVoice(m_state, old_music).stop_with_fade(fade_sec);
    }

    AudioPlayParams p {};
    p.bus         = kMusicBusId;
    p.volume      = volume;
    p.loop        = loop;
    p.spatial     = false;
    p.priority    = 1000;
    p.fade_in_sec = fade_sec;

    AudioVoice next = play(next_clip, p, rep);
    if (next.valid()) {
        std::lock_guard lock(m_state->mutex);
        m_state->current_music_voice = next.id();
    }
    return next;
}

void AudioEngine::stop_music(f32 fade_out_sec) noexcept {
    if (!valid()) return;
    AudioVoiceId cur = kInvalidAudioVoiceId;
    {
        std::lock_guard lock(m_state->mutex);
        cur = m_state->current_music_voice;
        m_state->current_music_voice = kInvalidAudioVoiceId;
    }
    if (cur != kInvalidAudioVoiceId) {
        AudioVoice(m_state, cur).stop_with_fade(fade_out_sec);
    }
}

void AudioEngine::stop_all() noexcept {
    if (!valid()) return;
    std::lock_guard lock(m_state->mutex);
    for (auto& v : m_state->voices) {
        if (v) v->uninit();
    }
    m_state->voices.clear();
    m_state->current_music_voice = kInvalidAudioVoiceId;
}

void AudioEngine::set_listener_transform(
    u32 listener_index,
    vec3 position,
    vec3 forward,
    vec3 up,
    vec3 velocity
) noexcept {
    if (!valid()) return;
    std::lock_guard lock(m_state->mutex);
    if (listener_index >= m_state->config.listener_count) return;
    ma_engine_listener_set_position(&m_state->engine, listener_index, position.x, position.y, position.z);
    ma_engine_listener_set_direction(&m_state->engine, listener_index, forward.x, forward.y, forward.z);
    ma_engine_listener_set_world_up(&m_state->engine, listener_index, up.x, up.y, up.z);
    ma_engine_listener_set_velocity(&m_state->engine, listener_index, velocity.x, velocity.y, velocity.z);
}

void AudioEngine::update(f32 dt) noexcept {
    if (!valid()) return;
    const f32 safe_dt = std::clamp(dt, 0.0f, 0.5f);
    std::lock_guard lock(m_state->mutex);
    m_state->elapsed_sec += static_cast<f64>(safe_dt);

    // 1. 推进所有总线 Fade 包络
    for (auto& [bid, b] : m_state->buses) {
        if (!b || !b->fading) continue;
        b->fade_elapsed += safe_dt;
        const f32 t = std::clamp(b->fade_elapsed / std::max(b->fade_duration, 1e-4f), 0.0f, 1.0f);
        b->volume = b->fade_start + (b->fade_target - b->fade_start) * t;
        b->apply_gain();
        if (t >= 1.0f) {
            b->fading = false;
        }
    }

    // 2. 推进所有声道 Fade 包络，处理淡出停止
    for (auto& v : m_state->voices) {
        if (!v || !v->sound_inited || !v->fading) continue;
        v->fade_elapsed += safe_dt;
        const f32 t = std::clamp(v->fade_elapsed / std::max(v->fade_duration, 1e-4f), 0.0f, 1.0f);
        v->volume = v->fade_start + (v->fade_target - v->fade_start) * t;
        ma_sound_set_volume(&v->sound, v->volume);
        if (t >= 1.0f) {
            v->fading = false;
            if (v->stop_after_fade) {
                v->stop_after_fade = false;
                v->looping = false;
                (void)ma_sound_stop(&v->sound);
                v->one_shot = true; // 标记为可回收
            }
        }
    }

    // 3. 回收已结束的 One-Shot 与已完成淡出的声道
    std::erase_if(m_state->voices, [&](std::unique_ptr<internal::AudioVoiceSlot>& v) {
        if (!v || !v->sound_inited) return true;
        if (v->one_shot && !v->paused && !v->looping &&
            (ma_sound_at_end(&v->sound) || !ma_sound_is_playing(&v->sound))) {
            if (m_state->current_music_voice == v->id) {
                m_state->current_music_voice = kInvalidAudioVoiceId;
            }
            v->uninit();
            return true;
        }
        return false;
    });
}

bool AudioEngine::render_frames(std::span<f32> interleaved_out, Reporter rep) {
    if (!valid()) {
        rep.report(ErrorAudio::NotInitialized, "AudioEngine::render_frames: engine not initialized");
        return false;
    }
    if (!m_state->config.headless) {
        rep.report(ErrorAudio::NotSupported, "AudioEngine::render_frames is only supported in headless mode");
        return false;
    }
    std::lock_guard lock(m_state->mutex);
    const u32 ch = ma_engine_get_channels(&m_state->engine);
    if (ch == 0 || (interleaved_out.size() % ch) != 0) {
        rep.report(ErrorAudio::InvalidArgument, "AudioEngine::render_frames: buffer size must be a multiple of channels");
        return false;
    }
    const ma_uint64 frames = interleaved_out.size() / ch;
    if (frames == 0) return true;
    const ma_result r = ma_engine_read_pcm_frames(&m_state->engine, interleaved_out.data(), frames, nullptr);
    if (r != MA_SUCCESS) {
        rep.report(ErrorAudio::IoFailed, "AudioEngine::render_frames: ma_engine_read_pcm_frames failed ({})", static_cast<int>(r));
        return false;
    }
    return true;
}

AudioStats AudioEngine::stats() const noexcept {
    AudioStats out {};
    if (!valid()) return out;
    std::lock_guard lock(m_state->mutex);
    out.active_voices = static_cast<u32>(m_state->voices.size());
    out.max_voices    = m_state->config.max_voices;
    out.loaded_clips  = static_cast<u32>(m_state->clips.size());
    out.bus_count     = static_cast<u32>(m_state->buses.size());
    out.total_played  = m_state->total_played;
    out.total_stolen  = m_state->total_stolen;
    out.sample_rate   = ma_engine_get_sample_rate(&m_state->engine);
    out.channels      = ma_engine_get_channels(&m_state->engine);
    out.headless      = m_state->config.headless;
    return out;
}

} // namespace age0

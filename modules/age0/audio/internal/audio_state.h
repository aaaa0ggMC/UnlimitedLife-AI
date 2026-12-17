#pragma once

#include <age0/audio/bus.h>
#include <age0/audio/cue.h>
#include <age0/audio/engine.h>
#include <age0/audio/error.h>
#include <age0/audio/types.h>
#include <age0/audio/voice.h>

#include <alib0/io.h>
#include <alib0/internal/handle_pool.h>
#include <alib0/storage/hash_map.h>
#include <alib0/storage/string_hash.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#include <miniaudio.h>
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace age0::internal {

    /// 轻量无堆分配 Schroeder/Freeverb 混响节点（4 并联 Comb + 2 串联 Allpass，立体声去相关）
    struct SchroederReverbNode {
        ma_node_base base {};
        bool         initialized { false };
        u32          channels    { 2 };
        u32          sample_rate { age0_audio_default_sample_rate };

        std::atomic<f32> room_size { 0.55f };
        std::atomic<f32> damping   { 0.45f };
        std::atomic<f32> wet       { 0.25f };

        static constexpr usize kNumCombs    = 4;
        static constexpr usize kNumAllpass  = 2;
        static constexpr usize kMaxChannels = 2;

        struct CombFilter {
            std::vector<f32> buf {};
            usize            pos { 0 };
            f32              filter_store { 0.0f };
        };
        struct AllpassFilter {
            std::vector<f32> buf {};
            usize            pos { 0 };
        };

        std::array<std::array<CombFilter, kNumCombs>, kMaxChannels>       combs {};
        std::array<std::array<AllpassFilter, kNumAllpass>, kMaxChannels>  allpasses {};

        bool init(ma_node_graph* graph, u32 ch, u32 sr, f32 room, f32 damp, f32 wet_mix);
        void uninit() noexcept;
        void set_params(f32 room, f32 damp, f32 wet_mix) noexcept;
    };

    /// 音频剪辑内部记录（支持共享预解码 PCM 或直接持有 alib0::IOContext 按需解码）
    struct AudioClipRecord {
        AudioClipId     id { kInvalidAudioClipId };
        std::string     name {};
        AudioClipInfo   info {};

        // Predecode 模式：共享交错 f32 PCM（64 路并发零拷贝、零解码开销）
        std::vector<f32> pcm_samples {};

        // OnDemand 模式：直接持有用户传入的 alib0::IOContext
        // - Mmap / Memory 时 mapped_span() 非空，零拷贝无锁并发解码；
        // - 其他后端时通过显式偏移 read(buf, offset) + io_mutex 并发解码。
        alib0::IOContext   io {};
        std::mutex         io_mutex {};
        u64                io_byte_size { 0 };
        bool               uses_io { false };
    };

    /// 单路按需 IO 解码器的独立游标上下文（挂在 AudioVoiceSlot 内）
    struct IoDecoderCursor {
        std::shared_ptr<AudioClipRecord> clip {};
        u64                              offset { 0 };
        std::vector<std::byte>           page {};
        u64                              page_start { 0 };
        usize                            page_size { 0 };
    };

    /// 混音总线节点（ma_sound_group + 可选串联 DSP 效果链）
    struct AudioBusNode {
        AudioBusId  id        { kInvalidAudioBusId };
        AudioBusId  parent_id { kInvalidAudioBusId };
        std::string name      {};

        ma_sound_group group {};
        bool           group_inited { false };

        // 可选 DSP 节点（动态按需创建并串接在 group -> parent 之间）
        ma_lpf_node         lpf {};
        bool                lpf_enabled { false };
        ma_hpf_node         hpf {};
        bool                hpf_enabled { false };
        ma_delay_node       delay {};
        bool                delay_enabled { false };
        SchroederReverbNode reverb {};
        bool                reverb_enabled { false };

        f32  volume        { 1.0f };
        f32  pitch         { 1.0f };
        bool muted         { false };
        bool paused        { false };
        bool fading        { false };
        f32  fade_start    { 1.0f };
        f32  fade_target   { 1.0f };
        f32  fade_duration { 0.0f };
        f32  fade_elapsed  { 0.0f };

        void apply_gain() noexcept;
        void uninit_all() noexcept;
    };

    /// 单路活跃声道槽位（持有 clip shared_ptr 防止播中卸载悬空）
    struct AudioVoiceSlot {
        std::shared_ptr<AudioClipRecord> clip {};
        AudioBusId                       bus_id { kSfxBusId };
        bool                             one_shot { false };
        bool                             stop_after_fade { false };
        bool                             paused { false };
        bool                             looping { false };
        bool                             spatial { false };
        i32                              priority { 0 };
        u64                              start_order { 0 };

        f32  volume        { 1.0f };
        f32  pitch         { 1.0f };
        f32  pan           { 0.0f };
        bool fading        { false };
        f32  fade_start    { 1.0f };
        f32  fade_target   { 1.0f };
        f32  fade_duration { 0.0f };
        f32  fade_elapsed  { 0.0f };

        bool                uses_decoder { false };
        ma_audio_buffer_ref pcm_ref {};
        bool                pcm_ref_inited { false };
        IoDecoderCursor     io_cursor {};
        ma_decoder          decoder {};
        bool                decoder_inited { false };

        ma_sound            sound {};
        bool                sound_inited { false };

        ~AudioVoiceSlot() noexcept { uninit(); }
        void uninit() noexcept;
    };

    struct AudioEngineState {
        AudioEngineCreateInfo config {};
        ma_engine             engine {};
        bool                  engine_inited { false };

        mutable std::mutex mutex {};

        AudioClipId  next_clip_id  { 1 };
        AudioBusId   next_bus_id   { 10 };
        u64          next_order    { 1 };

        alib0::HashMap<AudioClipId, std::shared_ptr<AudioClipRecord>> clips {};
        alib0::HashMap<
            std::string,
            AudioClipId,
            alib0::TransparentStringHash,
            alib0::TransparentStringEqual
        > clip_by_name {};

        alib0::HashMap<AudioBusId, std::unique_ptr<AudioBusNode>> buses {};
        alib0::HashMap<
            std::string,
            AudioBusId,
            alib0::TransparentStringHash,
            alib0::TransparentStringEqual
        > bus_by_name {};

        alib0::internal::HandlePool<std::unique_ptr<AudioVoiceSlot>> voices {};
        AudioVoiceId current_music_voice { kInvalidAudioVoiceId };

        f64 elapsed_sec  { 0.0 };
        u64 rng_state    { 0x9E3779B97F4A7C15ULL };
        u64 total_played { 0 };
        u64 total_stolen { 0 };

        AudioEngineState() = default;
        AudioEngineState(const AudioEngineState&) = delete;
        AudioEngineState& operator=(const AudioEngineState&) = delete;

        ~AudioEngineState() noexcept { shutdown(); }

        void shutdown() noexcept;

        // 内部辅助（调用方需已持有 mutex）
        AudioBusNode* find_bus_locked(AudioBusId id) noexcept;
        AudioVoiceSlot* find_voice_locked(AudioVoiceId id) noexcept;
        ma_node* resolve_bus_parent_input_locked(const AudioBusNode& bus) noexcept;
        void rewire_bus_chain_locked(AudioBusNode& bus) noexcept;
        void release_voice_locked(AudioVoiceId id) noexcept;
        void reclaim_finished_voices_locked(bool include_stopped) noexcept;
        bool ensure_voice_capacity_locked(i32 incoming_priority) noexcept;
        u64  next_rand_u64_locked() noexcept;
        f32  rand_range_locked(f32 lo, f32 hi) noexcept;
    };

    /// 将程序化波形规格渲染为交错 f32 PCM
    void generate_procedural_pcm(const AudioProceduralSpec& spec, std::vector<f32>& out_pcm);

    /// 将 AudioAttenuation 映射为 miniaudio 衰减模型
    [[nodiscard]] ma_attenuation_model to_ma_attenuation(AudioAttenuation model) noexcept;

} // namespace age0::internal

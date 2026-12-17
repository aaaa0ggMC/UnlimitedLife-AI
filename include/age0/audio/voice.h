#pragma once

#include <age0/audio/types.h>

#include <memory>

namespace age0 {

    namespace internal {
        struct AudioEngineState;
    }

    /// 单路音频播放实例轻控柄（代际 ID 保护，安全跨越引擎释放与自然播完回收）
    class AudioVoice {
    public:
        AudioVoice() noexcept = default;
        AudioVoice(std::weak_ptr<internal::AudioEngineState> engine, AudioVoiceId id) noexcept
            : m_engine(std::move(engine))
            , m_id(id) {}

        [[nodiscard]] bool valid() const noexcept;
        [[nodiscard]] explicit operator bool() const noexcept { return valid(); }
        [[nodiscard]] AudioVoiceId id() const noexcept { return m_id; }

        [[nodiscard]] AudioStatus status() const noexcept;
        [[nodiscard]] inline bool is_playing() const noexcept { return status() == AudioStatus::Playing; }
        [[nodiscard]] inline bool is_paused() const noexcept { return status() == AudioStatus::Paused; }
        [[nodiscard]] inline bool is_stopped() const noexcept { return status() == AudioStatus::Stopped; }

        void play() noexcept;
        void pause() noexcept;
        void stop() noexcept;
        /// 平滑淡出后自动停止并回收声道
        void stop_with_fade(f32 fade_out_sec) noexcept;

        void set_volume(f32 linear) noexcept;
        [[nodiscard]] f32 volume() const noexcept;
        inline void set_volume_db(f32 db) noexcept { set_volume(db_to_linear(db)); }
        void fade_to(f32 target_volume, f32 duration_sec) noexcept;

        void set_pitch(f32 pitch) noexcept;
        [[nodiscard]] f32 pitch() const noexcept;

        void set_pan(f32 pan) noexcept;
        [[nodiscard]] f32 pan() const noexcept;

        void set_looping(bool loop) noexcept;
        [[nodiscard]] bool is_looping() const noexcept;

        [[nodiscard]] f64 tell_sec() const noexcept;
        [[nodiscard]] f64 duration_sec() const noexcept;
        bool seek_sec(f64 sec, Reporter rep = Reporter::silent()) noexcept;

        // ==================== 3D 空间化控制 ====================
        void set_spatial(bool enabled) noexcept;
        void set_position(vec3 pos) noexcept;
        [[nodiscard]] vec3 position() const noexcept;
        void set_velocity(vec3 vel) noexcept;
        void set_direction(vec3 dir) noexcept;
        void set_attenuation(AudioAttenuation model, f32 min_dist, f32 max_dist, f32 rolloff = 1.0f) noexcept;
        void set_cone(f32 inner_deg, f32 outer_deg, f32 outer_gain = 0.0f) noexcept;
        void set_doppler_factor(f32 factor) noexcept;

    private:
        std::weak_ptr<internal::AudioEngineState> m_engine {};
        AudioVoiceId m_id { kInvalidAudioVoiceId };
    };

} // namespace age0

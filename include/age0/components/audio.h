#pragma once

#include <age0/audio/types.h>
#include <age0/types.h>
#include <memory>
#include <utility>

namespace age0 {

    /// 3D 音频监听器 ECS 组件（通常挂在主相机或玩家实体上，自动从同一实体的 Transform::world() 同步位姿与速度）
    struct AudioListener {
        u32  listener_index { 0 };
        f32  world_scale    { 1.0f };
        bool enabled        { true };

        // 内部速度差分缓存（由 AudioEngine::sync_scene 维护）
        vec3 prev_world_pos { 0.0f };
        bool has_prev_pos   { false };

        inline void reset() noexcept {
            listener_index = 0;
            world_scale    = 1.0f;
            enabled        = true;
            prev_world_pos = vec3(0.0f);
            has_prev_pos   = false;
        }
    };

    namespace internal {
        struct AudioEngineState;

        // Copies of a component inherit settings, never ownership of a playing voice.
        struct SourceBinding {
            std::weak_ptr<AudioEngineState> engine;
            AudioVoiceId id { kInvalidAudioVoiceId };

            SourceBinding() = default;
            SourceBinding(const SourceBinding&) noexcept {}
            SourceBinding& operator=(const SourceBinding& other) noexcept {
                if (this != &other) release();
                return *this;
            }
            SourceBinding(SourceBinding&& other) noexcept = default;
            SourceBinding& operator=(SourceBinding&& other) noexcept {
                if (this != &other) {
                    release();
                    engine = std::move(other.engine);
                    id = std::exchange(other.id, kInvalidAudioVoiceId);
                }
                return *this;
            }
            ~SourceBinding() { release(); }
            void release() noexcept;
        };
    }

    /// 3D / 2D 音频发声体 ECS 组件（纯数据面，不持有底层 miniaudio 句柄，由 AudioEngine::sync_scene 驱动）
    struct AudioSource : DirtyMarker {
        enum class PendingAction : u8 {
            None         = 0,
            Play         = 1,
            Pause        = 2,
            Stop         = 3,
            StopWithFade = 4
        };

        AudioClipId      clip            { kInvalidAudioClipId };
        AudioBusId       bus             { kSfxBusId };
        f32              volume          { 1.0f };
        f32              pitch           { 1.0f };
        bool             loop            { false };
        bool             spatial         { true };
        bool             play_on_start   { false };
        i32              priority        { 0 };
        AudioAttenuation attenuation     { AudioAttenuation::Inverse };
        f32              min_distance    { 1.0f };
        f32              max_distance    { 64.0f };
        f32              rolloff         { 1.0f };
        f32              doppler_factor  { 1.0f };
        f32              cone_inner_deg  { 360.0f };
        f32              cone_outer_deg  { 360.0f };
        f32              cone_outer_gain { 0.0f };

        // 由 sync_scene 维护的运行时绑定与速度差分状态
        AudioVoiceId     active_voice     { kInvalidAudioVoiceId };
        bool             started_once     { false };
        PendingAction    pending_action   { PendingAction::None };
        f32              pending_fade_sec { 0.0f };
        vec3             prev_world_pos   { 0.0f };
        bool             has_prev_pos     { false };

        internal::SourceBinding binding {};

        inline void play() noexcept {
            pending_action = PendingAction::Play;
            dm_mark();
        }

        inline void pause() noexcept {
            pending_action = PendingAction::Pause;
            dm_mark();
        }

        inline void stop() noexcept {
            pending_action = PendingAction::Stop;
            dm_mark();
        }

        inline void stop_with_fade(f32 fade_sec) noexcept {
            pending_action   = PendingAction::StopWithFade;
            pending_fade_sec = fade_sec;
            dm_mark();
        }

        inline void reset() noexcept {
            binding.release();
            clip             = kInvalidAudioClipId;
            bus              = kSfxBusId;
            volume           = 1.0f;
            pitch            = 1.0f;
            loop             = false;
            spatial          = true;
            play_on_start    = false;
            priority         = 0;
            attenuation      = AudioAttenuation::Inverse;
            min_distance     = 1.0f;
            max_distance     = 64.0f;
            rolloff          = 1.0f;
            doppler_factor   = 1.0f;
            cone_inner_deg   = 360.0f;
            cone_outer_deg   = 360.0f;
            cone_outer_gain  = 0.0f;
            active_voice     = kInvalidAudioVoiceId;
            started_once     = false;
            pending_action   = PendingAction::None;
            pending_fade_sec = 0.0f;
            prev_world_pos   = vec3(0.0f);
            has_prev_pos     = false;
            dm_mark();
        }
    };

} // namespace age0

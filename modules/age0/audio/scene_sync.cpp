#include "internal/audio_state.h"

#include <age0/components/audio.h>
#include <age0/components/transform.h>
#include <age0/scene.h>

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace age0 {

void AudioEngine::sync_scene(Scene& scene, f32 dt) {
    if (!valid() || !scene.valid()) return;

    // 确保本帧所有本地 Transform 修改已传播至 world()，消除 1 帧空间音频延迟
    scene.update_hierarchy();

    const f32 inv_dt = (dt > 1e-5f) ? (1.0f / dt) : 0.0f;

    // 1. 同步所有启用的 AudioListener（位置、朝向 -Z、上方向 +Y、有限差分速度）
    for (auto [e, tf, listener] : scene.view<Transform, AudioListener>()) {
        if (!listener.enabled) continue;
        const mat4& w = tf.world();
        const vec3 pos = vec3(w[3].x, w[3].y, w[3].z) * listener.world_scale;
        const mat3 rot(w);
        vec3 fwd = rot * vec3(0.0f, 0.0f, -1.0f);
        vec3 up  = rot * vec3(0.0f, 1.0f,  0.0f);
        if (glm::dot(fwd, fwd) > 1e-8f) fwd = glm::normalize(fwd); else fwd = vec3(0.0f, 0.0f, -1.0f);
        if (glm::dot(up, up)   > 1e-8f) up  = glm::normalize(up);  else up  = vec3(0.0f, 1.0f,  0.0f);

        vec3 vel(0.0f);
        if (listener.has_prev_pos && inv_dt > 0.0f) {
            vel = (pos - listener.prev_world_pos) * inv_dt;
        }
        listener.prev_world_pos = pos;
        listener.has_prev_pos   = true;

        set_listener_transform(listener.listener_index, pos, fwd, up, vel);
    }

    // 2. 同步所有 AudioSource（自动启动 play_on_start、消费控制命令、同步 3D Transform/速度与属性）
    for (auto [e, tf, src] : scene.view<Transform, AudioSource>()) {
        const mat4& w = tf.world();
        const vec3 pos(w[3].x, w[3].y, w[3].z);
        const mat3 rot(w);
        vec3 fwd = rot * vec3(0.0f, 0.0f, -1.0f);
        if (glm::dot(fwd, fwd) > 1e-8f) fwd = glm::normalize(fwd); else fwd = vec3(0.0f, 0.0f, -1.0f);

        vec3 vel(0.0f);
        if (src.has_prev_pos && inv_dt > 0.0f) {
            vel = (pos - src.prev_world_pos) * inv_dt;
        }
        src.prev_world_pos = pos;
        src.has_prev_pos   = true;

        auto action = src.pending_action;
        src.pending_action = AudioSource::PendingAction::None;

        if (src.play_on_start && !src.started_once && src.clip != kInvalidAudioClipId) {
            src.started_once = true;
            if (action == AudioSource::PendingAction::None) {
                action = AudioSource::PendingAction::Play;
            }
        }

        AudioVoice voice(m_state, src.active_voice);

        if (action == AudioSource::PendingAction::Stop) {
            if (voice.valid()) voice.stop();
            src.active_voice = kInvalidAudioVoiceId;
            continue;
        }
        if (action == AudioSource::PendingAction::StopWithFade) {
            if (voice.valid()) voice.stop_with_fade(src.pending_fade_sec);
            src.active_voice = kInvalidAudioVoiceId;
            continue;
        }
        if (action == AudioSource::PendingAction::Pause) {
            if (voice.valid()) voice.pause();
            continue;
        }
        if (action == AudioSource::PendingAction::Play) {
            if (voice.valid() && voice.is_paused()) {
                voice.play();
            } else if (src.clip != kInvalidAudioClipId) {
                if (voice.valid()) voice.stop();
                AudioPlayParams p {};
                p.bus             = src.bus;
                p.volume          = src.volume;
                p.pitch           = src.pitch;
                p.loop            = src.loop;
                p.spatial         = src.spatial;
                p.priority        = src.priority;
                p.position        = pos;
                p.velocity        = vel;
                p.direction       = fwd;
                p.attenuation     = src.attenuation;
                p.min_distance    = src.min_distance;
                p.max_distance    = src.max_distance;
                p.rolloff         = src.rolloff;
                p.doppler_factor  = src.doppler_factor;
                p.cone_inner_deg  = src.cone_inner_deg;
                p.cone_outer_deg  = src.cone_outer_deg;
                p.cone_outer_gain = src.cone_outer_gain;
                voice = play(src.clip, p, Reporter::silent());
                src.active_voice = voice.id();
                src.dm_clear();
                continue;
            }
        }

        if (!voice.valid()) {
            src.active_voice = kInvalidAudioVoiceId;
            continue;
        }

        if (src.spatial) {
            voice.set_position(pos);
            voice.set_velocity(vel);
            voice.set_direction(fwd);
        }
        if (src.dm_check()) {
            voice.set_volume(src.volume);
            voice.set_pitch(src.pitch);
            voice.set_looping(src.loop);
            voice.set_spatial(src.spatial);
            if (src.spatial) {
                voice.set_attenuation(src.attenuation, src.min_distance, src.max_distance, src.rolloff);
                voice.set_cone(src.cone_inner_deg, src.cone_outer_deg, src.cone_outer_gain);
                voice.set_doppler_factor(src.doppler_factor);
            }
            src.dm_clear();
        }
    }

    // 3. 推进淡入淡出与声道回收
    update(dt);
}

u64 AudioEngine::attach_scene(Scene& scene, i32 order) {
    if (!valid() || !scene.valid()) return 0;
    std::weak_ptr<internal::AudioEngineState> weak_st = m_state;
    return scene.add_update_system(
        [weak_st](Scene& sc, f32 dt) {
            auto st = weak_st.lock();
            if (!st || !st->engine_inited) return;
            AudioEngine view {};
            view.m_state = std::move(st);
            try {
                view.sync_scene(sc, dt);
            } catch (...) {
                view.m_state.reset();
                throw;
            }
            view.m_state.reset();
        },
        order,
        "age0:audio_sync"
    );
}

} // namespace age0

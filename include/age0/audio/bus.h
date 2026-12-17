#pragma once

#include <age0/audio/types.h>

#include <memory>
#include <string_view>

namespace age0 {

    namespace internal {
        struct AudioEngineState;
    }

    /// 混音总线轻控柄（非拥有型，支持层级音量、静音、暂停、平滑 Fade 与 DSP 效果链）
    class AudioBus {
    public:
        AudioBus() noexcept = default;
        AudioBus(std::weak_ptr<internal::AudioEngineState> engine, AudioBusId id) noexcept
            : m_engine(std::move(engine))
            , m_id(id) {}

        [[nodiscard]] bool valid() const noexcept;
        [[nodiscard]] explicit operator bool() const noexcept { return valid(); }
        [[nodiscard]] AudioBusId id() const noexcept { return m_id; }
        [[nodiscard]] std::string_view name() const noexcept;
        [[nodiscard]] AudioBusId parent_id() const noexcept;

        // ==================== 基础混音控制 ====================
        void set_volume(f32 linear) noexcept;
        [[nodiscard]] f32 volume() const noexcept;

        inline void set_volume_db(f32 db) noexcept { set_volume(db_to_linear(db)); }
        [[nodiscard]] inline f32 volume_db() const noexcept { return linear_to_db(volume()); }

        /// 平滑音量渐变（由 AudioEngine::update(dt) 驱动，无 click/pop 爆音）
        void fade_to(f32 target_volume, f32 duration_sec) noexcept;

        void set_mute(bool muted) noexcept;
        [[nodiscard]] bool muted() const noexcept;

        void set_paused(bool paused) noexcept;
        [[nodiscard]] bool paused() const noexcept;

        void set_pitch(f32 pitch) noexcept;
        [[nodiscard]] f32 pitch() const noexcept;

        // ==================== 总线级 DSP 效果链 ====================
        /// 开启/更新低通滤波器（如水下闷音、隔墙遮挡效应）
        bool set_lowpass(f32 cutoff_hz, u32 order = 2, Reporter rep = Reporter::silent());
        void clear_lowpass() noexcept;

        /// 开启/更新高通滤波器（如对讲机/无线电滤波）
        bool set_highpass(f32 cutoff_hz, u32 order = 2, Reporter rep = Reporter::silent());
        void clear_highpass() noexcept;

        /// 开启/更新回声延迟效果器
        bool set_delay(f32 delay_sec, f32 decay = 0.35f, f32 wet = 0.25f, Reporter rep = Reporter::silent());
        void clear_delay() noexcept;

        /// 开启/更新轻量 Schroeder/Freeverb 空间混响效果器
        bool set_reverb(f32 room_size = 0.55f, f32 damping = 0.45f, f32 wet = 0.25f, Reporter rep = Reporter::silent());
        void clear_reverb() noexcept;

        /// 关闭该总线全部 DSP 效果
        void clear_effects() noexcept;

    private:
        std::weak_ptr<internal::AudioEngineState> m_engine {};
        AudioBusId m_id { kInvalidAudioBusId };
    };

} // namespace age0

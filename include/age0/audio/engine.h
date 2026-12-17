#pragma once

#include <age0/audio/bus.h>
#include <age0/audio/cue.h>
#include <age0/audio/types.h>
#include <age0/audio/voice.h>
#include <alib0/io.h>

#include <memory>
#include <span>
#include <string_view>

namespace age0 {

    class Scene;

    namespace internal {
        struct AudioEngineState;
    }

    /// AGE0 音频引擎总管（基于 miniaudio，完全解耦图形层，统一通过 alib0::IOContext / Entry 加载资源）
    class AudioEngine {
    public:
        AudioEngine() noexcept = default;
        ~AudioEngine();

        AudioEngine(const AudioEngine&) = delete;
        AudioEngine& operator=(const AudioEngine&) = delete;

        AudioEngine(AudioEngine&& other) noexcept;
        AudioEngine& operator=(AudioEngine&& other) noexcept;

        /// 初始化音频引擎（headless=true 时不打开声卡，可通过 render_frames() 离屏混音采样）
        bool create(const AudioEngineCreateInfo& info = {}, Reporter rep = Reporter::silent());
        void destroy() noexcept;

        [[nodiscard]] bool valid() const noexcept;
        [[nodiscard]] explicit operator bool() const noexcept { return valid(); }

        // ==================== 音频资源注册（统一经 alib0::IOContext / Entry） ====================

        /// 从已打开的 IOContext 注册音频剪辑：
        /// - Mmap / Memory 后端且按需解码时直接持有 IOContext，零拷贝无锁并发；
        /// - 非 Mmap 后端按需解码时持有 IOContext 并通过显式偏移 read/seek 并发解码；
        /// - Predecode 模式一次性解码为共享 f32 PCM 缓冲，适合高频短音效并发。
        [[nodiscard]] AudioClipId load_clip(
            std::string_view name,
            alib0::IOContext&& io,
            AudioDecodeMode decode_mode = AudioDecodeMode::Auto,
            Reporter rep = Reporter::silent(),
            NameConflictPolicy conflict = NameConflictPolicy::Error
        );

        /// 便捷重载：通过 alib0::Entry 自动打开（遵循 IOOpenOptions 后端配置，默认 Mixed/Mmap）
        [[nodiscard]] AudioClipId load_clip(
            std::string_view name,
            const alib0::Entry& entry,
            AudioDecodeMode decode_mode = AudioDecodeMode::Auto,
            const alib0::IOOpenOptions& open_opts = alib0::IOOpenOptions{},
            Reporter rep = Reporter::silent(),
            NameConflictPolicy conflict = NameConflictPolicy::Error
        );

        /// 直接注册交错 f32 PCM 样本为音频剪辑
        [[nodiscard]] AudioClipId register_pcm_clip(
            std::string_view name,
            std::span<const f32> interleaved_pcm,
            u32 sample_rate,
            u32 channels,
            Reporter rep = Reporter::silent(),
            NameConflictPolicy conflict = NameConflictPolicy::Error
        );

        /// 程序化生成波形剪辑（Sine / Square / Triangle / Sawtooth / WhiteNoise，支持扫频与包络）
        [[nodiscard]] AudioClipId create_procedural_clip(
            std::string_view name,
            const AudioProceduralSpec& spec,
            Reporter rep = Reporter::silent(),
            NameConflictPolicy conflict = NameConflictPolicy::Error
        );

        bool unload_clip(AudioClipId id) noexcept;
        [[nodiscard]] AudioClipId find_clip(std::string_view name) const noexcept;
        [[nodiscard]] AudioClipInfo clip_info(AudioClipId id) const noexcept;

        // ==================== 分层混音总线 ====================

        [[nodiscard]] AudioBus create_bus(
            std::string_view name,
            AudioBusId parent = kMasterBusId,
            Reporter rep = Reporter::silent()
        );
        [[nodiscard]] AudioBus bus(AudioBusId id) const noexcept;
        [[nodiscard]] AudioBus find_bus(std::string_view name) const noexcept;

        [[nodiscard]] inline AudioBus master_bus() const noexcept  { return bus(kMasterBusId); }
        [[nodiscard]] inline AudioBus music_bus() const noexcept   { return bus(kMusicBusId); }
        [[nodiscard]] inline AudioBus sfx_bus() const noexcept     { return bus(kSfxBusId); }
        [[nodiscard]] inline AudioBus ui_bus() const noexcept      { return bus(kUiBusId); }
        [[nodiscard]] inline AudioBus voice_bus() const noexcept   { return bus(kVoiceBusId); }
        [[nodiscard]] inline AudioBus ambient_bus() const noexcept { return bus(kAmbientBusId); }

        void set_master_volume(f32 linear) noexcept;
        [[nodiscard]] f32 master_volume() const noexcept;

        // ==================== 播放、One-Shot、Cue 与 BGM Crossfade ====================

        /// 播放指定剪辑并返回可随时操控的 AudioVoice 控柄（超并发上限时按优先级执行 Voice Stealing）
        [[nodiscard]] AudioVoice play(
            AudioClipId clip,
            const AudioPlayParams& params = {},
            Reporter rep = Reporter::silent()
        );

        /// 播放一次性音效（播完自动回收声道，适合爆炸/打击/脚步声）
        AudioVoice play_one_shot(
            AudioClipId clip,
            const AudioPlayParams& params = {},
            Reporter rep = Reporter::silent()
        );

        /// 触发音效提示组（自动随机挑变体 + 音量/音高抖动 + 冷却节流）
        AudioVoice play_cue(
            AudioCue& cue,
            const vec3* world_pos = nullptr,
            Reporter rep = Reporter::silent()
        );

        /// 播放背景音乐（自动路由至 Music 总线并平滑淡入，替换当前主 BGM）
        AudioVoice play_music(
            AudioClipId clip,
            f32 fade_in_sec = 0.5f,
            f32 volume = 1.0f,
            bool loop = true,
            Reporter rep = Reporter::silent()
        );

        /// 平滑交叉淡入淡出切换至下一首背景音乐
        AudioVoice crossfade_music(
            AudioClipId next_clip,
            f32 fade_sec = 1.5f,
            f32 volume = 1.0f,
            bool loop = true,
            Reporter rep = Reporter::silent()
        );

        void stop_music(f32 fade_out_sec = 0.5f) noexcept;
        void stop_all() noexcept;

        // ==================== 3D 监听器与帧更新 ====================

        void set_listener_transform(
            u32 listener_index,
            vec3 position,
            vec3 forward,
            vec3 up = vec3(0.0f, 1.0f, 0.0f),
            vec3 velocity = vec3(0.0f)
        ) noexcept;

        /// 推进总线/声道 Fade 包络、自动回收已结束的 One-Shot 与已完成淡出的声道
        void update(f32 dt) noexcept;

        // ==================== ECS 场景同步（仅同步 Transform + AudioListener/AudioSource） ====================

        /// 主动将 Scene 中的 AudioListener 与 AudioSource 状态及 Transform::world() 同步至音频引擎
        void sync_scene(Scene& scene, f32 dt);

        /// 层级更新后自动同步音频，order 仅在该阶段内排序
        u64 attach_scene(Scene& scene, i32 order = 100);

        // ==================== 无头离屏混音采样与运行时统计 ====================

        /// 无头模式下渲染指定帧数的交错 f32 PCM 到缓冲区（长度须为 channels 的整数倍）
        bool render_frames(std::span<f32> interleaved_out, Reporter rep = Reporter::silent());

        [[nodiscard]] AudioStats stats() const noexcept;

    private:
        void sync_world(Scene& scene, f32 dt);
        std::shared_ptr<internal::AudioEngineState> m_state {};
    };

} // namespace age0

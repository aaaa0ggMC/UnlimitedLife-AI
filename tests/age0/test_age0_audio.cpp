#include <array>
#include <barrier>
#include <thread>
#include <gtest/gtest.h>

#include <age0/age0.h>
#include <alib0/perf.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <numbers>
#include <vector>

namespace {

    // 构造标准 16-bit PCM WAV 字节流（用于无外部音频文件依赖地验证 IOContext Mmap/Memory/Std 解码）
    std::vector<std::byte> make_wav_sine_bytes(
        age0::f32 freq_hz,
        age0::f32 duration_sec,
        age0::u32 sample_rate = 48000,
        age0::u16 channels = 1,
        age0::f32 amplitude = 0.6f
    ) {
        const age0::u32 frames = static_cast<age0::u32>(duration_sec * static_cast<age0::f32>(sample_rate));
        const age0::u32 data_bytes = frames * channels * sizeof(std::int16_t);
        const age0::u32 riff_size  = 36u + data_bytes;

        std::vector<std::byte> out;
        out.reserve(44u + data_bytes);
        auto push_bytes = [&](const void* p, std::size_t n) {
            const auto* b = static_cast<const std::byte*>(p);
            out.insert(out.end(), b, b + n);
        };
        auto push_u16 = [&](std::uint16_t v) { push_bytes(&v, 2); };
        auto push_u32 = [&](std::uint32_t v) { push_bytes(&v, 4); };

        push_bytes("RIFF", 4);
        push_u32(riff_size);
        push_bytes("WAVE", 4);
        push_bytes("fmt ", 4);
        push_u32(16u);
        push_u16(1u); // PCM
        push_u16(channels);
        push_u32(sample_rate);
        push_u32(sample_rate * channels * 2u);
        push_u16(static_cast<std::uint16_t>(channels * 2u));
        push_u16(16u);
        push_bytes("data", 4);
        push_u32(data_bytes);

        for (age0::u32 i = 0; i < frames; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(sample_rate);
            const double s = std::sin(2.0 * std::numbers::pi_v<double> * freq_hz * t) * amplitude;
            const auto sample = static_cast<std::int16_t>(std::clamp(s, -1.0, 1.0) * 32767.0);
            for (age0::u16 c = 0; c < channels; ++c) {
                push_u16(static_cast<std::uint16_t>(sample));
            }
        }
        return out;
    }

    double channel_rms(const std::vector<age0::f32>& interleaved, age0::u32 channels, age0::u32 ch_idx) {
        if (interleaved.empty() || channels == 0 || ch_idx >= channels) return 0.0;
        const std::size_t frames = interleaved.size() / channels;
        double sum = 0.0;
        for (std::size_t i = 0; i < frames; ++i) {
            const double v = interleaved[i * channels + ch_idx];
            sum += v * v;
        }
        return std::sqrt(sum / static_cast<double>(frames));
    }

    struct TempAudioDir {
        std::filesystem::path dir;
        explicit TempAudioDir(const char* name) {
            dir = std::filesystem::temp_directory_path() / name;
            std::filesystem::remove_all(dir);
            std::filesystem::create_directories(dir);
        }
        ~TempAudioDir() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    };

} // namespace

TEST(Age0Audio, HeadlessProceduralAndBusHierarchy) {
    alib0::Error err;
    age0::AudioEngine audio;
    ASSERT_TRUE(audio.create({ .sample_rate = 48000, .channels = 2, .headless = true }, err))
        << err.records.size();
    EXPECT_TRUE(audio.valid());
    EXPECT_TRUE(audio.stats().headless);

    const auto tone = audio.create_procedural_clip(
        "tone_440",
        { .waveform = age0::AudioWaveform::Sine, .frequency_hz = 440.0f, .duration_sec = 0.5f, .amplitude = 0.6f },
        err
    );
    ASSERT_NE(tone, age0::kInvalidAudioClipId);
    EXPECT_EQ(audio.find_clip("tone_440"), tone);
    const auto info = audio.clip_info(tone);
    EXPECT_TRUE(info.valid);
    EXPECT_NEAR(info.duration_sec, 0.5, 0.02);

    // 自定义子总线挂在 Sfx 下
    auto weapon_bus = audio.create_bus("Weapons", age0::kSfxBusId, err);
    ASSERT_TRUE(weapon_bus.valid());
    EXPECT_EQ(weapon_bus.parent_id(), age0::kSfxBusId);

    auto v = audio.play(tone, { .bus = weapon_bus.id(), .volume = 0.8f, .loop = true }, err);
    ASSERT_TRUE(v.valid());
    EXPECT_TRUE(v.is_playing());

    std::vector<age0::f32> buf(2048 * 2, 0.0f);
    ASSERT_TRUE(audio.render_frames(buf, err));
    const double rms_on = channel_rms(buf, 2, 0);
    EXPECT_GT(rms_on, 0.15);

    // 父总线静音应静音子总线输出（先排空 miniaudio 内部防爆音平滑斜坡）
    audio.sfx_bus().set_mute(true);
    ASSERT_TRUE(audio.render_frames(buf, err));
    ASSERT_TRUE(audio.render_frames(buf, err));
    EXPECT_LT(channel_rms(buf, 2, 0), 1e-4);

    // 取消静音后恢复
    audio.sfx_bus().set_mute(false);
    ASSERT_TRUE(audio.render_frames(buf, err));
    ASSERT_TRUE(audio.render_frames(buf, err));
    EXPECT_GT(channel_rms(buf, 2, 0), 0.15);
}

TEST(Age0Audio, IOContextMmapMemoryStdOnDemandAndSeek) {
    TempAudioDir tmp("age0_audio_io_test");
    alib0::Error err;

    const auto wav_bytes = make_wav_sine_bytes(880.0f, 0.4f, 48000, 1, 0.7f);
    const auto wav_path  = tmp.dir / "test_880.wav";
    {
        auto w = alib0::Entry::disk_path(wav_path.string(), err).open(alib0::OpenMode::Write, alib0::IOBackend::Std, err);
        ASSERT_TRUE(w.is_open());
        ASSERT_TRUE(w.write_all(wav_bytes, err));
        ASSERT_TRUE(w.flush(err));
    }

    age0::AudioEngine audio;
    ASSERT_TRUE(audio.create({ .sample_rate = 48000, .channels = 2, .headless = true }, err));

    // 1. MemoryView IOContext -> Predecode
    auto c_mem = audio.load_clip(
        "wav_mem",
        alib0::IOContext::from_memory_view(wav_bytes, "mem.wav"),
        age0::AudioDecodeMode::Predecode,
        err
    );
    ASSERT_NE(c_mem, age0::kInvalidAudioClipId);
    EXPECT_EQ(audio.clip_info(c_mem).decode_mode, age0::AudioDecodeMode::Predecode);

    // 2. Mmap IOContext -> Auto (零拷贝按需解码)
    auto disk_entry = alib0::load_entry(wav_path.string(), err);
    auto c_mmap = audio.load_clip(
        "wav_mmap",
        disk_entry.open({ .mode = alib0::OpenMode::Read, .backend = alib0::IOBackend::Mmap }, err),
        age0::AudioDecodeMode::Auto,
        err
    );
    ASSERT_NE(c_mmap, age0::kInvalidAudioClipId);
    EXPECT_EQ(audio.clip_info(c_mmap).decode_mode, age0::AudioDecodeMode::OnDemand);

    // 3. Std IOContext -> OnDemand (验证按偏移读取和独立解码游标)
    auto c_std = audio.load_clip(
        "wav_std",
        disk_entry.open({ .mode = alib0::OpenMode::Read, .backend = alib0::IOBackend::Std }, err),
        age0::AudioDecodeMode::OnDemand,
        err
    );
    ASSERT_NE(c_std, age0::kInvalidAudioClipId);
    EXPECT_EQ(audio.clip_info(c_std).decode_mode, age0::AudioDecodeMode::OnDemand);

    // 并发播放 Mmap 与 Std 两路并测试 seek_sec
    auto v_mmap = audio.play(c_mmap, { .volume = 0.5f }, err);
    auto v_std  = audio.play(c_std,  { .volume = 0.5f }, err);
    ASSERT_TRUE(v_mmap.valid());
    ASSERT_TRUE(v_std.valid());
    ASSERT_TRUE(v_std.seek_sec(0.15, err));
    EXPECT_NEAR(v_std.tell_sec(), 0.15, 0.02);

    std::vector<age0::f32> buf(2048 * 2, 0.0f);
    ASSERT_TRUE(audio.render_frames(buf, err));
    EXPECT_GT(channel_rms(buf, 2, 0), 0.2);
    v_mmap.stop();
    ASSERT_TRUE(v_std.seek_sec(0.33, err)); // crosses the 32 KiB cache boundary
    ASSERT_TRUE(audio.render_frames(buf, err));
    EXPECT_GT(channel_rms(buf, 2, 0), 0.1);
    ASSERT_TRUE(v_std.seek_sec(0.01, err));
    ASSERT_TRUE(audio.render_frames(buf, err));
    EXPECT_GT(channel_rms(buf, 2, 0), 0.1);
}

TEST(Age0Audio, BusDspLowpassHighpassAndReverbTail) {
    alib0::Error err;
    age0::AudioEngine audio;
    ASSERT_TRUE(audio.create({ .sample_rate = 48000, .channels = 2, .headless = true }, err));

    const auto hi_tone = audio.create_procedural_clip(
        "hi_6khz",
        { .waveform = age0::AudioWaveform::Sine, .frequency_hz = 6000.0f, .duration_sec = 0.5f, .amplitude = 0.7f },
        err
    );
    const auto lo_tone = audio.create_procedural_clip(
        "lo_180hz",
        { .waveform = age0::AudioWaveform::Sine, .frequency_hz = 180.0f, .duration_sec = 0.5f, .amplitude = 0.7f },
        err
    );
    ASSERT_NE(hi_tone, age0::kInvalidAudioClipId);
    ASSERT_NE(lo_tone, age0::kInvalidAudioClipId);

    std::vector<age0::f32> buf(4096 * 2, 0.0f);

    // 无滤波时 6kHz 基准能量
    auto v_hi = audio.play(hi_tone, { .bus = age0::kSfxBusId, .loop = true }, err);
    ASSERT_TRUE(audio.render_frames(buf, err));
    const double hi_raw = channel_rms(buf, 2, 0);
    EXPECT_GT(hi_raw, 0.35);

    // 400Hz 低通滤波应大幅衰减 6kHz 信号
    ASSERT_TRUE(audio.sfx_bus().set_lowpass(400.0f, 4, err));
    ASSERT_TRUE(audio.render_frames(buf, err));
    ASSERT_TRUE(audio.render_frames(buf, err));
    const double hi_lpf = channel_rms(buf, 2, 0);
    EXPECT_LT(hi_lpf, hi_raw * 0.15);
    audio.sfx_bus().clear_lowpass();
    v_hi.stop();

    // 3000Hz 高通滤波应大幅衰减 180Hz 信号
    auto v_lo = audio.play(lo_tone, { .bus = age0::kSfxBusId, .loop = true }, err);
    ASSERT_TRUE(audio.render_frames(buf, err));
    const double lo_raw = channel_rms(buf, 2, 0);
    ASSERT_TRUE(audio.sfx_bus().set_highpass(3000.0f, 4, err));
    ASSERT_TRUE(audio.render_frames(buf, err));
    ASSERT_TRUE(audio.render_frames(buf, err));
    EXPECT_LT(channel_rms(buf, 2, 0), lo_raw * 0.15);
    audio.sfx_bus().clear_highpass();
    v_lo.stop();

    // 混响尾音验证：停止发声后总线仍应输出非零衰减尾音
    ASSERT_TRUE(audio.sfx_bus().set_reverb(0.8f, 0.3f, 0.6f, err));
    auto v_imp = audio.play(lo_tone, { .bus = age0::kSfxBusId }, err);
    ASSERT_TRUE(audio.render_frames(buf, err));
    v_imp.stop();
    ASSERT_TRUE(audio.render_frames(buf, err));
    EXPECT_GT(channel_rms(buf, 2, 0), 0.005);
    audio.sfx_bus().clear_effects();
}

TEST(Age0Audio, SpatialPanAttenuationAndEcsTransformSync) {
    alib0::Error err;
    age0::Context ctx;
    ASSERT_TRUE(ctx.create({ .headless = true }, err));

    age0::Scene scene;
    ASSERT_TRUE(scene.create(ctx, { .name = "AudioScene" }, err));

    age0::AudioEngine audio;
    ASSERT_TRUE(audio.create({ .sample_rate = 48000, .channels = 2, .headless = true }, err));
    const auto sys_id = audio.attach_scene(scene);
    ASSERT_NE(sys_id, 0u);

    const auto tone = audio.create_procedural_clip(
        "spatial_tone",
        { .waveform = age0::AudioWaveform::Sine, .frequency_hz = 500.0f, .duration_sec = 1.0f, .amplitude = 0.8f },
        err
    );

    // 监听器在原点朝向 -Z
    auto e_listener = scene.create_entity();
    scene.add<age0::Transform>(e_listener);
    scene.add<age0::AudioListener>(e_listener);

    // 3D 声源初始位于右侧 (+5, 0, -1)
    auto e_src = scene.create_entity();
    auto src_tf = scene.add<age0::Transform>(e_src);
    src_tf->set_position({ 5.0f, 0.0f, -1.0f });
    auto src = scene.add<age0::AudioSource>(e_src);
    src->clip          = tone;
    src->loop          = true;
    src->spatial       = true;
    src->play_on_start = true;
    src->min_distance  = 1.0f;
    src->max_distance  = 50.0f;

    scene.update(0.016f);

    std::vector<age0::f32> buf(2048 * 2, 0.0f);
    ASSERT_TRUE(audio.render_frames(buf, err)); // 排空空间化器平滑斜坡
    ASSERT_TRUE(audio.render_frames(buf, err));
    const double left_when_right  = channel_rms(buf, 2, 0);
    const double right_when_right = channel_rms(buf, 2, 1);
    EXPECT_GT(right_when_right, left_when_right * 1.4);

    // 将实体移动到左侧 (-5, 0, -1)，scene.update 自动同步 Transform
    src_tf->set_position({ -5.0f, 0.0f, -1.0f });
    scene.update(0.016f);
    ASSERT_TRUE(audio.render_frames(buf, err));
    ASSERT_TRUE(audio.render_frames(buf, err));
    const double left_when_left  = channel_rms(buf, 2, 0);
    const double right_when_left = channel_rms(buf, 2, 1);
    EXPECT_GT(left_when_left, right_when_left * 1.4);

    // 拉远距离 (-30, 0, -30) 能量应显著衰减
    src_tf->set_position({ -30.0f, 0.0f, -30.0f });
    scene.update(0.016f);
    ASSERT_TRUE(audio.render_frames(buf, err));
    ASSERT_TRUE(audio.render_frames(buf, err));
    const double far_rms = channel_rms(buf, 2, 0);
    EXPECT_LT(far_rms, left_when_left * 0.45);
}

TEST(Age0Audio, CueStealingCrossfadeAndPerfBench) {
    alib0::Error err;
    age0::AudioEngine audio;
    ASSERT_TRUE(audio.create({ .sample_rate = 48000, .channels = 2, .max_voices = 4, .headless = true }, err));

    const auto c1 = audio.create_procedural_clip("c1", { .frequency_hz = 330.0f, .duration_sec = 0.5f }, err);
    const auto c2 = audio.create_procedural_clip("c2", { .frequency_hz = 440.0f, .duration_sec = 0.5f }, err);
    const auto c3 = audio.create_procedural_clip("c3", { .frequency_hz = 550.0f, .duration_sec = 0.5f }, err);

    // 1. AudioCue 避免连续重复 + 冷却节流
    age0::AudioCue cue {};
    cue.clips            = { c1, c2, c3 };
    cue.volume_range     = { 0.8f, 1.0f };
    cue.pitch_range      = { 0.9f, 1.1f };
    cue.min_interval_sec = 0.05f;
    cue.avoid_repeat     = true;

    auto v1 = audio.play_cue(cue, nullptr, err);
    ASSERT_TRUE(v1.valid());
    const age0::usize first_idx = cue.last_index;
    // 冷却期内被节流返回无效句柄
    EXPECT_FALSE(audio.play_cue(cue, nullptr, err).valid());
    audio.update(0.06f);
    auto v2 = audio.play_cue(cue, nullptr, err);
    ASSERT_TRUE(v2.valid());
    EXPECT_NE(cue.last_index, first_idx);

    // 2. Voice Stealing（max_voices = 4）
    audio.stop_all();
    for (int i = 0; i < 6; ++i) {
        auto vx = audio.play(c1, { .loop = true, .priority = i }, err);
        ASSERT_TRUE(vx.valid());
    }
    EXPECT_LE(audio.stats().active_voices, 4u);
    EXPECT_GE(audio.stats().total_stolen, 2u);

    // 3. BGM Crossfade
    audio.stop_all();
    auto m1 = audio.play_music(c1, 0.1f, 1.0f, true, err);
    ASSERT_TRUE(m1.valid());
    audio.update(0.15f);
    EXPECT_NEAR(m1.volume(), 1.0f, 0.05f);

    auto m2 = audio.crossfade_music(c2, 0.2f, 0.8f, true, err);
    ASSERT_TRUE(m2.valid());
    audio.update(0.1f);
    EXPECT_LT(m1.volume(), 0.7f);
    EXPECT_GT(m2.volume(), 0.2f);
    audio.update(0.15f);
    EXPECT_FALSE(m1.valid()); // 旧 BGM 淡出完毕自动回收
    EXPECT_NEAR(m2.volume(), 0.8f, 0.05f);

    // 4. 性能基准测试（使用 alib0/perf.h）：64 路并发 3D 混音 512 帧
    age0::AudioEngine bench_audio;
    ASSERT_TRUE(bench_audio.create({ .sample_rate = 48000, .channels = 2, .max_voices = 64, .headless = true }, err));
    const auto bc = bench_audio.create_procedural_clip("bench_tone", { .frequency_hz = 440.0f, .duration_sec = 0.5f }, err);
    for (int i = 0; i < 64; ++i) {
        const age0::f32 angle = static_cast<age0::f32>(i) * 0.1f;
        (void)bench_audio.play(bc, {
            .volume   = 0.05f,
            .loop     = true,
            .spatial  = true,
            .position = { std::cos(angle) * 5.0f, 0.0f, std::sin(angle) * 5.0f }
        }, err);
    }
    std::vector<age0::f32> mix_buf(512 * 2, 0.0f);
    const auto r = alib0::bench("AudioEngine::render_frames (64x 3D voices, 512 frames)", 400, 5, [&]() {
        (void)bench_audio.render_frames(mix_buf);
    });
    const auto ci = r.calculate();
    std::printf("[Bench] %s: %.4f ms/block (10.67 ms budget)\n", r.m_name.c_str(), ci.global_aver);
    EXPECT_LT(ci.global_aver, 10.0); // 64 路 3D 混音 10.67ms 音频块必须在实时预算内
}

TEST(Age0Audio, ReporterExceptionCanBeCaught) {
    auto cfg = alib0::Reporter::silent().config;
    cfg.exception = alib0::Reporter::Config::Always;
    EXPECT_THROW(age0::AudioVoice{}.seek_sec(0, alib0::Reporter(cfg)), alib0::ErrorException);
}

TEST(Age0Audio, EntityOwnsLoopAndReleasesItOnRemoval) {
    age0::Context ctx;
    age0::Scene scene;
    age0::AudioEngine audio;
    ASSERT_TRUE(ctx.create({.headless = true}));
    ASSERT_TRUE(scene.create(ctx));
    ASSERT_TRUE(audio.create({.headless = true}));
    ASSERT_NE(audio.attach_scene(scene), 0u);
    auto clip = audio.create_procedural_clip("loop", {.duration_sec = 0.1f});
    ASSERT_NE(clip, age0::kInvalidAudioClipId);
    for (int mode = 0; mode < 5; ++mode) {
        auto e = scene.create_entity();
        scene.add<age0::Transform>(e);
        auto src = scene.add<age0::AudioSource>(e);
        src->clip = clip;
        src->loop = true;
        src->play();
        scene.update(0.016f);
        ASSERT_EQ(audio.stats().active_voices, 1u);
        { auto copy = *src; copy.reset(); }
        EXPECT_EQ(audio.stats().active_voices, 1u);
        src->play();
        scene.update(0.016f);
        EXPECT_EQ(audio.stats().active_voices, 1u);
        switch (mode) {
        case 0: EXPECT_TRUE(scene.remove<age0::AudioSource>(e)); break;
        case 1: EXPECT_TRUE(scene.destroy_entity(e)); break;
        case 2: scene.clear_entities(); break;
        case 3: src->stop_with_fade(0.05f); scene.update(0.1f); break;
        case 4: scene.destroy(); break;
        }
        EXPECT_EQ(audio.stats().active_voices, 0u);
    }
}

TEST(Age0Audio, ConcurrentClipReusePublishesOneId) {
    age0::AudioEngine audio;
    ASSERT_TRUE(audio.create({.headless = true}));
    auto wav = make_wav_sine_bytes(440, 0.3f);
    std::array<age0::AudioClipId, 6> ids {};
    std::barrier gate(static_cast<std::ptrdiff_t>(ids.size()));
    std::vector<std::jthread> threads;
    for (auto& id : ids) {
        threads.emplace_back([&] {
            auto io = alib0::IOContext::from_memory_view(wav, "race.wav");
            gate.arrive_and_wait();
            id = audio.load_clip("race", std::move(io), age0::AudioDecodeMode::Predecode,
                                 alib0::Reporter::silent(), age0::NameConflictPolicy::ReuseExisting);
        });
    }
    threads.clear();
    ASSERT_NE(ids.front(), age0::kInvalidAudioClipId);
    for (auto id : ids) EXPECT_EQ(id, ids.front());
    EXPECT_TRUE(audio.unload_clip(ids.front()));
    EXPECT_EQ(audio.find_clip("race"), age0::kInvalidAudioClipId);
}

TEST(Age0Audio, VoiceReusePreservesOrderAndRejectsStaleControls) {
    alib0::Error err;
    age0::AudioEngine audio;
    ASSERT_TRUE(audio.create({ .max_voices = 2, .headless = true }, err));
    const auto clip = audio.create_procedural_clip("reuse", { .duration_sec = 0.5f }, err);
    auto play = [&] { return audio.play(clip, { .loop = true }, err); };
    auto first = play();
    auto second = play();
    ASSERT_TRUE(first.valid());
    ASSERT_TRUE(second.valid());
    auto third = play();
    ASSERT_TRUE(third.valid());
    EXPECT_FALSE(first.valid());
    EXPECT_TRUE(second.valid());
    EXPECT_NE(first.id(), third.id());
    first.stop();
    EXPECT_TRUE(third.is_playing());
    auto fourth = play();
    ASSERT_TRUE(fourth.valid());
    EXPECT_FALSE(second.valid());
    EXPECT_TRUE(third.valid());
    audio.stop_all();
    auto replacement = play();
    ASSERT_TRUE(replacement.valid());
    third.set_volume(0.0f);
    fourth.stop();
    EXPECT_FALSE(third.valid());
    EXPECT_FALSE(fourth.valid());
    EXPECT_TRUE(replacement.is_playing());
    EXPECT_FLOAT_EQ(replacement.volume(), 1.0f);
    EXPECT_EQ(audio.stats().active_voices, 1u);
}

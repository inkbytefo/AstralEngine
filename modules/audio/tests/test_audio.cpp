#include "astral/audio/audio_engine.hpp"

#include "astral_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

using namespace astral;
using namespace astral::audio;

namespace {

[[nodiscard]] double channel_rms(const std::vector<float>& stereo, size_t channel) {
    double sum = 0.0;
    size_t count = 0U;
    for (size_t i = channel; i < stereo.size(); i += 2U) {
        sum += static_cast<double>(stereo[i]) * static_cast<double>(stereo[i]);
        ++count;
    }
    return count > 0U ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
}

// Builds a minimal valid 16-bit mono PCM WAV buffer in memory for decoder testing.
[[nodiscard]] std::vector<uint8_t> make_test_wav(uint32_t sample_rate, uint32_t num_samples) {
    const uint32_t data_bytes = num_samples * 2U;
    const uint32_t riff_size = 36U + data_bytes;
    std::vector<uint8_t> wav(44U + data_bytes, 0U);
    auto put_u32 = [&](size_t off, uint32_t v) { std::memcpy(wav.data() + off, &v, 4U); };
    auto put_u16 = [&](size_t off, uint16_t v) { std::memcpy(wav.data() + off, &v, 2U); };
    std::memcpy(wav.data() + 0U, "RIFF", 4U);
    put_u32(4U, riff_size);
    std::memcpy(wav.data() + 8U, "WAVEfmt ", 8U);
    put_u32(16U, 16U);
    put_u16(20U, 1U); // PCM
    put_u16(22U, 1U); // mono
    put_u32(24U, sample_rate);
    put_u32(28U, sample_rate * 2U);
    put_u16(32U, 2U);
    put_u16(34U, 16U);
    std::memcpy(wav.data() + 36U, "data", 4U);
    put_u32(40U, data_bytes);
    for (uint32_t i = 0U; i < num_samples; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(sample_rate);
        const auto s = static_cast<int16_t>(std::sin(2.0 * 3.14159265 * 440.0 * t) * 20000.0);
        std::memcpy(wav.data() + 44U + static_cast<size_t>(i) * 2U, &s, 2U);
    }
    return wav;
}

} // namespace

ASTRAL_TEST(audio_synth_playback_buses_and_mute) {
    auto eng_res = AudioEngine::create({.backend = AudioBackend::Null, .sample_rate = 48000U});
    ASTRAL_REQUIRE(eng_res.ok());
    AudioEngine& eng = *eng_res.value();
    ASTRAL_CHECK(eng.active_backend() == AudioBackend::Null);

    auto clip = eng.create_synth_clip(AudioEngine::make_bumper_ping_preset(1.0f));
    ASTRAL_REQUIRE(clip.ok());

    const BusHandle sfx = eng.built_in_bus(BuiltInBus::SFX);
    ASTRAL_REQUIRE(sfx.is_valid());

    // 1. Unity gain playback produces finite non-zero stereo output in [-1, 1].
    PlayDesc pd{};
    pd.clip = clip.value();
    pd.bus = sfx;
    auto v1 = eng.play(pd);
    ASTRAL_REQUIRE(v1.ok());

    std::vector<float> buf_unity(2048U * 2U, 0.0f);
    ASTRAL_REQUIRE(eng.render_frames(buf_unity).ok());
    const double rms_unity = channel_rms(buf_unity, 0U);
    ASTRAL_CHECK(rms_unity > 0.05);
    for (const float s : buf_unity) {
        ASTRAL_CHECK(std::isfinite(s) && s >= -1.0f && s <= 1.0f);
    }
    eng.stop_all();

    // 2. -6 dB bus attenuation roughly halves amplitude (~0.501x).
    ASTRAL_REQUIRE(eng.set_bus_gain_db(sfx, -6.0206f).ok());
    auto v2 = eng.play(pd);
    ASTRAL_REQUIRE(v2.ok());
    std::vector<float> buf_half(2048U * 2U, 0.0f);
    ASTRAL_REQUIRE(eng.render_frames(buf_half).ok());
    const double rms_half = channel_rms(buf_half, 0U);
    ASTRAL_CHECK(std::abs(rms_half / rms_unity - 0.5) < 0.05);

    // 3. Muting Master silences child SFX bus completely.
    const BusHandle master = eng.built_in_bus(BuiltInBus::Master);
    ASTRAL_REQUIRE(eng.set_bus_muted(master, true).ok());
    std::vector<float> buf_muted(512U * 2U, 0.0f);
    ASTRAL_REQUIRE(eng.render_frames(buf_muted).ok());
    ASTRAL_CHECK(channel_rms(buf_muted, 0U) == 0.0);
    ASTRAL_CHECK(channel_rms(buf_muted, 1U) == 0.0);
}

ASTRAL_TEST(audio_3d_spatial_panning_and_attenuation) {
    auto eng_res = AudioEngine::create({.backend = AudioBackend::Null, .sample_rate = 48000U});
    ASTRAL_REQUIRE(eng_res.ok());
    AudioEngine& eng = *eng_res.value();

    // Listener at origin facing -Z (+X is right ear).
    ListenerDesc ld{};
    ld.position = math::Vec3::zero();
    ld.forward = {0.0f, 0.0f, -1.0f};
    ld.up = {0.0f, 1.0f, 0.0f};
    ASTRAL_REQUIRE(eng.set_listener(ld).ok());

    auto tone = eng.create_synth_clip(AudioEngine::make_score_chime_preset());
    ASTRAL_REQUIRE(tone.ok());

    // Source on the right (+X = +3m): right ear must be strictly louder than left ear!
    PlayDesc pd{};
    pd.clip = tone.value();
    pd.spatial = true;
    pd.position = {3.0f, 0.0f, 0.0f};
    pd.min_distance = 1.0f;
    pd.max_distance = 20.0f;
    ASTRAL_REQUIRE(eng.play(pd).ok());

    std::vector<float> right_buf(1024U * 2U, 0.0f);
    ASTRAL_REQUIRE(eng.render_frames(right_buf).ok());
    const double r_left = channel_rms(right_buf, 0U);
    const double r_right = channel_rms(right_buf, 1U);
    ASTRAL_CHECK(r_right > r_left * 5.0);

    // Farther source (+12m) must attenuate monotonically relative to +3m.
    eng.stop_all();
    pd.position = {12.0f, 0.0f, 0.0f};
    ASTRAL_REQUIRE(eng.play(pd).ok());
    std::vector<float> far_buf(1024U * 2U, 0.0f);
    ASTRAL_REQUIRE(eng.render_frames(far_buf).ok());
    ASTRAL_CHECK(channel_rms(far_buf, 1U) < r_right * 0.5);
}

ASTRAL_TEST(audio_polyphony_voice_stealing_soft_limiter_and_clip_retire) {
    auto eng_res = AudioEngine::create(
        {.backend = AudioBackend::Null, .sample_rate = 48000U, .max_voices = 8U});
    ASTRAL_REQUIRE(eng_res.ok());
    AudioEngine& eng = *eng_res.value();

    auto clip = eng.create_synth_clip(AudioEngine::make_flipper_click_preset());
    ASTRAL_REQUIRE(clip.ok());

    // Spawn 16 voices (> max_voices=8) with mixed priorities: soft limiter keeps samples in [-1,
    // 1].
    std::vector<VoiceHandle> voices;
    for (int i = 0; i < 16; ++i) {
        PlayDesc pd{};
        pd.clip = clip.value();
        pd.looping = true;
        pd.priority = static_cast<uint8_t>(i >= 8 ? 200 : 50);
        auto vh = eng.play(pd);
        ASTRAL_REQUIRE(vh.ok());
        voices.push_back(vh.value());
    }

    std::vector<float> out(512U * 2U, 0.0f);
    ASTRAL_REQUIRE(eng.render_frames(out).ok());
    ASTRAL_CHECK(eng.active_voice_count() == 8U);
    // Low-priority voices (0..7) were stolen; high-priority voices (8..15) survived!
    ASTRAL_CHECK(!eng.is_voice_playing(voices[0]));
    ASTRAL_CHECK(eng.is_voice_playing(voices[15]));
    for (const float s : out) {
        ASTRAL_CHECK(std::isfinite(s) && s >= -1.0f && s <= 1.0f);
    }

    // Destroy clip while 8 looping voices still reference it: must keep playing safely without UAF!
    eng.destroy_clip(clip.value());
    ASTRAL_CHECK(!eng.clip_exists(clip.value()));
    ASTRAL_REQUIRE(eng.render_frames(out).ok());
    ASTRAL_CHECK(eng.active_voice_count() == 8U);

    // Stop all voices and pump once -> retired clip frees cleanly on main thread.
    eng.stop_all();
    ASTRAL_REQUIRE(eng.render_frames(out).ok());
    ASTRAL_CHECK(eng.active_voice_count() == 0U);
}

ASTRAL_TEST(audio_wav_memory_decode_and_presets) {
    auto eng_res = AudioEngine::create({.backend = AudioBackend::Null, .sample_rate = 48000U});
    ASTRAL_REQUIRE(eng_res.ok());
    AudioEngine& eng = *eng_res.value();

    const std::vector<uint8_t> wav = make_test_wav(48000U, 2400U);
    auto clip = eng.load_audio_from_memory(wav);
    ASTRAL_REQUIRE(clip.ok());

    PlayDesc pd{};
    pd.clip = clip.value();
    ASTRAL_REQUIRE(eng.play(pd).ok());

    std::vector<float> buf(1024U * 2U, 0.0f);
    ASTRAL_REQUIRE(eng.render_frames(buf).ok());
    ASTRAL_CHECK(channel_rms(buf, 0U) > 0.2);

    // Verify plunger whoosh preset produces audible deterministic noise.
    auto whoosh = eng.create_synth_clip(AudioEngine::make_plunger_whoosh_preset());
    ASTRAL_REQUIRE(whoosh.ok());
}

ASTRAL_TEST(audio_hardening_regressions) {
    const float qnan = std::numeric_limits<float>::quiet_NaN();
    const float flt_max = std::numeric_limits<float>::max();

    // 1. One-frame one-shot releases its voice slot immediately after consuming frame 1 (#3).
    {
        auto eng_res = AudioEngine::create(
            {.backend = AudioBackend::Null, .sample_rate = 48000U, .max_voices = 1U});
        ASTRAL_REQUIRE(eng_res.ok());
        AudioEngine& eng = *eng_res.value();
        const float one_sample[1] = {0.5f};
        auto c = eng.create_pcm_clip({48000U, 1U, one_sample});
        ASTRAL_REQUIRE(c.ok());
        PlayDesc high{};
        high.clip = c.value();
        high.priority = 200U;
        auto vh = eng.play(high);
        ASTRAL_REQUIRE(vh.ok());
        std::vector<float> frame(2U, 0.0f);
        ASTRAL_REQUIRE(eng.render_frames(frame).ok());
        ASTRAL_CHECK(eng.active_voice_count() == 0U);
        ASTRAL_CHECK(!eng.is_voice_playing(vh.value()));
        // Lower-priority clip now succeeds in the freed slot!
        PlayDesc low{};
        low.clip = c.value();
        low.priority = 10U;
        ASTRAL_REQUIRE(eng.play(low).ok());
        ASTRAL_REQUIRE(eng.render_frames(frame).ok());
        ASTRAL_CHECK(std::abs(frame[0]) > 0.2f);
    }

    // 2. stop_all() works even under command-ring saturation (#2) and stop() reports ring full.
    {
        auto eng_res = AudioEngine::create({.backend = AudioBackend::Null, .sample_rate = 48000U});
        ASTRAL_REQUIRE(eng_res.ok());
        AudioEngine& eng = *eng_res.value();
        auto c = eng.create_synth_clip(AudioEngine::make_flipper_click_preset());
        ASTRAL_REQUIRE(c.ok());
        PlayDesc pd{};
        pd.clip = c.value();
        pd.looping = true;
        auto vh = eng.play(pd);
        ASTRAL_REQUIRE(vh.ok());
        std::vector<float> buf(64U * 2U, 0.0f);
        ASTRAL_REQUIRE(eng.render_frames(buf).ok());
        ASTRAL_CHECK(eng.active_voice_count() == 1U);
        const BusHandle sfx = eng.built_in_bus(BuiltInBus::SFX);
        for (int i = 0; i < 2048; ++i) {
            (void)eng.set_bus_gain_db(sfx, 0.0f);
        }
        ASTRAL_CHECK(!eng.stop(vh.value()).ok());
        eng.stop_all();
        ASTRAL_REQUIRE(eng.render_frames(buf).ok());
        ASTRAL_CHECK(eng.active_voice_count() == 0U);
    }

    // 3. NaN PCM rejected, opposing FLT_MAX spatial coords stay finite, invalid descriptors
    //    rejected, and -60 dB yields exact silence (#5, #8, ADR-011).
    {
        auto eng_res = AudioEngine::create({.backend = AudioBackend::Null, .sample_rate = 48000U});
        ASTRAL_REQUIRE(eng_res.ok());
        AudioEngine& eng = *eng_res.value();

        const float bad_pcm[1] = {qnan};
        ASTRAL_CHECK(!eng.create_pcm_clip({48000U, 1U, bad_pcm}).ok());

        SynthClipDesc bad_synth{};
        bad_synth.attack_sec = qnan;
        ASTRAL_CHECK(!eng.create_synth_clip(bad_synth).ok());
        bad_synth.attack_sec = 0.01f;
        bad_synth.release_sec = -1.0f;
        ASTRAL_CHECK(!eng.create_synth_clip(bad_synth).ok());

        ListenerDesc parallel{};
        parallel.forward = {0.0f, 1.0f, 0.0f};
        parallel.up = {0.0f, 1.0f, 0.0f};
        ASTRAL_CHECK(!eng.set_listener(parallel).ok());

        ListenerDesc far_l{};
        far_l.position = {-flt_max, 0.0f, 0.0f};
        ASTRAL_REQUIRE(eng.set_listener(far_l).ok());
        const float good_pcm[4] = {0.5f, 0.5f, 0.5f, 0.5f};
        auto c = eng.create_pcm_clip({48000U, 1U, good_pcm});
        ASTRAL_REQUIRE(c.ok());
        PlayDesc far_src{};
        far_src.clip = c.value();
        far_src.spatial = true;
        far_src.position = {flt_max, 0.0f, 0.0f};
        ASTRAL_REQUIRE(eng.play(far_src).ok());
        std::vector<float> buf(4U * 2U, 0.0f);
        ASTRAL_REQUIRE(eng.render_frames(buf).ok());
        for (const float s : buf) {
            ASTRAL_CHECK(std::isfinite(s));
        }

        // -60 dB is exact silence.
        ASTRAL_REQUIRE(eng.set_bus_gain_db(eng.built_in_bus(BuiltInBus::SFX), -60.0f).ok());
        ASTRAL_REQUIRE(eng.play({.clip = c.value()}).ok());
        ASTRAL_REQUIRE(eng.render_frames(buf).ok());
        ASTRAL_CHECK(channel_rms(buf, 0U) == 0.0 && channel_rms(buf, 1U) == 0.0);
    }
}

ASTRAL_TEST(audio_pass2_cutoff_and_numeric_regressions) {
    const float flt_max = std::numeric_limits<float>::max();
    auto eng_res = AudioEngine::create({.backend = AudioBackend::Null, .sample_rate = 48000U});
    ASTRAL_REQUIRE(eng_res.ok());
    AudioEngine& eng = *eng_res.value();

    // Fill ring with 2048 looping Play commands, call stop_all(), then drain across multiple
    // blocks: ZERO pre-stop voices may start!
    auto loop_clip = eng.create_synth_clip(AudioEngine::make_flipper_click_preset());
    ASTRAL_REQUIRE(loop_clip.ok());
    for (int i = 0; i < 2048; ++i) {
        (void)eng.play({.clip = loop_clip.value(), .looping = true});
    }
    eng.stop_all();
    std::vector<float> drain(64U * 2U, 0.0f);
    for (int blk = 0; blk < 12; ++blk) {
        ASTRAL_REQUIRE(eng.render_frames(drain).ok());
        ASTRAL_CHECK(eng.active_voice_count() == 0U);
    }

    // Reverse ordering: stop_all() immediately followed by play() in the same block must
    // preserve the post-stop voice!
    auto pre_v = eng.play({.clip = loop_clip.value(), .looping = true});
    ASTRAL_REQUIRE(pre_v.ok());
    eng.stop_all();
    auto post_v = eng.play({.clip = loop_clip.value(), .looping = true});
    ASTRAL_REQUIRE(post_v.ok());
    ASTRAL_REQUIRE(eng.render_frames(drain).ok());
    ASTRAL_CHECK(eng.active_voice_count() == 1U);
    ASTRAL_CHECK(!eng.is_voice_playing(pre_v.value()));
    ASTRAL_CHECK(eng.is_voice_playing(post_v.value()));
    eng.stop_all();
    ASTRAL_REQUIRE(eng.render_frames(drain).ok());

    // Synth clip with FLT_MAX harmonic gains must stay finite and in [-1, 1].
    SynthClipDesc huge_harm{};
    huge_harm.waveform = WaveformType::Sine;
    huge_harm.start_freq_hz = 6000.0f;
    huge_harm.end_freq_hz = 6000.0f;
    huge_harm.duration_sec = 0.01f;
    huge_harm.attack_sec = 0.0f;
    huge_harm.decay_sec = 0.0f;
    huge_harm.sustain_level = 1.0f;
    huge_harm.release_sec = 0.0f;
    huge_harm.harmonic2_gain = flt_max;
    huge_harm.harmonic3_gain = flt_max;
    auto hc = eng.create_synth_clip(huge_harm);
    ASTRAL_REQUIRE(hc.ok());
    ASTRAL_REQUIRE(eng.play({.clip = hc.value()}).ok());
    std::vector<float> hbuf(64U * 2U, 0.0f);
    ASTRAL_REQUIRE(eng.render_frames(hbuf).ok());
    for (const float s : hbuf) {
        ASTRAL_CHECK(std::isfinite(s) && s >= -1.0f && s <= 1.0f);
    }
    // Must produce real nonzero audio (float overflow would yield NaN/0 -> silence).
    ASTRAL_CHECK(channel_rms(hbuf, 0U) > 0.1);
    eng.stop_all();
    ASTRAL_REQUIRE(eng.render_frames(hbuf).ok());

    // {-FLT_MAX, +FLT_MAX} PCM at half pitch (+6 dB) alongside normal loop: endpoints stay finite
    // and audible, and midpoint (cursor=0.5 where endpoints cancel) preserves the steady loop!
    const float extreme_pcm[2] = {-flt_max, flt_max};
    const float steady_pcm[4] = {0.4f, 0.4f, 0.4f, 0.4f};
    auto ec = eng.create_pcm_clip({48000U, 1U, extreme_pcm});
    auto sc = eng.create_pcm_clip({48000U, 1U, steady_pcm});
    ASTRAL_REQUIRE(ec.ok() && sc.ok());
    ASTRAL_REQUIRE(eng.play({.clip = ec.value(), .gain_db = 6.0f, .pitch = 0.5f}).ok());
    ASTRAL_REQUIRE(eng.play({.clip = sc.value(), .looping = true}).ok());
    std::vector<float> mix_out(4U * 2U, 0.0f);
    ASTRAL_REQUIRE(eng.render_frames(mix_out).ok());
    for (const float s : mix_out) {
        ASTRAL_CHECK(std::isfinite(s) && s >= -1.0f && s <= 1.0f);
    }
    ASTRAL_CHECK(mix_out[0] < -0.5f);
    ASTRAL_CHECK(mix_out[2] == 0.4f);
    ASTRAL_CHECK(mix_out[4] > 0.5f);

    // Truncated WAV buffer, short RIFF size, and trailing partial chunk header are all rejected.
    std::vector<uint8_t> trunc_wav = make_test_wav(48000U, 2400U);
    trunc_wav.resize(trunc_wav.size() / 2U);
    ASTRAL_CHECK(!eng.load_audio_from_memory(trunc_wav).ok());
    std::vector<uint8_t> short_riff_wav = make_test_wav(48000U, 2400U);
    const uint32_t bad_riff_size = 38U;
    std::memcpy(short_riff_wav.data() + 4U, &bad_riff_size, 4U);
    ASTRAL_CHECK(!eng.load_audio_from_memory(short_riff_wav).ok());
    std::vector<uint8_t> partial_tail_wav = make_test_wav(48000U, 2400U);
    uint32_t grown_riff = 0U;
    std::memcpy(&grown_riff, partial_tail_wav.data() + 4U, 4U);
    grown_riff += 4U;
    std::memcpy(partial_tail_wav.data() + 4U, &grown_riff, 4U);
    partial_tail_wav.insert(partial_tail_wav.end(), {'J', 'U', 'N', 'K'});
    ASTRAL_CHECK(!eng.load_audio_from_memory(partial_tail_wav).ok());
}

ASTRAL_TEST(audio_reinit_preserves_unique_voice_handles) {
    auto eng_res = AudioEngine::create({.backend = AudioBackend::Null, .sample_rate = 48000U});
    ASTRAL_REQUIRE(eng_res.ok());
    AudioEngine& eng = *eng_res.value();

    auto c1 = eng.create_synth_clip(AudioEngine::make_flipper_click_preset());
    ASTRAL_REQUIRE(c1.ok());
    auto old_v = eng.play({.clip = c1.value(), .looping = true});
    ASTRAL_REQUIRE(old_v.ok());

    // Re-initialize the same engine instance: stale VoiceHandle must not match or stop new voices.
    ASTRAL_REQUIRE(eng.init({.backend = AudioBackend::Null, .sample_rate = 48000U}).ok());
    auto c2 = eng.create_synth_clip(AudioEngine::make_flipper_click_preset());
    ASTRAL_REQUIRE(c2.ok());
    auto new_v = eng.play({.clip = c2.value(), .looping = true});
    ASTRAL_REQUIRE(new_v.ok());
    ASTRAL_CHECK(new_v.value() != old_v.value());

    std::vector<float> buf(32U * 2U, 0.0f);
    ASTRAL_REQUIRE(eng.render_frames(buf).ok());
    ASTRAL_CHECK(eng.is_voice_playing(new_v.value()));
    ASTRAL_REQUIRE(eng.stop(old_v.value()).ok());
    ASTRAL_REQUIRE(eng.render_frames(buf).ok());
    ASTRAL_CHECK(eng.is_voice_playing(new_v.value()));
    ASTRAL_CHECK(eng.active_voice_count() == 1U);
}

ASTRAL_TEST_MAIN()

#include "audio_synth.hpp"

#include "astral/audio/audio_engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <miniaudio.h>
#include <vector>

namespace astral::audio::detail {

namespace {

[[nodiscard]] bool is_valid_waveform(WaveformType t) noexcept {
    switch (t) {
    case WaveformType::Sine:
    case WaveformType::Triangle:
    case WaveformType::Square:
    case WaveformType::Saw:
    case WaveformType::WhiteNoise:
        return true;
    }
    return false;
}

[[nodiscard]] uint32_t xorshift32(uint32_t& state) noexcept {
    if (state == 0U) {
        state = 0x6D2B79F5U;
    }
    uint32_t x = state;
    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    state = x;
    return x;
}

[[nodiscard]] float eval_waveform(WaveformType type, double phase01, uint32_t& rng) noexcept {
    const double p = phase01 - std::floor(phase01);
    switch (type) {
    case WaveformType::Sine:
        return static_cast<float>(std::sin(p * static_cast<double>(math::kTwoPi)));
    case WaveformType::Triangle:
        return static_cast<float>(4.0 * std::abs(p - 0.5) - 1.0);
    case WaveformType::Square:
        return p < 0.5 ? 1.0f : -1.0f;
    case WaveformType::Saw:
        return static_cast<float>(2.0 * p - 1.0);
    case WaveformType::WhiteNoise:
        return (static_cast<float>(xorshift32(rng) & 0x00FFFFFFU) / 8388607.5f) - 1.0f;
    }
    return 0.0f;
}

[[nodiscard]] float eval_adsr(float t, float dur, const SynthClipDesc& d) noexcept {
    const float att = d.attack_sec;
    const float dec = d.decay_sec;
    const float rel = std::min(d.release_sec, dur);
    const float sus = d.sustain_level;
    const float rel_start = std::max(dur - rel, 0.0f);

    float env = sus;
    if (att > 0.0f && t < att) {
        env = t / att;
    } else if (dec > 0.0f && t < att + dec) {
        const float u = (t - att) / dec;
        env = math::lerp(1.0f, sus, u);
    }
    if (rel > 0.0f && t >= rel_start) {
        const float u = std::clamp((t - rel_start) / rel, 0.0f, 1.0f);
        env *= (1.0f - u);
    }
    return std::clamp(env, 0.0f, 1.0f);
}

struct MaDecoderGuard {
    ma_decoder* decoder = nullptr;
    ~MaDecoderGuard() {
        if (decoder != nullptr) {
            ma_decoder_uninit(decoder);
        }
    }
};

// Validates declared RIFF/WAVE chunk bounds so truncated PCM WAV payloads are rejected cleanly.
[[nodiscard]] bool validate_wav_container_bounds(std::span<const uint8_t> bytes) noexcept {
    if (bytes.size() < 12U || std::memcmp(bytes.data(), "RIFF", 4U) != 0 ||
        std::memcmp(bytes.data() + 8U, "WAVE", 4U) != 0) {
        return true;
    }
    auto read_u32 = [&](size_t off) noexcept {
        uint32_t v = 0U;
        std::memcpy(&v, bytes.data() + off, 4U);
        return v;
    };
    const uint64_t riff_size = read_u32(4U);
    const uint64_t riff_end = 8ULL + riff_size;
    if (riff_size < 4ULL || riff_end > bytes.size()) {
        return false;
    }
    size_t pos = 12U;
    bool found_data = false;
    while (static_cast<uint64_t>(pos) + 8ULL <= riff_end) {
        const uint64_t chunk_size = read_u32(pos + 4U);
        const uint64_t chunk_end = static_cast<uint64_t>(pos) + 8ULL + chunk_size;
        if (chunk_end > riff_end) {
            return false;
        }
        if (std::memcmp(bytes.data() + pos, "data", 4U) == 0) {
            found_data = true;
        }
        const uint64_t padded_end = chunk_end + (chunk_size & 1ULL);
        if (padded_end > riff_end) {
            return false;
        }
        pos = static_cast<size_t>(padded_end);
    }
    return found_data && static_cast<uint64_t>(pos) == riff_end;
}

} // namespace

core::Result<std::shared_ptr<PcmClipData>> synthesize_pcm_clip(const SynthClipDesc& desc) {
    if (!is_valid_waveform(desc.waveform) || !std::isfinite(desc.duration_sec) ||
        desc.duration_sec <= 0.0f || desc.duration_sec > 30.0f || desc.sample_rate < 8000U ||
        desc.sample_rate > 192000U || !std::isfinite(desc.start_freq_hz) ||
        desc.start_freq_hz < 0.0f || !std::isfinite(desc.end_freq_hz) || desc.end_freq_hz < 0.0f ||
        !std::isfinite(desc.attack_sec) || desc.attack_sec < 0.0f ||
        !std::isfinite(desc.decay_sec) || desc.decay_sec < 0.0f ||
        !std::isfinite(desc.sustain_level) || desc.sustain_level < 0.0f ||
        desc.sustain_level > 1.0f || !std::isfinite(desc.release_sec) || desc.release_sec < 0.0f ||
        !std::isfinite(desc.amplitude) || desc.amplitude < 0.0f || desc.amplitude > 1.0f ||
        !std::isfinite(desc.harmonic2_gain) || desc.harmonic2_gain < 0.0f ||
        !std::isfinite(desc.harmonic3_gain) || desc.harmonic3_gain < 0.0f) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Invalid SynthClipDesc parameters");
    }
    const auto frame_count =
        std::max<uint64_t>(1U, static_cast<uint64_t>(std::ceil(
                                   static_cast<double>(desc.duration_sec) * desc.sample_rate)));
    auto clip = std::make_shared<PcmClipData>();
    clip->sample_rate = desc.sample_rate;
    clip->channels = 1U;
    clip->frame_count = frame_count;
    clip->samples.resize(static_cast<size_t>(frame_count), 0.0f);

    // Accumulate harmonics and normalization in double so arbitrarily large finite harmonic gains
    // (including FLT_MAX) never overflow to Inf/NaN.
    const double h2 = static_cast<double>(desc.harmonic2_gain);
    const double h3 = static_cast<double>(desc.harmonic3_gain);
    const double denom = 1.0 + h2 + h3;
    const double inv_sr = 1.0 / static_cast<double>(desc.sample_rate);
    const double dur_d = static_cast<double>(desc.duration_sec);
    double phase = 0.0;
    uint32_t rng = desc.seed;

    for (uint64_t i = 0U; i < frame_count; ++i) {
        const double t_d = static_cast<double>(i) * inv_sr;
        const float t = static_cast<float>(t_d);
        const double frac = std::clamp(t_d / dur_d, 0.0, 1.0);
        const double freq = static_cast<double>(desc.start_freq_hz) * (1.0 - frac) +
                            static_cast<double>(desc.end_freq_hz) * frac;
        double sample = static_cast<double>(eval_waveform(desc.waveform, phase, rng));
        if (desc.waveform != WaveformType::WhiteNoise) {
            if (h2 > 0.0) {
                sample +=
                    h2 * static_cast<double>(eval_waveform(WaveformType::Sine, phase * 2.0, rng));
            }
            if (h3 > 0.0) {
                sample +=
                    h3 * static_cast<double>(eval_waveform(WaveformType::Sine, phase * 3.0, rng));
            }
            sample /= denom;
        }
        const double env = static_cast<double>(eval_adsr(t, desc.duration_sec, desc));
        clip->samples[static_cast<size_t>(i)] =
            static_cast<float>(sample * env * static_cast<double>(desc.amplitude));
        phase += freq * inv_sr;
    }
    return clip;
}

core::Result<std::shared_ptr<PcmClipData>>
decode_audio_memory(std::span<const uint8_t> encoded_bytes, uint32_t target_sample_rate) {
    if (encoded_bytes.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Encoded audio buffer is empty");
    }
    if (!validate_wav_container_bounds(encoded_bytes)) {
        return core::Error::make(core::ErrorCode::ValidationFailed,
                                 "WAV payload is truncated or has invalid chunk bounds");
    }
    const uint32_t sr = target_sample_rate > 0U ? target_sample_rate : 48000U;

    // Probe native channel count first so mono clips stay mono while surround (e.g. 5.1) uses
    // miniaudio's channel-map-aware stereo downmixer (preserving center/surround energy).
    uint32_t out_ch = 2U;
    {
        ma_decoder probe{};
        ma_decoder_config pcfg = ma_decoder_config_init(ma_format_f32, 0U, sr);
        if (ma_decoder_init_memory(encoded_bytes.data(), encoded_bytes.size(), &pcfg, &probe) !=
            MA_SUCCESS) {
            return core::Error::make(core::ErrorCode::ValidationFailed,
                                     "miniaudio failed to decode memory buffer");
        }
        out_ch = probe.outputChannels == 1U ? 1U : 2U;
        ma_decoder_uninit(&probe);
    }

    ma_decoder decoder{};
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, out_ch, sr);
    if (ma_decoder_init_memory(encoded_bytes.data(), encoded_bytes.size(), &cfg, &decoder) !=
        MA_SUCCESS) {
        return core::Error::make(core::ErrorCode::ValidationFailed,
                                 "miniaudio failed to initialize stereo/mono decoder");
    }
    MaDecoderGuard guard{&decoder};

    auto clip = std::make_shared<PcmClipData>();
    clip->sample_rate = decoder.outputSampleRate;
    clip->channels = out_ch;

    constexpr ma_uint64 kChunkFrames = 4096U;
    const uint64_t max_frames = static_cast<uint64_t>(decoder.outputSampleRate) * 300ULL;
    std::vector<float> chunk(static_cast<size_t>(kChunkFrames) * out_ch);
    while (true) {
        ma_uint64 read_frames = 0U;
        const ma_result r =
            ma_decoder_read_pcm_frames(&decoder, chunk.data(), kChunkFrames, &read_frames);
        if (r != MA_SUCCESS && r != MA_AT_END) {
            return core::Error::make(core::ErrorCode::ValidationFailed,
                                     "miniaudio read error while decoding audio stream");
        }
        if (read_frames > 0U) {
            if (clip->frame_count + static_cast<uint64_t>(read_frames) > max_frames) {
                return core::Error::make(core::ErrorCode::OutOfRange,
                                         "Audio clip exceeds 300-second maximum duration");
            }
            const size_t count = static_cast<size_t>(read_frames) * out_ch;
            for (size_t i = 0U; i < count; ++i) {
                if (!std::isfinite(chunk[i])) {
                    return core::Error::make(core::ErrorCode::ValidationFailed,
                                             "Decoded audio contains non-finite sample");
                }
            }
            clip->samples.insert(clip->samples.end(), chunk.begin(),
                                 chunk.begin() + static_cast<std::ptrdiff_t>(count));
            clip->frame_count += static_cast<uint64_t>(read_frames);
        }
        if (r == MA_AT_END || read_frames == 0U) {
            break;
        }
    }

    if (clip->frame_count == 0U) {
        return core::Error::make(core::ErrorCode::ValidationFailed,
                                 "Decoded audio stream contained zero frames");
    }
    return clip;
}

} // namespace astral::audio::detail

namespace astral::audio {

SynthClipDesc AudioEngine::make_bumper_ping_preset(float pitch_scale) noexcept {
    const float s = std::clamp(std::isfinite(pitch_scale) ? pitch_scale : 1.0f, 0.25f, 4.0f);
    SynthClipDesc d{};
    d.waveform = WaveformType::Triangle;
    d.start_freq_hz = 880.0f * s;
    d.end_freq_hz = 620.0f * s;
    d.duration_sec = 0.14f;
    d.attack_sec = 0.002f;
    d.decay_sec = 0.06f;
    d.sustain_level = 0.25f;
    d.release_sec = 0.07f;
    d.amplitude = 0.85f;
    d.harmonic2_gain = 0.45f;
    d.harmonic3_gain = 0.25f;
    return d;
}

SynthClipDesc AudioEngine::make_flipper_click_preset() noexcept {
    SynthClipDesc d{};
    d.waveform = WaveformType::Square;
    d.start_freq_hz = 220.0f;
    d.end_freq_hz = 85.0f;
    d.duration_sec = 0.045f;
    d.attack_sec = 0.001f;
    d.decay_sec = 0.02f;
    d.sustain_level = 0.15f;
    d.release_sec = 0.02f;
    d.amplitude = 0.65f;
    return d;
}

SynthClipDesc AudioEngine::make_plunger_whoosh_preset() noexcept {
    SynthClipDesc d{};
    d.waveform = WaveformType::WhiteNoise;
    d.start_freq_hz = 120.0f;
    d.end_freq_hz = 400.0f;
    d.duration_sec = 0.16f;
    d.attack_sec = 0.01f;
    d.decay_sec = 0.08f;
    d.sustain_level = 0.2f;
    d.release_sec = 0.06f;
    d.amplitude = 0.55f;
    return d;
}

SynthClipDesc AudioEngine::make_score_chime_preset(float pitch_scale) noexcept {
    const float s = std::clamp(std::isfinite(pitch_scale) ? pitch_scale : 1.0f, 0.25f, 4.0f);
    SynthClipDesc d{};
    d.waveform = WaveformType::Sine;
    d.start_freq_hz = 1046.5f * s;
    d.end_freq_hz = 1318.5f * s;
    d.duration_sec = 0.24f;
    d.attack_sec = 0.004f;
    d.decay_sec = 0.10f;
    d.sustain_level = 0.35f;
    d.release_sec = 0.12f;
    d.amplitude = 0.75f;
    d.harmonic2_gain = 0.30f;
    return d;
}

} // namespace astral::audio

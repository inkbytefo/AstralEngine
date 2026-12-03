#pragma once

#include "astral/core/handle.hpp"
#include "astral/core/math.hpp"

#include <cstdint>
#include <span>
#include <string>

namespace astral::audio {

struct ClipTag {};
struct VoiceTag {};
struct BusTag {};

using ClipHandle = core::Handle<ClipTag>;
using VoiceHandle = core::Handle<VoiceTag>;
using BusHandle = core::Handle<BusTag>;

inline constexpr uint32_t kMaxAudioBuses = 32U;
inline constexpr uint32_t kMaxAudioVoices = 256U;
inline constexpr float kSilenceDb = -60.0f;

enum class AudioBackend : uint8_t {
    Auto = 0, // Native OS audio (WASAPI/Pulse/CoreAudio) with automatic Null fallback
    Null = 1, // Headless deterministic offline mixer for CI & unit tests
};

enum class BuiltInBus : uint8_t {
    Master = 0,
    SFX = 1,
    Music = 2,
    UI = 3,
    Ambience = 4,
};

enum class WaveformType : uint8_t {
    Sine = 0,
    Triangle = 1,
    Square = 2,
    Saw = 3,
    WhiteNoise = 4,
};

struct PcmClipDesc {
    uint32_t sample_rate = 48000U;
    uint32_t channels = 1U; // 1 (mono) or 2 (interleaved stereo)
    std::span<const float> samples;
};

struct SynthClipDesc {
    WaveformType waveform = WaveformType::Sine;
    float start_freq_hz = 440.0f;
    float end_freq_hz = 440.0f;
    float duration_sec = 0.2f;
    float attack_sec = 0.005f;
    float decay_sec = 0.08f;
    float sustain_level = 0.4f;
    float release_sec = 0.05f;
    float amplitude = 0.7f;
    float harmonic2_gain = 0.0f; // Optional 2x overtone (bright bells / bumpers)
    float harmonic3_gain = 0.0f; // Optional 3x overtone (metallic chimes)
    uint32_t sample_rate = 48000U;
    uint32_t seed = 0x5EED1234U;
};

struct PlayDesc {
    ClipHandle clip{};
    BusHandle bus{}; // Invalid => defaults to BuiltInBus::SFX
    float gain_db = 0.0f;
    float pitch = 1.0f;
    float pitch_jitter = 0.0f;
    float gain_jitter_db = 0.0f;
    bool looping = false;
    bool spatial = false;
    math::Vec3 position = math::Vec3::zero();
    float min_distance = 1.0f;
    float max_distance = 25.0f;
    uint8_t priority = 128U; // Higher value resists voice stealing
};

struct ListenerDesc {
    math::Vec3 position = math::Vec3::zero();
    math::Vec3 forward{0.0f, 0.0f, -1.0f};
    math::Vec3 up{0.0f, 1.0f, 0.0f};
    math::Vec3 velocity = math::Vec3::zero();
};

struct AudioEngineDesc {
    AudioBackend backend = AudioBackend::Auto;
    uint32_t sample_rate = 48000U;
    uint32_t max_voices = 64U; // [1, 256]
    uint32_t seed = 0xA574A100U;
};

} // namespace astral::audio

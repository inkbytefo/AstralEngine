#pragma once

#include "astral/audio/types.hpp"
#include "astral/core/result.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace astral::audio {

// Low-latency 3D audio engine with hierarchical dB buses, lock-free real-time mixer,
// procedural synth clip builder, and deterministic Null/offline backend (Layer 1, ADR-011).
// Zero third-party audio types exposed in public headers; zero global singletons.
class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;
    AudioEngine(AudioEngine&&) noexcept;
    AudioEngine& operator=(AudioEngine&&) noexcept;

    [[nodiscard]] static core::Result<std::unique_ptr<AudioEngine>>
    create(const AudioEngineDesc& desc = {});

    [[nodiscard]] core::Result<void> init(const AudioEngineDesc& desc = {});
    void shutdown() noexcept;
    [[nodiscard]] bool is_initialized() const noexcept;
    [[nodiscard]] AudioBackend active_backend() const noexcept;
    [[nodiscard]] uint32_t sample_rate() const noexcept;
    [[nodiscard]] uint32_t active_voice_count() const noexcept;

    // Hierarchical volume buses (Master -> SFX / Music / UI / Ambience + custom buses)
    [[nodiscard]] BusHandle built_in_bus(BuiltInBus bus) const noexcept;
    [[nodiscard]] core::Result<BusHandle> create_bus(std::string_view name, BusHandle parent = {});
    [[nodiscard]] core::Result<void> set_bus_gain_db(BusHandle bus, float gain_db);
    [[nodiscard]] core::Result<float> get_bus_gain_db(BusHandle bus) const;
    [[nodiscard]] core::Result<void> set_bus_muted(BusHandle bus, bool muted);
    [[nodiscard]] core::Result<bool> is_bus_muted(BusHandle bus) const;

    // Clips (PCM, procedural synth, WAV/FLAC/MP3 decoded from memory)
    [[nodiscard]] core::Result<ClipHandle> create_pcm_clip(const PcmClipDesc& desc);
    [[nodiscard]] core::Result<ClipHandle> create_synth_clip(const SynthClipDesc& desc);
    [[nodiscard]] core::Result<ClipHandle>
    load_audio_from_memory(std::span<const uint8_t> encoded_bytes);
    void destroy_clip(ClipHandle clip);
    [[nodiscard]] bool clip_exists(ClipHandle clip) const noexcept;

    // Playback & 3D spatialization
    [[nodiscard]] core::Result<VoiceHandle> play(const PlayDesc& desc);
    [[nodiscard]] core::Result<void> stop(VoiceHandle voice);
    void stop_all();
    [[nodiscard]] bool is_voice_playing(VoiceHandle voice) const noexcept;
    [[nodiscard]] core::Result<void> set_voice_gain_db(VoiceHandle voice, float gain_db);
    [[nodiscard]] core::Result<void> set_voice_pitch(VoiceHandle voice, float pitch);
    [[nodiscard]] core::Result<void> set_voice_position(VoiceHandle voice,
                                                        const math::Vec3& position);
    [[nodiscard]] core::Result<void> set_listener(const ListenerDesc& listener);

    // Deterministic offline stereo PCM render pump (supported when active_backend() == Null).
    // `interleaved_stereo_out` must have an even sample count (2 floats per frame).
    [[nodiscard]] core::Result<void> render_frames(std::span<float> interleaved_stereo_out);

    // Reusable procedural synth presets (ideal for arcade/pinball SFX and CI tests).
    [[nodiscard]] static SynthClipDesc make_bumper_ping_preset(float pitch_scale = 1.0f) noexcept;
    [[nodiscard]] static SynthClipDesc make_flipper_click_preset() noexcept;
    [[nodiscard]] static SynthClipDesc make_plunger_whoosh_preset() noexcept;
    [[nodiscard]] static SynthClipDesc make_score_chime_preset(float pitch_scale = 1.0f) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace astral::audio

#pragma once

#include "astral/audio/types.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <span>
#include <vector>

namespace astral::audio::detail {

struct PcmClipData {
    std::vector<float> samples;
    uint32_t sample_rate = 48000U;
    uint32_t channels = 1U;
    uint64_t frame_count = 0U;
    // Reference count held by queued AudioCmd::Play commands and active mixer voices.
    // Audio thread ONLY decrements this atomic (never frees heap memory on the audio thread).
    mutable std::atomic<uint32_t> audio_refs{0U};
};

enum class AudioCmdType : uint8_t {
    Play = 0,
    StopVoice,
    StopAll,
    SetVoiceGain,
    SetVoicePitch,
    SetVoicePos,
    SetBusGain,
    SetBusMute,
    SetBusParent,
    SetListener,
};

struct AudioCommand {
    AudioCmdType type = AudioCmdType::StopAll;
    uint64_t voice_packed = 0U;
    uint64_t play_seq = 0U;
    uint32_t bus_index = 0U;
    uint32_t parent_bus_index = 0U;
    const PcmClipData* clip = nullptr;
    float f0 = 0.0f;
    float f1 = 0.0f;
    float f2 = 0.0f;
    math::Vec3 v0 = math::Vec3::zero();
    math::Vec3 v1{0.0f, 0.0f, -1.0f};
    math::Vec3 v2{0.0f, 1.0f, 0.0f};
    uint8_t priority = 128U;
    bool flag0 = false;
    bool flag1 = false;
};

// Lock-free SPSC command ring (power-of-2 capacity). Producer thread writes; audio thread reads.
class AudioCommandRing {
public:
    static constexpr uint32_t kCapacity = 2048U;
    static constexpr uint32_t kMask = kCapacity - 1U;

    [[nodiscard]] bool try_push(const AudioCommand& cmd) noexcept;
    [[nodiscard]] bool try_pop(AudioCommand& out) noexcept;
    void clear_and_release_refs() noexcept;

private:
    std::array<AudioCommand, kCapacity> buffer_{};
    alignas(64) std::atomic<uint32_t> write_idx_{0U};
    alignas(64) std::atomic<uint32_t> read_idx_{0U};
};

// Pre-allocated real-time audio mixer: zero locks and zero heap allocations in mix_frames().
class AudioMixer {
public:
    static_assert(std::atomic<uint32_t>::is_always_lock_free &&
                      std::atomic<uint64_t>::is_always_lock_free,
                  "AudioMixer requires lock-free 32-bit and 64-bit atomics on target platform");

    static constexpr uint32_t kMaxCommandsPerCallback = 256U;

    void reset(uint32_t sample_rate, uint32_t max_voices) noexcept;
    void shutdown_release_all() noexcept;

    [[nodiscard]] bool enqueue(const AudioCommand& cmd) noexcept { return ring_.try_push(cmd); }
    // Guaranteed lock-free stop-all cutoff: stops active and queued plays with play_seq <= cutoff
    // while never killing newer plays (play_seq > cutoff) issued after stop_all().
    void signal_stop_all(uint64_t cutoff_play_seq) noexcept {
        uint64_t prev = stop_all_cutoff_.load(std::memory_order_relaxed);
        while (cutoff_play_seq > prev &&
               !stop_all_cutoff_.compare_exchange_weak(
                   prev, cutoff_play_seq, std::memory_order_release, std::memory_order_relaxed)) {}
    }

    // Real-time audio callback entry point (also pumped deterministically by render_frames).
    void mix_frames(float* interleaved_stereo_out, uint32_t frame_count) noexcept;

    [[nodiscard]] uint32_t active_voice_count() const noexcept {
        return active_count_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool is_voice_playing(uint64_t voice_packed) const noexcept;

    [[nodiscard]] static float db_to_linear(float db) noexcept;

private:
    struct VoiceSlot {
        uint64_t voice_packed = 0U;
        uint64_t play_seq = 0U;
        const PcmClipData* clip = nullptr;
        double cursor_frames = 0.0;
        float gain_linear = 1.0f;
        float pitch = 1.0f;
        math::Vec3 position = math::Vec3::zero();
        float min_distance = 1.0f;
        float max_distance = 25.0f;
        uint32_t bus_index = 1U;
        uint64_t start_seq = 0U;
        uint8_t priority = 128U;
        bool looping = false;
        bool spatial = false;
        bool active = false;
    };

    struct BusState {
        uint32_t parent_index = 0U;
        float gain_linear = 1.0f;
        bool muted = false;
    };

    struct ListenerState {
        math::Vec3 position = math::Vec3::zero();
        math::Vec3 right = math::Vec3::unit_x();
    };

    void stop_voices_up_to(uint64_t cutoff_play_seq) noexcept;
    void process_commands() noexcept;
    void handle_play(const AudioCommand& cmd) noexcept;
    void release_voice(uint32_t slot_idx) noexcept;
    [[nodiscard]] uint32_t acquire_voice_slot(uint8_t priority) noexcept;
    [[nodiscard]] float effective_bus_gain(uint32_t bus_idx) const noexcept;
    void compute_stereo_gains(const VoiceSlot& v, float& out_l, float& out_r) const noexcept;
    void mix_voice_into_buffer(uint32_t slot_idx, float* out, uint32_t frame_count) noexcept;

    AudioCommandRing ring_;
    std::array<VoiceSlot, kMaxAudioVoices> voices_{};
    std::array<std::atomic<uint64_t>, kMaxAudioVoices> published_voice_ids_{};
    std::array<BusState, kMaxAudioBuses> buses_{};
    ListenerState listener_{};
    uint32_t sample_rate_ = 48000U;
    uint32_t max_voices_ = 64U;
    uint64_t next_start_seq_ = 1U;
    std::atomic<uint64_t> stop_all_cutoff_{0U};
    std::atomic<uint32_t> active_count_{0U};
};

} // namespace astral::audio::detail

#include "audio_mixer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace astral::audio::detail {

namespace {

[[nodiscard]] float soft_limit(float x) noexcept {
    if (!std::isfinite(x)) {
        return 0.0f;
    }
    constexpr float kKnee = 0.85f;
    const float ax = std::abs(x);
    if (ax <= kKnee) {
        return x;
    }
    const float excess = (ax - kKnee) / (1.0f - kKnee);
    const float limited = kKnee + (1.0f - kKnee) * std::tanh(excess);
    return x >= 0.0f ? limited : -limited;
}

[[nodiscard]] double safe_lerp(float a, float b, double t) noexcept {
    return static_cast<double>(a) * (1.0 - t) + static_cast<double>(b) * t;
}

} // namespace

bool AudioCommandRing::try_push(const AudioCommand& cmd) noexcept {
    const uint32_t w = write_idx_.load(std::memory_order_relaxed);
    const uint32_t r = read_idx_.load(std::memory_order_acquire);
    if (w - r >= kCapacity) {
        return false;
    }
    buffer_[w & kMask] = cmd;
    write_idx_.store(w + 1U, std::memory_order_release);
    return true;
}

bool AudioCommandRing::try_pop(AudioCommand& out) noexcept {
    const uint32_t r = read_idx_.load(std::memory_order_relaxed);
    const uint32_t w = write_idx_.load(std::memory_order_acquire);
    if (r == w) {
        return false;
    }
    out = buffer_[r & kMask];
    read_idx_.store(r + 1U, std::memory_order_release);
    return true;
}

void AudioCommandRing::clear_and_release_refs() noexcept {
    AudioCommand cmd{};
    while (try_pop(cmd)) {
        if (cmd.type == AudioCmdType::Play && cmd.clip != nullptr) {
            cmd.clip->audio_refs.fetch_sub(1U, std::memory_order_release);
        }
    }
}

float AudioMixer::db_to_linear(float db) noexcept {
    if (!std::isfinite(db) || db <= kSilenceDb) {
        return 0.0f;
    }
    return std::pow(10.0f, std::clamp(db, kSilenceDb, 24.0f) / 20.0f);
}

void AudioMixer::reset(uint32_t sample_rate, uint32_t max_voices) noexcept {
    shutdown_release_all();
    sample_rate_ = sample_rate > 0U ? sample_rate : 48000U;
    max_voices_ = std::clamp(max_voices, 1U, kMaxAudioVoices);
    next_start_seq_ = 1U;
    stop_all_cutoff_.store(0U, std::memory_order_release);
    listener_ = {};
    for (uint32_t i = 0U; i < kMaxAudioBuses; ++i) {
        buses_[i] = {0U, 1.0f, false};
    }
}

void AudioMixer::shutdown_release_all() noexcept {
    ring_.clear_and_release_refs();
    for (uint32_t i = 0U; i < kMaxAudioVoices; ++i) {
        release_voice(i);
    }
    active_count_.store(0U, std::memory_order_release);
}

bool AudioMixer::is_voice_playing(uint64_t voice_packed) const noexcept {
    if (voice_packed == 0U) {
        return false;
    }
    // Scan the fixed-size atomic ID table so concurrent init()/reset() never races on max_voices_.
    for (uint32_t i = 0U; i < kMaxAudioVoices; ++i) {
        if (published_voice_ids_[i].load(std::memory_order_acquire) == voice_packed) {
            return true;
        }
    }
    return false;
}

void AudioMixer::stop_voices_up_to(uint64_t cutoff_play_seq) noexcept {
    for (uint32_t i = 0U; i < max_voices_; ++i) {
        if (voices_[i].active && voices_[i].play_seq <= cutoff_play_seq) {
            release_voice(i);
        }
    }
}

void AudioMixer::release_voice(uint32_t slot_idx) noexcept {
    VoiceSlot& v = voices_[slot_idx];
    if (v.active && v.clip != nullptr) {
        v.clip->audio_refs.fetch_sub(1U, std::memory_order_release);
    }
    v = {};
    published_voice_ids_[slot_idx].store(0U, std::memory_order_release);
}

uint32_t AudioMixer::acquire_voice_slot(uint8_t priority) noexcept {
    for (uint32_t i = 0U; i < max_voices_; ++i) {
        if (!voices_[i].active) {
            return i;
        }
    }
    // Priority + quietest + oldest voice stealing (ADR-011).
    auto loudness_of = [&](const VoiceSlot& v) noexcept {
        float gl = 0.0f;
        float gr = 0.0f;
        compute_stereo_gains(v, gl, gr);
        return std::max(gl, gr);
    };
    uint32_t victim = 0U;
    float victim_loud = loudness_of(voices_[0]);
    for (uint32_t i = 1U; i < max_voices_; ++i) {
        const VoiceSlot& cur = voices_[i];
        const VoiceSlot& best = voices_[victim];
        const float cur_loud = loudness_of(cur);
        const bool lower_prio = cur.priority < best.priority;
        const bool same_prio_quieter =
            cur.priority == best.priority && (cur_loud + 1.0e-4f < victim_loud);
        const bool same_prio_same_loud_older = cur.priority == best.priority &&
                                               std::abs(cur_loud - victim_loud) <= 1.0e-4f &&
                                               cur.start_seq < best.start_seq;
        if (lower_prio || same_prio_quieter || same_prio_same_loud_older) {
            victim = i;
            victim_loud = cur_loud;
        }
    }
    if (voices_[victim].priority > priority) {
        return kMaxAudioVoices;
    }
    release_voice(victim);
    return victim;
}

void AudioMixer::handle_play(const AudioCommand& cmd) noexcept {
    if (cmd.clip == nullptr || cmd.clip->frame_count == 0U ||
        cmd.play_seq <= stop_all_cutoff_.load(std::memory_order_acquire)) {
        if (cmd.clip != nullptr) {
            cmd.clip->audio_refs.fetch_sub(1U, std::memory_order_release);
        }
        return;
    }
    const uint32_t slot = acquire_voice_slot(cmd.priority);
    if (slot >= max_voices_) {
        cmd.clip->audio_refs.fetch_sub(1U, std::memory_order_release);
        return;
    }
    VoiceSlot& v = voices_[slot];
    v.voice_packed = cmd.voice_packed;
    v.play_seq = cmd.play_seq;
    v.clip = cmd.clip;
    v.cursor_frames = 0.0;
    v.gain_linear = cmd.f0;
    v.pitch = std::clamp(cmd.f1, 0.05f, 8.0f);
    v.position = cmd.v0;
    v.min_distance = std::max(cmd.v1.x, 0.01f);
    v.max_distance = std::max(cmd.v1.y, v.min_distance + 0.01f);
    v.bus_index = cmd.bus_index < kMaxAudioBuses ? cmd.bus_index : 1U;
    v.start_seq = next_start_seq_++;
    v.priority = cmd.priority;
    v.looping = cmd.flag0;
    v.spatial = cmd.flag1;
    v.active = true;
    published_voice_ids_[slot].store(v.voice_packed, std::memory_order_release);
}

void AudioMixer::process_commands() noexcept {
    const uint64_t cutoff_before = stop_all_cutoff_.load(std::memory_order_acquire);
    if (cutoff_before > 0U) {
        stop_voices_up_to(cutoff_before);
    }

    AudioCommand cmd{};
    uint32_t processed = 0U;
    while (processed < kMaxCommandsPerCallback && ring_.try_pop(cmd)) {
        ++processed;
        switch (cmd.type) {
        case AudioCmdType::Play:
            handle_play(cmd);
            break;
        case AudioCmdType::StopVoice:
            for (uint32_t i = 0U; i < max_voices_; ++i) {
                if (voices_[i].active && voices_[i].voice_packed == cmd.voice_packed) {
                    release_voice(i);
                }
            }
            break;
        case AudioCmdType::StopAll:
            stop_voices_up_to(cmd.play_seq);
            break;
        case AudioCmdType::SetVoiceGain:
            for (uint32_t i = 0U; i < max_voices_; ++i) {
                if (voices_[i].active && voices_[i].voice_packed == cmd.voice_packed) {
                    voices_[i].gain_linear = cmd.f0;
                }
            }
            break;
        case AudioCmdType::SetVoicePitch:
            for (uint32_t i = 0U; i < max_voices_; ++i) {
                if (voices_[i].active && voices_[i].voice_packed == cmd.voice_packed) {
                    voices_[i].pitch = std::clamp(cmd.f0, 0.05f, 8.0f);
                }
            }
            break;
        case AudioCmdType::SetVoicePos:
            for (uint32_t i = 0U; i < max_voices_; ++i) {
                if (voices_[i].active && voices_[i].voice_packed == cmd.voice_packed) {
                    voices_[i].position = cmd.v0;
                }
            }
            break;
        case AudioCmdType::SetBusGain:
            if (cmd.bus_index < kMaxAudioBuses) {
                buses_[cmd.bus_index].gain_linear = cmd.f0;
            }
            break;
        case AudioCmdType::SetBusMute:
            if (cmd.bus_index < kMaxAudioBuses) {
                buses_[cmd.bus_index].muted = cmd.flag0;
            }
            break;
        case AudioCmdType::SetBusParent:
            if (cmd.bus_index < kMaxAudioBuses && cmd.parent_bus_index < kMaxAudioBuses) {
                buses_[cmd.bus_index].parent_index = cmd.parent_bus_index;
            }
            break;
        case AudioCmdType::SetListener: {
            listener_.position = cmd.v0;
            const math::Vec3 fwd = math::normalize(cmd.v1);
            const math::Vec3 up = math::normalize(cmd.v2);
            const math::Vec3 r = math::cross(fwd, up);
            if (math::length_sq(r) > 1.0e-6f) {
                listener_.right = math::normalize(r);
            }
            break;
        }
        }
    }

    const uint64_t cutoff_after = stop_all_cutoff_.load(std::memory_order_acquire);
    if (cutoff_after > 0U) {
        stop_voices_up_to(cutoff_after);
    }
}

float AudioMixer::effective_bus_gain(uint32_t bus_idx) const noexcept {
    float g = 1.0f;
    uint32_t cur = bus_idx < kMaxAudioBuses ? bus_idx : 0U;
    for (uint32_t depth = 0U; depth < kMaxAudioBuses; ++depth) {
        const BusState& b = buses_[cur];
        if (b.muted) {
            return 0.0f;
        }
        g *= b.gain_linear;
        if (cur == 0U || b.parent_index == cur) {
            break;
        }
        cur = b.parent_index;
    }
    return g;
}

void AudioMixer::compute_stereo_gains(const VoiceSlot& v, float& out_l,
                                      float& out_r) const noexcept {
    const float base_gain = v.gain_linear * effective_bus_gain(v.bus_index);
    if (!std::isfinite(base_gain) || base_gain <= 0.0f) {
        out_l = 0.0f;
        out_r = 0.0f;
        return;
    }
    if (!v.spatial) {
        out_l = base_gain;
        out_r = base_gain;
        return;
    }
    // Use double precision so opposing FLT_MAX coordinates never overflow to Inf/NaN.
    const double dx = static_cast<double>(v.position.x) - static_cast<double>(listener_.position.x);
    const double dy = static_cast<double>(v.position.y) - static_cast<double>(listener_.position.y);
    const double dz = static_cast<double>(v.position.z) - static_cast<double>(listener_.position.z);
    const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    const double min_d = static_cast<double>(v.min_distance);
    const double max_d = static_cast<double>(v.max_distance);

    double atten = 1.0;
    if (dist > min_d) {
        const double clamped = std::min(dist, max_d);
        const double span = std::max(max_d - min_d, 0.01);
        const double lin_fade = 1.0 - (clamped - min_d) / span;
        const double inv_dist = min_d / std::max(clamped, min_d);
        atten = inv_dist * lin_fade;
    }
    double pan = 0.0;
    if (dist > 1.0e-4) {
        const double inv_d = 1.0 / dist;
        pan = std::clamp(
            (dx * listener_.right.x + dy * listener_.right.y + dz * listener_.right.z) * inv_d,
            -1.0, 1.0);
    }
    const double angle = (pan + 1.0) * (0.25 * static_cast<double>(math::kPi));
    const double g = static_cast<double>(base_gain) * atten;
    out_l = static_cast<float>(g * std::cos(angle));
    out_r = static_cast<float>(g * std::sin(angle));
}

void AudioMixer::mix_voice_into_buffer(uint32_t slot_idx, float* out,
                                       uint32_t frame_count) noexcept {
    VoiceSlot& v = voices_[slot_idx];
    const PcmClipData& clip = *v.clip;
    float gl = 0.0f;
    float gr = 0.0f;
    compute_stereo_gains(v, gl, gr);

    const double step = static_cast<double>(v.pitch) *
                        (static_cast<double>(clip.sample_rate) / static_cast<double>(sample_rate_));
    const double total = static_cast<double>(clip.frame_count);
    const float* src = clip.samples.data();
    const bool stereo = (clip.channels == 2U);

    for (uint32_t f = 0U; f < frame_count; ++f) {
        if (v.cursor_frames >= total) {
            if (v.looping) {
                v.cursor_frames = std::fmod(v.cursor_frames, total);
            } else {
                release_voice(slot_idx);
                return;
            }
        }
        const auto i0 = static_cast<uint64_t>(v.cursor_frames);
        const auto i1 = (i0 + 1U < clip.frame_count) ? (i0 + 1U) : (v.looping ? 0U : i0);
        const double frac = v.cursor_frames - static_cast<double>(i0);

        double sl = 0.0;
        double sr = 0.0;
        if (stereo) {
            sl = safe_lerp(src[i0 * 2U], src[i1 * 2U], frac);
            sr = safe_lerp(src[i0 * 2U + 1U], src[i1 * 2U + 1U], frac);
        } else {
            const double m = safe_lerp(src[i0], src[i1], frac);
            sl = m;
            sr = m;
        }
        // Clamp per-voice contribution to a finite ceiling well above the limiter knee so an
        // extreme finite PCM sample can never overflow float accumulation or poison other voices.
        constexpr double kVoiceCeiling = 1000.0;
        const double contrib_l =
            std::clamp(sl * static_cast<double>(gl), -kVoiceCeiling, kVoiceCeiling);
        const double contrib_r =
            std::clamp(sr * static_cast<double>(gr), -kVoiceCeiling, kVoiceCeiling);
        const size_t dst = static_cast<size_t>(f) * 2U;
        out[dst + 0U] += static_cast<float>(contrib_l);
        out[dst + 1U] += static_cast<float>(contrib_r);
        v.cursor_frames += step;
        if (!v.looping && v.cursor_frames >= total) {
            release_voice(slot_idx);
            return;
        }
    }
}

void AudioMixer::mix_frames(float* interleaved_stereo_out, uint32_t frame_count) noexcept {
    if (interleaved_stereo_out == nullptr || frame_count == 0U) {
        return;
    }
    const size_t sample_count = static_cast<size_t>(frame_count) * 2U;
    std::memset(interleaved_stereo_out, 0, sample_count * sizeof(float));
    process_commands();

    uint32_t live = 0U;
    for (uint32_t i = 0U; i < max_voices_; ++i) {
        if (voices_[i].active) {
            mix_voice_into_buffer(i, interleaved_stereo_out, frame_count);
            if (voices_[i].active) {
                ++live;
            }
        }
    }
    active_count_.store(live, std::memory_order_release);

    for (size_t s = 0U; s < sample_count; ++s) {
        interleaved_stereo_out[s] = soft_limit(interleaved_stereo_out[s]);
    }
}

} // namespace astral::audio::detail

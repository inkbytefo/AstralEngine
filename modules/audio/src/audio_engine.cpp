#include "audio_engine_impl.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace astral::audio {

namespace {

[[nodiscard]] bool is_finite_vec3(const math::Vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] bool is_finite_nonzero_dir(const math::Vec3& v) noexcept {
    if (!is_finite_vec3(v)) {
        return false;
    }
    const float lsq = math::length_sq(v);
    return std::isfinite(lsq) && lsq > 1.0e-8f;
}

[[nodiscard]] float next_signed_unit(uint32_t& state) noexcept {
    if (state == 0U) {
        state = 0xA574A100U;
    }
    uint32_t x = state;
    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    state = x;
    return (static_cast<float>(x & 0x00FFFFFFU) / 8388607.5f) - 1.0f;
}

void ma_data_callback(ma_device* device, void* output, const void*, ma_uint32 frame_count) {
    auto* mixer = static_cast<detail::AudioMixer*>(device->pUserData);
    if (mixer != nullptr) {
        mixer->mix_frames(static_cast<float*>(output), static_cast<uint32_t>(frame_count));
    }
}

} // namespace

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()) {}

AudioEngine::~AudioEngine() {
    shutdown();
}

AudioEngine::AudioEngine(AudioEngine&&) noexcept = default;

AudioEngine& AudioEngine::operator=(AudioEngine&& other) noexcept {
    if (this != &other) {
        shutdown();
        impl_ = std::move(other.impl_);
    }
    return *this;
}

core::Result<std::unique_ptr<AudioEngine>> AudioEngine::create(const AudioEngineDesc& desc) {
    auto eng = std::make_unique<AudioEngine>();
    if (auto r = eng->init(desc); !r) {
        return r.error();
    }
    return eng;
}

core::Result<void> AudioEngine::init(const AudioEngineDesc& desc) {
    if ((desc.backend != AudioBackend::Auto && desc.backend != AudioBackend::Null) ||
        desc.sample_rate < 8000U || desc.sample_rate > 192000U || desc.max_voices == 0U ||
        desc.max_voices > kMaxAudioVoices) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "AudioEngineDesc backend, sample_rate, or max_voices invalid");
    }
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (impl_->initialized) {
        impl_->teardown_locked();
    }

    impl_->sample_rate = desc.sample_rate;
    impl_->max_voices = desc.max_voices;
    impl_->rng_state = desc.seed != 0U ? desc.seed : 0xA574A100U;
    impl_->mixer.reset(desc.sample_rate, desc.max_voices);

    impl_->builtin_buses[0] = impl_->register_builtin_bus_locked("Master", 0U);
    impl_->builtin_buses[1] = impl_->register_builtin_bus_locked("SFX", 0U);
    impl_->builtin_buses[2] = impl_->register_builtin_bus_locked("Music", 0U);
    impl_->builtin_buses[3] = impl_->register_builtin_bus_locked("UI", 0U);
    impl_->builtin_buses[4] = impl_->register_builtin_bus_locked("Ambience", 0U);

    if (desc.backend == AudioBackend::Auto) {
        ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
        cfg.playback.format = ma_format_f32;
        cfg.playback.channels = 2U;
        cfg.sampleRate = desc.sample_rate;
        cfg.dataCallback = ma_data_callback;
        cfg.pUserData = &impl_->mixer;
        if (ma_device_init(nullptr, &cfg, &impl_->device) == MA_SUCCESS) {
            const bool is_ma_null = impl_->device.pContext != nullptr &&
                                    impl_->device.pContext->backend == ma_backend_null;
            if (!is_ma_null && ma_device_start(&impl_->device) == MA_SUCCESS) {
                impl_->device_started = true;
                impl_->active_backend = AudioBackend::Auto;
            } else {
                ma_device_uninit(&impl_->device);
                impl_->active_backend = AudioBackend::Null;
            }
        } else {
            impl_->active_backend = AudioBackend::Null;
        }
    } else {
        impl_->active_backend = AudioBackend::Null;
    }

    impl_->initialized = true;
    return core::Result<void>::success();
}

void AudioEngine::shutdown() noexcept {
    if (!impl_) {
        return;
    }
    std::scoped_lock lock(impl_->producer_mutex);
    impl_->teardown_locked();
}

bool AudioEngine::is_initialized() const noexcept {
    if (!impl_) {
        return false;
    }
    std::scoped_lock lock(impl_->producer_mutex);
    return impl_->initialized;
}

AudioBackend AudioEngine::active_backend() const noexcept {
    if (!impl_) {
        return AudioBackend::Null;
    }
    std::scoped_lock lock(impl_->producer_mutex);
    return impl_->active_backend;
}

uint32_t AudioEngine::sample_rate() const noexcept {
    if (!impl_) {
        return 48000U;
    }
    std::scoped_lock lock(impl_->producer_mutex);
    return impl_->sample_rate;
}

uint32_t AudioEngine::active_voice_count() const noexcept {
    return impl_ ? impl_->mixer.active_voice_count() : 0U;
}

core::Result<VoiceHandle> AudioEngine::play(const PlayDesc& desc) {
    if (!std::isfinite(desc.gain_db) || !std::isfinite(desc.pitch) || desc.pitch <= 0.0f ||
        !std::isfinite(desc.pitch_jitter) || desc.pitch_jitter < 0.0f ||
        !std::isfinite(desc.gain_jitter_db) || desc.gain_jitter_db < 0.0f ||
        !is_finite_vec3(desc.position) || !std::isfinite(desc.min_distance) ||
        desc.min_distance <= 0.0f || !std::isfinite(desc.max_distance) ||
        desc.max_distance < desc.min_distance) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid PlayDesc parameters");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    impl_->reclaim_retired_locked();
    const detail::ClipRecord* clip_rec = impl_->clips.get(desc.clip);
    if (!clip_rec || !clip_rec->data) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid ClipHandle");
    }
    uint32_t bus_idx = 1U;
    if (desc.bus.is_valid()) {
        const detail::BusRecord* bus_rec = impl_->buses.get(desc.bus);
        if (!bus_rec) {
            return core::Error::make(core::ErrorCode::NotFound, "Invalid BusHandle");
        }
        bus_idx = bus_rec->mixer_index;
    }
    constexpr uint64_t kValidIndexCount = 0xFFFFFFFFULL;
    constexpr uint64_t kValidGenCount = 0xFFFFFFFFULL;
    constexpr uint64_t kMaxVoiceSeq = kValidIndexCount * kValidGenCount;
    if (impl_->next_voice_seq == 0U || impl_->next_voice_seq > kMaxVoiceSeq) {
        return core::Error::make(core::ErrorCode::OutOfMemory, "VoiceHandle ID space exhausted");
    }
    const uint64_t seq = impl_->next_voice_seq;
    const uint64_t zero_based = seq - 1ULL;
    const uint32_t v_idx = static_cast<uint32_t>(zero_based % kValidIndexCount);
    const uint32_t v_gen = static_cast<uint32_t>((zero_based / kValidIndexCount) + 1ULL);
    const VoiceHandle vh{v_idx, v_gen};

    const float g_db = desc.gain_db + next_signed_unit(impl_->rng_state) * desc.gain_jitter_db;
    const float pitch = std::clamp(
        desc.pitch + next_signed_unit(impl_->rng_state) * desc.pitch_jitter, 0.05f, 8.0f);

    clip_rec->data->audio_refs.fetch_add(1U, std::memory_order_relaxed);
    detail::AudioCommand cmd{};
    cmd.type = detail::AudioCmdType::Play;
    cmd.voice_packed = vh.pack();
    cmd.play_seq = seq;
    cmd.bus_index = bus_idx;
    cmd.clip = clip_rec->data.get();
    cmd.f0 = detail::AudioMixer::db_to_linear(g_db);
    cmd.f1 = pitch;
    cmd.v0 = desc.position;
    cmd.v1 = {desc.min_distance, desc.max_distance, 0.0f};
    cmd.priority = desc.priority;
    cmd.flag0 = desc.looping;
    cmd.flag1 = desc.spatial;
    if (!impl_->mixer.enqueue(cmd)) {
        clip_rec->data->audio_refs.fetch_sub(1U, std::memory_order_release);
        return core::Error::make(core::ErrorCode::OutOfMemory, "Audio command ring full");
    }
    ++impl_->next_voice_seq;
    return vh;
}

core::Result<void> AudioEngine::stop(VoiceHandle voice) {
    if (!voice.is_valid()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid VoiceHandle");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    detail::AudioCommand cmd{};
    cmd.type = detail::AudioCmdType::StopVoice;
    cmd.voice_packed = voice.pack();
    if (!impl_->mixer.enqueue(cmd)) {
        return core::Error::make(core::ErrorCode::OutOfMemory, "Audio command ring full");
    }
    return core::Result<void>::success();
}

void AudioEngine::stop_all() {
    if (!impl_) {
        return;
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return;
    }
    // Publish the exact play-sequence cutoff so all active and queued pre-stop voices stop even
    // under command-ring saturation, while newer plays issued after stop_all() survive intact.
    const uint64_t cutoff = impl_->next_voice_seq > 1U ? (impl_->next_voice_seq - 1U) : 0U;
    impl_->mixer.signal_stop_all(cutoff);
    detail::AudioCommand cmd{};
    cmd.type = detail::AudioCmdType::StopAll;
    cmd.play_seq = cutoff;
    (void)impl_->mixer.enqueue(cmd);
}

bool AudioEngine::is_voice_playing(VoiceHandle voice) const noexcept {
    return impl_ && voice.is_valid() && impl_->mixer.is_voice_playing(voice.pack());
}

core::Result<void> AudioEngine::set_voice_gain_db(VoiceHandle voice, float gain_db) {
    if (!voice.is_valid() || !std::isfinite(gain_db)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Valid VoiceHandle and finite gain_db required");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    detail::AudioCommand cmd{};
    cmd.type = detail::AudioCmdType::SetVoiceGain;
    cmd.voice_packed = voice.pack();
    cmd.f0 = detail::AudioMixer::db_to_linear(gain_db);
    if (!impl_->mixer.enqueue(cmd)) {
        return core::Error::make(core::ErrorCode::OutOfMemory, "Audio command ring full");
    }
    return core::Result<void>::success();
}

core::Result<void> AudioEngine::set_voice_pitch(VoiceHandle voice, float pitch) {
    if (!voice.is_valid() || !std::isfinite(pitch) || pitch <= 0.0f) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Valid VoiceHandle and pitch > 0 required");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    detail::AudioCommand cmd{};
    cmd.type = detail::AudioCmdType::SetVoicePitch;
    cmd.voice_packed = voice.pack();
    cmd.f0 = pitch;
    if (!impl_->mixer.enqueue(cmd)) {
        return core::Error::make(core::ErrorCode::OutOfMemory, "Audio command ring full");
    }
    return core::Result<void>::success();
}

core::Result<void> AudioEngine::set_voice_position(VoiceHandle voice, const math::Vec3& position) {
    if (!voice.is_valid() || !is_finite_vec3(position)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Valid VoiceHandle and finite position required");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    detail::AudioCommand cmd{};
    cmd.type = detail::AudioCmdType::SetVoicePos;
    cmd.voice_packed = voice.pack();
    cmd.v0 = position;
    if (!impl_->mixer.enqueue(cmd)) {
        return core::Error::make(core::ErrorCode::OutOfMemory, "Audio command ring full");
    }
    return core::Result<void>::success();
}

core::Result<void> AudioEngine::set_listener(const ListenerDesc& listener) {
    if (!is_finite_vec3(listener.position) || !is_finite_nonzero_dir(listener.forward) ||
        !is_finite_nonzero_dir(listener.up) || !is_finite_vec3(listener.velocity)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid ListenerDesc");
    }
    const math::Vec3 fwd = math::normalize(listener.forward);
    const math::Vec3 up = math::normalize(listener.up);
    if (math::length_sq(math::cross(fwd, up)) <= 1.0e-6f) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Listener forward and up vectors must not be collinear");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    detail::AudioCommand cmd{};
    cmd.type = detail::AudioCmdType::SetListener;
    cmd.v0 = listener.position;
    cmd.v1 = fwd;
    cmd.v2 = up;
    if (!impl_->mixer.enqueue(cmd)) {
        return core::Error::make(core::ErrorCode::OutOfMemory, "Audio command ring full");
    }
    return core::Result<void>::success();
}

core::Result<void> AudioEngine::render_frames(std::span<float> interleaved_stereo_out) {
    if ((interleaved_stereo_out.size() % 2U) != 0U ||
        (interleaved_stereo_out.size() / 2U) > std::numeric_limits<uint32_t>::max()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "interleaved_stereo_out size must be even (stereo float pairs)");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    if (impl_->active_backend != AudioBackend::Null) {
        return core::Error::make(core::ErrorCode::Unsupported,
                                 "render_frames is only supported when active_backend == Null");
    }
    const auto frames = static_cast<uint32_t>(interleaved_stereo_out.size() / 2U);
    impl_->mixer.mix_frames(interleaved_stereo_out.data(), frames);
    impl_->reclaim_retired_locked();
    return core::Result<void>::success();
}

} // namespace astral::audio

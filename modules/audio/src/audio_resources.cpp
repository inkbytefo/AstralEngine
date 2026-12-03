#include "audio_engine_impl.hpp"
#include "audio_synth.hpp"

#include <cmath>

namespace astral::audio {

BusHandle AudioEngine::built_in_bus(BuiltInBus bus) const noexcept {
    if (!impl_) {
        return {};
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return {};
    }
    const auto idx = static_cast<size_t>(bus);
    return idx < impl_->builtin_buses.size() ? impl_->builtin_buses[idx] : BusHandle{};
}

core::Result<BusHandle> AudioEngine::create_bus(std::string_view name, BusHandle parent) {
    if (name.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Bus name must not be empty");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    if (impl_->next_bus_slot >= kMaxAudioBuses) {
        return core::Error::make(core::ErrorCode::OutOfMemory, "Maximum audio bus count reached");
    }
    uint32_t parent_idx = 0U;
    if (parent.is_valid()) {
        const detail::BusRecord* p = impl_->buses.get(parent);
        if (!p) {
            return core::Error::make(core::ErrorCode::NotFound, "Invalid parent BusHandle");
        }
        parent_idx = p->mixer_index;
    }
    const uint32_t idx = impl_->next_bus_slot++;
    detail::AudioCommand cmd{};
    cmd.type = detail::AudioCmdType::SetBusParent;
    cmd.bus_index = idx;
    cmd.parent_bus_index = parent_idx;
    if (!impl_->mixer.enqueue(cmd)) {
        --impl_->next_bus_slot;
        return core::Error::make(core::ErrorCode::OutOfMemory, "Audio command ring full");
    }
    return impl_->buses.emplace(detail::BusRecord{std::string(name), idx, parent_idx, 0.0f, false});
}

core::Result<void> AudioEngine::set_bus_gain_db(BusHandle bus, float gain_db) {
    if (!std::isfinite(gain_db)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Bus gain_db must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    detail::BusRecord* rec = impl_->buses.get(bus);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BusHandle");
    }
    detail::AudioCommand cmd{};
    cmd.type = detail::AudioCmdType::SetBusGain;
    cmd.bus_index = rec->mixer_index;
    cmd.f0 = detail::AudioMixer::db_to_linear(gain_db);
    if (!impl_->mixer.enqueue(cmd)) {
        return core::Error::make(core::ErrorCode::OutOfMemory, "Audio command ring full");
    }
    rec->gain_db = gain_db;
    return core::Result<void>::success();
}

core::Result<float> AudioEngine::get_bus_gain_db(BusHandle bus) const {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    const detail::BusRecord* rec = impl_->buses.get(bus);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BusHandle");
    }
    return rec->gain_db;
}

core::Result<void> AudioEngine::set_bus_muted(BusHandle bus, bool muted) {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    detail::BusRecord* rec = impl_->buses.get(bus);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BusHandle");
    }
    detail::AudioCommand cmd{};
    cmd.type = detail::AudioCmdType::SetBusMute;
    cmd.bus_index = rec->mixer_index;
    cmd.flag0 = muted;
    if (!impl_->mixer.enqueue(cmd)) {
        return core::Error::make(core::ErrorCode::OutOfMemory, "Audio command ring full");
    }
    rec->muted = muted;
    return core::Result<void>::success();
}

core::Result<bool> AudioEngine::is_bus_muted(BusHandle bus) const {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    const detail::BusRecord* rec = impl_->buses.get(bus);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BusHandle");
    }
    return rec->muted;
}

core::Result<ClipHandle> AudioEngine::create_pcm_clip(const PcmClipDesc& desc) {
    if (desc.sample_rate < 8000U || desc.sample_rate > 192000U ||
        (desc.channels != 1U && desc.channels != 2U) || desc.samples.empty() ||
        (desc.samples.size() % desc.channels) != 0U) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid PcmClipDesc");
    }
    for (const float s : desc.samples) {
        if (!std::isfinite(s)) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "PcmClipDesc samples must be finite");
        }
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    auto data = std::make_shared<detail::PcmClipData>();
    data->sample_rate = desc.sample_rate;
    data->channels = desc.channels;
    data->frame_count = desc.samples.size() / desc.channels;
    data->samples.assign(desc.samples.begin(), desc.samples.end());

    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    impl_->reclaim_retired_locked();
    return impl_->clips.emplace(detail::ClipRecord{std::move(data)});
}

core::Result<ClipHandle> AudioEngine::create_synth_clip(const SynthClipDesc& desc) {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    auto data = detail::synthesize_pcm_clip(desc);
    if (!data) {
        return data.error();
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    impl_->reclaim_retired_locked();
    return impl_->clips.emplace(detail::ClipRecord{std::move(data.value())});
}

core::Result<ClipHandle>
AudioEngine::load_audio_from_memory(std::span<const uint8_t> encoded_bytes) {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    uint32_t target_sr = 48000U;
    {
        std::scoped_lock lock(impl_->producer_mutex);
        if (!impl_->initialized) {
            return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
        }
        target_sr = impl_->sample_rate;
    }
    auto data = detail::decode_audio_memory(encoded_bytes, target_sr);
    if (!data) {
        return data.error();
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    impl_->reclaim_retired_locked();
    return impl_->clips.emplace(detail::ClipRecord{std::move(data.value())});
}

void AudioEngine::destroy_clip(ClipHandle clip) {
    if (!impl_) {
        return;
    }
    std::scoped_lock lock(impl_->producer_mutex);
    if (!impl_->initialized) {
        return;
    }
    if (detail::ClipRecord* rec = impl_->clips.get(clip)) {
        if (rec->data && rec->data->audio_refs.load(std::memory_order_acquire) > 0U) {
            impl_->retiring_clips.push_back(std::move(rec->data));
        }
        (void)impl_->clips.destroy(clip);
    }
    impl_->reclaim_retired_locked();
}

bool AudioEngine::clip_exists(ClipHandle clip) const noexcept {
    if (!impl_) {
        return false;
    }
    std::scoped_lock lock(impl_->producer_mutex);
    return impl_->initialized && impl_->clips.get(clip) != nullptr;
}

} // namespace astral::audio

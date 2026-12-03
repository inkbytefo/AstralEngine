#pragma once

#include "astral/audio/audio_engine.hpp"

#include "audio_mixer.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <miniaudio.h>
#include <mutex>
#include <string>
#include <vector>

namespace astral::audio {

namespace detail {

struct BusRecord {
    std::string name;
    uint32_t mixer_index = 0U;
    uint32_t parent_mixer_index = 0U;
    float gain_db = 0.0f;
    bool muted = false;
};

struct ClipRecord {
    std::shared_ptr<PcmClipData> data;
};

} // namespace detail

struct AudioEngine::Impl {
    mutable std::mutex producer_mutex;
    detail::AudioMixer mixer;
    ma_device device{};
    bool device_started = false;
    bool initialized = false;
    AudioBackend active_backend = AudioBackend::Null;
    uint32_t sample_rate = 48000U;
    uint32_t max_voices = 64U;
    uint32_t rng_state = 0xA574A100U;
    uint64_t next_voice_seq = 1U;
    uint32_t next_bus_slot = 0U;

    std::array<BusHandle, 5U> builtin_buses{};
    core::HandlePool<detail::BusRecord, BusTag> buses;
    core::HandlePool<detail::ClipRecord, ClipTag> clips;
    std::vector<std::shared_ptr<detail::PcmClipData>> retiring_clips;

    ~Impl() {
        std::scoped_lock lock(producer_mutex);
        teardown_locked();
    }

    void reclaim_retired_locked() {
        auto it =
            std::remove_if(retiring_clips.begin(), retiring_clips.end(),
                           [](const std::shared_ptr<detail::PcmClipData>& c) {
                               return !c || c->audio_refs.load(std::memory_order_acquire) == 0U;
                           });
        retiring_clips.erase(it, retiring_clips.end());
    }

    [[nodiscard]] BusHandle register_builtin_bus_locked(const char* name, uint32_t parent_idx) {
        const uint32_t idx = next_bus_slot++;
        detail::BusRecord rec{name, idx, parent_idx, 0.0f, false};
        const BusHandle h = buses.emplace(std::move(rec));
        detail::AudioCommand cmd{};
        cmd.type = detail::AudioCmdType::SetBusParent;
        cmd.bus_index = idx;
        cmd.parent_bus_index = parent_idx;
        (void)mixer.enqueue(cmd);
        return h;
    }

    void teardown_locked() noexcept {
        if (device_started) {
            ma_device_uninit(&device);
            device_started = false;
        }
        mixer.shutdown_release_all();
        // Reconstruct HandlePools in-place with zero heap allocations so teardown_locked() is
        // strictly noexcept even under memory pressure.
        clips = {};
        buses = {};
        retiring_clips.clear();
        builtin_buses = {};
        next_bus_slot = 0U;
        // Preserve next_voice_seq monotonically across re-init so stale handles never alias new
        // ones.
        initialized = false;
        active_backend = AudioBackend::Null;
    }
};

} // namespace astral::audio

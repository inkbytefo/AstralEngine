#include "astral/app/audio_bridge.hpp"
#include "astral/world/components.hpp"

#include <algorithm>
#include <cmath>

namespace astral::app {

namespace {

[[nodiscard]] math::Vec3 entity_world_position(const world::World& w, world::Entity e) noexcept {
    if (const auto* wt = w.get<world::WorldTransform>(e)) {
        return wt->matrix.cols[3].xyz();
    }
    if (const auto* lt = w.get<world::LocalTransform>(e)) {
        return lt->value.position;
    }
    return math::Vec3::zero();
}

} // namespace

AudioBridge::AudioBridge(world::World& world, audio::AudioEngine& audio)
    : world_(world), audio_(audio) {
    (void)world_.register_component<AudioListenerComponent>();
    (void)world_.register_component<AudioSourceComponent>();
}

bool AudioBridge::register_clip(std::string_view name, audio::ClipHandle clip) {
    if (name.empty() || !clip.is_valid() || !audio_.clip_exists(clip)) {
        return false;
    }
    clips_.insert_or_assign(std::string(name), clip);
    return true;
}

bool AudioBridge::unregister_clip(std::string_view name) {
    const auto it = clips_.find(name);
    if (it == clips_.end()) {
        return false;
    }
    clips_.erase(it);
    return true;
}

audio::ClipHandle AudioBridge::find_clip(std::string_view name) const noexcept {
    const auto it = clips_.find(name);
    if (it == clips_.end() || !audio_.clip_exists(it->second)) {
        return {};
    }
    return it->second;
}

std::vector<std::string> AudioBridge::registered_clip_names() const {
    std::vector<std::string> names;
    names.reserve(clips_.size());
    for (const auto& [name, clip] : clips_) {
        if (audio_.clip_exists(clip)) {
            names.push_back(name);
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

void AudioBridge::register_default_synth_presets() {
    auto add_preset = [this](std::string_view name, const audio::SynthClipDesc& desc) {
        if (auto res = audio_.create_synth_clip(desc); res.ok()) {
            (void)register_clip(name, res.value());
        }
    };
    add_preset("bumper_ping", audio::AudioEngine::make_bumper_ping_preset());
    add_preset("flipper_click", audio::AudioEngine::make_flipper_click_preset());
    add_preset("plunger_whoosh", audio::AudioEngine::make_plunger_whoosh_preset());
    add_preset("score_chime", audio::AudioEngine::make_score_chime_preset());
}

core::Result<audio::VoiceHandle> AudioBridge::play_named(std::string_view clip_name,
                                                         const math::Vec3& position, bool spatial,
                                                         float gain_db, float pitch,
                                                         audio::BusHandle bus) {
    if (!audio_.is_initialized()) {
        return core::Error::make(core::ErrorCode::NotFound, "AudioEngine is not initialized");
    }
    const audio::ClipHandle clip = find_clip(clip_name);
    if (!clip.is_valid()) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "Unknown audio clip: " + std::string(clip_name));
    }
    if (!std::isfinite(gain_db) || !std::isfinite(pitch) || pitch <= 0.0f) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Audio gain_db must be finite and pitch > 0");
    }
    audio::PlayDesc pd{};
    pd.clip = clip;
    pd.bus = bus;
    pd.gain_db = gain_db;
    pd.pitch = pitch;
    pd.spatial = spatial;
    pd.position = position;
    auto res = audio_.play(pd);
    if (!res) {
        return res.error();
    }
    ++total_plays_;
    last_played_clip_ = std::string(clip_name);
    return res.value();
}

void AudioBridge::sync() {
    if (!audio_.is_initialized()) {
        return;
    }
    auto listener_changed = [](const audio::ListenerDesc& a,
                               const audio::ListenerDesc& b) noexcept {
        return a.position != b.position || a.forward != b.forward || a.up != b.up ||
               a.velocity != b.velocity;
    };

    bool listener_applied = false;
    world_.query<const AudioListenerComponent>().each(
        [&](world::Entity e, const AudioListenerComponent& lc) {
            if (listener_applied || !lc.active) {
                return;
            }
            audio::ListenerDesc ld{};
            ld.position = entity_world_position(world_, e);
            ld.forward = lc.forward;
            ld.up = lc.up;
            ld.velocity = lc.velocity;
            if (!has_cached_listener_ || listener_changed(cached_listener_, ld)) {
                (void)audio_.set_listener(ld);
                cached_listener_ = ld;
                has_cached_listener_ = true;
            }
            listener_applied = true;
        });

    for (auto it = cached_voice_positions_.begin(); it != cached_voice_positions_.end();) {
        if (!audio_.is_voice_playing(audio::VoiceHandle::unpack(it->first))) {
            it = cached_voice_positions_.erase(it);
        } else {
            ++it;
        }
    }

    world_.query<const AudioSourceComponent>().each(
        [&](world::Entity e, const AudioSourceComponent& src) {
            if (!src.spatial || !src.voice.is_valid() || !audio_.is_voice_playing(src.voice)) {
                return;
            }
            const math::Vec3 pos = entity_world_position(world_, e);
            const uint64_t key = src.voice.pack();
            const auto it = cached_voice_positions_.find(key);
            if (it == cached_voice_positions_.end() || it->second != pos) {
                (void)audio_.set_voice_position(src.voice, pos);
                cached_voice_positions_.insert_or_assign(key, pos);
            }
        });
}

} // namespace astral::app

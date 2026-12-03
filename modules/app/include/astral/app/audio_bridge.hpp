#pragma once

#include "astral/audio/audio_engine.hpp"
#include "astral/core/math.hpp"
#include "astral/core/result.hpp"
#include "astral/world/world.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace astral::app {

struct AudioListenerComponent {
    math::Vec3 forward{0.0f, 0.0f, -1.0f};
    math::Vec3 up{0.0f, 1.0f, 0.0f};
    math::Vec3 velocity = math::Vec3::zero();
    bool active = true;
};

struct AudioSourceComponent {
    audio::VoiceHandle voice{};
    bool spatial = true;
};

// Layer 3 bridge synchronizing ECS audio listeners/sources and named sound clips with AudioEngine.
// Zero third-party audio headers exposed publicly.
class AudioBridge {
public:
    explicit AudioBridge(world::World& world, audio::AudioEngine& audio);

    bool register_clip(std::string_view name, audio::ClipHandle clip);
    bool unregister_clip(std::string_view name);
    [[nodiscard]] audio::ClipHandle find_clip(std::string_view name) const noexcept;
    [[nodiscard]] std::vector<std::string> registered_clip_names() const;

    // Synthesizes and registers default arcade/pinball presets (`bumper_ping`, `flipper_click`,
    // `plunger_whoosh`, `score_chime`).
    void register_default_synth_presets();

    [[nodiscard]] core::Result<audio::VoiceHandle>
    play_named(std::string_view clip_name, const math::Vec3& position = math::Vec3::zero(),
               bool spatial = false, float gain_db = 0.0f, float pitch = 1.0f,
               audio::BusHandle bus = {});

    void sync();

    [[nodiscard]] uint64_t total_plays() const noexcept { return total_plays_; }
    [[nodiscard]] std::string_view last_played_clip() const noexcept { return last_played_clip_; }

private:
    struct TransparentHash {
        using is_transparent = void;
        [[nodiscard]] size_t operator()(std::string_view sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
        [[nodiscard]] size_t operator()(const std::string& s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };

    world::World& world_;
    audio::AudioEngine& audio_;
    std::unordered_map<std::string, audio::ClipHandle, TransparentHash, std::equal_to<>> clips_;
    std::unordered_map<uint64_t, math::Vec3> cached_voice_positions_;
    audio::ListenerDesc cached_listener_{};
    bool has_cached_listener_ = false;
    uint64_t total_plays_ = 0U;
    std::string last_played_clip_;
};

} // namespace astral::app

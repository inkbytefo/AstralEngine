#pragma once

#include "astral/app/audio_bridge.hpp"
#include "astral/app/physics_bridge.hpp"
#include "astral/core/log.hpp"
#include "astral/platform/input.hpp"
#include "astral/script/types.hpp"

#include <memory>

namespace astral::app {

// Layer 3 adapter exposing narrow IScriptInput/IScriptPhysics/IScriptAudio/IScriptLog facades
// to Layer 2 ScriptEngine without introducing upward dependencies (ADR-012 §2.3).
class ScriptBridge {
public:
    ScriptBridge(platform::InputState& input, const platform::InputMap& input_map,
                 PhysicsBridge* physics_bridge, physics::PhysicsWorld* physics,
                 AudioBridge* audio_bridge, core::Logger& logger);
    ~ScriptBridge();

    ScriptBridge(const ScriptBridge&) = delete;
    ScriptBridge& operator=(const ScriptBridge&) = delete;

    [[nodiscard]] script::ScriptServices services() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace astral::app

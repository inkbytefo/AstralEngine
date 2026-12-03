#pragma once

#include "astral/core/log.hpp"
#include "astral/core/math.hpp"
#include "astral/world/entity.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace astral::script {

struct ScriptVMDesc {
    // Hard per-VM heap ceiling enforced via custom lua_Alloc (default 16 MiB, ADR-012).
    size_t memory_budget_bytes = 16U * 1024U * 1024U;
    // Deterministic VM safepoint step ceiling per invocation (replaces wall-clock timeouts).
    uint64_t instruction_budget_per_call = 100000U;
    // Maximum number of ScriptEvents scripts may push per frame into the World event channel.
    uint32_t max_events_per_frame = 4096U;
    // Maximum number of script-defined dynamic ECS components per engine instance.
    uint32_t max_dynamic_components = 256U;
};

using ScriptValue = std::variant<std::monostate, bool, double, std::string, math::Vec3>;

// Double-buffered ECS event bridging Luau scripts and C++ systems via world::EventRegistry.
struct ScriptEvent {
    std::string name;
    world::Entity entity{};
    std::vector<std::pair<std::string, ScriptValue>> payload;
};

// Self-contained gameplay feature manifest (ADR-012 §2.2).
// Features communicate strictly via ECS components and declared ScriptEvents; cross-feature
// require() calls are rejected at runtime and by tools/check_features.py.
struct FeatureManifest {
    std::string name;
    std::vector<std::string> owned_components;
    std::vector<std::string> emitted_events;
    std::vector<std::string> consumed_events;
    std::vector<std::string> script_files;
};

// Narrow pure-virtual service facades injected by Layer 3 (App) so Layer 2 (script) never links
// platform, physics, or audio directly (ADR-012 §2.3).
class IScriptInput {
public:
    virtual ~IScriptInput() = default;
    [[nodiscard]] virtual bool is_action_down(std::string_view action) const = 0;
    [[nodiscard]] virtual bool is_action_pressed(std::string_view action) const = 0;
    [[nodiscard]] virtual float action_axis(std::string_view action) const = 0;
};

class IScriptPhysics {
public:
    virtual ~IScriptPhysics() = default;
    virtual bool apply_impulse(world::Entity entity, const math::Vec3& impulse) = 0;
    virtual bool set_linear_velocity(world::Entity entity, const math::Vec3& velocity) = 0;
    [[nodiscard]] virtual math::Vec3 get_linear_velocity(world::Entity entity) const = 0;
    virtual bool set_hinge_target_angle(world::Entity entity, float angle_rad) = 0;
};

class IScriptAudio {
public:
    virtual ~IScriptAudio() = default;
    virtual bool play_clip(std::string_view clip_name, const math::Vec3& position, bool spatial,
                           float gain_db, float pitch) = 0;
};

class IScriptLog {
public:
    virtual ~IScriptLog() = default;
    virtual void log(core::LogLevel level, std::string_view message) = 0;
};

// Non-owning nullable service bundle injected into ScriptEngine.
struct ScriptServices {
    IScriptInput* input = nullptr;
    IScriptPhysics* physics = nullptr;
    IScriptAudio* audio = nullptr;
    IScriptLog* log = nullptr;
};

} // namespace astral::script

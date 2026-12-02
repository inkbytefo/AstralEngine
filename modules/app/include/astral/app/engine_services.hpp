#pragma once

#include "astral/core/allocator.hpp"
#include "astral/core/clock.hpp"
#include "astral/core/job_system.hpp"
#include "astral/core/log.hpp"
#include "astral/core/reflect.hpp"
#include "astral/platform/input.hpp"
#include "astral/world/schedule.hpp"
#include "astral/world/world.hpp"

#include <cstdint>

namespace astral::agent_control {
class CommandRegistry;
}

namespace astral::app {

// Lightweight non-owning facade injected into IGame callbacks (ADR-015; narrow view well within
// the 25-member struct budget, zero ImGui, zero mutable globals).
class EngineServices {
public:
    struct Refs {
        world::World* world = nullptr;
        world::Schedule* fixed_schedule = nullptr;
        world::Schedule* update_schedule = nullptr;
        core::TypeRegistry* types = nullptr;
        platform::InputState* input = nullptr;
        platform::InputMap* input_map = nullptr;
        core::JobSystem* jobs = nullptr;
        core::Logger* logger = nullptr;
        core::LinearArena* frame_arena = nullptr;
        const core::ITimeSource* clock = nullptr;
        agent_control::CommandRegistry* agent_registry = nullptr;
        bool* quit_flag = nullptr;
        const uint64_t* frame_index = nullptr;
        const double* elapsed_seconds = nullptr;
    };

    explicit EngineServices(const Refs& refs) noexcept : refs_(refs) {}

    [[nodiscard]] world::World& world() noexcept { return *refs_.world; }
    [[nodiscard]] const world::World& world() const noexcept { return *refs_.world; }
    [[nodiscard]] world::Schedule& fixed_schedule() noexcept { return *refs_.fixed_schedule; }
    [[nodiscard]] world::Schedule& update_schedule() noexcept { return *refs_.update_schedule; }
    [[nodiscard]] core::TypeRegistry& types() noexcept { return *refs_.types; }
    [[nodiscard]] const core::TypeRegistry& types() const noexcept { return *refs_.types; }
    [[nodiscard]] platform::InputState& input() noexcept { return *refs_.input; }
    [[nodiscard]] const platform::InputState& input() const noexcept { return *refs_.input; }
    [[nodiscard]] platform::InputMap& input_map() noexcept { return *refs_.input_map; }
    [[nodiscard]] const platform::InputMap& input_map() const noexcept { return *refs_.input_map; }
    [[nodiscard]] core::JobSystem& jobs() noexcept { return *refs_.jobs; }
    [[nodiscard]] core::Logger& logger() noexcept { return *refs_.logger; }
    [[nodiscard]] core::LinearArena& frame_arena() noexcept { return *refs_.frame_arena; }
    [[nodiscard]] const core::ITimeSource& clock() const noexcept { return *refs_.clock; }

    // Nullable: returns nullptr when ASTRAL_ENABLE_AGENT_CONTROL is OFF (Shipping builds).
    [[nodiscard]] agent_control::CommandRegistry* agent_registry() noexcept {
        return refs_.agent_registry;
    }

    void request_quit() noexcept {
        if (refs_.quit_flag) {
            *refs_.quit_flag = true;
        }
    }
    [[nodiscard]] bool quit_requested() const noexcept {
        return refs_.quit_flag ? *refs_.quit_flag : false;
    }
    [[nodiscard]] uint64_t frame_index() const noexcept {
        return refs_.frame_index ? *refs_.frame_index : 0U;
    }
    [[nodiscard]] double elapsed_seconds() const noexcept {
        return refs_.elapsed_seconds ? *refs_.elapsed_seconds : 0.0;
    }

private:
    Refs refs_{};
};

// Library-first game contract: games link Astral::App and implement IGame (ADR-015).
class IGame {
public:
    virtual ~IGame() = default;

    virtual void on_init(EngineServices& services) = 0;
    virtual void on_fixed_update(EngineServices& services, double fixed_dt) {
        (void)services;
        (void)fixed_dt;
    }
    virtual void on_update(EngineServices& services, double dt) {
        (void)services;
        (void)dt;
    }
    virtual void on_shutdown(EngineServices& services) { (void)services; }
};

} // namespace astral::app

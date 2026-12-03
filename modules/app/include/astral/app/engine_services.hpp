#pragma once

#include "astral/app/audio_bridge.hpp"
#include "astral/app/physics_bridge.hpp"
#include "astral/audio/audio_engine.hpp"
#include "astral/core/allocator.hpp"
#include "astral/core/clock.hpp"
#include "astral/core/job_system.hpp"
#include "astral/core/log.hpp"
#include "astral/core/reflect.hpp"
#include "astral/physics/physics_world.hpp"
#include "astral/platform/input.hpp"
#include "astral/platform/window.hpp"
#include "astral/render/render_graph.hpp"
#include "astral/rhi/device.hpp"
#include "astral/script/script_engine.hpp"
#include "astral/shader/compiler.hpp"
#include "astral/world/schedule.hpp"
#include "astral/world/world.hpp"

#include <cstdint>
#include <string>

namespace astral::agent_control {
class CommandRegistry;
}

namespace astral::app {

struct ScreenshotRequest {
    std::string pass_name;
    std::string output_png_path;

    [[nodiscard]] bool active() const noexcept { return !output_png_path.empty(); }
    void clear() noexcept {
        pass_name.clear();
        output_png_path.clear();
    }
};

// Lightweight non-owning facade injected into IGame callbacks (ADR-015; narrow view well within
// the 25-member struct budget, zero ImGui, zero mutable globals).
class EngineServices {
public:
    struct GpuRefs {
        rhi::IDevice* rhi = nullptr;
        shader::ShaderCompiler* shader_compiler = nullptr;
        render::RenderGraph* render_graph = nullptr;
        ScreenshotRequest* screenshot_request = nullptr;
        const uint32_t* render_width = nullptr;
        const uint32_t* render_height = nullptr;
    };

    struct SimRefs {
        physics::PhysicsWorld* physics = nullptr;
        audio::AudioEngine* audio = nullptr;
        script::ScriptEngine* script = nullptr;
        PhysicsBridge* physics_bridge = nullptr;
        AudioBridge* audio_bridge = nullptr;
        const double* fti_alpha = nullptr;
    };

    struct Refs {
        world::World* world = nullptr;
        world::Schedule* fixed_schedule = nullptr;
        world::Schedule* update_schedule = nullptr;
        core::TypeRegistry* types = nullptr;
        platform::InputState* input = nullptr;
        platform::InputMap* input_map = nullptr;
        platform::Window* window = nullptr;
        core::JobSystem* jobs = nullptr;
        core::Logger* logger = nullptr;
        core::LinearArena* frame_arena = nullptr;
        const core::ITimeSource* clock = nullptr;
        GpuRefs gpu{};
        SimRefs sim{};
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
    [[nodiscard]] platform::Window* window() noexcept { return refs_.window; }
    [[nodiscard]] core::JobSystem& jobs() noexcept { return *refs_.jobs; }
    [[nodiscard]] core::Logger& logger() noexcept { return *refs_.logger; }
    [[nodiscard]] core::LinearArena& frame_arena() noexcept { return *refs_.frame_arena; }
    [[nodiscard]] const core::ITimeSource& clock() const noexcept { return *refs_.clock; }

    // Nullable GPU services: non-null when AppConfig::enable_gpu is true.
    [[nodiscard]] rhi::IDevice* rhi() noexcept { return refs_.gpu.rhi; }
    [[nodiscard]] shader::ShaderCompiler* shader_compiler() noexcept {
        return refs_.gpu.shader_compiler;
    }
    [[nodiscard]] render::RenderGraph* render_graph() noexcept { return refs_.gpu.render_graph; }
    [[nodiscard]] const ScreenshotRequest* pending_screenshot() const noexcept {
        return (refs_.gpu.screenshot_request && refs_.gpu.screenshot_request->active())
                   ? refs_.gpu.screenshot_request
                   : nullptr;
    }
    [[nodiscard]] uint32_t render_width() const noexcept {
        return refs_.gpu.render_width ? *refs_.gpu.render_width : 0U;
    }
    [[nodiscard]] uint32_t render_height() const noexcept {
        return refs_.gpu.render_height ? *refs_.gpu.render_height : 0U;
    }

    // Nullable Phase 4 simulation services (enabled per AppConfig).
    [[nodiscard]] physics::PhysicsWorld* physics() noexcept { return refs_.sim.physics; }
    [[nodiscard]] audio::AudioEngine* audio() noexcept { return refs_.sim.audio; }
    [[nodiscard]] script::ScriptEngine* script() noexcept { return refs_.sim.script; }
    [[nodiscard]] PhysicsBridge* physics_bridge() noexcept { return refs_.sim.physics_bridge; }
    [[nodiscard]] AudioBridge* audio_bridge() noexcept { return refs_.sim.audio_bridge; }
    [[nodiscard]] double fti_alpha() const noexcept {
        return refs_.sim.fti_alpha ? *refs_.sim.fti_alpha : 1.0;
    }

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
    // Optional GPU render hook invoked when AppConfig::enable_gpu is true.
    // `backbuffer` is valid in windowed mode (swapchain image) and invalid in headless mode.
    virtual void on_render(EngineServices& services, render::RenderGraph& graph,
                           rhi::TextureHandle backbuffer) {
        (void)services;
        (void)graph;
        (void)backbuffer;
    }
    virtual void on_shutdown(EngineServices& services) { (void)services; }
};

} // namespace astral::app

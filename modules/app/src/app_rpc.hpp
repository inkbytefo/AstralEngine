#pragma once

#include "astral/agent_control/registry.hpp"
#include "astral/app/audio_bridge.hpp"
#include "astral/app/physics_bridge.hpp"
#include "astral/audio/audio_engine.hpp"
#include "astral/core/reflect.hpp"
#include "astral/core/result.hpp"
#include "astral/physics/physics_world.hpp"
#include "astral/platform/input.hpp"
#include "astral/render/render_graph.hpp"
#include "astral/rhi/device.hpp"
#include "astral/script/script_engine.hpp"
#include "astral/world/world.hpp"

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>
#include <utility>

namespace astral::app::detail {

struct AppRpcHooks {
    std::function<uint32_t(uint32_t frames, double step_dt)> step_frames;
    std::function<void()> request_quit;
    std::function<uint64_t()> get_frame_index;
    std::function<double()> get_elapsed_seconds;
    std::function<core::Result<void>(std::string pass_name, std::string path)> capture_screenshot;
    platform::InputState* input = nullptr;
    rhi::IDevice* rhi = nullptr;
    render::RenderGraph* render_graph = nullptr;
    physics::PhysicsWorld* physics = nullptr;
    PhysicsBridge* physics_bridge = nullptr;
    audio::AudioEngine* audio = nullptr;
    AudioBridge* audio_bridge = nullptr;
    script::ScriptEngine* script = nullptr;
    world::World* world = nullptr;
    const core::TypeRegistry* types = nullptr;
};

[[nodiscard]] core::JsonValue
make_rpc_schema(std::initializer_list<std::pair<const char*, const char*>> props,
                std::initializer_list<const char*> req = {});

void register_app_rpc_methods(agent_control::CommandRegistry& registry, AppRpcHooks hooks);
void unregister_app_rpc_methods(agent_control::CommandRegistry& registry);

void register_render_rpc_methods(agent_control::CommandRegistry& registry, AppRpcHooks hooks);
void unregister_render_rpc_methods(agent_control::CommandRegistry& registry);

void register_sim_rpc_methods(agent_control::CommandRegistry& registry, AppRpcHooks hooks);
void unregister_sim_rpc_methods(agent_control::CommandRegistry& registry);

} // namespace astral::app::detail

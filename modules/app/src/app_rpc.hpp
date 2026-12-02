#pragma once

#include "astral/agent_control/registry.hpp"
#include "astral/platform/input.hpp"

#include <cstdint>
#include <functional>

namespace astral::app::detail {

struct AppRpcHooks {
    // Runs `frames` deterministic frames using `step_dt` (or default fixed_dt when <= 0) without
    // recursively pumping the agent queue. Returns actual frames stepped.
    std::function<uint32_t(uint32_t frames, double step_dt)> step_frames;
    std::function<void()> request_quit;
    std::function<uint64_t()> get_frame_index;
    std::function<double()> get_elapsed_seconds;
    platform::InputState* input = nullptr;
};

void register_app_rpc_methods(agent_control::CommandRegistry& registry, AppRpcHooks hooks);
void unregister_app_rpc_methods(agent_control::CommandRegistry& registry);

} // namespace astral::app::detail

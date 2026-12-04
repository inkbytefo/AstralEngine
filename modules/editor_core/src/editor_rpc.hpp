#pragma once

#include "astral/agent_control/registry.hpp"
#include "astral/editor_core/editor_session.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace astral::editor_core::detail {

struct RpcSessionState {
    std::recursive_mutex mutex;
    EditorSession* session = nullptr;
    std::thread::id owner_thread{};
};

[[nodiscard]] std::vector<std::pair<std::string, uint64_t>>
register_editor_rpc_methods(agent_control::CommandRegistry& registry,
                            const std::shared_ptr<RpcSessionState>& session_state);

void unregister_editor_rpc_methods(agent_control::CommandRegistry& registry,
                                   std::span<const std::pair<std::string, uint64_t>> bindings);

} // namespace astral::editor_core::detail

#pragma once

#include "astral/agent_control/protocol.hpp"

#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace astral::agent_control {

// Thread-safe JSON-RPC 2.0 + MCP method registry with layered downward registration (ADR-014).
class CommandRegistry {
public:
    CommandRegistry() = default;

    void register_method(MethodSpec spec, MethodHandler handler);
    [[nodiscard]] uint64_t register_method_with_id(MethodSpec spec, MethodHandler handler);
    bool unregister_method(std::string_view name);
    bool unregister_method_if_id(std::string_view name, uint64_t registration_id);

    [[nodiscard]] bool has_method(std::string_view name) const;
    [[nodiscard]] bool is_main_thread_method(std::string_view name) const;
    [[nodiscard]] std::vector<MethodSpec> list_methods() const;

    // Dispatches standard JSON-RPC 2.0 calls as well as MCP protocol calls (initialize, ping,
    // notifications/initialized, tools/list, tools/call).
    [[nodiscard]] RpcResponse dispatch(const RpcRequest& request, const RpcContext& ctx) const;

    // Atomically checks main_thread routing and invokes off-thread handlers using the same lookup
    // entry. Returns false without invoking when the resolved method requires main-thread queuing.
    [[nodiscard]] bool try_dispatch_off_thread(const RpcRequest& request, const RpcContext& ctx,
                                               RpcResponse& out_response) const;

private:
    struct Entry {
        MethodSpec spec;
        MethodHandler handler;
        uint64_t registration_id = 0U;
    };

    struct TransparentHash {
        using is_transparent = void;
        [[nodiscard]] size_t operator()(std::string_view sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
        [[nodiscard]] size_t operator()(const std::string& s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };

    [[nodiscard]] bool find_entry(std::string_view name, Entry& out) const;
    [[nodiscard]] RpcResponse handle_mcp_initialize(const RpcRequest& req) const;
    [[nodiscard]] RpcResponse handle_mcp_tools_list(const RpcRequest& req) const;
    [[nodiscard]] RpcResponse handle_mcp_tools_call(const RpcRequest& req, const RpcContext& ctx,
                                                    const Entry* preloaded = nullptr) const;
    [[nodiscard]] RpcResponse handle_mcp_resources_list(const RpcRequest& req) const;
    [[nodiscard]] RpcResponse handle_mcp_resources_read(const RpcRequest& req,
                                                        const RpcContext& ctx,
                                                        const Entry* preloaded = nullptr) const;
    [[nodiscard]] RpcResponse dispatch_direct_entry(const RpcRequest& req, const RpcContext& ctx,
                                                    const Entry& entry) const;
    [[nodiscard]] bool try_dispatch_tools_call_off_thread(const RpcRequest& request,
                                                          const RpcContext& ctx,
                                                          RpcResponse& out_response) const;
    [[nodiscard]] bool try_dispatch_resources_read_off_thread(const RpcRequest& request,
                                                              const RpcContext& ctx,
                                                              RpcResponse& out_response) const;

    mutable std::mutex mutex_;
    std::unordered_map<std::string, Entry, TransparentHash, std::equal_to<>> methods_;
    uint64_t next_registration_id_ = 1U;
};

void register_builtin_engine_methods(CommandRegistry& registry);
void register_builtin_world_methods(CommandRegistry& registry);

} // namespace astral::agent_control

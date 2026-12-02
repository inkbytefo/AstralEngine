#pragma once

#include "astral/agent_control/protocol.hpp"
#include "astral/agent_control/registry.hpp"
#include "astral/agent_control/status.hpp"
#include "astral/core/result.hpp"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iosfwd>
#include <memory>
#include <mutex>
#include <string_view>
#include <vector>

namespace astral::agent_control {

// Bounded thread-marshaled request queue between transport I/O threads and the main loop.
class AgentCommandQueue {
public:
    explicit AgentCommandQueue(size_t max_pending = 256U) noexcept : max_pending_(max_pending) {}

    // Called from I/O threads: blocks until the main thread drains and fulfills the request,
    // timeout_ms elapses, or shutdown() is invoked.
    [[nodiscard]] RpcResponse submit(RpcRequest request, uint32_t timeout_ms = 5000U);

    // Called from the main thread inside FrameLoop::BeginFrame.
    size_t drain(const CommandRegistry& registry, const RpcContext& ctx, size_t max_requests = 64U);

    void shutdown();
    void reset(size_t max_pending = 256U);

    [[nodiscard]] size_t pending_count() const;

private:
    struct PendingCall {
        RpcRequest request;
        RpcResponse response;
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
        bool cancelled = false;
    };

    size_t max_pending_ = 256U;
    mutable std::mutex mutex_;
    std::deque<std::shared_ptr<PendingCall>> queue_;
    bool shutting_down_ = false;
};

struct AgentServerConfig {
    bool enable_tcp = false;
    uint16_t tcp_port = 47777U; // 0 = OS-assigned ephemeral loopback port (ideal for tests).
    bool enable_stdio = false;
    uint32_t max_clients = 8U;
    size_t max_body_bytes = 16U * 1024U * 1024U;
    uint32_t request_timeout_ms = 5000U;
    uint32_t client_idle_timeout_ms = 5000U;
    size_t max_pending_requests = 256U;
};

// Multi-transport JSON-RPC 2.0 / MCP agent control server (ADR-014).
// Supports:
//  - Localhost-only (127.0.0.1) TCP/HTTP JSON-RPC (--mcp-port)
//  - Native MCP framing over stdio (--mcp-stdio)
//  - Deterministic synchronous batch execution (--agent-script)
class AgentServer {
public:
    AgentServer();
    ~AgentServer();

    AgentServer(const AgentServer&) = delete;
    AgentServer& operator=(const AgentServer&) = delete;

    [[nodiscard]] core::Result<void> start(const AgentServerConfig& config);
    void stop();

    [[nodiscard]] bool is_running() const noexcept;
    [[nodiscard]] uint16_t bound_tcp_port() const noexcept;

    [[nodiscard]] CommandRegistry& registry() noexcept { return registry_; }
    [[nodiscard]] const CommandRegistry& registry() const noexcept { return registry_; }
    [[nodiscard]] StatusBuffer& status() noexcept { return status_; }
    [[nodiscard]] const StatusBuffer& status() const noexcept { return status_; }

    // Called once per frame on the main thread to execute queued main-thread RPCs.
    size_t pump_main_thread(world::World& world, const core::TypeRegistry& types,
                            size_t max_requests = 64U);

    // Executes a single raw JSON-RPC text payload directly (answers off-thread methods
    // immediately and marshals main-thread methods through the queue).
    [[nodiscard]] RpcResponse handle_raw_request(std::string_view json_text);

    // Deterministic synchronous execution of newline-delimited JSON-RPC commands (zero sockets).
    [[nodiscard]] std::vector<RpcResponse> execute_script_lines(std::string_view jsonl,
                                                                world::World& world,
                                                                const core::TypeRegistry& types);
    [[nodiscard]] core::Result<std::vector<RpcResponse>>
    execute_script_file(std::string_view file_path, world::World& world,
                        const core::TypeRegistry& types);

    // Runs a single MCP stdio loop over injected streams (used by --mcp-stdio and unit tests).
    void serve_stream_blocking(std::istream& in, std::ostream& out);

private:
    struct Impl;

    CommandRegistry registry_;
    StatusBuffer status_;
    std::unique_ptr<AgentCommandQueue> queue_;
    std::unique_ptr<Impl> impl_;
};

} // namespace astral::agent_control

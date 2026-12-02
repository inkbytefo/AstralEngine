#pragma once

#include "astral/agent_control/protocol.hpp"
#include "astral/core/result.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

namespace astral::agent_control::detail {

// Minimal portable 127.0.0.1-only TCP/HTTP JSON-RPC 2.0 listener (isolated in src/).
class TcpTransport {
public:
    using DispatchFn = std::function<RpcResponse(std::string_view)>;

    TcpTransport() = default;
    ~TcpTransport();

    TcpTransport(const TcpTransport&) = delete;
    TcpTransport& operator=(const TcpTransport&) = delete;

    [[nodiscard]] core::Result<void> start(uint16_t port, uint32_t max_clients,
                                           size_t max_body_bytes, uint32_t idle_timeout_ms,
                                           DispatchFn dispatch);
    void stop();

    [[nodiscard]] bool is_running() const noexcept {
        return running_.load(std::memory_order_acquire);
    }
    [[nodiscard]] uint16_t bound_port() const noexcept {
        return bound_port_.load(std::memory_order_acquire);
    }

private:
    void accept_loop();
    void handle_client(uintptr_t client_sock);
    void reap_finished_clients();

    struct ClientWorker {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };

    DispatchFn dispatch_;
    uintptr_t listen_sock_ = static_cast<uintptr_t>(~uintptr_t{0});
    uint32_t max_clients_ = 8U;
    size_t max_body_bytes_ = 16U * 1024U * 1024U;
    uint32_t idle_timeout_ms_ = 5000U;
    std::atomic<bool> running_{false};
    std::atomic<uint16_t> bound_port_{0U};
    std::atomic<uint32_t> active_clients_{0U};
    bool wsa_initialized_ = false;
    std::thread accept_thread_;
    std::mutex clients_mutex_;
    std::vector<ClientWorker> clients_;
};

} // namespace astral::agent_control::detail

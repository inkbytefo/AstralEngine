#include "transport_tcp.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstring>
#include <limits>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace astral::agent_control::detail {

namespace {

#ifdef _WIN32
using NativeSocket = SOCKET;
constexpr NativeSocket kInvalidSock = INVALID_SOCKET;
inline void close_native_socket(NativeSocket s) noexcept {
    if (s != INVALID_SOCKET) {
        closesocket(s);
    }
}
#else
using NativeSocket = int;
constexpr NativeSocket kInvalidSock = -1;
inline void close_native_socket(NativeSocket s) noexcept {
    if (s >= 0) {
        ::close(s);
    }
}
#endif

constexpr uintptr_t kInvalidSockHandle = static_cast<uintptr_t>(~uintptr_t{0});
constexpr size_t kMaxHeaderBytes = 64U * 1024U;

[[nodiscard]] NativeSocket to_native(uintptr_t handle) noexcept {
    return handle == kInvalidSockHandle ? kInvalidSock : static_cast<NativeSocket>(handle);
}

[[nodiscard]] uintptr_t from_native(NativeSocket s) noexcept {
    return s == kInvalidSock ? kInvalidSockHandle : static_cast<uintptr_t>(s);
}

void configure_client_socket(NativeSocket sock, uint32_t timeout_ms) noexcept {
#ifdef _WIN32
    const DWORD tv = static_cast<DWORD>(timeout_ms);
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#else
    timeval tv{};
    tv.tv_sec = static_cast<time_t>(timeout_ms / 1000U);
    tv.tv_usec = static_cast<suseconds_t>((timeout_ms % 1000U) * 1000U);
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#ifdef SO_NOSIGPIPE
    int no_sigpipe = 1;
    setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe, sizeof(no_sigpipe));
#endif
#endif
}

[[nodiscard]] bool send_all(NativeSocket sock, std::string_view data) noexcept {
    size_t sent = 0U;
    while (sent < data.size()) {
        const size_t chunk = std::min<size_t>(data.size() - sent, 65536U);
#ifdef _WIN32
        const int n = ::send(sock, data.data() + sent, static_cast<int>(chunk), 0);
#elif defined(MSG_NOSIGNAL)
        const ssize_t n = ::send(sock, data.data() + sent, chunk, MSG_NOSIGNAL);
#else
        const ssize_t n = ::send(sock, data.data() + sent, chunk, 0);
#endif
        if (n <= 0) {
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

[[nodiscard]] bool poll_readable(NativeSocket sock, int timeout_ms) noexcept {
#ifdef _WIN32
    WSAPOLLFD pfd{};
    pfd.fd = sock;
    pfd.events = POLLRDNORM;
    return WSAPoll(&pfd, 1U, timeout_ms) > 0 &&
           (pfd.revents & (POLLRDNORM | POLLHUP | POLLERR)) != 0;
#else
    pollfd pfd{};
    pfd.fd = sock;
    pfd.events = POLLIN;
    return ::poll(&pfd, 1U, timeout_ms) > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0;
#endif
}

[[nodiscard]] bool starts_with_ci(std::string_view text, std::string_view prefix) noexcept {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (size_t i = 0U; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(text[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool parse_content_length(std::string_view headers, size_t& out_len) noexcept {
    size_t pos = 0U;
    while (pos < headers.size()) {
        size_t eol = headers.find("\r\n", pos);
        if (eol == std::string_view::npos) {
            eol = headers.size();
        }
        const std::string_view line = headers.substr(pos, eol - pos);
        if (starts_with_ci(line, "content-length:")) {
            std::string_view num = line.substr(15U);
            while (!num.empty() && (num.front() == ' ' || num.front() == '\t')) {
                num.remove_prefix(1U);
            }
            while (!num.empty() && (num.back() == ' ' || num.back() == '\t')) {
                num.remove_suffix(1U);
            }
            size_t val = 0U;
            const auto [ptr, ec] = std::from_chars(num.data(), num.data() + num.size(), val);
            if (ec == std::errc{} && ptr == num.data() + num.size()) {
                out_len = val;
                return true;
            }
            return false;
        }
        pos = eol + 2U;
    }
    return false;
}

void send_http_response(NativeSocket sock, int status_code, std::string_view status_text,
                        std::string_view body) noexcept {
    std::string resp =
        "HTTP/1.1 " + std::to_string(status_code) + " " + std::string(status_text) +
        "\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
        "\r\nConnection: close\r\n\r\n";
    resp.append(body);
    (void)send_all(sock, resp);
}

[[nodiscard]] bool read_http_body(NativeSocket sock, std::string& buffer, size_t header_end,
                                  size_t content_length, size_t max_body_bytes,
                                  uint32_t idle_timeout_ms, const std::atomic<bool>& running) {
    if (content_length > max_body_bytes) {
        send_http_response(sock, 413, "Payload Too Large",
                           R"({"error":"Request body exceeds limit"})");
        return false;
    }
    const size_t body_offset = header_end + 4U;
    if (content_length > std::numeric_limits<size_t>::max() - body_offset) {
        send_http_response(sock, 413, "Payload Too Large",
                           R"({"error":"Content-Length overflow"})");
        return false;
    }
    const size_t total_needed = body_offset + content_length;
    auto last_activity = std::chrono::steady_clock::now();
    const auto timeout = std::chrono::milliseconds(idle_timeout_ms);
    char tmp[4096];

    while (buffer.size() < total_needed && running.load(std::memory_order_acquire)) {
        if (!poll_readable(sock, 50)) {
            if (std::chrono::steady_clock::now() - last_activity >= timeout) {
                send_http_response(sock, 408, "Request Timeout",
                                   R"({"error":"Timed out reading HTTP body"})");
                return false;
            }
            continue;
        }
        const size_t want = std::min<size_t>(sizeof(tmp), total_needed - buffer.size());
#ifdef _WIN32
        const int n = ::recv(sock, tmp, static_cast<int>(want), 0);
#else
        const ssize_t n = ::recv(sock, tmp, want, 0);
#endif
        if (n <= 0) {
            return false;
        }
        buffer.append(tmp, static_cast<size_t>(n));
        last_activity = std::chrono::steady_clock::now();
    }
    return buffer.size() >= total_needed;
}

[[nodiscard]] bool process_raw_lines(NativeSocket sock, std::string& buffer, size_t max_body_bytes,
                                     const TcpTransport::DispatchFn& dispatch) {
    while (true) {
        const size_t nl = buffer.find('\n');
        if (nl == std::string::npos) {
            if (buffer.size() > max_body_bytes) {
                const RpcResponse err = RpcResponse::fail(
                    nullptr, RpcError::make(RpcErrorCode::kInvalidRequest,
                                            "Request exceeds maximum payload size"));
                (void)send_all(sock, dump_rpc_response(err) + "\n");
                return false;
            }
            return true;
        }
        size_t line_len = nl;
        if (line_len > 0U && buffer[line_len - 1U] == '\r') {
            --line_len;
        }
        if (line_len > max_body_bytes) {
            const RpcResponse err =
                RpcResponse::fail(nullptr, RpcError::make(RpcErrorCode::kInvalidRequest,
                                                          "Request exceeds maximum payload size"));
            (void)send_all(sock, dump_rpc_response(err) + "\n");
            return false;
        }
        const std::string_view line(buffer.data(), line_len);
        const size_t first_ws = line.find_first_not_of(" \t");
        if (first_ws != std::string_view::npos) {
            const RpcResponse resp = dispatch(line.substr(first_ws));
            if (!resp.is_notification_ack) {
                if (!send_all(sock, dump_rpc_response(resp) + "\n")) {
                    return false;
                }
            }
        }
        buffer.erase(0U, nl + 1U);
    }
}

void process_http_request(NativeSocket sock, std::string& buffer, size_t hdr_end,
                          size_t max_body_bytes, uint32_t idle_timeout_ms,
                          const std::atomic<bool>& running,
                          const TcpTransport::DispatchFn& dispatch) {
    const std::string_view headers(buffer.data(), hdr_end);
    if (starts_with_ci(headers, "GET /health")) {
        send_http_response(sock, 200, "OK", R"({"ok":true})");
        return;
    }
    if (!starts_with_ci(headers, "POST ")) {
        send_http_response(sock, 405, "Method Not Allowed",
                           R"({"error":"Only POST JSON-RPC is supported"})");
        return;
    }
    size_t content_length = 0U;
    if (!parse_content_length(headers, content_length)) {
        send_http_response(sock, 411, "Length Required",
                           R"({"error":"Content-Length header is required"})");
        return;
    }
    if (!read_http_body(sock, buffer, hdr_end, content_length, max_body_bytes, idle_timeout_ms,
                        running)) {
        return;
    }
    const std::string_view body(buffer.data() + hdr_end + 4U, content_length);
    const RpcResponse resp = dispatch(body);
    if (resp.is_notification_ack) {
        send_http_response(sock, 204, "No Content", "");
    } else {
        send_http_response(sock, 200, "OK", dump_rpc_response(resp));
    }
}

} // namespace

TcpTransport::~TcpTransport() {
    stop();
}

core::Result<void> TcpTransport::start(uint16_t port, uint32_t max_clients, size_t max_body_bytes,
                                       uint32_t idle_timeout_ms, DispatchFn dispatch) {
    if (running_.load(std::memory_order_acquire)) {
        return core::Error::make(core::ErrorCode::AlreadyExists,
                                 "TCP transport is already running");
    }
    if (!dispatch) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Dispatch callback is required");
    }
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        return core::Error::make(core::ErrorCode::IoError, "WSAStartup failed");
    }
    wsa_initialized_ = true;
#endif
    NativeSocket sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == kInvalidSock) {
#ifdef _WIN32
        WSACleanup();
        wsa_initialized_ = false;
#endif
        return core::Error::make(core::ErrorCode::IoError, "socket() failed");
    }

    int opt = 1;
#ifdef _WIN32
    setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&opt),
               sizeof(opt));
#else
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    // Strictly bind to 127.0.0.1 loopback only (ADR-014 security invariant).
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);

    if (::bind(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(sock, static_cast<int>(std::max<uint32_t>(max_clients, 4U))) != 0) {
        close_native_socket(sock);
#ifdef _WIN32
        WSACleanup();
        wsa_initialized_ = false;
#endif
        return core::Error::make(core::ErrorCode::IoError, "Failed to bind/listen on 127.0.0.1");
    }

    sockaddr_in bound{};
#ifdef _WIN32
    int bound_len = sizeof(bound);
#else
    socklen_t bound_len = sizeof(bound);
#endif
    bound_port_.store(::getsockname(sock, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0
                          ? ntohs(bound.sin_port)
                          : port,
                      std::memory_order_release);

    listen_sock_ = from_native(sock);
    max_clients_ = std::max<uint32_t>(max_clients, 1U);
    max_body_bytes_ = std::max<size_t>(max_body_bytes, 64U);
    idle_timeout_ms_ = std::max<uint32_t>(idle_timeout_ms, 50U);
    dispatch_ = std::move(dispatch);
    running_.store(true, std::memory_order_release);
    try {
        accept_thread_ = std::thread([this]() { accept_loop(); });
    } catch (...) {
        running_.store(false, std::memory_order_release);
        close_native_socket(sock);
        listen_sock_ = kInvalidSockHandle;
        bound_port_.store(0U, std::memory_order_release);
#ifdef _WIN32
        WSACleanup();
        wsa_initialized_ = false;
#endif
        return core::Error::make(core::ErrorCode::InternalError,
                                 "Failed to spawn TCP accept thread");
    }
    return core::Result<void>::success();
}

void TcpTransport::stop() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }
    if (listen_sock_ != kInvalidSockHandle) {
        close_native_socket(to_native(listen_sock_));
        listen_sock_ = kInvalidSockHandle;
    }
    std::vector<ClientWorker> workers;
    {
        std::scoped_lock lock(clients_mutex_);
        workers.swap(clients_);
    }
    for (auto& w : workers) {
        if (w.thread.joinable()) {
            w.thread.join();
        }
    }
    bound_port_.store(0U, std::memory_order_release);
#ifdef _WIN32
    if (wsa_initialized_) {
        WSACleanup();
        wsa_initialized_ = false;
    }
#endif
}

void TcpTransport::reap_finished_clients() {
    std::scoped_lock lock(clients_mutex_);
    auto it = clients_.begin();
    while (it != clients_.end()) {
        if (it->done->load(std::memory_order_acquire)) {
            if (it->thread.joinable()) {
                it->thread.join();
            }
            it = clients_.erase(it);
        } else {
            ++it;
        }
    }
}

void TcpTransport::accept_loop() {
    const NativeSocket listen_fd = to_native(listen_sock_);
    while (running_.load(std::memory_order_acquire)) {
        reap_finished_clients();
        if (!poll_readable(listen_fd, 50)) {
            continue;
        }
        sockaddr_in peer{};
#ifdef _WIN32
        int peer_len = sizeof(peer);
#else
        socklen_t peer_len = sizeof(peer);
#endif
        const NativeSocket client =
            ::accept(listen_fd, reinterpret_cast<sockaddr*>(&peer), &peer_len);
        if (client == kInvalidSock) {
            continue;
        }
        if (active_clients_.load(std::memory_order_acquire) >= max_clients_) {
            configure_client_socket(client, 500U);
            send_http_response(client, 503, "Service Unavailable",
                               R"({"error":"Max concurrent clients reached"})");
#ifdef _WIN32
            ::shutdown(client, SD_SEND);
            char drain[256];
            while (poll_readable(client, 20) && ::recv(client, drain, sizeof(drain), 0) > 0) {}
#else
            ::shutdown(client, SHUT_WR);
#endif
            close_native_socket(client);
            continue;
        }
        active_clients_.fetch_add(1U, std::memory_order_acq_rel);
        const uintptr_t sock_handle = from_native(client);
        try {
            auto done_flag = std::make_shared<std::atomic<bool>>(false);
            std::scoped_lock lock(clients_mutex_);
            clients_.reserve(clients_.size() + 1U);
            clients_.push_back(ClientWorker{std::thread([this, sock_handle, done_flag]() {
                                                handle_client(sock_handle);
                                                active_clients_.fetch_sub(
                                                    1U, std::memory_order_acq_rel);
                                                done_flag->store(true, std::memory_order_release);
                                            }),
                                            done_flag});
        } catch (...) {
            active_clients_.fetch_sub(1U, std::memory_order_acq_rel);
            close_native_socket(client);
        }
    }
}

void TcpTransport::handle_client(uintptr_t client_sock) {
    const NativeSocket sock = to_native(client_sock);
    configure_client_socket(sock, idle_timeout_ms_);

    enum class Mode { Unknown, RawLines, Http };
    Mode mode = Mode::Unknown;
    std::string buffer;
    char tmp[4096];
    auto last_activity = std::chrono::steady_clock::now();
    const auto idle_limit = std::chrono::milliseconds(idle_timeout_ms_);

    while (running_.load(std::memory_order_acquire)) {
        if (!poll_readable(sock, 50)) {
            if (std::chrono::steady_clock::now() - last_activity >= idle_limit) {
                break;
            }
            continue;
        }
#ifdef _WIN32
        const int n = ::recv(sock, tmp, sizeof(tmp), 0);
#else
        const ssize_t n = ::recv(sock, tmp, sizeof(tmp), 0);
#endif
        if (n <= 0) {
            break;
        }
        last_activity = std::chrono::steady_clock::now();
        buffer.append(tmp, static_cast<size_t>(n));

        if (mode == Mode::Unknown) {
            const size_t first = buffer.find_first_not_of(" \t\r\n");
            if (first != std::string::npos) {
                mode = (buffer[first] == '{' || buffer[first] == '[') ? Mode::RawLines : Mode::Http;
            } else if (buffer.size() > kMaxHeaderBytes) {
                break;
            }
        }

        if (mode == Mode::RawLines) {
            if (!process_raw_lines(sock, buffer, max_body_bytes_, dispatch_)) {
                break;
            }
            continue;
        }

        if (mode == Mode::Http) {
            const size_t hdr_end = buffer.find("\r\n\r\n");
            if (hdr_end == std::string::npos) {
                if (buffer.size() > kMaxHeaderBytes) {
                    send_http_response(sock, 431, "Request Header Fields Too Large",
                                       R"({"error":"Headers too large"})");
                    break;
                }
                continue;
            }
            process_http_request(sock, buffer, hdr_end, max_body_bytes_, idle_timeout_ms_, running_,
                                 dispatch_);
            break;
        }
    }

    close_native_socket(sock);
}

} // namespace astral::agent_control::detail

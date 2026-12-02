#include "astral/agent_control/server.hpp"

#include "transport_tcp.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <poll.h>
#include <unistd.h>
#endif

namespace astral::agent_control {

namespace {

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

[[nodiscard]] std::string_view trim_ws(std::string_view sv) noexcept {
    while (!sv.empty() &&
           (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1U);
    }
    while (!sv.empty() &&
           (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1U);
    }
    return sv;
}

[[nodiscard]] bool needs_main_thread(const CommandRegistry& registry, const RpcRequest& req) {
    if (req.method == "tools/call") {
        if (const auto* name_val = req.params.find("name"); name_val && name_val->is_string()) {
            return registry.is_main_thread_method(name_val->as_string());
        }
        return false;
    }
    if (req.method == "resources/read") {
        if (const auto* uri_val = req.params.find("uri"); uri_val && uri_val->is_string()) {
            return uri_val->as_string() == "astral://world/entities";
        }
        return false;
    }
    return registry.is_main_thread_method(req.method);
}

[[nodiscard]] bool is_header_line(std::string_view line) noexcept {
    if (line.empty() || line.front() == '{' || line.front() == '[') {
        return false;
    }
    return line.find(':') != std::string_view::npos;
}

[[nodiscard]] bool parse_content_length_line(std::string_view line, size_t& out_len) noexcept {
    if (!starts_with_ci(line, "content-length:")) {
        return false;
    }
    const std::string_view num = trim_ws(line.substr(15U));
    size_t len = 0U;
    const auto [ptr, ec] = std::from_chars(num.data(), num.data() + num.size(), len);
    if (ec != std::errc{} || ptr != num.data() + num.size()) {
        return false;
    }
    out_len = len;
    return true;
}

// Reads a single line capped at max_bytes; drains remainder of oversized lines cleanly.
[[nodiscard]] bool read_line_bounded(std::istream& in, std::string& out, size_t max_bytes,
                                     bool& truncated) {
    out.clear();
    truncated = false;
    char ch = '\0';
    bool got_any = false;
    while (in.get(ch)) {
        got_any = true;
        if (ch == '\n') {
            break;
        }
        if (out.size() < max_bytes) {
            out.push_back(ch);
        } else {
            truncated = true;
        }
    }
    return got_any;
}

#ifdef _WIN32
[[nodiscard]] int read_win32_console_nonblocking(HANDLE h, char* dst, size_t cap,
                                                 const std::atomic<bool>& stop_flag) noexcept {
    while (!stop_flag.load(std::memory_order_acquire)) {
        const DWORD wait = WaitForSingleObject(h, 25U);
        if (wait == WAIT_TIMEOUT) {
            continue;
        }
        if (wait != WAIT_OBJECT_0) {
            return -1;
        }
        INPUT_RECORD recs[16];
        DWORD num_read = 0U;
        if (!PeekConsoleInputA(h, recs, 16U, &num_read) || num_read == 0U) {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            continue;
        }
        bool has_newline = false;
        bool has_non_key = false;
        for (DWORD i = 0U; i < num_read; ++i) {
            if (recs[i].EventType == KEY_EVENT && recs[i].Event.KeyEvent.bKeyDown &&
                (recs[i].Event.KeyEvent.uChar.AsciiChar == '\r' ||
                 recs[i].Event.KeyEvent.uChar.AsciiChar == '\n')) {
                has_newline = true;
            } else if (recs[i].EventType != KEY_EVENT) {
                has_non_key = true;
            }
        }
        if (!has_newline) {
            if (has_non_key) {
                INPUT_RECORD discard{};
                DWORD disc_read = 0U;
                (void)ReadConsoleInputA(h, &discard, 1U, &disc_read);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
            continue;
        }
        DWORD read_bytes = 0U;
        if (!ReadFile(h, dst, static_cast<DWORD>(cap), &read_bytes, nullptr) || read_bytes == 0U) {
            return -1;
        }
        return static_cast<int>(read_bytes);
    }
    return 0;
}
#endif

// Non-blocking / pollable stdin reader so AgentServer::stop() never deadlocks on open stdin.
[[nodiscard]] int read_stdin_nonblocking(char* dst, size_t cap,
                                         const std::atomic<bool>& stop_flag) noexcept {
#ifdef _WIN32
    const HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    if (h == INVALID_HANDLE_VALUE || h == nullptr) {
        return -1;
    }
    const DWORD type = GetFileType(h);
    if (type == FILE_TYPE_CHAR) {
        return read_win32_console_nonblocking(h, dst, cap, stop_flag);
    }
    while (!stop_flag.load(std::memory_order_acquire)) {
        if (type == FILE_TYPE_PIPE) {
            DWORD avail = 0U;
            if (!PeekNamedPipe(h, nullptr, 0U, nullptr, &avail, nullptr)) {
                return -1; // Broken pipe / EOF.
            }
            if (avail == 0U) {
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
                continue;
            }
            DWORD read_bytes = 0U;
            const DWORD want = static_cast<DWORD>(std::min<size_t>(cap, avail));
            if (!ReadFile(h, dst, want, &read_bytes, nullptr) || read_bytes == 0U) {
                return -1;
            }
            return static_cast<int>(read_bytes);
        }
        DWORD read_bytes = 0U;
        if (!ReadFile(h, dst, static_cast<DWORD>(cap), &read_bytes, nullptr) || read_bytes == 0U) {
            return -1;
        }
        return static_cast<int>(read_bytes);
    }
    return 0;
#else
    while (!stop_flag.load(std::memory_order_acquire)) {
        pollfd pfd{};
        pfd.fd = STDIN_FILENO;
        pfd.events = POLLIN;
        const int rc = ::poll(&pfd, 1U, 25);
        if (rc == 0) {
            continue;
        }
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if ((pfd.revents & (POLLIN | POLLHUP)) != 0) {
            const ssize_t n = ::read(STDIN_FILENO, dst, cap);
            return n <= 0 ? -1 : static_cast<int>(n);
        }
        return -1;
    }
    return 0;
#endif
}

// Consumes all complete newline-delimited or Content-Length-framed messages from buf without
// dropping partial frames split across reads. Returns false on fatal protocol/size violation.
[[nodiscard]] bool drain_framed_buffer(std::string& buf, size_t max_bytes,
                                       const std::function<RpcResponse(std::string_view)>& dispatch,
                                       std::ostream& out) {
    constexpr size_t kMaxHeaderBlock = 64U * 1024U;
    while (!buf.empty()) {
        const size_t nl = buf.find('\n');
        if (nl == std::string::npos) {
            return buf.size() <= max_bytes;
        }
        const std::string_view first_line = trim_ws(std::string_view(buf.data(), nl));
        if (first_line.empty()) {
            buf.erase(0U, nl + 1U);
            continue;
        }

        if (is_header_line(first_line)) {
            const size_t crlf = buf.find("\r\n\r\n");
            const size_t lf = buf.find("\n\n");
            size_t sep = std::string::npos;
            size_t sep_len = 0U;
            if (crlf != std::string::npos && (lf == std::string::npos || crlf < lf)) {
                sep = crlf;
                sep_len = 4U;
            } else if (lf != std::string::npos) {
                sep = lf;
                sep_len = 2U;
            }
            if (sep == std::string::npos) {
                return buf.size() <= kMaxHeaderBlock;
            }
            if (sep > kMaxHeaderBlock) {
                return false;
            }
            const std::string_view hdr_block(buf.data(), sep);
            size_t content_len = 0U;
            bool has_len = false;
            size_t pos = 0U;
            while (pos < hdr_block.size()) {
                size_t eol = hdr_block.find('\n', pos);
                if (eol == std::string_view::npos) {
                    eol = hdr_block.size();
                }
                const std::string_view hline = trim_ws(hdr_block.substr(pos, eol - pos));
                if (starts_with_ci(hline, "content-length:")) {
                    has_len = parse_content_length_line(hline, content_len);
                }
                pos = eol + 1U;
            }
            if (!has_len || content_len > max_bytes) {
                return false;
            }
            const size_t body_start = sep + sep_len;
            if (content_len > std::numeric_limits<size_t>::max() - body_start) {
                return false;
            }
            if (buf.size() < body_start + content_len) {
                return true; // Wait for remaining body bytes.
            }
            const RpcResponse resp =
                dispatch(std::string_view(buf.data() + body_start, content_len));
            if (!resp.is_notification_ack) {
                const std::string dumped = dump_rpc_response(resp);
                out << "Content-Length: " << dumped.size() << "\r\n\r\n" << dumped << std::flush;
            }
            buf.erase(0U, body_start + content_len);
            continue;
        }

        if (nl > max_bytes) {
            const RpcResponse err =
                RpcResponse::fail(nullptr, RpcError::make(RpcErrorCode::kInvalidRequest,
                                                          "Request exceeds maximum payload size"));
            out << dump_rpc_response(err) << "\n" << std::flush;
            buf.erase(0U, nl + 1U);
            continue;
        }
        const RpcResponse resp = dispatch(first_line);
        if (!resp.is_notification_ack) {
            out << dump_rpc_response(resp) << "\n" << std::flush;
        }
        buf.erase(0U, nl + 1U);
    }
    return true;
}

} // namespace

struct AgentServer::Impl {
    std::mutex lifecycle_mutex;
    detail::TcpTransport tcp;
    std::atomic<bool> running{false};
    std::atomic<bool> stop_requested{false};
    std::atomic<size_t> max_body_bytes{16U * 1024U * 1024U};
    std::atomic<uint32_t> request_timeout_ms{5000U};
    std::thread stdio_thread;
};

AgentServer::AgentServer()
    : queue_(std::make_unique<AgentCommandQueue>()), impl_(std::make_unique<Impl>()) {
    register_builtin_engine_methods(registry_);
    register_builtin_world_methods(registry_);
}

AgentServer::~AgentServer() {
    stop();
}

core::Result<void> AgentServer::start(const AgentServerConfig& config) {
    std::scoped_lock lock(impl_->lifecycle_mutex);
    if (impl_->running.load(std::memory_order_acquire)) {
        return core::Error::make(core::ErrorCode::AlreadyExists, "AgentServer is already running");
    }
    const size_t safe_max_body = std::max<size_t>(config.max_body_bytes, 64U);
    impl_->max_body_bytes.store(safe_max_body, std::memory_order_release);
    impl_->request_timeout_ms.store(std::max<uint32_t>(config.request_timeout_ms, 10U),
                                    std::memory_order_release);
    impl_->stop_requested.store(false, std::memory_order_release);
    queue_->reset(config.max_pending_requests);
    impl_->running.store(true, std::memory_order_release);

    if (config.enable_tcp) {
        auto res = impl_->tcp.start(
            config.tcp_port, config.max_clients, safe_max_body, config.client_idle_timeout_ms,
            [this](std::string_view body) { return handle_raw_request(body); });
        if (!res) {
            impl_->running.store(false, std::memory_order_release);
            return res;
        }
    }

    if (config.enable_stdio) {
        try {
            impl_->stdio_thread = std::thread([this]() {
                std::string buf;
                char tmp[4096];
                auto dispatch_fn = [this](std::string_view body) {
                    return handle_raw_request(body);
                };
                while (!impl_->stop_requested.load(std::memory_order_acquire)) {
                    const int n = read_stdin_nonblocking(tmp, sizeof(tmp), impl_->stop_requested);
                    if (n <= 0) {
                        break;
                    }
                    buf.append(tmp, static_cast<size_t>(n));
                    const size_t max_bytes = impl_->max_body_bytes.load(std::memory_order_acquire);
                    if (!drain_framed_buffer(buf, max_bytes, dispatch_fn, std::cout)) {
                        break;
                    }
                }
            });
        } catch (...) {
            impl_->tcp.stop();
            impl_->running.store(false, std::memory_order_release);
            return core::Error::make(core::ErrorCode::InternalError,
                                     "Failed to spawn stdio MCP thread");
        }
    }
    return core::Result<void>::success();
}

void AgentServer::stop() {
    std::scoped_lock lock(impl_->lifecycle_mutex);
    if (!impl_->running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    impl_->stop_requested.store(true, std::memory_order_release);
    queue_->shutdown();
    impl_->tcp.stop();
    if (impl_->stdio_thread.joinable()) {
#ifdef _WIN32
        (void)CancelSynchronousIo(static_cast<HANDLE>(impl_->stdio_thread.native_handle()));
#endif
        impl_->stdio_thread.join();
    }
}

bool AgentServer::is_running() const noexcept {
    return impl_->running.load(std::memory_order_acquire);
}

uint16_t AgentServer::bound_tcp_port() const noexcept {
    return impl_->tcp.bound_port();
}

size_t AgentServer::pump_main_thread(world::World& world, const core::TypeRegistry& types,
                                     size_t max_requests) {
    const EngineStatusSnapshot snap = status_.read();
    const RpcContext ctx{&world, &types, &snap, &registry_};
    return queue_->drain(registry_, ctx, max_requests);
}

RpcResponse AgentServer::handle_raw_request(std::string_view json_text) {
    core::JsonValue req_id = nullptr;
    bool has_id = false;
    auto parsed = parse_rpc_request(json_text, &req_id, &has_id);
    if (!parsed) {
        return RpcResponse::fail(has_id ? std::move(req_id) : core::JsonValue(nullptr),
                                 std::move(parsed.error()));
    }
    RpcRequest req = std::move(parsed.value());
    if (!needs_main_thread(registry_, req)) {
        const EngineStatusSnapshot snap = status_.read();
        const RpcContext ctx{nullptr, nullptr, &snap, &registry_};
        return registry_.dispatch(req, ctx);
    }
    const uint32_t timeout_ms = impl_->request_timeout_ms.load(std::memory_order_acquire);
    return queue_->submit(std::move(req), timeout_ms);
}

std::vector<RpcResponse> AgentServer::execute_script_lines(std::string_view jsonl,
                                                           world::World& world,
                                                           const core::TypeRegistry& types) {
    std::vector<RpcResponse> responses;
    size_t pos = 0U;
    while (pos < jsonl.size()) {
        size_t end = jsonl.find('\n', pos);
        if (end == std::string_view::npos) {
            end = jsonl.size();
        }
        const std::string_view line = trim_ws(jsonl.substr(pos, end - pos));
        pos = end + 1U;
        if (line.empty() || line.starts_with("//") || line.starts_with("#")) {
            continue;
        }
        core::JsonValue req_id = nullptr;
        bool has_id = false;
        auto parsed = parse_rpc_request(line, &req_id, &has_id);
        if (!parsed) {
            responses.push_back(RpcResponse::fail(
                has_id ? std::move(req_id) : core::JsonValue(nullptr), std::move(parsed.error())));
            continue;
        }
        const EngineStatusSnapshot snap = status_.read();
        const RpcContext ctx{&world, &types, &snap, &registry_};
        RpcResponse resp = registry_.dispatch(parsed.value(), ctx);
        if (!resp.is_notification_ack) {
            responses.push_back(std::move(resp));
        }
    }
    return responses;
}

core::Result<std::vector<RpcResponse>>
AgentServer::execute_script_file(std::string_view file_path, world::World& world,
                                 const core::TypeRegistry& types) {
    std::ifstream ifs(std::string(file_path), std::ios::binary);
    if (!ifs) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "Cannot open agent script: " + std::string(file_path));
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return execute_script_lines(ss.str(), world, types);
}

void AgentServer::serve_stream_blocking(std::istream& in, std::ostream& out) {
    std::string line;
    const size_t max_bytes = impl_->max_body_bytes.load(std::memory_order_acquire);
    constexpr size_t kMaxHeaderLine = 8192U;

    while (true) {
        bool truncated = false;
        if (!read_line_bounded(in, line, max_bytes, truncated)) {
            break;
        }
        if (truncated) {
            const RpcResponse err =
                RpcResponse::fail(nullptr, RpcError::make(RpcErrorCode::kInvalidRequest,
                                                          "Request exceeds maximum payload size"));
            out << dump_rpc_response(err) << "\n" << std::flush;
            continue;
        }
        const std::string_view trimmed = trim_ws(line);
        if (trimmed.empty()) {
            continue;
        }

        // Framing 1: Content-Length LSP/MCP header block (arbitrary header order supported).
        if (is_header_line(trimmed)) {
            size_t content_len = 0U;
            bool has_len = parse_content_length_line(trimmed, content_len);
            bool header_ok = true;
            while (true) {
                bool hdr_trunc = false;
                if (!read_line_bounded(in, line, kMaxHeaderLine, hdr_trunc) || hdr_trunc) {
                    header_ok = false;
                    break;
                }
                const std::string_view hdr = trim_ws(line);
                if (hdr.empty()) {
                    break;
                }
                if (starts_with_ci(hdr, "content-length:")) {
                    has_len = parse_content_length_line(hdr, content_len);
                }
            }
            const size_t max_stream =
                static_cast<size_t>(std::numeric_limits<std::streamsize>::max());
            if (!header_ok || !has_len || content_len > max_bytes || content_len > max_stream ||
                in.fail()) {
                break;
            }
            std::string body(content_len, '\0');
            if (!in.read(body.data(), static_cast<std::streamsize>(content_len))) {
                break;
            }
            const RpcResponse resp = handle_raw_request(body);
            if (!resp.is_notification_ack) {
                const std::string dumped = dump_rpc_response(resp);
                out << "Content-Length: " << dumped.size() << "\r\n\r\n" << dumped << std::flush;
            }
            continue;
        }

        // Framing 2: Modern MCP newline-delimited JSON-RPC.
        const RpcResponse resp = handle_raw_request(trimmed);
        if (!resp.is_notification_ack) {
            out << dump_rpc_response(resp) << "\n" << std::flush;
        }
    }
}

} // namespace astral::agent_control

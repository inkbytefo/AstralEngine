#pragma once

#include "astral/core/reflect.hpp"
#include "astral/core/result.hpp"
#include "astral/core/visitor.hpp"
#include "astral/world/world.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace astral::agent_control {

struct EngineStatusSnapshot;
class CommandRegistry;

// Standard JSON-RPC 2.0 & AstralEngine domain error codes (ADR-014).
struct RpcErrorCode {
    static constexpr int32_t kParseError = -32700;
    static constexpr int32_t kInvalidRequest = -32600;
    static constexpr int32_t kMethodNotFound = -32601;
    static constexpr int32_t kInvalidParams = -32602;
    static constexpr int32_t kInternalError = -32603;

    static constexpr int32_t kNotFound = -32001;
    static constexpr int32_t kQueueFull = -32002;
    static constexpr int32_t kTimeout = -32003;
    static constexpr int32_t kNotReady = -32004;
};

struct RpcError {
    int32_t code = RpcErrorCode::kInternalError;
    std::string message;
    core::JsonValue data = nullptr;

    [[nodiscard]] static RpcError make(int32_t c, std::string msg,
                                       core::JsonValue extra = nullptr) {
        return RpcError{c, std::move(msg), std::move(extra)};
    }
};

struct RpcRequest {
    core::JsonValue id = nullptr;
    std::string method;
    core::JsonValue params = core::JsonValue::Object{};
    bool has_id = false;
};

struct RpcResponse {
    core::JsonValue id = nullptr;
    core::JsonValue result = nullptr;
    RpcError error{};
    bool is_error = false;
    bool is_notification_ack = false;

    [[nodiscard]] static RpcResponse ok(core::JsonValue req_id, core::JsonValue res) {
        RpcResponse r;
        r.id = std::move(req_id);
        r.result = std::move(res);
        r.is_error = false;
        return r;
    }

    [[nodiscard]] static RpcResponse fail(core::JsonValue req_id, RpcError err) {
        RpcResponse r;
        r.id = std::move(req_id);
        r.error = std::move(err);
        r.is_error = true;
        return r;
    }

    [[nodiscard]] static RpcResponse notification_ack() noexcept {
        RpcResponse r;
        r.is_notification_ack = true;
        return r;
    }
};

struct MethodSpec {
    std::string name;
    std::string description;
    core::JsonValue input_schema = core::JsonValue::Object{};
    bool main_thread = true;
};

struct RpcContext {
    world::World* world = nullptr;
    const core::TypeRegistry* types = nullptr;
    const EngineStatusSnapshot* status = nullptr;
    const CommandRegistry* registry = nullptr;
};

using MethodHandler = std::function<core::Result<core::JsonValue, RpcError>(
    const core::JsonValue& params, const RpcContext& ctx)>;

[[nodiscard]] core::Result<RpcRequest, RpcError>
parse_rpc_request(std::string_view json_text, core::JsonValue* out_id = nullptr,
                  bool* out_has_id = nullptr);
[[nodiscard]] core::Result<RpcRequest, RpcError> parse_rpc_value(const core::JsonValue& value,
                                                                 core::JsonValue* out_id = nullptr,
                                                                 bool* out_has_id = nullptr);
[[nodiscard]] core::JsonValue serialize_rpc_response(const RpcResponse& response);
[[nodiscard]] std::string dump_rpc_response(const RpcResponse& response, bool pretty = false);

} // namespace astral::agent_control

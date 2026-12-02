#include "astral/agent_control/protocol.hpp"

namespace astral::agent_control {

namespace {

[[nodiscard]] bool is_valid_id(const core::JsonValue& val) noexcept {
    return val.is_string() || val.is_number() || val.is_null();
}

} // namespace

core::Result<RpcRequest, RpcError> parse_rpc_value(const core::JsonValue& value,
                                                   core::JsonValue* out_id, bool* out_has_id) {
    if (out_id) {
        *out_id = nullptr;
    }
    if (out_has_id) {
        *out_has_id = false;
    }

    const auto* obj = value.as_object();
    if (!obj) {
        return RpcError::make(RpcErrorCode::kInvalidRequest,
                              "JSON-RPC request must be a JSON object");
    }

    // Parse 'id' first so valid IDs are preserved in -32600/-32602 error responses (RFC/Spec §5).
    RpcRequest req;
    if (const auto* id_val = value.find("id")) {
        if (!is_valid_id(*id_val)) {
            return RpcError::make(RpcErrorCode::kInvalidRequest,
                                  "'id' must be a string, number, or null");
        }
        req.id = *id_val;
        req.has_id = true;
        if (out_id) {
            *out_id = *id_val;
        }
        if (out_has_id) {
            *out_has_id = true;
        }
    }

    const auto* version = value.find("jsonrpc");
    if (!version || !version->is_string() || version->as_string() != "2.0") {
        return RpcError::make(RpcErrorCode::kInvalidRequest,
                              "Missing or invalid 'jsonrpc': \"2.0\"");
    }

    const auto* method = value.find("method");
    if (!method || !method->is_string() || method->as_string().empty()) {
        return RpcError::make(RpcErrorCode::kInvalidRequest, "Missing or invalid 'method' string");
    }
    req.method = std::string(method->as_string());

    if (const auto* params_val = value.find("params")) {
        if (!params_val->is_object() && !params_val->is_array()) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'params' must be a JSON object or array");
        }
        req.params = *params_val;
    }

    return req;
}

core::Result<RpcRequest, RpcError> parse_rpc_request(std::string_view json_text,
                                                     core::JsonValue* out_id, bool* out_has_id) {
    if (out_id) {
        *out_id = nullptr;
    }
    if (out_has_id) {
        *out_has_id = false;
    }
    auto parsed = core::parse_json(json_text);
    if (!parsed) {
        return RpcError::make(RpcErrorCode::kParseError,
                              "JSON parse error: " + parsed.error().message);
    }
    return parse_rpc_value(parsed.value(), out_id, out_has_id);
}

core::JsonValue serialize_rpc_response(const RpcResponse& response) {
    core::JsonValue::Object obj;
    obj.emplace("jsonrpc", core::JsonValue("2.0"));
    obj.emplace("id", response.id);

    if (response.is_error) {
        core::JsonValue::Object err_obj;
        err_obj.emplace("code", core::JsonValue(response.error.code));
        err_obj.emplace("message", core::JsonValue(response.error.message));
        if (!response.error.data.is_null()) {
            err_obj.emplace("data", response.error.data);
        }
        obj.emplace("error", core::JsonValue(std::move(err_obj)));
    } else {
        obj.emplace("result", response.result);
    }
    return core::JsonValue(std::move(obj));
}

std::string dump_rpc_response(const RpcResponse& response, bool pretty) {
    return core::dump_json(serialize_rpc_response(response), pretty);
}

} // namespace astral::agent_control

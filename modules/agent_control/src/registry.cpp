#include "astral/agent_control/registry.hpp"

#include "astral/agent_control/status.hpp"

#include <algorithm>
#include <exception>

namespace astral::agent_control {

namespace {

[[nodiscard]] core::JsonValue make_empty_schema() {
    core::JsonValue::Object schema;
    schema.emplace("type", core::JsonValue("object"));
    schema.emplace("properties", core::JsonValue::Object{});
    return core::JsonValue(std::move(schema));
}

[[nodiscard]] std::string to_mcp_tool_name(std::string_view method) {
    std::string out(method);
    std::replace(out.begin(), out.end(), '.', '_');
    return out;
}

} // namespace

uint64_t CommandRegistry::register_method_with_id(MethodSpec spec, MethodHandler handler) {
    if (spec.name.empty() || !handler) {
        return 0U;
    }
    if (!spec.input_schema.is_object() || spec.input_schema.as_object()->empty()) {
        spec.input_schema = make_empty_schema();
    }
    std::scoped_lock lock(mutex_);
    const uint64_t reg_id = next_registration_id_++;
    std::string key = spec.name;
    methods_.insert_or_assign(std::move(key), Entry{std::move(spec), std::move(handler), reg_id});
    return reg_id;
}

void CommandRegistry::register_method(MethodSpec spec, MethodHandler handler) {
    (void)register_method_with_id(std::move(spec), std::move(handler));
}

bool CommandRegistry::unregister_method(std::string_view name) {
    std::scoped_lock lock(mutex_);
    const auto it = methods_.find(name);
    if (it == methods_.end()) {
        return false;
    }
    methods_.erase(it);
    return true;
}

bool CommandRegistry::unregister_method_if_id(std::string_view name, uint64_t registration_id) {
    if (registration_id == 0U) {
        return false;
    }
    std::scoped_lock lock(mutex_);
    const auto it = methods_.find(name);
    if (it == methods_.end() || it->second.registration_id != registration_id) {
        return false;
    }
    methods_.erase(it);
    return true;
}

bool CommandRegistry::has_method(std::string_view name) const {
    std::scoped_lock lock(mutex_);
    return methods_.find(name) != methods_.end();
}

bool CommandRegistry::is_main_thread_method(std::string_view name) const {
    if (name == "initialize" || name == "notifications/initialized" || name == "ping" ||
        name == "tools/list" || name == "resources/list") {
        return false;
    }
    std::scoped_lock lock(mutex_);
    if (const auto it = methods_.find(name); it != methods_.end()) {
        return it->second.spec.main_thread;
    }
    for (const auto& [k, entry] : methods_) {
        if (to_mcp_tool_name(k) == name) {
            return entry.spec.main_thread;
        }
    }
    return false;
}

std::vector<MethodSpec> CommandRegistry::list_methods() const {
    std::vector<MethodSpec> out;
    {
        std::scoped_lock lock(mutex_);
        out.reserve(methods_.size());
        for (const auto& [k, entry] : methods_) {
            (void)k;
            out.push_back(entry.spec);
        }
    }
    std::sort(out.begin(), out.end(),
              [](const MethodSpec& a, const MethodSpec& b) { return a.name < b.name; });
    return out;
}

bool CommandRegistry::find_entry(std::string_view name, Entry& out) const {
    std::scoped_lock lock(mutex_);
    if (const auto it = methods_.find(name); it != methods_.end()) {
        out = it->second;
        return true;
    }
    for (const auto& [k, entry] : methods_) {
        if (to_mcp_tool_name(k) == name) {
            out = entry;
            return true;
        }
    }
    return false;
}

RpcResponse CommandRegistry::handle_mcp_initialize(const RpcRequest& req) const {
    core::JsonValue::Object caps;
    caps.emplace("tools", core::JsonValue::Object{});
    caps.emplace("resources", core::JsonValue::Object{});

    core::JsonValue::Object info;
    info.emplace("name", core::JsonValue("astral-engine"));
    info.emplace("version", core::JsonValue("4.0.0"));

    core::JsonValue::Object res;
    res.emplace("protocolVersion", core::JsonValue("2024-11-05"));
    res.emplace("capabilities", core::JsonValue(std::move(caps)));
    res.emplace("serverInfo", core::JsonValue(std::move(info)));
    return RpcResponse::ok(req.id, core::JsonValue(std::move(res)));
}

RpcResponse CommandRegistry::handle_mcp_tools_list(const RpcRequest& req) const {
    core::JsonValue::Array tools;
    for (const MethodSpec& spec : list_methods()) {
        core::JsonValue::Object tool;
        tool.emplace("name", core::JsonValue(spec.name));
        tool.emplace("description", core::JsonValue(spec.description));
        tool.emplace("inputSchema", spec.input_schema);
        tools.emplace_back(std::move(tool));
    }
    core::JsonValue::Object res;
    res.emplace("tools", core::JsonValue(std::move(tools)));
    return RpcResponse::ok(req.id, core::JsonValue(std::move(res)));
}

RpcResponse CommandRegistry::handle_mcp_tools_call(const RpcRequest& req, const RpcContext& ctx,
                                                   const Entry* preloaded) const {
    const auto* name_val = req.params.find("name");
    if (!name_val || !name_val->is_string() || name_val->as_string().empty()) {
        return RpcResponse::fail(
            req.id, RpcError::make(RpcErrorCode::kInvalidParams, "tools/call requires 'name'"));
    }

    Entry entry;
    if (preloaded != nullptr) {
        entry = *preloaded;
    } else if (!find_entry(name_val->as_string(), entry)) {
        return RpcResponse::fail(
            req.id, RpcError::make(RpcErrorCode::kMethodNotFound,
                                   "Unknown tool: " + std::string(name_val->as_string())));
    }

    core::JsonValue args = core::JsonValue::Object{};
    if (const auto* arg_val = req.params.find("arguments")) {
        if (!arg_val->is_null()) {
            if (!arg_val->is_object()) {
                return RpcResponse::fail(req.id, RpcError::make(RpcErrorCode::kInvalidParams,
                                                                "'arguments' must be an object"));
            }
            args = *arg_val;
        }
    }

    core::Result<core::JsonValue, RpcError> call_res =
        RpcError::make(RpcErrorCode::kInternalError, "Unhandled error");
    try {
        call_res = entry.handler(args, ctx);
    } catch (const std::exception& ex) {
        call_res = RpcError::make(RpcErrorCode::kInternalError, ex.what());
    } catch (...) {
        call_res = RpcError::make(RpcErrorCode::kInternalError, "Unknown exception");
    }

    core::JsonValue::Array content;
    core::JsonValue::Object item;
    item.emplace("type", core::JsonValue("text"));

    core::JsonValue::Object wrapper;
    if (call_res) {
        item.emplace("text", core::JsonValue(core::dump_json(call_res.value())));
        content.emplace_back(std::move(item));
        wrapper.emplace("content", core::JsonValue(std::move(content)));
        wrapper.emplace("structuredContent", std::move(call_res.value()));
        wrapper.emplace("isError", core::JsonValue(false));
    } else {
        core::JsonValue::Object err_payload;
        err_payload.emplace("code", core::JsonValue(call_res.error().code));
        err_payload.emplace("message", core::JsonValue(call_res.error().message));
        if (!call_res.error().data.is_null()) {
            err_payload.emplace("data", call_res.error().data);
        }
        item.emplace("text", core::JsonValue(core::dump_json(core::JsonValue(err_payload))));
        content.emplace_back(std::move(item));
        wrapper.emplace("content", core::JsonValue(std::move(content)));
        wrapper.emplace("isError", core::JsonValue(true));
    }
    return RpcResponse::ok(req.id, core::JsonValue(std::move(wrapper)));
}

RpcResponse CommandRegistry::handle_mcp_resources_list(const RpcRequest& req) const {
    core::JsonValue::Array resources;
    auto add_res = [&](std::string uri, std::string name, std::string desc) {
        core::JsonValue::Object r;
        r.emplace("uri", core::JsonValue(std::move(uri)));
        r.emplace("name", core::JsonValue(std::move(name)));
        r.emplace("description", core::JsonValue(std::move(desc)));
        r.emplace("mimeType", core::JsonValue("application/json"));
        resources.emplace_back(std::move(r));
    };
    add_res("astral://engine/status", "Engine Status",
            "Live frame index, FPS, entity count, and validation error snapshot.");
    add_res("astral://world/entities", "World Entities",
            "Snapshot of all live entities and attached component names.");

    core::JsonValue::Object out;
    out.emplace("resources", core::JsonValue(std::move(resources)));
    return RpcResponse::ok(req.id, core::JsonValue(std::move(out)));
}

RpcResponse CommandRegistry::handle_mcp_resources_read(const RpcRequest& req, const RpcContext& ctx,
                                                       const Entry* preloaded) const {
    const auto* uri_val = req.params.find("uri");
    if (!uri_val || !uri_val->is_string() || uri_val->as_string().empty()) {
        return RpcResponse::fail(
            req.id, RpcError::make(RpcErrorCode::kInvalidParams, "resources/read requires 'uri'"));
    }
    const std::string_view uri = uri_val->as_string();
    std::string_view mapped_method;
    if (uri == "astral://engine/status") {
        mapped_method = "engine.status";
    } else if (uri == "astral://world/entities") {
        mapped_method = "world.list_entities";
    } else {
        return RpcResponse::fail(
            req.id,
            RpcError::make(RpcErrorCode::kNotFound, "Unknown resource URI: " + std::string(uri)));
    }
    Entry entry;
    if (preloaded != nullptr) {
        entry = *preloaded;
    } else if (!find_entry(mapped_method, entry)) {
        return RpcResponse::fail(
            req.id, RpcError::make(RpcErrorCode::kNotReady, "Backing method unavailable"));
    }
    core::Result<core::JsonValue, RpcError> res =
        RpcError::make(RpcErrorCode::kInternalError, "Unhandled error");
    try {
        res = entry.handler(core::JsonValue::Object{}, ctx);
    } catch (const std::exception& ex) {
        res = RpcError::make(RpcErrorCode::kInternalError, ex.what());
    } catch (...) {
        res = RpcError::make(RpcErrorCode::kInternalError, "Unknown exception");
    }
    if (!res) {
        return RpcResponse::fail(req.id, std::move(res.error()));
    }
    core::JsonValue::Object content_item;
    content_item.emplace("uri", core::JsonValue(uri));
    content_item.emplace("mimeType", core::JsonValue("application/json"));
    content_item.emplace("text", core::JsonValue(core::dump_json(res.value())));

    core::JsonValue::Array contents;
    contents.emplace_back(std::move(content_item));
    core::JsonValue::Object out;
    out.emplace("contents", core::JsonValue(std::move(contents)));
    return RpcResponse::ok(req.id, core::JsonValue(std::move(out)));
}

RpcResponse CommandRegistry::dispatch_direct_entry(const RpcRequest& request, const RpcContext& ctx,
                                                   const Entry& entry) const {
    try {
        auto result = entry.handler(request.params, ctx);
        if (!request.has_id) {
            return RpcResponse::notification_ack();
        }
        if (!result) {
            return RpcResponse::fail(request.id, std::move(result.error()));
        }
        return RpcResponse::ok(request.id, std::move(result.value()));
    } catch (const std::exception& ex) {
        if (!request.has_id) {
            return RpcResponse::notification_ack();
        }
        return RpcResponse::fail(request.id,
                                 RpcError::make(RpcErrorCode::kInternalError, ex.what()));
    } catch (...) {
        if (!request.has_id) {
            return RpcResponse::notification_ack();
        }
        return RpcResponse::fail(request.id,
                                 RpcError::make(RpcErrorCode::kInternalError, "Unknown exception"));
    }
}

bool CommandRegistry::try_dispatch_tools_call_off_thread(const RpcRequest& request,
                                                         const RpcContext& ctx,
                                                         RpcResponse& out_response) const {
    const auto* name_val = request.params.find("name");
    if (!name_val || !name_val->is_string() || name_val->as_string().empty()) {
        out_response =
            request.has_id
                ? RpcResponse::fail(request.id, RpcError::make(RpcErrorCode::kInvalidParams,
                                                               "tools/call requires string 'name'"))
                : RpcResponse::notification_ack();
        return true;
    }
    Entry entry;
    if (!find_entry(name_val->as_string(), entry)) {
        out_response = request.has_id
                           ? RpcResponse::fail(
                                 request.id, RpcError::make(RpcErrorCode::kMethodNotFound,
                                                            "Unknown tool: " +
                                                                std::string(name_val->as_string())))
                           : RpcResponse::notification_ack();
        return true;
    }
    if (entry.spec.main_thread) {
        return false;
    }
    RpcResponse resp = handle_mcp_tools_call(request, ctx, &entry);
    out_response = request.has_id ? std::move(resp) : RpcResponse::notification_ack();
    return true;
}

bool CommandRegistry::try_dispatch_resources_read_off_thread(const RpcRequest& request,
                                                             const RpcContext& ctx,
                                                             RpcResponse& out_response) const {
    const auto* uri_val = request.params.find("uri");
    if (!uri_val || !uri_val->is_string() || uri_val->as_string().empty()) {
        out_response =
            request.has_id
                ? RpcResponse::fail(request.id, RpcError::make(RpcErrorCode::kInvalidParams,
                                                               "resources/read requires 'uri'"))
                : RpcResponse::notification_ack();
        return true;
    }
    const std::string_view uri = uri_val->as_string();
    std::string_view mapped;
    if (uri == "astral://engine/status") {
        mapped = "engine.status";
    } else if (uri == "astral://world/entities") {
        mapped = "world.list_entities";
    } else {
        out_response = request.has_id
                           ? RpcResponse::fail(request.id, RpcError::make(RpcErrorCode::kNotFound,
                                                                          "Unknown resource URI: " +
                                                                              std::string(uri)))
                           : RpcResponse::notification_ack();
        return true;
    }
    Entry entry;
    if (!find_entry(mapped, entry)) {
        out_response =
            request.has_id
                ? RpcResponse::fail(request.id, RpcError::make(RpcErrorCode::kNotReady,
                                                               "Backing method unavailable"))
                : RpcResponse::notification_ack();
        return true;
    }
    if (entry.spec.main_thread) {
        return false;
    }
    RpcResponse resp = handle_mcp_resources_read(request, ctx, &entry);
    out_response = request.has_id ? std::move(resp) : RpcResponse::notification_ack();
    return true;
}

bool CommandRegistry::try_dispatch_off_thread(const RpcRequest& request, const RpcContext& ctx,
                                              RpcResponse& out_response) const {
    if (request.method == "notifications/initialized" || request.method == "initialize" ||
        request.method == "ping" || request.method == "tools/list" ||
        request.method == "resources/list") {
        out_response = dispatch(request, ctx);
        return true;
    }
    if (request.method == "tools/call") {
        return try_dispatch_tools_call_off_thread(request, ctx, out_response);
    }
    if (request.method == "resources/read") {
        return try_dispatch_resources_read_off_thread(request, ctx, out_response);
    }

    Entry entry;
    if (!find_entry(request.method, entry)) {
        out_response = request.has_id
                           ? RpcResponse::fail(
                                 request.id, RpcError::make(RpcErrorCode::kMethodNotFound,
                                                            "Method not found: " + request.method))
                           : RpcResponse::notification_ack();
        return true;
    }
    if (entry.spec.main_thread) {
        return false;
    }
    out_response = dispatch_direct_entry(request, ctx, entry);
    return true;
}

RpcResponse CommandRegistry::dispatch(const RpcRequest& request, const RpcContext& ctx) const {
    if (request.method == "notifications/initialized") {
        return RpcResponse::notification_ack();
    }
    if (request.method == "initialize") {
        return request.has_id ? handle_mcp_initialize(request) : RpcResponse::notification_ack();
    }
    if (request.method == "ping") {
        return request.has_id ? RpcResponse::ok(request.id, core::JsonValue::Object{})
                              : RpcResponse::notification_ack();
    }
    if (request.method == "tools/list") {
        return request.has_id ? handle_mcp_tools_list(request) : RpcResponse::notification_ack();
    }
    if (request.method == "tools/call") {
        RpcResponse resp = handle_mcp_tools_call(request, ctx);
        return request.has_id ? resp : RpcResponse::notification_ack();
    }
    if (request.method == "resources/list") {
        return request.has_id ? handle_mcp_resources_list(request)
                              : RpcResponse::notification_ack();
    }
    if (request.method == "resources/read") {
        RpcResponse resp = handle_mcp_resources_read(request, ctx);
        return request.has_id ? resp : RpcResponse::notification_ack();
    }

    Entry entry;
    if (!find_entry(request.method, entry)) {
        if (!request.has_id) {
            return RpcResponse::notification_ack();
        }
        return RpcResponse::fail(request.id, RpcError::make(RpcErrorCode::kMethodNotFound,
                                                            "Method not found: " + request.method));
    }
    return dispatch_direct_entry(request, ctx, entry);
}

void register_builtin_engine_methods(CommandRegistry& registry) {
    registry.register_method(
        MethodSpec{.name = "engine.ping",
                   .description = "Health check; responds immediately without blocking main loop.",
                   .main_thread = false},
        [](const core::JsonValue&, const RpcContext&) -> core::Result<core::JsonValue, RpcError> {
            core::JsonValue::Object out;
            out.emplace("pong", core::JsonValue(true));
            return core::JsonValue(std::move(out));
        });

    registry.register_method(
        MethodSpec{.name = "engine.info",
                   .description = "Returns static engine metadata and protocol capabilities.",
                   .main_thread = false},
        [](const core::JsonValue&,
           const RpcContext& ctx) -> core::Result<core::JsonValue, RpcError> {
            core::JsonValue::Object out;
            out.emplace("engine", core::JsonValue("AstralEngine"));
            out.emplace("version",
                        core::JsonValue(ctx.status ? ctx.status->engine_version : "4.0.0"));
            out.emplace("protocol", core::JsonValue("jsonrpc-2.0+mcp"));
            out.emplace("headless", core::JsonValue(ctx.status ? ctx.status->is_headless : false));
            return core::JsonValue(std::move(out));
        });

    registry.register_method(
        MethodSpec{.name = "engine.status",
                   .description =
                       "Returns the latest frame snapshot without stalling on the main thread.",
                   .main_thread = false},
        [](const core::JsonValue&,
           const RpcContext& ctx) -> core::Result<core::JsonValue, RpcError> {
            const EngineStatusSnapshot snap = ctx.status ? *ctx.status : EngineStatusSnapshot{};
            core::JsonValue::Object out;
            out.emplace("frame_index", core::JsonValue(static_cast<int64_t>(snap.frame_index)));
            out.emplace("fps", core::JsonValue(snap.fps));
            out.emplace("frame_ms", core::JsonValue(snap.frame_ms));
            out.emplace("entity_count", core::JsonValue(snap.entity_count));
            out.emplace("validation_errors", core::JsonValue(snap.validation_errors));
            out.emplace("loading_progress", core::JsonValue(snap.loading_progress));
            out.emplace("is_paused", core::JsonValue(snap.is_paused));
            out.emplace("is_headless", core::JsonValue(snap.is_headless));
            out.emplace("active_scene", core::JsonValue(snap.active_scene));
            return core::JsonValue(std::move(out));
        });

    registry.register_method(
        MethodSpec{.name = "engine.list_methods",
                   .description = "Lists all registered RPC methods with JSON Schemas.",
                   .main_thread = false},
        [](const core::JsonValue&,
           const RpcContext& ctx) -> core::Result<core::JsonValue, RpcError> {
            core::JsonValue::Array arr;
            if (ctx.registry) {
                for (const MethodSpec& spec : ctx.registry->list_methods()) {
                    core::JsonValue::Object item;
                    item.emplace("name", core::JsonValue(spec.name));
                    item.emplace("description", core::JsonValue(spec.description));
                    item.emplace("main_thread", core::JsonValue(spec.main_thread));
                    item.emplace("input_schema", spec.input_schema);
                    arr.emplace_back(std::move(item));
                }
            }
            core::JsonValue::Object out;
            out.emplace("methods", core::JsonValue(std::move(arr)));
            return core::JsonValue(std::move(out));
        });
}

} // namespace astral::agent_control

#include "app_rpc.hpp"

#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

namespace astral::app::detail {

namespace {

[[nodiscard]] platform::KeyCode parse_key_name(std::string_view name) noexcept {
    using K = platform::KeyCode;
    if (name.size() == 1U) {
        const char c = name[0];
        if (c >= 'A' && c <= 'Z') {
            return static_cast<K>(static_cast<uint16_t>(K::A) + static_cast<uint16_t>(c - 'A'));
        }
        if (c >= 'a' && c <= 'z') {
            return static_cast<K>(static_cast<uint16_t>(K::A) + static_cast<uint16_t>(c - 'a'));
        }
        if (c >= '0' && c <= '9') {
            return static_cast<K>(static_cast<uint16_t>(K::Num0) + static_cast<uint16_t>(c - '0'));
        }
    }
    struct Entry {
        std::string_view name;
        K code;
    };
    static constexpr Entry kTable[] = {
        {"Num0", K::Num0},
        {"Num1", K::Num1},
        {"Num2", K::Num2},
        {"Num3", K::Num3},
        {"Num4", K::Num4},
        {"Num5", K::Num5},
        {"Num6", K::Num6},
        {"Num7", K::Num7},
        {"Num8", K::Num8},
        {"Num9", K::Num9},
        {"Space", K::Space},
        {"Enter", K::Enter},
        {"Escape", K::Escape},
        {"Tab", K::Tab},
        {"Backspace", K::Backspace},
        {"LeftShift", K::LeftShift},
        {"RightShift", K::RightShift},
        {"LeftCtrl", K::LeftCtrl},
        {"RightCtrl", K::RightCtrl},
        {"LeftAlt", K::LeftAlt},
        {"RightAlt", K::RightAlt},
        {"Up", K::Up},
        {"Down", K::Down},
        {"Left", K::Left},
        {"Right", K::Right},
        {"F1", K::F1},
        {"F2", K::F2},
        {"F3", K::F3},
        {"F4", K::F4},
        {"F5", K::F5},
        {"F6", K::F6},
        {"F7", K::F7},
        {"F8", K::F8},
        {"F9", K::F9},
        {"F10", K::F10},
        {"F11", K::F11},
        {"F12", K::F12},
    };
    for (const auto& e : kTable) {
        if (e.name == name) {
            return e.code;
        }
    }
    return K::Unknown;
}

[[nodiscard]] core::JsonValue
make_schema(std::initializer_list<std::pair<const char*, const char*>> props,
            std::initializer_list<const char*> req = {}) {
    core::JsonValue::Object p_obj;
    for (const auto& [k, t] : props) {
        core::JsonValue::Object f;
        f.emplace("type", core::JsonValue(t));
        p_obj.emplace(k, core::JsonValue(std::move(f)));
    }
    core::JsonValue::Object schema;
    schema.emplace("type", core::JsonValue("object"));
    schema.emplace("properties", core::JsonValue(std::move(p_obj)));
    if (req.size() > 0U) {
        core::JsonValue::Array req_arr;
        for (const char* r : req) {
            req_arr.emplace_back(r);
        }
        schema.emplace("required", core::JsonValue(std::move(req_arr)));
    }
    return core::JsonValue(std::move(schema));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_step(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    int64_t frames = 1;
    if (const auto* f = params.find("frames")) {
        if (!f->is_int() || f->as_int() < 1 || f->as_int() > 1000) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'frames' must be an integer in [1, 1000]");
        }
        frames = f->as_int();
    }
    double step_dt = -1.0;
    if (const auto* dt = params.find("fixed_dt")) {
        if (!dt->is_number() || !std::isfinite(dt->as_double()) || dt->as_double() <= 0.0 ||
            dt->as_double() > 1.0) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'fixed_dt' must be a finite number in (0, 1.0]");
        }
        step_dt = dt->as_double();
    }
    const uint32_t stepped = hooks.step_frames(static_cast<uint32_t>(frames), step_dt);
    core::JsonValue::Object out;
    out.emplace("frames_stepped", core::JsonValue(stepped));
    out.emplace("frame_index", core::JsonValue(static_cast<int64_t>(hooks.get_frame_index())));
    out.emplace("elapsed_seconds", core::JsonValue(hooks.get_elapsed_seconds()));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_inject_action(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.input) {
        return RpcError::make(RpcErrorCode::kNotReady, "InputState is not available");
    }
    const auto* act = params.find("action");
    if (!act || !act->is_string() || act->as_string().empty()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "Missing non-empty 'action' string");
    }
    bool pressed = true;
    if (const auto* p = params.find("pressed")) {
        if (!p->is_bool()) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'pressed' must be a boolean");
        }
        pressed = p->as_bool();
    }
    float value = pressed ? 1.0f : 0.0f;
    if (const auto* v = params.find("value")) {
        if (!v->is_number() || !std::isfinite(v->as_double()) ||
            std::abs(v->as_double()) > static_cast<double>(std::numeric_limits<float>::max())) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'value' must be a finite float");
        }
        value = static_cast<float>(v->as_double());
    }
    if (const auto* ex = params.find("exclusive")) {
        if (!ex->is_bool()) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'exclusive' must be a boolean");
        }
        hooks.input->set_exclusive_synthetic_input(ex->as_bool());
    }
    hooks.input->inject_action(act->as_string(), value, pressed);
    core::JsonValue::Object out;
    out.emplace("ok", core::JsonValue(true));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_inject_key(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.input) {
        return RpcError::make(RpcErrorCode::kNotReady, "InputState is not available");
    }
    const auto* key_val = params.find("key");
    const auto* pressed_val = params.find("pressed");
    if (!key_val || !key_val->is_string() || !pressed_val || !pressed_val->is_bool()) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Requires 'key' string and 'pressed' boolean");
    }
    const platform::KeyCode kc = parse_key_name(key_val->as_string());
    if (kc == platform::KeyCode::Unknown) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Unknown key name: " + std::string(key_val->as_string()));
    }
    if (const auto* ex = params.find("exclusive")) {
        if (!ex->is_bool()) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'exclusive' must be a boolean");
        }
        hooks.input->set_exclusive_synthetic_input(ex->as_bool());
    }
    hooks.input->inject_key(kc, pressed_val->as_bool());
    core::JsonValue::Object out;
    out.emplace("ok", core::JsonValue(true));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_clear_input(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.input) {
        return RpcError::make(RpcErrorCode::kNotReady, "InputState is not available");
    }
    bool release_exclusive = true;
    if (const auto* rel = params.find("release_exclusive")) {
        if (!rel->is_bool()) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'release_exclusive' must be a boolean");
        }
        release_exclusive = rel->as_bool();
    }
    hooks.input->clear_synthetic();
    if (release_exclusive) {
        hooks.input->set_exclusive_synthetic_input(false);
    }
    core::JsonValue::Object out;
    out.emplace("cleared", core::JsonValue(true));
    return core::JsonValue(std::move(out));
}

} // namespace

core::JsonValue make_rpc_schema(std::initializer_list<std::pair<const char*, const char*>> props,
                                std::initializer_list<const char*> req) {
    return make_schema(props, req);
}

void register_app_rpc_methods(agent_control::CommandRegistry& registry, AppRpcHooks hooks) {
    using namespace agent_control;

    registry.register_method(
        MethodSpec{.name = "engine.step",
                   .description = "Advances the simulation deterministically by N frames.",
                   .input_schema = make_schema({{"frames", "integer"}, {"fixed_dt", "number"}}),
                   .main_thread = true},
        [hooks](const core::JsonValue& params, const RpcContext&) {
            return handle_step(hooks, params);
        });

    registry.register_method(
        MethodSpec{.name = "engine.quit",
                   .description = "Requests a clean shutdown of the application loop.",
                   .main_thread = true},
        [hooks](const core::JsonValue& params,
                const RpcContext&) -> core::Result<core::JsonValue, RpcError> {
            if (!params.is_object()) {
                return RpcError::make(RpcErrorCode::kInvalidParams,
                                      "'params' must be a JSON object");
            }
            hooks.request_quit();
            core::JsonValue::Object out;
            out.emplace("quitting", core::JsonValue(true));
            return core::JsonValue(std::move(out));
        });

    registry.register_method(
        MethodSpec{.name = "input.inject_action",
                   .description = "Injects a deterministic synthetic input action state.",
                   .input_schema = make_schema({{"action", "string"},
                                                {"value", "number"},
                                                {"pressed", "boolean"},
                                                {"exclusive", "boolean"}},
                                               {"action"}),
                   .main_thread = true},
        [hooks](const core::JsonValue& params, const RpcContext&) {
            return handle_inject_action(hooks, params);
        });

    registry.register_method(
        MethodSpec{.name = "input.inject_key",
                   .description = "Injects a deterministic synthetic key press or release.",
                   .input_schema = make_schema(
                       {{"key", "string"}, {"pressed", "boolean"}, {"exclusive", "boolean"}},
                       {"key", "pressed"}),
                   .main_thread = true},
        [hooks](const core::JsonValue& params, const RpcContext&) {
            return handle_inject_key(hooks, params);
        });

    registry.register_method(
        MethodSpec{.name = "input.clear",
                   .description = "Clears all synthetic injected input states.",
                   .input_schema = make_schema({{"release_exclusive", "boolean"}}),
                   .main_thread = true},
        [hooks](const core::JsonValue& params, const RpcContext&) {
            return handle_clear_input(hooks, params);
        });

    register_render_rpc_methods(registry, hooks);
    register_sim_rpc_methods(registry, std::move(hooks));
}

void unregister_app_rpc_methods(agent_control::CommandRegistry& registry) {
    unregister_sim_rpc_methods(registry);
    unregister_render_rpc_methods(registry);
    (void)registry.unregister_method("engine.step");
    (void)registry.unregister_method("engine.quit");
    (void)registry.unregister_method("input.inject_action");
    (void)registry.unregister_method("input.inject_key");
    (void)registry.unregister_method("input.clear");
}

} // namespace astral::app::detail

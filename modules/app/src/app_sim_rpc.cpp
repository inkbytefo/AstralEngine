#include "astral/script/type_gen.hpp"

#include "app_rpc.hpp"

#include <cmath>
#include <limits>
#include <string>
#include <string_view>

namespace astral::app::detail {

namespace {

[[nodiscard]] core::JsonValue vec3_to_json(const math::Vec3& v) {
    core::JsonValue::Array a;
    a.emplace_back(static_cast<double>(v.x));
    a.emplace_back(static_cast<double>(v.y));
    a.emplace_back(static_cast<double>(v.z));
    return core::JsonValue(std::move(a));
}

[[nodiscard]] core::JsonValue quat_to_json(const math::Quat& q) {
    core::JsonValue::Array a;
    a.emplace_back(static_cast<double>(q.x));
    a.emplace_back(static_cast<double>(q.y));
    a.emplace_back(static_cast<double>(q.z));
    a.emplace_back(static_cast<double>(q.w));
    return core::JsonValue(std::move(a));
}

[[nodiscard]] bool double_fits_float(double v) noexcept {
    return std::isfinite(v) &&
           std::abs(v) <= static_cast<double>(std::numeric_limits<float>::max());
}

[[nodiscard]] bool parse_json_vec3(const core::JsonValue& val, math::Vec3& out) {
    if (val.is_array()) {
        const auto* arr = val.as_array();
        if (!arr || arr->size() != 3U) {
            return false;
        }
        for (size_t i = 0U; i < 3U; ++i) {
            if (!(*arr)[i].is_number() || !double_fits_float((*arr)[i].as_double())) {
                return false;
            }
        }
        out = {static_cast<float>((*arr)[0].as_double()), static_cast<float>((*arr)[1].as_double()),
               static_cast<float>((*arr)[2].as_double())};
        return true;
    }
    if (val.is_object()) {
        const auto* x = val.find("x");
        const auto* y = val.find("y");
        const auto* z = val.find("z");
        if (!x || !y || !z || !x->is_number() || !y->is_number() || !z->is_number() ||
            !double_fits_float(x->as_double()) || !double_fits_float(y->as_double()) ||
            !double_fits_float(z->as_double())) {
            return false;
        }
        out = {static_cast<float>(x->as_double()), static_cast<float>(y->as_double()),
               static_cast<float>(z->as_double())};
        return true;
    }
    return false;
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_physics_stats(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.physics || !hooks.physics->is_initialized()) {
        return RpcError::make(RpcErrorCode::kNotReady, "PhysicsWorld is not initialized");
    }
    core::JsonValue::Object out;
    out.emplace("initialized", core::JsonValue(true));
    out.emplace("body_count", core::JsonValue(hooks.physics->body_count()));
    out.emplace("active_body_count", core::JsonValue(hooks.physics->active_body_count()));
    out.emplace("fixed_dt", core::JsonValue(static_cast<double>(hooks.physics->fixed_dt())));
    out.emplace("gravity", vec3_to_json(hooks.physics->gravity()));
    out.emplace(
        "total_contact_events",
        core::JsonValue(hooks.physics_bridge
                            ? static_cast<int64_t>(hooks.physics_bridge->total_contact_events())
                            : 0));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_physics_raycast(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.physics || !hooks.physics->is_initialized()) {
        return RpcError::make(RpcErrorCode::kNotReady, "PhysicsWorld is not initialized");
    }
    const auto* orig_v = params.find("origin");
    const auto* dir_v = params.find("direction");
    math::Vec3 origin{};
    math::Vec3 dir{};
    if (!orig_v || !dir_v || !parse_json_vec3(*orig_v, origin) || !parse_json_vec3(*dir_v, dir)) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Requires finite vec3 'origin' and 'direction'");
    }
    if (math::length_sq(dir) <= 1.0e-12f) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'direction' must be non-zero");
    }
    float max_dist = 100.0f;
    if (const auto* md = params.find("max_distance")) {
        if (!md->is_number() || !double_fits_float(md->as_double()) || md->as_double() <= 0.0) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'max_distance' must be finite float and > 0");
        }
        max_dist = static_cast<float>(md->as_double());
    }
    physics::QueryFilter filter{};
    if (const auto* inc = params.find("include_sensors")) {
        if (!inc->is_bool()) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'include_sensors' must be bool");
        }
        filter.include_sensors = inc->as_bool();
    }
    const physics::RayHit hit =
        hooks.physics->raycast({origin, math::normalize(dir), max_dist}, filter);
    world::Entity hit_ent{};
    if (hit.hit) {
        hit_ent = hooks.physics_bridge ? hooks.physics_bridge->find_entity(hit.body)
                                       : world::Entity::unpack(hit.user_data);
    }
    core::JsonValue::Object out;
    out.emplace("hit", core::JsonValue(hit.hit));
    out.emplace("entity_index",
                core::JsonValue(hit_ent.is_valid() ? static_cast<int64_t>(hit_ent.index) : -1));
    out.emplace("entity_generation", core::JsonValue(hit_ent.is_valid() ? hit_ent.generation : 0U));
    out.emplace("point", vec3_to_json(hit.point));
    out.emplace("normal", vec3_to_json(hit.normal));
    out.emplace("distance", core::JsonValue(static_cast<double>(hit.distance)));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_physics_body_state(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.physics || !hooks.physics->is_initialized() || !hooks.physics_bridge ||
        !hooks.world) {
        return RpcError::make(RpcErrorCode::kNotReady, "Physics bridge is not initialized");
    }
    const auto* idx_v = params.find("entity_index");
    if (!idx_v || !idx_v->is_int() || idx_v->as_int() < 0 ||
        idx_v->as_int() > std::numeric_limits<uint32_t>::max()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "Invalid 'entity_index'");
    }
    const auto target_idx = static_cast<uint32_t>(idx_v->as_int());
    world::Entity ent{};
    if (const auto* gen_v = params.find("entity_generation")) {
        if (!gen_v->is_int() || gen_v->as_int() < 1 ||
            gen_v->as_int() > std::numeric_limits<uint32_t>::max()) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "Invalid 'entity_generation'");
        }
        ent = world::Entity{target_idx, static_cast<uint32_t>(gen_v->as_int())};
    } else {
        for (const world::Entity candidate : hooks.world->all_entities()) {
            if (candidate.index == target_idx) {
                ent = candidate;
                break;
            }
        }
    }
    if (!ent.is_valid() || !hooks.world->is_alive(ent)) {
        return RpcError::make(RpcErrorCode::kNotFound, "Entity is not alive");
    }
    const physics::BodyHandle body = hooks.physics_bridge->find_body(ent);
    if (!body.is_valid()) {
        return RpcError::make(RpcErrorCode::kNotFound, "Entity has no bound physics body");
    }
    const auto tr = hooks.physics->get_transform(body);
    const auto lv = hooks.physics->get_linear_velocity(body);
    const auto av = hooks.physics->get_angular_velocity(body);
    if (!tr || !lv || !av) {
        return RpcError::make(RpcErrorCode::kInternalError, "Failed reading physics body state");
    }
    core::JsonValue::Object out;
    out.emplace("entity_index", core::JsonValue(ent.index));
    out.emplace("entity_generation", core::JsonValue(ent.generation));
    out.emplace("active", core::JsonValue(hooks.physics->is_body_active(body)));
    out.emplace("position", vec3_to_json(tr.value().position));
    out.emplace("rotation", quat_to_json(tr.value().rotation));
    out.emplace("linear_velocity", vec3_to_json(lv.value()));
    out.emplace("angular_velocity", vec3_to_json(av.value()));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_audio_stats(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.audio || !hooks.audio->is_initialized()) {
        return RpcError::make(RpcErrorCode::kNotReady, "AudioEngine is not initialized");
    }
    core::JsonValue::Array clips;
    if (hooks.audio_bridge) {
        for (const std::string& name : hooks.audio_bridge->registered_clip_names()) {
            clips.emplace_back(name);
        }
    }
    core::JsonValue::Object out;
    out.emplace("initialized", core::JsonValue(true));
    out.emplace("backend",
                core::JsonValue(
                    hooks.audio->active_backend() == audio::AudioBackend::Null ? "Null" : "Auto"));
    out.emplace("sample_rate", core::JsonValue(hooks.audio->sample_rate()));
    out.emplace("active_voices", core::JsonValue(hooks.audio->active_voice_count()));
    out.emplace("total_plays",
                core::JsonValue(hooks.audio_bridge
                                    ? static_cast<int64_t>(hooks.audio_bridge->total_plays())
                                    : 0));
    out.emplace("last_clip",
                core::JsonValue(hooks.audio_bridge
                                    ? std::string(hooks.audio_bridge->last_played_clip())
                                    : std::string{}));
    out.emplace("registered_clips", core::JsonValue(std::move(clips)));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_audio_play(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.audio_bridge || !hooks.audio || !hooks.audio->is_initialized()) {
        return RpcError::make(RpcErrorCode::kNotReady, "AudioBridge is not initialized");
    }
    const auto* clip_v = params.find("clip");
    if (!clip_v || !clip_v->is_string() || clip_v->as_string().empty()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "Missing non-empty 'clip' string");
    }
    math::Vec3 pos = math::Vec3::zero();
    if (const auto* pv = params.find("position")) {
        if (!parse_json_vec3(*pv, pos)) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "Invalid 'position' vec3");
        }
    }
    bool spatial = false;
    if (const auto* sv = params.find("spatial")) {
        if (!sv->is_bool()) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'spatial' must be bool");
        }
        spatial = sv->as_bool();
    }
    float gain_db = 0.0f;
    if (const auto* gv = params.find("gain_db")) {
        if (!gv->is_number() || !double_fits_float(gv->as_double())) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'gain_db' must be finite float number");
        }
        gain_db = static_cast<float>(gv->as_double());
    }
    float pitch = 1.0f;
    if (const auto* pv = params.find("pitch")) {
        if (!pv->is_number() || !double_fits_float(pv->as_double()) || pv->as_double() <= 0.0) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'pitch' must be finite float and > 0");
        }
        pitch = static_cast<float>(pv->as_double());
    }
    auto res = hooks.audio_bridge->play_named(clip_v->as_string(), pos, spatial, gain_db, pitch);
    if (!res) {
        return RpcError::make(res.error().code == core::ErrorCode::NotFound
                                  ? RpcErrorCode::kNotFound
                                  : RpcErrorCode::kInvalidParams,
                              res.error().message);
    }
    core::JsonValue::Object out;
    out.emplace("played", core::JsonValue(true));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_audio_set_bus_gain(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.audio || !hooks.audio->is_initialized()) {
        return RpcError::make(RpcErrorCode::kNotReady, "AudioEngine is not initialized");
    }
    const auto* bus_v = params.find("bus");
    const auto* gain_v = params.find("gain_db");
    if (!bus_v || !bus_v->is_string() || !gain_v || !gain_v->is_number() ||
        !double_fits_float(gain_v->as_double())) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Requires 'bus' string and finite float 'gain_db' number");
    }
    audio::BuiltInBus bus = audio::BuiltInBus::SFX;
    const std::string_view bname = bus_v->as_string();
    if (bname == "Master") {
        bus = audio::BuiltInBus::Master;
    } else if (bname == "SFX") {
        bus = audio::BuiltInBus::SFX;
    } else if (bname == "Music") {
        bus = audio::BuiltInBus::Music;
    } else if (bname == "UI") {
        bus = audio::BuiltInBus::UI;
    } else if (bname == "Ambience") {
        bus = audio::BuiltInBus::Ambience;
    } else {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Unknown built-in bus: " + std::string(bname));
    }
    auto res = hooks.audio->set_bus_gain_db(hooks.audio->built_in_bus(bus),
                                            static_cast<float>(gain_v->as_double()));
    if (!res) {
        return RpcError::make(RpcErrorCode::kInvalidParams, res.error().message);
    }
    core::JsonValue::Object out;
    out.emplace("ok", core::JsonValue(true));
    out.emplace("gain_db", core::JsonValue(gain_v->as_double()));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_script_eval(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.script || !hooks.script->is_initialized()) {
        return RpcError::make(RpcErrorCode::kNotReady, "ScriptEngine is not initialized");
    }
    const auto* src_v = params.find("source");
    if (!src_v || !src_v->is_string()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "Missing 'source' string");
    }
    auto res = hooks.script->eval(src_v->as_string());
    if (!res) {
        return RpcError::make(RpcErrorCode::kInternalError, res.error().message);
    }
    core::JsonValue val(nullptr);
    const script::ScriptValue& sv = res.value();
    if (const auto* b = std::get_if<bool>(&sv)) {
        val = core::JsonValue(*b);
    } else if (const auto* d = std::get_if<double>(&sv)) {
        val = core::JsonValue(*d);
    } else if (const auto* s = std::get_if<std::string>(&sv)) {
        val = core::JsonValue(*s);
    } else if (const auto* v3 = std::get_if<math::Vec3>(&sv)) {
        val = vec3_to_json(*v3);
    }
    core::JsonValue::Object out;
    out.emplace("value", std::move(val));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_script_load_module(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.script || !hooks.script->is_initialized()) {
        return RpcError::make(RpcErrorCode::kNotReady, "ScriptEngine is not initialized");
    }
    const auto* name_v = params.find("name");
    const auto* src_v = params.find("source");
    if (!name_v || !name_v->is_string() || name_v->as_string().empty() || !src_v ||
        !src_v->is_string()) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Requires non-empty 'name' and 'source' strings");
    }
    std::string_view feat{};
    if (const auto* fv = params.find("feature")) {
        if (!fv->is_string()) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'feature' must be a string");
        }
        feat = fv->as_string();
    }
    auto res = hooks.script->load_module(name_v->as_string(), src_v->as_string(), feat);
    if (!res) {
        return RpcError::make(RpcErrorCode::kInternalError, res.error().message);
    }
    core::JsonValue::Object out;
    out.emplace("loaded", core::JsonValue(true));
    out.emplace("name", core::JsonValue(std::string(name_v->as_string())));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_script_list_modules(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.script || !hooks.script->is_initialized()) {
        return RpcError::make(RpcErrorCode::kNotReady, "ScriptEngine is not initialized");
    }
    core::JsonValue::Array mods;
    for (const std::string& m : hooks.script->loaded_modules()) {
        mods.emplace_back(m);
    }
    core::JsonValue::Object out;
    out.emplace("modules", core::JsonValue(std::move(mods)));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_script_emit_types(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.types) {
        return RpcError::make(RpcErrorCode::kNotReady, "TypeRegistry is unavailable");
    }
    core::JsonValue::Object out;
    out.emplace("luau_types", core::JsonValue(script::emit_type_definitions(*hooks.types)));
    return core::JsonValue(std::move(out));
}

void register_physics_rpc_methods(agent_control::CommandRegistry& registry, AppRpcHooks hooks) {
    using namespace agent_control;
    registry.register_method(
        MethodSpec{.name = "physics.get_stats",
                   .description = "Returns PhysicsWorld body counts, gravity, and contact totals.",
                   .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_physics_stats(hooks, p);
        });
    registry.register_method(
        MethodSpec{.name = "physics.raycast",
                   .description = "Casts a ray into PhysicsWorld and returns closest hit.",
                   .input_schema = make_rpc_schema({{"origin", "array"},
                                                    {"direction", "array"},
                                                    {"max_distance", "number"},
                                                    {"include_sensors", "boolean"}},
                                                   {"origin", "direction"}),
                   .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_physics_raycast(hooks, p);
        });
    registry.register_method(
        MethodSpec{
            .name = "physics.get_body_state",
            .description = "Returns live physics transform and velocities for an entity.",
            .input_schema = make_rpc_schema(
                {{"entity_index", "integer"}, {"entity_generation", "integer"}}, {"entity_index"}),
            .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_physics_body_state(hooks, p);
        });
}

void register_audio_rpc_methods(agent_control::CommandRegistry& registry, AppRpcHooks hooks) {
    using namespace agent_control;
    registry.register_method(
        MethodSpec{.name = "audio.get_stats",
                   .description = "Returns AudioEngine and AudioBridge clip/play telemetry.",
                   .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_audio_stats(hooks, p);
        });
    registry.register_method(
        MethodSpec{.name = "audio.play_clip",
                   .description = "Plays a registered named clip through AudioBridge.",
                   .input_schema = make_rpc_schema({{"clip", "string"},
                                                    {"position", "array"},
                                                    {"spatial", "boolean"},
                                                    {"gain_db", "number"},
                                                    {"pitch", "number"}},
                                                   {"clip"}),
                   .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_audio_play(hooks, p);
        });
    registry.register_method(
        MethodSpec{.name = "audio.set_bus_gain",
                   .description = "Sets dB gain on a built-in audio bus.",
                   .input_schema = make_rpc_schema({{"bus", "string"}, {"gain_db", "number"}},
                                                   {"bus", "gain_db"}),
                   .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_audio_set_bus_gain(hooks, p);
        });
}

void register_script_rpc_methods(agent_control::CommandRegistry& registry, AppRpcHooks hooks) {
    using namespace agent_control;
    registry.register_method(
        MethodSpec{.name = "script.eval",
                   .description = "Evaluates sandboxed Luau code inside ScriptEngine.",
                   .input_schema = make_rpc_schema({{"source", "string"}}, {"source"}),
                   .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_script_eval(hooks, p);
        });
    registry.register_method(
        MethodSpec{.name = "script.load_module",
                   .description = "Staged hot-reloads or registers a named Luau module.",
                   .input_schema = make_rpc_schema(
                       {{"name", "string"}, {"source", "string"}, {"feature", "string"}},
                       {"name", "source"}),
                   .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_script_load_module(hooks, p);
        });
    registry.register_method(
        MethodSpec{.name = "script.list_modules",
                   .description = "Lists loaded Luau module names in registration order.",
                   .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_script_list_modules(hooks, p);
        });
    registry.register_method(
        MethodSpec{.name = "script.emit_types",
                   .description = "Generates --!strict astral.d.luau from TypeRegistry.",
                   .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_script_emit_types(hooks, p);
        });
}

} // namespace

void register_sim_rpc_methods(agent_control::CommandRegistry& registry, AppRpcHooks hooks) {
    register_physics_rpc_methods(registry, hooks);
    register_audio_rpc_methods(registry, hooks);
    register_script_rpc_methods(registry, hooks);
}

void unregister_sim_rpc_methods(agent_control::CommandRegistry& registry) {
    (void)registry.unregister_method("physics.get_stats");
    (void)registry.unregister_method("physics.raycast");
    (void)registry.unregister_method("physics.get_body_state");
    (void)registry.unregister_method("audio.get_stats");
    (void)registry.unregister_method("audio.play_clip");
    (void)registry.unregister_method("audio.set_bus_gain");
    (void)registry.unregister_method("script.eval");
    (void)registry.unregister_method("script.load_module");
    (void)registry.unregister_method("script.list_modules");
    (void)registry.unregister_method("script.emit_types");
}

} // namespace astral::app::detail

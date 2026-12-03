#include "script_internal.hpp"

#include <cmath>
#include <limits>
#include <string>

namespace astral::script::detail {

namespace {

[[nodiscard]] float check_finite_float_arg(lua_State* L, int idx) {
    const double d = luaL_checknumber(L, idx);
    if (!std::isfinite(d) || std::abs(d) > static_cast<double>(std::numeric_limits<float>::max())) {
        luaL_argerror(L, idx, "expected finite float");
    }
    return static_cast<float>(d);
}

int l_vec3(lua_State* L) {
    const float x = check_finite_float_arg(L, 1);
    const float y = check_finite_float_arg(L, 2);
    const float z = check_finite_float_arg(L, 3);
    push_vec3(L, {x, y, z});
    return 1;
}

int l_input_is_down(lua_State* L) {
    auto* impl = get_impl(L);
    size_t len = 0U;
    const char* action = luaL_checklstring(L, 1, &len);
    const bool v = impl != nullptr && impl->services.input != nullptr &&
                   impl->services.input->is_action_down(std::string_view(action, len));
    lua_pushboolean(L, v ? 1 : 0);
    return 1;
}

int l_input_is_pressed(lua_State* L) {
    auto* impl = get_impl(L);
    size_t len = 0U;
    const char* action = luaL_checklstring(L, 1, &len);
    const bool v = impl != nullptr && impl->services.input != nullptr &&
                   impl->services.input->is_action_pressed(std::string_view(action, len));
    lua_pushboolean(L, v ? 1 : 0);
    return 1;
}

int l_input_axis(lua_State* L) {
    auto* impl = get_impl(L);
    size_t len = 0U;
    const char* action = luaL_checklstring(L, 1, &len);
    const float v = (impl != nullptr && impl->services.input != nullptr)
                        ? impl->services.input->action_axis(std::string_view(action, len))
                        : 0.0f;
    lua_pushnumber(L, std::isfinite(v) ? static_cast<double>(v) : 0.0);
    return 1;
}

int l_physics_apply_impulse(lua_State* L) {
    auto* impl = get_impl(L);
    const world::Entity e = check_entity(L, 1);
    math::Vec3 imp{};
    if (!try_read_vec3(L, 2, imp)) {
        luaL_argerror(L, 2, "expected finite Vec3 impulse");
    }
    const bool ok = impl != nullptr && impl->services.physics != nullptr &&
                    impl->services.physics->apply_impulse(e, imp);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int l_physics_set_velocity(lua_State* L) {
    auto* impl = get_impl(L);
    const world::Entity e = check_entity(L, 1);
    math::Vec3 vel{};
    if (!try_read_vec3(L, 2, vel)) {
        luaL_argerror(L, 2, "expected finite Vec3 velocity");
    }
    const bool ok = impl != nullptr && impl->services.physics != nullptr &&
                    impl->services.physics->set_linear_velocity(e, vel);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int l_physics_get_velocity(lua_State* L) {
    auto* impl = get_impl(L);
    const world::Entity e = check_entity(L, 1);
    const math::Vec3 vel = (impl != nullptr && impl->services.physics != nullptr)
                               ? impl->services.physics->get_linear_velocity(e)
                               : math::Vec3::zero();
    push_vec3(L, vel);
    return 1;
}

int l_physics_set_hinge_target(lua_State* L) {
    auto* impl = get_impl(L);
    const world::Entity e = check_entity(L, 1);
    const float angle = check_finite_float_arg(L, 2);
    const bool ok = impl != nullptr && impl->services.physics != nullptr &&
                    impl->services.physics->set_hinge_target_angle(e, angle);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int l_audio_play(lua_State* L) {
    auto* impl = get_impl(L);
    size_t len = 0U;
    const char* clip = luaL_checklstring(L, 1, &len);
    math::Vec3 pos = math::Vec3::zero();
    if (!lua_isnoneornil(L, 2) && !try_read_vec3(L, 2, pos)) {
        luaL_argerror(L, 2, "expected finite Vec3 position");
    }
    const bool spatial = lua_isnoneornil(L, 3) ? false : (lua_toboolean(L, 3) != 0);
    const float gain_db = lua_isnoneornil(L, 4) ? 0.0f : check_finite_float_arg(L, 4);
    const float pitch = lua_isnoneornil(L, 5) ? 1.0f : check_finite_float_arg(L, 5);
    if (pitch <= 0.0f) {
        luaL_argerror(L, 5, "pitch must be > 0");
    }
    const bool ok =
        impl != nullptr && impl->services.audio != nullptr &&
        impl->services.audio->play_clip(std::string_view(clip, len), pos, spatial, gain_db, pitch);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int emit_log(lua_State* L, core::LogLevel lvl) {
    auto* impl = get_impl(L);
    size_t len = 0U;
    const char* msg = luaL_checklstring(L, 1, &len);
    if (impl != nullptr && impl->services.log != nullptr) {
        impl->services.log->log(lvl, std::string_view(msg, len));
    }
    return 0;
}

int l_log_info(lua_State* L) {
    return emit_log(L, core::LogLevel::Info);
}
int l_log_warn(lua_State* L) {
    return emit_log(L, core::LogLevel::Warn);
}
int l_log_error(lua_State* L) {
    return emit_log(L, core::LogLevel::Error);
}

int l_feature_require(lua_State* L) {
    auto* impl = get_impl(L);
    if (impl == nullptr) {
        luaL_error(L, "ScriptEngine context unavailable");
    }
    size_t tlen = 0U;
    const char* tstr = luaL_checklstring(L, 1, &tlen);
    const std::string target(tstr, tlen);
    if (target.empty() || target.find("..") != std::string::npos ||
        target.find('/') != std::string::npos || target.find('\\') != std::string::npos) {
        luaL_error(L, "invalid require target '%s'", target.c_str());
    }
    size_t flen = 0U;
    const char* fstr = lua_tolstring(L, lua_upvalueindex(1), &flen);
    const std::string_view caller_feature(fstr != nullptr ? fstr : "", flen);

    const auto it = impl->modules.find(target);
    if (it == impl->modules.end() || it->second.module_ref == LUA_NOREF) {
        luaL_error(L, "module '%s' not found", target.c_str());
    }
    // Enforce strict FeatureSet isolation (ADR-012 §2.2): zero cross-feature require().
    if (it->second.feature_name != caller_feature) {
        luaL_error(L, "cross-feature require forbidden: feature '%s' cannot require '%s' (%s)",
                   std::string(caller_feature).c_str(), target.c_str(),
                   it->second.feature_name.c_str());
    }
    lua_getref(L, it->second.module_ref);
    return 1;
}

} // namespace

void register_service_libraries(lua_State* L) {
    lua_pushcfunction(L, l_vec3, "vec3");
    lua_setglobal(L, "vec3");

    static const luaL_Reg kInputFuncs[] = {
        {"is_down", l_input_is_down},
        {"is_pressed", l_input_is_pressed},
        {"axis", l_input_axis},
        {nullptr, nullptr},
    };
    luaL_register(L, "input", kInputFuncs);
    lua_setreadonly(L, -1, 1);
    lua_pop(L, 1);

    static const luaL_Reg kPhysicsFuncs[] = {
        {"apply_impulse", l_physics_apply_impulse},
        {"set_velocity", l_physics_set_velocity},
        {"get_velocity", l_physics_get_velocity},
        {"set_hinge_target", l_physics_set_hinge_target},
        {nullptr, nullptr},
    };
    luaL_register(L, "physics", kPhysicsFuncs);
    lua_setreadonly(L, -1, 1);
    lua_pop(L, 1);

    static const luaL_Reg kAudioFuncs[] = {
        {"play", l_audio_play},
        {nullptr, nullptr},
    };
    luaL_register(L, "audio", kAudioFuncs);
    lua_setreadonly(L, -1, 1);
    lua_pop(L, 1);

    static const luaL_Reg kLogFuncs[] = {
        {"info", l_log_info},
        {"warn", l_log_warn},
        {"error", l_log_error},
        {nullptr, nullptr},
    };
    luaL_register(L, "log", kLogFuncs);
    lua_setreadonly(L, -1, 1);
    lua_pop(L, 1);
}

void bind_module_require(lua_State* thread, std::string_view feature_name) {
    lua_pushlstring(thread, feature_name.empty() ? "" : feature_name.data(), feature_name.size());
    lua_pushcclosure(thread, l_feature_require, "require", 1);
    lua_setglobal(thread, "require");
}

} // namespace astral::script::detail

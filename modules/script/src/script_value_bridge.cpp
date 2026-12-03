#include "script_internal.hpp"

#include <cmath>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <string>

namespace astral::script::detail {

namespace {

void set_num_field(lua_State* L, const char* key, double value) {
    lua_pushnumber(L, value);
    lua_rawsetfield(L, -2, key);
}

[[nodiscard]] bool read_finite_float_field(lua_State* L, int tbl, const char* key, float& out) {
    lua_rawgetfield(L, tbl, key);
    if (lua_type(L, -1) != LUA_TNUMBER) {
        lua_pop(L, 1);
        return false;
    }
    const double d = lua_tonumber(L, -1);
    lua_pop(L, 1);
    if (!std::isfinite(d) || std::abs(d) > static_cast<double>(std::numeric_limits<float>::max())) {
        return false;
    }
    out = static_cast<float>(d);
    return true;
}

[[nodiscard]] bool validate_math_table(lua_State* L, int tbl_idx,
                                       std::initializer_list<const char*> allowed_keys,
                                       std::string& err_out) {
    if (lua_getmetatable(L, tbl_idx) != 0) {
        lua_pop(L, 1);
        err_out = "math table must not have a metatable";
        return false;
    }
    if (!lua_checkstack(L, 4)) {
        err_out = "Luau stack overflow validating math table";
        return false;
    }
    lua_pushnil(L);
    while (lua_next(L, tbl_idx) != 0) {
        if (lua_type(L, -2) != LUA_TSTRING) {
            lua_pop(L, 2);
            err_out = "math table keys must be strings";
            return false;
        }
        size_t len = 0U;
        const char* s = lua_tolstring(L, -2, &len);
        const std::string_view key(s != nullptr ? s : "", len);
        bool known = false;
        for (const char* allowed : allowed_keys) {
            if (key == allowed) {
                known = true;
                break;
            }
        }
        lua_pop(L, 1);
        if (!known) {
            lua_pop(L, 1);
            err_out = "unknown math field '" + std::string(key) + "'";
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool write_transform_field(lua_State* L, int val_idx, void* fp,
                                         std::string& err_out) {
    if (!validate_math_table(L, val_idx, {"position", "rotation", "scale"}, err_out)) {
        return false;
    }
    math::Transform t = *static_cast<const math::Transform*>(fp);
    lua_rawgetfield(L, val_idx, "position");
    if (!lua_isnil(L, -1)) {
        const int pidx = lua_gettop(L);
        std::string sub_err;
        if (!lua_istable(L, pidx) || !validate_math_table(L, pidx, {"x", "y", "z"}, sub_err) ||
            !try_read_vec3(L, pidx, t.position)) {
            lua_pop(L, 1);
            err_out = sub_err.empty() ? "invalid Transform.position" : sub_err;
            return false;
        }
    }
    lua_pop(L, 1);
    lua_rawgetfield(L, val_idx, "scale");
    if (!lua_isnil(L, -1)) {
        const int sidx = lua_gettop(L);
        std::string sub_err;
        if (!lua_istable(L, sidx) || !validate_math_table(L, sidx, {"x", "y", "z"}, sub_err) ||
            !try_read_vec3(L, sidx, t.scale)) {
            lua_pop(L, 1);
            err_out = sub_err.empty() ? "invalid Transform.scale" : sub_err;
            return false;
        }
    }
    lua_pop(L, 1);
    lua_rawgetfield(L, val_idx, "rotation");
    if (!lua_isnil(L, -1)) {
        const int ridx = lua_gettop(L);
        std::string sub_err;
        if (!lua_istable(L, ridx) || !validate_math_table(L, ridx, {"x", "y", "z", "w"}, sub_err) ||
            !read_finite_float_field(L, ridx, "x", t.rotation.x) ||
            !read_finite_float_field(L, ridx, "y", t.rotation.y) ||
            !read_finite_float_field(L, ridx, "z", t.rotation.z) ||
            !read_finite_float_field(L, ridx, "w", t.rotation.w)) {
            lua_pop(L, 1);
            err_out = sub_err.empty() ? "invalid Transform.rotation" : sub_err;
            return false;
        }
    }
    lua_pop(L, 1);
    *static_cast<math::Transform*>(fp) = t;
    return true;
}

int entity_eq(lua_State* L) {
    world::Entity a{};
    world::Entity b{};
    if (!try_read_entity(L, 1, a) || !try_read_entity(L, 2, b)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    lua_pushboolean(L, (a == b) ? 1 : 0);
    return 1;
}

int entity_index(lua_State* L) {
    const world::Entity e = check_entity(L, 1);
    const char* key = luaL_checkstring(L, 2);
    if (std::strcmp(key, "index") == 0) {
        lua_pushnumber(L, static_cast<double>(e.index));
        return 1;
    }
    if (std::strcmp(key, "generation") == 0) {
        lua_pushnumber(L, static_cast<double>(e.generation));
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

int entity_tostring(lua_State* L) {
    const world::Entity e = check_entity(L, 1);
    const std::string s =
        "Entity(" + std::to_string(e.index) + ":" + std::to_string(e.generation) + ")";
    lua_pushlstring(L, s.data(), s.size());
    return 1;
}

} // namespace

void push_entity(lua_State* L, world::Entity e) {
    auto* ud = static_cast<world::Entity*>(
        lua_newuserdatatagged(L, sizeof(world::Entity), kEntityUserdataTag));
    *ud = e;
    luaL_getmetatable(L, kEntityMetatableName);
    lua_setmetatable(L, -2);
}

bool try_read_entity(lua_State* L, int idx, world::Entity& out) noexcept {
    void* ud = lua_touserdatatagged(L, idx, kEntityUserdataTag);
    if (ud == nullptr) {
        return false;
    }
    out = *static_cast<const world::Entity*>(ud);
    return true;
}

world::Entity check_entity(lua_State* L, int idx) {
    void* ud = luaL_checkudatatagged(L, idx, kEntityUserdataTag);
    return *static_cast<const world::Entity*>(ud);
}

void push_vec2(lua_State* L, const math::Vec2& v) {
    lua_createtable(L, 0, 2);
    set_num_field(L, "x", static_cast<double>(v.x));
    set_num_field(L, "y", static_cast<double>(v.y));
}

void push_vec3(lua_State* L, const math::Vec3& v) {
    lua_createtable(L, 0, 3);
    set_num_field(L, "x", static_cast<double>(v.x));
    set_num_field(L, "y", static_cast<double>(v.y));
    set_num_field(L, "z", static_cast<double>(v.z));
}

void push_vec4(lua_State* L, const math::Vec4& v) {
    lua_createtable(L, 0, 4);
    set_num_field(L, "x", static_cast<double>(v.x));
    set_num_field(L, "y", static_cast<double>(v.y));
    set_num_field(L, "z", static_cast<double>(v.z));
    set_num_field(L, "w", static_cast<double>(v.w));
}

void push_quat(lua_State* L, const math::Quat& q) {
    lua_createtable(L, 0, 4);
    set_num_field(L, "x", static_cast<double>(q.x));
    set_num_field(L, "y", static_cast<double>(q.y));
    set_num_field(L, "z", static_cast<double>(q.z));
    set_num_field(L, "w", static_cast<double>(q.w));
}

void push_color(lua_State* L, const math::Color& c) {
    lua_createtable(L, 0, 4);
    set_num_field(L, "r", static_cast<double>(c.r));
    set_num_field(L, "g", static_cast<double>(c.g));
    set_num_field(L, "b", static_cast<double>(c.b));
    set_num_field(L, "a", static_cast<double>(c.a));
}

void push_transform(lua_State* L, const math::Transform& t) {
    lua_createtable(L, 0, 3);
    push_vec3(L, t.position);
    lua_rawsetfield(L, -2, "position");
    push_quat(L, t.rotation);
    lua_rawsetfield(L, -2, "rotation");
    push_vec3(L, t.scale);
    lua_rawsetfield(L, -2, "scale");
}

bool try_read_vec3(lua_State* L, int idx, math::Vec3& out) {
    const int abs_idx = (idx < 0 && idx > LUA_REGISTRYINDEX) ? (lua_gettop(L) + idx + 1) : idx;
    if (!lua_istable(L, abs_idx) || !lua_checkstack(L, 2)) {
        return false;
    }
    return read_finite_float_field(L, abs_idx, "x", out.x) &&
           read_finite_float_field(L, abs_idx, "y", out.y) &&
           read_finite_float_field(L, abs_idx, "z", out.z);
}

bool write_math_field(lua_State* L, int val_idx, const core::FieldDesc& f, void* fp,
                      std::string& err_out) {
    using core::FieldKind;
    if (!lua_istable(L, val_idx)) {
        err_out = "expected table for math field " + std::string(f.name);
        return false;
    }
    if (f.kind == FieldKind::Vec2) {
        math::Vec2 v{};
        if (!validate_math_table(L, val_idx, {"x", "y"}, err_out) ||
            !read_finite_float_field(L, val_idx, "x", v.x) ||
            !read_finite_float_field(L, val_idx, "y", v.y)) {
            if (err_out.empty()) {
                err_out = "invalid Vec2 field " + std::string(f.name);
            }
            return false;
        }
        *static_cast<math::Vec2*>(fp) = v;
        return true;
    }
    if (f.kind == FieldKind::Vec3) {
        math::Vec3 v{};
        if (!validate_math_table(L, val_idx, {"x", "y", "z"}, err_out) ||
            !try_read_vec3(L, val_idx, v)) {
            if (err_out.empty()) {
                err_out = "invalid Vec3 field " + std::string(f.name);
            }
            return false;
        }
        *static_cast<math::Vec3*>(fp) = v;
        return true;
    }
    if (f.kind == FieldKind::Vec4 || f.kind == FieldKind::Quat) {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float w = 0.0f;
        if (!validate_math_table(L, val_idx, {"x", "y", "z", "w"}, err_out) ||
            !read_finite_float_field(L, val_idx, "x", x) ||
            !read_finite_float_field(L, val_idx, "y", y) ||
            !read_finite_float_field(L, val_idx, "z", z) ||
            !read_finite_float_field(L, val_idx, "w", w)) {
            if (err_out.empty()) {
                err_out = "invalid Vec4/Quat field " + std::string(f.name);
            }
            return false;
        }
        if (f.kind == FieldKind::Vec4) {
            *static_cast<math::Vec4*>(fp) = {x, y, z, w};
        } else {
            *static_cast<math::Quat*>(fp) = {x, y, z, w};
        }
        return true;
    }
    if (f.kind == FieldKind::Color) {
        math::Color c{};
        if (!validate_math_table(L, val_idx, {"r", "g", "b", "a"}, err_out) ||
            !read_finite_float_field(L, val_idx, "r", c.r) ||
            !read_finite_float_field(L, val_idx, "g", c.g) ||
            !read_finite_float_field(L, val_idx, "b", c.b) ||
            !read_finite_float_field(L, val_idx, "a", c.a)) {
            if (err_out.empty()) {
                err_out = "invalid Color field " + std::string(f.name);
            }
            return false;
        }
        *static_cast<math::Color*>(fp) = c;
        return true;
    }
    if (f.kind == FieldKind::Transform) {
        return write_transform_field(L, val_idx, fp, err_out);
    }
    return false;
}

void push_script_value(lua_State* L, const ScriptValue& val) {
    if (std::holds_alternative<std::monostate>(val)) {
        lua_pushnil(L);
    } else if (const auto* b = std::get_if<bool>(&val)) {
        lua_pushboolean(L, *b ? 1 : 0);
    } else if (const auto* d = std::get_if<double>(&val)) {
        lua_pushnumber(L, *d);
    } else if (const auto* s = std::get_if<std::string>(&val)) {
        lua_pushlstring(L, s->empty() ? "" : s->data(), s->size());
    } else if (const auto* v = std::get_if<math::Vec3>(&val)) {
        push_vec3(L, *v);
    }
}

bool try_read_script_value(lua_State* L, int idx, ScriptValue& out) {
    const int t = lua_type(L, idx);
    if (t == LUA_TNIL) {
        out = std::monostate{};
        return true;
    }
    if (t == LUA_TBOOLEAN) {
        out = (lua_toboolean(L, idx) != 0);
        return true;
    }
    if (t == LUA_TNUMBER) {
        const double d = lua_tonumber(L, idx);
        if (!std::isfinite(d)) {
            return false;
        }
        out = d;
        return true;
    }
    if (t == LUA_TSTRING) {
        size_t len = 0U;
        const char* s = lua_tolstring(L, idx, &len);
        out = std::string(s != nullptr ? s : "", len);
        return true;
    }
    if (t == LUA_TTABLE) {
        const int abs_idx = (idx < 0 && idx > LUA_REGISTRYINDEX) ? (lua_gettop(L) + idx + 1) : idx;
        if (lua_getmetatable(L, abs_idx) != 0) {
            lua_pop(L, 1);
            return false;
        }
        if (!lua_checkstack(L, 4)) {
            return false;
        }
        size_t key_count = 0U;
        lua_pushnil(L);
        while (lua_next(L, abs_idx) != 0) {
            ++key_count;
            lua_pop(L, 1);
            if (key_count > 3U) {
                lua_pop(L, 1);
                return false;
            }
        }
        math::Vec3 v{};
        if (key_count == 3U && try_read_vec3(L, abs_idx, v)) {
            out = v;
            return true;
        }
    }
    return false;
}

void register_entity_metatable(lua_State* L) {
    luaL_newmetatable(L, kEntityMetatableName);
    lua_pushcfunction(L, entity_eq, "Entity.__eq");
    lua_setfield(L, -2, "__eq");
    lua_pushcfunction(L, entity_index, "Entity.__index");
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, entity_tostring, "Entity.__tostring");
    lua_setfield(L, -2, "__tostring");
    lua_pushstring(L, "Entity");
    lua_setfield(L, -2, "__type");
    lua_setreadonly(L, -1, 1);
    lua_pop(L, 1);
}

} // namespace astral::script::detail

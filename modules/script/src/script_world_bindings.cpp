#include "script_internal.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace astral::script::detail {

namespace {

[[nodiscard]] std::string_view check_nonempty_name(lua_State* L, int idx, const char* label) {
    size_t len = 0U;
    const char* s = luaL_checklstring(L, idx, &len);
    if (s == nullptr || len == 0U) {
        luaL_error(L, "%s must not be empty", label);
    }
    return std::string_view(s, len);
}

[[nodiscard]] bool feature_allows_event(const ScriptVmImpl& impl, std::string_view ev_name,
                                        bool is_emit) noexcept {
    if (impl.active_feature.empty()) {
        return true;
    }
    const auto it = impl.features.find(impl.active_feature);
    if (it == impl.features.end()) {
        return true;
    }
    const auto& list = is_emit ? it->second.emitted_events : it->second.consumed_events;
    return std::find(list.begin(), list.end(), ev_name) != list.end();
}

[[nodiscard]] bool feature_allows_component_define(const ScriptVmImpl& impl,
                                                   std::string_view comp_name) noexcept {
    // Reject defining a component explicitly owned by any other registered FeatureManifest.
    for (const auto& [fname, manifest] : impl.features) {
        if (fname == impl.active_feature) {
            continue;
        }
        if (std::find(manifest.owned_components.begin(), manifest.owned_components.end(),
                      comp_name) != manifest.owned_components.end()) {
            return false;
        }
    }
    if (impl.active_feature.empty()) {
        return true;
    }
    const auto it = impl.features.find(impl.active_feature);
    if (it == impl.features.end() || it->second.owned_components.empty()) {
        return true;
    }
    const auto& owned = it->second.owned_components;
    return std::find(owned.begin(), owned.end(), comp_name) != owned.end();
}

[[nodiscard]] bool ensure_dynamic_registered(world::World& w, const DynamicComponentDef& def,
                                             world::ComponentId& out_cid) {
    const world::ComponentId existing = w.find_component_id_by_name(def.name);
    if (existing != world::kInvalidComponentId) {
        const auto* meta = w.find_component_meta(existing);
        if (meta == nullptr || meta->type_id != def.type_id ||
            meta->size != sizeof(ScriptComponentData)) {
            return false;
        }
        out_cid = existing;
        return true;
    }
    world::ComponentMeta meta{};
    meta.type_id = def.type_id;
    meta.name = def.name;
    meta.size = sizeof(ScriptComponentData);
    meta.alignment = alignof(ScriptComponentData);
    meta.policy = world::StoragePolicy::SparseSet;
    meta.is_trivially_relocatable = false;
    meta.vtable = core::make_type_vtable<ScriptComponentData>();
    out_cid = w.register_dynamic_component(std::move(meta));
    return out_cid != world::kInvalidComponentId;
}

[[nodiscard]] std::vector<std::pair<std::string, ScriptValue>>
read_script_kv_table(lua_State* L, int tbl_idx, const char* ctx_label) {
    luaL_checktype(L, tbl_idx, LUA_TTABLE);
    if (lua_getmetatable(L, tbl_idx) != 0) {
        lua_pop(L, 1);
        luaL_error(L, "%s table must not have a metatable", ctx_label);
    }
    if (!lua_checkstack(L, 4)) {
        luaL_error(L, "Luau stack overflow reading %s table", ctx_label);
    }
    std::vector<std::pair<std::string, ScriptValue>> entries;
    lua_pushnil(L);
    while (lua_next(L, tbl_idx) != 0) {
        if (lua_type(L, -2) != LUA_TSTRING) {
            lua_pop(L, 2);
            luaL_error(L, "%s keys must be strings", ctx_label);
        }
        size_t klen = 0U;
        const char* kstr = lua_tolstring(L, -2, &klen);
        ScriptValue val{};
        if (!try_read_script_value(L, lua_gettop(L), val)) {
            lua_pop(L, 2);
            luaL_error(L, "unsupported value type in %s", ctx_label);
        }
        entries.emplace_back(std::string(kstr != nullptr ? kstr : "", klen), std::move(val));
        lua_pop(L, 1);
    }
    return entries;
}

[[nodiscard]] world::World& require_world(lua_State* L, ScriptVmImpl*& out_impl) {
    out_impl = get_impl(L);
    if (out_impl == nullptr || out_impl->world == nullptr) {
        luaL_error(L, "world is not bound to ScriptEngine");
    }
    return *out_impl->world;
}

int l_world_spawn(lua_State* L) {
    ScriptVmImpl* impl = nullptr;
    world::World& w = require_world(L, impl);
    push_entity(L, w.spawn());
    return 1;
}

int l_world_despawn(lua_State* L) {
    ScriptVmImpl* impl = nullptr;
    world::World& w = require_world(L, impl);
    const world::Entity e = check_entity(L, 1);
    lua_pushboolean(L, w.despawn(e) ? 1 : 0);
    return 1;
}

int l_world_is_alive(lua_State* L) {
    ScriptVmImpl* impl = nullptr;
    world::World& w = require_world(L, impl);
    world::Entity e{};
    if (!try_read_entity(L, 1, e)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    lua_pushboolean(L, w.is_alive(e) ? 1 : 0);
    return 1;
}

int l_world_entities_with(lua_State* L) {
    ScriptVmImpl* impl = nullptr;
    world::World& w = require_world(L, impl);
    const std::string_view name = check_nonempty_name(L, 1, "component name");
    const world::ComponentId cid = w.find_component_id_by_name(name);
    lua_newtable(L);
    if (cid == world::kInvalidComponentId) {
        return 1;
    }
    int idx = 1;
    w.each_raw_const(cid, [&](world::Entity e, const void*) {
        if (!lua_checkstack(L, 2)) {
            luaL_error(L, "Luau stack overflow iterating entities");
        }
        push_entity(L, e);
        lua_rawseti(L, -2, idx++);
    });
    return 1;
}

int l_world_define_component(lua_State* L) {
    ScriptVmImpl* impl = nullptr;
    world::World& w = require_world(L, impl);
    const std::string name(check_nonempty_name(L, 1, "component name"));
    if (!feature_allows_component_define(*impl, name)) {
        luaL_error(L, "feature '%s' is not declared to own component '%s'",
                   impl->active_feature.c_str(), name.c_str());
    }
    if (impl->registry != nullptr && impl->registry->find_by_name(name) != nullptr) {
        luaL_error(L, "cannot redefine reflected C++ component '%s'", name.c_str());
    }
    const auto existing = impl->dynamic_components.find(name);
    if (existing == impl->dynamic_components.end() &&
        impl->dynamic_components.size() >= impl->desc.max_dynamic_components) {
        luaL_error(L, "maximum dynamic script component count exceeded");
    }

    DynamicComponentDef def{};
    def.name = name;
    def.type_id = core::fnv1a_64("script_dyn::" + name);
    for (auto& [k, v] : read_script_kv_table(L, 2, "define_component defaults")) {
        def.defaults.insert_or_assign(std::move(k), std::move(v));
    }

    world::ComponentId cid = world::kInvalidComponentId;
    if (!ensure_dynamic_registered(w, def, cid)) {
        luaL_error(L, "component name '%s' conflicts with existing incompatible ECS component",
                   name.c_str());
    }
    impl->dynamic_components.insert_or_assign(name, std::move(def));
    lua_pushboolean(L, 1);
    return 1;
}

int l_world_has(lua_State* L) {
    ScriptVmImpl* impl = nullptr;
    world::World& w = require_world(L, impl);
    const world::Entity e = check_entity(L, 1);
    const std::string_view name = check_nonempty_name(L, 2, "component name");
    const world::ComponentId cid = w.find_component_id_by_name(name);
    lua_pushboolean(L, (cid != world::kInvalidComponentId && w.has_raw(e, cid)) ? 1 : 0);
    return 1;
}

int l_world_get(lua_State* L) {
    ScriptVmImpl* impl = nullptr;
    world::World& w = require_world(L, impl);
    const world::Entity e = check_entity(L, 1);
    const std::string_view name = check_nonempty_name(L, 2, "component name");
    const world::ComponentId cid = w.find_component_id_by_name(name);
    if (cid == world::kInvalidComponentId) {
        lua_pushnil(L);
        return 1;
    }
    const void* raw = w.get_raw(e, cid);
    if (raw == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    const auto* meta = w.find_component_meta(cid);
    if (const auto dyn = impl->dynamic_components.find(std::string(name));
        dyn != impl->dynamic_components.end()) {
        if (meta != nullptr && meta->type_id == dyn->second.type_id &&
            meta->size == sizeof(ScriptComponentData)) {
            const auto& sc = *static_cast<const ScriptComponentData*>(raw);
            lua_createtable(L, 0, static_cast<int>(sc.fields.size()));
            for (const auto& [k, v] : sc.fields) {
                lua_pushlstring(L, k.empty() ? "" : k.data(), k.size());
                push_script_value(L, v);
                lua_rawset(L, -3);
            }
            return 1;
        }
    }
    if (impl->registry != nullptr) {
        if (const core::TypeDescriptor* td = impl->registry->find_by_name(name);
            td != nullptr && meta != nullptr && meta->type_id == td->id && meta->size == td->size) {
            push_reflected_struct(L, *impl->registry, *td, raw);
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}

int set_dynamic_component(lua_State* L, world::World& w, world::Entity e,
                          const DynamicComponentDef& def) {
    world::ComponentId cid = world::kInvalidComponentId;
    if (!ensure_dynamic_registered(w, def, cid) || !w.has_raw(e, cid)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    auto staged = read_script_kv_table(L, 3, "dynamic component");
    auto* sc = static_cast<ScriptComponentData*>(w.get_mut_raw(e, cid));
    if (sc == nullptr) {
        lua_pushboolean(L, 0);
        return 1;
    }
    for (auto& [k, v] : staged) {
        sc->fields.insert_or_assign(std::move(k), std::move(v));
    }
    lua_pushboolean(L, 1);
    return 1;
}

int l_world_set(lua_State* L) {
    ScriptVmImpl* impl = nullptr;
    world::World& w = require_world(L, impl);
    const world::Entity e = check_entity(L, 1);
    const std::string_view name = check_nonempty_name(L, 2, "component name");
    luaL_checktype(L, 3, LUA_TTABLE);
    if (!w.is_alive(e)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    if (const auto dyn = impl->dynamic_components.find(std::string(name));
        dyn != impl->dynamic_components.end()) {
        return set_dynamic_component(L, w, e, dyn->second);
    }

    const world::ComponentId cid = w.find_component_id_by_name(name);
    if (cid == world::kInvalidComponentId || impl->registry == nullptr) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const core::TypeDescriptor* td = impl->registry->find_by_name(name);
    const world::ComponentMeta* meta = w.find_component_meta(cid);
    const void* cur = w.get_raw(e, cid);
    if (td == nullptr || meta == nullptr || cur == nullptr || meta->type_id != td->id ||
        meta->size != td->size) {
        lua_pushboolean(L, 0);
        return 1;
    }
    std::string err;
    if (!write_reflected_struct_staged(
            L, 3, *impl->registry, *td, cur, [&]() { return w.get_mut_raw(e, cid); }, err)) {
        luaL_error(L, "%s", err.c_str());
    }
    lua_pushboolean(L, 1);
    return 1;
}

int add_dynamic_component(lua_State* L, world::World& w, world::Entity e,
                          const DynamicComponentDef& def, bool has_init) {
    world::ComponentId cid = world::kInvalidComponentId;
    if (!ensure_dynamic_registered(w, def, cid)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    ScriptComponentData data{def.defaults};
    if (has_init) {
        for (auto& [k, v] : read_script_kv_table(L, 3, "dynamic component")) {
            data.fields.insert_or_assign(std::move(k), std::move(v));
        }
    }
    lua_pushboolean(L, w.add_move_raw(e, cid, &data) != nullptr ? 1 : 0);
    return 1;
}

int l_world_add(lua_State* L) {
    ScriptVmImpl* impl = nullptr;
    world::World& w = require_world(L, impl);
    const world::Entity e = check_entity(L, 1);
    const std::string_view name = check_nonempty_name(L, 2, "component name");
    const bool has_init = !lua_isnoneornil(L, 3);
    if (has_init) {
        luaL_checktype(L, 3, LUA_TTABLE);
    }
    if (!w.is_alive(e)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    if (const auto dyn = impl->dynamic_components.find(std::string(name));
        dyn != impl->dynamic_components.end()) {
        return add_dynamic_component(L, w, e, dyn->second, has_init);
    }

    const world::ComponentId cid = w.find_component_id_by_name(name);
    if (cid == world::kInvalidComponentId) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const core::TypeDescriptor* td =
        impl->registry != nullptr ? impl->registry->find_by_name(name) : nullptr;
    const world::ComponentMeta* meta = w.find_component_meta(cid);
    if (has_init &&
        (td == nullptr || meta == nullptr || meta->type_id != td->id || meta->size != td->size)) {
        luaL_error(L, "component '%s' lacks matching TypeRegistry metadata for initializer",
                   std::string(name).c_str());
    }

    if (w.has_raw(e, cid)) {
        if (!has_init) {
            lua_pushboolean(L, 1);
            return 1;
        }
        const void* cur = w.get_raw(e, cid);
        std::string err;
        if (!write_reflected_struct_staged(
                L, 3, *impl->registry, *td, cur, [&]() { return w.get_mut_raw(e, cid); }, err)) {
            luaL_error(L, "%s", err.c_str());
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    if (has_init) {
        std::string err;
        if (!write_reflected_struct_add_staged(
                L, 3, *impl->registry, *td,
                [&](void* staged) -> void* {
                    return staged != nullptr ? w.add_move_raw(e, cid, staged)
                                             : w.add_raw(e, cid, nullptr);
                },
                err)) {
            luaL_error(L, "%s", err.c_str());
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    void* raw = w.add_raw(e, cid, nullptr);
    lua_pushboolean(L, raw != nullptr ? 1 : 0);
    return 1;
}

int l_world_remove(lua_State* L) {
    ScriptVmImpl* impl = nullptr;
    world::World& w = require_world(L, impl);
    const world::Entity e = check_entity(L, 1);
    const std::string_view name = check_nonempty_name(L, 2, "component name");
    const world::ComponentId cid = w.find_component_id_by_name(name);
    lua_pushboolean(L, (cid != world::kInvalidComponentId && w.remove_raw(e, cid)) ? 1 : 0);
    return 1;
}

int l_world_emit_event(lua_State* L) {
    ScriptVmImpl* impl = nullptr;
    world::World& w = require_world(L, impl);
    const std::string ev_name(check_nonempty_name(L, 1, "event name"));
    if (!feature_allows_event(*impl, ev_name, true)) {
        luaL_error(L, "feature '%s' is not declared to emit event '%s'",
                   impl->active_feature.c_str(), ev_name.c_str());
    }
    auto& ch = w.events().channel<ScriptEvent>();
    if (ch.current().size() >= impl->desc.max_events_per_frame) {
        luaL_error(L, "script event queue limit exceeded for frame");
    }

    ScriptEvent ev{};
    ev.name = ev_name;
    if (!lua_isnoneornil(L, 2)) {
        ev.entity = check_entity(L, 2);
    }
    if (!lua_isnoneornil(L, 3)) {
        ev.payload = read_script_kv_table(L, 3, "event payload");
    }
    ch.push(std::move(ev));
    lua_pushboolean(L, 1);
    return 1;
}

int l_world_read_events(lua_State* L) {
    ScriptVmImpl* impl = nullptr;
    world::World& w = require_world(L, impl);
    size_t nlen = 0U;
    const char* nstr = luaL_checklstring(L, 1, &nlen);
    const std::string_view ev_name(nstr != nullptr ? nstr : "", nlen);
    if (!feature_allows_event(*impl, ev_name, false)) {
        luaL_error(L, "feature '%s' is not declared to consume event '%s'",
                   impl->active_feature.c_str(), std::string(ev_name).c_str());
    }

    lua_newtable(L);
    const auto* ch = w.events().find_channel<ScriptEvent>();
    if (ch == nullptr) {
        return 1;
    }
    int idx = 1;
    ch->for_each([&](const ScriptEvent& ev) {
        if (ev.name != ev_name) {
            return;
        }
        if (!lua_checkstack(L, 6)) {
            luaL_error(L, "Luau stack overflow reading events");
        }
        lua_createtable(L, 0, 3);
        lua_pushlstring(L, ev.name.empty() ? "" : ev.name.data(), ev.name.size());
        lua_rawsetfield(L, -2, "name");
        if (ev.entity.is_valid()) {
            push_entity(L, ev.entity);
        } else {
            lua_pushnil(L);
        }
        lua_rawsetfield(L, -2, "entity");
        lua_createtable(L, 0, static_cast<int>(ev.payload.size()));
        for (const auto& [k, v] : ev.payload) {
            lua_pushlstring(L, k.empty() ? "" : k.data(), k.size());
            push_script_value(L, v);
            lua_rawset(L, -3);
        }
        lua_rawsetfield(L, -2, "payload");
        lua_rawseti(L, -2, idx++);
    });
    return 1;
}

} // namespace

void register_world_library(lua_State* L) {
    static const luaL_Reg kWorldFuncs[] = {
        {"spawn", l_world_spawn},
        {"despawn", l_world_despawn},
        {"is_alive", l_world_is_alive},
        {"entities_with", l_world_entities_with},
        {"define_component", l_world_define_component},
        {"has", l_world_has},
        {"add", l_world_add},
        {"remove", l_world_remove},
        {"get", l_world_get},
        {"set", l_world_set},
        {"emit_event", l_world_emit_event},
        {"read_events", l_world_read_events},
        {nullptr, nullptr},
    };
    luaL_register(L, "world", kWorldFuncs);
    lua_setreadonly(L, -1, 1);
    lua_pop(L, 1);
}

} // namespace astral::script::detail

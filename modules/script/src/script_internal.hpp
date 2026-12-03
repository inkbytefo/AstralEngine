#pragma once

#include "astral/script/script_engine.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <lua.h>
#include <lualib.h>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace astral::script {

namespace detail {

inline constexpr int kEntityUserdataTag = 1;
inline constexpr const char* kEntityMetatableName = "Astral.Entity";

struct AllocState {
    size_t budget_bytes = 16U * 1024U * 1024U;
    size_t used_bytes = 0U;
    bool exceeded = false;
};

struct ScriptComponentData {
    std::unordered_map<std::string, ScriptValue> fields;
};

struct DynamicComponentDef {
    std::string name;
    core::TypeId type_id = 0U;
    std::unordered_map<std::string, ScriptValue> defaults;
};

struct LoadedModule {
    std::string name;
    std::string feature_name;
    lua_State* thread = nullptr;
    int thread_ref = LUA_NOREF;
    int module_ref = LUA_NOREF;
};

struct StackGuard {
    lua_State* L = nullptr;
    int top = 0;
    explicit StackGuard(lua_State* state) noexcept : L(state), top(lua_gettop(state)) {}
    ~StackGuard() {
        if (L != nullptr) {
            lua_settop(L, top);
        }
    }
    StackGuard(const StackGuard&) = delete;
    StackGuard& operator=(const StackGuard&) = delete;
};

struct ScriptVmImpl {
    // AllocState MUST outlive lua_State* L (declared before L so ~ScriptVmImpl destroys L first).
    AllocState alloc_state{};
    ScriptVMDesc desc{};
    lua_State* L = nullptr;
    world::World* world = nullptr;
    const core::TypeRegistry* registry = nullptr;
    ScriptServices services{};

    uint64_t step_count = 0U;
    uint64_t last_steps = 0U;
    bool step_budget_exceeded = false;
    bool initialized = false;

    std::string active_feature;
    std::vector<std::string> module_order;
    std::unordered_map<std::string, LoadedModule> modules;
    std::unordered_map<std::string, FeatureManifest> features;
    std::unordered_map<std::string, DynamicComponentDef> dynamic_components;

    ~ScriptVmImpl() { shutdown_vm(); }
    void shutdown_vm() noexcept;
};

[[nodiscard]] ScriptVmImpl* get_impl(lua_State* L) noexcept;
void push_entity(lua_State* L, world::Entity e);
[[nodiscard]] bool try_read_entity(lua_State* L, int idx, world::Entity& out) noexcept;
[[nodiscard]] world::Entity check_entity(lua_State* L, int idx);

void push_vec2(lua_State* L, const math::Vec2& v);
void push_vec3(lua_State* L, const math::Vec3& v);
void push_vec4(lua_State* L, const math::Vec4& v);
void push_quat(lua_State* L, const math::Quat& q);
void push_color(lua_State* L, const math::Color& c);
void push_transform(lua_State* L, const math::Transform& t);
[[nodiscard]] bool try_read_vec3(lua_State* L, int idx, math::Vec3& out);
void push_script_value(lua_State* L, const ScriptValue& val);
[[nodiscard]] bool try_read_script_value(lua_State* L, int idx, ScriptValue& out);
[[nodiscard]] bool write_math_field(lua_State* L, int val_idx, const core::FieldDesc& f, void* fp,
                                    std::string& err_out);

// Reflection <-> Lua table conversion (script_reflect_bridge.cpp).
void push_reflected_struct(lua_State* L, const core::TypeRegistry& reg,
                           const core::TypeDescriptor& td, const void* ptr);
[[nodiscard]] bool
write_reflected_struct_staged(lua_State* L, int table_idx, const core::TypeRegistry& reg,
                              const core::TypeDescriptor& td, const void* current_ptr,
                              const std::function<void*()>& acquire_mut_fn, std::string& err_out);
[[nodiscard]] bool write_reflected_struct_add_staged(lua_State* L, int table_idx,
                                                     const core::TypeRegistry& reg,
                                                     const core::TypeDescriptor& td,
                                                     const std::function<void*(void*)>& add_move_fn,
                                                     std::string& err_out);

// Binding registration helpers.
void register_entity_metatable(lua_State* L);
void register_world_library(lua_State* L);
void register_service_libraries(lua_State* L);
void bind_module_require(lua_State* thread, std::string_view feature_name);

// Sandbox, memory/step budgeting, and Luau compiler helpers (script_vm_budget.cpp).
void* budgeted_lua_alloc(void* ud, void* ptr, size_t osize, size_t nsize);
void strip_unsafe_globals(lua_State* L);
[[nodiscard]] core::Result<std::string> compile_luau_source(std::string_view source);
[[nodiscard]] bool ensure_headroom(ScriptVmImpl& impl, size_t bytecode_size) noexcept;
[[nodiscard]] core::Error translate_luau_exception(ScriptVmImpl& impl, const std::exception& ex);
[[nodiscard]] core::Result<void> run_budgeted_pcall(ScriptVmImpl& impl, lua_State* thread,
                                                    int nargs, int nresults,
                                                    std::string_view feature_ctx);

} // namespace detail

} // namespace astral::script

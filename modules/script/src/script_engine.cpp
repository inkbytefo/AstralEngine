#include "script_internal.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <string>
#include <unordered_set>
#include <vector>

namespace astral::script {

namespace detail {

namespace {

struct LuaRefGuard {
    lua_State* L = nullptr;
    int ref = LUA_NOREF;

    LuaRefGuard() noexcept = default;
    LuaRefGuard(lua_State* state, int r) noexcept : L(state), ref(r) {}
    ~LuaRefGuard() {
        if (L != nullptr && ref != LUA_NOREF) {
            lua_unref(L, ref);
        }
    }
    int release() noexcept {
        const int r = ref;
        ref = LUA_NOREF;
        return r;
    }
    LuaRefGuard(const LuaRefGuard&) = delete;
    LuaRefGuard& operator=(const LuaRefGuard&) = delete;
};

void release_module_refs(lua_State* L, LoadedModule& mod) noexcept {
    if (L != nullptr) {
        if (mod.module_ref != LUA_NOREF) {
            lua_unref(L, mod.module_ref);
            mod.module_ref = LUA_NOREF;
        }
        if (mod.thread_ref != LUA_NOREF) {
            lua_unref(L, mod.thread_ref);
            mod.thread_ref = LUA_NOREF;
        }
    }
    mod.thread = nullptr;
}

[[nodiscard]] core::Result<LoadedModule> stage_module_chunk(ScriptVmImpl& impl,
                                                            std::string_view module_name,
                                                            const std::string& bytecode,
                                                            std::string_view feature_name) {
    lua_State* L = impl.L;
    StackGuard main_guard(L);

    lua_State* thread = lua_newthread(L);
    if (thread == nullptr) {
        return core::Error::make(core::ErrorCode::OutOfMemory, "Failed to allocate Luau thread");
    }
    LuaRefGuard thread_guard(L, lua_ref(L, -1));
    lua_pop(L, 1);
    luaL_sandboxthread(thread);
    bind_module_require(thread, feature_name);

    const std::string chunk_name = "@" + std::string(module_name);
    if (luau_load(thread, chunk_name.c_str(), bytecode.data(), bytecode.size(), 0) != LUA_OK) {
        const char* err = lua_tostring(thread, -1);
        return core::Error::make(core::ErrorCode::ValidationFailed,
                                 err != nullptr ? err : "luau_load failed");
    }
    if (auto r = run_budgeted_pcall(impl, thread, 0, 1, feature_name); !r) {
        return r.error();
    }
    if (!lua_istable(thread, -1)) {
        return core::Error::make(core::ErrorCode::ValidationFailed,
                                 "Luau module must return a table");
    }

    lua_rawgetfield(thread, -1, "on_init");
    if (lua_isfunction(thread, -1)) {
        if (auto init_res = run_budgeted_pcall(impl, thread, 0, 0, feature_name); !init_res) {
            return init_res.error();
        }
    } else {
        lua_pop(thread, 1);
    }

    LuaRefGuard mod_guard(L, lua_ref(thread, -1));
    lua_pop(thread, 1);
    return LoadedModule{std::string(module_name), std::string(feature_name), thread,
                        thread_guard.release(), mod_guard.release()};
}

[[nodiscard]] core::Result<void>
validate_feature_batch(const ScriptVmImpl& impl, const FeatureManifest& manifest,
                       std::span<const std::pair<std::string, std::string>> named_sources) {
    std::unordered_set<std::string_view> seen;
    seen.reserve(named_sources.size());
    for (const auto& [mod_name, source] : named_sources) {
        (void)source;
        if (mod_name.empty()) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Feature module name must not be empty");
        }
        if (!seen.insert(mod_name).second) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Duplicate module name in FeatureManifest: " + mod_name);
        }
        const auto it = impl.modules.find(mod_name);
        if (it != impl.modules.end() && it->second.feature_name != manifest.name) {
            return core::Error::make(core::ErrorCode::ValidationFailed,
                                     "Module '" + mod_name + "' belongs to feature '" +
                                         it->second.feature_name + "'");
        }
    }
    return core::Result<void>::success();
}

} // namespace

} // namespace detail

void detail::ScriptVmImpl::shutdown_vm() noexcept {
    if (L != nullptr) {
        for (auto& [k, mod] : modules) {
            (void)k;
            detail::release_module_refs(L, mod);
        }
        modules.clear();
        module_order.clear();
        features.clear();
        dynamic_components.clear();
        lua_callbacks(L)->interrupt = nullptr;
        lua_close(L);
        L = nullptr;
    }
    initialized = false;
}

ScriptEngine::ScriptEngine() : impl_(std::make_unique<detail::ScriptVmImpl>()) {}

ScriptEngine::~ScriptEngine() {
    shutdown();
}

ScriptEngine::ScriptEngine(ScriptEngine&&) noexcept = default;

ScriptEngine& ScriptEngine::operator=(ScriptEngine&& other) noexcept {
    if (this != &other) {
        shutdown();
        impl_ = std::move(other.impl_);
    }
    return *this;
}

core::Result<std::unique_ptr<ScriptEngine>> ScriptEngine::create(const ScriptVMDesc& desc) {
    auto eng = std::make_unique<ScriptEngine>();
    if (auto r = eng->init(desc); !r) {
        return r.error();
    }
    return eng;
}

core::Result<void> ScriptEngine::init(const ScriptVMDesc& desc) {
    constexpr size_t kMinBudget = 256U * 1024U;
    constexpr size_t kMaxBudget = 512U * 1024U * 1024U;
    if (desc.memory_budget_bytes < kMinBudget || desc.memory_budget_bytes > kMaxBudget ||
        desc.instruction_budget_per_call == 0U || desc.max_events_per_frame == 0U ||
        desc.max_dynamic_components == 0U) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid ScriptVMDesc");
    }
    if (!impl_) {
        impl_ = std::make_unique<detail::ScriptVmImpl>();
    }
    impl_->shutdown_vm();

    impl_->desc = desc;
    impl_->alloc_state = {desc.memory_budget_bytes, 0U, false};
    impl_->L = lua_newstate(&detail::budgeted_lua_alloc, &impl_->alloc_state);
    if (impl_->L == nullptr) {
        return core::Error::make(core::ErrorCode::OutOfMemory, "Failed to allocate Luau VM");
    }
    lua_callbacks(impl_->L)->userdata = impl_.get();

    try {
        luaL_openlibs(impl_->L);
        detail::strip_unsafe_globals(impl_->L);
        detail::register_entity_metatable(impl_->L);
        detail::register_world_library(impl_->L);
        detail::register_service_libraries(impl_->L);
        // Freeze shared globals and built-in libraries so modules cannot mutate shared VM state.
        luaL_sandbox(impl_->L);
    } catch (const std::exception& ex) {
        const bool oom = impl_->alloc_state.exceeded;
        impl_->shutdown_vm();
        return core::Error::make(oom ? core::ErrorCode::OutOfMemory
                                     : core::ErrorCode::InternalError,
                                 oom ? "Luau VM memory budget exceeded during init" : ex.what());
    }

    impl_->initialized = true;
    return core::Result<void>::success();
}

void ScriptEngine::shutdown() noexcept {
    if (impl_) {
        impl_->shutdown_vm();
    }
}

bool ScriptEngine::is_initialized() const noexcept {
    return impl_ && impl_->initialized && impl_->L != nullptr;
}

void ScriptEngine::bind_context(world::World* world, const core::TypeRegistry* registry,
                                ScriptServices services) noexcept {
    if (!impl_) {
        return;
    }
    impl_->world = world;
    impl_->registry = registry;
    impl_->services = services;
}

core::Result<void> ScriptEngine::load_module(std::string_view module_name,
                                             std::string_view luau_source,
                                             std::string_view feature_name) {
    if (!is_initialized()) {
        return core::Error::make(core::ErrorCode::NotFound, "ScriptEngine is not initialized");
    }
    if (module_name.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "module_name must not be empty");
    }
    const std::string key(module_name);
    if (const auto existing = impl_->modules.find(key);
        existing != impl_->modules.end() && existing->second.feature_name != feature_name) {
        return core::Error::make(core::ErrorCode::ValidationFailed,
                                 "Module '" + key + "' belongs to feature '" +
                                     existing->second.feature_name + "'");
    }

    auto bytecode = detail::compile_luau_source(luau_source);
    if (!bytecode) {
        return bytecode.error();
    }
    if (!detail::ensure_headroom(*impl_, bytecode.value().size())) {
        return core::Error::make(core::ErrorCode::OutOfMemory,
                                 "Luau VM memory headroom insufficient to stage module");
    }

    impl_->alloc_state.exceeded = false;
    core::Result<detail::LoadedModule> staged =
        core::Error::make(core::ErrorCode::InternalError, "module stage uninitialized");
    try {
        staged = detail::stage_module_chunk(*impl_, module_name, bytecode.value(), feature_name);
    } catch (const std::exception& ex) {
        return detail::translate_luau_exception(*impl_, ex);
    }
    if (!staged) {
        return staged.error();
    }

    // Atomic commit: replace existing live module (if any) and reclaim its old thread/table.
    auto it = impl_->modules.find(key);
    if (it != impl_->modules.end()) {
        detail::release_module_refs(impl_->L, it->second);
        it->second = std::move(staged.value());
    } else {
        impl_->modules.emplace(key, std::move(staged.value()));
        if (std::find(impl_->module_order.begin(), impl_->module_order.end(), key) ==
            impl_->module_order.end()) {
            impl_->module_order.push_back(key);
        }
    }
    return core::Result<void>::success();
}

core::Result<void>
ScriptEngine::load_feature(const FeatureManifest& manifest,
                           std::span<const std::pair<std::string, std::string>> named_sources) {
    if (!is_initialized()) {
        return core::Error::make(core::ErrorCode::NotFound, "ScriptEngine is not initialized");
    }
    if (manifest.name.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "FeatureManifest name must not be empty");
    }
    if (auto valid = detail::validate_feature_batch(*impl_, manifest, named_sources); !valid) {
        return valid.error();
    }

    const auto prev_manifest_it = impl_->features.find(manifest.name);
    const bool had_prev_manifest = prev_manifest_it != impl_->features.end();
    FeatureManifest saved_manifest =
        had_prev_manifest ? prev_manifest_it->second : FeatureManifest{};
    impl_->features.insert_or_assign(manifest.name, manifest);

    // Evacuate all currently loaded modules of this feature before staging so reloaded modules
    // cannot bind to stale v1 helpers and dropped modules are cleanly pruned on commit.
    std::vector<detail::LoadedModule> replaced_prev;
    std::unordered_set<std::string> touched_names;
    const std::vector<std::string> prev_order = impl_->module_order;
    for (const std::string& name : prev_order) {
        if (auto it = impl_->modules.find(name);
            it != impl_->modules.end() && it->second.feature_name == manifest.name) {
            replaced_prev.push_back(std::move(it->second));
            impl_->modules.erase(it);
        }
    }

    auto rollback = [&]() {
        for (const std::string& name : touched_names) {
            if (auto it = impl_->modules.find(name); it != impl_->modules.end()) {
                detail::release_module_refs(impl_->L, it->second);
                impl_->modules.erase(it);
            }
        }
        for (detail::LoadedModule& old_mod : replaced_prev) {
            std::string key = old_mod.name;
            impl_->modules.emplace(std::move(key), std::move(old_mod));
        }
        impl_->module_order = prev_order;
        if (had_prev_manifest) {
            impl_->features.insert_or_assign(manifest.name, std::move(saved_manifest));
        } else {
            impl_->features.erase(manifest.name);
        }
    };

    for (const auto& [mod_name, source] : named_sources) {
        if (auto r = load_module(mod_name, source, manifest.name); !r) {
            rollback();
            return r.error();
        }
        touched_names.insert(mod_name);
    }

    for (detail::LoadedModule& old_mod : replaced_prev) {
        if (!touched_names.contains(old_mod.name)) {
            impl_->module_order.erase(
                std::remove(impl_->module_order.begin(), impl_->module_order.end(), old_mod.name),
                impl_->module_order.end());
        }
        detail::release_module_refs(impl_->L, old_mod);
    }
    return core::Result<void>::success();
}

bool ScriptEngine::unload_module(std::string_view module_name) {
    if (!is_initialized()) {
        return false;
    }
    const auto it = impl_->modules.find(std::string(module_name));
    if (it == impl_->modules.end()) {
        return false;
    }
    detail::release_module_refs(impl_->L, it->second);
    impl_->modules.erase(it);
    impl_->module_order.erase(
        std::remove(impl_->module_order.begin(), impl_->module_order.end(), module_name),
        impl_->module_order.end());
    return true;
}

bool ScriptEngine::has_module(std::string_view module_name) const noexcept {
    return is_initialized() &&
           impl_->modules.find(std::string(module_name)) != impl_->modules.end();
}

std::vector<std::string> ScriptEngine::loaded_modules() const {
    return is_initialized() ? impl_->module_order : std::vector<std::string>{};
}

namespace {

[[nodiscard]] core::Result<void> dispatch_hook(detail::ScriptVmImpl& impl, const char* hook_name,
                                               float dt) {
    if (!std::isfinite(dt) || dt < 0.0f) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "dt must be finite and >= 0");
    }
    const std::vector<std::string> names = impl.module_order;
    for (const std::string& name : names) {
        const auto it = impl.modules.find(name);
        if (it == impl.modules.end() || it->second.thread == nullptr ||
            it->second.module_ref == LUA_NOREF) {
            continue;
        }
        lua_State* thread = it->second.thread;
        impl.alloc_state.exceeded = false;
        try {
            detail::StackGuard guard(thread);
            lua_getref(thread, it->second.module_ref);
            lua_rawgetfield(thread, -1, hook_name);
            if (!lua_isfunction(thread, -1)) {
                continue;
            }
            lua_pushnumber(thread, static_cast<double>(dt));
            if (auto r = detail::run_budgeted_pcall(impl, thread, 1, 0, it->second.feature_name);
                !r) {
                return r.error();
            }
        } catch (const std::exception& ex) {
            return detail::translate_luau_exception(impl, ex);
        }
    }
    return core::Result<void>::success();
}

} // namespace

core::Result<void> ScriptEngine::call_update(float dt) {
    if (!is_initialized()) {
        return core::Error::make(core::ErrorCode::NotFound, "ScriptEngine is not initialized");
    }
    return dispatch_hook(*impl_, "on_update", dt);
}

core::Result<void> ScriptEngine::call_fixed_update(float fixed_dt) {
    if (!is_initialized()) {
        return core::Error::make(core::ErrorCode::NotFound, "ScriptEngine is not initialized");
    }
    return dispatch_hook(*impl_, "on_fixed_update", fixed_dt);
}

core::Result<ScriptValue> ScriptEngine::eval(std::string_view luau_source) {
    if (!is_initialized()) {
        return core::Error::make(core::ErrorCode::NotFound, "ScriptEngine is not initialized");
    }
    auto bytecode = detail::compile_luau_source(luau_source);
    if (!bytecode) {
        return bytecode.error();
    }
    if (!detail::ensure_headroom(*impl_, bytecode.value().size())) {
        return core::Error::make(core::ErrorCode::OutOfMemory,
                                 "Luau VM memory headroom insufficient for eval");
    }

    lua_State* L = impl_->L;
    impl_->alloc_state.exceeded = false;
    try {
        detail::StackGuard guard(L);
        lua_State* thread = lua_newthread(L);
        if (thread == nullptr) {
            return core::Error::make(core::ErrorCode::OutOfMemory,
                                     "Failed to allocate eval thread");
        }
        luaL_sandboxthread(thread);
        detail::bind_module_require(thread, {});

        if (luau_load(thread, "@eval", bytecode.value().data(), bytecode.value().size(), 0) !=
            LUA_OK) {
            const char* err = lua_tostring(thread, -1);
            return core::Error::make(core::ErrorCode::ValidationFailed,
                                     err != nullptr ? err : "luau_load failed");
        }
        if (auto r = detail::run_budgeted_pcall(*impl_, thread, 0, 1, {}); !r) {
            return r.error();
        }
        ScriptValue out{};
        if (!detail::try_read_script_value(thread, -1, out)) {
            return core::Error::make(core::ErrorCode::ValidationFailed,
                                     "eval returned unsupported value type");
        }
        return out;
    } catch (const std::exception& ex) {
        return detail::translate_luau_exception(*impl_, ex);
    }
}

void ScriptEngine::collect_garbage() noexcept {
    if (is_initialized()) {
        try {
            lua_gc(impl_->L, LUA_GCCOLLECT, 0);
        } catch (...) {}
    }
}

size_t ScriptEngine::memory_used_bytes() const noexcept {
    return impl_ ? impl_->alloc_state.used_bytes : 0U;
}

size_t ScriptEngine::memory_budget_bytes() const noexcept {
    return impl_ ? impl_->alloc_state.budget_bytes : 0U;
}

uint64_t ScriptEngine::last_call_steps() const noexcept {
    return impl_ ? impl_->last_steps : 0U;
}

} // namespace astral::script

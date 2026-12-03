#include "script_internal.hpp"

#include <Luau/Compiler.h>
#include <algorithm>
#include <cstdlib>
#include <string>

namespace astral::script::detail {

namespace {

struct ActiveFeatureGuard {
    ScriptVmImpl& impl;
    lua_Callbacks* cb;
    std::string prev_feature;

    ActiveFeatureGuard(ScriptVmImpl& i, lua_Callbacks* callbacks, std::string_view feat)
        : impl(i), cb(callbacks), prev_feature(std::move(i.active_feature)) {
        impl.active_feature.assign(feat);
    }
    ~ActiveFeatureGuard() {
        cb->interrupt = nullptr;
        impl.last_steps = impl.step_count;
        impl.active_feature = std::move(prev_feature);
    }
    ActiveFeatureGuard(const ActiveFeatureGuard&) = delete;
    ActiveFeatureGuard& operator=(const ActiveFeatureGuard&) = delete;
};

void step_budget_interrupt(lua_State* L, int gc) {
    if (gc >= 0) {
        return; // Do not abort inside GC sweeps.
    }
    auto* impl = get_impl(L);
    if (impl == nullptr) {
        return;
    }
    ++impl->step_count;
    if (impl->step_count > impl->desc.instruction_budget_per_call) {
        impl->step_budget_exceeded = true;
        luaL_error(L, "script instruction step budget exceeded");
    }
}

} // namespace

void* budgeted_lua_alloc(void* ud, void* ptr, size_t osize, size_t nsize) {
    auto* state = static_cast<AllocState*>(ud);
    if (nsize == 0U) {
        if (ptr != nullptr) {
            state->used_bytes = state->used_bytes >= osize ? (state->used_bytes - osize) : 0U;
            std::free(ptr);
        }
        return nullptr;
    }
    const size_t prev = ptr != nullptr ? osize : 0U;
    if (ptr != nullptr && nsize == prev) {
        return ptr;
    }
    if (nsize > prev) {
        const size_t delta = nsize - prev;
        if (delta > state->budget_bytes || state->used_bytes > state->budget_bytes - delta) {
            state->exceeded = true;
            return nullptr;
        }
    }
    void* next = ptr != nullptr ? std::realloc(ptr, nsize) : std::malloc(nsize);
    if (next == nullptr) {
        if (ptr != nullptr && nsize <= prev) {
            return ptr; // Luau requires shrinking reallocs never to fail.
        }
        state->exceeded = true;
        return nullptr;
    }
    if (nsize >= prev) {
        state->used_bytes += (nsize - prev);
    } else {
        state->used_bytes =
            state->used_bytes >= (prev - nsize) ? (state->used_bytes - (prev - nsize)) : 0U;
    }
    return next;
}

void strip_unsafe_globals(lua_State* L) {
    static constexpr const char* kBlocked[] = {
        "debug",   "io",      "package",        "dofile",   "loadfile", "loadstring",
        "getfenv", "setfenv", "collectgarbage", "newproxy", "require",
    };
    for (const char* name : kBlocked) {
        lua_pushnil(L);
        lua_setglobal(L, name);
    }
    // Strip OS execution helpers while keeping safe clock/time/difftime/date.
    lua_getglobal(L, "os");
    if (lua_istable(L, -1)) {
        static constexpr const char* kBlockedOs[] = {
            "execute", "exit", "getenv", "remove", "rename", "setlocale", "tmpname",
        };
        for (const char* field : kBlockedOs) {
            lua_pushnil(L);
            lua_setfield(L, -2, field);
        }
    }
    lua_pop(L, 1);
}

core::Result<std::string> compile_luau_source(std::string_view source) {
    Luau::CompileOptions opts{};
    opts.optimizationLevel = 1;
    opts.debugLevel = 1;
    std::string bytecode = Luau::compile(std::string(source), opts);
    if (bytecode.empty()) {
        return core::Error::make(core::ErrorCode::ValidationFailed, "Luau compiler returned empty");
    }
    if (bytecode[0] == '\0') {
        return core::Error::make(core::ErrorCode::ValidationFailed, bytecode.substr(1U));
    }
    return bytecode;
}

bool ensure_headroom(ScriptVmImpl& impl, size_t bytecode_size) noexcept {
    const size_t headroom = std::max<size_t>(16384U, bytecode_size * 2U);
    if (headroom <= impl.alloc_state.budget_bytes &&
        impl.alloc_state.used_bytes <= impl.alloc_state.budget_bytes - headroom) {
        return true;
    }
    if (impl.L != nullptr) {
        try {
            lua_gc(impl.L, LUA_GCCOLLECT, 0);
        } catch (...) {
            return false;
        }
    }
    return headroom <= impl.alloc_state.budget_bytes &&
           impl.alloc_state.used_bytes <= impl.alloc_state.budget_bytes - headroom;
}

core::Error translate_luau_exception(ScriptVmImpl& impl, const std::exception& ex) {
    const bool oom = impl.alloc_state.exceeded;
    if (oom && impl.L != nullptr) {
        try {
            lua_gc(impl.L, LUA_GCCOLLECT, 0);
        } catch (...) {}
    }
    return core::Error::make(oom ? core::ErrorCode::OutOfMemory : core::ErrorCode::ValidationFailed,
                             oom ? "Luau VM memory budget exceeded" : ex.what());
}

ScriptVmImpl* get_impl(lua_State* L) noexcept {
    if (L == nullptr) {
        return nullptr;
    }
    return static_cast<ScriptVmImpl*>(lua_callbacks(L)->userdata);
}

core::Result<void> run_budgeted_pcall(ScriptVmImpl& impl, lua_State* thread, int nargs,
                                      int nresults, std::string_view feature_ctx) {
    impl.step_count = 0U;
    impl.step_budget_exceeded = false;
    impl.alloc_state.exceeded = false;

    lua_Callbacks* cb = lua_callbacks(impl.L);
    ActiveFeatureGuard feature_guard(impl, cb, feature_ctx);
    cb->interrupt = &step_budget_interrupt;
    const int rc = lua_pcall(thread, nargs, nresults, 0);

    if (rc == LUA_OK) {
        if (impl.step_budget_exceeded) {
            if (nresults > 0) {
                lua_pop(thread, nresults);
            }
            return core::Error::make(core::ErrorCode::OutOfRange,
                                     "script instruction step budget exceeded");
        }
        return core::Result<void>::success();
    }
    std::string msg = "Luau runtime error";
    if (lua_isstring(thread, -1)) {
        size_t len = 0U;
        const char* s = lua_tolstring(thread, -1, &len);
        msg.assign(s != nullptr ? s : "", len);
    }
    lua_pop(thread, 1);

    if (rc == LUA_ERRMEM || impl.alloc_state.exceeded) {
        lua_gc(impl.L, LUA_GCCOLLECT, 0);
        return core::Error::make(core::ErrorCode::OutOfMemory, "Luau VM memory budget exceeded");
    }
    if (impl.step_budget_exceeded) {
        return core::Error::make(core::ErrorCode::OutOfRange, msg);
    }
    return core::Error::make(core::ErrorCode::ValidationFailed, msg);
}

} // namespace astral::script::detail

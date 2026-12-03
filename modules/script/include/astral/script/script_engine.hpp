#pragma once

#include "astral/core/reflect.hpp"
#include "astral/core/result.hpp"
#include "astral/script/types.hpp"
#include "astral/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace astral::script {

namespace detail {
struct ScriptVmImpl;
} // namespace detail

// Sandboxed Luau scripting runtime (Layer 2, ADR-012).
// - Zero mutable globals; all VM state lives inside Impl.
// - Enforces per-VM heap cap (custom lua_Alloc) and deterministic safepoint instruction budgets.
// - Atomic staged hot-reload: compilation or init errors keep the previous live module intact.
// - Zero Luau headers leak into public headers.
class ScriptEngine {
public:
    ScriptEngine();
    ~ScriptEngine();

    ScriptEngine(const ScriptEngine&) = delete;
    ScriptEngine& operator=(const ScriptEngine&) = delete;
    ScriptEngine(ScriptEngine&&) noexcept;
    ScriptEngine& operator=(ScriptEngine&&) noexcept;

    [[nodiscard]] static core::Result<std::unique_ptr<ScriptEngine>>
    create(const ScriptVMDesc& desc = {});

    [[nodiscard]] core::Result<void> init(const ScriptVMDesc& desc = {});
    void shutdown() noexcept;
    [[nodiscard]] bool is_initialized() const noexcept;

    // Binds non-owning ECS World, TypeRegistry, and narrow Layer-3 service facades.
    // Caller must ensure pointed-to objects outlive script invocations or rebind to nullptr first.
    void bind_context(world::World* world, const core::TypeRegistry* registry,
                      ScriptServices services = {}) noexcept;

    // Compiles and executes `luau_source` in a staged sandboxed module environment.
    // On failure, the previously loaded module with `module_name` (if any) stays active untouched.
    [[nodiscard]] core::Result<void> load_module(std::string_view module_name,
                                                 std::string_view luau_source,
                                                 std::string_view feature_name = {});

    // Registers a FeatureManifest and atomically loads all its modules (ordered as supplied).
    // If any module fails to compile or initialize, rolls back all newly staged modules of this
    // call while preserving any previously active modules.
    [[nodiscard]] core::Result<void>
    load_feature(const FeatureManifest& manifest,
                 std::span<const std::pair<std::string, std::string>> named_sources);

    bool unload_module(std::string_view module_name);
    [[nodiscard]] bool has_module(std::string_view module_name) const noexcept;
    [[nodiscard]] std::vector<std::string> loaded_modules() const;

    // Invokes `on_update(dt)` / `on_fixed_update(fixed_dt)` on every loaded module in deterministic
    // registration order with a fresh per-call instruction step budget.
    [[nodiscard]] core::Result<void> call_update(float dt);
    [[nodiscard]] core::Result<void> call_fixed_update(float fixed_dt);

    // Evaluates a sandboxed Luau expression/chunk returning a scalar, string, or Vec3.
    [[nodiscard]] core::Result<ScriptValue> eval(std::string_view luau_source);

    // Runs a full Luau garbage collection cycle to reclaim dead objects immediately.
    void collect_garbage() noexcept;

    [[nodiscard]] size_t memory_used_bytes() const noexcept;
    [[nodiscard]] size_t memory_budget_bytes() const noexcept;
    [[nodiscard]] uint64_t last_call_steps() const noexcept;

private:
    std::unique_ptr<detail::ScriptVmImpl> impl_;
};

} // namespace astral::script

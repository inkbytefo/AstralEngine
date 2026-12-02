---
name: add-component
description: Add a new reflected ECS component across C++20 headers, TypeRegistry, serialization, editor InspectorDom, Luau .d.luau bindings, and unit tests.
---

# Add an ECS Component

## Steps

1. **Choose owning module:**
   - Core spatial/identity components belong in `modules/world/include/astral/world/`.
   - Domain descriptors belong in their own Layer 1/2 module (`physics`, `render`, `audio`, `script`) depending only on `core` types (`math`, `AssetId`, `Handle<T>`).
   - Game-specific components belong in the game's `FeatureSet` folder (never inside engine modules).
2. **Define a plain data struct (`<= 25` members, `#pragma once`, zero vendor types):**
   - Provide sensible default member initializers so default-constructed entities are valid.
   - Choose `StoragePolicy::SparseSet` only for high-churn tags/markers; use default archetype table storage otherwise.
3. **Add single-source reflection (`ASTRAL_REFLECT`):**
   - Reflect every persistent field with appropriate attributes (`Range`, `Color`, `AssetRef`, `Degrees`, `ReadOnly`) so `core::Visitor` (JSON + binary), `editor_core::InspectorDom`, and `agent_control` work automatically with zero extra UI code.
4. **Register in `TypeRegistry`:**
   - Register the component in the module's `register_types(core::TypeRegistry&)` entry point (no static-init globals).
   - If script-visible, confirm `script::emit_type_definitions()` exposes it in `astral.d.luau`.
5. **Write focused unit tests:**
   - Test ECS insert/query/change-detection/remove, binary + JSON `Visitor` round-trip, and (if applicable) `editor_core` property inspection and undo/redo.
6. **Verify guardrails & tests:**
   - Run `build` and `test` skills (`guardrail` + `unit`).

## Completion Criterion

The component compiles cleanly with zero warnings, round-trips through JSON and binary `Visitor`, appears in `TypeRegistry`, and passes all `guardrail` and `unit` CTest suites.

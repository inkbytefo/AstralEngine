---
name: add-module
description: Add a new engine module or dependency edge while preserving AstralEngine v4's strict downward layer DAG, public header isolation, CMake graph, and documentation sync.
---

# Add an Engine Module or Dependency Edge

## Steps

1. **Author or update the ADR first:**
   - Create `docs/decisions/ADR-NNN.md` (via the `add-adr` skill) justifying the module's responsibility, layer number, dependencies, reference licenses, rejected alternatives, and complexity cost.
2. **Verify strict downward layer rule:**
   - Confirm every dependency satisfies `layer(dep) < layer(module)` (zero horizontal or cyclic edges).
   - Runtime modules (L0–L3 except `editor_core`) never depend on `editor_core`, `editor`, or Dear ImGui.
3. **Update the authoritative manifest and docs in the same change:**
   - Add the module and exact direct `deps` to `tools/module_layers.json`.
   - Update the Mermaid diagram and module table in `docs/Architecture.md`.
4. **Scaffold the module layout:**
   ```text
   modules/<name>/
     CMakeLists.txt
     include/astral/<name>/
     src/
     tests/
   ```
   - Register with `astral_add_module(...)` and `astral_apply_compiler_flags(...)` so `astral_module_graph.json` exports its dependencies and zero-warning flags apply.
   - Keep all third-party libraries `PRIVATE` and included with `SYSTEM`.
5. **Verify all guardrails:**
   - Run `ctest --test-dir build -L guardrail --output-on-failure` and confirm `guardrail_layers`, `guardrail_public_headers`, `guardrail_editor_isolation`, `guardrail_sizes`, and `guardrail_docs` all pass.

## Completion Criterion

The new module/edge is documented in an ADR and `docs/Architecture.md`, matches `tools/module_layers.json`, compiles standalone with zero warnings, and passes every `guardrail` test.

# AstralEngine v4 — Agent Operating Manual (`AGENTS.md`)

Authoritative engineering rules for all agents working in this repository.

## Context Pointers

Load on demand when the matching branch applies:
- System DAG, invariants, frame loop, roadmap → [`docs/Architecture.md`](docs/Architecture.md)
- Subsystem design rationale & reference licenses → [`docs/decisions/README.md`](docs/decisions/README.md) and the relevant `docs/decisions/ADR-NNN.md`
- Building Debug/Release or checking zero warnings → [`.agents/skills/build/SKILL.md`](.agents/skills/build/SKILL.md)
- Running unit, guardrail, headless GPU, or golden tests → [`.agents/skills/test/SKILL.md`](.agents/skills/test/SKILL.md)
- Fresh-context wave review before committing → [`.agents/skills/review/SKILL.md`](.agents/skills/review/SKILL.md)
- Adding an ECS component (C++, reflection, editor, Luau) → [`.agents/skills/add-component/SKILL.md`](.agents/skills/add-component/SKILL.md)
- Adding a new engine module or changing layer edges → [`.agents/skills/add-module/SKILL.md`](.agents/skills/add-module/SKILL.md)
- Recording a new or revised architectural decision → [`.agents/skills/add-adr/SKILL.md`](.agents/skills/add-adr/SKILL.md)
- Driving the live/headless engine via MCP / JSON-RPC → [`.agents/skills/agent-drive/SKILL.md`](.agents/skills/agent-drive/SKILL.md)

## Hard Invariants (Enforced by CTest)

1. **Strict downward layers:** Every dependency must satisfy `layer(dep) < layer(module)` as declared in `tools/module_layers.json`. Update `tools/module_layers.json`, `docs/Architecture.md`, and write/update an ADR before adding any edge.
2. **Zero vendor leakage in public headers:** `modules/*/include/` includes only C++20 standard headers and lower-layer `astral/*` headers. Isolate Vulkan, SDL3, Jolt, Slang, Luau, `miniaudio`, `fastgltf`, `stb_*`, and Dear ImGui strictly in `src/`.
3. **Editor isolation:** Runtime modules (`core` through `app`), tools, and games never include or link `editor_core`, `editor`, or Dear ImGui.
4. **Size budgets (`tools/size_budget.json`):**
   - Source/header file: `<= 600` non-empty lines
   - Function body: `<= 80` lines
   - Struct/class: `<= 25` data members
   Split proactively by cohesive responsibility rather than requesting exceptions.
5. **Zero mutable globals or singletons:** Inject dependencies via constructors or narrow non-owning service views.
6. **Zero compiler warnings** in both Debug and Release builds (`/W4 /WX` on MSVC, `-Wall -Wextra -Wpedantic -Werror` on Clang/GCC). Include third-party targets with `SYSTEM` so engine strictness never weakens.
7. **Zero Vulkan Validation Layer errors or warnings** in headless GPU tests.
8. **Clean-room references:** Study dossiers in `D:\dev\RefEngines\_analysis\` for architecture ideas only; write 100% original code and record every reference's verified license in its ADR.

## C++20 Code Style

Formatting is enforced by [`.clang-format`](.clang-format) (run `clang-format -i` on touched C++ files).

- **Standard:** C++20 (`CMAKE_CXX_STANDARD 20`, extensions OFF). Portable across Windows (primary), Linux, and macOS; gate OS calls inside `modules/platform/src/` or `modules/core/src/`.
- **Headers:** Start every header with `#pragma once`. Include what you use; order includes: (1) own header, (2) `astral/*`, (3) C++ standard library.
- **Naming:**
  - Files: `snake_case.hpp`, `snake_case.cpp`, `snake_case.slang`
  - Namespaces: `astral`, `astral::<module>` (`astral::rhi`, `astral::physics`, `astral::render`, ...)
  - Types, structs, classes, enums, concepts: `PascalCase`
  - Functions, methods, local variables, struct public fields: `snake_case`
  - Private class members: `trailing_underscore_`
  - Compile-time constants & enum values: `kPascalCase` (for `constexpr` constants) / `PascalCase` (for `enum class` enumerators)
  - Macros: `ASTRAL_UPPER_SNAKE_CASE` (use sparingly; prefer `constexpr`, concepts, and templates)
  - Interfaces (pure virtual): `I` prefix (`ILogSink`, `ITimeSource`, `IGame`, `IEditorCommand`)
- **Ownership & Safety:**
  - Use `core::Handle<Tag>` across module boundaries; use `std::unique_ptr` / value types internally; raw pointers are strictly non-owning and documented as nullable or replaced by references.
  - Mark read-only views `std::span<const T>` and `std::string_view`; mark single-arg constructors `explicit`; mark getters and pure helpers `[[nodiscard]]`.
  - Fallible public APIs return `core::Result<T, Error>`. Hot paths are `noexcept` and never throw across module boundaries.
- **Data-Oriented Hot Paths:** Store hot arrays contiguously (SoA / `LinearArena`), avoid per-frame heap allocations inside `RenderGraph` and `FrameLoop`, and pass handles/indices rather than chasing virtual pointers per entity.
- **Comments:** Explain invariants and *why*, not what the syntax already says. Keep comments concise and in English.

## Wave Execution & Review Discipline (Phase 1+)

Every subsystem wave follows this exact cycle:
1. **Plan:** Confirm target ADR, public header surface, file decomposition (within size budgets), and concrete tests.
2. **Implement:** Write clean, formatted C++20 + unit/GPU/golden tests. Keep docs synchronized.
3. **Fresh-Context Review:** Dispatch an independent fresh-context review agent (following `.agents/skills/review/SKILL.md`). The author never self-approves. Every finding must state a **concrete failure scenario**.
4. **Fix & Re-verify:** Resolve all blocking findings, verify Debug + Release zero warnings and full CTest pass (`guardrails`, `unit`, `gpu`, `golden`, `integration`).
5. **Commit & Update Docs:** Commit only after review approval and green tests; update module docs and phase status at the end of every phase.

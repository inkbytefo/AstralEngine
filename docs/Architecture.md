# AstralEngine v4 — System Architecture

**Status:** Phase 6 Complete — All Phases Delivered (`core`, `platform`, `rhi`, `shader`, `assets`, `render`, `world`, `physics`, `audio`, `script`, `agent_control`, `editor_core`, `app`, `editor`, `astral_cook`, `astral_pack`, `examples/pinball`)  
**Target Standard:** C++20 + CMake 3.25+ · Windows (primary), Linux, macOS  
**Decisions:** [ADR Index](decisions/README.md) (`ADR-001`–`ADR-015`)

---

## 1. Core Philosophy

AstralEngine v4 is a **composable library engine**, not a monolithic framework ([ADR-001](decisions/ADR-001.md)). Every subsystem compiles and tests standalone; games link `Astral::App` and implement `IGame` + components + systems (C++20 and/or sandboxed Luau `FeatureSet`s).

Design pillars:
- **Strict one-way DAG:** Every module dependency satisfies `layer(dep) < layer(module)`. Zero horizontal or cyclic edges.
- **Zero mutable globals:** Dependencies are injected explicitly; multiple `World`, `PhysicsWorld`, and `EditorDocument` instances coexist cleanly.
- **Zero vendor leakage:** Public headers (`modules/*/include/`) expose only C++20 standard types and `astral::` types. Vulkan, SDL3, Jolt, Slang, Luau, `miniaudio`, `fastgltf`, and Dear ImGui live strictly inside `src/`.
- **Agent-operable from Day 1:** Native MCP / JSON-RPC 2.0 (`agent_control`) drives scenes, editor transactions, synthetic input, stepping, and RenderGraph pass screenshots across headless and windowed modes.
- **Verified every phase:** Every phase ends with a runnable build, zero compiler warnings (Debug + Release), zero Vulkan validation errors/warnings, fresh-context adversarial review, and passing CTest guardrails.

---

## 2. Strict 5-Layer Module DAG

```mermaid
flowchart BT
    subgraph L0["Layer 0 — Foundation"]
        core
    end

    subgraph L1["Layer 1 — Low-Level Runtime & Data"]
        platform
        rhi
        shader
        world
        assets
        physics
        audio
    end

    subgraph L2["Layer 2 — High-Level Subsystems"]
        render
        script
        agent_control
    end

    subgraph L3["Layer 3 — Composition & Authoring Core"]
        app
        editor_core
    end

    subgraph L4["Layer 4 — Desktop Tooling (Never Linked by Games)"]
        editor
    end

    platform --> core
    rhi --> core
    shader --> core
    world --> core
    assets --> core
    physics --> core
    audio --> core

    render --> core
    render --> rhi
    render --> shader

    script --> core
    script --> world

    agent_control --> core
    agent_control --> world

    editor_core --> core
    editor_core --> world
    editor_core --> assets
    editor_core --> agent_control

    app --> core
    app --> platform
    app --> rhi
    app --> shader
    app --> world
    app --> assets
    app --> physics
    app --> audio
    app --> render
    app --> script
    app --> agent_control

    editor --> core
    editor --> platform
    editor --> rhi
    editor --> shader
    editor --> world
    editor --> assets
    editor --> render
    editor --> agent_control
    editor --> app
    editor --> editor_core
```

### Authoritative Module Table

Kept in exact sync with [`tools/module_layers.json`](../tools/module_layers.json) (enforced by CTest `guardrail_docs` and `guardrail_layers`).

| Module | Layer | Direct Dependencies | Private 3rd-Party Vendors (`src/` only) | Primary ADR |
|---|---:|---|---|---|
| `core` | 0 | — | *(optional `mimalloc` at exe link)* | [ADR-002](decisions/ADR-002.md), [ADR-003](decisions/ADR-003.md) |
| `platform` | 1 | `core` | SDL3 | [ADR-004](decisions/ADR-004.md) |
| `rhi` | 1 | `core` | Vulkan 1.3 (`volk`, `VMA`) | [ADR-006](decisions/ADR-006.md) |
| `shader` | 1 | `core` | Slang (`slangc`/`libslang`), `spirv-val` | [ADR-007](decisions/ADR-007.md) |
| `world` | 1 | `core` | *(none — own ECS)* | [ADR-005](decisions/ADR-005.md) |
| `assets` | 1 | `core` | `fastgltf`/`cgltf`, `meshoptimizer`, `stb_image`, `lz4`/`zstd` | [ADR-010](decisions/ADR-010.md) |
| `physics` | 1 | `core` | Jolt Physics | [ADR-009](decisions/ADR-009.md) |
| `audio` | 1 | `core` | `miniaudio` | [ADR-011](decisions/ADR-011.md) |
| `render` | 2 | `core`, `rhi`, `shader` | *(none)* | [ADR-008](decisions/ADR-008.md) |
| `script` | 2 | `core`, `world` | Luau | [ADR-012](decisions/ADR-012.md) |
| `agent_control` | 2 | `core`, `world` | *(none — minimal portable socket/stdio JSON-RPC)* | [ADR-014](decisions/ADR-014.md) |
| `editor_core` | 3 | `core`, `world`, `assets`, `agent_control` | *(none — 100% GPU & UI free)* | [ADR-013](decisions/ADR-013.md) |
| `app` | 3 | `core`, `platform`, `rhi`, `shader`, `world`, `assets`, `physics`, `audio`, `render`, `script`, `agent_control` | *(none — zero ImGui)* | [ADR-015](decisions/ADR-015.md) |
| `editor` | 4 | `core`, `platform`, `rhi`, `shader`, `world`, `assets`, `render`, `agent_control`, `app`, `editor_core` | Dear ImGui | [ADR-013](decisions/ADR-013.md) |

---

## 3. Architectural Invariants & Automated Guardrails

| Invariant | Enforcement Mechanism | CTest Target |
|---|---|---|
| Strict downward layers (`layer(dep) < layer(mod)`), zero cycles, allowlisted edges only | `tools/check_layers.py` against `tools/module_layers.json` (JSON + CMake + `#include` scan) | `guardrail_layers` |
| File ≤ 600 non-empty LOC, Function ≤ 80 LOC, Struct/Class ≤ 25 data members | `tools/check_sizes.py` against `tools/size_budget.json` | `guardrail_sizes` |
| Zero third-party headers/types in `modules/*/include/` | `tools/check_public_headers.py` | `guardrail_public_headers` |
| Zero `editor`, `editor_core`, or `ImGui` links/includes in runtime modules, games, or standalone builds | `tools/check_editor_isolation.py` | `guardrail_editor_isolation` |
| `docs/Architecture.md`, `tools/module_layers.json`, and `docs/decisions/README.md` stay synchronized | `tools/check_docs.py` | `guardrail_docs` |
| Zero compiler warnings in Debug & Release | CMake `AstralCompilerFlags` (`/W4 /WX` MSVC, `-Wall -Wextra -Wpedantic -Werror` Clang/GCC) | Build gate |
| Zero Vulkan Validation Layer errors or warnings | `rhi` validation counter assertion in headless GPU suite | GPU CTest label `gpu` |
| Guardrails themselves catch violations (no silent false-green scripts) | `tools/tests/test_guardrails.py` synthetic negative/positive tests | `guardrail_self_tests` |

---

## 4. Deterministic Frame Loop

```mermaid
flowchart LR
    BF["1. BeginFrame\nReset LinearArena\nPump SDL3 / Synthetic Input\nDrain AgentCommandQueue\nSafe-Point Hot-Reload"]
    FU["2. FixedUpdate (0..N @ 120Hz)\nApplyDeferred Commands\nGame + ECS + Luau FixedUpdate\nPhysicsBridge -> Jolt -> Events"]
    UP["3. Update (dt)\nGame + ECS + Luau Update\nApplyDeferred Commands\nDepth-Order Transforms + FTI\nAudioBridge Sync"]
    RD["4. Extract & Render\nPoll Async Transfer SyncTokens\nRenderBridge Dirty Extract\nSSA RenderGraph Execute\nPresent / Pass Readback"]
    EF["5. EndFrame\nSwap Double-Buffered Events\nBump ECS Change Ticks\nUpdate StatusSnapshot"]

    BF --> FU --> UP --> RD --> EF
```

---

## 5. Conventions & Technical Standards

- **Coordinate System:** Right-handed, **+Y Up**, **-Z Forward**, **+X Right** (matching glTF 2.0 and Jolt Physics). Column-major matrices (`Mat4`), column vectors (`M * v`).
- **Depth Buffer:** Reverse-Z (`1.0` near, `0.0` far/infinity, `GreaterEqual` depth test).
- **Color Pipeline:** Linear HDR (`R16G16B16A16_SFLOAT`) lighting → physically-based Kawase Bloom → AgX (default) / ACES / Khronos PBR Neutral tonemapping → sRGB output.
- **Resource Identity:** 64-bit generational `core::Handle<Tag>` at runtime; 128-bit UUID + 32-bit `sub_id` `core::AssetId` for persistent assets.
- **Namespaces & Targets:** C++ namespace `astral::<module>` (or `astral::` for core/world primitives); CMake target `astral_<module>`, alias `Astral::<Module>` (PascalCase, e.g., `Astral::Core`, `Astral::Rhi`, `Astral::EditorCore`).
- **Directory Layout:**
  ```text
  cmake/                           CMake modules, presets helpers, guardrail wiring
  docs/                            Architecture.md, per-module docs, decisions/ADR-NNN.md
  modules/<name>/
    include/astral/<name>/         Public C++20 headers (zero 3rd-party leakage)
    src/                           Private implementation & vendor wrappers
    shaders/                       Slang (.slang) shaders (where applicable)
    tests/                         Module unit tests (standalone)
  tools/                           Guardrail scripts, astral-cook, astral-pack, tests/
  tests/
    integration/                   Cross-module & all-features test scene
    gpu/                           Headless Vulkan 1.3 validation tests
    golden/                        Golden-image baselines & perceptual comparator
  examples/
    cornell_box/                   Photoreal PBR showcase scene
    pinball/                       Phase 6 acceptance game (public API only)
  .agents/skills/                  Repo workflow skills (build, test, review, add-component, ...)
  ```

---

## 6. Phased Delivery Plan

1. **Phase 0 (Completed):** Architecture, ADRs `001`–`015`, `Architecture.md`, `AGENTS.md`, `.clang-format`, verified CTest guardrails, repo skills.
2. **Phase 1 (Completed) — Foundation & Agent Loop:** `core`, `platform` (SDL3), `world` (ECS), `agent_control` (MCP/JSON-RPC), minimal `app` + `examples/phase1_sandbox` headless/windowed demo (13/13 CTest suites passing in Debug & Release, zero warnings).
3. **Phase 2 (Completed) — GPU & FrameGraph Core:** `rhi` (Vulkan 1.3 + Null + Async Transfer), `shader` (Slang → SPIR-V 1.6 + SHA-256 disk cache + reflection + `spirv-val`), `render` (512 KiB `LinearArena` SSA `RenderGraph` + `TransientPool` + Sync2 barriers + PNG readback + PSNR/SSIM golden comparator), `app` GPU & `render.*`/`test.*` RPCs, runnable `examples/phase2_lit_cube` (20/20 CTest suites passing in Debug & Release, zero warnings, zero Vulkan validation errors/warnings).
4. **Phase 3 (Completed) — Assets & Photoreal PBR:** `assets` (VFS, CRC32 `.apak`, `.ameta`, thread-safe ref-counted LRU `AssetCache`, sandboxed glTF 2.0 `cgltf` importer, `stb_image` LDR/HDRI loader), Forward+ `PbrRenderer` + `RenderScene` (multi-scattering GGX + Clearcoat, in-graph compute IBL prefiltering, texel-snapped CSM + spot Shadow Atlas with rotated-Vogel PCF, GTAO + bilateral denoise, 4-level Kawase Bloom, AgX / ACES / Khronos PBR Neutral; full-light-list SSBO iteration (currently capped at 128 lights per frame; ADR-008 froxel cluster light-culling and local box-projected reflection probes deferred as future optimization work)), Layer 3 `AssetBridge`, and runnable **Cornell Box Showcase** (`examples/cornell_box`; 25/25 CTest suites passing in Debug & Release, zero warnings, zero Vulkan validation errors/warnings).
5. **Phase 4 (Completed) — Physics, Audio & Scripting:** `physics` (JoltPhysics `v5.3.0` with `LinearCast` CCD, sensors, `Hinge`/`Slider`/`Fixed`/`Point`/`Cone` constraints, O(active) FTI), `audio` (`miniaudio` `0.11.25` lock-free SPSC mixer, bijective `VoiceHandle`, dB bus hierarchy, 3D spatialization, procedural synth presets), `script` (sandboxed Luau `0.748`, `astral.d.luau` type generator, `FeatureSet` isolation guardrail, staged hot-reload), Layer 3 `app` bridges + Phase 4 RPCs, and **All-Features Integration Scene** (`examples/integration_scene`).
6. **Phase 5 (Completed) — Editor & Standalone Export:** GPU-free `editor_core` (`EditorSession`, `EditorDocument`, handle-preserving `CommandStack` with coalescing, `InspectorDom` virtual DOM + diffs, PiE snapshot/restore, RFC 6902 patch, 14 `editor.*` RPCs), isolated Layer 4 Dear ImGui `editor` on `Astral::Rhi` + `RenderGraph` (`ImGuiPass`, `PbrRenderer` viewport, Hierarchy, generic `InspectorDom` Inspector, Asset Browser, RenderGraph viewer, Console, `astral_editor_app`), and `astral_cook` + `astral_pack` offline cooker & standalone game exporter verified end-to-end with `guardrail_editor_isolation`.
7. **Phase 6 (Completed) — Acceptance Game:** **3D Pinball** (`examples/pinball`) built exclusively via public `Astral::App` API (zero engine internals, zero editor/ImGui): 7.2°-tilted clearcoat varnished painted wood playfield (`clearcoat = 1.0`), tempered transparent glass cover (`TransparentForwardPass`), brushed chrome rails & 45° top arch deflectors, mirror-polished chrome ball (`metallic = 1.0, roughness = 0.04`) with Jolt `LinearCast` CCD, motorized `HingeConstraint` flippers, spring `SliderConstraint` plunger, 3 lit pop bumpers + 2 rollover sensors with dynamic point lights & 3D spatial procedural synth audio, 4 modular Luau `FeatureSet`s (`pinball_flippers`, `pinball_bumpers`, `pinball_lights`, `pinball_scoring`), packaged standalone via `astral_pack` (`pinball.exe` + `game.apak` + `engine.apak` + `manifest.json`) and verified end-to-end by automated AI-agent playthrough, golden screenshots, and zero Vulkan validation errors/warnings.

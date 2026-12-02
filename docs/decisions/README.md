# Architecture Decision Records — AstralEngine v4

All architectural decisions for AstralEngine v4 are recorded here before implementation begins. Every ADR documents the requirement, the chosen architecture, the reference engines studied (with verified licenses), rejected alternatives, and complexity cost.

## Reference Engine License Registry

Ideas and architectural patterns are synthesized from verified dossiers in `D:\dev\RefEngines\_analysis\`. **No source code is copied.** Engines with non-standard licenses are treated strictly as **architecture references only**.

| Reference Engine | Verified License | Classification |
|---|---|---|
| AstralEngine (v3) | `MIT` | Standard permissive |
| Bevy | `MIT OR Apache-2.0` | Standard permissive |
| bgfx | `BSD-2-Clause` | Standard permissive |
| Google Filament | `Apache-2.0` | Standard permissive |
| Fyrox | `MIT` | Standard permissive |
| Godot | `MIT` | Standard permissive |
| Hazel | `Apache-2.0` | Standard permissive |
| LumixEngine | `MIT` | Standard permissive |
| O3DE | `Apache-2.0 OR MIT` (Editor Qt: `LGPL-3.0`) | Standard permissive (runtime/core) |
| OGRE-Next | `MIT` | Standard permissive |
| Piccolo | `MIT` | Standard permissive |
| Stride | `MIT` | Standard permissive |
| The Forge | `Apache-2.0` | Standard permissive |
| WickedEngine | `MIT` | Standard permissive |
| **FlaxEngine** | **Flax Engine EULA (Non-standard)** | **Architecture reference only** |
| **SpartanEngine** | **Spartan Engine License 2.0 (Non-standard)** | **Architecture reference only** |

## ADR Index

| ADR | Subsystem | Title | Status |
|---|---|---|---|
| [ADR-001](ADR-001.md) | Architecture | Modular Library Architecture, Strict Layer DAG & Build Guardrails | Proposed |
| [ADR-002](ADR-002.md) | `core` | Core Foundation: Memory, Generational Handles, Math & Reflection | Proposed |
| [ADR-003](ADR-003.md) | `core` | Concurrency: 3-Tier Work-Stealing Job System | Proposed |
| [ADR-004](ADR-004.md) | `platform` | Platform Layer: SDL3 Abstraction, Action Input & Headless Mode | Proposed |
| [ADR-005](ADR-005.md) | `world` | Own High-Performance Hybrid Archetype/SparseSet ECS | Proposed |
| [ADR-006](ADR-006.md) | `rhi` | Vulkan 1.3 RHI, Async Transfer Staging Ring & Null Backend | Proposed |
| [ADR-007](ADR-007.md) | `shader` | Shader Pipeline: Slang to SPIR-V, Reflection & Zero-Stutter PSOs | Proposed |
| [ADR-008](ADR-008.md) | `render` | SSA RenderGraph & Photoreal Clustered Forward+ PBR Renderer | Proposed |
| [ADR-009](ADR-009.md) | `physics` | Jolt Physics Integration: Handles, CCD, Constraints & FTI | Proposed |
| [ADR-010](ADR-010.md) | `assets` | Asset Pipeline, Virtual File System & Standalone Export | Proposed |
| [ADR-011](ADR-011.md) | `audio` | Audio Subsystem: Spatial Voices, Buses & Procedural Synth | Proposed |
| [ADR-012](ADR-012.md) | `script` | AI-Friendly Modular Scripting: Sandboxed Luau & FeatureSets | Proposed |
| [ADR-013](ADR-013.md) | `editor_core` / `editor` | GPU-Independent Editor Core & Isolated Desktop Shell | Proposed |
| [ADR-014](ADR-014.md) | `agent_control` | Agent Control Surface: Native MCP / JSON-RPC 2.0 & Verification Harness | Proposed |
| [ADR-015](ADR-015.md) | `app` | App Shell, Deterministic Frame Loop & Phased Verification Roadmap | Proposed |

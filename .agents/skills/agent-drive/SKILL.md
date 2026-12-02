---
name: agent-drive
description: Operate a running or headless AstralEngine v4 binary through agent_control (MCP stdio, localhost TCP JSON-RPC 2.0, or deterministic --agent-script) to inspect scenes, inject inputs, drive editor transactions, and capture RenderGraph screenshots.
---

# Drive AstralEngine via `agent_control`

## Modes (Phase 1+)

1. **Deterministic CI / Scripted Batch (zero sockets):**
   ```powershell
   ./build/debug/bin/<app> --headless --agent-script <commands.jsonl>
   ```
2. **Native MCP over stdio (direct agent integration):**
   ```powershell
   ./build/debug/bin/<app> --headless --mcp-stdio
   ```
3. **Interactive Local TCP/HTTP JSON-RPC 2.0 (attached to windowed/editor/headless):**
   ```powershell
   ./build/debug/bin/<app> --mcp-port=47777
   ```
   Strictly localhost (`127.0.0.1:47777`).

## Standard Verification Loop

1. Query `engine.info` and `engine.list_methods` to confirm build mode, capabilities, and active namespaces (`world.*`, `render.*`, `physics.*`, `input.*`, `editor.*`, `test.*`).
2. Inspect or mutate scene state via `world.query`, `world.spawn`, `world.set_component`, or (in editor mode) `editor.begin_tx` / `editor.set_property` / `editor.commit_tx` / `editor.undo`.
3. Inject deterministic gameplay input (`input.inject_action`) and advance fixed simulation frames (`engine.step` with explicit `frames` and `fixed_dt`).
4. Capture visual output with `render.screenshot` (`pass_name`: `"final"`, `"gtao"`, `"shadows"`, `"depth"`, `"hdr"`), then inspect the PNG or run `test.compare_golden`.
5. Run `test.assert_no_validation_errors` before reporting pass.

## Completion Criterion

All JSON-RPC calls return `result` (no `error`), captured screenshots match visual expectations or golden thresholds, and `validation_errors == 0`.

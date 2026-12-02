---
name: test
description: Run AstralEngine v4 CTest suites — guardrails, module unit tests, headless Vulkan GPU validation tests, golden-image comparisons, and integration scenes.
---

# Test AstralEngine v4

## Steps

1. **Run all architecture & quality guardrails (always required):**
   ```powershell
   ctest --test-dir build -L guardrail --output-on-failure
   ```
   (In Phase 1+, pass `--test-dir build/debug` and `--test-dir build/release`.)

2. **Run module unit tests (Phase 1+):**
   ```powershell
   ctest --test-dir build/debug -L unit --output-on-failure --parallel
   ctest --test-dir build/release -L unit --output-on-failure --parallel
   ```

3. **Run headless Vulkan 1.3 GPU validation tests (Phase 2+):**
   ```powershell
   ctest --test-dir build/debug -L gpu --output-on-failure
   ```
   Verify `validation_errors == 0` and `validation_warnings == 0` in the output.

4. **Run golden-image and integration tests (Phase 2+ / Phase 4+):**
   ```powershell
   ctest --test-dir build/debug -L "golden|integration" --output-on-failure
   ```
   On any golden mismatch, inspect the generated `*_diff.png` before deciding whether to fix a regression or intentionally update a baseline (never blindly overwrite baselines).

5. **Run full suite gate before committing:**
   ```powershell
   ctest --test-dir build/debug --output-on-failure
   ctest --test-dir build/release --output-on-failure
   ```

## Completion Criterion

Every applicable CTest label (`guardrail`, `unit`, `gpu`, `golden`, `integration`) exits `0` with zero skipped assertions and zero Vulkan validation diagnostics.

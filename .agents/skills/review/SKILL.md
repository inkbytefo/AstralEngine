---
name: review
description: Run an independent fresh-context adversarial review of a completed wave before committing; requires a concrete failure scenario for every finding.
---

# Fresh-Context Adversarial Review

The authoring agent never approves its own wave. Dispatch a fresh-context subagent (`research` or `self` with no prior authoring history) with the diff, touched files, and target ADR(s).

## Reviewer Checklist

1. **Architecture & Guardrails:**
   - Verify strict downward layer edges (`tools/module_layers.json`), zero third-party types in `modules/*/include/`, editor isolation, and size budgets (`<= 600` LOC file, `<= 80` LOC function, `<= 25` struct members).
   - Verify zero mutable globals/singletons and clean SOLID boundaries.
2. **Correctness & Failure Modes:**
   - Check memory lifetimes, generational handle invalidation, thread safety / data races, lock-free memory ordering, Vulkan Sync2 barrier hazards, deferred resource release, fixed-timestep determinism, and error-path handling (`Result<T, Error>`).
   - Check portability (Windows primary, Linux, macOS): no unguarded Win32 APIs, path separators, or non-standard compiler extensions.
3. **Test & Verification Integrity:**
   - Confirm unit tests assert real invariants (not tautologies), headless GPU tests fail on any Vulkan validation error/warning, and no warning suppressions or skipped tests were introduced to force green.
4. **Docs & ADR Alignment:**
   - Confirm implementation matches the target `docs/decisions/ADR-NNN.md` and `docs/Architecture.md` is updated if interfaces or modules changed.

## Finding Format (Mandatory)

Every reported issue must include:
- **Severity:** `BLOCKING` or `NOTE`
- **Location:** `file:line`
- **Concrete Failure Scenario:** Step-by-step inputs/interleaving/platform condition that triggers the bug or violation.
- **Required Fix:** Minimal, idiomatic change resolving the root cause.

## Completion Criterion

Reviewer returns either `APPROVED` (zero `BLOCKING` findings) or `CHANGES_REQUESTED` with concrete failure scenarios for every blocking item. Commit only after every `BLOCKING` finding is fixed and re-verified.

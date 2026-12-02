---
name: add-adr
description: Author or update an Architecture Decision Record in docs/decisions/ADR-NNN.md with required sections, verified reference licenses, and index sync.
---

# Add or Update an ADR

## Steps

1. **Assign the next sequential ID:**
   - Inspect `docs/decisions/` and pick `ADR-NNN.md` (3-digit zero-padded).
2. **Consult read-only reference dossiers first (when relevant):**
   - Start at `D:\dev\RefEngines\_analysis\INDEX.md` → `<Engine>/DOSSIER.md` → `graphify-out/GRAPH_REPORT.md`.
   - Open source code only to verify a specific claim. Borrow architectural ideas only; never copy code.
   - Verify each cited engine's exact license from `docs/decisions/README.md` or its `LICENSE` file; mark non-standard licenses (e.g., SpartanEngine, FlaxEngine) explicitly as **Architecture reference only**.
3. **Write `docs/decisions/ADR-NNN.md` with all five mandatory sections:**
   - `## 1. Requirement`
   - `## 2. Decision`
   - `## 3. References Used & Borrowed Patterns` (table including exact License)
   - `## 4. Alternatives Rejected & Why`
   - `## 5. Complexity Cost & Risks`
4. **Update `docs/decisions/README.md`:**
   - Add the ADR row to the index table (and any newly cited engine to the license registry).
5. **Verify `guardrail_docs`:**
   - Run `ctest --test-dir build -R guardrail_docs --output-on-failure`.

## Completion Criterion

`docs/decisions/ADR-NNN.md` contains all mandatory sections and verified licenses, is indexed in `docs/decisions/README.md`, and `guardrail_docs` exits `0`.

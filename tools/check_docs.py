#!/usr/bin/env python3
"""CTest guardrail: verify Architecture.md, module_layers.json, ADRs, and AGENTS.md stay in sync."""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

ARCH_ROW_RE = re.compile(
    r"^\|\s*`([a-z0-9_]+)`\s*\|\s*(\d+)\s*\|\s*([^|]+)\|",
    re.MULTILINE,
)
SKILL_LINK_RE = re.compile(r"\((\.agents/skills/[a-z0-9_-]+/SKILL\.md)\)")
ADR_LINK_RE = re.compile(r"\((ADR-\d+\.md)\)")
REQUIRED_ADR_HEADINGS = ("Requirement", "Decision", "References", "Alternatives", "Complexity")


def check_architecture_sync(root: Path, manifest: dict) -> list[str]:
    errors: list[str] = []
    arch_path = root / "docs" / "Architecture.md"
    if not arch_path.exists():
        return ["Missing docs/Architecture.md."]

    arch_text = arch_path.read_text(encoding="utf-8")
    documented: dict[str, tuple[int, list[str]]] = {}
    for m in ARCH_ROW_RE.finditer(arch_text):
        mod = m.group(1)
        layer = int(m.group(2))
        raw_deps = m.group(3).strip()
        if raw_deps in ("—", "-", "none", "*(none)*"):
            deps: list[str] = []
        else:
            deps = re.findall(r"`([a-z0-9_]+)`", raw_deps)
        documented[mod] = (layer, deps)

    expected = manifest.get("modules", {})
    for mod, info in expected.items():
        if mod not in documented:
            errors.append(
                f"Module '{mod}' in module_layers.json is missing from docs/Architecture.md."
            )
            continue
        doc_layer, doc_deps = documented[mod]
        if doc_layer != info["layer"]:
            errors.append(
                f"Layer mismatch for '{mod}': module_layers.json={info['layer']} vs Architecture.md={doc_layer}."
            )
        if sorted(doc_deps) != sorted(info["deps"]):
            errors.append(
                f"Deps mismatch for '{mod}': module_layers.json={info['deps']} vs Architecture.md={doc_deps}."
            )

    for mod in documented:
        if mod not in expected:
            errors.append(
                f"Module '{mod}' in docs/Architecture.md is missing from module_layers.json."
            )

    return errors


def check_adrs(root: Path) -> list[str]:
    errors: list[str] = []
    decisions_dir = root / "docs" / "decisions"
    readme = decisions_dir / "README.md"
    if not readme.exists():
        return ["Missing docs/decisions/README.md."]

    readme_text = readme.read_text(encoding="utf-8")
    adr_files = sorted(decisions_dir.glob("ADR-*.md"))
    existing_names = {p.name for p in adr_files}
    if not adr_files:
        errors.append("No ADR files found in docs/decisions/.")

    # Flag stale links in README.md pointing to deleted/renamed ADRs.
    for m in ADR_LINK_RE.finditer(readme_text):
        linked = m.group(1)
        if linked not in existing_names:
            errors.append(f"docs/decisions/README.md links missing ADR '{linked}'.")

    for adr in adr_files:
        if adr.name not in readme_text:
            errors.append(f"ADR '{adr.name}' is not indexed in docs/decisions/README.md.")
        content = adr.read_text(encoding="utf-8")
        for heading in REQUIRED_ADR_HEADINGS:
            if not re.search(
                rf"^##\s+(?:\d+\.\s+)?.*{heading}", content, re.MULTILINE | re.IGNORECASE
            ):
                errors.append(
                    f"{adr.name}: missing required section heading containing '{heading}'."
                )
        if "License" not in content:
            errors.append(f"{adr.name}: must record reference license(s).")

    return errors


def check_agents_links(root: Path) -> list[str]:
    errors: list[str] = []
    agents_md = root / "AGENTS.md"
    if not agents_md.exists():
        return ["Missing AGENTS.md."]

    text = agents_md.read_text(encoding="utf-8")
    for match in SKILL_LINK_RE.finditer(text):
        rel_skill = match.group(1)
        if not (root / rel_skill).exists():
            errors.append(f"AGENTS.md references missing skill '{rel_skill}'.")
    return errors


def run_check(root: Path, manifest_path: Path) -> list[str]:
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    errors: list[str] = []
    errors.extend(check_architecture_sync(root, manifest))
    errors.extend(check_adrs(root))
    errors.extend(check_agents_links(root))
    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path.cwd())
    parser.add_argument("--manifest", type=Path, default=None)
    args = parser.parse_args(argv)

    root = args.root.resolve()
    manifest = args.manifest or (root / "tools" / "module_layers.json")
    errors = run_check(root, manifest)
    if errors:
        for err in errors:
            print(f"[docs_check] ERROR: {err}", file=sys.stderr)
        return 1

    print("[docs_check] OK: Architecture.md, module_layers.json, ADRs, and AGENTS.md are in sync.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

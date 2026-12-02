#!/usr/bin/env python3
"""CTest guardrail: ensure runtime modules, tools, and games never include or link editor/ImGui."""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

from _cpp_lex import strip_cmake_comments, strip_cpp

CPP_EXTS = {".h", ".hpp", ".hh", ".c", ".cc", ".cpp", ".cxx"}
INCLUDE_PATH_RE = re.compile(r'^\s*#\s*include\s*[<"]([^">]+)[">]', re.MULTILINE)
FORBIDDEN_INCLUDE_SUBSTR_RE = re.compile(
    r"(?:^|/)(?:astral/)?editor(?:_core)?/|(?:^|/)imgui",
    re.IGNORECASE,
)
FORBIDDEN_EDITOR_LINK_RE = re.compile(
    r"\b(?:astral_editor_core|astral_editor|Astral::EditorCore|Astral::Editor|imgui(?:(?:::|_)[A-Za-z0-9_]+)?)\b",
    re.IGNORECASE,
)


def _scan_tree(root: Path, base_dir: Path, label: str) -> list[str]:
    errors: list[str] = []
    if not base_dir.exists():
        return errors

    for file_path in sorted(base_dir.rglob("*")):
        if not file_path.is_file():
            continue
        rel = file_path.relative_to(root).as_posix()
        raw = file_path.read_text(encoding="utf-8", errors="replace")

        if file_path.suffix.lower() in CPP_EXTS:
            cleaned = strip_cpp(raw, strip_strings=False)
            for m in INCLUDE_PATH_RE.finditer(cleaned):
                norm = m.group(1).replace("\\", "/")
                if FORBIDDEN_INCLUDE_SUBSTR_RE.search(norm):
                    line = cleaned.count("\n", 0, m.start()) + 1
                    errors.append(
                        f"{rel}:{line}: {label} includes editor/ImGui header '{norm}'."
                    )
        elif file_path.name == "CMakeLists.txt":
            cleaned = strip_cmake_comments(raw)
            for m in FORBIDDEN_EDITOR_LINK_RE.finditer(cleaned):
                line = cleaned.count("\n", 0, m.start()) + 1
                errors.append(
                    f"{rel}:{line}: {label} references editor/ImGui target '{m.group(0)}'."
                )
    return errors


def run_check(root: Path, manifest_path: Path, graph_path: Path | None) -> list[str]:
    errors: list[str] = []
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    editor_modules = set(manifest.get("editor_modules", ["editor_core", "editor"]))

    # 1. Runtime modules under modules/
    modules_dir = root / "modules"
    if modules_dir.exists():
        for mod_dir in sorted(p for p in modules_dir.iterdir() if p.is_dir()):
            if mod_dir.name in editor_modules:
                continue
            errors.extend(_scan_tree(root, mod_dir, f"runtime module '{mod_dir.name}'"))

    # 2. Games/examples and standalone tools
    errors.extend(_scan_tree(root, root / "examples", "game/example"))
    errors.extend(_scan_tree(root, root / "tools", "tool"))

    # 3. Generated CMake module/game/tool graph (if present)
    if graph_path is not None and graph_path.exists():
        graph = json.loads(graph_path.read_text(encoding="utf-8"))
        for mod, deps in graph.get("modules", {}).items():
            if mod in editor_modules:
                continue
            for dep in deps:
                if dep in editor_modules:
                    errors.append(
                        f"Runtime module '{mod}' links forbidden editor module '{dep}'."
                    )
        for section in ("games", "tools"):
            for target, deps in graph.get(section, {}).items():
                for dep in deps:
                    if dep in editor_modules:
                        errors.append(
                            f"{section[:-1].title()} target '{target}' links forbidden editor module '{dep}'."
                        )

    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path.cwd())
    parser.add_argument("--manifest", type=Path, default=None)
    parser.add_argument("--cmake-graph", type=Path, default=None)
    args = parser.parse_args(argv)

    root = args.root.resolve()
    manifest = args.manifest or (root / "tools" / "module_layers.json")
    errors = run_check(root, manifest, args.cmake_graph)
    if errors:
        for err in errors:
            print(f"[editor_isolation_check] ERROR: {err}", file=sys.stderr)
        return 1

    print("[editor_isolation_check] OK: runtime, tools, and games are isolated from editor.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

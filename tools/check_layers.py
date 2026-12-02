#!/usr/bin/env python3
"""CTest guardrail: enforce strict downward module layer DAG and allowlisted edges."""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

from _cpp_lex import strip_cmake_comments, strip_cpp

INCLUDE_PATH_RE = re.compile(r'^\s*#\s*include\s*[<"]([^">]+)[">]', re.MULTILINE)
ASTRAL_MOD_RE = re.compile(r"(?:^|/)astral/([a-z0-9_]+)/", re.IGNORECASE)
CMAKE_ASTRAL_DEP_RE = re.compile(r"\b(?:Astral::([A-Za-z0-9_]+)|astral_([a-z0-9_]+))\b")
CPP_EXTS = {".h", ".hpp", ".hh", ".c", ".cc", ".cpp", ".cxx"}


def _pascal_to_snake(name: str) -> str:
    return re.sub(r"(?<!^)(?=[A-Z])", "_", name).lower()


def validate_manifest(data: dict) -> list[str]:
    errors: list[str] = []
    modules: dict[str, dict] = data.get("modules", {})
    if not modules:
        return ["module_layers.json defines zero modules."]

    valid_layers: dict[str, int] = {}
    for mod, info in modules.items():
        layer = info.get("layer")
        if not isinstance(layer, int) or isinstance(layer, bool) or layer < 0:
            errors.append(f"Module '{mod}' has invalid layer: {layer!r}")
        else:
            valid_layers[mod] = layer

    for mod, info in modules.items():
        if mod not in valid_layers:
            continue
        layer = valid_layers[mod]
        for dep in info.get("deps", []):
            if dep not in modules:
                errors.append(f"Module '{mod}' depends on unknown module '{dep}'.")
                continue
            if dep not in valid_layers:
                continue
            dep_layer = valid_layers[dep]
            if dep == mod:
                errors.append(f"Module '{mod}' depends on itself.")
            elif dep_layer >= layer:
                errors.append(
                    f"Strict layer violation in manifest: '{mod}' (L{layer}) -> "
                    f"'{dep}' (L{dep_layer}); requires dep_layer < module_layer."
                )

    state: dict[str, int] = {}

    def dfs(node: str, stack: list[str]) -> None:
        state[node] = 1
        for dep in modules.get(node, {}).get("deps", []):
            if dep not in modules:
                continue
            if state.get(dep, 0) == 1:
                cycle = " -> ".join(stack[stack.index(dep) :] + [dep])
                errors.append(f"Cycle detected in module graph: {cycle}")
            elif state.get(dep, 0) == 0:
                dfs(dep, stack + [dep])
        state[node] = 2

    for mod in sorted(modules):
        if state.get(mod, 0) == 0:
            dfs(mod, [mod])

    return errors


def check_cmake_graph(root: Path, graph_path: Path, modules: dict[str, dict]) -> list[str]:
    errors: list[str] = []
    modules_dir = root / "modules"
    has_module_dirs = modules_dir.exists() and any(p.is_dir() for p in modules_dir.iterdir())
    if not graph_path.exists():
        if has_module_dirs:
            errors.append(
                f"Expected generated CMake module graph at '{graph_path.as_posix()}', "
                "but file does not exist while modules/ contains modules."
            )
        return errors

    graph = json.loads(graph_path.read_text(encoding="utf-8"))
    for mod, declared_deps in graph.get("modules", {}).items():
        if mod not in modules:
            errors.append(
                f"CMake module '{mod}' is not registered in tools/module_layers.json."
            )
            continue
        allowed = set(modules[mod]["deps"])
        mod_layer = modules[mod]["layer"]
        for dep in declared_deps:
            if dep not in modules:
                errors.append(
                    f"CMake module '{mod}' links unregistered engine module '{dep}'."
                )
            elif dep not in allowed:
                dep_layer = modules[dep]["layer"]
                errors.append(
                    f"Unauthorized CMake dependency: '{mod}' (L{mod_layer}) -> "
                    f"'{dep}' (L{dep_layer}) is not in module_layers.json."
                )
    return errors


def check_source_and_cmake(root: Path, modules: dict[str, dict]) -> list[str]:
    errors: list[str] = []
    modules_dir = root / "modules"
    if not modules_dir.exists():
        return errors

    for mod_dir in sorted(p for p in modules_dir.iterdir() if p.is_dir()):
        mod = mod_dir.name
        if mod not in modules:
            errors.append(
                f"Directory 'modules/{mod}' is not registered in tools/module_layers.json."
            )
            continue
        allowed = set(modules[mod]["deps"]) | {mod}
        mod_layer = modules[mod]["layer"]

        # Defense-in-depth scan of module CMakeLists.txt
        cmake_file = mod_dir / "CMakeLists.txt"
        if cmake_file.exists():
            cmake_text = strip_cmake_comments(
                cmake_file.read_text(encoding="utf-8", errors="replace")
            )
            for m in CMAKE_ASTRAL_DEP_RE.finditer(cmake_text):
                raw_target = m.group(1) or m.group(2)
                target_mod = _pascal_to_snake(raw_target) if m.group(1) else raw_target.lower()
                if target_mod in modules and target_mod not in allowed:
                    rel = cmake_file.relative_to(root).as_posix()
                    errors.append(
                        f"Unauthorized CMake reference in {rel}: module '{mod}' (L{mod_layer}) "
                        f"references '{target_mod}' (L{modules[target_mod]['layer']})."
                    )

        # Scan include/, src/, and tests/
        for sub in ("include", "src", "tests"):
            sub_dir = mod_dir / sub
            if not sub_dir.exists():
                continue
            for file_path in sorted(sub_dir.rglob("*")):
                if not file_path.is_file() or file_path.suffix.lower() not in CPP_EXTS:
                    continue
                rel = file_path.relative_to(root).as_posix()
                raw = file_path.read_text(encoding="utf-8", errors="replace")
                cleaned = strip_cpp(raw, strip_strings=False)
                for match in INCLUDE_PATH_RE.finditer(cleaned):
                    inc_norm = match.group(1).replace("\\", "/")
                    line = cleaned.count("\n", 0, match.start()) + 1

                    # 1. Check astral/<mod>/ anywhere in path (case-insensitive for Windows NTFS)
                    mod_match = ASTRAL_MOD_RE.search(inc_norm)
                    if mod_match:
                        target_mod = mod_match.group(1).lower()
                        if target_mod not in allowed:
                            target_layer = (
                                f"L{modules[target_mod]['layer']}"
                                if target_mod in modules
                                else "unknown"
                            )
                            errors.append(
                                f"Forbidden include in {rel}:{line}: module '{mod}' (L{mod_layer}) "
                                f"includes '{inc_norm}' (target '{target_mod}', {target_layer})."
                            )
                        continue

                    # 2. Check relative traversal escaping into another module directory
                    if ".." in Path(inc_norm).parts:
                        try:
                            resolved = (file_path.parent / inc_norm).resolve()
                            rel_from_mods = resolved.relative_to(modules_dir.resolve())
                            other_mod = rel_from_mods.parts[0].lower()
                            if other_mod != mod:
                                errors.append(
                                    f"Forbidden cross-module relative include in {rel}:{line}: "
                                    f"'{inc_norm}' reaches 'modules/{other_mod}'."
                                )
                        except ValueError:
                            pass
    return errors


def run_check(root: Path, manifest_path: Path, graph_path: Path | None) -> list[str]:
    data = json.loads(manifest_path.read_text(encoding="utf-8"))
    errors = validate_manifest(data)
    if errors:
        return errors
    modules = data["modules"]
    if graph_path is not None:
        errors.extend(check_cmake_graph(root, graph_path, modules))
    errors.extend(check_source_and_cmake(root, modules))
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
            print(f"[layer_check] ERROR: {err}", file=sys.stderr)
        return 1

    print("[layer_check] OK: strict layer DAG and module dependencies verified.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Static guardrail verifying FeatureSet isolation (ADR-012 §2.2).

Scans all `feature.json` manifests under the repo root (excluding build/.cache/.git),
validates required fields and `script_files`, and verifies that:
  1. No `.luau` script inside feature A calls `require(...)` (outside comments) referencing any
     module belonging to another feature B or containing path traversal `..`/`/`/`\\`.
  2. No C++ source/header inside feature A `#include`s a header inside another feature B's folder.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

from _cpp_lex import strip_cpp

SKIP_DIRS = {".git", ".cache", "build", "out", "__pycache__", "node_modules"}
REQUIRE_RE = re.compile(
    r"""\brequire\s*(?:\(\s*)?(?:["']([^"']+)["']|\[(=*)\[(.*?)\]\2\])""",
    re.DOTALL,
)
INCLUDE_RE = re.compile(r"""^\s*#\s*include\s*["<]([^">]+)[">]""", re.MULTILINE)


def _match_long_bracket(text: str, idx: int) -> int:
    """If text[idx:] starts with `[=*[` return number of `=` signs, else -1."""
    if idx >= len(text) or text[idx] != "[":
        return -1
    j = idx + 1
    while j < len(text) and text[j] == "=":
        j += 1
    if j < len(text) and text[j] == "[":
        return j - idx - 1
    return -1


def _strip_lua_comments(text: str) -> str:
    """Strip Luau `--` line and `--[=[...]=]` block comments while preserving string literals."""
    out: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        if ch in ('"', "'", "`"):
            quote = ch
            out.append(ch)
            i += 1
            while i < n:
                c = text[i]
                out.append(c)
                if c == "\\" and i + 1 < n:
                    out.append(text[i + 1])
                    i += 2
                    continue
                i += 1
                if c == quote:
                    break
            continue
        eq_count = _match_long_bracket(text, i)
        if eq_count >= 0:
            close_tok = "]" + ("=" * eq_count) + "]"
            end = text.find(close_tok, i + eq_count + 2)
            end = n if end == -1 else end + len(close_tok)
            out.append(text[i:end])
            i = end
            continue
        if ch == "-" and i + 1 < n and text[i + 1] == "-":
            blk = _match_long_bracket(text, i + 2)
            if blk >= 0:
                close_tok = "]" + ("=" * blk) + "]"
                end = text.find(close_tok, i + 2 + blk + 2)
                end = n if end == -1 else end + len(close_tok)
                for c in text[i:end]:
                    out.append("\n" if c == "\n" else " ")
                i = end
                continue
            while i < n and text[i] != "\n":
                out.append(" ")
                i += 1
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def discover_features(root: Path) -> tuple[list[tuple[Path, dict]], list[str]]:
    features: list[tuple[Path, dict]] = []
    errors: list[str] = []
    for path in sorted(root.rglob("feature.json")):
        if any(part in SKIP_DIRS for part in path.relative_to(root).parts):
            continue
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except Exception as exc:
            errors.append(f"{path}: invalid JSON ({exc})")
            continue
        if not isinstance(data, dict) or not isinstance(data.get("name"), str) or not data["name"]:
            errors.append(f"{path}: feature.json must define non-empty string 'name'")
            continue
        bad_field = False
        for key in ("owned_components", "emitted_events", "consumed_events", "script_files"):
            if key in data and (
                not isinstance(data[key], list)
                or not all(isinstance(v, str) for v in data[key])
            ):
                errors.append(f"{path}: field '{key}' must be a list of strings")
                bad_field = True
        if not bad_field:
            features.append((path.parent, data))
    return features, errors


def check_features(root: Path) -> list[str]:
    features, errors = discover_features(root)
    if not features:
        return errors

    feature_names: set[str] = set()
    module_owner: dict[str, str] = {}
    dir_owner: dict[Path, str] = {}

    for fdir, data in features:
        fname = data["name"]
        if fname in feature_names:
            errors.append(f"{fdir / 'feature.json'}: duplicate feature name '{fname}'")
        feature_names.add(fname)
        fdir_resolved = fdir.resolve()
        dir_owner[fdir_resolved] = fname

        for rel in data.get("script_files", []):
            rel_path = Path(rel)
            if rel_path.is_absolute() or rel.startswith(("/", "\\")) or ".." in rel_path.parts:
                errors.append(f"{fdir / 'feature.json'}: invalid script_files entry '{rel}'")
                continue
            target = (fdir / rel_path).resolve()
            if target != fdir_resolved and fdir_resolved not in target.parents:
                errors.append(
                    f"{fdir / 'feature.json'}: script_files entry '{rel}' escapes feature directory"
                )
                continue
            if not target.is_file():
                errors.append(f"{fdir / 'feature.json'}: missing script file '{rel}'")

        for luau in sorted(fdir.rglob("*.luau")):
            stem = luau.stem
            if stem in module_owner and module_owner[stem] != fname:
                errors.append(
                    f"{luau}: Luau module name '{stem}' collides across features "
                    f"'{module_owner[stem]}' and '{fname}'"
                )
            module_owner[stem] = fname

    for fdir, data in features:
        fname = data["name"]
        for luau in sorted(fdir.rglob("*.luau")):
            text = _strip_lua_comments(luau.read_text(encoding="utf-8", errors="replace"))
            for match in REQUIRE_RE.finditer(text):
                target = match.group(1) if match.group(1) is not None else match.group(3)
                if ".." in target or "/" in target or "\\" in target:
                    errors.append(
                        f"{luau}: forbidden path require('{target}') inside feature '{fname}'"
                    )
                    continue
                owner = module_owner.get(target)
                if owner is not None and owner != fname:
                    errors.append(
                        f"{luau}: cross-feature require('{target}') from feature '{fname}' "
                        f"to feature '{owner}'"
                    )

        for ext in ("*.hpp", "*.h", "*.cpp", "*.cc"):
            for cpp in sorted(fdir.rglob(ext)):
                text = strip_cpp(
                    cpp.read_text(encoding="utf-8", errors="replace"), strip_strings=False
                )
                for match in INCLUDE_RE.finditer(text):
                    inc = match.group(1).replace("\\", "/")
                    parts = [p for p in inc.split("/") if p and p != "."]
                    for other_dir, other_name in dir_owner.items():
                        if other_name == fname:
                            continue
                        candidates = (
                            (cpp.parent / inc).resolve(),
                            (fdir.parent / inc).resolve(),
                            (root / inc).resolve(),
                        )
                        cross = any(c == other_dir or other_dir in c.parents for c in candidates)
                        if not cross and not inc.startswith("astral/") and parts:
                            if parts[0] == other_dir.name:
                                cross = True
                        if cross:
                            errors.append(
                                f"{cpp}: cross-feature #include \"{inc}\" from feature '{fname}' "
                                f"to feature '{other_name}'"
                            )
                            break
    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Check FeatureSet isolation (ADR-012).")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    args = parser.parse_args(argv)

    errors = check_features(args.root.resolve())
    if errors:
        for err in errors:
            print(f"[feature_check] ERROR: {err}", file=sys.stderr)
        return 1
    print("[feature_check] OK: zero cross-feature require() or #include violations.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

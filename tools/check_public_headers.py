#!/usr/bin/env python3
"""CTest guardrail: ensure zero third-party or OS vendor leakage in public headers."""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from _cpp_lex import strip_cpp

HEADER_EXTS = {".h", ".hpp", ".hh"}
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"])([^">]+)[">]', re.MULTILINE)

# Complete C++20 standard library header allowlist.
CPP20_STD_HEADERS = {
    "algorithm", "any", "array", "atomic", "barrier", "bit", "bitset",
    "cassert", "cctype", "cerrno", "cfenv", "cfloat", "charconv", "chrono",
    "cinttypes", "climits", "clocale", "cmath", "compare", "complex",
    "concepts", "condition_variable", "coroutine", "csetjmp", "csignal",
    "cstdarg", "cstddef", "cstdint", "cstdio", "cstdlib", "cstring", "ctime",
    "cuchar", "cwchar", "cwctype", "deque", "exception", "execution",
    "filesystem", "format", "forward_list", "fstream", "functional", "future",
    "initializer_list", "iomanip", "ios", "iosfwd", "iostream", "istream",
    "iterator", "latch", "limits", "list", "locale", "map", "memory",
    "memory_resource", "mutex", "new", "numbers", "numeric", "optional",
    "ostream", "queue", "random", "ranges", "ratio", "regex",
    "scoped_allocator", "semaphore", "set", "shared_mutex", "source_location",
    "span", "sstream", "stack", "stdexcept", "stop_token", "streambuf",
    "string", "string_view", "syncstream", "system_error", "thread", "tuple",
    "type_traits", "typeindex", "typeinfo", "unordered_map", "unordered_set",
    "utility", "valarray", "variant", "vector", "version",
}

FORBIDDEN_SYMBOL_RE = re.compile(
    r"\b(?:"
    r"Vk[A-Z][A-Za-z0-9_]*|"
    r"Vma[A-Z][A-Za-z0-9_]*|"
    r"SDL_[A-Za-z0-9_]+|"
    r"ImGui[A-Za-z0-9_]*|ImVec[24]|ImDraw[A-Za-z0-9_]*|"
    r"ma_[a-z][a-z0-9_]*|"
    r"lua_[A-Za-z0-9_]+|lua_State|"
    r"cgltf_[a-z0-9_]+|meshopt_[a-z0-9_]+|stbi_[a-z0-9_]+|"
    r"HWND|HINSTANCE|HANDLE|CAMetalLayer|ID3D12[A-Za-z0-9_]*"
    r")\b|\b(?:JPH|glm|ImGui|slang|entt|fastgltf|nlohmann)::"
)


def has_pragma_once(comment_free: str) -> bool:
    for line in comment_free.splitlines():
        stripped = line.strip()
        if not stripped:
            continue
        return stripped == "#pragma once"
    return False


def _is_allowed_include(
    delim: str, inc_path: str, header_file: Path, include_root: Path
) -> bool:
    norm = inc_path.replace("\\", "/")
    if ".." in Path(norm).parts or norm.startswith("/"):
        return False
    if delim == "<":
        return norm in CPP20_STD_HEADERS
    # Quoted include: allow "astral/..." or an existing sibling header strictly inside include_root.
    if norm.startswith("astral/"):
        return True
    try:
        resolved = (header_file.parent / norm).resolve()
        resolved.relative_to(include_root.resolve())
        return resolved.is_file()
    except ValueError:
        return False


def run_check(root: Path) -> list[str]:
    errors: list[str] = []
    modules_dir = root / "modules"
    if not modules_dir.exists():
        return errors

    for include_dir in sorted(modules_dir.glob("*/include")):
        for header in sorted(include_dir.rglob("*")):
            if not header.is_file() or header.suffix.lower() not in HEADER_EXTS:
                continue
            rel = header.relative_to(root).as_posix()
            raw = header.read_text(encoding="utf-8", errors="replace")
            no_comments = strip_cpp(raw, strip_strings=False)
            no_comments_or_strings = strip_cpp(raw, strip_strings=True)

            if not has_pragma_once(no_comments):
                errors.append(f"{rel}: missing '#pragma once' as first directive.")

            for m in INCLUDE_RE.finditer(no_comments):
                delim, inc_path = m.group(1), m.group(2)
                if not _is_allowed_include(delim, inc_path, header, include_dir):
                    line = no_comments.count("\n", 0, m.start()) + 1
                    errors.append(
                        f"{rel}:{line}: forbidden third-party/OS/non-public include "
                        f"'{m.group(0).strip()}' (only C++20 stdlib and astral/* allowed)."
                    )

            for m in FORBIDDEN_SYMBOL_RE.finditer(no_comments_or_strings):
                line = no_comments_or_strings.count("\n", 0, m.start()) + 1
                errors.append(
                    f"{rel}:{line}: forbidden third-party/OS symbol '{m.group(0)}' in public header."
                )

    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path.cwd())
    args = parser.parse_args(argv)

    errors = run_check(args.root.resolve())
    if errors:
        for err in errors:
            print(f"[public_headers_clean] ERROR: {err}", file=sys.stderr)
        return 1

    print("[public_headers_clean] OK: zero third-party or OS leakage in public headers.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

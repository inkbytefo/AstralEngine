"""Shared newline-preserving C++20 and CMake lexing helpers for guardrails."""

from __future__ import annotations

CHAR_LITERAL_PREFIXES = ("u8", "u", "U", "L")


def _is_digit_separator(source: str, idx: int) -> bool:
    """Return True if single-quote at idx is a C++14/20 numeric digit separator."""
    if idx <= 0:
        return False
    prev = source[idx - 1]
    if not prev.isalnum():
        return False
    # Exclude char-literal encoding prefixes like L'a', u'a', U'a', u8'a'.
    if prev in ("u", "U", "L") and (idx == 1 or not (source[idx - 2].isalnum() or source[idx - 2] == "_")):
        return False
    if (
        prev == "8"
        and idx >= 2
        and source[idx - 2] == "u"
        and (idx == 2 or not (source[idx - 3].isalnum() or source[idx - 3] == "_"))
    ):
        return False
    return True


def strip_cpp(source: str, *, strip_strings: bool = True) -> str:
    """Strip C/C++ comments (and optionally literals) while preserving all newlines."""
    out: list[str] = []
    i = 0
    n = len(source)
    while i < n:
        ch = source[i]
        nxt = source[i + 1] if i + 1 < n else ""

        # Line comment //
        if ch == "/" and nxt == "/":
            while i < n and source[i] != "\n":
                out.append(" ")
                i += 1
            continue

        # Block comment /* ... */
        if ch == "/" and nxt == "*":
            out.extend("  ")
            i += 2
            while i < n:
                if source[i] == "*" and i + 1 < n and source[i + 1] == "/":
                    out.extend("  ")
                    i += 2
                    break
                out.append("\n" if source[i] == "\n" else " ")
                i += 1
            continue

        # Raw string literal R"delim(...)delim"
        if ch == "R" and nxt == '"':
            j = i + 2
            while j < n and source[j] != "(" and source[j] != "\n":
                j += 1
            if j < n and source[j] == "(":
                delim = source[i + 2 : j]
                end_seq = ")" + delim + '"'
                end_idx = source.find(end_seq, j + 1)
                if end_idx != -1:
                    span = source[i : end_idx + len(end_seq)]
                    if strip_strings:
                        out.extend("\n" if c == "\n" else " " for c in span)
                    else:
                        out.append(span)
                    i = end_idx + len(end_seq)
                    continue

        # Double-quoted string literal
        if ch == '"':
            start = i
            i += 1
            while i < n:
                c = source[i]
                if c == "\\" and i + 1 < n:
                    i += 2
                    continue
                i += 1
                if c == '"':
                    break
            span = source[start:i]
            if strip_strings:
                out.extend("\n" if c == "\n" else " " for c in span)
            else:
                out.append(span)
            continue

        # Single-quoted character literal (skipping C++14/20 digit separators like 100'000)
        if ch == "'" and not _is_digit_separator(source, i):
            start = i
            i += 1
            while i < n:
                c = source[i]
                if c == "\\" and i + 1 < n:
                    i += 2
                    continue
                i += 1
                if c == "'":
                    break
            span = source[start:i]
            if strip_strings:
                out.extend("\n" if c == "\n" else " " for c in span)
            else:
                out.append(span)
            continue

        out.append(ch)
        i += 1
    return "".join(out)


def strip_cmake_comments(source: str) -> str:
    """Strip CMake '#' comments (outside quoted strings) while preserving newlines."""
    out: list[str] = []
    i = 0
    n = len(source)
    in_quote = False
    while i < n:
        ch = source[i]
        if ch == '"' and (i == 0 or source[i - 1] != "\\"):
            in_quote = not in_quote
            out.append(ch)
            i += 1
            continue
        if not in_quote and ch == "#":
            # Handle bracket comment #[[ ... ]] or line comment # ...
            if i + 2 < n and source[i + 1 : i + 3] == "[[":
                end_idx = source.find("]]", i + 3)
                if end_idx != -1:
                    span = source[i : end_idx + 2]
                    out.extend("\n" if c == "\n" else " " for c in span)
                    i = end_idx + 2
                    continue
            while i < n and source[i] != "\n":
                out.append(" ")
                i += 1
            continue
        out.append(ch)
        i += 1
    return "".join(out)

#!/usr/bin/env python3
"""CTest guardrail: enforce file LOC, function LOC, and struct/class data member budgets."""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

from _cpp_lex import strip_cpp

CPP_EXTS = {".h", ".hpp", ".hh", ".c", ".cc", ".cpp", ".cxx"}
NON_MEMBER_PREFIX_RE = re.compile(
    r"^(?:using|typedef|friend|static_assert|template|enum|struct|class|union|"
    r"static|constexpr|consteval|constinit|inline|virtual|explicit|concept|requires)\b"
)
CONTROL_KEYWORDS = {"if", "for", "while", "switch", "catch", "else", "do", "try"}


def count_code_lines(stripped: str) -> int:
    return sum(1 for line in stripped.splitlines() if line.strip())


def line_number_at(text: str, idx: int) -> int:
    return text.count("\n", 0, idx) + 1


def find_matching(text: str, open_idx: int, open_ch: str, close_ch: str) -> int:
    depth = 0
    for idx in range(open_idx, len(text)):
        c = text[idx]
        if c == open_ch:
            depth += 1
        elif c == close_ch:
            depth -= 1
            if depth == 0:
                return idx
    return -1


def strip_balanced(text: str, open_ch: str, close_ch: str, replacement: str = " ") -> str:
    """Replace balanced open_ch...close_ch groups with replacement."""
    out: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        if text[i] == open_ch:
            end = find_matching(text, i, open_ch, close_ch)
            if end != -1:
                out.append(replacement)
                i = end + 1
                continue
        out.append(text[i])
        i += 1
    return "".join(out)


def strip_attributes_and_leading_qualifiers(header: str) -> str:
    """Remove leading access specifiers, [[attributes]], alignas(...), and template<...>."""
    s = header.strip()
    while True:
        prev = s
        # Preprocessor lines mixed before declaration
        s = re.sub(r"^(?:#[^\n]*\n\s*)+", "", s)
        # Access specifiers (public:, private:, protected:)
        s = re.sub(r"^(?:public|private|protected)\s*:\s*", "", s)
        # C++ attributes [[...]]
        if s.startswith("[["):
            end = s.find("]]")
            if end != -1:
                s = s[end + 2 :].strip()
        # alignas(...)
        m_align = re.match(r"^alignas\s*\(", s)
        if m_align:
            end = find_matching(s, m_align.end() - 1, "(", ")")
            if end != -1:
                s = s[end + 1 :].strip()
        # template <...>
        m_tmpl = re.match(r"^template\s*<", s)
        if m_tmpl:
            end = find_matching(s, m_tmpl.end() - 1, "<", ">")
            if end != -1:
                s = s[end + 1 :].strip()
        # Leading requires clause on template: template <...> requires ...
        m_req = re.match(r"^requires\b", s)
        if m_req:
            # Skip requires expression up to the next declaration keyword/type
            # Only handles parenthesized requires (...) cleanly
            rest = s[m_req.end() :].lstrip()
            if rest.startswith("("):
                end = find_matching(rest, 0, "(", ")")
                if end != -1:
                    s = rest[end + 1 :].strip()
        if s == prev:
            break
    return s


def _strip_angle_groups(text: str) -> str:
    """Strip <...> template argument lists without touching <=, >=, <<, >>, ->, <=>."""
    out: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        if text[i] == "<":
            nxt = text[i + 1] if i + 1 < n else ""
            prev = text[i - 1] if i > 0 else ""
            if nxt not in ("<", "=") and prev not in ("<", "-"):
                depth = 1
                j = i + 1
                valid = True
                while j < n and depth > 0:
                    c = text[j]
                    if c == ";" or c == "{":
                        valid = False
                        break
                    if c == "<" and (j + 1 >= n or text[j + 1] not in ("<", "=")):
                        depth += 1
                    elif c == ">" and (j == 0 or text[j - 1] != "-"):
                        depth -= 1
                    j += 1
                if valid and depth == 0:
                    out.append(" ")
                    i = j
                    continue
        out.append(text[i])
        i += 1
    return "".join(out)


def _is_class_or_struct_def(header: str) -> tuple[str, str] | None:
    """Return (kind, name) if header introduces a struct/class/union definition (not enum/friend/template)."""
    s = strip_attributes_and_leading_qualifiers(header)
    if not s or re.match(r"^(?:enum|friend|typedef|using)\b", s):
        return None
    m = re.match(
        r"^(struct|class|union)\s+(?:\[\[[^\]]*\]\]\s*|alignas\s*\([^)]*\)\s*)*"
        r"([A-Za-z_][A-Za-z0-9_:]*)?",
        s,
    )
    if not m:
        return None
    kind = m.group(1)
    name = m.group(2) or "<anonymous>"
    rest = s[m.end() :].strip()
    # A class/struct head before '{' contains only optional `final` and `: base_list`, never `(` or `=`.
    if "(" in rest or "=" in rest:
        return None
    if rest and not re.match(r"^(?:final\b\s*)?(?::[\s\S]*)?$", rest):
        return None
    return kind, name


def _is_namespace_or_extern(header: str) -> bool:
    s = strip_attributes_and_leading_qualifiers(header)
    return bool(re.match(r"^(?:inline\s+)?namespace\b", s) or re.match(r"^extern\b", s))


def _is_enum_def(header: str) -> bool:
    s = strip_attributes_and_leading_qualifiers(header)
    return bool(re.match(r"^enum\b", s))


def _extract_function_name(header: str) -> str | None:
    """If header is a C++20 function/method/ctor/operator definition head, return its name."""
    s = strip_attributes_and_leading_qualifiers(header)
    if not s:
        return None
    # Skip variable brace-initialization (`Foo x = { ... }` or `int arr[] = { ... }`)
    # and control keywords (`if (...) {`).
    first_tok = re.match(r"([A-Za-z_][A-Za-z0-9_]*)", s)
    if first_tok and first_tok.group(1) in CONTROL_KEYWORDS:
        return None
    # Strip balanced `decltype(...)` and `alignas(...)` so their parens don't look like param lists.
    cleaned = re.sub(r"\b(?:decltype|alignas|noexcept)\s*\(", " __ATTR__(", s)
    # Find the parameter list `(...)` (the first balanced paren group that isn't `__ATTR__`
    # and isn't part of `operator()` itself).
    param_start = -1
    i = 0
    n = len(cleaned)
    while i < n:
        if cleaned.startswith("__ATTR__(", i):
            end = find_matching(cleaned, i + 8, "(", ")")
            if end == -1:
                return None
            i = end + 1
            continue
        # Skip over `operator <sym>` (including `operator=`, `operator<=`, `operator()`, `operator[]`, `operator<=>`)
        if cleaned.startswith("operator", i) and (i == 0 or not (cleaned[i - 1].isalnum() or cleaned[i - 1] == "_")):
            m_op = re.match(r"operator\s*(?:\(\s*\)|\[\s*\]|[+\-*/%^&|~!=<>]+)\s*", cleaned[i:])
            if m_op:
                i += m_op.end()
                continue
        if cleaned[i] == "<":
            # Skip template argument lists in return type / class qualifier
            end = find_matching(cleaned, i, "<", ">")
            if end != -1 and "{" not in cleaned[i:end] and ";" not in cleaned[i:end]:
                i = end + 1
                continue
        if cleaned[i] == "(":
            param_start = i
            break
        if cleaned[i] == "=":
            # Assignment before '(' means variable initializer (`auto fn = [...](){}`), not a function def.
            return None
        i += 1

    if param_start == -1:
        return None
    param_end = find_matching(cleaned, param_start, "(", ")")
    if param_end == -1:
        return None

    # Validate what precedes param_start: extract function / operator / destructor name.
    prefix = cleaned[:param_start].strip()
    if not prefix:
        return None
    # Reject lambdas (`[...](...)`)
    if prefix.endswith("]"):
        # Check if it's `operator[]`
        if not re.search(r"\boperator\s*\[\s*\]$", prefix):
            return None

    # Validate suffix after `)`: allowed function qualifiers, trailing return, requires, or ctor init list.
    suffix = cleaned[param_end + 1 :].strip()
    if suffix.startswith("="):
        return None

    op_match = re.search(r"((?:[A-Za-z_][A-Za-z0-9_]*::)*operator\s*(?:\(\s*\)|\[\s*\]|[^\s(]+))$", prefix)
    if op_match:
        return re.sub(r"\s+", "", op_match.group(1))

    name_match = re.search(r"((?:[A-Za-z_][A-Za-z0-9_]*::)*~?[A-Za-z_][A-Za-z0-9_]*)$", prefix)
    if not name_match:
        return None
    name = name_match.group(1)
    if name in CONTROL_KEYWORDS:
        return None
    return name


def _is_data_member_decl(stmt: str) -> int:
    """Return number of direct non-static data members declared by stmt (0 if not a data member)."""
    s = strip_attributes_and_leading_qualifiers(stmt)
    if not s or s.startswith("#"):
        return 0
    if NON_MEMBER_PREFIX_RE.match(s):
        return 0

    # Split top-level comma-separated declarators (ignoring commas inside <...>, (...), {...}, [...])
    parts: list[str] = []
    cur: list[str] = []
    a = p = b = k = 0
    for ch in s:
        if ch == "<":
            a += 1
        elif ch == ">" and a > 0:
            a -= 1
        elif ch == "(":
            p += 1
        elif ch == ")" and p > 0:
            p -= 1
        elif ch == "{":
            b += 1
        elif ch == "}" and b > 0:
            b -= 1
        elif ch == "[":
            k += 1
        elif ch == "]" and k > 0:
            k -= 1
        elif ch == "," and a == 0 and p == 0 and b == 0 and k == 0:
            parts.append("".join(cur).strip())
            cur = []
            continue
        cur.append(ch)
    if cur:
        parts.append("".join(cur).strip())

    # Check the first declarator to ensure this isn't a method/ctor/dtor declaration.
    first = parts[0]
    # Remove trailing `= ...` initializer and `{ ... }` brace initializer.
    first_lhs = first.split("=", 1)[0].strip()
    first_lhs = strip_balanced(first_lhs, "{", "}", " ").strip()
    first_lhs = re.sub(r"\b(?:alignas|decltype)\s*\([^)]*\)", " ", first_lhs)
    first_lhs = _strip_angle_groups(first_lhs).strip()

    # Function pointer / member function pointer (`void (*cb)(int)`) IS a data member.
    if "(" in first_lhs and "(*" not in first_lhs:
        return 0
    if not re.search(r"[A-Za-z_][A-Za-z0-9_]*\s*(?:\[[^\]]*\])?(?:\s*:\s*\d+)?$", first_lhs):
        return 0
    return len(parts)


def scan_scope(
    rel: str,
    text: str,
    start: int,
    end: int,
    *,
    in_type: bool,
    is_test_file: bool,
    max_func_loc: int,
    max_members: int,
    exceptions: dict[str, int],
    errors: list[str],
) -> int:
    """Walk declarations in [start, end), checking types and functions. Returns direct member count if in_type."""
    member_count = 0
    i = start
    hdr_start = start

    while i < end:
        ch = text[i]

        # Skip preprocessor directive lines cleanly so `#if` / `#define` don't pollute headers.
        if ch == "#":
            nl = text.find("\n", i, end)
            i = end if nl == -1 else nl + 1
            if not text[hdr_start:i].strip().lstrip("#"):
                hdr_start = i
            continue

        # Skip balanced (...) in headers (including braced default arguments `Desc d = {}`!).
        if ch == "(":
            close_p = find_matching(text, i, "(", ")")
            if close_p == -1 or close_p >= end:
                break
            i = close_p + 1
            continue

        # Skip balanced [...] (attributes, array bounds).
        if ch == "[":
            close_k = find_matching(text, i, "[", "]")
            if close_k == -1 or close_k >= end:
                break
            i = close_k + 1
            continue

        if ch == ";":
            stmt = text[hdr_start:i].strip()
            if in_type and stmt:
                member_count += _is_data_member_decl(stmt)
            i += 1
            hdr_start = i
            continue

        if ch == "{":
            close_b = find_matching(text, i, "{", "}")
            if close_b == -1 or close_b >= end:
                break
            header = text[hdr_start:i].strip()

            # Case 1: Brace-initializer inside a constructor member-initializer list (`C() : a_{1} { ... }`)
            # or a member default brace-initializer (`int x{0};`).
            if in_type and _looks_like_member_brace_init(header):
                # Consume `{ ... }` as part of the current statement; `;` will finalize it.
                i = close_b + 1
                continue

            if _looks_like_ctor_init_brace(header, text, close_b + 1, end):
                i = close_b + 1
                continue

            # Case 2: Namespace / extern "C" block
            if _is_namespace_or_extern(header):
                scan_scope(
                    rel,
                    text,
                    i + 1,
                    close_b,
                    in_type=False,
                    is_test_file=is_test_file,
                    max_func_loc=max_func_loc,
                    max_members=max_members,
                    exceptions=exceptions,
                    errors=errors,
                )
                i = close_b + 1
                hdr_start = i
                continue

            # Case 3: Enum definition
            if _is_enum_def(header):
                i = close_b + 1
                # Wait for trailing ';'
                continue

            # Case 4: Struct / Class / Union definition
            type_info = _is_class_or_struct_def(header)
            if type_info is not None:
                _, type_name = type_info
                nested_members = scan_scope(
                    rel,
                    text,
                    i + 1,
                    close_b,
                    in_type=True,
                    is_test_file=is_test_file,
                    max_func_loc=max_func_loc,
                    max_members=max_members,
                    exceptions=exceptions,
                    errors=errors,
                )
                limit = exceptions.get(f"{rel}::{type_name}", max_members)
                if nested_members > limit:
                    line = line_number_at(text, hdr_start)
                    errors.append(
                        f"{rel}:{line}: type '{type_name}' has {nested_members} data members "
                        f"(budget <= {limit})."
                    )
                i = close_b + 1
                # Wait for trailing ';' (handles `struct Foo { ... } member_var;`)
                continue

            # Case 5: Function / Method / Constructor / Operator definition
            func_name = _extract_function_name(header)
            if func_name is not None:
                if not is_test_file:
                    body = text[i + 1 : close_b]
                    body_loc = count_code_lines(body)
                    limit = exceptions.get(f"{rel}::{func_name}", max_func_loc)
                    if body_loc > limit:
                        line = line_number_at(text, i)
                        errors.append(
                            f"{rel}:{line}: function '{func_name}' has {body_loc} "
                            f"code lines (budget <= {limit})."
                        )
                i = close_b + 1
                hdr_start = i
                continue

            # Fallback (e.g., global aggregate initializer `static constexpr Arr k = { ... };`)
            i = close_b + 1
            continue

        i += 1

    return member_count


def _looks_like_member_brace_init(header: str) -> bool:
    """Return True if header before '{' inside a class/struct is a member brace-initializer (`int x{}`)."""
    s = strip_attributes_and_leading_qualifiers(header)
    if not s or NON_MEMBER_PREFIX_RE.match(s) or re.search(r"\boperator\b", s):
        return False
    # Strip balanced `alignas(...)`, `decltype(...)`, `<...>`.
    reduced = re.sub(r"\b(?:alignas|decltype)\s*\([^)]*\)", " ", s)
    reduced = _strip_angle_groups(reduced).strip()

    # Locate first non-function-pointer '(' and first standalone assignment '=' (not ==, !=, <=, >=).
    paren_idx = -1
    for m in re.finditer(r"\(", reduced):
        if not reduced[m.start() :].startswith("(*"):
            paren_idx = m.start()
            break
    assign_m = re.search(r"(?<![=!<>])=(?!=)", reduced)
    assign_idx = assign_m.start() if assign_m else -1

    if assign_idx != -1:
        return paren_idx == -1 or assign_idx < paren_idx
    if paren_idx != -1:
        return False
    return bool(re.search(r"[A-Za-z_][A-Za-z0-9_]*\s*(?:\[[^\]]*\])?$", reduced))


def _looks_like_ctor_init_brace(header: str, text: str, after_close: int, end: int) -> bool:
    """Return True if '{...}' is a braced initializer inside a ctor member-initializer list (`C(int a) : a_{a} {`)."""
    # Must already have a `)` followed by a single `:` (not `::`) in header, and the next token
    # after this `{...}` must be `,` or `{` (another member init or the ctor body).
    if ")" not in header:
        return False
    # Check for single `:` after the last `)`
    after_paren = header[header.rfind(")") + 1 :]
    if not re.search(r"(?<!:):(?!:)", after_paren):
        return False
    j = after_close
    while j < end and text[j].isspace():
        j += 1
    return j < end and text[j] in (",", "{")


def run_check(root: Path, budget_path: Path) -> list[str]:
    budget = json.loads(budget_path.read_text(encoding="utf-8"))
    max_file_loc = int(budget["max_file_loc"])
    max_func_loc = int(budget["max_function_loc"])
    max_members = int(budget["max_struct_members"])
    exceptions: dict[str, int] = budget.get("exceptions", {})

    errors: list[str] = []
    scan_dirs = [root / "modules", root / "examples", root / "tools", root / "tests"]
    for base in scan_dirs:
        if not base.exists():
            continue
        for file_path in sorted(base.rglob("*")):
            if not file_path.is_file() or file_path.suffix.lower() not in CPP_EXTS:
                continue
            rel = file_path.relative_to(root).as_posix()
            is_test_file = "/tests/" in f"/{rel}" or rel.startswith("tests/")
            raw = file_path.read_text(encoding="utf-8", errors="replace")
            stripped = strip_cpp(raw, strip_strings=True)

            file_loc = count_code_lines(stripped)
            file_limit = exceptions.get(rel, max_file_loc)
            if file_loc > file_limit:
                errors.append(
                    f"{rel}: file has {file_loc} code lines (budget <= {file_limit})."
                )

            scan_scope(
                rel,
                stripped,
                0,
                len(stripped),
                in_type=False,
                is_test_file=is_test_file,
                max_func_loc=max_func_loc,
                max_members=max_members,
                exceptions=exceptions,
                errors=errors,
            )

    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path.cwd())
    parser.add_argument("--budget", type=Path, default=None)
    args = parser.parse_args(argv)

    root = args.root.resolve()
    budget = args.budget or (root / "tools" / "size_budget.json")
    errors = run_check(root, budget)
    if errors:
        for err in errors:
            print(f"[size_check] ERROR: {err}", file=sys.stderr)
        return 1

    print("[size_check] OK: all files, functions, and structs within size budget.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

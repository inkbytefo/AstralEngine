#!/usr/bin/env python3
"""Unit tests verifying that every CTest guardrail catches real violations and passes clean trees."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(TOOLS_DIR))

import check_docs
import check_editor_isolation
import check_layers
import check_public_headers
import check_sizes


def write_text(path: Path, content: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf-8")


class GuardrailTests(unittest.TestCase):
    def test_layer_check_accepts_strict_dag(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            manifest = {
                "modules": {
                    "core": {"layer": 0, "deps": []},
                    "rhi": {"layer": 1, "deps": ["core"]},
                    "render": {"layer": 2, "deps": ["core", "rhi"]},
                }
            }
            mpath = root / "tools" / "module_layers.json"
            write_text(mpath, json.dumps(manifest))
            write_text(
                root / "modules" / "render" / "src" / "renderer.cpp",
                '/* #include "astral/editor/nope.hpp" */\n'
                '#include "astral/rhi/device.hpp"\n'
                '#include "astral/core/math.hpp"\n',
            )
            self.assertEqual(check_layers.run_check(root, mpath, None), [])

    def test_layer_check_rejects_horizontal_upward_and_invalid_layer(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            bad_manifest = {
                "modules": {
                    "core": {"layer": "zero", "deps": []},
                    "rhi": {"layer": 1, "deps": ["core", "platform"]},
                    "platform": {"layer": 1, "deps": ["core"]},
                }
            }
            mpath = root / "tools" / "module_layers.json"
            write_text(mpath, json.dumps(bad_manifest))
            errors = check_layers.run_check(root, mpath, None)
            self.assertTrue(any("invalid layer" in e for e in errors), errors)
            self.assertTrue(any("Strict layer violation" in e for e in errors), errors)

    def test_layer_check_rejects_windows_case_backslash_relative_and_test_includes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            manifest = {
                "modules": {
                    "core": {"layer": 0, "deps": []},
                    "rhi": {"layer": 1, "deps": ["core"]},
                    "world": {"layer": 1, "deps": ["core"]},
                }
            }
            mpath = root / "tools" / "module_layers.json"
            write_text(mpath, json.dumps(manifest))
            write_text(
                root / "modules" / "world" / "src" / "bad1.cpp",
                '#include "astral/Rhi/device.hpp"\n',
            )
            write_text(
                root / "modules" / "world" / "src" / "bad2.cpp",
                '#include "astral\\rhi\\device.hpp"\n',
            )
            write_text(
                root / "modules" / "world" / "tests" / "bad_test.cpp",
                '#include "../../rhi/src/internal.hpp"\n',
            )
            errors = check_layers.run_check(root, mpath, None)
            self.assertEqual(len(errors), 3, errors)

    def test_layer_check_requires_cmake_graph_when_modules_exist(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            mpath = root / "tools" / "module_layers.json"
            write_text(mpath, json.dumps({"modules": {"core": {"layer": 0, "deps": []}}}))
            write_text(root / "modules" / "core" / "include" / "astral" / "core" / "a.hpp", "#pragma once\n")
            missing_graph = root / "build" / "astral_module_graph.json"
            errors = check_layers.run_check(root, mpath, missing_graph)
            self.assertTrue(any("does not exist" in e for e in errors), errors)

    def test_size_check_handles_cpp20_constructs_cleanly(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            budget = {
                "max_file_loc": 80,
                "max_function_loc": 10,
                "max_struct_members": 4,
                "exceptions": {},
            }
            bpath = root / "tools" / "size_budget.json"
            write_text(bpath, json.dumps(budget))

            # Clean C++20 file: enum class with >4 enumerators, template<class T> with locals, digit separator
            enumerators = ",\n    ".join(f"Key{i}" for i in range(12))
            write_text(
                root / "modules" / "core" / "include" / "astral" / "core" / "good.hpp",
                f"""#pragma once
#include <atomic>
#include <cstdint>
#include <functional>

enum class KeyCode : uint16_t {{
    {enumerators}
}};

struct Good {{
    alignas(64) std::atomic<int32_t> counter_{{0}};
    std::function<void(int)> callback_;
    int a{{1}};
    int b{{2}};
    static constexpr int kMax = 100'000;

    [[nodiscard]] int helper() const noexcept {{
        return a + b;
    }}
}};

template <class T>
T add_one(T v) requires (sizeof(T) >= 1) {{
    T tmp = v;
    return tmp + T{{1}};
}}
""",
            )
            self.assertEqual(check_sizes.run_check(root, bpath), [])

    def test_size_check_catches_digit_separator_brace_members_and_cpp20_functions(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            budget = {
                "max_file_loc": 200,
                "max_function_loc": 6,
                "max_struct_members": 4,
                "exceptions": {},
            }
            bpath = root / "tools" / "size_budget.json"
            write_text(bpath, json.dumps(budget))

            body7 = "\n".join(f"        int v{i} = {i}; (void)v{i};" for i in range(7))
            write_text(
                root / "modules" / "core" / "src" / "bad_cpp20.cpp",
                f"""constexpr int kBudget = 100'000;

struct BraceHuge {{
    void inline_noop() {{}}
    int m1{{}};
    alignas(16) int m2{{0}};
    void inline_noop2() {{}}
    int m3{{}};
    int m4{{}};
    int m5{{}};

    explicit BraceHuge(int x) : m1{{x}}, m2{{x}} {{
{body7}
    }}

    [[nodiscard]] int operator[](int idx) const {{
{body7}
        return idx;
    }}

    void run_frame(double forced_dt = -1.0) {{
{body7}
        (void)forced_dt;
    }}

    bool operator<=(const BraceHuge& other) const noexcept(sizeof(int) == 4) {{
{body7}
        return m1 <= other.m1;
    }}

    void after_default_arg() {{
{body7}
    }}
}};

template <typename T>
decltype(auto) decltype_long(T x) {{
{body7}
    return x;
}}

template <typename T>
void long_requires(T x = {{}}) requires (sizeof(T) > 0) {{
{body7}
    (void)x;
}}
""",
            )
            errors = check_sizes.run_check(root, bpath)
            self.assertTrue(any("BraceHuge" in e and "5 data members" in e for e in errors), errors)
            self.assertTrue(any("BraceHuge" in e and "code lines" in e for e in errors), errors)
            self.assertTrue(any("operator[]" in e and "code lines" in e for e in errors), errors)
            self.assertTrue(any("run_frame" in e and "code lines" in e for e in errors), errors)
            self.assertTrue(any("operator<=" in e and "code lines" in e for e in errors), errors)
            self.assertTrue(any("after_default_arg" in e and "code lines" in e for e in errors), errors)
            self.assertTrue(any("decltype_long" in e and "code lines" in e for e in errors), errors)
            self.assertTrue(any("long_requires" in e and "code lines" in e for e in errors), errors)

    def test_public_headers_allowlist_and_vendor_symbols(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            write_text(
                root / "modules" / "rhi" / "include" / "astral" / "rhi" / "clean.hpp",
                """#pragma once
/* Multi-line
   comment preserving line numbers */
#include "astral/core/math.hpp"
#include <cstdint>
#include <span>

namespace astral::rhi {
constexpr const char* kEndpoint = "http://127.0.0.1:47777";
struct Device {};
}
""",
            )
            self.assertEqual(check_public_headers.run_check(root), [])

            write_text(
                root / "modules" / "rhi" / "include" / "astral" / "rhi" / "leaky.hpp",
                """#include <vulkan/vulkan.h>
#include <lz4.h>
#include "imgui.h"
#include "vulkan/vulkan.h"
#include "../src/private.hpp"
struct Bad {
    VkPipeline pipe;
    SDL_Gamepad* pad;
    fastgltf::Asset* asset;
};
""",
            )
            errors = check_public_headers.run_check(root)
            self.assertTrue(any("#pragma once" in e for e in errors), errors)
            self.assertTrue(any("<vulkan/vulkan.h>" in e for e in errors), errors)
            self.assertTrue(any('"imgui.h"' in e for e in errors), errors)
            self.assertTrue(any('"vulkan/vulkan.h"' in e for e in errors), errors)
            self.assertTrue(any("lz4.h" in e for e in errors), errors)
            self.assertTrue(any("../src/private.hpp" in e for e in errors), errors)
            self.assertTrue(any("VkPipeline" in e for e in errors), errors)
            self.assertTrue(any("SDL_Gamepad" in e for e in errors), errors)
            self.assertTrue(any("fastgltf::" in e for e in errors), errors)

    def test_editor_isolation_strips_comments_and_checks_tools_and_imgui_backends(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            mpath = root / "tools" / "module_layers.json"
            write_text(mpath, json.dumps({"editor_modules": ["editor_core", "editor"], "modules": {}}))

            # Comment mentioning imgui/Editor in runtime CMakeLists must NOT false-positive.
            write_text(
                root / "modules" / "app" / "CMakeLists.txt",
                "# Zero ImGui or Astral::Editor in app\nadd_library(astral_app STATIC)\n",
            )
            self.assertEqual(check_editor_isolation.run_check(root, mpath, None), [])

            # Real violations in examples/ and tools/
            write_text(
                root / "examples" / "pinball" / "CMakeLists.txt",
                "target_link_libraries(pinball PRIVATE Astral::App ImGui::ImGui)\n",
            )
            write_text(
                root / "tools" / "astral_cook" / "CMakeLists.txt",
                "target_link_libraries(astral_cook PRIVATE Astral::EditorCore)\n",
            )
            write_text(
                root / "examples" / "pinball" / "main.cpp",
                '#include "backends/imgui_impl_vulkan.h"\n'
                '#include "../../modules/editor_core/include/astral/editor_core/doc.hpp"\n',
            )
            errors = check_editor_isolation.run_check(root, mpath, None)
            self.assertEqual(len(errors), 4, errors)

    def test_docs_check_detects_architecture_drift_and_stale_adr_links(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            mpath = root / "tools" / "module_layers.json"
            write_text(
                mpath,
                json.dumps({"modules": {"core": {"layer": 0, "deps": []}}}),
            )
            write_text(root / "docs" / "Architecture.md", "| `core` | 1 | — |\n")
            write_text(
                root / "docs" / "decisions" / "README.md",
                "[ADR-001](ADR-001.md)\n[ADR-999](ADR-999.md)\n",
            )
            write_text(
                root / "docs" / "decisions" / "ADR-001.md",
                "## Requirement\n## References\nMIT License\n## Alternatives\n## Complexity\n",
            )
            write_text(root / "AGENTS.md", "# Rules\n")
            errors = check_docs.run_check(root, mpath)
            self.assertTrue(any("Layer mismatch" in e for e in errors), errors)
            self.assertTrue(any("ADR-999.md" in e for e in errors), errors)
            self.assertTrue(any("Decision" in e for e in errors), errors)


if __name__ == "__main__":
    unittest.main()

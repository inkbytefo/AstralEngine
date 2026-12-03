import json
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import check_features


class CheckFeaturesTests(unittest.TestCase):
    def test_valid_isolated_features_pass(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            a = root / "features" / "bumpers"
            b = root / "features" / "scoring"
            a.mkdir(parents=True)
            b.mkdir(parents=True)
            (a / "feature.json").write_text(
                json.dumps(
                    {
                        "name": "bumpers",
                        "emitted_events": ["BumperHit"],
                        "script_files": ["bumpers_helper.luau", "bumpers_main.luau"],
                    }
                ),
                encoding="utf-8",
            )
            (b / "feature.json").write_text(
                json.dumps({"name": "scoring", "consumed_events": ["BumperHit"]}),
                encoding="utf-8",
            )
            (a / "bumpers_helper.luau").write_text("return {}\n", encoding="utf-8")
            (a / "bumpers_main.luau").write_text(
                'local h = require("bumpers_helper")\nreturn h\n', encoding="utf-8"
            )
            (b / "scoring_main.luau").write_text("return {}\n", encoding="utf-8")
            self.assertEqual(check_features.check_features(root), [])

    def test_commented_require_is_ignored(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            a = root / "features" / "bumpers"
            b = root / "features" / "scoring"
            a.mkdir(parents=True)
            b.mkdir(parents=True)
            (a / "feature.json").write_text(json.dumps({"name": "bumpers"}), encoding="utf-8")
            (b / "feature.json").write_text(json.dumps({"name": "scoring"}), encoding="utf-8")
            (a / "bumpers_main.luau").write_text("return {}\n", encoding="utf-8")
            (b / "scoring_main.luau").write_text(
                '-- require("bumpers_main")\n--[[ require("bumpers_main") ]]\nreturn {}\n',
                encoding="utf-8",
            )
            self.assertEqual(check_features.check_features(root), [])

    def test_cross_feature_luau_require_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            a = root / "features" / "bumpers"
            b = root / "features" / "scoring"
            a.mkdir(parents=True)
            b.mkdir(parents=True)
            (a / "feature.json").write_text(json.dumps({"name": "bumpers"}), encoding="utf-8")
            (b / "feature.json").write_text(json.dumps({"name": "scoring"}), encoding="utf-8")
            (a / "bumpers_main.luau").write_text("return {}\n", encoding="utf-8")
            (b / "scoring_main.luau").write_text(
                'local illegal = require("bumpers_main")\nreturn illegal\n', encoding="utf-8"
            )
            errs = check_features.check_features(root)
            self.assertTrue(any("cross-feature require" in e for e in errs))

    def test_parentheseless_cross_feature_require_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            a = root / "features" / "bumpers"
            b = root / "features" / "scoring"
            a.mkdir(parents=True)
            b.mkdir(parents=True)
            (a / "feature.json").write_text(json.dumps({"name": "bumpers"}), encoding="utf-8")
            (b / "feature.json").write_text(json.dumps({"name": "scoring"}), encoding="utf-8")
            (a / "bumpers_main.luau").write_text("return {}\n", encoding="utf-8")
            (b / "scoring_main.luau").write_text(
                'local illegal = require "bumpers_main"\nreturn illegal\n', encoding="utf-8"
            )
            errs = check_features.check_features(root)
            self.assertTrue(any("cross-feature require" in e for e in errs))

    def test_cross_feature_cpp_include_and_astral_namespace(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            a = root / "features" / "core"
            b = root / "features" / "scoring"
            a.mkdir(parents=True)
            b.mkdir(parents=True)
            (a / "feature.json").write_text(json.dumps({"name": "core"}), encoding="utf-8")
            (b / "feature.json").write_text(json.dumps({"name": "scoring"}), encoding="utf-8")
            (a / "helper.hpp").write_text("#pragma once\n", encoding="utf-8")

            # Including astral/core/math.hpp must NOT false-positive against feature named 'core'.
            (b / "score.cpp").write_text('#include "astral/core/math.hpp"\n', encoding="utf-8")
            self.assertEqual(check_features.check_features(root), [])

            # Direct relative or folder include to feature 'core' MUST fail.
            (b / "score.cpp").write_text('#include "core/helper.hpp"\n', encoding="utf-8")
            errs = check_features.check_features(root)
            self.assertTrue(any("cross-feature #include" in e for e in errs))

            (b / "score.cpp").write_text('#include "../core/helper.hpp"\n', encoding="utf-8")
            errs = check_features.check_features(root)
            self.assertTrue(any("cross-feature #include" in e for e in errs))

    def test_missing_or_escaping_script_files_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            a = root / "features" / "bumpers"
            a.mkdir(parents=True)
            (a / "feature.json").write_text(
                json.dumps({"name": "bumpers", "script_files": ["missing.luau", "../escape.luau"]}),
                encoding="utf-8",
            )
            errs = check_features.check_features(root)
            self.assertTrue(any("missing script file" in e for e in errs))
            self.assertTrue(any("invalid script_files entry" in e for e in errs))

    def test_long_bracket_require_and_backticks_and_cpp_comments(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            a = root / "features" / "bumpers"
            b = root / "features" / "scoring"
            a.mkdir(parents=True)
            b.mkdir(parents=True)
            (a / "feature.json").write_text(json.dumps({"name": "bumpers"}), encoding="utf-8")
            (b / "feature.json").write_text(json.dumps({"name": "scoring"}), encoding="utf-8")
            (a / "bumpers_main.luau").write_text("return {}\n", encoding="utf-8")
            (a / "bumper.hpp").write_text("#pragma once\n", encoding="utf-8")

            # Commented C++ #include must be ignored; backtick `--[[` must not hide require().
            (b / "score.cpp").write_text('// #include "../bumpers/bumper.hpp"\n', encoding="utf-8")
            (b / "scoring_main.luau").write_text(
                'local s = `--[[`\nlocal bad = require([[bumpers_main]])\nreturn bad\n',
                encoding="utf-8",
            )
            errs = check_features.check_features(root)
            self.assertEqual(len(errs), 1)
            self.assertIn("cross-feature require", errs[0])


if __name__ == "__main__":
    unittest.main()

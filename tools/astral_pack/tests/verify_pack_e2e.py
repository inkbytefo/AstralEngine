#!/usr/bin/env python3
"""End-to-end CTest for astral_cook + astral_pack + executing the packaged standalone game."""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tempfile
from pathlib import Path


def run_checked(cmd: list[str], cwd: Path | None = None) -> subprocess.CompletedProcess[str]:
    proc = subprocess.run(
        cmd,
        cwd=str(cwd) if cwd else None,
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        print(f"COMMAND FAILED ({proc.returncode}): {cmd}", file=sys.stderr)
        if proc.stdout:
            print(f"STDOUT:\n{proc.stdout}", file=sys.stderr)
        if proc.stderr:
            print(f"STDERR:\n{proc.stderr}", file=sys.stderr)
        raise SystemExit(1)
    return proc


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--cook-exe", required=True)
    parser.add_argument("--pack-exe", required=True)
    parser.add_argument("--sample-game-exe", required=True)
    parser.add_argument("--engine-shaders-dir", required=True)
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="astral_pack_e2e_") as tmp_str:
        tmp = Path(tmp_str)
        game_assets = tmp / "game_assets"
        (game_assets / "scenes").mkdir(parents=True, exist_ok=True)
        (game_assets / "scenes" / "intro.json").write_text(
            json.dumps({"scene": "intro", "version": 1}), encoding="utf-8"
        )
        (game_assets / "readme.txt").write_text("AstralEngine v4 packaged asset\n", encoding="utf-8")

        # 1. Verify standalone astral_cook CLI + --write-ameta + --catalog
        standalone_apak = tmp / "standalone_cook.apak"
        standalone_cat = tmp / "standalone_catalog.json"
        run_checked(
            [
                args.cook_exe,
                f"--input={game_assets}",
                f"--out={standalone_apak}",
                f"--catalog={standalone_cat}",
                "--write-ameta",
            ]
        )
        if not standalone_apak.is_file() or not standalone_cat.is_file():
            print("astral_cook did not emit expected .apak or catalog.json", file=sys.stderr)
            return 1
        if not (game_assets / "scenes" / "intro.json.ameta").is_file():
            print("astral_cook --write-ameta did not create .ameta sidecar", file=sys.stderr)
            return 1

        # 2. Verify astral_pack CLI producing a full self-contained game distribution folder
        dist_dir = tmp / "dist"
        cache_dir = tmp / "shader_cache"
        run_checked(
            [
                args.pack_exe,
                "--name=packaged_sandbox",
                f"--exe={args.sample_game_exe}",
                f"--game-assets={game_assets}",
                f"--engine-assets={args.engine_shaders_dir}",
                f"--out={dist_dir}",
                f"--cache-dir={cache_dir}",
                "--version=4.0.0",
            ]
        )

        manifest_path = dist_dir / "manifest.json"
        if not manifest_path.is_file():
            print("Missing manifest.json in packaged distribution", file=sys.stderr)
            return 1
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        if manifest.get("game_name") != "packaged_sandbox" or not manifest.get("editor_isolated"):
            print(f"Unexpected manifest contents: {manifest}", file=sys.stderr)
            return 1

        packaged_exe = dist_dir / manifest["executable"]
        engine_apak = dist_dir / "engine.apak"
        game_apak = dist_dir / "game.apak"
        for required in (packaged_exe, engine_apak, game_apak):
            if not required.is_file() or required.stat().st_size == 0:
                print(f"Missing or empty packaged artifact: {required}", file=sys.stderr)
                return 1

        # 3. Execute the packaged standalone game binary directly from dist_dir!
        run_checked([str(packaged_exe), "--headless", "--max-frames=3"], cwd=dist_dir)

    print("astral_pack_e2e_integration: ALL PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

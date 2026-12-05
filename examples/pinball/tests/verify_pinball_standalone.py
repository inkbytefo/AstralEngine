#!/usr/bin/env python3
"""End-to-end packaging and standalone execution test for Phase 6 3D Pinball."""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def make_isolated_runtime_env() -> dict[str, str]:
    """Strip Vulkan SDK / slangc paths so packaged playback cannot invoke slangc."""
    env = dict(os.environ)
    env.pop("VULKAN_SDK", None)
    path_key = "PATH" if "PATH" in env else ("Path" if "Path" in env else "PATH")
    raw_path = env.get(path_key, "")
    kept: list[str] = []
    for entry in raw_path.split(os.pathsep):
        if not entry:
            continue
        p = Path(entry)
        if (p / "slangc.exe").is_file() or (p / "slangc").is_file():
            continue
        kept.append(entry)
    env[path_key] = os.pathsep.join(kept)
    return env


def build_standalone_script(src_script: Path, dst_script: Path) -> None:
    lines = [ln for ln in src_script.read_text(encoding="utf-8").splitlines() if ln.strip()]
    vfs_check = json.dumps(
        {
            "jsonrpc": "2.0",
            "id": 9901,
            "method": "script.eval",
            "params": {
                "source": (
                    "local s = world.entities_with('PinballScore'); "
                    "assert(#s == 1, 'PinballScore missing'); "
                    "local st = world.get(s[1], 'PinballScore'); "
                    "assert(st and st.packaged_vfs == true, "
                    "'Standalone packaged pinball must load FeatureSets from game.apak'); "
                    "assert(st.packaged_shaders == true and st.cooked_shader_loads >= 16, "
                    "'Standalone packaged pinball must load all cooked SPIR-V shaders from engine.apak'); "
                    "return st.cooked_shader_loads"
                )
            },
        }
    )
    out_lines: list[str] = []
    inserted = False
    for ln in lines:
        obj = json.loads(ln)
        if not inserted and obj.get("method") == "engine.quit":
            out_lines.append(vfs_check)
            inserted = True
        out_lines.append(ln)
    if not inserted:
        out_lines.append(vfs_check)
    dst_script.write_text("\n".join(out_lines) + "\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify standalone packaged 3D Pinball.")
    parser.add_argument("--pack-exe", required=True)
    parser.add_argument("--pinball-exe", required=True)
    parser.add_argument("--game-assets-dir", required=True)
    parser.add_argument("--engine-shaders-dir", required=True)
    parser.add_argument("--agent-script", required=True)
    parser.add_argument("--golden-dir", required=True)
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="astral_pinball_pack_") as tmp_str:
        tmp = Path(tmp_str)
        dist_dir = tmp / "dist"
        cache_dir = tmp / "cache"

        pack_cmd = [
            args.pack_exe,
            "--name=pinball",
            f"--exe={args.pinball_exe}",
            f"--game-assets={args.game_assets_dir}",
            f"--engine-assets={args.engine_shaders_dir}",
            f"--out={dist_dir}",
            f"--cache-dir={cache_dir}",
            "--version=1.0.0",
        ]
        pack_res = subprocess.run(pack_cmd, capture_output=True, text=True, check=False)
        if pack_res.returncode != 0:
            print(f"[pinball_pack_e2e] astral_pack failed ({pack_res.returncode}):", file=sys.stderr)
            print(pack_res.stdout, file=sys.stderr)
            print(pack_res.stderr, file=sys.stderr)
            return 1

        manifest_path = dist_dir / "manifest.json"
        if not manifest_path.is_file():
            print("[pinball_pack_e2e] manifest.json missing", file=sys.stderr)
            return 1
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        if manifest.get("game_name") != "pinball" or manifest.get("editor_isolated") is not True:
            print(f"[pinball_pack_e2e] invalid manifest: {manifest}", file=sys.stderr)
            return 1

        archives = {a["path"]: a for a in manifest.get("archives", [])}
        if "game.apak" not in archives or "engine.apak" not in archives:
            print(f"[pinball_pack_e2e] missing expected archives: {archives}", file=sys.stderr)
            return 1
        if archives["game.apak"].get("entries", 0) < 9:
            print(f"[pinball_pack_e2e] game.apak missing feature entries: {archives['game.apak']}", file=sys.stderr)
            return 1
        if archives["engine.apak"].get("compiled_shaders", 0) < 16:
            print(f"[pinball_pack_e2e] engine.apak missing compiled shaders: {archives['engine.apak']}", file=sys.stderr)
            return 1

        packed_exe = dist_dir / manifest["executable"]
        if not packed_exe.is_file() or not (dist_dir / "game.apak").is_file() or not (dist_dir / "engine.apak").is_file():
            print("[pinball_pack_e2e] packaged files missing in dist_dir", file=sys.stderr)
            return 1

        golden_src = Path(args.golden_dir)
        golden_dst = dist_dir / "golden"
        golden_dst.mkdir(parents=True, exist_ok=True)
        for png in golden_src.glob("*.png"):
            shutil.copy2(png, golden_dst / png.name)

        standalone_script = tmp / "standalone_playthrough.jsonl"
        build_standalone_script(Path(args.agent_script), standalone_script)
        isolated_env = make_isolated_runtime_env()

        # 1. Full playthrough + golden + packaged VFS + cooked engine.apak SPIR-V verification
        #    with slangc & VULKAN_SDK stripped from the runtime environment.
        run_cmd = [
            str(packed_exe),
            "--headless",
            "--gpu",
            "--width=320",
            "--height=240",
            f"--agent-script={standalone_script}",
        ]
        run_res = subprocess.run(
            run_cmd, cwd=dist_dir, env=isolated_env, capture_output=True, text=True, check=False
        )
        if run_res.returncode != 0:
            print(f"[pinball_pack_e2e] packaged pinball exited {run_res.returncode}:", file=sys.stderr)
            print(run_res.stdout, file=sys.stderr)
            print(run_res.stderr, file=sys.stderr)
            return 1

        resp_count = 0
        max_audio_plays = 0
        cooked_shaders_loaded = 0
        for line in run_res.stdout.splitlines():
            line = line.strip()
            if not line.startswith("{"):
                continue
            obj = json.loads(line)
            if "error" in obj:
                print(f"[pinball_pack_e2e] RPC error in standalone run: {line}", file=sys.stderr)
                return 1
            res_obj = obj.get("result")
            if isinstance(res_obj, dict) and "total_plays" in res_obj:
                max_audio_plays = max(max_audio_plays, int(res_obj["total_plays"]))
            if obj.get("id") == 9901 and isinstance(res_obj, dict):
                cooked_shaders_loaded = int(res_obj.get("value", 0))
            resp_count += 1
        if resp_count < 10 or max_audio_plays < 5 or cooked_shaders_loaded < 16:
            print(
                f"[pinball_pack_e2e] insufficient standalone evidence: rpcs={resp_count}, "
                f"audio={max_audio_plays}, cooked_shaders={cooked_shaders_loaded}",
                file=sys.stderr,
            )
            return 1

        # 2. Verify executable-relative archive discovery when launched from an unrelated CWD.
        other_cwd = tmp / "other_cwd"
        other_cwd.mkdir(parents=True, exist_ok=True)
        cwd_res = subprocess.run(
            [str(packed_exe), "--headless", "--gpu", "--width=160", "--height=120", "--max-frames=2"],
            cwd=other_cwd,
            env=isolated_env,
            capture_output=True,
            text=True,
            check=False,
        )
        if cwd_res.returncode != 0:
            print(f"[pinball_pack_e2e] launch from unrelated CWD failed ({cwd_res.returncode}):", file=sys.stderr)
            print(cwd_res.stderr, file=sys.stderr)
            return 1

        # 3. Negative isolation proof: package with an EMPTY engine.apak (zero cooked SPIR-V) and
        #    confirm the standalone binary FAILS cleanly instead of silently falling back to the
        #    build machine's source shader directory.
        empty_dist = tmp / "empty_engine_dist"
        empty_pack = subprocess.run(
            [
                args.pack_exe,
                "--name=pinball",
                f"--exe={args.pinball_exe}",
                f"--game-assets={args.game_assets_dir}",
                f"--out={empty_dist}",
                "--version=1.0.0",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        if empty_pack.returncode != 0:
            print("[pinball_pack_e2e] empty_engine_dist pack failed unexpectedly", file=sys.stderr)
            return 1
        neg_res = subprocess.run(
            [
                str(empty_dist / manifest["executable"]),
                "--headless",
                "--gpu",
                "--width=160",
                "--height=120",
                "--max-frames=2",
            ],
            cwd=empty_dist,
            env=isolated_env,
            capture_output=True,
            text=True,
            check=False,
        )
        if neg_res.returncode == 0:
            print(
                "[pinball_pack_e2e] ISOLATION FAILURE: packaged pinball succeeded with empty "
                "engine.apak (must NOT fall back to host source shader directory!)",
                file=sys.stderr,
            )
            return 1

        print(
            f"[pinball_pack_e2e] OK: packed {manifest['executable']} "
            f"(game.apak={archives['game.apak']['entries']} entries, "
            f"engine.apak={archives['engine.apak']['compiled_shaders']} cooked SPIR-V, "
            f"loaded={cooked_shaders_loaded} stages, {resp_count} RPCs, {max_audio_plays} audio plays, "
            f"unrelated-CWD OK, empty-engine-apak rejected)"
        )
        return 0


if __name__ == "__main__":
    raise SystemExit(main())

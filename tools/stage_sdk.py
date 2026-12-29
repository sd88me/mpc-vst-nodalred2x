#!/usr/bin/env python3
"""Assemble and validate the native MPC plugin folder from an ARM64 binary."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

from validate_sdk import ROOT, SDK
import make_tui


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--beta", action="store_true")
    make_tui.add_skin_options(parser)
    args = parser.parse_args()

    manifest = json.loads((ROOT / "plugin.json").read_text(encoding="utf-8"))
    if args.beta:
        manifest.update(name="NodalRed2x 2 Beta", uid="NodB", file64="VST/nodalred2x2beta-arm64.so")
    build_dir = ROOT / "build/sdk"
    folder = build_dir / (manifest["manufacturer"] + " - VST - " + manifest["name"])
    if folder.resolve().parent != build_dir or not args.binary.is_file():
        parser.error("expected a binary and a staging folder inside build/sdk")
    if folder.exists():
        shutil.rmtree(folder)
    target = folder / manifest["file64"]
    target.parent.mkdir(parents=True)
    shutil.copyfile(args.binary, target)

    (folder / "plugin.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    (folder / "version.xml").write_text(
        '<?xml version="1.0" encoding="utf-8"?>\n'
        '<plugincontent version="1.0">\n'
        f'    <version>{manifest["version"]}.0</version>\n'
        '    <uiversion>0.1.0.0</uiversion>\n'
        '</plugincontent>\n', encoding="utf-8",
    )
    shutil.copytree(ROOT / "release/nodalred2x", folder / "nodalred2x")
    for name in ("LICENSE", "CREDITS.md"):
        shutil.copyfile(ROOT / name, folder / name)
    shutil.copyfile(SDK / "LICENSE", folder / "MPC-Plugin-SDK-LICENSE.txt")
    make_tui.OUT = str(folder / "Plugin Skins")
    make_tui.main(args.knob_art, args.reference_art)
    subprocess.run([sys.executable, str(ROOT / "tools/validate_sdk.py"), str(folder), "--strict"], check=True)
    print(f"Built {folder}")


if __name__ == "__main__":
    main()

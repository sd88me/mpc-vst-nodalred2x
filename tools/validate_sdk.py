#!/usr/bin/env python3
"""Run the pinned Akai validator for the ARM64 NodalRed2x instrument."""
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
SDK = Path(os.environ.get("MPC_SDK") or ROOT / "vendor/mpc-plugin-builder-sdk").resolve()


def main():
    version = SDK / "VERSION"
    if not version.is_file() or version.read_text(encoding="utf-8").strip() != "1.1":
        sys.exit(f"MPC_SDK must point to MPC Plugin SDK 1.1: {SDK}")
    sys.path.insert(0, str(SDK / "tools"))
    import validate

    # SDK 1.1 assumes a dual-architecture build. Require file64 and check every
    # binary that the manifest declares, along with the skin and metadata.
    validate.REQUIRED_PLUGIN_KEYS = tuple(
        key for key in validate.REQUIRED_PLUGIN_KEYS if key != "file32"
    )
    return validate.main()


if __name__ == "__main__":
    sys.exit(main())

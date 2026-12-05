#!/usr/bin/env bash
# Build the native instrument and package it for VST2 Plugins and OpenMPC.
# SKIP_BUILD=1 packages the already staged Release build.
set -euo pipefail
cd "$(dirname "$0")"

version=$(python3 -c 'import json; print(json.load(open("plugin.json"))["version"])')
if [ "${1:-$version}" != "$version" ]; then
  echo "Requested version $1 differs from plugin.json ($version)" >&2
  exit 1
fi

[ -n "${SKIP_BUILD:-}" ] || ./build-sdk.sh
exec tools/package_catalog.sh

#!/usr/bin/env bash
# Build NodalRed2x 2 (the native front end src/NodalRed2xPlugin.cpp around the engine) into build/sdk/"sd88me - VST - NodalRed2x"/ (arm64 only, Gen2:
# the DSP emulator's JIT has no 32-bit ARM backend). The engine archive comes from
# ./build.sh engine aarch64 (Docker, gcc); the front end is compiled in the same image against the plugin framework headers. The 1.x
# wrapper build is available through ./build.sh legacy.
#   ./build-sdk.sh            gen params, engine archive, plugin .so, folder (plugin.json, version.xml, Plugin Skins, nodalred2x/roms, nodalred2x/banks)
#   ./build-sdk.sh test       tests/run.sh (ASan/UBSan, your ROM) + the builder's host_sim on a native build
#   ./build-sdk.sh beta       the same as "NodalRed2x 2 Beta" (uid NodB): installs next to the release; carries your ROM, sound sets and name cache
# MPC_SDK: optional SDK 1.1 checkout; defaults to the pinned SDK. MPC_VST: mpc-vst-plugins (wrapper/engine.h). NR2X_ROMS / NR2X_BANKS: default ./data/roms, ./data/banks.
set -euo pipefail
cd "$(dirname "$0")"
SDK="${MPC_SDK:-$PWD/vendor/mpc-plugin-builder-sdk}"
MV="${MPC_VST:-$HOME/mpc-vst-plugins}"
[ -f "$SDK/framework/mpc_plugin.h" ] || { echo "need the plugin builder (MPC_SDK, now $SDK)" >&2; exit 1; }
[ -f "$SDK/VERSION" ] && [ "$(tr -d '\r\n' < "$SDK/VERSION")" = 1.1 ] || { echo "MPC_SDK must point to MPC Plugin SDK 1.1" >&2; exit 1; }
[ -f "$MV/wrapper/engine.h" ] || { echo "need mpc-vst-plugins (MPC_VST, now $MV)" >&2; exit 1; }
SDK="$(cd -- "$SDK" && pwd)"
export MPC_SDK="$SDK"
MV="$(cd -- "$MV" && pwd)"
export MPC_VST="$MV"
echo "MPC Plugin SDK $(cat "$SDK/VERSION")"
IMAGE=xenia-a64-builder          # the 1.x build's image (scripts/Dockerfile): Debian bookworm, glibc 2.36
NAME="NodalRed2x"; UID_="'N','o','d','R'"; SLUG=nodalred2x
if [ "${1:-}" = beta ]; then NAME="NodalRed2x 2 Beta"; UID_="'N','o','d','B'"; SLUG=nodalred2x2beta; fi
python3 tools/gen_sdk_params.py

libs() { local B="$1" l; for l in libnodalred2x_dsp.a n2xLib/libn2xLib.a hardwareLib/libhardwareLib.a mc68k/lib68kEmu.a synthLib/libsynthLib.a \
  baseLib/libbaseLib.a libresample/libresample.a dsp56kEmu/libdsp56kEmu.a dsp56kBase/libdsp56kBase.a asmjit/libasmjit.a vtuneSdk/libvtuneSdk.a; do printf '%s ' "$B/$l"; done; }

if [ "${1:-}" = test ]; then
  tests/run.sh
  # host_sim: a plain native build and a scratch plugin folder with your ROM
  mkdir -p build/sdk-native
  g++ -std=c++17 -O2 -g -fPIC -shared -fvisibility=hidden -I"$SDK/framework" -I"$MV/wrapper" -Isrc -o build/sdk-native/nodalred2x.so src/NodalRed2xPlugin.cpp \
    -Wl,--start-group $(libs build/x86) -Wl,--end-group -lpthread -ldl -lm
  scratch="$(mktemp -d)"; trap 'rm -rf "$scratch"' EXIT
  mkdir -p "$scratch/nodalred2x"; cp -r "${NR2X_ROMS:-data/roms}" "$scratch/nodalred2x/roms"; cp plugin.json "$scratch/"
  [ -f data/sounds.dat ] && cp data/sounds.dat "$scratch/nodalred2x/"
  HS=build/sdk-native/host_sim
  g++ -std=c++17 -O2 -I"$SDK/framework" -o "$HS" "$SDK/tools/host-sim/host_sim.cpp" -ldl -lpthread -lm
  # dump: the JSON only (the emulator logs to stdout as it boots)
  MPC_PLUGIN_FOLDER="$scratch" NR2X_LOG=/dev/null "$HS" build/sdk-native/nodalred2x.so dump 2>/dev/null | python3 -c '
import json, sys
t = sys.stdin.read(); d = json.JSONDecoder()
for i, c in enumerate(t):
    if c in "{[":
        try: obj, _ = d.raw_decode(t[i:]); break
        except ValueError: pass
else: sys.exit("host_sim dump: no JSON in its output")
json.dump(obj, sys.stdout, indent=1)' > build/sdk-native/params.json
  MPC_PLUGIN_FOLDER="$scratch" NR2X_LOG=/dev/null "$HS" build/sdk-native/nodalred2x.so test --notes 60,64,67 --wav build/sdk-native/test.wav 2>&1 \
    | grep -v -E 'MIPS:|^ |Recv:|_log@|operator\(\)|Latency|Resampler|thread priority|Boot using'
  exit "${PIPESTATUS[0]}"
fi

./build.sh engine aarch64      # vst/build/engine/libnodalred2x_all.a, from build/a64 (always rebuilt here: the 1.x x86 test writes the same path)
mkdir -p build/sdk-bin
BINARY="build/sdk-bin/$SLUG-arm64.so"
docker image inspect $IMAGE >/dev/null 2>&1 || docker build -q -t $IMAGE -f scripts/Dockerfile scripts
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD":/b -v "$SDK":/sdk:ro -v "$MV":/mv:ro -w /b $IMAGE aarch64-linux-gnu-g++ \
  -std=c++17 -O2 -fPIC -shared -fvisibility=hidden -fvisibility-inlines-hidden -fno-gnu-unique -ffunction-sections -fdata-sections \
  -Wall -Wextra -Wno-format-truncation -mcpu=cortex-a76 -I/sdk/framework -I/mv/wrapper -Isrc \
  -DNR2X_NAME="\"$NAME\"" -DNR2X_UID="$UID_" \
  -o "$BINARY" src/NodalRed2xPlugin.cpp vst/build/engine/libnodalred2x_all.a \
  -Wl,--gc-sections -Wl,--version-script=/sdk/tools/exports.map -Wl,--exclude-libs,ALL -static-libstdc++ -static-libgcc -ldl -lpthread -lm

if [ "${1:-}" = beta ]; then
  python3 tools/stage_sdk.py "$BINARY" --beta
  # The private beta can carry the developer's data for an on-device replacement.
  FOLDER="build/sdk/sd88me - VST - $NAME"
  [ ! -d "${NR2X_ROMS:-data/roms}" ] || cp -r "${NR2X_ROMS:-data/roms}"/. "$FOLDER/nodalred2x/roms/"
  [ ! -d "${NR2X_BANKS:-data/banks}" ] || cp -r "${NR2X_BANKS:-data/banks}"/. "$FOLDER/nodalred2x/banks/"
  [ ! -f data/sounds.dat ] || cp data/sounds.dat "$FOLDER/nodalred2x/"
else
  python3 tools/stage_sdk.py "$BINARY"
fi

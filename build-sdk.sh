#!/usr/bin/env bash
# Build NodalRed2x 2 (the native front end src/NodalRed2xPlugin.cpp around the engine) into build/sdk/"sd88me - VST - NodalRed2x"/ (arm64 only, Gen2:
# the DSP emulator's JIT has no 32-bit ARM backend, and its interpreter cannot run a microQ in real time). The engine archive comes from
# ./build.sh engine aarch64 (Docker, gcc); the front end is compiled in the same image against the plugin framework headers. The 1.x
# wrapper build is still ./build.sh.
#   ./build-sdk.sh            gen params, engine archive, plugin .so, folder (plugin.json, version.xml, Plugin Skins, nodalred2x/roms, nodalred2x/banks)
#   ./build-sdk.sh test       tests/run.sh (ASan/UBSan, your ROM) + the builder's host_sim on a native build
#   ./build-sdk.sh beta       the same as "NodalRed2x 2 Beta" (uid VavB): installs next to the release; carries your ROM, sound sets and name cache
# MPC_SDK: the plugin builder checkout. MPC_VST: mpc-vst-plugins (wrapper/engine.h). NR2X_ROMS / NR2X_BANKS: default ./data/roms, ./data/banks.
set -euo pipefail
cd "$(dirname "$0")"
SDK="${MPC_SDK:-$HOME/mpc-plugin-builder-sdk}"
MV="${MPC_VST:-$HOME/mpc-vst-plugins}"
[ -f "$SDK/framework/mpc_plugin.h" ] || { echo "need the plugin builder (MPC_SDK, now $SDK)" >&2; exit 1; }
[ -f "$MV/wrapper/engine.h" ] || { echo "need mpc-vst-plugins (MPC_VST, now $MV)" >&2; exit 1; }
IMAGE=xenia-a64-builder          # the 1.x build's image (scripts/Dockerfile): Debian bookworm, glibc 2.36
NAME="NodalRed2x"; UID_="'N','o','d','R'"; UIDS=NodR; SLUG=nodalred2x
if [ "${1:-}" = beta ]; then NAME="NodalRed2x 2 Beta"; UID_="'N','o','d','B'"; UIDS=NodB; SLUG=nodalred2x2beta; fi
FOLDER="build/sdk/sd88me - VST - $NAME"
python3 tools/gen_sdk_params.py

libs() { local B="$1" l; for l in libnodalred2x_dsp.a n2xLib/libn2xLib.a hardwareLib/libhardwareLib.a mc68k/lib68kEmu.a synthLib/libsynthLib.a \
  baseLib/libbaseLib.a libresample/libresample.a dsp56kEmu/libdsp56kEmu.a dsp56kBase/libdsp56kBase.a asmjit/libasmjit.a vtuneSdk/libvtuneSdk.a; do printf '%s ' "$B/$l"; done; }

if [ "${1:-}" = test ]; then
  tests/run.sh
  # host_sim (needs glibc >= 2.38): a plain native build, a scratch plugin folder with your ROM
  mkdir -p build/sdk-native
  g++ -std=c++17 -O2 -g -fPIC -shared -fvisibility=hidden -I"$SDK/framework" -I"$MV/wrapper" -Isrc -o build/sdk-native/nodalred2x.so src/NodalRed2xPlugin.cpp \
    -Wl,--start-group $(libs build/x86) -Wl,--end-group -lpthread -ldl -lm
  scratch="$(mktemp -d)"; trap 'rm -rf "$scratch"' EXIT
  mkdir -p "$scratch/nodalred2x"; cp -r "${NR2X_ROMS:-data/roms}" "$scratch/nodalred2x/roms"; cp plugin.json "$scratch/"
  [ -f data/sounds.dat ] && cp data/sounds.dat "$scratch/nodalred2x/"
  HS="$SDK/.sdk-tools/host_sim"
  if [ ! -x "$HS" ]; then   # built on first use, as the SDK's build.py does
    mkdir -p "$SDK/.sdk-tools"
    g++ -std=c++17 -O2 -I"$SDK/framework" -I"$SDK/tools/host-sim" -o "$HS" "$SDK/tools/host-sim/host_sim.cpp" -ldl -lpthread -lm
  fi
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
rm -rf "$FOLDER"; mkdir -p "$FOLDER/VST" "$FOLDER/Plugin Skins" "$FOLDER/nodalred2x/roms" "$FOLDER/nodalred2x/banks"
docker image inspect $IMAGE >/dev/null 2>&1 || docker build -q -t $IMAGE -f scripts/Dockerfile scripts
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD":/b -v "$SDK":/sdk:ro -v "$MV":/mv:ro -w /b $IMAGE aarch64-linux-gnu-g++ \
  -std=c++17 -O2 -fPIC -shared -fvisibility=hidden -fvisibility-inlines-hidden -fno-gnu-unique -ffunction-sections -fdata-sections \
  -Wall -Wextra -Wno-format-truncation -mcpu=cortex-a76 -I/sdk/framework -I/mv/wrapper -Isrc \
  -DNR2X_NAME="\"$NAME\"" -DNR2X_UID="$UID_" \
  -o "$FOLDER/VST/$SLUG-arm64.so" src/NodalRed2xPlugin.cpp vst/build/engine/libnodalred2x_all.a \
  -Wl,--gc-sections -Wl,--version-script=/sdk/tools/exports.map -Wl,--exclude-libs,ALL -static-libstdc++ -static-libgcc -ldl -lpthread -lm
# the Live III has glibc 2.39; the image's is 2.36: check the newest symbol the .so needs, and that it exports only the entry point
newest=$(readelf -V "$FOLDER/VST/$SLUG-arm64.so" | grep -o 'GLIBC_[0-9.]*' | sort -t. -k1,1 -k2,2n -V | tail -1)
echo "newest glibc symbol: $newest"
exports=$(readelf --dyn-syms -W "$FOLDER/VST/$SLUG-arm64.so" | awk '$5=="GLOBAL" && $7!="UND" {print $8}' | sort | tr '\n' ' ')
echo "exports: $exports"
python3 - "$NAME" "$SLUG" "$UIDS" "$FOLDER" <<'PY'
import json, sys
name, slug, uid, folder = sys.argv[1:]
m = json.load(open("plugin.json"))
m.update(name=name, uid=uid, file64="VST/%s-arm64.so" % slug)
json.dump(m, open(folder + "/plugin.json", "w"), indent=2)
open(folder + "/version.xml", "w").write('<?xml version="1.0" encoding="utf-8"?>\n<plugincontent version="1.0">\n    <version>%s.0</version>\n    <uiversion>0.1.0.0</uiversion>\n</plugincontent>\n' % m["version"])
PY
cp release/nodalred2x/roms/PUT_NORDLEAD2X_ROM_HERE.txt "$FOLDER/nodalred2x/roms/"; cp release/nodalred2x/banks/PUT_SOUND_SETS_HERE.txt "$FOLDER/nodalred2x/banks/"; cp LICENSE CREDITS.md "$FOLDER/"
# a beta for the device gets your ROM, sound sets and the name cache inside its folder (mpc_remote.py update replaces the whole folder); never a release
if [ "${1:-}" = beta ]; then
  [ -d "${NR2X_ROMS:-data/roms}" ] && cp "${NR2X_ROMS:-data/roms}"/* "$FOLDER/nodalred2x/roms/"
  [ -d "${NR2X_BANKS:-data/banks}" ] && cp -r "${NR2X_BANKS:-data/banks}"/. "$FOLDER/nodalred2x/banks/"
  [ -f data/sounds.dat ] && cp data/sounds.dat "$FOLDER/nodalred2x/"
fi
# the native skin from tools/make_tui.py (skins/). Until it exists: the released 0.1.0 skin from the 1.x build (vst/build/skin, ./build.sh),
# which binds the same parameter indices (its popups bind the old flags, now inert). The builder's gen_ui cannot page 583 parameters.
if [ -f tools/make_tui.py ]; then python3 tools/make_tui.py; fi
if [ -d skins ]; then cp -r skins/. "$FOLDER/Plugin Skins/"
elif [ -d "vst/build/skin/sd88me - VST - NodalRed2x/Plugin Skins" ]; then
  echo "note: no skins/ yet, using the 1.x skin"; cp -r "vst/build/skin/sd88me - VST - NodalRed2x/Plugin Skins/." "$FOLDER/Plugin Skins/"
else echo "no skin: run tools/make_tui.py or ./build.sh once" >&2; exit 1
fi
# Sounds mode tile + Track Edit icon (MPC Plugin SDK 1.2, docs/plugin-images.md): browser_images/ -> Plugin Skins/browser_images/
if [ -d browser_images ]; then mkdir -p "$FOLDER/Plugin Skins/browser_images"; cp browser_images/*.png "$FOLDER/Plugin Skins/browser_images/"; fi
python3 "$SDK/tools/validate.py" "$FOLDER" || true
echo "built: $FOLDER"

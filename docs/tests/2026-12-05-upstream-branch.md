# Upstream branch verification

The checked source is commit `16cae99`, based on upstream `5889c12`. The branch uses the vendored MPC Plugin SDK 1.1, the `mpc-vst-plugins` wrapper at `ae79864`, and the default 4,096-frame DSP audio queue. This run records fresh checks separately from the [historical MPC application results](2026-12-05-nodalred2x-bounce-and-playback.md).

| Case | Environment | Status | Observation |
| --- | --- | --- | --- |
| BLD-01 | Windows, manifest and generator | Pass | ARM64 manifest uses VST ID `NodR`. All 207 existing keys retain their indices. INIT and Pad Favourites occupy 207 and 208. The regenerated header matches the source. |
| BLD-02 | Windows, ARM64 cross-build | Pass | Rebuilt the Release engine with CMake, Ninja, and Zig 0.17.1 for `aarch64-linux-gnu.2.36` and Cortex-A76. The module requires at most GLIBC 2.34 and exports only `VSTPluginMain`. The ARM64 host harness also compiled. |
| BLD-03 | Extracted SDK and OpenMPC archives | Pass | SDK 1.1 strict validation reported zero errors and warnings. The OpenMPC archive passed the portable catalog check. Both contain the same ARM64 module and preserve the `0x4e6f6452` VST ID. The archives contain no ROM, banks, favourites file, private project, or rendered audio. |
| AUD-03 / AUD-04 | Windows, MinGW VST2 harness with a stub engine | Pass | Two instances at 48 kHz exercised paced and accelerated callbacks, explicit offline mode, a preroll gap, a 73-frame MIDI offset converted to 44.1 kHz engine time, cancellation, and live recovery. |
| PERF-01 | Windows, synthetic trace | Pass | The two playing callbacks totalled three ring underruns. Idle callbacks were excluded. The offline window recorded four, separately. |
| UI-01 | Windows, generated skins | Pass | Default, reference, 33-frame, and rotating-pointer layouts generated nine tab maps with identical Q-Link JSON. All four passed strict SDK validation. The default and reference variants contained 1,713,050 and 1,832,372 bytes of PNG assets, respectively. These are stored file sizes. |
| AUD-03 / AUD-04 / STA-03 | ROM-backed native suite | Blocked | The Windows worktree has no private ROM and legacy project chunk for `tests/run.sh`. The earlier ARM64 qualification used a genuine 0.1.0 state. |
| AUD-05 | MPC One Gen 2 application, rebuilt module | Blocked | The shared MPC was reserved for another qualification run. The previously tested Release module has a different hash, so the earlier physical result applies to that artifact. |

The five build, test and packaging shell scripts passed `bash -n`. The revision preserves the fork's code and runtime asset changes, and each individual commit passed `git diff --check`.

## ARM64 artifacts

The compiler emitted warnings in vendored Gearmulator code, including signed left shifts. The strict SDK validation completed with zero warnings. The ARM64 test executable was built and its ROM-backed run remains pending.

| Artifact | SHA-256 |
| --- | --- |
| `nodalred2x-arm64.so` | `eb4c87690f98e6f9994dfb377df4ebea785d69daa1cad257bd6c300736079f96` |
| `NodalRed2x-0.3.0-mpc-sdk.zip` | `feb4d4b18b2e0849e9fc9ae69dd26b217e07883315e392b1c8b4ae7e7adc967b` |
| `NodalRed2x-0.3.0-mpc-aarch64.zip` | `29201a801fd9d43fd37f0e6b93d2856a403d0bf335f421d0c9aaeb6fe72ae9c9` |

## Reproduce the host checks without a ROM

From the repository root, set `MPC_VST` to an `mpc-vst-plugins` checkout containing `wrapper/engine.h`. Run with assertions enabled.

```bash
mkdir -p build/host-smoke
g++ -std=c++17 -O2 -pthread -DNR2X_TEST \
    -Isrc -Ivendor/mpc-plugin-builder-sdk/framework -I"$MPC_VST/wrapper" \
    src/NodalRed2xPlugin.cpp tests/bounce_front_test.cpp \
    -o build/host-smoke/bounce-front
build/host-smoke/bounce-front

g++ -std=c++17 -O2 -Isrc tests/bounce_trace_test.cpp \
    -o build/host-smoke/bounce-trace
build/host-smoke/bounce-trace 2>&1 | grep ' window '
```

The trace prints two windows. Expect `offline=0` with `callbacks=2 frames=256 drops=3`, then `offline=1` with `callbacks=1 frames=128 drops=4`.

# NodalRed2x validation

Reports identify the build and execution environment for each result. The December 5 hardware reports use MPC One Gen 2 with MPC OS 3.10.1.12. The earlier 0.2.0 Live III entry remains in [tested.json](../../tested.json).

| Report | Coverage |
| --- | --- |
| [Native skin](2026-12-02-skin.md) | Generated artwork size, SDK asset validation and Q-Link map comparison. Hardware parity for the alternate knob artwork remains open. |
| [Preset compatibility](2026-12-04-preset-compatibility.md) | INIT, nested banks, MIDI bank selection and favourite slots. |
| [Pad Favourites](2026-12-04-pad-favourites.md) | Pad setup, compatibility and test cases. The qualification report covers the physical pads. |
| [Gearmulator performance](../GEARMULATOR_PERF.md) | Engine and queue comparisons, Linux builds and the original worker-placement test plan. |
| [ARM64 CPU and RAM follow-up](2026-12-05-arm64-performance.md) | Archived ARM64 harness measurements. |
| [0.3.0 qualification](2026-12-05-release-0.3.0.md) | Package and upgrade checks, legacy state, Q-Link, automation, one-instance bounce and RAM comparison. |
| [0.3.0 follow-up](2026-12-05-release-0.3.0-followup.md) | Native Favorites refusal, two-instance harness comparison and the interrupted Arranger renders before the fix. |
| [Two-instance bounce retest](2026-12-05-nodalred2x-bounce-and-playback.md) | Corrected Arranger bounce, playback after project reopen, and the host WAV header finding. |
| [Upstream branch verification](2026-12-05-upstream-branch.md) | Fresh Windows host checks, regenerated skins, ARM64 rebuild, archive validation and checks still pending on the rebuilt module. |

Historical build revisions refer to the source used at the time. The upstream review branch groups the same plugin changes into new commits. The artifact hashes identify the binaries actually used in each test.

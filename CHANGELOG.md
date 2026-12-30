# Changelog

## 0.3.1

- Removed Pad Favourites (recalling favourites from the pads). The PRESET menu and +FAV are unchanged.

## 0.3.0

### Compatibility

- Build the ARM64 plugin and its packages with MPC Plugin SDK 1.1. Preserve all 207 existing parameter indices and append INIT and Pad Favourites. [Validation reports](docs/tests/README.md)

### Presets

- Recall the plugin's favourites from physical pads with the optional Pad Favourites control on BANKS. [Setup and compatibility checks](docs/tests/2026-12-04-pad-favourites.md)

- Add direct INIT access and scan bank subfolders after the existing root banks. Rename identical favourites in their original slots, keep later slots stable after deletion, and make RELOAD and MIDI bank selection follow the same behaviour as the other MPC ports. [Preset compatibility checks](docs/tests/2026-12-04-preset-compatibility.md)

### Features

- Provide artwork comparison options in the native skin generator and SDK staging, including the original reference artwork, a 33-frame strip and a rotating pointer. [Skin validation](docs/tests/2026-12-02-skin.md)

### Fixes

- Release Linux DSP memory reservations on partial initialization and teardown, and map scratch aliases without locking them in RAM.
- Supply audio on demand for accelerated Arranger bounces and preserve MIDI event positions across host sample rates. [Bounce and playback verification](docs/tests/2026-12-05-nodalred2x-bounce-and-playback.md)
- Route MPC editor control changes directly to synth part A, independently of incoming MIDI channel routing. [Engine test scope](docs/GEARMULATOR_PERF.md#coverage-of-the-current-changes)
- Keep the CPU display non-negative when an emulator worker exits. Calculate utilization from the device's actual clock tick rate. [ARM64 follow-up](docs/tests/2026-12-05-arm64-performance.md)

### Optimizations

- Update the emulation engine to Gearmulator 2.2.28 and reduce the default DSP audio queue from 32,768 to 4,096 frames. [Engine and memory checks](docs/GEARMULATOR_PERF.md)

- Let the host's inherited worker mask schedule the DSP and MC68331 threads by default. Set `NR_SPREAD=1` to opt back into fixed placement. [Engine test scope](docs/GEARMULATOR_PERF.md#coverage-of-the-current-changes)
- Reuse favourite-keyboard assets and crop panel artwork around native fills while retaining the original 101-frame knobs by default. [Skin validation](docs/tests/2026-12-02-skin.md)

### Known issues

- On the tested MPC One Gen 2 firmware, the native Sounds / Favorites grid refused to save this external instrument. The plugin's own PRESET menu and Pad Favourites were exercised separately. [Host workflow and trace](docs/tests/2026-12-05-release-0.3.0-followup.md#sounds--favorites-on-a-new-project)
- Bounced files from the tested firmware can declare a short RIFF size. The complete PCM was present in the captured WAVs and the bounced clip played after reopening the project. [RIFF investigation](docs/tests/2026-12-05-nodalred2x-bounce-and-playback.md#riff-header-investigation)

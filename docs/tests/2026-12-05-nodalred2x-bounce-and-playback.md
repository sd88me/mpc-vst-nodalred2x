# NodalRed2x two-instance bounce and playback

The [0.3.0 follow-up](2026-12-05-release-0.3.0-followup.md#playback-and-arranger-bounce-in-the-mpc-application) reproduced interrupted held notes in a two-instance Arranger bounce on MPC One Gen 2, firmware 3.10.1.12. Both 4,096- and 32,768-frame DSP queues underrun during the take. The separate on-device test host completed the same class of two-instance playback with zero underruns. The application journal was sampled across changes in transport state and does not provide a playback-only count.

The candidate services offline render requests on demand, with MIDI and transport scheduled in 44.1 kHz engine frames after accounting for the host resampler. It uses the explicit VST offline level when available. With an unknown level, it observes the MPC stop, resize and start sequence and confirms acceleration from the callback cadence. It preserves the confirmed mode across preroll, bounds each wait and invalidates queued events when a take stops.

The SDK 1.1 candidates were built from `b8b1472` with the local bounce changes. The Release exports no diagnostic hooks.

| Artifact under `build/nodal-bounce/` | ARM64 module SHA-256 | Package SHA-256 |
|---|---|---|
| `nodalred2x-candidate-sdk.zip` (diagnostic) | `493d76d2bb3ed73b9f4a991daa21025de4617f3f7f48e1d6f70b7058eceaba49` | `4f8419ab87f18f96e3f6f442eeda79400d6d22e0d910035d0f9f3d170af4e987` |
| `nodalred2x-release-sdk.zip` | `c1183a55f791f4e984ce9d3b35e8a82cc84c858b0594f7c250b0d43ed99c5826` | `62cd6985e3343d6b831ce9a218aaced0bbb452cd18145310aafab2846cdb2a8e` |

## Verification

| Case | Environment | Status | Evidence |
|---|---|---|---|
| BLD-02 / BLD-03 | ARM64 cross-build and SDK 1.1 validation | Pass | A Release package and a diagnostic package are staged under `build/nodal-bounce/`. Each uses the 0.3.0 package skin and manifest. |
| AUD-03 / AUD-04 | Windows VST2 harness with a stub engine | Pass | Two independent instances selected explicit and accelerated rendering, retained the mode across a preroll gap, converted a 73-frame MIDI offset at 48 kHz and resumed live output. The cadence test also passed a paced graph rebuild and cancellation. |
| PERF-01 | Windows synthetic diagnostic trace | Pass | Two playing callbacks totalled three ring underruns. Stopped callbacks with ten and seventeen underruns were excluded. The offline window had its own four-underrun count. |
| AUD-03 / AUD-04 | ARM64 VST2 harness with ROM | Not run | The harness compiled with two-instance renders, MIDI offsets, interrupted takes and live recovery at 44.1 and 48 kHz. The hardware session exercised the two requested application cases. |
| PERF-01 | MPC application, ticket 92 | Pass | A four-bar transport-only take recorded zero underruns on both instances, with 2,756 callbacks and 352,768 frames per instance. The playhead and meters were active during capture. |
| AUD-04 | MPC application, diagnostic build, ticket 92 | Pass | Two Arranger takes, each with two NodalRed2x instances, switched to offline rendering at VST process level 0. Both instances reported zero missing frames and zero late or lost MIDI events in both takes. All four held groups are present in each stereo WAV. |
| AUD-05 | MPC application, Release build, ticket 93 | Pass | A four-bar bounce with two NodalRed2x instances produced a separate stereo audio track. The project reopened with the source muted and the bounce track soloed. The isolated clip showed signal on both meters in bar 2. |

## Physical measurements

The MPC One Gen 2 ran firmware 3.10.1.12. Playback-only windows covered about eight seconds at 44.1 kHz. The diagnostic journal also recorded ring underruns while transport was stopped before the test. The windows used for playback exclude that idle interval.

| Diagnostic bounce | Audio frames at 44.1 kHz | Attacks after the nominal chord positions (ms) | Longest quiet span inside a held group |
|---|---:|---|---:|
| 1 | 352,800 stereo | 33.016, 27.800, 27.279, 27.619 | 0 ms |
| 2 | 352,800 stereo | 30.000, 27.914, 28.367, 27.755 | 0.023 ms |

The attack threshold was −50 dBFS. The largest between-take attack difference was 3.016 ms and the largest held RMS difference was 0.003 dB. The complete PCM data chunk contains 352,800 frames in each take. The [RIFF header investigation](#riff-header-investigation) explains the shorter length seen by readers that enforce the outer RIFF boundary.

The diagnostic installation was removed after ticket 92. The original installed module's SHA-256 matched the preflight value and the MPC application was active. Captures are in the workspace hardware session `2026-12-05-nodal-bounce-player-01/candidate`.

The Release take contained 352,800 stereo PCM frames at 44.1 kHz and 24 bits, with attacks 28.639, 28.050, 30.363 and 29.048 ms after the corresponding MIDI positions. No quiet gap was detected inside the four measured held regions. The clip starts at tick zero with a source offset of zero, and warp is enabled. After reopening, the bounce track remained soloed and showed stereo signal at bar 2, beat 3. Checking the source separately confirmed that its sequence mute persisted. The WAV SHA-256 is `4f6b37da6dd5b3b39611cb56eb8cba1a31360a15f0e265a98a5874674c521983`. Captures are in `2026-12-05-nodal-bounce-player-01/release` within the workspace hardware session.

After the source track was unmuted and soloed, its NodalRed2x instance produced stereo output in bar 2. At the end of ticket 93, the test project and temporary installation were removed, the MPC application was active, and the original module SHA-256 matched the preflight value `44b54df5d5c59d278a6d6a76926ec0bf0522111509d703c41034b890a4146d25`.

## RIFF header investigation

The NodalRed2x bounce path supplies audio to the host through the SDK's `ProcessContext.outputs` buffers. The MPC application writes the bounce WAV into the project's data directory. The captured files were copied from that directory byte for byte. The Gearmulator source includes a separate WAV writer for console tools. Its output only contains `fmt ` and `data`, and its symbols are absent from the tested ARM64 Release module.

The outer RIFF size must include all chunks after the first eight bytes. In all 17 archived bounce WAVs examined, the recorded value equals `4 + sizeof(fmt chunk) + sizeof(smpl chunk) + sizeof(data chunk)`, where each chunk size includes its header and padding. It leaves out the full `atem` and `meta` chunks. The three NodalRed2x retest files declare 2,116,938 bytes where 2,117,488 are required. The missing 550 bytes are the 538-byte `atem` chunk and the 12-byte `meta` chunk. The two older NodalRed2x files have an eight-byte larger `atem` chunk and a 558-byte discrepancy. Archived Osirus, OsTIrus and Xenia bounces show the same accounting error. The evidence points to the host's WAV header calculation.

The Python `wave` reader returned only 352,708 complete frames and two extra bytes from the original Release bounce. Setting bytes 4–7 in memory to the physical length minus eight recovered all 352,800 frames. The same check decoded every archived file's full `data` chunk byte for byte while preserving every original capture. The investigation used saved artifacts and local code inspection.

## Hardware checks

Use the shared One Gen 2 queue and a copy of the four-bar two-instance held-chord fixture used in the prior follow-up. Record the firmware, loaded module hash and project hash. The existing project fixture is `build/qa-030/000 Nodal Followup AB.xpj`, SHA-256 `2d15a79e738453fb5106ecadb77ce73639cb0c12e6b7c89dc1042badc1501161`.

1. Load the diagnostic package. Let both instruments become ready. Start the transport and capture continuous playback before invoking Bounce to Audio Track. Stop and capture each instance's `NR2X host … window` record with `offline=0`. Keep the playback journal separate from the bounce journal. Report callbacks, frames, duration and new underruns per instance. If the host suspends callbacks on Stop, close the project to flush the final window.
2. With the same instrument state, capture the lifecycle, process level and callback deltas at the start of the two-instance Arranger bounce. Check that the observed mode agrees with the trace. Save the rendered WAV and check the four held portions for missing audio. Repeat the take and compare attack timing and sustained level.
3. Use the exact Release module for final acceptance. Verify clip position, source offset, frame count and audio in the two-instance project. Save, close and reopen the project copy. Play the isolated audio track with its instrument source muted. Resume live instrument playback and verify that a fresh note is audible.

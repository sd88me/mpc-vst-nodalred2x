# Gearmulator 2.2.28 performance validation

## Comparisons

The ARM64 Release comparison used SDK 1.1. The engine comparison used Gearmulator 2.2.20 at `04f49fd` and 2.2.28 at `22c5429`, both with 4,096-frame queues. The queue comparison held the Linux fixes and skin constant on 2.2.28, using 32,768, 4,096 and 2,048 frames. The 4,096-frame default is the reference for the 2,048-frame candidate. The original affinity experiment used the same 4,096-frame binary with and without `NR_NOSPREAD=1` to test contention from fixed placement of the DSPs and MC68331 on the same three fast cores.

## Local checks

The Windows x64 probe instantiated two simulated DSPs per instrument, transferred 100,000 frames per exercised queue and repeated creation and destruction of two instances four times. The table shows the last cycle.

| Frames per queue | Baseline private memory | One instance | Two instances | After removal | Peak working set |
| --- | ---: | ---: | ---: | ---: | ---: |
| 32,768 | 892 KiB | 83,508 KiB | 166,116 KiB | 896 KiB | 169,224 KiB |
| 4,096 | 848 KiB | 11,192 KiB | 21,536 KiB | 852 KiB | 24,940 KiB |
| 2,048 | 892 KiB | 6,076 KiB | 11,252 KiB | 896 KiB | 14,760 KiB |

The marginal cost of the second instance dropped by 70.57 MiB from 32,768 to 4,096 frames and by another 5.05 MiB at 2,048 frames. All three queue sizes passed ordering and teardown checks. The Windows RingBuffer, semaphore and SharedAudioReducer tests also passed. The memory figures are for the queue probe.

The Gearmulator 2.2.28 SPSC semaphore wakes a waiting consumer once the whole block is available. The reference signalled each missing credit. The Windows microbenchmark observed all 64 credits before return for each of the 4,000 blocks across four passes per version. CPU time varied across runs, so the benchmark did not establish a CPU gain. The local log is `build/gearmulator-perf/semaphore-ab.log`.

The `test/bench.cpp` bench reports the frame count and hashes the floating-point stereo output. All three capacities built with this bench. Three equal-duration offline renders per capacity with a ROM fixture remain to be compared.

All four ARM64 Release packages passed strict SDK 1.1 validation. The local `run-device.py verify-local` mode checks ELF modules and packages and records hashes in `build/gearmulator-perf/artifacts.sha256`. The two engine builds used modules `0eacc77533076860a2e6c30d8474fc31ad3b7b21113127ae7173a9a44f877dda` (2.2.20) and `8baea13d08d93ecc385a8a670cecbf10f7f7629d48a9c079b2f6135d59d6e25e` (2.2.28, 4,096 frames). The other 2.2.28 modules were `0bf503391eb3e1f85cc1cd284728370d8a4f55dc37e3987602429087edaddc2a` (2,048 frames) and `1e4b74847374d236904c5edc7db9fb7d1c7d6e6a0a28771450b959fda51aec2f` (32,768 frames).

## Coverage of the current changes

The archived packages predate the current editor routing and default-affinity changes. The device identified for the next run is an ARM64 MPC One Gen 2, kernel `6.18.44-imb-2026-08-10-rt6`, system build `20261106132031`. Record the MPC application version, background load, temperature and clock frequencies. Use the same ROM, banks, project and skin throughout.

| Case | Status on current candidate | Procedure |
| --- | --- | --- |
| AUD-01 / PAR-02 | Not run | Send notes on several channels, edit a control from the MPC and verify the resulting sound and value on part A. Check the same note before and after a pause and a switch to 48 kHz. |
| PERF-01 / PERF-02 | Not run | Alternate builds in the Release harness at 44.1 kHz and 128 frames with a 2 s warmup. Compare the inherited mask and `NR_SPREAD=1` at one and two instances, while idle, holding a chord and changing presets. Repeat under load for 30 s. Record CPU per core and worker group, render p99 and max against the 2.90 ms deadline, dropouts, onset and RMS. |
| LIF-01 / LIF-02 / CNT-01 | Not run | Record load peak, RSS, PSS, locked pages, hugetlb, threads, descriptors and mappings with one and two audible instances and at removal and 60 s later. Verify surviving playback and cleanup after a missing-ROM load. Repeat on the MPC with the skin closed and open and record graphics cache separately. |
| AUD-03 / AUD-04 | Not run | Compare the three offline audio hashes at 48 kHz for each ring size. If hashes differ, compare repeatability within the build, then compare waveforms and onsets. |
| AUD-05 | Not run | Bounce to a separate Arranger audio track. Verify placement, notes, stereo level, duration and tail, then save, reopen and play back with the source muted. |
| State and compatibility | Not run | Reload a saved state and a representative older project when available. Check the preset, edits, sound, Q-Links and playback after removing the other instance. |

The local bench records logs for the `setup`, `cpu`, `affinity`, `regression`, `memory` and `ring` phases.

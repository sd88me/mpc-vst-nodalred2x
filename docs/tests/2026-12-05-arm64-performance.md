# NodalRed2x CPU and RAM follow-up

Shared queue ticket 28 compared the archived RAM candidate, ARM64 SHA-256 `9a909cf5c0da78fed57a6640e84551786bf1b6d3a113ba38e1d7b694d4e594bc`, with the SDK reference `77e251a01d395c8fef0c180ad841e34b7371f10f110ef97ad8561c07ebc3f70a`. The MPC One Gen 2 ran firmware 3.10.1.12. The two modules used the same Nord Lead 2x ROM, 44.1 kHz, 128 frames and a two-second warm-up.

| Workload | Reference CPU | RAM candidate CPU | New dropouts, reference / candidate |
| --- | ---: | ---: | ---: |
| One instance holding notes, 8 s | 143.73% | 146.50% | 0 / 0 |
| Two instances holding notes, 15 s | 268.27% | 269.60% | 245 / 96 |
| Two instances changing presets, 12 s | 270.08% | 268.74% | 42 / 260 |

CPU is measured as a percentage of one core. The reference reported a segmentation fault while exiting after the two-instance takes. The candidate closed successfully. Both modules emitted audio. No measured callback ran beyond the 2.90 ms block deadline on either module, but the oversubscribed two-instance workloads failed the zero-dropout criterion. The archived RAM candidate differs from the later Pad Favourites package.

## Memory and CPU display

Ticket 30 loaded and removed one and two instances twice per module in the same standalone host. The last sample was taken 60 seconds after closing both instances.

| Metric | SDK reference | Archived RAM candidate |
| --- | ---: | ---: |
| PSS with one instance, both cycles | 109,347–114,247 KiB | 29,055–33,899 KiB |
| PSS with two instances, both cycles | 215,339–218,319 KiB | 54,723–57,615 KiB |
| PSS 60 seconds after the final unload | 139,055 KiB | 34,215 KiB |
| Locked memory after unload | 0 KiB | 0 KiB |

The candidate survived track removal and finished cleanly. The legacy reference reported a segmentation fault on process exit after producing its 60-second reading. A separate queue-capacity probe measured 165,205 KiB at two instances with 32,768-frame queues and 20,945 KiB with 4,096-frame queues. Both probe executables passed ordered transfer and repeated queue teardown. These measurements do not include the application's image cache.

The surviving candidate instance showed a negative CPU value after removing the first instance. The readout sums cumulative ticks of emulator threads, so the sum can decrease when a thread exits. The source now samples an initial baseline after boot, clamps a negative tick delta to zero, and converts ticks using POSIX `_SC_CLK_TCK`. The updated translation unit compiled as AArch64. The hardware measurements above predate the readout fix.

## Current Pad Favourites package

Ticket 34 loaded module `ece7c97cfc2e89926617c6e2663737bf8c6606147b8a18c360620da2adbfaf0e` and alternated the default affinity with `NR_SPREAD=1`. Each take changed presets over 15 seconds with two instances.

| Placement | CPU, median | New dropouts by take | Worst callback p99 / maximum |
| --- | ---: | ---: | ---: |
| Default inherited affinity | 248.41% | 0 and 0 | 26.84 / 88.67 µs |
| Fixed placement, `NR_SPREAD=1` | 267.40% | 287 and 159 | 17.21 / 140.00 µs |

All four takes delivered stereo audio and met the measured callback deadline. The default saved 7.1% CPU time relative to the optional fixed policy on this workload. The queue's drop count includes the fixed-placement attempts.

In the same ticket, two cycles with the current module showed 55,443 and 58,819 KiB PSS with two instances. Sixty seconds after the final unload, the process retained 25,087 KiB PSS with zero locked memory, one thread and three descriptors. All playback checks in these cycles were audible and recorded zero dropouts.

## CPU display regression

The corrected ARM64 module (`7f03d1eceafb4caf812a3f24fedfba74e66e5e5082e2350ba05dce8c53e05630`) passed strict package validation with zero errors and warnings. Its QA ZIP SHA-256 is `c0351ba2ea02552dfe469f40fca024a61fcee4ea9b575b483eac3416b004aae5`. Shared queue ticket 36 loaded it on the same One Gen 2. At two instances, the 30-second preset sweep recorded zero dropouts and zero late callbacks, with 249.74% CPU and render p99 / maximum of 24.21 / 78.46 µs. In two further load-and-removal cycles the surviving instance played audio without dropouts while its CPU readout returned to zero on the sample spanning removal. The application PID remained unchanged and the temporary test directory was removed.

Ticket 39 verified the same module in the MPC application on firmware 3.10.1.12. The module was checked against the process mappings and its SHA-256 was confirmed on the device. The plugin panel opened with Cutoff at 100. A touchscreen edit set Cutoff to 34 and the value survived saving, closing and reopening a copy of the test project. The transport advanced to bar 2 with signal on the meters. Cases UI-02 and STA-01 passed. The original module and source project passed their checksum checks after restoration. Evidence is in the shared hardware session `2026-12-05-perf-qualification-01` (`mpc/nodal-skin.png`, `mpc/nodal-edited.png`, `mpc/nodal-reopened.png`, `mpc/nodal-transport.png`, `nodal-loaded.log` and `nodal-restore.log`).

# Roadmap

Planned work, newest release first. Delete an item when it ships.

## Next release

- **Engine memory.** The MPC build now uses 4,096 frames per DSP audio queue (previously 32,768). The four queues across the two DSPs
  have 70.44 MiB less frame storage per instance. The Linux engine releases the entire DSP address range on teardown and leaves scratch views unlocked.
  The [0.3.0 qualification](tests/2026-12-05-release-0.3.0.md) covers the cold application A/B with one and two instances, the ARM64 harness, project reload and Arranger bounce.
  The [follow-up](tests/2026-12-05-release-0.3.0-followup.md) found zero dropouts in the controlled two-instance harness and interrupted Arranger bounces in the MPC application at both capacities.
  The [two-instance MPC retest](tests/2026-12-05-nodalred2x-bounce-and-playback.md#physical-measurements) confirmed
  zero underruns in the measured playback window and a clean Release Arranger bounce that plays after reopening with the source muted.
  Use `-DNR2X_DSP_AUDIO_RING_FRAMES=32768` to isolate the queue change from the Linux mapping fix.

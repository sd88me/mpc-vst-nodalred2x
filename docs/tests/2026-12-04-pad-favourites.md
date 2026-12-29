# Pad Favourites

## Operation

In the MPC plugin track, stop the transport. In Pad Perform, select Chromatic and set the lowest row so pad 1 shows C0 and pad 2 shows C#0. Select bank A or use the octave controls to reach those notes. On the plugin's BANKS page, select a range under PAD FAVOURITES. The sixteen pads select the sixteen favourite slots in that range. Empty slots leave the current sound in place. Select OFF to play those notes again. The control opens on OFF when a project is loaded. It shares the same slots as the track's PRESET selector.

The control appends a non-automatable parameter. The VST identity, previous parameter indices, favourite files and existing project state reader retain their formats.

## Verification

- **PAR-02 · Pass, isolated MIDI routing test on Windows.** All 64 slots, channel handling, note-on and note-off pairs, empty request state, normal notes, and playback bypass were checked for this implementation.
- **BLD-01 · Pass, ARM64 QA artifact.** The SDK validator accepted the packaged binary and skin. Hardware evidence is tracked in the shared MPC One Gen 2 queue.
- **CNT-02 and UI-02 · Pass, MPC One Gen 2 firmware 3.10.1.12, queue ticket 11.** The two legacy favourites recalled through PRESET and through the touchscreen Pad Perform grid. The displayed cutoff was 27 for slot 1 and 63 for slot 2. Tapping slot 3 kept the loaded sound.
- **STA-03 · Pass for the legacy project fixture.** The reopened project showed INIT with cutoff 100 and master level 70. The fixture is a copy of `A NodalRed2x Gearmulator Test.xpj` and reopened with PAD FAVOURITES on OFF.
- **Physical pads · Partial, queue tickets 18 and 22.** Physical pad 1 recalled `1 PULSE BASS` with cutoff 27. Ticket 22 confirmed both slots on the touchscreen and closed with the second physical press still pending. The original installation and project hashes were verified after restoration.
- **STA-04 · Outside this run.** Saving a new project and checking playback, automation and Q-Links were outside this run.

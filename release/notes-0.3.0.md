# NodalRed2x 0.3.0

## What's new

- Recall your favourites with MPC pads. Stop the transport, select Chromatic in Pad Perform with pad 1 at C0, and choose a Pad Favourites range on BANKS.
- Load INIT directly from MAIN. Sound sets in subfolders appear after the root banks. Renaming a favourite keeps its slot, and deleting it leaves the later slots in place.
- The updated Gearmulator engine uses less DSP queue memory. The default worker placement follows the host's scheduling policy.

- Arranger Bounce to Audio Track supplies audio on demand and preserves MIDI timing during accelerated rendering. See the [validation reports](../docs/tests/README.md) for the tested builds and known issues.

## Install or upgrade

- **VST2 Plugins** uses `NodalRed2x-0.3.0-mpc-sdk.zip` and requires MPC OS 3.10.1 or later with External Plugin Support enabled.
- **OpenMPC** uses `NodalRed2x-0.3.0-mpc-aarch64.zip`. Follow the included installation instructions or use Plugin Manager when the release is available there.

Use one installation path. Both packages require a 64-bit MPC and your own Nord Lead 2x ROM. See the [installation and backup instructions](../README.md#install).

Back up `favourites.dat` before upgrading from 0.2.0. The first favourite edit in 0.3.0 upgrades that file. Restore the backup if you later reinstall 0.2.0.

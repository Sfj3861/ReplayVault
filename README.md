# ReplayVault 0.4.0

ReplayVault is a Geode mod prototype for saving the latest normal-mode attempt as GDR2, importing a GDR2 file, and protecting a replay per level.

## Included

- A ReplayVault button in the pause layer.
- Native Geode file picker filtered to `*.gdr2`.
- Import validation against the currently open level ID.
- Pause-menu actions to inspect replay metadata, view a read-only input event preview, toggle overwrite lock, toggle permanent retention, toggle the victory-screen button, and delete the saved replay.
- A victory-screen button appears only when a replay exists and the per-level option has been enabled.
- The recorder skips Practice Mode entirely.

## Important playback limitation

The GDR2 file stores input events and timing, not the player's world coordinates or a recording of the rendered level. Therefore this version's preview is a read-only visualization of the input-event timeline. It does **not** recreate the level scene or move a ghost through the level. It never injects inputs, calls `pushButton`/`releaseButton`, changes attempts, or affects progress/statistics.

A true in-level ghost requires position samples captured during recording (and a compatible extension for ReplayVault-created GDR2 files), plus a rendering layer. Third-party GDR2 files that contain only standard inputs cannot provide exact recorded player positions.

## Build status

GitHub Actions builds the Android64 target using the Geode 6.1.0 SDK selected by `mod.json`. The first workflow run must succeed before the resulting artifact can be considered a valid installable package. The code has not yet been runtime-tested on the target tablet.

## Storage

Files are stored in the mod save directory under `replays/<level-id>.gdr2`. Sidecar markers are used for `.locked`, `.permanent`, and `.victory-preview`.

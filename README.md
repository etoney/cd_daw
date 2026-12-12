# Castle Danger DAW

Castle Danger Music Company's own DAW, built so AI can see and run everything in a session. It starts
small: drop in stems, line them up, set levels and pans, play, save and export the mix.

Built on [Tracktion Engine](https://github.com/Tracktion/tracktion_engine) and [JUCE](https://juce.com),
both used under the GPLv3, so this DAW is GPLv3 too (see `LICENSE`). The Mix System plugins are separate
programs and keep their own terms.

## What it does now

- **Drop stems** anywhere in the window (WAV, AIFF, FLAC, MP3, OGG, or a whole folder): each one gets its
  own track at 0:00, named after the file. One file dropped onto a track lands there, where you dropped it.
- **Line them up**: drag a clip left or right (or up and down to another track). It snaps to 0:00, the
  playhead and the other clips' starts and ends; hold **Shift** to move it freely. The start time shows
  while you drag. With a clip selected, **left / right arrow** nudges it 1 ms (**Shift**: 10 ms),
  **Delete** removes it. Right-click a clip: start at 0:00, start at the playhead, delete.
- **Each track**: level (double-click for 0 dB), pan (double-click for centre), mute, solo, rename
  (double-click the name), right-click to delete.
- **Play / stop** (Space), back to 0:00 (Home), click the ruler or an empty lane to move the playhead.
  Zoom with the slider or Ctrl/Cmd + mouse wheel; Shift + wheel scrolls.
- **Save / open** sessions (`.cdsession`), **export the mix** to a WAV (faster than real time).
- **Audio** picks the audio interface.

## Building

```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target CastleDangerDAW DawTests
build/DawTests_artefacts/Release/DawTests shots   # the checks, plus pictures of the window in shots/
```

CMake fetches Tracktion Engine and the JUCE commit it's pinned to (`TE_COMMIT`, `JUCE_COMMIT` in
`CMakeLists.txt`). `-DJUCE_LOCAL_DIR=` and `-DTE_LOCAL_DIR=` use local checkouts instead.
GitHub Actions builds the Mac app (universal) and the Windows app on every push and runs the checks.

## Next

Plugins on tracks (the Mix System first), Overlord driving the DAW directly, then recording and editing.

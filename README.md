# CDMC Crucible

Castle Danger Music Company's self-contained stem and multi-track processing tool, built so AI can see and run everything in a
session. Drop in stems or multi-tracks, line them up, build each track's chain, and let Crucible mix toward a built-in sound or a reference song. It may
grow into a full DAW. (The Mix System is the other half: plugins for mixing inside Studio One or another DAW.)

Built on [Tracktion Engine](https://github.com/Tracktion/tracktion_engine), used under the GPLv3, and
[JUCE](https://juce.com), used under the AGPLv3. Crucible is GPLv3 (see `LICENSE`). The credits and licences for
both, and for the code they bundle, are collected into `THIRD-PARTY-NOTICES.txt` at build time
(`installer/notices/`) and ship with the app: About Crucible opens them. The Mix System plugins are separate
programs and keep their own terms.

## What it does now

- **Projects**: Crucible opens to the **Projects** screen: every project with when it changed, its track count
  and its last export. **NEW PROJECT** asks for a name, then where to keep it, and makes a folder:
  `<Name>/<Name>.crucible`, `Audio/` (stems are copied in, unless you untick that), `References/`, and
  `Bounces/` (exports and Claude's renders). The folder can be moved; it still finds everything. Saving a
  session that was never saved turns it into a project. Click the logo to get back to the Projects screen.
  Right-click a project: show the folder, or take it off the list. Older `.cdsession` files still open.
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
- **Gain staging**: before any processing, every stem gets an **input trim** (first in its chain). Claude sets
  it from the stem's measured level so each one reaches its effects at -18 dBFS with peaks under -6, and every
  compressor is hit evenly; the faders take the trims back, so the balance doesn't change.
- **Track chains**: click a track to see its chain on the right. **+ ADD EFFECT** puts on an EQ (high/low-pass,
  shelves and four mid bands), compressor, gate, saturation, reverb, delay, chorus, flanger, phaser, **dynamic EQ**,
  **ducker**, **de-esser**, **resonance suppressor**, **transient shaper** (attack and sustain), **multiband
  compressor** (lows, mids and highs each held separately), **phase** (polarity flip and a fine delay), **stereo
  width** (with the low end kept mono below a frequency), **leveler** (quiet lines up, loud ones down, toward a
  target) or **noise removal** (mains hum notched out, and the steady hiss under the playing turned down; it learns
  the noise by itself). The de-esser turns down "s" sounds only while they happen (LISTEN plays what it
  takes out); the resonance suppressor finds narrow peaks that ring out and cuts them only while they stick out. A dynamic EQ or ducker
  can listen to another track: guitars set to "make room for" the lead vocal dip their 2.5 kHz only while it
  sings; a bass set to "duck under" the kick dips its low end on each hit. Each one has an on/off, a **MIX** (so parallel
  tracks are never needed) and its settings; reorder with the arrows. The chain runs before the track's level
  and pan. There's no mixer: everything is on the tracks. Reverb and delay tails ring out past the last clip,
  in playback and in the exported mix.
- **What's on each track** (Lead Vocal, Rhythm Guitar, Kick...): a first guess from the file name, changed in
  the dropdown. It tells Claude what the track should sound like.
- **Reference lane** under the tracks: add songs you'd like the mix to sound like (never part of the mix).
- **Hold BEFORE / hold REF** (or hold B / R): while held you hear the stems as they came in (no effects, all at
  0 dB, centred) or the reference song, from the playhead, in step; let go and you're back on the live mix, which
  never stopped. The switch is instant. BEFORE is matched to the mix's loudness over the last few seconds, the
  reference to the mix's loudness so far. BEFORE is remade in the background only when clips or mutes change.
  If nothing is playing, holding plays and letting go stops.
- **The mix flow** (the bar under the header): add stems, keep the built-in sound that fits them best (or pick another, or add a
  reference song), then
  - **MIX**: one press. Crucible mutes DI tracks, lines up the close drum mics with the overheads, gain stages
    every stem, builds a starting chain for what's on each track, then works in passes (it plays the mix and each
    track through, compares them with the reference, and moves faders, EQs, compressors and pans) until the mix
    stops getting closer. It ends with the true peak at -6 dBFS. Nothing waits for approval; every change is still
    listed in CLAUDE'S CHANGES with its reason, and REPORT says what it did.
  - **Your turn**: change anything you like.
  - **REFINE**: everything you changed stays exactly as you left it (a fader, a pan, an effect's settings, an
    effect you took off), and the rest of the mix is fitted around it with the same passes.
  - **MASTER**: the mastering chain on the master (broad tone moves toward the reference, glue compression and a
    limiter) to -9 LUFS with the true peak at -1 dBFS, then the master is exported to the project's Bounces folder.
    REFINE after MASTER switches the mastering chain off while the mix is reworked; MASTER puts it back.
  It all runs inside Crucible, with or without Claude; Claude can press the same buttons (daw_stage in Overlord).
- **The master**: click MASTER FX (over the tracks) for the master's own chain, for mix-bus work like glue compression
  and mono low end. Claude ends every mix with its true peak at -6 dBFS, headroom for a mastering chain later.
- **Phase alignment**: Claude lines up tracks recorded from the same source (a close drum and the overheads, a DI and
  its amp): it finds the offset and polarity where they agree most and sets a Phase effect, so they add up instead
  of cancelling.
- **Meters** under the reference lane: loudness (3 seconds and since you pressed play), true peak now and highest
  (click it to reset), stereo correlation and the spectrum, all of what you're hearing.
- **Claude's changes**: every change Claude makes waits in the **CLAUDE'S CHANGES** tab with its reason
  ("upper mids are 2.5 dB short of the reference"). Keep it, or reject it: that takes back just that change.
- **Versions**: save the mix as a version (VERSIONS menu) and switch between versions to compare by ear.
  They're kept in the session file.
- **Save / open** projects, **export the mix** to a WAV (faster than real time; into the project's Bounces).
- **Audio** picks the audio interface.

## AI: Claude runs it

Crucible brings its own Overlord (the MCP server in `overlord/`), and its installer connects it to the Claude app,
so Claude can work in Crucible without the Mix System. Overlord reaches Crucible over Castle Danger Link (a local
connection): no menus, no waiting for bounces.
Claude can see the whole session, make, list and open projects, add stems, gain stage them, move and nudge clips, set levels, pans, mutes and solos,
build each track's chain (add, set, reorder and remove effects) and set what's on each track,
fill the chains to move the mix toward a reference song (Overlord's `daw_fill_chains`), keep versions,
play, export the mix in seconds and measure it, save and open sessions. Every change Claude makes is one
undo step (Cmd/Ctrl+Z), and you watch it happen: the CLAUDE lamp over the track list is lit while Overlord
is connected, and shows what it just did.

The commands are in `app/DawControl.h`, the link in `app/DawLink.h`, and the protocol in cd_mix_system's
`docs/link-protocol.md`. CI runs Overlord's tests and its end-to-end test (`overlord/tests/test_daw_e2e.py`)
against this build (Claude's side adds stems, lines them up, mixes, renders, undoes, saves and opens), and checks
that the installed Overlord is set up, answers as an MCP server and is in the Claude settings.

## Building

```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target Crucible DawTests
build/DawTests_artefacts/Release/DawTests shots   # the checks, plus pictures of the window in shots/
```

CMake fetches Tracktion Engine and the JUCE commit it's pinned to (`TE_COMMIT`, `JUCE_COMMIT` in
`CMakeLists.txt`). `-DJUCE_LOCAL_DIR=` and `-DTE_LOCAL_DIR=` use local checkouts instead.
GitHub Actions builds the Mac app (universal) and the Windows app on every push and runs the checks.

## Installing

Crucible has its own installer (it isn't part of the Mix System). Every passing build of `main` publishes a GitHub
release with:

- `CDMC_Crucible-v<version>-b<build>-macOS.zip`: **Install CDMC Crucible.pkg** puts the app in Applications
  (universal; the app is signed and notarized, and the installer is too once the repo has the
  `MACOS_CERT_INSTALLER_P12` secret, the same "Developer ID Installer" certificate the Mix System uses).
- `CDMC_Crucible-v<version>-b<build>-Windows.zip`: **Install CDMC Crucible.exe** installs it in Program Files with a
  Start menu shortcut (desktop shortcut optional), and makes `.crucible` projects open in Crucible.

Both installers are test-installed on GitHub's machines before they're published. The scripts are in `installer/`.
For now Claude reaches Crucible through the Overlord that comes with the Mix System; Crucible's installer will get its
own copy of Overlord later.

## Next

See `ROADMAP.md`.

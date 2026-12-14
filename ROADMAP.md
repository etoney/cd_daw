# CDMC Crucible roadmap

Crucible is a self-contained stem processing tool (it may grow into a full DAW), built so Claude can see and run everything. No mixer: everything happens on the tracks.
Updated 2026-12-13.

## Done
- Drop stems (files or folders), one track each at 0:00; drag and snap clips to line them up; nudge, level, pan, mute, solo.
- Play, save / open sessions, export the mix faster than real time.
- Claude runs it over Castle Danger Link (Overlord's `daw_*` tools): every change is one undo step, and the CLAUDE light shows what it did.
- Track chains of separate effects (EQ, compressor, gate, saturation, reverb, delay, chorus, flanger, phaser), each with a mix and on/off,
  in the panel on the right and for Claude; reverb and delay tails ring out; what's on each track (role) with a first guess from the name.
- Claude fills the chains toward a reference (starting chains by role, EQ on the tracks that carry each band, compression from the
  dynamics, pans for double guitars), every change with its reason in CLAUDE'S CHANGES to keep or reject on its own.
- Reference lane; mix versions kept in the session.
- Dynamic EQ and ducker that listen to another track (room for the vocal, bass ducking), set by Claude too.
- Hold-to-hear BEFORE (the raw stems) and REF (the reference), played in step inside the live output and loudness-matched; let go for the mix.
- De-esser and resonance suppressor, added by Claude when it fills chains.
- Gain staging: an input trim first on every track, set by Claude from each stem's level (-18 dBFS, peaks under -6), faders take it back.
- Projects: a folder per project (Audio, References, Bounces), stems copied in, a Projects screen at launch; Claude makes, lists and opens them.
- Renamed CDMC Crucible.
- Its own installer (macOS .pkg, Windows setup), test-installed on every build and published as a GitHub release; separate from the Mix System.
- Its own Overlord (overlord/): the installer sets it up and connects it to the Claude app on Mac and Windows, so Claude works in Crucible without the Mix System.
- The master: its own chain (glue compression and other mix-bus work); Claude ends every mix with its true peak at -6 dBFS, headroom for mastering.
- The mix flow, built into Crucible: MIX (every step and pass, no approvals, ends at -6 dBFS), the user's own changes, REFINE (the user's changes locked, the rest refitted), MASTER (tone, glue and a limiter to -9 LUFS, true peak -1 dBFS; the master exported). Claude presses the same buttons through Overlord.
- Transient shaper, 3-band multiband compressor, and phase alignment (polarity flip and sub-millisecond delay; Claude lines up mics on the same source).

## Next: Claude reviews the mix
MIX does the measurable work; Claude adds the judgment the rules can't. Works without Claude, better with it.
- Before MIX (Claude connected): Claude checks track types, that the reference suits the song, and what the user asked for ("guitars are the focus", "keep the vocal dry"), and fixes the setup first.
- After MIX, in your turn: Claude reads the report and the session, says what stands out (a band the reference has for a different reason, a track pushed or squashed too far), and makes the changes you agree to; REFINE keeps them like your own.
- After MASTER: Claude checks the master against the reference and says whether another REFINE is needed.
- A REVIEW button beside REPORT asks Claude for the after-MIX review from inside Crucible.

## Planned, in order

### 1. Track chains and separate effects (mostly done: still to come, other companies' plugins with the DAW's own mix knob)
- Every track has a chain of separate effects: compressor, EQ, gate, reverb, delay, flanger, phaser, chorus, saturation...
  Tracktion's built-ins to start, replaced over time by Castle Danger versions (Afterlife reverb, The Freak dynamic EQ, Cutthroat clipper...).
- Every effect has a mix knob, so parallel tracks are never needed. Other companies' plugins get the DAW's own mix knob around them.
- Add an effect to a whole track from the track.
- A dropdown on each track for what's on it: Lead Guitar, Rhythm Guitar, Lead Vocal, Kick, Snare, Bass... Claude can suggest it from the name or the sound.

### 2. Claude fills the chains to meet the reference (done, except comparing against parts of the reference, skipped for now)
- Mix Bus's comparison of the mix against the reference says what each track needs; Claude adds and sets the effects.
- Reference lane: reference songs on their own lane, hold REF (or R) to hear a reference in place of the mix, loudness-matched.
- Accept or reject Claude's changes: a history panel where each change has its reason ("Lead vocal +1.5 dB: buried in the chorus vs the reference"), kept or rejected one by one.
- Mix versions: Claude makes two or three takes (drier, wetter...); you pick by ear and can go back to any saved version.
- Comparing against parts of the reference (stem separation): skipped for now.

### 3. Effects on a highlighted section (built, in the next build)
- Cmd/Ctrl-drag over part of a track to highlight it, right-click, pick an effect (reverb, delay, flanger, phaser, a level change...).
- Only the highlighted part is fed into the effect, which keeps running, so tails ring out naturally. Claude can do the same
  (add-effect with a section: a section's name, every chorus at once, or times).

### 4. Song sections and directions (built, in the next build)
- Sections (intro, verse, chorus, bridge, solo...) along the bottom of the ruler: drag there, or mark a highlight as one.
- Directions per section ("chorus +2 dB", "bridge: more delay on the lead"), by you or Claude.
- Notes on the timeline: a spot or a range (on one track or the whole mix), "too harsh here"; Claude fixes that part and marks the note done.

### 5. Clean-up and sync
- Find and silence gaps: stretches below a level (amp hiss, noise between phrases) silenced with short fades; adjustable threshold.
- Auto sync (both meanings, to be confirmed): line up stems that are slightly out of time by matching shared sound (drum bleed),
  and find the song's tempo so the grid lines up with it.

### Also planned
- A mastering page: MASTER opens its own page built for mastering, with the meters and graphs mastering needs (loudness over time, short-term and integrated LUFS, true peak, loudness range and PLR, gain reduction, spectrum against the reference, stereo correlation and width) and one or more export targets to tick (for example Spotify, Apple Music, YouTube, CD, loud rock -9 LUFS). Each target gets its own file, with the target added to the file name ("Skin to Skin - Master - Spotify.wav").
- Platform exports: one click to the right loudness for Spotify, YouTube and Apple Music, checked against distortion (true peak).
- Pitch correction for vocals: gentle, natural correction to the song's key by default, with a stronger setting as an effect; Claude can apply it where notes drift.
- Reference suggester: Crucible profiles the song (tempo, key, what's on the tracks, density and tone; you confirm the genre or a band you're aiming for), Claude searches for well-mixed songs that fit and explains each pick. A "Get it on Qobuz" link for each (Qobuz affiliate program through Awin, routed through castledangermusic.com/go/... so links can change without a new build), with a short commission disclosure and other sources when a song isn't on Qobuz. Once loaded, Crucible checks the reference suits the song and the master.
- A tuner built in.
- Folders by instrument type (built, in the next build): FOLDERS puts the tracks into Drums, Bass, Guitars, Keys and Synths, Vocals, FX and Other, each a submix with its own level, mute and solo, open or closed; a track whose type changes moves folders. Still to come: each folder's own chain (a bus: glue compression on the drums, one reverb for the vocals).
- Several tracks at once (built, in the next build): Shift-click a range of headers, Option/Alt-click to add or drop one; level, pan, mute, solo and track type move together, levels by the same amount from where each is.
- Crash protection: other companies' plugins run separately from the DAW so a crashing plugin can't take the session down; frequent auto-saves.
- Genre templates: start from tracks, track types and chains already set up (for example "Metal: 2 rhythm guitars, lead, bass, drums, vocal"). No pop.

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

## Claude reviews the mix (built, in the next build)
MIX does the measurable work; Claude adds the judgment the rules can't. Works without Claude; better with it.
- REVIEW (beside REPORT) leaves a request Claude sees, and copies what to say to Claude.
- daw_review gives Claude, in one answer, a checklist for the stage (before MIX: the setup; after MIX: the mix against
  the reference; after MASTER: the master), the session, MIX's report, and the mix and the reference measured with how
  they differ. Claude posts its findings into CLAUDE'S CHANGES, proposes changes, makes the ones you agree to, and
  REFINE keeps them.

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

### 5. Clean-up and sync, lead-in and tail, folders as buses (built, in the next build: 45)
- Clean-up: at the start of MIX (or daw_cleanup), the toms, vocals and bass get a Clean-up effect first in their chain that silences the stretches with only bleed, hum or spill (short fades; breaths lowered, not cut). Overheads, room and cymbals keep their bleed; guitars have Dead Air. Nothing is deleted: the silenced parts show darker on the clip; switch it off or remove it like any effect.
- Sync: a whole bass, guitar, keys or percussion stem that came out a little late or early (up to 50 ms, the same all through the song) moves back in time with the kick and snare; a player's feel is left alone (daw_sync). Note-by-note tightening of doubles: later.
- Lead-in and tail: File › Song Settings (daw_song lead_in, tail). The lead-in moves every stem, section, marker, note and part-of-a-track effect together; the tail is silence after the last note. MIX adds a 0.5 s lead-in when the stems start at 0:00, and a 2 s tail. Exports include both.
- Folders as buses: each folder has its own chain (click the folder; folder in daw_edit's effect commands). MIX groups the tracks and starts the buses: Dominatrix glue on the drums (half mix: parallel) and on the rhythm guitars, one shared reverb and echo on the Lead Vocals folder (the vocal tracks lose their own), glue, a de-esser and more reverb on the Backing Vocals folder. REFINE keeps the user's changes on a bus.
- Still to come: the song's tempo grid lined up with the stems (the other meaning of "sync").

### Also planned
- The flow as pages (built, in the next build): MIX, YOUR TURN, REFINE and MASTER are pages; going to one starts nothing. START (MIX, REFINE, MASTER) on the stage bar runs it; START MIX on a mixed session asks first. After MIX or REFINE: YOUR TURN. STOP ends at once, even in the middle of a render. A folder's level change undoes properly.
- Afterlife inside (built, in the next build): the reverb is Afterlife's convolution reverb (Chamber, Crypt, Catacomb, Cathedral, Cistern, Iron Plate, Mausoleum, The Void); the delay is Afterlife's, with Clean, Analog, Tape and Ping-pong modes, synced to the tempo or free, and Drive. MIX's starting chains pick a space per track (Iron Plate on the lead vocal, Cathedral on backing vocals and strings, Chamber on the snare, Mausoleum and an analog 1/4 delay on the lead guitar).
- Section levels and REFINE (built, in the next build): MIX and REFINE judge the mix without your section level moves (so they don't squeeze them back); the stems export carries them.
- Drag highlights, Cmd/Ctrl-drag moves a clip; Up/Down nudges the level, Option/Alt + Left/Right the pan (built, in the next build).
- Build 43 (in the next build): song sections by markers (M drops one while it plays; click between two to name the section; click a marker, then Left/Right nudge it 10 ms, Shift 1 ms, Option/Alt a beat; Delete removes it); Lazy Mode (LAZY by START: MIX carries straight on through MASTER); REFINE leaves a copy of the refined mix in the exports folder and opens it; a finished MASTER opens its folder and puts the review request for Claude on the clipboard (the review waits for the master); MASTER renders the mix once and works on that (same result, far faster on big sessions); the working window no longer vanishes mid-step; vocals held like the kit (doubles 7 dB under the lead, each backing vocal 6 dB under, all of them 3 dB under).
- Chain panel redesign (built, in the next build): each effect is a card, folded to one line with a live reading (how much a compressor turns down, Flatliner's fader, Dead Air's state, the reverb's space and tail) or open with a picture of what it does (the EQ curve with its bands one at a time, Flatliner's line, Dead Air's view of the noise, the echoes, the reverb's tail), ring knobs and buttons for choices; the level out of each card under it. The spectrum of what you hear is pinned under the chain, its bars green, yellow and red with peak caps (it left the bottom strip).
- Reference suggestions (built, in the next build): SUGGEST in the REFERENCE lane asks Claude for 3 to 5 released songs in the stems' own genre (any genre), with a similar tempo, line-up and sound, each with why; they show in CLAUDE'S CHANGES. No links: the user drops their copy on the lane. Also: drop a song on the REFERENCE lane to add it; lossless stems only; Claude reviews after REFINE and MASTER without being asked; CLAUDE'S CHANGES has no keep/reject buttons.
- Flatliner and Dead Air inside (built, in the next build): the leveler is Flatliner's engine (SECTIONS on: it evens out the phrases while a louder chorus stays louder; range, speed, gate, a 10 ms look-ahead). Dead Air is the guitar gate: untouched while the guitar plays, it shuts the amp's hum, hiss and buzz between notes, clamps fast on palm mutes and chokes and lets ringing notes fade naturally. It reads the whole take first and learns the noise from its longest quiet stretch, so the first gap is already clean. MIX starts the lead vocal (6 dB), backing vocals (3 dB) and lead guitar (5 dB, slower) with Flatliner, and every lead and rhythm guitar with Dead Air (tighter on rhythm parts).
- Mastering in stages (built, in the next build): MASTER climbs to the target in 2 to 4 stages, each a small chain (a dynamic EQ holding what jumped out at the stage before, a tone nudge toward the reference, Dominatrix glue, Cutthroat, a limiter), each taking a share of the climb and of the peaks: no limiter takes more than 3 dB (the last 4), no clipper more than 2. Measured after every stage; the page shows where each stage took it.
- The mastering page (built, in the next build): MASTER opens it in place of the tracks. Live meters (momentary, short-term and integrated LUFS, true peak, limiter and clipper gain reduction, stereo correlation and width), the master's loudness over the song against the target, its tone against the reference, loudness range and peak-to-loudness; the whole master chain to change; targets (presets: Loud rock, Spotify, YouTube, Apple Music, Amazon Music, Tidal, Deezer, CD; and your own, with loudness, true peak, bit depth and sample rate), ticked for export, one of them the main target MASTER aims at; exports of mixed stems, the mix without mastering (-6 dBFS true peak), and a master for each ticked target with the target in its file name ("Skin to Skin - Master - Spotify.wav"). Claude: daw_targets, daw_export. Still to come: a vectorscope, and a per-band spectrum (more than seven bands).
- Pitch correction for vocals (design agreed 2026-12-16):
  - A Pitch effect card on vocal tracks. It reads the whole take first (like Dead Air), finds the sung note at every moment and pulls each toward the nearest note of the song's key (the KEY box; can be overridden).
  - Its picture: the pitch line over the target notes.
  - Controls: Style (Natural keeps vibrato, slides and scoops; Hard snaps), Speed, Amount, Tolerance (notes this close are left alone), keep the voice's character (formants), key and scale.
  - MIX adds it, set to Natural, only where notes are clearly off, and says where in CLAUDE'S CHANGES. It works on a highlighted part too; Claude acts on timeline notes ("the high note is flat here"); reviews flag pitch.
  - Later, only if needed: a note-by-note editor (drag notes, reshape vibrato).
- Reference suggester: Crucible profiles the song (tempo, key, what's on the tracks, density and tone; you confirm the genre or a band you're aiming for), Claude searches for well-mixed songs that fit and explains each pick. A "Get it on Qobuz" link for each (Qobuz affiliate program through Awin, routed through castledangermusic.com/go/... so links can change without a new build), with a short commission disclosure and other sources when a song isn't on Qobuz. Once loaded, Crucible checks the reference suits the song and the master.
- A tuner built in.
- Folders by instrument type (built, in the next build): FOLDERS puts the tracks into Drums, Bass, Guitars, Keys and Synths, Vocals, FX and Other, each a submix with its own level, mute and solo, open or closed; a track whose type changes moves folders. Each folder's own chain (a bus): built, see 5.
- Several tracks at once (built, in the next build): Shift-click a range of headers, Option/Alt-click to add or drop one; level, pan, mute, solo and track type move together, levels by the same amount from where each is.
- Crash protection: other companies' plugins run separately from the DAW so a crashing plugin can't take the session down; frequent auto-saves.
- Genre templates: start from tracks, track types and chains already set up (for example "Metal: 2 rhythm guitars, lead, bass, drums, vocal"). No pop.

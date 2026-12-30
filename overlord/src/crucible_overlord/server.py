"""Crucible's own Overlord: the MCP server that lets Claude (or another MCP app) run CDMC Crucible.

Crucible ships it and connects it to Claude when it installs, so Crucible works with Claude on its own,
without the Mix System. Run with `crucible-overlord` (or `python -m crucible_overlord`). Speaks MCP over stdio,
and reaches Crucible over Castle Danger Link (127.0.0.1:47391; docs/link-protocol.md in cd_mix_system).
"""

from __future__ import annotations

import functools
import logging
import sys
from pathlib import Path
from typing import Annotated, Literal

import anyio
from pydantic import Field

from . import __version__, analysis, cdlink, chainmatch

logging.basicConfig(stream=sys.stderr, level=logging.INFO, format="crucible-overlord %(levelname)s: %(message)s")
log = logging.getLogger("crucible_overlord")

INSTRUCTIONS = """\
CDMC CRUCIBLE (Castle Danger's stem processing tool): when it's open, use the daw_* tools.
REFERENCE SUGGESTIONS: when daw_session shows suggest_request (the user pressed SUGGEST) or the user asks for
reference songs, call daw_suggest: match the stems' own genre, whatever it is, and post the songs so they show in Crucible.
REVIEWING THE MIX: Crucible asks for a review by itself when MIX finishes (before the user's turn; not in Lazy Mode)
and when MASTER finishes, and the user can
press REVIEW any time. Whenever daw_stage or daw_session shows a review_request, or the user asks, do the
review right away without waiting to be asked again: call daw_review: it gives the checklist and the measurements for the stage. Add the judgment
the numbers can't (the reference may differ for a reason that doesn't apply; what the user said
matters most), post the findings so they show in Crucible, then propose changes in plain words and
make only the ones the user agrees to. Before MIX: fix track types, question a reference that doesn't
suit the song, plan the directions, then press MIX. After MIX: changes, then REFINE. After MASTER: say
whether to REFINE and MASTER again.
THE USER'S DIRECTIONS AND NOTES: daw_session lists the song's sections (verse, chorus...) with
the user's "directions" for each ("chorus +2 dB", "more delay on the lead"), and notes the user
put on the timeline ("too harsh here", on a track or across the mix, at a time or over a range).
They're requests: carry them out with section effects (add-effect with "section": a section's
name such as "Chorus" for every chorus, its id, or [{start, end}] seconds; only that part feeds
the effect, so a reverb or echo rings on after it; "trim" with gain_db is a level change for just
that part), levels and chains, then mark each note done (daw_notes action done) and say what you did.
They reach everything directly: no menus, no waiting for a
bounce. daw_session shows every track (number, name, level, pan, mute, solo)
and every clip (id, file, start/end in seconds). daw_add_stems puts files or a
folder in, one track each at 0:00 (in a project they're copied into its Audio folder;
daw_projects makes, lists and opens projects). daw_edit makes changes (one undo step per
call; give every change a "reason", it shows in the DAW's CHANGES panel
where the user sees each one with its reason): move or nudge clips to line them up, set levels/pans/mutes/solos, set what's
on a track (role), and build each track's chain of separate effects (EQ, compressor (Castle Danger: mode Digital|Opto|FET|VCA|Vari-Mu; MIX picks it by track type),
saturation (Castle Danger: mode Tape|Tube|Transistor|Console, at 4x the sample rate; settings drive_db, tone_hz, auto_gain 0/1 (as loud as it went in), output_db; MIX adds a little, blended, on bass (Tube), snare, lead vocal, keys and piano (Tape)), reverb (Afterlife convolution: space Chamber|Crypt|Catacomb|Cathedral|Cistern|Iron Plate|Mausoleum|The Void, then the studio spaces, whose tails darken as they fade: Silver Plate (vocals)|Gold Foil (snare, toms, percussion)|Confessional (a booth)|Attic (a timber room)|Great Hall (a drum room)|Chapel (a soft hall for vocals)|Opera House (keys, strings, a lead); size = decay; width 0.5 = as the space is, 1 = sides doubled; duck turns it down while the sound it's on plays; sync 1 = the tail is gone on a beat or bar of the song's tempo and the pre-delay is a note value, the nearest to what size and predelay_ms ask for; MIX turns it on), delay (Afterlife: mode Clean|Analog|Tape|Ping-pong, sync to the tempo or free, drive), chorus (Castle Danger: mode Lush|Ensemble|Dimension|Vintage, 2-8 voices spread across the stereo field, rate, depth, delay, spread, width, feedback, tone, low cut; the low end stays out of the voices), dynamic EQ, ducker,
de-esser, resonance suppressor, transient shaper, multiband compressor, EQ (character Clean|Broad|Console, by name or 0-2: Broad = wide passive-style bells and a bumped low shelf, Console = bells that tighten as they're pushed; MIX picks it by track type), Mid/Side EQ (ms-eq: separate EQ for the centre and the sides; side_cut_hz keeps the low end mono), pitch (pitch correction for a vocal: reads the take, pulls each note to the nearest note of the key; style 0 Natural keeps vibrato and slides, 1 Hard snaps; speed_ms, amount 0-1, tolerance_cents, key 0 = the song's or 1-12 = C..B, scale 0 the song's, 1 major, 2 minor, 3 chromatic; its "did" says how many notes it moved; MIX adds it (Natural) to a vocal with held notes 30+ cents off and says where, only when the user chose pitch correction (daw_stage pitch=true); on part of a track with section), phase, stereo
width, leveler (Flatliner: rides the level phrase by phrase; SECTIONS keeps a louder chorus louder), dead air (the gate, for any track: untouched while it plays, shuts the hum, hiss and buzz between notes; it reads the take first and learns the noise from its quiet stretches), noise removal, clipper (Cutthroat: Master or Aggressive mode, Hard or Soft shape, Color), dominatrix (the mix glue: discipline, saturation and its type, analog, ceiling), limiter; daw_effect_types lists their settings). The EQ has
high/low-pass, low/high shelves and four mid bands. The master has its own chain
(track "master" in daw_edit: glue compression, width with mono_below_hz for the low end);
set-master sets its level. Every mix ends at -6 dBFS true peak (headroom for a mastering
chain later): headroom does it, and daw_fill_chains ends with it. "align" lines up two
tracks recorded from the same source (a close drum and the overheads, two mics on one amp):
it finds the offset and polarity and sets a Phase effect. DI tracks (a dry recording before
the amp, e.g. "23_BassDI") are never part of the mix: keep them muted (daw_fill_chains mutes
them first and leaves them out). A de-esser
turns down "s" sounds only while they happen (listen = 1 plays only what it removes);
a resonance suppressor finds narrow peaks that ring out (fizz, honk, room notes)
and cuts them only while they stick out. Gain staging comes before any processing:
gain-stage gives every stem an input trim (first in its chain) so it reaches its effects
at -18 dBFS with peaks under -6, and the faders take the trims back so the balance holds;
daw_fill_chains starts with it for any track that isn't staged yet. A dynamic EQ or ducker can listen to another
track ("key"): guitars keyed to the lead vocal make room for it while it sings, the
bass keyed to the kick ducks under each hit. Every effect has a mix (0 dry .. 1 all effect), so no parallel
tracks; the chain runs before the track's level and pan. There is no mixer:
everything is on the tracks. To mix toward a reference: daw_references (add the
song), daw_fill_chains (plan; show it and ask; then apply), daw_render compare=true,
and run daw_fill_chains again to refine. daw_versions keeps takes to compare.
Crucible also mixes on its own (its MIX, REFINE and MASTER buttons; daw_stage presses
them): MIX runs every step and pass with no approvals and ends at -6 dBFS. It starts by giving the song a 0.5 s lead-in if
the stems start right at 0:00 and a 2 s tail (daw_song), moving any whole stem that came out a little late or early back in
time with the drums (daw_sync), and cleaning up toms, vocals and bass (daw_cleanup: a Clean-up effect first in the chain
silences the stretches with only bleed or noise, with short fades, and lowers breaths). It groups the tracks into folders
and gives each folder its own chain, a bus (folder in daw_edit's effect commands): Dominatrix glue on the drums (half dry:
parallel) and on the rhythm guitars, one shared reverb and echo on the Lead Vocals folder (the vocal tracks have none of
their own), and glue, a de-esser and a little more reverb on the Backing Vocals folder. (the drums panned from
the drummer's seat, doubles found by listening and panned apart; compressors even out the
loudness range, clippers on the drums and the mix bring the peaks in, so mastering has little to do); the user then
makes their own changes; REFINE keeps those exactly as they are and fits the rest of the
mix around them; MASTER masters in 2 to 4 stages (each a small chain: dynamic EQ for what jumped out at the
stage before, a tone nudge toward the reference, Dominatrix glue, Cutthroat and a limiter
taking at most 3 dB, the last 4; stage 1 also adds a Mid/Side EQ when the width is over 2 dB from the reference), climbing a share of the way to the main target each
(Loud rock, -9 LUFS, true peak -1 dBFS, unless daw_targets chose another), and exports the master; it opens Crucible's
mastering page (meters, the mastering chain, targets, exports). daw_export writes mixed stems,
the mix without mastering, and a master for each ticked target. When the user asks Crucible to mix, use daw_stage rather than daw_fill_chains.
daw_render
exports the mix (faster than real time) and measures it, or compares it to a
reference. daw_undo takes back your last change. The user watches the DAW while
you work: say what you changed and why, and make small moves (1-2 dB) and
re-render to check. Tracks: their number (1 = top) or name. Clips: id or name.

While MIX, REFINE, MASTER or an export is running, Crucible refuses everything that changes the session
(edits, undo, renders, new, open, save): wait for it (daw_stage status) or ask the user to press STOP. Looking
(daw_session, lists) still works. A daw_edit whose changes fail part-way changes nothing: fix it and send it all again.

You cannot hear the audio: judge it with the measurements (daw_render, analyze_audio,
compare_to_reference) and the user's ears. If a tool says Crucible isn't reachable,
ask the user to open CDMC Crucible.
"""

mcp_server = None
cd: cdlink.CDLink | None = None

EXPECTED_ERRORS = (ValueError, LookupError, RuntimeError, OSError, TimeoutError)


def _blocking(fn):
    """Run a tool body in a worker thread (keeps the server responsive) and turn
    expected failures into messages the model can read and act on."""
    from mcp.server.mcpserver.exceptions import ToolError

    @functools.wraps(fn)
    async def wrapper(*args, **kwargs):
        try:
            return await anyio.to_thread.run_sync(functools.partial(fn, *args, **kwargs))
        except EXPECTED_ERRORS as exc:
            raise ToolError(str(exc)) from exc
    return wrapper


def build_server():
    from mcp.server.mcpserver import MCPServer

    app = MCPServer(name="crucible", title="CDMC Crucible", version=__version__, instructions=INSTRUCTIONS,
                    website_url="https://castledangermusic.com")

    @app.tool(description="Measure an audio file: loudness (LUFS, range), true peak, clipping, dynamics, tonal balance by "
                          "band, stereo width/phase, plus plain-language notes.")
    @_blocking
    def analyze_audio(path: str) -> dict:
        return analysis.analyze_file(Path(path).expanduser())

    @app.tool(description="Compare a mix to a reference song, loudness-matched: tonal balance differences per band and "
                          "third-octave, loudness, dynamics and width deltas, with notes.")
    @_blocking
    def compare_to_reference(reference_path: str, mix_path: str) -> dict:
        return analysis.compare(Path(mix_path).expanduser(), Path(reference_path).expanduser())

    # ------------------------------------------------------- CDMC Crucible
    def _daw(command: str, timeout: float = 30.0, brief: bool = True, **args) -> dict:
        """One command to Crucible. brief: the short answers (the session without what goes without saying, and only
        what changed after an edit); a big session in full is over 70,000 characters."""
        if cd is None:
            raise RuntimeError("Castle Danger Link is off")
        if brief:
            args["brief"] = True
        return cd.daw_command(command, timeout=timeout, **{k: v for k, v in args.items() if v is not None})

    def _wait_done(status: dict, limit_s: float = 3600.0, every_s: float = 3.0) -> dict:
        """Waits for MIX / REFINE / MASTER / export by asking mix-status now and then. Never asks Crucible to run a
        stage in one go: that held its window for the whole run, so it looked locked up."""
        import time
        end = time.monotonic() + limit_s
        while status.get("running") and time.monotonic() < end:
            time.sleep(every_s)
            status = _daw("mix-status")
        return status

    @app.tool(description="CDMC Crucible: the whole session. Tracks (number, id, name, role, volume_db, pan, mute, solo, heard) "
                          "with their chain of effects (number, type, on, mix, settings) and their clips (id, name, file, start, end, "
                          "length in seconds), the playhead, whether it's playing, the session file and length; the song (tempo, key, "
                          "time signature, loop), its sections with the user's directions, the user's notes on the timeline, "
                          "and the folders (by instrument, each with its level). detail=brief (default) leaves out what goes "
                          "without saying (its note says what); detail=full shows every setting. track: just these tracks "
                          "(names, numbers or ids), to look closely at a few without the rest.")
    @_blocking
    def daw_session(detail: Literal["brief", "full"] = "brief", track: list[str | int] | str | int | None = None) -> dict:
        s = _daw("session", brief=detail == "brief")
        if track is not None:
            want = {str(t).strip().lower() for t in (track if isinstance(track, list) else [track])}
            some = [t for t in s.get("tracks", []) if want & {str(t.get("number")), str(t.get("id")), str(t.get("name", "")).lower()}]
            if not some:
                raise RuntimeError(f"no track called {track}; the tracks: " + ", ".join(t.get("name", "") for t in s.get("tracks", [])))
            return {"tracks": some, "note": s.get("note", "")}
        return s

    @app.tool(description="CDMC Crucible: add stems. Each lossless audio file (WAV, AIFF, FLAC, CAF; folders are opened; "
                          "MP3, OGG and M4A stems are refused, though a reference song may be one) gets "
                          "its own new track, named after the file, starting at `start` seconds (0 = 0:00, the usual for stems).")
    @_blocking
    def daw_add_stems(paths: Annotated[list[str], Field(description="Audio files and/or folders (~ is fine)")],
                      start: Annotated[float, Field(ge=0)] = 0.0) -> dict:
        return _daw("add-stems", paths=paths, start=start)

    @app.tool(description=(
        "CDMC Crucible: change the session. `changes` run in order as ONE undo step. Each is {command, ...}:\n"
        "- move-clip {clip, start}  (seconds; clip = id or name, or give track for a track's only clip)\n"
        "- nudge-clip {clip, ms}  (or seconds; negative = earlier)\n"
        "- fade-clip {clip, fade_in, fade_out (seconds, 0 = none), shape_in, shape_out (linear, fast, slow, s-curve)}: a fade starts "
        "where the sound starts (silence at that end of the clip is trimmed off first)\n"
        "- clip-to-track {clip, track}\n"
        "- set-track {track, volume_db | change_db, pan (-1 left..1 right), mute, solo, name, role}\n"
        "- add-effect {track, type, position (1 = first; default last), settings {name: value}, mix, on, key}\n"
        "- set-effect {track, effect, settings {name: value}, mix, on, key}\n"
        "add-effect and set-effect also take section: a song section's name (\"Chorus\" = every chorus), its id, or "
        "[{start, end}] in seconds; the effect then works on just those parts (\"none\": the whole track again). "
        "trim with gain_db +2 in the choruses = the chorus 2 dB louder on that track.\n"
        "- folders {action: group | ungroup}: the tracks into folders by instrument (Drums, Bass, Rhythm Guitars, Lead Guitars, Keys and Synths, "
        "Lead Vocals, Backing Vocals, FX, Other), each a submix with its own level\n"
        "- set-folder {folder, volume_db | change_db, mute, solo}: a whole group's level\n"
        "key (dynamic-eq and ducker only) = the track it listens to, or \"none\": a dynamic-eq on a guitar keyed to the "
        "lead vocal cuts its bands only while the vocal sings; a ducker on the bass keyed to the kick dips the bass's low end on "
        "each hit.\n"
        "de-esser settings: freq_hz, amount_db (most cut), threshold_db (sensitivity), release_ms, listen. "
        "resonance settings: depth_db, sensitivity_db, sharpness (Q), speed_ms, low_hz, high_hz.\n"
        "track \"master\" in add-effect / set-effect / remove-effect / move-effect works on the master's chain; folder "
        "(a folder's name, e.g. \"Drums\", instead of track) works on that folder's own chain: its bus, the folder's tracks summed through it.\n"
        "- set-master {volume_db | change_db}: the master level\n"
        "- adjust-master {width_db (-4 to 4), clippers (0 to 1.5, 1 = as usual), glue (0 to 0.4)}: how the next MASTER is made; \"auto\" gives one back to Crucible\n"
        "- headroom {peak_db (-6)}: renders the mix and sets the master level so its true peak lands there; the last step of a mix\n"
        "- align {track, to, max_ms (10)}: lines `track` up with `to` (same source, different mics): delay and polarity on a Phase effect\n"
        "compressor: mode (Digital clean; Opto smooth, lets go fast then slowly; FET fast and biting, ratio 20 = all buttons; VCA tight bus style; "
        "Vari-Mu: squeezes harder the harder it's hit, warm; by name or 0-4), threshold_db, ratio, attack_ms, release_ms, knee_db (0 hard; each analog mode "
        "has its own softer knee at least), sc_hpf_hz (20 off: keeps the low end from driving it), colour (0-1, the mode's character), auto_makeup (0/1), makeup_db.\n"
        "transient: attack_db, sustain_db, speed_ms. multiband: mode (as the compressor's; MIX keeps the bass's Digital), low_hz, high_hz, then low_/mid_/high_ threshold_db, ratio (1 = that band off), gain_db, "
        "attack_ms, release_ms, knee_db, colour. phase: invert (0/1), delay_ms. width: width (%), mono_below_hz (0 off). leveler: sections (0 off, 1 on), target_db (used with sections off), "
        "range_db (0-18), speed (0-1), gate_db, output_db. deadair: release (0 natural to 1 tight), hear_removed (0/1). denoise: hum (0 off, 1 = 50 Hz, 2 = 60 Hz), hiss_db, sensitivity_db. eq also has mid3_/mid4_ hz, db, q.\n"
        "- gain-stage {tracks (default all), target_db (-18), peak_ceiling_db (-6), keep_balance (true)}: each stem's input trim "
        "set from its measured level so every chain is hit evenly; the faders take the trims back. Do this before setting effects.\n"
        "- move-effect {track, effect, position}, remove-effect {track, effect}\n"
        "effect = its number in the track's chain (1 = first), its type if there's only one, or its id. "
        "Types and their settings: daw_effect_types.\n"
        "- add-clip {track, path, start}  (one file onto an existing track)\n"
        "- add-stems {paths, start}\n"
        "- delete-clip {clip}, delete-track {track}\n"
        "track = its number (1 = top), name (a part is fine if it's unique) or id. Returns each result and the session."))
    @_blocking
    def daw_edit(changes: Annotated[list[dict], Field(description="e.g. [{\"command\": \"set-track\", \"track\": \"Bass\", \"change_db\": -1.5}]")]) -> dict:
        if not changes:
            raise ValueError("give at least one change")
        return _daw("batch", steps=changes)

    @app.tool(description="CDMC Crucible: every effect type with its settings (name, label, min, max, default, unit), "
                          "and the track roles (what can be on a track: Lead Vocal, Rhythm Guitar, Kick...).")
    @_blocking
    def daw_effect_types() -> dict:
        return _daw("effect-types")

    @app.tool(description="CDMC Crucible: take back your last daw_edit (or the user's last change), or put it back with redo=true.")
    @_blocking
    def daw_undo(redo: bool = False) -> dict:
        return _daw("redo" if redo else "undo")

    @app.tool(description="CDMC Crucible: play, stop, 'start' (stop and back to 0:00), or move the playhead (position, seconds).")
    @_blocking
    def daw_transport(action: Literal["play", "stop", "start", "position"] = "position",
                      position: Annotated[float | None, Field(ge=0)] = None) -> dict:
        return _daw("transport", action=action, position=position)

    @app.tool(description="CDMC Crucible: export the mix (every track as heard: levels, pans, mutes, solos, chains; reverb "
                          "and delay tails included) to a WAV, faster than real time, and measure it. compare=true compares it "
                          "to the session's reference (or reference_path), loudness-matched. track = render that one track "
                          "alone, through its chain. Without path it goes to the bounce folder.")
    @_blocking
    def daw_render(path: str | None = None, compare: bool = False, reference_path: str | None = None, analyze: bool = True,
                   track: str | int | None = None, bits: Literal[16, 24, 32] = 24) -> dict:
        r = _daw("render", timeout=600.0, path=path, bits=bits, track=track)
        out = {"render": r}
        ref = reference_path
        if compare and not ref:
            ref = _daw("session").get("active_reference") or None
            if not ref:
                raise ValueError("the session has no reference song: add one with daw_references, or give reference_path")
        if ref:
            out["comparison"] = analysis.compare(r["path"], ref)
        elif analyze:
            out["analysis"] = analysis.analyze_file(r["path"])
        return out

    @app.tool(description=(
        "CDMC Crucible: fill each track's chain so the mix moves toward the reference. Renders the mix and each track "
        "alone, compares the mix to the reference (tone band by band, dynamics, width), and works out the changes: a "
        "starting chain for what's on each track (its role), EQ moves on the tracks that carry each band that's off, "
        "compression from the dynamics, and pans for double-tracked rhythm guitars when the reference is wider. "
        "apply=false (default) returns the plan with a reason for every change: show the user and ask. apply=true sends "
        "it as one step; each change then shows in the DAW's CHANGES panel with its reason (there is nothing to approve; the user adjusts anything they like). "
        "Run it again after a render to refine: moves are partial (about 70%, at most 6 dB a pass)."))
    @_blocking
    def daw_fill_chains(reference_path: str | None = None, apply: bool = False) -> dict:
        return chainmatch.fill(lambda command, **args: _daw(command, timeout=600.0, brief=False, **args), reference_path, apply)

    @app.tool(description=(
        "CDMC Crucible: the song's settings. Shows tempo, time_signature, key, loop, lead_in and tail; sets any given. "
        "lead_in = seconds of silence before the song: every stem moves together, and the sections, markers, notes and "
        "effects on part of a track move with them. tail = seconds of silence after the last note, so the last chord and "
        "echoes fade away; renders and exports include it. Both show in CHANGES."))
    @_blocking
    def daw_song(tempo: float | None = None, time_signature: str | None = None, key: str | None = None,
                 lead_in: Annotated[float | None, Field(ge=0, le=30)] = None, tail: Annotated[float | None, Field(ge=0, le=30)] = None,
                 reason: str | None = None) -> dict:
        return _daw("song", tempo=tempo, time_signature=time_signature, key=key, lead_in=lead_in, tail=tail, reason=reason)

    @app.tool(description=(
        "CDMC Crucible: clean-up. action=run (default) reads each track's stems and puts a Clean-up effect first in its chain "
        "that silences the stretches where it has nothing of its own (bleed from other instruments, hum, headphone spill), "
        "with short fades, and lowers breaths rather than cutting them. Nothing is deleted; the silenced parts show darker on "
        "the clips. tracks default to every heard tom, vocal and bass track (overheads, room and cymbals keep their bleed; "
        "guitars have their gate, Dead Air). action=off switches it off on the tracks given, remove takes it out. The Clean-up effect's "
        "settings: breaths_db (how far breaths are lowered), fade_in_ms, fade_out_ms."))
    @_blocking
    def daw_cleanup(action: Literal["run", "off", "remove"] = "run", tracks: list[str] | None = None, reason: str | None = None) -> dict:
        return _daw("clean-up", timeout=600.0, action=action, tracks=tracks, reason=reason)

    @app.tool(description=(
        "CDMC Crucible: sync. Checks each stem (default: every heard bass, guitar, keys and percussion track) against the "
        "drums (kick and snare, else the overheads) and moves a whole stem that came out a little late or early (up to "
        "max_ms, default 50) back in time. Only a lag that's the same all through the song counts: a player's feel is left "
        "alone. Each move shows in CHANGES and can be taken back. A stem at 0:00 can't move earlier: give the song "
        "a lead-in first (daw_song)."))
    @_blocking
    def daw_sync(tracks: list[str] | None = None, max_ms: Annotated[int, Field(ge=5, le=100)] = 50) -> dict:
        return _daw("sync", timeout=600.0, tracks=tracks, max_ms=max_ms)

    @app.tool(description=(
        "CDMC Crucible's own mix engine, the buttons under its header. action mix: mutes DI tracks, lines up the drums, "
        "gain stages, builds chains, then works in passes (balance, tone, dynamics, pans) toward the active reference until "
        "it stops getting closer, ending at -6 dBFS true peak; nothing waits for approval. refine: after the user's own "
        "changes, keeps whatever they changed exactly as they left it and fits the rest around it. master: the mastering "
        "chain (tone, glue, limiter) to -9 LUFS with the true peak at -1 dBFS, then exports the master to Bounces. "
        "status: what it's doing, the stage, and the report of what it did and why; after master it shows "
        "review_request: review it then (daw_review) without being asked. wait=true returns when it's done "
        "(minutes on a long song); otherwise it starts and you can poll status. lazy=true turns on Lazy Mode (the user's LAZY "
        "button): mix then carries straight on through master with no stop for the user's changes, and refine (after the user's "
        "turn) carries on through master keeping their changes (if nothing changed since the mix, refine is skipped, the mix is "
        "left exactly as it is and it goes straight to master); lazy=false turns it off. "
        "pitch (mix only): pitch correction of notes that are clearly off, on by default; the user can turn it off when they "
        "press START MIX. Tell them it's on before a mix and pass pitch=false if they don't want it (MIX then adds no Pitch "
        "anywhere). With it on, tell them to listen to the vocals closely for artifacts, and that if there are any they may want to tune them in a more advanced tool "
        "before mixing in Crucible. "
        "vocals: where the vocals sit against the band, which the user is also asked when they press START MIX (and can "
        "change in Mix > Vocal Placement): Buried (-1.5 dB: the voice is one of the instruments, shoegaze, some doom and "
        "sludge), In the band (0 dB: wall of guitars, a lot of metal), Balanced (+1 dB, the default), Forward (+3 dB: the "
        "singer leads, classic and hard rock, most radio rock), Up front (+4.5 dB: ballads, singer-led songs). The lead "
        "vocal's doubles and the backing vocals move with it. Set it with any action (status included); it takes effect "
        "on the next MIX or REFINE. status shows the current one. Ask the user before changing it. "
        "sound: what the next MIX aims at, picked by the user before MIX: Reference (their reference song), Tight and Bright, Deep and "
        "Heavy or Warm and Vintage (each has its own target numbers and effects, no song needed). Changing it after a mix makes the "
        "next MIX start over; the old mix is kept as a version. Ask the user before changing it."))
    @_blocking
    def daw_stage(action: Literal["mix", "refine", "master", "status"] = "status", wait: bool = False,
                  lazy: bool | None = None, pitch: bool = True,
                  vocals: Literal["Buried", "In the band", "Balanced", "Forward", "Up front"] | None = None,
                  sound: Literal["Reference", "Tight and Bright", "Deep and Heavy", "Warm and Vintage"] | None = None) -> dict:
        extra = {} if lazy is None else {"lazy": lazy}
        if vocals is not None:
            extra["vocals"] = vocals
        if sound is not None:
            extra["sound"] = sound
        if action == "mix":
            extra["pitch"] = pitch
        if action == "status":
            return _daw("mix-status", **extra)
        started = _daw(action, **extra)   # starts it the way the user's START button does
        return _wait_done(started) if wait else started

    @app.tool(description=(
        "CDMC Crucible: mastering targets. Presets (Loud rock -9 LUFS, Spotify, YouTube, Tidal, Amazon -14, Deezer -15, "
        "Apple Music -16, CD 16-bit 44.1 kHz) and the user's own. action=list; tick / untick (exported as masters); main "
        "(what MASTER aims at); add (a custom one: name, lufs, true_peak_db, bits 16/24/32, sample_rate, 0 = the "
        "session's); remove (custom only). target = an id or a name."))
    @_blocking
    def daw_targets(action: Literal["list", "tick", "untick", "main", "add", "remove"] = "list", target: str | None = None,
                    name: str | None = None, lufs: float | None = None, true_peak_db: float | None = None,
                    bits: int | None = None, sample_rate: float | None = None) -> dict:
        return _daw("targets", action=action, target=target, name=name, lufs=lufs, true_peak_db=true_peak_db,
                    bits=bits, sample_rate=sample_rate)

    @app.tool(description=(
        "CDMC Crucible: export. stems = each heard track with its chain, level and pan, without the master's "
        "processing (they add up to the mix), into '<song> - Stems'; mix = the mix without the mastering chain at true "
        "peak -6 dBFS; masters = true for every ticked target, or a list of target ids/names: one master each, at the "
        "target's loudness, peak, bit depth and rate, the target in the file name (MASTER runs first if needed). folder "
        "defaults to the project's Bounces folder. Runs like MIX (daw_stage status shows it); wait=true returns when done."))
    @_blocking
    def daw_export(stems: bool = False, mix: bool = False, masters: bool | list[str] = False, folder: str | None = None,
                   wait: bool = False) -> dict:
        started = _daw("export", stems=stems, mix=mix, masters=masters, folder=folder)
        return _wait_done(started) if wait else started

    @app.tool(description="CDMC Crucible: the changes in the CHANGES tab (Crucible's own and Claude's, by_claude), each with its reason and status (pending, kept, rejected). "
                          "The list is short by default: from the latest MIX, REFINE or MASTER on, an effect set again and again as one line (times), "
                          "the newest `limit`. since=0 gives every stage; since=<latest_id you saw> only what's new; before=<id> the ones before it; "
                          "track=<name> one track's (\"the master\" for the master bus). "
                          "action=keep or reject with change = its id or \"all\". Reject takes back just that change. "
                          "There are no keep or reject buttons in the DAW: only reject (take back) a change when the user asks you to.")
    @_blocking
    def daw_changes(action: Literal["list", "keep", "reject"] = "list", change: str | int | None = None,
                    track: str | None = None, since: int | None = None, before: int | None = None,
                    limit: Annotated[int, Field(ge=1, le=500)] = 60) -> dict:
        if action == "list":
            return _daw("changes", track=track, since=since, before=before, limit=limit)
        return _daw(action, change=str(change) if change is not None else ("all" if action == "keep" else None))

    @app.tool(description="CDMC Crucible: the session's reference songs (never part of the mix). action=add (a file or a "
                          "folder), remove, select (makes it the active one, used by daw_render compare and daw_fill_chains), "
                          "check, or list. The user switches between the mix and the reference with R in the DAW, loudness-matched. "
                          "add, select and check measure how well the active reference fits the song (fit: ok, issues): a poor "
                          "fit shows in CHANGES; tell the user, because MIX pushes the mix toward the reference.")
    @_blocking
    def daw_references(action: Literal["list", "add", "remove", "select", "check"] = "list", path: str | None = None) -> dict:
        return _daw("references", timeout=300.0, action=action, path=path)

    @app.tool(description=(
        "CDMC Crucible: review the mix like an engineer. action=context (default) gives, in one answer, a checklist for the "
        "stage (before_mix: the setup; after_mix: the mix against the reference; after_master: the master), what_was_done "
        "(what Crucible's own steps did that could have hurt a track: go through it first), the session, "
        "MIX's report, and the mix (or master) and the reference measured with how they differ (renders the mix: takes a "
        "moment). Judge it, then action=post with a summary and findings [{kind: issue | good | suggestion, text, track}] so "
        "they show in Crucible's CHANGES; propose changes and make only the ones the user agrees to (daw_edit with "
        "reasons), then REFINE (daw_stage) keeps them. stage defaults to where the mix is. The user's REVIEW button leaves "
        "a request (review_request in daw_session); action=clear removes the posted review."))
    @_blocking
    def daw_review(action: Literal["context", "post", "request", "clear"] = "context",
                   stage: Literal["before_mix", "after_mix", "after_master"] | None = None,
                   summary: str | None = None, findings: list[dict] | None = None) -> dict:
        return _daw("review", timeout=600.0, action=action, stage=stage, summary=summary, findings=findings)

    @app.tool(description=(
        "CDMC Crucible: suggest reference songs. action=context (default) gives the song's profile (tempo, key, length, the "
        "tracks and their types, lineup: how much of the song the full band plays, sections, notes, the stems' sound measured "
        "now) and how to choose. Decide the genre from the stems (any genre, not only rock or metal), pick 3 to 5 real released "
        "studio recordings that match the band and energy first, then the sound and tempo (check facts with a web search; "
        "never invent a song), then action=post with genre, vocals (where the vocal sits against the band in those songs: Buried, "
        "In the band, Balanced, Forward or Up front; shown to the user as your recommendation) with vocals_why (one line), and "
        "suggestions [{artist, title, album, year, why}]. Crucible "
        "measures each on its 30-second preview and lists only those that fit (left_out says which didn't and why; if fewer "
        "than 3 are left, post again with others). They show in Crucible's CHANGES. No links. The user's "
        "SUGGEST button leaves a request (suggest_request in daw_session); action=clear removes the posted suggestions."))
    @_blocking
    def daw_suggest(action: Literal["context", "post", "request", "clear"] = "context",
                    genre: str | None = None, suggestions: list[dict] | None = None,
                    vocals: Literal["Buried", "In the band", "Balanced", "Forward", "Up front"] | None = None,
                    vocals_why: str | None = None) -> dict:
        return _daw("suggest", timeout=600.0, action=action, genre=genre, suggestions=suggestions, vocals=vocals, vocals_why=vocals_why)

    @app.tool(description="CDMC Crucible: the song's sections (Intro, Verse, Chorus 2...) with the user's directions for each. "
                          "action list, add {name, start, end (seconds), directions, gain_db}, set {section (id or name), name, start, end, "
                          "directions, gain_db}, remove {section}. gain_db makes the whole mix louder or quieter in that section "
                          "(a trim on the master that works only there; 0 removes it). Sections don't overlap (a new one trims the others). "
                          "Markers: the user drops them with M while the song plays and names the spans between them; "
                          "add-marker {time}, move-marker {marker, time} (section edges on it move too), remove-marker {marker} "
                          "(the spans on either side join).")
    @_blocking
    def daw_sections(action: Literal["list", "add", "set", "remove", "add-marker", "move-marker", "remove-marker"] = "list",
                     name: str | None = None, start: float | None = None, end: float | None = None, directions: str | None = None,
                     section: str | None = None, gain_db: float | None = None, marker: str | None = None,
                     time: float | None = None) -> dict:
        args = {k: v for k, v in {"name": name, "start": start, "end": end, "directions": directions, "section": section,
                                   "gain_db": gain_db, "marker": marker, "time": time}.items() if v is not None}
        return _daw("sections", action=action, **args)

    @app.tool(description="CDMC Crucible: notes on the timeline (the user's, or yours): what should change there. "
                          "action list, add {text, start, end (a range; leave out for a point), track (leave out: the whole mix)}, "
                          "done {note} once you've dealt with it, reopen {note}, remove {note}.")
    @_blocking
    def daw_notes(action: Literal["list", "add", "done", "reopen", "remove"] = "list", text: str | None = None,
                  start: float | None = None, end: float | None = None, track: str | None = None, note: str | None = None) -> dict:
        args = {k: v for k, v in {"text": text, "start": start, "end": end, "track": track, "note": note}.items() if v is not None}
        return _daw("notes", action=action, **args)

    @app.tool(description="CDMC Crucible: mix versions, whole snapshots of the session kept in it. action=save (name), load "
                          "(name; switches the session to it), delete, list. Make two or three takes (e.g. \"drier\", "
                          "\"wetter\") as versions so the user can pick by ear; tell them the names.")
    @_blocking
    def daw_versions(action: Literal["list", "save", "load", "delete"] = "list", name: str | None = None) -> dict:
        return _daw("versions", action=action, name=name)

    @app.tool(description="CDMC Crucible: a new empty (untitled) session, open a .crucible project or older .cdsession file, or "
                          "save (path optional once it has a file). For projects use daw_projects. "
                          "Ask before new or open if the session has unsaved changes (daw_session 'saved').")
    @_blocking
    def daw_file(action: Literal["new", "open", "save"], path: str | None = None) -> dict:
        if action == "open" and not path:
            raise ValueError("give the path of a .crucible or .cdsession to open")
        return _daw(action, path=path)

    @app.tool(description="CDMC Crucible projects. A project is a folder: <Name>/<Name>.crucible, Audio/ (the stems, copied in), "
                          "References/, Bounces/ (exports and daw_render output). action=list (the Projects screen: name, path, "
                          "changed, tracks, last export, and the default location), new (name, location optional, copy_audio "
                          "default true; makes the folder and opens it empty: then daw_add_stems), open (name or path from the list), "
                          "save_as (name, location: turns the open session into a project, copying its stems and references in). "
                          "Ask the user for the name and where to keep it before new or save_as; ask before open if there are "
                          "unsaved changes.")
    @_blocking
    def daw_projects(action: Literal["list", "new", "open", "save_as"] = "list", name: str | None = None,
                     location: str | None = None, copy_audio: bool = True, path: str | None = None) -> dict:
        if action == "list":
            return _daw("projects")
        if action == "open":
            if not (name or path):
                raise ValueError("give the project's name (from action=list) or its path")
            return _daw("open-project", name=name or path)
        if not name:
            raise ValueError("give the project a name")
        if action == "new":
            return _daw("new-project", name=name, location=location, copy_audio=copy_audio)
        return _daw("save-as-project", name=name, location=location)

    @app.tool(description="Analyze a folder of stems: each stem's loudness and peak, its level relative to the sum, its main frequency band, and which stems compete in the same band.")
    @_blocking
    def analyze_stems(folder: str) -> dict:
        return analysis.analyze_stems(folder)

    return app


def main() -> None:
    global cd, mcp_server
    cd = cdlink.CDLink()
    cd.start()
    mcp_server = build_server()
    try:
        mcp_server.run("stdio")
    finally:
        cd.stop()


if __name__ == "__main__":
    main()

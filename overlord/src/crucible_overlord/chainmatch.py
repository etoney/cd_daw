"""Fill CDMC Crucible's track chains so the mix moves toward a reference song.

plan() turns measurements (the mix, the reference, each track alone) into DAW commands, each with
the reason a person would give. Nothing here talks to the DAW: server.daw_fill_chains renders,
measures, calls plan(), and sends the result as one batch, so every change lands in the DAW's
CHANGES panel to be kept or rejected on its own.

Moves are deliberately partial (about 70% of a difference, at most 6 dB per pass): render, compare
and run it again, and the moves shrink as the mix closes in on the reference.
"""
from __future__ import annotations
import re

import tempfile
from pathlib import Path
from typing import Callable

from . import analysis
from .analysis import BAND_HINTS

# A sensible starting chain for each kind of track (type, settings, mix). Only effects a track doesn't
# already have are added; existing effects are adjusted, never duplicated.
ROLE_BASE: dict[str, list[tuple[str, dict, float]]] = {
    "Lead Vocal": [("eq", {"highpass_hz": 90}, 1.0),
                   ("leveler", {"sections": 1, "range_db": 6, "speed": 0.5, "gate_db": -50}, 1.0),
                   ("compressor", {"threshold_db": -22, "ratio": 3, "attack_ms": 5, "release_ms": 120}, 1.0),
                   ("de-esser", {"freq_hz": 5500, "amount_db": 6, "threshold_db": -10}, 1.0),
                   ("resonance", {"depth_db": 3, "low_hz": 800, "high_hz": 6000}, 1.0),
                   ("reverb", {"space": 8, "size": 0.29, "sync": 1, "predelay_ms": 40, "lowcut_hz": 300, "highcut_hz": 8000, "width": 0.6, "duck": 0.35}, 0.10)],
    "Backing Vocal": [("eq", {"highpass_hz": 120}, 1.0),
                      ("leveler", {"sections": 1, "range_db": 3, "speed": 0.4, "gate_db": -50}, 1.0),
                      ("compressor", {"threshold_db": -22, "ratio": 4, "attack_ms": 5, "release_ms": 120}, 1.0),
                      ("de-esser", {"freq_hz": 5500, "amount_db": 8, "threshold_db": -12}, 1.0),
                      ("reverb", {"space": 13, "size": 0.365, "sync": 1, "predelay_ms": 20, "lowcut_hz": 300, "highcut_hz": 7000, "width": 0.7}, 0.16)],
    "Lead Guitar": [("deadair", {"release": 0.25}, 1.0),
                    ("eq", {"highpass_hz": 90, "lowpass_hz": 12000}, 1.0),
                    ("leveler", {"sections": 1, "range_db": 5, "speed": 0.3, "gate_db": -45}, 1.0),
                    ("resonance", {"depth_db": 4, "low_hz": 1500, "high_hz": 8000}, 1.0),
                    ("delay", {"mode": 1, "sync": 6, "time_ms": 375, "feedback": 0.25, "tone_hz": 4500}, 0.12),
                    ("reverb", {"space": 14, "size": 0.336, "sync": 1, "predelay_ms": 25, "lowcut_hz": 300, "highcut_hz": 7000, "width": 0.6}, 0.08)],
    "Rhythm Guitar": [("deadair", {"release": 0.6}, 1.0),
                      ("eq", {"highpass_hz": 80, "lowpass_hz": 13000}, 1.0),
                      ("resonance", {"depth_db": 4, "low_hz": 1500, "high_hz": 8000}, 1.0)],
    "Acoustic Guitar": [("eq", {"highpass_hz": 80}, 1.0),
                        ("compressor", {"threshold_db": -21, "ratio": 3, "attack_ms": 10, "release_ms": 150}, 1.0),
                        ("resonance", {"depth_db": 3, "low_hz": 200, "high_hz": 6000}, 1.0)],
    "Bass": [("eq", {"highpass_hz": 35}, 1.0),
             ("multiband", {"low_hz": 120, "high_hz": 2500, "low_threshold_db": -22, "low_ratio": 3}, 1.0),
             ("compressor", {"threshold_db": -21, "ratio": 4, "attack_ms": 20, "release_ms": 150}, 1.0)],
    "Kick": [("eq", {"highpass_hz": 30}, 1.0),
             ("transient", {"attack_db": 3, "sustain_db": -2}, 1.0),
             ("compressor", {"threshold_db": -16, "ratio": 4, "attack_ms": 15, "release_ms": 100}, 1.0)],
    "Snare": [("eq", {"highpass_hz": 80}, 1.0),
              ("transient", {"attack_db": 3, "sustain_db": 0}, 1.0),
              ("compressor", {"threshold_db": -16, "ratio": 4, "attack_ms": 10, "release_ms": 120}, 1.0),
              ("reverb", {"space": 9, "size": 0.202, "sync": 1, "predelay_ms": 10, "lowcut_hz": 350, "width": 0.6}, 0.08)],
    "Toms": [("eq", {"highpass_hz": 60}, 1.0)],
    "Overheads": [("eq", {"highpass_hz": 200}, 1.0)],
    "Room": [("compressor", {"threshold_db": -24, "ratio": 6, "attack_ms": 10, "release_ms": 200}, 1.0)],
    "Drums": [("eq", {"highpass_hz": 30}, 1.0),
              ("compressor", {"threshold_db": -18, "ratio": 3, "attack_ms": 15, "release_ms": 120}, 1.0)],
    "Percussion": [("eq", {"highpass_hz": 150}, 1.0)],
    "Keys": [("eq", {"highpass_hz": 60}, 1.0)],
    "Piano": [("eq", {"highpass_hz": 50}, 1.0)],
    "Synth": [("eq", {"highpass_hz": 50}, 1.0)],
    "Strings": [("eq", {"highpass_hz": 60}, 1.0), ("reverb", {"space": 14, "size": 0.421, "sync": 1, "predelay_ms": 20, "highcut_hz": 8000, "width": 0.7}, 0.15)],
}

# Which EQ control moves each band: (setting for the gain, settings that place it)
BAND_EQ: dict[str, tuple[str, dict]] = {
    "sub": ("low_db", {"low_hz": 60}),
    "bass": ("low_db", {"low_hz": 120}),
    "low_mids": ("mid1_db", {"mid1_hz": 300, "mid1_q": 1.0}),
    "mids": ("mid1_db", {"mid1_hz": 1000, "mid1_q": 0.8}),
    "upper_mids": ("mid2_db", {"mid2_hz": 3000, "mid2_q": 1.0}),
    "presence": ("mid2_db", {"mid2_hz": 5500, "mid2_q": 1.0}),
    "air": ("high_db", {"high_hz": 10000}),
}

STAGED_DB = -18.0   # where gain staging puts every stem (RMS of the parts that play), so where compressors are set from
# per role: the threshold (dB) and ratio that catch the peaks of a stem gain staged to STAGED_DB
COMP_ANCHOR: dict[str, tuple[float, float]] = {
    "Lead Vocal": (-22.0, 3.0), "Backing Vocal": (-22.0, 4.0), "Acoustic Guitar": (-21.0, 3.0), "Bass": (-21.0, 4.0),
    "Kick": (-16.0, 4.0), "Snare": (-16.0, 4.0), "Drums": (-18.0, 3.0), "Room": (-24.0, 6.0),
}
DYNAMIC_ROLES = {"Lead Vocal", "Backing Vocal", "Bass", "Kick", "Snare", "Drums", "Acoustic Guitar"}
TONE_STEP = 0.7         # share of a tonal difference fixed in one pass
MAX_MOVE_DB = 6.0       # largest EQ move in one pass
MIN_BAND_DIFF_DB = 1.5  # smaller differences are left alone


def _clamp(v: float, lo: float, hi: float) -> float:
    return max(lo, min(hi, v))


def _r(v: float, n: int = 1) -> float:
    return round(float(v), n)


_DI = re.compile(r"(?:^|[^A-Za-z]|(?<=[a-z]))DI(?![A-Za-z])")


def is_di(name: str) -> bool:
    """A DI track by its name: "23_BassDI", "Gtr DI", "DI Bass", "bass_di"."""
    return bool(_DI.search(name or "") or re.search(r"(?:^|[^A-Za-z])di(?![A-Za-z])", name or ""))


_DOUBLE = re.compile(r"(?i)(dt\d*|dbl|double|dub|harm|alt|take ?\d|copy)(?![a-z])")


def _clip_len(t: dict) -> float:
    return sum(float(c.get("length", 0)) for c in t.get("clips") or [])


def _main(tracks: list[dict], role: str) -> dict | None:
    """The main track of a role: not a double ("LeadVox2DT1", "Vox Dbl"), then the one that plays longest."""
    cands = [t for t in tracks if t.get("role") == role]
    if not cands:
        return None
    return sorted(cands, key=lambda t: (bool(_DOUBLE.search(t.get("name", ""))), -_clip_len(t)))[0]


def _chain(track: dict) -> list[dict]:
    return track.get("chain") or []


def _has(track: dict, kind: str) -> dict | None:
    for e in _chain(track):
        if e.get("type") == kind:
            return e
    return None


def plan(session: dict, mix: dict, ref: dict, tracks: dict[str, dict]) -> dict:
    """session: the DAW's session. mix / ref: analysis.analyze() reports (with their "_spectrum").
    tracks: track name -> analyze() report of that track alone. Returns {"changes": [...], "summary": [...]}.
    Every change is a DAW command with a "reason"."""
    changes: list[dict] = []
    summary: list[str] = []
    # DI tracks are a recording source (re-amp or reference), never part of the mix: muted, and left out of everything
    for t in session.get("tracks", []):
        if is_di(t.get("name", "")) and not t.get("mute"):
            changes.append({"command": "set-track", "track": t["name"], "mute": True,
                            "reason": f"{t['name']} is a DI (the dry recording before the amp): it's muted, so it isn't part of the mix."})
    if any(is_di(t.get("name", "")) for t in session.get("tracks", [])):
        summary.append("DI tracks are muted and left out of the mix.")
    heard = [t for t in session.get("tracks", []) if t.get("heard", True) and not is_di(t.get("name", ""))]
    pending_eq: dict[str, dict] = {}       # track name -> eq settings to add with its new EQ

    # 0a. phase: close drum mics lined up with the overheads before anything else (they share a source)
    overheads = [t for t in heard if t.get("role") == "Overheads"]
    if overheads and not session.get("_aligned"):
        for t in heard:
            if t.get("role") in ("Kick", "Snare", "Toms", "Room"):
                changes.append({"command": "align", "track": t["name"], "to": overheads[0]["name"],
                                "reason": f"{t['name']} and {overheads[0]['name']} pick up the same drums; lined up in time and "
                                          "polarity they add up instead of cancelling."})

    # 0b. gain staging first: every stem reaches its chain at the same level, so the compressors (and the
    #    other level-driven effects) respond as they're set. The DAW measures each stem and sets its trim.
    unstaged = [t["name"] for t in heard if t.get("trim_db") is None]
    if unstaged:
        changes.append({"command": "gain-stage", "tracks": unstaged,
                        "reason": "Gain staging before any processing: each stem's input trim brings it to -18 dBFS "
                                  "(peaks under -6) so every compressor is hit evenly; the faders take it back so the balance holds."})
        summary.append(f"Gain staged {len(unstaged)} track{'s' if len(unstaged) != 1 else ''} to -18 dBFS before the chains.")

    # 0c. the master keeps the low end in mono (kick and bass solid in the centre)
    master = session.get("master") or {}
    if heard and not any(e.get("type") == "width" for e in master.get("chain") or []):
        changes.append({"command": "add-effect", "track": "master", "type": "width", "settings": {"width": 100, "mono_below_hz": 120},
                        "reason": "Keeps everything below 120 Hz in mono on the master, so the kick and bass stay solid in the centre "
                                  "(and nothing low cancels when the mix is played in mono)."})

    # 1. starting chains for what's on each track
    for t in heard:
        role = t.get("role") or "Other"
        for kind, settings, mix_amt in ROLE_BASE.get(role, []):
            if _has(t, kind):
                continue
            step = {"command": "add-effect", "track": t["name"], "type": kind, "settings": dict(settings), "mix": mix_amt,
                    "reason": f"A {role.lower()} usually starts with a {kind} here; it's set as a starting point and tuned below."}
            changes.append(step)
            if kind == "eq":
                pending_eq[t["name"]] = step["settings"]
            t.setdefault("chain", []).append({"type": kind, "settings": dict(settings), "mix": mix_amt, "_new": True})

    # 2. tone: each band that's off moves on the tracks that carry most of it
    ms = mix["_spectrum"]["band_share_db"]
    rs = ref["_spectrum"]["band_share_db"]
    per_track_eq: dict[str, dict[str, tuple[float, str, str]]] = {}   # track -> eq gain setting -> (move, band, reason)
    for band, hint in BAND_HINTS.items():
        a, b = ms.get(band), rs.get(band)
        if a is None or b is None:
            continue
        d = a - b
        if abs(d) < MIN_BAND_DIFF_DB:
            continue
        powers = []
        for t in heard:
            rep = tracks.get(t["name"])
            if rep:
                lvl = rep["_spectrum"]["band_level_db"].get(band)
                if lvl is not None and lvl > -120:
                    powers.append((10 ** (lvl / 10), t))
        if not powers:
            continue
        powers.sort(key=lambda p: -p[0])
        total = sum(p for p, _ in powers)
        picked, covered = [], 0.0
        for p, t in powers[:2]:
            picked.append(t)
            covered += p
            if covered >= 0.6 * total:
                break
        move = _clamp(-d * TONE_STEP, -MAX_MOVE_DB, MAX_MOVE_DB)
        more = "more" if d > 0 else "less"
        gain_key, placement = BAND_EQ[band]
        for t in picked:
            reason = (f"The mix has {_r(abs(d))} dB {more} {band.replace('_', ' ')} than the reference ({hint}); "
                      f"{t['name']} carries most of it, so {'cut' if move < 0 else 'boost'} {_r(abs(move))} dB there.")
            slots = per_track_eq.setdefault(t["name"], {})
            if gain_key not in slots or abs(move) > abs(slots[gain_key][0]):
                slots[gain_key] = (move, band, reason)
        summary.append(f"{band}: {_r(d)} dB vs the reference")

    for name, slots in per_track_eq.items():
        t = next(x for x in heard if x["name"] == name)
        eq = _has(t, "eq")
        for gain_key, (move, band, reason) in slots.items():
            placement = BAND_EQ[band][1]
            current = float((eq or {}).get("settings", {}).get(gain_key, 0.0))
            settings = {gain_key: _r(_clamp(current + move, -12, 12))}
            settings.update(placement)
            if name in pending_eq:          # its EQ is being added in this plan: put the move in the same step
                pending_eq[name].update(settings)
                for c in changes:
                    if c["command"] == "add-effect" and c["track"] == name and c["type"] == "eq":
                        c["reason"] += " " + reason
            else:
                changes.append({"command": "set-effect", "track": name, "effect": "eq", "settings": settings, "reason": reason})

    # 3. dynamics: how much the mix swings against the reference
    pm = (mix.get("dynamics") or {}).get("peak_to_loudness_ratio_db")
    pr = (ref.get("dynamics") or {}).get("peak_to_loudness_ratio_db")
    if pm is not None and pr is not None and abs(pm - pr) >= 2.0:
        d = pm - pr
        summary.append(f"dynamics: {_r(d)} dB {'more' if d > 0 else 'less'} peak-to-loudness than the reference")
        for t in heard:
            if (t.get("role") or "") not in DYNAMIC_ROLES:
                continue
            comp = _has(t, "compressor")
            if comp is None:
                continue
            s = comp.get("settings", {})
            role = t.get("role") or ""
            anchor, base = COMP_ANCHOR.get(role, (STAGED_DB - 4, 3.0))
            # set from the gain-staged level every time, never from the current setting, so passes don't stack up
            if d > 0:
                new = {"threshold_db": _r(anchor - min(4.0, d / 2)), "ratio": _r(min(6.0, base + min(2.0, d / 3)))}
                why = (f"The mix peaks {_r(d)} dB further above its loudness than the reference does. {t['name']} reaches its "
                       f"compressor at about {STAGED_DB:.0f} dBFS (gain staged), so a threshold of {new['threshold_db']} dB at "
                       f"{new['ratio']}:1 catches its peaks and evens it out without squashing it.")
            else:
                new = {"threshold_db": _r(anchor + min(4.0, -d / 2)), "ratio": _r(max(1.5, base - min(2.0, -d / 3)))}
                why = (f"The mix is {_r(-d)} dB more squashed than the reference; {t['name']}'s compressor starts higher "
                       f"({new['threshold_db']} dB at {new['ratio']}:1, against its {STAGED_DB:.0f} dBFS gain-staged level) to give back punch.")
            if not comp.get("_new") and abs(float(s.get("threshold_db", 0)) - new["threshold_db"]) < 0.5 \
                    and abs(float(s.get("ratio", 0)) - new["ratio"]) < 0.25:
                continue   # already where it should be
            if comp.get("_new"):
                for c in changes:
                    if c["command"] == "add-effect" and c["track"] == t["name"] and c["type"] == "compressor":
                        c["settings"].update(new)
                        c["reason"] += " " + why
            else:
                changes.append({"command": "set-effect", "track": t["name"], "effect": "compressor", "settings": new, "reason": why})

    # 4. width: rhythm guitars in the middle when the reference is wide
    sm = (mix.get("stereo") or {}).get("side_to_mid_db")
    sr = (ref.get("stereo") or {}).get("side_to_mid_db")
    if sm is not None and sr is not None and sr - sm >= 3.0:
        gtrs = [t for t in heard if t.get("role") == "Rhythm Guitar" and abs(float(t.get("pan", 0))) < 0.05]
        if len(gtrs) >= 2:
            for i, t in enumerate(gtrs[:2]):
                n = t["name"].lower()
                side = -0.8 if (" r" not in n and "right" not in n and (i == 0 or " l" in n or "left" in n)) else 0.8
                changes.append({"command": "set-track", "track": t["name"], "pan": side,
                                "reason": f"The reference is {_r(sr - sm)} dB wider; double-tracked rhythm guitars panned "
                                          f"{'left' if side < 0 else 'right'} open the mix up."})
            summary.append(f"width: {_r(sm - sr)} dB narrower than the reference")

    # 5. room for the lead vocal, and the bass under the kick (keyed effects: they only act while the key track is busy)
    lead = _main(heard, "Lead Vocal")
    kick = _main(heard, "Kick")
    for t in heard:
        role = t.get("role") or ""
        if lead is not None and role in ("Rhythm Guitar", "Lead Guitar", "Acoustic Guitar", "Keys", "Piano", "Synth") and not _has(t, "dynamic-eq"):
            changes.append({"command": "add-effect", "track": t["name"], "type": "dynamic-eq", "key": lead["name"],
                            "settings": {"band1_hz": 2500, "band1_db": 4, "band1_q": 1.2, "band2_hz": 1000, "band2_db": 2, "band2_q": 1.0,
                                         "threshold_db": -45, "attack_ms": 5, "release_ms": 150},
                            "reason": f"Makes room for {lead['name']}: {t['name']} dips up to 4 dB around 2.5 kHz (and 2 dB at 1 kHz) "
                                      f"only while the vocal sings there, and gets it back in between."})
        if kick is not None and role == "Bass" and not _has(t, "ducker"):
            changes.append({"command": "add-effect", "track": t["name"], "type": "ducker", "key": kick["name"],
                            "settings": {"depth_db": 5, "crossover_hz": 150, "threshold_db": -30, "attack_ms": 1, "release_ms": 90},
                            "reason": f"Bass ducking: {t['name']}'s low end (below 150 Hz) dips up to 5 dB on each {kick['name']} hit, "
                                      f"so the kick punches through and the low end stays clear."})

    lm = (mix.get("loudness") or {}).get("integrated_lufs")
    lr = (ref.get("loudness") or {}).get("integrated_lufs")
    if lm is not None and lr is not None and abs(lm - lr) >= 1:
        summary.append(f"loudness: the mix is {_r(abs(lm - lr))} LU {'quieter' if lm < lr else 'louder'} than the reference "
                       f"(the chains don't chase loudness; that's for the master)")
    if not changes:
        summary.append("the mix is already close to the reference in tone, dynamics and width")
    else:
        # last: the mix ends with its true peak at -6 dBFS, headroom for a mastering chain later
        changes.append({"command": "headroom", "peak_db": -6,
                        "reason": "The end of the mix: the master level set so the true peak lands at -6 dBFS, headroom for mastering."})
        summary.append("the mix ends at -6 dBFS true peak (headroom for mastering)")
    return {"changes": changes, "summary": summary}


def fill(run: Callable[..., dict], reference_path: str | None = None, apply: bool = False) -> dict:
    """Render the mix and each heard track, measure them and the reference, and plan (and optionally apply)
    the chain changes. run(command, **args) runs one DAW command (Overlord's link, or a test's)."""
    session = run("session")
    ref = reference_path or session.get("active_reference")
    if not ref:
        raise ValueError("the session has no reference song: add one with daw_references, or give reference_path")
    if not session.get("tracks"):
        raise ValueError("the session is empty: add stems first")
    tmp = Path(tempfile.mkdtemp(prefix="cd_fill_"))

    def measure(path: str) -> dict:
        a, rate = analysis.read_audio(path)
        return analysis.analyze(a, rate)

    mix = measure(run("render", path=str(tmp / "mix.wav"), bits=32)["path"])
    ref_rep = measure(ref)
    tracks = {}
    for t in session["tracks"]:
        if t.get("heard", True):
            tracks[t["name"]] = measure(run("render", path=str(tmp / f"track{t['number']}.wav"), bits=32, track=t["id"])["path"])
    for f in tmp.glob("*.wav"):
        f.unlink(missing_ok=True)
    result = plan(session, mix, ref_rep, tracks)
    result["reference"] = ref
    if apply and result["changes"]:
        before = run("session").get("pending_changes") or 0
        done = run("batch", steps=result["changes"])
        # gain staging makes one change per trim and fader, so count what the DAW recorded
        result["applied"] = ((done.get("session") or {}).get("pending_changes") or 0) - before
        result["pending_changes"] = (done.get("session") or {}).get("pending_changes")
    return result

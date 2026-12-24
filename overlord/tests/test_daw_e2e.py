"""CDMC Crucible, end to end: Overlord's real link client runs the real DAW engine (cd_daw's
`DawTests --serve`, the DAW with no window) over Castle Danger Link, the way Claude does.

Needs that binary: set CD_DAW_TESTS to its path (cd_daw's CI does). Skipped otherwise.
Uses the real link port, so nothing else may be using it.
"""
import os
import subprocess
import time
from pathlib import Path

import numpy as np
import pytest

from crucible_overlord import analysis
from crucible_overlord.audio_io import read_audio, write_wav
from crucible_overlord.cdlink import PORT, CDLink

EXE = os.environ.get("CD_DAW_TESTS")
pytestmark = pytest.mark.skipif(not EXE or not Path(EXE).exists(), reason="set CD_DAW_TESTS to cd_daw's DawTests")

SR = 44100


def _click_wav(path: Path, at: float, amp: float, seconds: float = 2.0) -> Path:
    x = np.zeros(int(seconds * SR), dtype=np.float32)
    x[int(at * SR)] = amp
    write_wav(path, x.reshape(-1, 1), SR)
    return path


def _clicks(path: str, thr: float = 0.05) -> list[float]:
    x, sr = read_audio(path)
    idx = np.flatnonzero(np.abs(x).max(axis=1) > thr)
    out: list[float] = []
    for i in idx:
        if not out or i / sr - out[-1] > 0.005:
            out.append(i / sr)
    return out


@pytest.fixture
def daw():
    p = subprocess.Popen([EXE, "--serve", "240"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    end = time.time() + 60
    while time.time() < end:
        line = p.stdout.readline()
        if not line:
            break
        if line.strip() == "READY":
            break
    link = CDLink(PORT)
    link.start()
    try:
        link.daw_peer(wait=15.0)
        yield link
    finally:
        link.stop()
        p.kill()
        p.wait(10)


def test_claude_builds_and_mixes_a_session(daw, tmp_path):
    stems = tmp_path / "stems"
    stems.mkdir()
    _click_wav(stems / "Kick.wav", 0.5, 0.8)
    _click_wav(stems / "Snare.wav", 0.5, 0.8)
    (stems / "readme.txt").write_text("not audio")

    r = daw.daw_command("add-stems", paths=[str(stems)])
    names = [t["name"] for t in r["session"]["tracks"]]
    assert names == ["Kick", "Snare"]
    assert all(t["clips"][0]["start"] == 0 for t in r["session"]["tracks"])
    assert daw.daw is not None and daw.daw.extra.get("tracks") in (0, 2)   # the DAW's status reaches Overlord

    # line up: the snare 250 ms late, then a level and a pan, as one undo step
    r = daw.daw_command("batch", steps=[
        {"command": "move-clip", "clip": "Snare", "start": 0.25},
        {"command": "set-track", "track": "Kick", "volume_db": -6.0},
        {"command": "set-track", "track": 2, "pan": 0.5},
    ])
    kick, snare = r["session"]["tracks"]
    assert snare["clips"][0]["start"] == 0.25 and abs(kick["volume_db"] + 6) < 0.01 and abs(snare["pan"] - 0.5) < 0.01

    out = tmp_path / "mix.wav"
    r = daw.daw_command("render", path=str(out), bits=32)
    assert Path(r["path"]).exists() and r["peak_db"] < 0
    c = _clicks(r["path"])
    assert len(c) == 2 and abs(c[0] - 0.5) < 0.001 and abs(c[1] - 0.75) < 0.001
    info = analysis.analyze_file(r["path"])          # Overlord's own measurements work on the DAW's render
    assert info

    # undo takes back the whole batch
    r = daw.daw_command("undo")
    kick, snare = r["session"]["tracks"]
    assert snare["clips"][0]["start"] == 0 and abs(kick["volume_db"]) < 0.01 and abs(snare["pan"]) < 0.01
    r = daw.daw_command("render", path=str(tmp_path / "mix2.wav"), bits=32)
    c = _clicks(r["path"])
    assert len(c) == 1 and abs(c[0] - 0.5) < 0.001

    # a chain on the kick: EQ then compressor, settings and mix, as one step; the roles came from the names
    types = daw.daw_command("effect-types")
    assert {t["type"] for t in types["types"]} >= {"eq", "compressor", "reverb", "delay"} and "Kick" in types["roles"]
    r = daw.daw_command("batch", steps=[
        {"command": "add-effect", "track": "Kick", "type": "eq", "settings": {"low_db": 3, "low_hz": 80}},
        {"command": "add-effect", "track": "Kick", "type": "compressor", "settings": {"threshold_db": -20}, "mix": 0.5},
        {"command": "set-track", "track": "Snare", "role": "Snare"},
    ])
    kick = r["session"]["tracks"][0]
    assert kick["role"] == "Kick" and [e["type"] for e in kick["chain"]] == ["eq", "compressor"]
    assert kick["chain"][0]["settings"]["low_db"] == 3 and kick["chain"][1]["mix"] == 0.5
    r = daw.daw_command("render", path=str(tmp_path / "mix3.wav"), bits=32)
    assert Path(r["path"]).exists()
    r = daw.daw_command("undo")
    assert r["session"]["tracks"][0]["chain"] == []

    # the lock: a command that isn't signed is answered with why, and not run
    daw.send({"type": "daw-command", "request": "plain", "command": "new", "args": {}}, to=daw.daw_peer().id)
    end = time.time() + 5
    while "plain" not in daw.daw_replies and time.time() < end:
        time.sleep(0.05)
    assert not daw.daw_replies["plain"]["ok"] and "signed" in daw.daw_replies["plain"]["error"]
    assert len(daw.daw_command("session")["tracks"]) == 2
    # the short answers (what Overlord's tools ask for): an edit gives back only what it changed...
    r = daw.daw_command("set-track", track="Snare", volume_db=-4, brief=True)
    assert [t["name"] for t in r["session"]["tracks"]] == ["Snare"]
    daw.daw_command("undo", brief=True)
    # ...and asking shortly changes nothing about what's done: a change is still taken back in full, settings that
    # were at their default included (the short view leaves those out)
    r = daw.daw_command("add-effect", track="Kick", type="eq", brief=True)
    assert "settings" not in r["session"]["tracks"][0]["chain"][0]
    daw.daw_command("set-effect", track="Kick", effect="eq", settings={"low_db": 4, "mid1_db": -3}, reason="try", brief=True)
    last = daw.daw_command("changes", brief=True)["changes"][-1]
    assert "low_db 4" in last["what"] and "brief" not in last["what"]
    r = daw.daw_command("reject", change=str(last["id"]), brief=True)
    assert r["rejected"] == 1 and "changes" not in r
    eq = daw.daw_command("session")["tracks"][0]["chain"][0]
    assert eq["settings"]["low_db"] == 0 and eq["settings"]["mid1_db"] == 0 and eq["on"] is True
    brief = daw.daw_command("session", brief=True)
    assert "note" in brief and "file" not in brief["tracks"][0]["clips"][0] and "heard" not in brief["tracks"][0]
    assert isinstance(daw.daw_command("effect-types", brief=True)["types"][0]["settings"], dict)
    daw.daw_command("remove-effect", track="Kick", effect="eq", brief=True)

    # step 2: a reference, Claude fills the chains toward it, the user keeps one change and rejects another
    from crucible_overlord import chainmatch
    ref = tmp_path / "Reference.wav"
    t = np.arange(int(3 * SR)) / SR
    write_wav(ref, (0.5 * np.sin(2 * np.pi * 3000 * t)).astype(np.float32).reshape(-1, 1), SR)   # all upper mids
    r = daw.daw_command("references", action="add", path=str(ref))
    assert r["active"] == str(ref)
    run = lambda c, **a: daw.daw_command(c, timeout=600, **a)
    daw.daw_command("keep", change="all")                              # what came before is settled
    planned = chainmatch.fill(run)
    assert planned["changes"] and all(c.get("reason") for c in planned["changes"])
    assert daw.daw_command("session")["pending_changes"] == 0          # a plan changes nothing by itself
    applied = chainmatch.fill(run, apply=True)
    ch = daw.daw_command("changes")
    assert ch["pending"] == applied["applied"] > 0
    first, last = ch["changes"][-applied["applied"]], ch["changes"][-1]
    daw.daw_command("keep", change=str(first["id"]))
    r = daw.daw_command("reject", change=str(last["id"]))
    statuses = {c["id"]: c["status"] for c in r["changes"]}
    assert statuses[first["id"]] == "kept" and statuses[last["id"]] == "rejected"
    r = daw.daw_command("render", path=str(tmp_path / "after.wav"), bits=32)
    assert Path(r["path"]).exists()
    daw.daw_command("versions", action="save", name="filled")
    daw.daw_command("keep", change="all")
    assert daw.daw_command("versions")["versions"] == ["filled"]

    # mistakes come back as reasons Claude can act on
    with pytest.raises(RuntimeError, match="no clip"):
        daw.daw_command("move-clip", clip="Bass", start=1)
    with pytest.raises(RuntimeError, match="there are 2"):
        daw.daw_command("set-track", track=7, mute=True)

    # save, start over, open
    r = daw.daw_command("save", path=str(tmp_path / "Song"))
    assert r["path"].endswith(".cdsession")
    assert daw.daw_command("new")["tracks"] == []
    r = daw.daw_command("open", path=r["path"])
    assert [t["name"] for t in r["tracks"]] == ["Kick", "Snare"]


def test_claude_acts_on_sections_notes_and_folders(daw, tmp_path):
    stems = tmp_path / "stems"
    stems.mkdir()
    _click_wav(stems / "Kick.wav", 0.5, 0.8, seconds=4.0)
    _click_wav(stems / "Lead Vox.wav", 1.5, 0.8, seconds=4.0)
    daw.daw_command("add-stems", paths=[str(stems)])

    # the user's sections and a note, as Claude finds them in the session
    daw.daw_command("sections", action="add", name="Verse", start=0.0, end=1.0)
    r = daw.daw_command("sections", action="add", name="Chorus", start=1.0, end=2.5, directions="more reverb on the vocal")
    assert [s["name"] for s in r["sections"]] == ["Verse", "Chorus"]
    r = daw.daw_command("notes", action="add", text="vocal too dry here", start=1.4, end=2.0, track="Lead Vox")
    note = r["notes"][0]["id"]
    s = daw.daw_command("session")
    assert s["sections"][1]["directions"] == "more reverb on the vocal" and s["notes"][0]["track"] == "Lead Vox"

    # Claude acts: a reverb on the vocal in the chorus only, the tracks into folders, the drums down; then the note is done
    r = daw.daw_command("batch", steps=[
        {"command": "add-effect", "track": "Lead Vox", "type": "reverb", "mix": 0.5, "section": "Chorus",
         "reason": "The chorus directions ask for more reverb on the vocal"},
        {"command": "folders", "action": "group"},
        {"command": "set-folder", "folder": "Drums", "change_db": -2.0},
    ])
    vox = next(t for t in r["session"]["tracks"] if t["name"] == "Lead Vox")
    assert vox["chain"][-1]["type"] == "reverb" and vox["chain"][-1]["section"] == [{"start": 1.0, "end": 2.5}]
    assert vox["folder"] == "Lead Vocals"
    assert {f["name"]: f["volume_db"] for f in r["session"]["folders"]} == {"Drums": -2.0, "Lead Vocals": 0.0}
    r = daw.daw_command("notes", action="done", note=note)
    assert r["notes"][0]["done"] is True

    # a review: the context for where the mix is, the findings posted back into Crucible
    ctx = daw.daw_command("review", stage="before_mix", timeout=120.0)
    assert ctx["stage"] == "before_mix" and len(ctx["checklist"]) >= 4 and ctx["session"]["sections"]
    r = daw.daw_command("review", action="post", stage="before_mix", summary="The setup is fine.",
                        findings=[{"kind": "suggestion", "text": "add a reference song"}])
    assert r["posted"] == 1

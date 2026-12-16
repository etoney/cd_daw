"""chainmatch.plan: from measurements to DAW changes, each with a reason."""
from crucible_overlord import chainmatch

BANDS = ["sub", "bass", "low_mids", "mids", "upper_mids", "presence", "air"]


def rep(shares, levels=None, plr=10.0, side=-12.0, lufs=-14.0):
    return {"_spectrum": {"band_share_db": dict(zip(BANDS, shares)),
                          "band_level_db": dict(zip(BANDS, levels or shares))},
            "dynamics": {"peak_to_loudness_ratio_db": plr}, "stereo": {"side_to_mid_db": side},
            "loudness": {"integrated_lufs": lufs}}


def track(name, role, chain=None, pan=0.0, n=1, trim=0.0):
    return {"number": n, "id": f"id{n}", "name": name, "role": role, "chain": chain or [], "pan": pan, "heard": True,
            "trim_db": trim}


def test_gain_staging_comes_first_for_stems_that_arent_staged():
    s = {"tracks": [track("Vox", "Lead Vocal", trim=None), track("Bass", "Bass", n=2)]}
    out = chainmatch.plan(s, rep(FLAT), rep(FLAT), {"Vox": rep(FLAT), "Bass": rep(FLAT)})
    first = out["changes"][0]
    assert first["command"] == "gain-stage" and first["tracks"] == ["Vox"] and "-18 dBFS" in first["reason"]
    assert not any(c["command"] == "gain-stage" for c in out["changes"][1:])


FLAT = [-12, -8, -9, -7, -10, -12, -16]


def test_starting_chains_from_roles_and_nothing_else_when_close():
    s = {"tracks": [track("Lead Vox", "Lead Vocal"), track("Bass Amp", "Bass", n=2)]}
    out = chainmatch.plan(s, rep(FLAT), rep(FLAT), {"Lead Vox": rep(FLAT), "Bass Amp": rep(FLAT)})
    kinds = [(c["track"], c["type"]) for c in out["changes"] if c["command"] == "add-effect" and c["track"] != "master"]
    assert kinds == [("Lead Vox", "eq"), ("Lead Vox", "leveler"), ("Lead Vox", "compressor"), ("Lead Vox", "de-esser"),
                     ("Lead Vox", "resonance"), ("Lead Vox", "reverb"), ("Bass Amp", "eq"), ("Bass Amp", "multiband"), ("Bass Amp", "compressor")]
    assert out["changes"][-1]["command"] == "headroom" and out["changes"][-1]["peak_db"] == -6
    assert all(c["reason"] for c in out["changes"])


def test_existing_effects_are_not_added_twice():
    s = {"tracks": [track("Bass", "Bass", chain=[{"type": "eq", "settings": {"low_db": 0}, "mix": 1}])]}
    out = chainmatch.plan(s, rep(FLAT), rep(FLAT), {"Bass": rep(FLAT)})
    assert [c["type"] for c in out["changes"] if c["command"] == "add-effect" and c["track"] != "master"] == ["multiband", "compressor"]


def test_too_much_bass_is_cut_on_the_track_that_carries_it():
    mix = FLAT.copy(); mix[1] += 4          # 4 dB more bass than the reference
    s = {"tracks": [track("Bass", "Bass", chain=[{"type": "eq", "settings": {"low_db": 1.0}}, {"type": "compressor", "settings": {}}]),
                    track("Vox", "Lead Vocal", n=2, chain=[{"type": "eq", "settings": {}}, {"type": "compressor", "settings": {}},
                                                            {"type": "reverb", "settings": {}}])]}
    tracks = {"Bass": rep(FLAT, levels=[-10, -3, -12, -20, -30, -40, -50]),
              "Vox": rep(FLAT, levels=[-60, -40, -15, -8, -10, -12, -20])}
    out = chainmatch.plan(s, rep(mix), rep(FLAT), tracks)
    eq = [c for c in out["changes"] if c["command"] == "set-effect" and c["effect"] == "eq"]
    assert len(eq) == 1 and eq[0]["track"] == "Bass"
    assert eq[0]["settings"]["low_db"] == round(1.0 - 4 * 0.7, 1) and eq[0]["settings"]["low_hz"] == 120
    assert "4.0 dB more bass" in eq[0]["reason"] and "Bass carries most of it" in eq[0]["reason"]


def test_a_new_eq_takes_the_move_in_the_same_step():
    mix = FLAT.copy(); mix[4] -= 3          # short of upper mids
    s = {"tracks": [track("Gtr", "Rhythm Guitar")]}
    out = chainmatch.plan(s, rep(mix), rep(FLAT), {"Gtr": rep(FLAT)})
    eqs = [c for c in out["changes"] if c.get("type") == "eq" or c.get("effect") == "eq"]
    assert len(eqs) == 1 and eqs[0]["command"] == "add-effect"
    assert eqs[0]["settings"]["mid2_db"] == 2.1 and eqs[0]["settings"]["highpass_hz"] == 80


def test_moves_are_capped():
    mix = FLAT.copy(); mix[6] += 15
    s = {"tracks": [track("OH", "Overheads", chain=[{"type": "eq", "settings": {}}])], "master": {"chain": [{"type": "width"}]}}
    out = chainmatch.plan(s, rep(mix), rep(FLAT), {"OH": rep(FLAT)})
    assert out["changes"][0]["settings"]["high_db"] == -6.0


def test_a_mix_that_swings_more_gets_more_compression():
    comp = {"type": "compressor", "settings": {"threshold_db": -18, "ratio": 3}}
    s = {"tracks": [track("Vox", "Lead Vocal", chain=[{"type": "eq"}, comp, {"type": "reverb"}]),
                    track("Gtr", "Rhythm Guitar", n=2, chain=[{"type": "eq"}])]}
    out = chainmatch.plan(s, rep(FLAT, plr=14), rep(FLAT, plr=9), {"Vox": rep(FLAT), "Gtr": rep(FLAT)})
    c = [x for x in out["changes"] if x.get("effect") == "compressor"]
    # from the gain-staged level (-18 dBFS): a lead vocal's anchor is -22 dB at 3:1; 5 dB more swing -> -24.5 dB at 4.7:1
    assert len(c) == 1 and c[0]["track"] == "Vox" and c[0]["settings"] == {"threshold_db": -24.5, "ratio": 4.7}
    assert "5.0 dB further" in c[0]["reason"] and "-18 dBFS" in c[0]["reason"]


def test_compression_never_stacks_up_and_stays_near_the_staged_level():
    """A compressor already pushed down to -32 dB (an earlier pass) is set back from the -18 dBFS staged level,
    and a second pass with the same measurements changes nothing."""
    comp = {"type": "compressor", "settings": {"threshold_db": -32, "ratio": 6}}
    s = {"tracks": [track("Vox", "Lead Vocal", chain=[{"type": "eq"}, {"type": "rider"}, comp, {"type": "de-esser"}, {"type": "resonance"}, {"type": "reverb"}])],
         "master": {"chain": [{"type": "width"}]}}
    out = chainmatch.plan(s, rep(FLAT, plr=16.7), rep(FLAT, plr=10), {"Vox": rep(FLAT)})
    c = [x for x in out["changes"] if x.get("effect") == "compressor"][0]
    assert -26.0 <= c["settings"]["threshold_db"] <= -22.0 and c["settings"]["ratio"] <= 6.0, c
    comp["settings"] = dict(c["settings"])
    again = chainmatch.plan(s, rep(FLAT, plr=16.7), rep(FLAT, plr=10), {"Vox": rep(FLAT)})
    assert not [x for x in again["changes"] if x.get("effect") == "compressor"]


def test_double_guitars_are_panned_when_the_reference_is_wider():
    s = {"tracks": [track("Gtr L", "Rhythm Guitar", chain=[{"type": "eq"}]), track("Gtr R", "Rhythm Guitar", n=2, chain=[{"type": "eq"}])]}
    out = chainmatch.plan(s, rep(FLAT, side=-20), rep(FLAT, side=-10), {"Gtr L": rep(FLAT), "Gtr R": rep(FLAT)})
    pans = {c["track"]: c["pan"] for c in out["changes"] if c["command"] == "set-track"}
    assert pans == {"Gtr L": -0.8, "Gtr R": 0.8}


def test_loudness_is_only_reported():
    s = {"tracks": [track("Gtr", "Rhythm Guitar", chain=[{"type": "deadair"}, {"type": "eq"}, {"type": "resonance"}])], "master": {"chain": [{"type": "width"}]}}
    out = chainmatch.plan(s, rep(FLAT, lufs=-20), rep(FLAT, lufs=-9), {"Gtr": rep(FLAT)})
    assert out["changes"] == [] and any("11.0 LU quieter" in x for x in out["summary"])


def test_the_master_keeps_the_low_end_mono_once():
    s = {"tracks": [track("Bass", "Bass", chain=[{"type": "eq"}, {"type": "multiband"}, {"type": "compressor"}])]}
    out = chainmatch.plan(s, rep(FLAT), rep(FLAT), {"Bass": rep(FLAT)})
    m = [c for c in out["changes"] if c.get("track") == "master"]
    assert len(m) == 1 and m[0]["type"] == "width" and m[0]["settings"]["mono_below_hz"] == 120
    s["master"] = {"chain": [{"type": "width"}]}
    assert not [c for c in chainmatch.plan(s, rep(FLAT), rep(FLAT), {"Bass": rep(FLAT)})["changes"] if c.get("track") == "master"]


def test_di_tracks_are_muted_and_left_out():
    assert all(chainmatch.is_di(n) for n in ("23_BassDI", "Gtr DI", "DI Bass", "bass_di", "Bass DI 2"))
    assert not any(chainmatch.is_di(n) for n in ("Diary Lead", "Dist Gtr", "Kick In", "Audio 1", "Radio"))
    s = {"tracks": [track("23_BassDI", "Bass"), track("24_BassAmp", "Bass", n=2), track("Old DI", "Bass", n=3)]}
    s["tracks"][2]["mute"] = True
    out = chainmatch.plan(s, rep(FLAT), rep(FLAT), {"24_BassAmp": rep(FLAT), "23_BassDI": rep(FLAT)})
    mutes = [c for c in out["changes"] if c["command"] == "set-track" and c.get("mute")]
    assert [m["track"] for m in mutes] == ["23_BassDI"]            # already-muted DIs are left as they are
    assert out["changes"][0] is mutes[0]                            # first, before anything else
    assert not [c for c in out["changes"] if c.get("track") in ("23_BassDI", "Old DI") and c is not mutes[0]]
    assert all("23_BassDI" not in c.get("tracks", []) for c in out["changes"])


def test_room_is_made_for_the_main_lead_not_a_double():
    def t(name, role, n, length):
        x = track(name, role, n=n); x["clips"] = [{"length": length}]; return x
    s = {"tracks": [t("40_LeadVox2DT2", "Lead Vocal", 1, 177), t("38_LeadVox2", "Lead Vocal", 2, 177),
                    t("35_LeadVox1", "Lead Vocal", 3, 67), t("25_ElecGtr", "Rhythm Guitar", 4, 174)],
         "master": {"chain": [{"type": "width"}]}}
    out = chainmatch.plan(s, rep(FLAT), rep(FLAT), {n["name"]: rep(FLAT) for n in s["tracks"]})
    keys = {c.get("key") for c in out["changes"] if c.get("type") == "dynamic-eq"}
    assert keys == {"38_LeadVox2"}


def test_close_drums_are_lined_up_with_the_overheads_first():
    s = {"tracks": [track("Kick In", "Kick"), track("Snare Top", "Snare", n=2), track("OH", "Overheads", n=3), track("Bass", "Bass", n=4)]}
    out = chainmatch.plan(s, rep(FLAT), rep(FLAT), {n: rep(FLAT) for n in ("Kick In", "Snare Top", "OH", "Bass")})
    aligns = [c for c in out["changes"] if c["command"] == "align"]
    assert [(c["track"], c["to"]) for c in aligns] == [("Kick In", "OH"), ("Snare Top", "OH")]
    assert out["changes"].index(aligns[-1]) < min(i for i, c in enumerate(out["changes"]) if c["command"] == "add-effect")


def test_room_for_the_vocal_and_bass_ducking():
    s = {"tracks": [track("Vox", "Lead Vocal", chain=[{"type": "eq"}, {"type": "compressor"}, {"type": "reverb"}]),
                    track("Gtr", "Rhythm Guitar", n=2, chain=[{"type": "eq"}]),
                    track("Kick In", "Kick", n=3, chain=[{"type": "eq"}, {"type": "compressor"}]),
                    track("Bass", "Bass", n=4, chain=[{"type": "eq"}, {"type": "compressor"}])]}
    out = chainmatch.plan(s, rep(FLAT), rep(FLAT), {n: rep(FLAT) for n in ("Vox", "Gtr", "Kick In", "Bass")})
    keyed = {(c["track"], c["type"]): c["key"] for c in out["changes"] if c.get("key")}
    assert keyed == {("Gtr", "dynamic-eq"): "Vox", ("Bass", "ducker"): "Kick In"}
    assert all(c["reason"] for c in out["changes"])

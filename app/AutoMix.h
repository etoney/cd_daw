#pragma once
// Crucible's own mix engine: MIX, REFINE and MASTER.
//   MIX     the stems in, one press: DI tracks muted, drums lined up, gain staged, starting chains, then passes
//           (render, measure against the reference, balance, tone, dynamics) until the mix stops getting closer,
//           ending with its true peak at -6 dBFS. No approvals.
//   REFINE  after the user's own changes: whatever they changed is kept as they left it (locked), and the rest
//           of the mix is fitted around it with the same passes.
//   MASTER  the mastering chain on the master: tone, glue, and a limiter to -9 LUFS with the true peak at -1 dBFS,
//           then the master is exported to the project's Bounces folder.
// The rules are the same as Overlord's (cd_mix_system overlord/chainmatch.py), so Claude and Crucible agree.
#include "DawControl.h"
#include "Analysis.h"
#include <map>
#include <regex>
#include <deque>

namespace cdd
{
class AutoMix : private juce::Timer
{
public:
    static constexpr double stagedDb = -18.0;        // where gain staging puts every stem
    static constexpr double mixPeakDb = -6.0;        // the end of a mix: headroom for the master
    static constexpr double masterLufs = -9.0;       // loud rock
    static constexpr double masterPeakDb = -1.0;     // true peak
    static constexpr double masterMoreSquash = 4.0;  // the master takes about this much peak-to-loudness off the mix
    static constexpr int maxPasses = 6;

    AutoMix (Session& s, DawControl& c) : session (s), control (c) {}
    ~AutoMix() override { stopTimer(); }

    std::function<void()> onProgress;   // on the message thread, after each step

    //==============================================================================
    /** Starts MIX / REFINE / MASTER in the background (a step at a time on the message thread) and returns. */
    juce::var start (const juce::String& what)
    {
        begin (what);
        startTimer (5);
        return status();
    }
    /** Runs MIX / REFINE / MASTER to the end now (tests, or Claude waiting for it). */
    juce::var runNow (const juce::String& what)
    {
        begin (what);
        while (! tasks.empty()) step();
        if (error.isNotEmpty()) throw CommandError (error.toStdString());
        return status();
    }
    /** For DawControl::onStage. */
    juce::var command (const juce::String& cmd, const juce::var& args)
    {
        if (cmd == "mix-status") return status();
        if ((bool) args.getProperty ("wait", false)) return runNow (cmd);
        return start (cmd);
    }

    bool isRunning() const { return ! tasks.empty(); }
    /** Stops (another session is being opened). */
    void cancel() { stopTimer(); if (! tasks.empty()) { tasks.clear(); error = "stopped (the session changed)"; } }
    juce::String stage() const { auto s = session.edit().state[stageId].toString(); return s.isEmpty() ? juce::String ("stems") : s; }
    juce::String doing() const { return doingNow; }
    double progress() const { return fraction; }
    const juce::StringArray& report() const { return summary; }
    juce::String lastError() const { return error; }

    juce::var status() const
    {
        juce::StringArray lockedNames;
        for (auto& [id, l] : locks)
            if (l.any()) lockedNames.add (nameOf (id));
        return obj ({ { "stage", stage() }, { "running", isRunning() }, { "doing", runKind }, { "step", doingNow },
                      { "progress", round3 (fraction) }, { "pass", pass }, { "summary", juce::var (summary) },
                      { "error", error.isEmpty() ? juce::var() : juce::var (error) }, { "kept_as_you_left_them", juce::var (lockedNames) },
                      { "master_file", masterFile.getFullPathName() } });
    }

private:
    //==============================================================================
    struct Base { const char* kind; juce::var settings; double mix; };
    static const std::map<juce::String, std::vector<Base>>& roleBase()
    {
        static const std::map<juce::String, std::vector<Base>> m {
            { "Lead Vocal", { { "eq", obj ({ { "highpass_hz", 90 } }), 1.0 },
                              { "rider", obj ({ { "target_db", -18 }, { "range_db", 6 }, { "speed_ms", 300 } }), 1.0 },
                              { "compressor", obj ({ { "threshold_db", -22 }, { "ratio", 3 }, { "attack_ms", 5 }, { "release_ms", 120 } }), 1.0 },
                              { "de-esser", obj ({ { "freq_hz", 5500 }, { "amount_db", 6 }, { "threshold_db", -10 } }), 1.0 },
                              { "resonance", obj ({ { "depth_db", 3 }, { "low_hz", 800 }, { "high_hz", 6000 } }), 1.0 },
                              { "reverb", obj ({ { "size", 0.45 }, { "predelay_ms", 30 }, { "lowcut_hz", 250 } }), 0.12 } } },
            { "Backing Vocal", { { "eq", obj ({ { "highpass_hz", 120 } }), 1.0 },
                                 { "compressor", obj ({ { "threshold_db", -22 }, { "ratio", 4 }, { "attack_ms", 5 }, { "release_ms", 120 } }), 1.0 },
                                 { "de-esser", obj ({ { "freq_hz", 5500 }, { "amount_db", 8 }, { "threshold_db", -12 } }), 1.0 },
                                 { "reverb", obj ({ { "size", 0.55 }, { "predelay_ms", 20 }, { "lowcut_hz", 300 } }), 0.18 } } },
            { "Lead Guitar", { { "eq", obj ({ { "highpass_hz", 90 }, { "lowpass_hz", 12000 } }), 1.0 },
                               { "resonance", obj ({ { "depth_db", 4 }, { "low_hz", 1500 }, { "high_hz", 8000 } }), 1.0 },
                               { "delay", obj ({ { "time_ms", 375 }, { "feedback", 0.25 }, { "tone_hz", 4500 } }), 0.12 },
                               { "reverb", obj ({ { "size", 0.5 }, { "predelay_ms", 20 }, { "lowcut_hz", 300 } }), 0.1 } } },
            { "Rhythm Guitar", { { "eq", obj ({ { "highpass_hz", 80 }, { "lowpass_hz", 13000 } }), 1.0 },
                                 { "resonance", obj ({ { "depth_db", 4 }, { "low_hz", 1500 }, { "high_hz", 8000 } }), 1.0 } } },
            { "Acoustic Guitar", { { "eq", obj ({ { "highpass_hz", 80 } }), 1.0 },
                                   { "compressor", obj ({ { "threshold_db", -21 }, { "ratio", 3 }, { "attack_ms", 10 }, { "release_ms", 150 } }), 1.0 },
                                   { "resonance", obj ({ { "depth_db", 3 }, { "low_hz", 200 }, { "high_hz", 6000 } }), 1.0 } } },
            { "Bass", { { "eq", obj ({ { "highpass_hz", 35 } }), 1.0 },
                        { "multiband", obj ({ { "low_hz", 120 }, { "high_hz", 2500 }, { "low_threshold_db", -22 }, { "low_ratio", 3 } }), 1.0 },
                        { "compressor", obj ({ { "threshold_db", -21 }, { "ratio", 4 }, { "attack_ms", 20 }, { "release_ms", 150 } }), 1.0 } } },
            { "Kick", { { "eq", obj ({ { "highpass_hz", 30 } }), 1.0 },
                        { "transient", obj ({ { "attack_db", 3 }, { "sustain_db", -2 } }), 1.0 },
                        { "compressor", obj ({ { "threshold_db", -16 }, { "ratio", 4 }, { "attack_ms", 15 }, { "release_ms", 100 } }), 1.0 } } },
            { "Snare", { { "eq", obj ({ { "highpass_hz", 80 } }), 1.0 },
                         { "transient", obj ({ { "attack_db", 3 }, { "sustain_db", 0 } }), 1.0 },
                         { "compressor", obj ({ { "threshold_db", -16 }, { "ratio", 4 }, { "attack_ms", 10 }, { "release_ms", 120 } }), 1.0 },
                         { "reverb", obj ({ { "size", 0.3 }, { "predelay_ms", 10 }, { "lowcut_hz", 300 } }), 0.08 } } },
            { "Toms", { { "eq", obj ({ { "highpass_hz", 60 } }), 1.0 } } },
            { "Overheads", { { "eq", obj ({ { "highpass_hz", 200 } }), 1.0 } } },
            { "Room", { { "compressor", obj ({ { "threshold_db", -24 }, { "ratio", 6 }, { "attack_ms", 10 }, { "release_ms", 200 } }), 1.0 } } },
            { "Drums", { { "eq", obj ({ { "highpass_hz", 30 } }), 1.0 },
                         { "compressor", obj ({ { "threshold_db", -18 }, { "ratio", 3 }, { "attack_ms", 15 }, { "release_ms", 120 } }), 1.0 } } },
            { "Percussion", { { "eq", obj ({ { "highpass_hz", 150 } }), 1.0 } } },
            { "Keys", { { "eq", obj ({ { "highpass_hz", 60 } }), 1.0 } } },
            { "Piano", { { "eq", obj ({ { "highpass_hz", 50 } }), 1.0 } } },
            { "Synth", { { "eq", obj ({ { "highpass_hz", 50 } }), 1.0 } } },
            { "Strings", { { "eq", obj ({ { "highpass_hz", 60 } }), 1.0 },
                           { "reverb", obj ({ { "size", 0.6 }, { "predelay_ms", 20 } }), 0.15 } } } };
        return m;
    }
    /** Per role: the threshold and ratio that catch the peaks of a stem gain staged to -18 dBFS. */
    static std::pair<double, double> compAnchor (const juce::String& role)
    {
        static const std::map<juce::String, std::pair<double, double>> m {
            { "Lead Vocal", { -22, 3 } }, { "Backing Vocal", { -22, 4 } }, { "Acoustic Guitar", { -21, 3 } }, { "Bass", { -21, 4 } },
            { "Kick", { -16, 4 } }, { "Snare", { -16, 4 } }, { "Drums", { -18, 3 } }, { "Room", { -24, 6 } } };
        auto it = m.find (role);
        return it != m.end() ? it->second : std::pair<double, double> { stagedDb - 4, 3 };
    }
    static bool dynamicRole (const juce::String& r)
    {
        return juce::StringArray { "Lead Vocal", "Backing Vocal", "Bass", "Kick", "Snare", "Drums", "Acoustic Guitar" }.contains (r);
    }
    /** Where each kind of track sits in a rock mix (loudness against the lead vocal, in LU). Several tracks of
        one kind share it (two rhythm guitars each sit 3 LU lower, together where one would be). */
    static double balanceTarget (const juce::String& role)
    {
        static const std::map<juce::String, double> m {
            { "Lead Vocal", 0 }, { "Backing Vocal", -6 }, { "Lead Guitar", -2 }, { "Rhythm Guitar", -2 }, { "Acoustic Guitar", -5 },
            { "Bass", -4 }, { "Kick", -3 }, { "Snare", -3 }, { "Toms", -8 }, { "Overheads", -7 }, { "Room", -10 }, { "Drums", 0 },
            { "Percussion", -10 }, { "Keys", -6 }, { "Piano", -6 }, { "Synth", -6 }, { "Strings", -7 }, { "FX", -8 }, { "Other", -6 } };
        auto it = m.find (role);
        return it != m.end() ? it->second : -6.0;
    }
    // which EQ setting moves each band, and where it's placed
    static std::pair<const char*, juce::var> bandEq (int band)
    {
        switch (band)
        {
            case 0:  return { "low_db", obj ({ { "low_hz", 60 } }) };
            case 1:  return { "low_db", obj ({ { "low_hz", 120 } }) };
            case 2:  return { "mid1_db", obj ({ { "mid1_hz", 300 }, { "mid1_q", 1.0 } }) };
            case 3:  return { "mid1_db", obj ({ { "mid1_hz", 1000 }, { "mid1_q", 0.8 } }) };
            case 4:  return { "mid2_db", obj ({ { "mid2_hz", 3000 }, { "mid2_q", 1.0 } }) };
            case 5:  return { "mid2_db", obj ({ { "mid2_hz", 5500 }, { "mid2_q", 1.0 } }) };
            default: return { "high_db", obj ({ { "high_hz", 10000 } }) };
        }
    }

public:
    /** A DI track by its name: "23_BassDI", "Gtr DI", "DI Bass", "bass_di". */
    static bool isDi (const juce::String& name)
    {
        auto isLetter = [] (juce::juce_wchar c) { return juce::CharacterFunctions::isLetter (c); };
        const int n = name.length();
        for (int i = 0; i + 1 < n; ++i)
        {
            const auto a = name[i], b = name[i + 1];
            const bool after = i + 2 >= n || ! isLetter (name[i + 2]);
            if (! after) continue;
            const bool beforeOk = i == 0 || ! isLetter (name[i - 1]);
            if (a == 'D' && b == 'I' && (beforeOk || juce::CharacterFunctions::isLowerCase (name[i - 1]))) return true;
            if (juce::CharacterFunctions::toLowerCase (a) == 'd' && juce::CharacterFunctions::toLowerCase (b) == 'i' && beforeOk) return true;
        }
        return false;
    }
    /** A double of another track ("LeadVox2DT1", "Vox Dbl", "Harm 2"). */
    static bool isDouble (const juce::String& name)
    {
        static const std::regex re ("(dt[0-9]*|dbl|double|dub|harm|alt|take ?[0-9]|copy)(?![a-z])", std::regex::icase);
        return std::regex_search (name.toStdString(), re);
    }
    /** Which side a track's name puts it on: -1 left, +1 right, 0 neither ("OH L", "Gtr_R", "Room Left"). */
    static int sideOf (const juce::String& name)
    {
        const auto n = " " + name.toLowerCase().replaceCharacters ("_-.()[]", "       ") + " ";
        for (auto* w : { " l ", " left ", " lft " }) if (n.contains (w)) return -1;
        for (auto* w : { " r ", " right ", " rt ", " rgt " }) if (n.contains (w)) return 1;
        return 0;
    }

private:
    //==============================================================================
    struct Lock
    {
        bool fader = false, pan = false, mute = false;
        juce::StringArray fx, removed;   // effects the user changed or added (by id); kinds they took off
        bool any() const { return fader || pan || mute || ! fx.isEmpty() || ! removed.isEmpty(); }
    };
    static inline const juce::Identifier stageId { "cdStage" }, snapId { "cdAutoSnapshot" }, locksId { "cdAutoLocks" },
                                         pushId { "cdDynPush" }, alignedId { "cdAligned" }, masteringId { "cdMastering" };

    Session& session;
    DawControl& control;
    std::deque<std::function<void()>> tasks;
    std::map<juce::String, Lock> locks;
    juce::String runKind, doingNow, error;
    juce::StringArray summary;
    double fraction = 0;
    int pass = 0, failures = 0;
    double prevScore = 1.0e9;
    juce::File tmp, masterFile;
    juce::Range<double> window;
    Measure mixM, refM;
    std::map<juce::String, Measure> trackM;   // by track id
    juce::File refCachedFile; juce::Time refCachedTime; Measure refCached;
    double lastGain = 0, lastLufs = 0;

    juce::String nameOf (const juce::String& id) const
    {
        if (id == "master") return "the master";
        for (auto* t : session.tracks()) if (t->itemID.toString() == id) return t->getName();
        return id;
    }
    te::AudioTrack* trackById (const juce::String& id) const
    {
        for (auto* t : session.tracks()) if (t->itemID.toString() == id) return t;
        return nullptr;
    }
    static juce::var fxOf (const juce::var& t, const juce::String& kind)
    {
        if (auto* c = t.getProperty ("chain", {}).getArray())
            for (auto& e : *c) if (e["type"].toString() == kind) return e;
        return {};
    }
    bool fxLocked (const juce::String& trackId, const juce::var& fx) const
    {
        auto it = locks.find (trackId);
        return it != locks.end() && fx.isObject() && it->second.fx.contains (fx["id"].toString());
    }
    bool removedByUser (const juce::String& trackId, const juce::String& kind) const
    {
        auto it = locks.find (trackId);
        return it != locks.end() && it->second.removed.contains (kind);
    }
    bool faderLocked (const juce::String& id) const { auto it = locks.find (id); return it != locks.end() && it->second.fader; }
    bool panLocked (const juce::String& id) const   { auto it = locks.find (id); return it != locks.end() && it->second.pan; }
    bool muteLocked (const juce::String& id) const  { auto it = locks.find (id); return it != locks.end() && it->second.mute; }

    void say (const juce::String& s) { doingNow = s; if (onProgress) onProgress(); }

    /** Runs one change (recorded with its reason). A change that can't be made is skipped and noted. */
    void apply (const juce::var& step)
    {
        try { control.run (step["command"].toString(), step); }
        catch (const std::exception& e)
        {
            ++failures;
            if (failures <= 5) summary.add ("Skipped a change (" + step["command"].toString() + " on " + nameOf (step["track"].toString()) + "): " + e.what());
        }
    }
    void applyAll (const juce::Array<juce::var>& steps) { for (auto& s : steps) apply (s); }

    juce::var heardTracks (const juce::var& s) const
    {
        juce::Array<juce::var> out;
        if (auto* a = s["tracks"].getArray())
            for (auto& t : *a)
                if ((bool) t["heard"] && ! isDi (t["name"].toString())) out.add (t);
        return out;
    }
    static juce::var mainOf (const juce::var& heard, const juce::String& role)
    {
        juce::var best; double bestLen = -1; bool bestDouble = true;
        for (auto& t : *heard.getArray())
        {
            if (t["role"].toString() != role) continue;
            double len = 0;
            if (auto* c = t["clips"].getArray()) for (auto& k : *c) len += (double) k["length"];
            const bool dbl = isDouble (t["name"].toString());
            if (! best.isObject() || (bestDouble && ! dbl) || (dbl == bestDouble && len > bestLen)) { best = t; bestLen = len; bestDouble = dbl; }
        }
        return best;
    }

    //==============================================================================
    void begin (const juce::String& what)
    {
        if (isRunning()) throw CommandError ("Crucible is already working (" + runKind.toStdString() + "): wait for it, or ask mix-status");
        if (what != "mix" && what != "refine" && what != "master") throw CommandError ("mix, refine or master");
        if (session.tracks().isEmpty()) throw CommandError ("add stems first");
        runKind = what; error = {}; summary.clear(); fraction = 0; pass = 0; failures = 0; prevScore = 1.0e9; masterFile = juce::File();
        tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("crucible_automix");
        tmp.createDirectory();
        loadLocks();
        if (what == "master") tasks.push_back ([this] { masterStart(); });
        else tasks.push_back ([this, what] { mixStart (what == "refine"); });
    }
    void step()
    {
        if (tasks.empty()) return;
        auto t = std::move (tasks.front());
        tasks.pop_front();
        try { t(); }
        catch (const std::exception& e) { error = e.what(); tasks.clear(); doingNow = "Stopped: " + error; }
        if (tasks.empty()) finished();
        if (onProgress) onProgress();
    }
    void timerCallback() override
    {
        stopTimer();
        step();
        if (! tasks.empty()) startTimer (5);
    }
    void finished()
    {
        for (auto& f : tmp.findChildFiles (juce::File::findFiles, false, "*.wav")) f.deleteFile();
        if (error.isEmpty()) fraction = 1.0;
    }

    //==============================================================================
    // What the user changed since Crucible's last pass: kept as they left it
    juce::var snapshotOf (const juce::var& s) const
    {
        auto* root = new juce::DynamicObject();
        auto fxMap = [] (const juce::var& chain)
        {
            auto* m = new juce::DynamicObject();
            if (auto* c = chain.getArray())
                for (auto& e : *c)
                    m->setProperty (e["id"].toString(), e["type"].toString() + "|" + (((bool) e["on"]) ? "1" : "0") + "|"
                                    + juce::String ((double) e["mix"], 3) + "|" + juce::JSON::toString (e["settings"], true));
            return juce::var (m);
        };
        if (auto* a = s["tracks"].getArray())
            for (auto& t : *a)
                root->setProperty (t["id"].toString(), obj ({ { "volume", t["volume_db"] }, { "pan", t["pan"] }, { "mute", t["mute"] },
                                                              { "fx", fxMap (t["chain"]) } }));
        root->setProperty ("master", obj ({ { "fx", fxMap (s["master"]["chain"]) } }));
        return juce::var (root);
    }
    void saveSnapshot()
    {
        session.edit().state.setProperty (snapId, juce::JSON::toString (snapshotOf (control.run ("session", {})), true), nullptr);
    }
    void loadLocks()
    {
        locks.clear();
        auto v = juce::JSON::parse (session.edit().state[locksId].toString());
        if (auto* o = v.getDynamicObject())
            for (auto& nv : o->getProperties())
            {
                Lock l;
                l.fader = (bool) nv.value["fader"]; l.pan = (bool) nv.value["pan"]; l.mute = (bool) nv.value["mute"];
                if (auto* f = nv.value["fx"].getArray()) for (auto& x : *f) l.fx.add (x.toString());
                if (auto* r = nv.value["removed"].getArray()) for (auto& x : *r) l.removed.add (x.toString());
                locks[nv.name.toString()] = l;
            }
    }
    void saveLocks()
    {
        auto* o = new juce::DynamicObject();
        for (auto& [id, l] : locks)
            if (l.any())
                o->setProperty (id, obj ({ { "fader", l.fader }, { "pan", l.pan }, { "mute", l.mute },
                                           { "fx", juce::var (l.fx) }, { "removed", juce::var (l.removed) } }));
        session.edit().state.setProperty (locksId, juce::JSON::toString (juce::var (o), true), nullptr);
    }
    /** Compares the session with Crucible's last pass: every difference is the user's, and is locked. */
    juce::StringArray findUserChanges (const juce::var& s)
    {
        juce::StringArray found;
        auto snap = juce::JSON::parse (session.edit().state[snapId].toString());
        if (! snap.isObject()) return found;
        auto diffFx = [&] (const juce::String& id, const juce::var& was, const juce::var& chain, const juce::String& who)
        {
            auto& l = locks[id];
            juce::StringArray seen;
            if (auto* c = chain.getArray())
                for (auto& e : *c)
                {
                    const auto fid = e["id"].toString();
                    seen.add (fid);
                    const auto now = e["type"].toString() + "|" + (((bool) e["on"]) ? "1" : "0") + "|" + juce::String ((double) e["mix"], 3)
                                     + "|" + juce::JSON::toString (e["settings"], true);
                    if (! was.hasProperty (fid))
                    { if (! l.fx.contains (fid)) { l.fx.add (fid); found.add (who + ": added " + e["type"].toString()); } }
                    else if (was[juce::Identifier (fid)].toString() != now && ! l.fx.contains (fid))
                    { l.fx.add (fid); found.add (who + ": " + e["type"].toString() + " settings"); }
                }
            if (auto* o = was.getDynamicObject())
                for (auto& nv : o->getProperties())
                    if (! seen.contains (nv.name.toString()))
                    {
                        const auto kind = nv.value.toString().upToFirstOccurrenceOf ("|", false, false);
                        if (! l.removed.contains (kind)) { l.removed.add (kind); found.add (who + ": removed " + kind); }
                    }
        };
        if (auto* a = s["tracks"].getArray())
            for (auto& t : *a)
            {
                const auto id = t["id"].toString(), who = t["name"].toString();
                auto was = snap[juce::Identifier (id)];
                if (! was.isObject()) continue;   // a new track: Crucible treats it like the rest
                auto& l = locks[id];
                if (! l.fader && std::abs ((double) t["volume_db"] - (double) was["volume"]) > 0.05) { l.fader = true; found.add (who + ": fader"); }
                if (! l.pan && std::abs ((double) t["pan"] - (double) was["pan"]) > 0.005) { l.pan = true; found.add (who + ": pan"); }
                if (! l.mute && (bool) t["mute"] != (bool) was["mute"]) { l.mute = true; found.add (who + ": " + ((bool) t["mute"] ? "muted" : "unmuted")); }
                diffFx (id, was["fx"], t["chain"], who);
            }
        diffFx ("master", snap["master"]["fx"], s["master"]["chain"], "the master");
        return found;
    }

    //==============================================================================
    Measure measureReference()
    {
        auto f = session.activeReference();
        if (! f.existsAsFile())
            throw CommandError ("add a reference song first (the REF lane, +): Crucible mixes toward it");
        if (f != refCachedFile || f.getLastModificationTime() != refCachedTime || ! refCached.ok)
        {
            say ("Listening to the reference: " + f.getFileNameWithoutExtension());
            refCached = analysis::measureFile (f);
            refCachedFile = f; refCachedTime = f.getLastModificationTime();
        }
        if (! refCached.ok) throw CommandError ("the reference song couldn't be read");
        return refCached;
    }

    /** The mastering chain is left out while the mix is worked on (it's switched back on by MASTER). */
    void masteringOff()
    {
        for (auto* fx : session.masterChain())
            if ((bool) fx->state[masteringId] && fx->isEnabled())
                apply (obj ({ { "command", "set-effect" }, { "track", "master" }, { "effect", fx->itemID.toString() }, { "on", false },
                              { "reason", "The mastering chain is off while the mix is worked on; MASTER puts it back" } }));
        // the mix level the master had absorbed goes back to the master fader
        for (auto* fx : session.masterChain())
            if ((bool) fx->state[masteringId] && juce::String (fx->kind()) == "trim")
            {
                const double g = fx->stored (fx->indexOf ("gain_db"));
                if (std::abs (g) > 0.05)
                {
                    apply (obj ({ { "command", "set-master" }, { "volume_db", juce::jlimit (-60.0, 6.0, session.masterVolumeDb() + g) },
                                  { "reason", "The mix level comes back to the master fader while the mastering chain is off" } }));
                    apply (obj ({ { "command", "set-effect" }, { "track", "master" }, { "effect", fx->itemID.toString() },
                                  { "settings", obj ({ { "gain_db", 0.0 } }) }, { "reason", "Moved back to the master fader" } }));
                }
            }
    }

    //==============================================================================
    void mixStart (bool refine)
    {
        say (refine ? "Looking at your changes" : "Getting the stems ready");
        auto s = control.run ("session", {});
        refM = measureReference();
        const bool mixedBefore = session.edit().state[snapId].toString().isNotEmpty();
        if (refine && ! mixedBefore) refine = false, runKind = "mix";
        if (refine)
        {
            auto found = findUserChanges (s);
            saveLocks();
            if (found.isEmpty()) summary.add ("You hadn't changed anything since the last pass: the whole mix was fitted again.");
            else summary.add ("Kept as you left them: " + found.joinIntoString ("; ") + ". Everything else was fitted around them.");
        }
        else
        {
            locks.clear(); saveLocks();
            session.edit().state.setProperty (pushId, 0.0, nullptr);
        }
        masteringOff();
        s = control.run ("session", {});

        juce::Array<juce::var> steps;
        // DI tracks: a recording source, never part of the mix
        int dis = 0;
        for (auto& t : *s["tracks"].getArray())
            if (isDi (t["name"].toString()) && ! (bool) t["mute"] && ! muteLocked (t["id"].toString()))
            {
                ++dis;
                steps.add (obj ({ { "command", "set-track" }, { "track", t["id"] }, { "mute", true },
                                  { "reason", t["name"].toString() + " is a DI (the dry recording before the amp): it's muted, so it isn't part of the mix" } }));
            }
        if (dis > 0) summary.add ("Muted " + juce::String (dis) + " DI track" + (dis == 1 ? "" : "s") + " (they aren't part of the mix).");
        applyAll (steps); steps.clear();
        s = control.run ("session", {});
        auto heard = heardTracks (s);

        // drums lined up with the overheads (once)
        if (! (bool) session.edit().state[alignedId])
        {
            juce::var oh;
            for (auto& t : *heard.getArray()) if (t["role"].toString() == "Overheads") { oh = t; break; }
            if (oh.isObject())
            {
                int n = 0;
                for (auto& t : *heard.getArray())
                    if (juce::StringArray { "Kick", "Snare", "Toms", "Room" }.contains (t["role"].toString()))
                    {
                        say ("Lining up " + t["name"].toString() + " with " + oh["name"].toString());
                        try
                        {
                            auto r = control.run ("align", obj ({ { "track", t["id"] }, { "to", oh["id"] } }));
                            if ((bool) r["result"]["aligned"]) ++n;
                        }
                        catch (const std::exception&) {}
                    }
                if (n > 0) summary.add ("Lined up " + juce::String (n) + " close drum mic" + (n == 1 ? "" : "s") + " with the overheads (time and polarity).");
            }
            session.edit().state.setProperty (alignedId, true, nullptr);
        }

        // gain staging: every new stem reaches its chain at -18 dBFS
        juce::Array<juce::var> unstaged;
        for (auto& t : *heard.getArray()) if (t["trim_db"].isVoid()) unstaged.add (t["id"]);
        if (! unstaged.isEmpty())
        {
            say ("Gain staging " + juce::String (unstaged.size()) + " stems to -18 dBFS");
            control.run ("gain-stage", obj ({ { "tracks", unstaged } }));
            summary.add ("Gain staged " + juce::String (unstaged.size()) + " stem" + (unstaged.size() == 1 ? "" : "s") + " to -18 dBFS before their effects.");
        }
        s = control.run ("session", {});
        heard = heardTracks (s);

        // the master keeps the low end in mono
        if (fxOf (s["master"], "width").isVoid() && ! removedByUser ("master", "width"))
            steps.add (obj ({ { "command", "add-effect" }, { "track", "master" }, { "type", "width" }, { "position", 1 },
                              { "settings", obj ({ { "width", 100 }, { "mono_below_hz", 120 } }) },
                              { "reason", "Keeps everything below 120 Hz in mono, so the kick and bass stay solid in the centre" } }));
        // starting chains
        int added = 0;
        for (auto& t : *heard.getArray())
        {
            const auto id = t["id"].toString(), role = t["role"].toString();
            auto it = roleBase().find (role);
            if (it == roleBase().end()) continue;
            for (auto& b : it->second)
            {
                if (! fxOf (t, b.kind).isVoid() || removedByUser (id, b.kind)) continue;
                auto settings = b.settings.clone();
                steps.add (obj ({ { "command", "add-effect" }, { "track", id }, { "type", b.kind }, { "settings", settings }, { "mix", b.mix },
                                  { "reason", "A " + role.toLowerCase() + " starts with a " + juce::String (b.kind) + " here; the passes tune it" } }));
                ++added;
            }
        }
        // room for the lead vocal; the bass under the kick
        auto lead = mainOf (heard, "Lead Vocal"), kick = mainOf (heard, "Kick");
        for (auto& t : *heard.getArray())
        {
            const auto id = t["id"].toString(), role = t["role"].toString();
            if (lead.isObject() && juce::StringArray { "Rhythm Guitar", "Lead Guitar", "Acoustic Guitar", "Keys", "Piano", "Synth" }.contains (role)
                && fxOf (t, "dynamic-eq").isVoid() && ! removedByUser (id, "dynamic-eq"))
                steps.add (obj ({ { "command", "add-effect" }, { "track", id }, { "type", "dynamic-eq" }, { "key", lead["id"] },
                                  { "settings", obj ({ { "band1_hz", 2500 }, { "band1_db", 4 }, { "band1_q", 1.2 }, { "band2_hz", 1000 }, { "band2_db", 2 },
                                                       { "band2_q", 1.0 }, { "threshold_db", -45 }, { "attack_ms", 5 }, { "release_ms", 150 } }) },
                                  { "reason", "Makes room for " + lead["name"].toString() + ": " + t["name"].toString()
                                              + " dips around 2.5 kHz only while the vocal sings there" } }));
            if (kick.isObject() && role == "Bass" && fxOf (t, "ducker").isVoid() && ! removedByUser (id, "ducker"))
                steps.add (obj ({ { "command", "add-effect" }, { "track", id }, { "type", "ducker" }, { "key", kick["id"] },
                                  { "settings", obj ({ { "depth_db", 5 }, { "crossover_hz", 150 }, { "threshold_db", -30 }, { "attack_ms", 1 }, { "release_ms", 90 } }) },
                                  { "reason", t["name"].toString() + "'s low end dips on each " + kick["name"].toString() + " hit, so the kick punches through" } }));
        }
        if (! steps.isEmpty()) say ("Building the chains");
        applyAll (steps);
        if (added > 0) summary.add ("Built starting chains (" + juce::String (added) + " effects) for what's on each track.");
        fraction = 0.1;
        tasks.push_back ([this] { passStart (1); });
    }

    void passStart (int n)
    {
        pass = n;
        trackM.clear();
        auto mixFile = tmp.getChildFile ("mix.wav");
        say ("Pass " + juce::String (n) + ": playing the mix through");
        if (! session.renderMix (mixFile, 32)) throw CommandError ("the mix couldn't be rendered");
        mixM = analysis::measureFile (mixFile);
        if (! mixM.ok) throw CommandError ("the mix is too short or silent to measure");
        if (n == 1 || window.isEmpty())
        {
            const double len = mixM.seconds;
            const double w = juce::jmin (30.0, len);
            const double at = analysis::loudestWindow (mixFile, w);
            window = { at, at + w };
        }
        auto s = control.run ("session", {});
        auto heard = heardTracks (s);
        const int total = heard.getArray()->size();
        int i = 0;
        for (auto& t : *heard.getArray())
        {
            const auto id = t["id"].toString(), name = t["name"].toString();
            const int k = ++i;
            tasks.push_back ([this, id, name, k, total, n]
            {
                fraction = 0.1 + 0.8 * ((n - 1) + 0.9 * k / (double) juce::jmax (1, total)) / maxPasses;
                say ("Pass " + juce::String (n) + ": listening to " + name + " (" + juce::String (k) + " of " + juce::String (total) + ")");
                if (auto* t = trackById (id))
                {
                    auto f = tmp.getChildFile ("track.wav");
                    if (session.renderTrack (*t, f, 32, window)) trackM[id] = analysis::measureFile (f);
                }
            });
        }
        tasks.push_back ([this, n] { plan (n); });
    }

    void plan (int n)
    {
        say ("Pass " + juce::String (n) + ": comparing with the reference");
        auto s = control.run ("session", {});
        auto heard = heardTracks (s);
        juce::Array<juce::var> steps;
        juce::StringArray found;

        // 1. balance: each kind of track where it sits in a rock mix
        double balanceErr = 0; int moved = 0;
        {
            std::map<juce::String, int> count;
            struct B { juce::var t; double L, T; };
            std::vector<B> active;
            for (auto& t : *heard.getArray())
            {
                auto it = trackM.find (t["id"].toString());
                if (it == trackM.end() || ! it->second.ok || it->second.lufs < -60) continue;
                ++count[t["role"].toString()];
                active.push_back ({ t, it->second.lufs, 0 });
            }
            std::vector<double> offs;
            for (auto& b : active)
            {
                const auto role = b.t["role"].toString();
                b.T = balanceTarget (role) - 10.0 * std::log10 ((double) juce::jmax (1, count[role]));
                if (! faderLocked (b.t["id"].toString())) offs.push_back (b.L - b.T);
            }
            if (offs.size() >= 2)
            {
                std::sort (offs.begin(), offs.end());
                const double anchor = offs[offs.size() / 2];
                std::vector<std::pair<juce::var, double>> moves;
                double highest = -1000;
                for (auto& b : active)
                {
                    if (faderLocked (b.t["id"].toString())) continue;
                    double m = anchor + b.T - b.L;
                    balanceErr += std::abs (m);
                    if (std::abs (m) < (n == 1 ? 0.75 : 1.0)) continue;
                    m = juce::jlimit (-12.0, 12.0, n == 1 ? m : 0.8 * m);
                    moves.push_back ({ b.t, m });
                    highest = juce::jmax (highest, (double) b.t["volume_db"] + m);
                }
                balanceErr /= (double) offs.size();
                const double shift = highest > 6.0 ? 6.0 - highest : 0.0;   // nothing past the top of its fader
                for (auto& [t, m0] : moves)
                {
                    const double m = std::round ((m0 + shift) * 10.0) / 10.0;
                    if (std::abs (m) < 0.1) continue;
                    ++moved;
                    steps.add (obj ({ { "command", "set-track" }, { "track", t["id"] }, { "change_db", m },
                                      { "reason", t["name"].toString() + " sat " + juce::String (std::abs (m0), 1) + " dB " + (m0 > 0 ? "below" : "above")
                                                  + " where a " + t["role"].toString().toLowerCase() + " belongs against the rest of the mix (loudest 30 seconds); the fader moves "
                                                  + (m > 0 ? "+" : "") + juce::String (m, 1) + " dB" } }));
                }
                if (moved > 0) found.add ("balanced " + juce::String (moved) + " fader" + (moved == 1 ? "" : "s"));
            }
        }

        // 2. tone: each band that's off moves on the tracks that carry most of it
        double toneErr = 0;
        std::map<juce::String, std::map<juce::String, std::tuple<double, int, juce::String>>> eqMoves;   // track -> gain key -> (move, band, why)
        juce::String worst; double worstD = 0;
        for (int band = 0; band < Measure::numBands; ++band)
        {
            const double d = mixM.share[band] - refM.share[band];
            if (std::abs (d) < 1.5) continue;
            toneErr += std::abs (d) - 1.5;
            if (std::abs (d) > std::abs (worstD)) { worstD = d; worst = Measure::bandWords[band]; }
            std::vector<std::pair<double, juce::var>> powers;
            for (auto& t : *heard.getArray())
            {
                auto it = trackM.find (t["id"].toString());
                if (it == trackM.end() || ! it->second.ok || it->second.level[band] < -120) continue;
                if (fxLocked (t["id"].toString(), fxOf (t, "eq")) || removedByUser (t["id"].toString(), "eq")) continue;
                powers.push_back ({ std::pow (10.0, it->second.level[band] / 10.0), t });
            }
            if (powers.empty()) continue;
            std::sort (powers.begin(), powers.end(), [] (auto& a, auto& b) { return a.first > b.first; });
            double total = 0; for (auto& p : powers) total += p.first;
            double covered = 0;
            const double move = juce::jlimit (-6.0, 6.0, -d * 0.7);
            for (size_t k = 0; k < juce::jmin ((size_t) 2, powers.size()); ++k)
            {
                auto& t = powers[k].second;
                const auto key = juce::String (bandEq (band).first);
                const juce::String why = "The mix has " + juce::String (std::abs (d), 1) + " dB " + (d > 0 ? "more " : "less ") + Measure::bandWords[band]
                                         + " than the reference (" + Measure::bandHints[band] + "); " + t["name"].toString() + " carries most of it, so "
                                         + (move < 0 ? "cut " : "boost ") + juce::String (std::abs (move), 1) + " dB there";
                auto& slots = eqMoves[t["id"].toString()];
                if (slots.count (key) == 0 || std::abs (move) > std::abs (std::get<0> (slots[key]))) slots[key] = { move, band, why };
                covered += powers[k].first;
                if (covered >= 0.6 * total) break;
            }
        }
        for (auto& [id, slots] : eqMoves)
        {
            juce::var t;
            for (auto& x : *heard.getArray()) if (x["id"].toString() == id) t = x;
            auto eq = fxOf (t, "eq");
            auto* settings = new juce::DynamicObject();
            juce::StringArray whys;
            for (auto& [key, mv] : slots)
            {
                const double current = eq.isObject() ? (double) eq["settings"].getProperty (juce::Identifier (key), 0.0) : 0.0;
                settings->setProperty (key, std::round (juce::jlimit (-9.0, 9.0, current + std::get<0> (mv)) * 10.0) / 10.0);
                const auto placement = bandEq (std::get<1> (mv)).second;
                if (auto* pl = placement.getDynamicObject())
                    for (auto& nv : pl->getProperties()) settings->setProperty (nv.name, nv.value);
                whys.add (std::get<2> (mv));
            }
            if (eq.isObject())
                steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", eq["id"] }, { "settings", juce::var (settings) },
                                  { "reason", whys.joinIntoString (". ") } }));
            else
                steps.add (obj ({ { "command", "add-effect" }, { "track", id }, { "type", "eq" }, { "position", 1 + (t["trim_db"].isVoid() ? 0 : 1) },
                                  { "settings", juce::var (settings) }, { "reason", whys.joinIntoString (". ") } }));
        }
        if (worst.isNotEmpty()) found.add ("tone: " + worst + " " + (worstD > 0 ? "+" : "") + juce::String (worstD, 1) + " dB vs the reference");

        // 3. dynamics: a mix that swings about as much as the reference will once it's mastered
        double dynErr = 0;
        {
            const double target = refM.plr + masterMoreSquash;
            const double d = mixM.plr - target;
            double push = (double) session.edit().state.getProperty (pushId, 0.0);
            if (std::abs (d) >= 1.5)
            {
                dynErr = std::abs (d) - 1.5;
                push = juce::jlimit (-8.0, 8.0, push + 0.6 * d);
                session.edit().state.setProperty (pushId, push, nullptr);
                found.add ("dynamics: " + juce::String (std::abs (d), 1) + " dB " + (d > 0 ? "too much swing" : "too squashed"));
            }
            for (auto& t : *heard.getArray())
            {
                const auto role = t["role"].toString(), id = t["id"].toString();
                if (! dynamicRole (role)) continue;
                auto comp = fxOf (t, "compressor");
                if (! comp.isObject() || fxLocked (id, comp)) continue;
                const auto [anchor, base] = compAnchor (role);
                const double thr = std::round ((push >= 0 ? anchor - juce::jmin (4.0, push / 2) : anchor + juce::jmin (4.0, -push / 2)) * 10.0) / 10.0;
                const double ratio = std::round ((push >= 0 ? juce::jmin (6.0, base + juce::jmin (2.0, push / 3)) : juce::jmax (1.5, base - juce::jmin (2.0, -push / 3))) * 10.0) / 10.0;
                if (std::abs ((double) comp["settings"]["threshold_db"] - thr) < 0.5 && std::abs ((double) comp["settings"]["ratio"] - ratio) < 0.25) continue;
                steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", comp["id"] },
                                  { "settings", obj ({ { "threshold_db", thr }, { "ratio", ratio } }) },
                                  { "reason", t["name"].toString() + " reaches its compressor at about -18 dBFS (gain staged); " + juce::String (thr, 1) + " dB at "
                                              + juce::String (ratio, 1) + ":1 " + (push >= 0 ? "evens out its peaks" : "gives back punch")
                                              + " so the mix swings like the reference will after mastering" } }));
            }
        }

        // 4. pans, on the first pass: left/right pairs by name, double-tracked rhythm guitars apart
        if (n == 1)
        {
            int panned = 0, gtr = 0;
            for (auto& t : *heard.getArray())
            {
                const auto id = t["id"].toString(), role = t["role"].toString(), name = t["name"].toString();
                if (panLocked (id) || std::abs ((double) t["pan"]) > 0.05) continue;
                int side = sideOf (name);
                double amount = role == "Overheads" || role == "Room" ? 1.0 : role.contains ("Guitar") ? 0.8 : 0.6;
                if (side == 0 && role == "Rhythm Guitar")
                {
                    int rhythm = 0;
                    for (auto& x : *heard.getArray()) if (x["role"].toString() == "Rhythm Guitar" && sideOf (x["name"].toString()) == 0) ++rhythm;
                    if (rhythm >= 2) { side = (gtr % 2 == 0) ? -1 : 1; amount = gtr < 2 ? 0.8 : 0.6; ++gtr; }
                }
                if (side == 0) continue;
                ++panned;
                steps.add (obj ({ { "command", "set-track" }, { "track", id }, { "pan", side * amount },
                                  { "reason", name + (sideOf (name) != 0 ? " is the " + juce::String (side < 0 ? "left" : "right") + " side of a pair"
                                                                         : " is one of the double-tracked rhythm guitars") + ": panned "
                                              + (side < 0 ? "left" : "right") + ", so the mix opens up and the centre stays clear for the vocal, kick, snare and bass" } }));
            }
            if (panned > 0) found.add ("panned " + juce::String (panned) + " track" + (panned == 1 ? "" : "s"));
        }

        const double score = toneErr + dynErr + balanceErr;
        summary.add ("Pass " + juce::String (n) + ": " + (found.isEmpty() ? juce::String ("close to the reference") : found.joinIntoString (", ")) + ".");
        say ("Pass " + juce::String (n) + ": making " + juce::String (steps.size()) + " changes");
        applyAll (steps);

        const bool stalled = n >= 3 && score > prevScore - 0.25;
        prevScore = juce::jmin (prevScore, score);
        if (steps.isEmpty() || n >= maxPasses || stalled) tasks.push_back ([this] { mixFinish(); });
        else tasks.push_back ([this, n] { passStart (n + 1); });
    }

    void mixFinish()
    {
        fraction = 0.92;
        say ("Setting the mix to -6 dBFS (headroom for mastering)");
        control.run ("headroom", obj ({ { "peak_db", mixPeakDb } }));
        say ("Measuring the finished mix");
        auto f = tmp.getChildFile ("mix.wav");
        if (session.renderMix (f, 32))
        {
            auto m = analysis::measureFile (f);
            if (m.ok)
            {
                double worst = 0; juce::String band;
                for (int k = 0; k < Measure::numBands; ++k)
                    if (std::abs (m.share[k] - refM.share[k]) > std::abs (worst)) { worst = m.share[k] - refM.share[k]; band = Measure::bandWords[k]; }
                summary.add ("Done in " + juce::String (pass) + " pass" + (pass == 1 ? "" : "es") + ": the tone is within " + juce::String (std::abs (worst), 1)
                             + " dB of the reference in every band (furthest: " + band + "), the true peak is " + juce::String (m.truePeakDb, 1)
                             + " dBFS, ready for your changes and then MASTER.");
            }
        }
        session.edit().state.setProperty (stageId, "mixed", nullptr);
        saveSnapshot();
        try { control.run ("keep", obj ({ { "change", "all" } })); } catch (const std::exception&) {}
        say (runKind == "refine" ? "Refined around your changes" : "Mixed: your turn");
    }

    //==============================================================================
    CDEffect* masteringFx (const juce::String& kind)
    {
        for (auto* fx : session.masterChain())
            if ((bool) fx->state[masteringId] && juce::String (fx->kind()) == kind) return fx;
        return nullptr;
    }
    CDEffect* addMastering (const juce::String& kind, const juce::var& settings, const juce::String& why)
    {
        auto r = control.run ("add-effect", obj ({ { "track", "master" }, { "type", kind }, { "settings", settings }, { "reason", why } }));
        const auto id = r["result"]["id"].toString();
        for (auto* fx : session.masterChain())
            if (fx->itemID.toString() == id) { fx->state.setProperty (masteringId, true, nullptr); return fx; }
        throw CommandError ("the " + kind.toStdString() + " couldn't be added to the master");
    }
    void setMastering (CDEffect* fx, const juce::var& settings, const juce::String& why)
    {
        control.run ("set-effect", obj ({ { "track", "master" }, { "effect", fx->itemID.toString() }, { "settings", settings }, { "on", true }, { "reason", why } }));
    }
    Measure renderMeasure (const juce::String& what)
    {
        say (what);
        auto f = tmp.getChildFile ("master.wav");
        if (! session.renderMix (f, 32)) throw CommandError ("the mix couldn't be rendered");
        auto m = analysis::measureFile (f);
        if (! m.ok) throw CommandError ("the mix is too short or silent to master");
        return m;
    }

    void masterStart()
    {
        if (stage() == "stems") throw CommandError ("press MIX first: the master is made from a finished mix");
        refM = measureReference();
        auto s = control.run ("session", {});
        // the mix's level moves into the mastering chain; the master fader goes to 0 dB
        const double mixLevel = session.masterVolumeDb();
        auto* trim = masteringFx ("trim");
        if (trim == nullptr)
            trim = addMastering ("trim", obj ({ { "gain_db", juce::jlimit (-24.0, 24.0, mixLevel) } }),
                                 "The mix comes into the mastering chain at the level it was finished at (true peak -6 dBFS)");
        else
            setMastering (trim, obj ({ { "gain_db", juce::jlimit (-24.0, 24.0, trim->stored (trim->indexOf ("gain_db")) + mixLevel) } }),
                          "The mix comes into the mastering chain at the level it was finished at");
        if (std::abs (mixLevel) > 0.05)
            control.run ("set-master", obj ({ { "volume_db", 0.0 }, { "reason", "The master fader at 0 dB: the mastering chain sets the level now" } }));
        for (auto* kind : { "eq", "compressor", "limiter" })
            if (auto* fx = masteringFx (kind)) if (! fx->isEnabled())
                setMastering (fx, juce::var (new juce::DynamicObject()), "Back on for mastering");
        fraction = 0.1;
        tasks.push_back ([this] { masterTone(); });
    }

    void masterTone()
    {
        auto m = renderMeasure ("Mastering: listening to the mix");
        auto d = [&] (int k) { return m.share[k] - refM.share[k]; };
        auto move = [] (double diff) { return std::abs (diff) < 1.5 ? 0.0 : std::round (juce::jlimit (-2.0, 2.0, -0.5 * diff) * 10.0) / 10.0; };
        const double low = move (0.5 * (d (0) + d (1))), lowMid = move (d (2)), presence = move (0.5 * (d (4) + d (5))), air = move (d (6));
        auto* eq = masteringFx ("eq");
        const double was[4] { eq ? eq->stored (eq->indexOf ("low_db")) : 0.0, eq ? eq->stored (eq->indexOf ("mid1_db")) : 0.0,
                              eq ? eq->stored (eq->indexOf ("mid2_db")) : 0.0, eq ? eq->stored (eq->indexOf ("high_db")) : 0.0 };
        auto settings = obj ({ { "low_db", juce::jlimit (-3.0, 3.0, was[0] + low) }, { "low_hz", 100 },
                               { "mid1_db", juce::jlimit (-3.0, 3.0, was[1] + lowMid) }, { "mid1_hz", 350 }, { "mid1_q", 0.7 },
                               { "mid2_db", juce::jlimit (-3.0, 3.0, was[2] + presence) }, { "mid2_hz", 4000 }, { "mid2_q", 0.7 },
                               { "high_db", juce::jlimit (-3.0, 3.0, was[3] + air) }, { "high_hz", 10000 } });
        const juce::String why = "Broad tone moves (never more than 3 dB) that bring the whole mix toward the reference: low end "
                                 + juce::String (d (0) * 0.5 + d (1) * 0.5, 1) + " dB, low mids " + juce::String (d (2), 1) + ", presence "
                                 + juce::String (0.5 * (d (4) + d (5)), 1) + ", air " + juce::String (d (6), 1) + " dB against it";
        if (eq == nullptr) addMastering ("eq", settings, why);
        else if (low != 0 || lowMid != 0 || presence != 0 || air != 0) setMastering (eq, settings, why);

        // glue: about 2 dB off the loudest moments, slow enough to keep the drums' punch
        const double thr = juce::jlimit (-40.0, -6.0, std::round ((m.lufs + 8.0) * 10.0) / 10.0);
        auto glue = obj ({ { "threshold_db", thr }, { "ratio", 2.0 }, { "attack_ms", 30 }, { "release_ms", 150 }, { "makeup_db", 0.0 } });
        const juce::String gwhy = "Glue: 2:1 from " + juce::String (thr, 1) + " dB (8 dB above the mix's average loudness), a slow 30 ms attack so the drums keep their punch";
        if (auto* c = masteringFx ("compressor")) setMastering (c, glue, gwhy);
        else addMastering ("compressor", glue, gwhy);
        if (masteringFx ("limiter") == nullptr)
            addMastering ("limiter", obj ({ { "gain_db", 0.0 }, { "ceiling_db", masterPeakDb - 0.3 }, { "release_ms", 100 } }),
                          "The limiter: the master's loudness, with no peak past the ceiling");
        fraction = 0.3;
        tasks.push_back ([this] { masterLevel (1); });
    }

    void masterLevel (int n)
    {
        auto* lim = masteringFx ("limiter");
        if (lim == nullptr) throw CommandError ("the limiter is missing from the master");
        auto m = renderMeasure ("Mastering: setting the loudness (" + juce::String (n) + ")");
        const double gain = lim->stored (lim->indexOf ("gain_db")), ceiling = lim->stored (lim->indexOf ("ceiling_db"));
        const bool loudOk = std::abs (m.lufs - masterLufs) <= 0.3, peakOk = m.truePeakDb <= masterPeakDb + 0.02;
        if ((loudOk && peakOk) || n >= 10)
        {
            if (! (loudOk && peakOk))
                summary.add ("The master landed at " + juce::String (m.lufs, 1) + " LUFS, true peak " + juce::String (m.truePeakDb, 1) + " dBFS (as close as it would go).");
            tasks.push_back ([this, m] { masterFinish (m); });
            return;
        }
        // how much louder each dB of gain makes it (less as the limiter works harder), from the last try
        double slope = 1.0;
        if (n > 1 && std::abs (gain - lastGain) > 0.05) slope = juce::jlimit (0.15, 1.0, (m.lufs - lastLufs) / (gain - lastGain));
        lastGain = gain; lastLufs = m.lufs;
        const double newGain = juce::jlimit (0.0, 30.0, std::round ((gain + juce::jlimit (-6.0, 12.0, (masterLufs - m.lufs) / slope)) * 100.0) / 100.0);
        const double newCeiling = peakOk ? ceiling : juce::jlimit (-12.0, 0.0, ceiling - (m.truePeakDb - masterPeakDb) - 0.05);
        setMastering (lim, obj ({ { "gain_db", newGain }, { "ceiling_db", std::round (newCeiling * 100.0) / 100.0 } }),
                      "The master measured " + juce::String (m.lufs, 1) + " LUFS (true peak " + juce::String (m.truePeakDb, 1) + " dBFS); the limiter's gain goes to "
                      + juce::String (newGain, 1) + " dB to reach " + juce::String (masterLufs, 0) + " LUFS with the true peak under " + juce::String (masterPeakDb, 0) + " dBFS");
        fraction = juce::jmin (0.9, 0.3 + 0.08 * n);
        tasks.push_back ([this, n] { masterLevel (n + 1); });
    }

    void masterFinish (const Measure& m)
    {
        fraction = 0.95;
        say ("Exporting the master");
        auto dir = session.isProject() ? session.bouncesFolder()
                                       : juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("CDMC Crucible").getChildFile ("Bounces");
        dir.createDirectory();
        auto base = session.file() != juce::File() ? session.file().getFileNameWithoutExtension() : juce::String ("Mix");
        masterFile = dir.getNonexistentChildFile (base + " - Master", ".wav", false);
        if (! session.renderMix (masterFile, 24)) throw CommandError ("the master couldn't be exported");
        auto* lim = masteringFx ("limiter");
        summary.add ("Mastered to " + juce::String (m.lufs, 1) + " LUFS with the true peak at " + juce::String (m.truePeakDb, 1) + " dBFS (the limiter adds "
                     + juce::String (lim != nullptr ? lim->stored (lim->indexOf ("gain_db")) : 0.0, 1) + " dB). Exported: " + masterFile.getFileName());
        if (lim != nullptr && lim->stored (lim->indexOf ("gain_db")) > 12.0)
            summary.add ("The mix is very dynamic, so the limiter works hard to get there. If the master sounds squashed, more compression "
                         "in the mix (REFINE after turning up the compressors you want harder) lets the limiter do less.");
        session.edit().state.setProperty (stageId, "mastered", nullptr);
        saveSnapshot();
        try { control.run ("keep", obj ({ { "change", "all" } })); } catch (const std::exception&) {}
        say ("Mastered");
    }
};
} // namespace cdd

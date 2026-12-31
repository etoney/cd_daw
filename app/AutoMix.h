#pragma once
// Crucible's own mix engine: MIX, REFINE and MASTER.
//   MIX     the stems in, one press: DI tracks muted, drums lined up, gain staged, starting chains, then passes
//           (render, measure against the reference, balance, tone, dynamics) until the mix stops getting closer,
//           ending with its true peak at -6 dBFS. No approvals.
//   REFINE  after the user's own changes: whatever they changed is kept as they left it (locked), and the rest
//           of the mix is fitted around it with the same passes.
//   MASTER  the mastering chain on the master: tone, a clipper and a limiter to -9 LUFS with the true peak at -1 dBFS,
//           then the master is exported to the project's Bounces folder.
// The rules are the same as Overlord's (cd_mix_system overlord/chainmatch.py), so Claude and Crucible agree.
#include "DawControl.h"
#include "Analysis.h"
#include "Targets.h"
#include "RefFit.h"
#include <map>
#include <regex>
#include <deque>
#include <set>

namespace cdd
{
class AutoMix : private juce::Timer
{
public:
    static constexpr double stagedDb = -18.0;        // where gain staging puts every stem
    static constexpr double mixPeakDb = -6.0;        // the end of a mix: headroom for the master
    // what MASTER aims at: the session's main target (Loud rock, -9 LUFS at -1 dBTP, unless another is chosen)
    double masterLufs = -9.0, masterPeakDb = -1.0;
    void readTarget()
    {
        const auto t = Targets::main (session.edit().state);
        masterLufs = t.lufs;
        masterPeakDb = t.peakDb;
    }
    static constexpr double masterMoreSquash = 2.0;  // the master (clipper + limiter) cleanly takes about this much peak-to-loudness off the mix
    static constexpr double maxLimiting = 8.0;       // the most the master's limiter may take off the loudest peaks
    static constexpr int maxPasses = 6;
    static constexpr double leadDoubleUnder = 7.0;    // a lead vocal's double sits this far under it (while both sing)
    static constexpr double backingEachUnder = 6.0;
    // FX start well back (Dec 2026: the user brings them forward on their turn): 15 under the lead while they play
    static constexpr double fxUnderLead = 15.0;      // an FX track (riser, hit, noise) this far under the lead vocal while it plays
    static constexpr double fxTopUnderLead = 8.0;    // and its loudest moment at least this far under the lead   // each backing or harmony vocal at least this far under the lead
    static constexpr double backingAllUnder = 3.0;    // and all of them together at least this far under it

    AutoMix (Session& s, DawControl& c) : session (s), control (c)
    {
        control.untouchedMix = [this] { return stage() != "stems" && ! isRunning() && (! mixTouched() || onlyReviewed()); };
        control.reviewFixed = [this] { session.edit().state.setProperty ("cdReviewMark", mixMark (control.run ("session", {})), nullptr); };
        // the review's own fixes aren't the user's changes: what the user changed is noted before them, and they're part of
        // the mix from then on. So when the user changes something after a review, REFINE keeps that and fits everything
        // else again, the fixes too (the user's call, 2026-12-23: an earlier review's fixes may not suit the new mix).
        control.reviewStarts = [this] { if (stage() == "stems" || isRunning()) return; findUserChanges (control.run ("session", {})); saveLocks(); };
        control.reviewEnds = [this] { if (stage() == "stems" || isRunning()) return; saveSnapshot(); };
    }
    ~AutoMix() override { stopTimer(); control.untouchedMix = nullptr; control.reviewFixed = nullptr; control.reviewStarts = nullptr; control.reviewEnds = nullptr; }

    std::function<void()> onProgress;   // on the message thread, after each step

    //==============================================================================
    /** Starts MIX / REFINE / MASTER in the background (a step at a time on the message thread) and returns. */
    juce::var start (const juce::String& what)
    {
        begin (what);
        RenderControl::keepWindowAlive = true;   // STOP answers at once, even in the middle of a render
        analysis::breatheHook() = []
        {   // long measurements let the window answer too, and STOP ends them
            RenderControl::pump();
            if (RenderControl::stop.load()) throw std::runtime_error ("stopped");
        };
        startTimer (120);   // the working window shows first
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
        if (args.hasProperty ("lazy")) setLazyMode ((bool) args["lazy"]);   // Lazy Mode on or off (MIX then goes on through MASTER)
        if (args.hasProperty ("vocals"))
        {   // where the vocals sit (MIX and REFINE use it)
            const int i = vocalPlacementByName (args["vocals"].toString());
            if (i < 0) throw CommandError ("vocals: one of Buried, In the band, Balanced, Forward, Up front");
            if (cmd == "mix") { if (isRunning()) throw CommandError ("Crucible is already working"); setVocalPlacement (i); }   // MIX starts from it
            else changeVocalPlacement (i);   // after a mix: the vocals move now
        }
        if (args.hasProperty ("sound"))
        {   // the sound to mix toward (the next MIX uses it)
            const int i = soundByName (args["sound"].toString());
            if (i < 0) throw CommandError ("sound: one of Reference, Tight and Bright, Deep and Heavy, Warm and Vintage");
            if (isRunning()) throw CommandError ("Crucible is already working");
            session.setSound (i);
        }
        if (cmd == "mix-status") return status();
        if (cmd == "lineup") return lineup();
        if (cmd == "export")
        {
            if (isRunning()) throw CommandError ("Crucible is already working (" + runKind.toStdString() + "): wait for it, or ask mix-status");
            ExportOpts o;
            o.stems = (bool) args.getProperty ("stems", false);
            o.mix = (bool) args.getProperty ("mix", false);
            auto m = args.getProperty ("masters", juce::var());
            if (auto* a = m.getArray()) { for (auto& v : *a) o.masters.add (v.toString()); }
            else if (m.isString() && m.toString().isNotEmpty()) o.masters.add (m.toString());
            else if ((bool) m) o.masters = Targets::ticked (session.edit().state);
            for (auto& id : o.masters) if (Targets::find (id).id.isEmpty()) throw CommandError ("no target '" + id.toStdString() + "' (daw_targets lists them)");
            auto given = args.getProperty ("folder", "").toString().trim();
            if (given.startsWith ("~"))   // only a leading ~ is home (Windows' short names have ~ inside them)
                given = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName() + given.substring (1);
            o.folder = given.isNotEmpty() && juce::File::isAbsolutePath (given) ? juce::File (given) : exportFolder();
            if (! o.stems && ! o.mix && o.masters.isEmpty()) throw CommandError ("nothing to export: stems, mix and/or masters");
            exportOpts = o;
        }
        if (cmd == "mix") withPitch = (bool) args.getProperty ("pitch", true);
        if ((bool) args.getProperty ("wait", false)) return runNow (cmd);
        return start (cmd);
    }

    /** Where the vocals sit against the band (asked with pitch correction before MIX; Mix > Vocal Placement; Claude
        recommends one with its reference suggestions). Moves the lead vocal's balance target, with its doubles and
        the backing vocals; the session remembers it. Balanced (+1 dB) unless set. */
    struct VocalPlacement { const char* name; double db; const char* sound; };
    static const std::array<VocalPlacement, 5>& vocalPlacements()
    {
        static const std::array<VocalPlacement, 5> v { {
            { "Buried",      -1.5, "the voice is one of the instruments (shoegaze, some doom and sludge)" },
            { "In the band",  0.0, "wall of guitars, the vocal inside it (a lot of metal)" },
            { "Balanced",     1.0, "the vocal just on top of the band (the default)" },
            { "Forward",      3.0, "the singer leads (classic and hard rock, most radio rock)" },
            { "Up front",     4.5, "the vocal well over everything (ballads, singer-led songs)" } } };
        return v;
    }
    static constexpr int vocalDefault = 2;
    /** 0 the reference song, 1 to 3 a sound profile, -1 no such name. */
    static int soundByName (const juce::String& n)
    {
        const auto want = n.trim().replace ("_", " ");
        if (want.equalsIgnoreCase ("reference")) return 0;
        int i = 1;
        for (auto& p : soundProfiles()) { if (want.equalsIgnoreCase (p.name)) return i; ++i; }
        return -1;
    }
    int vocalPlacement() const { return juce::jlimit (0, 4, (int) session.edit().state.getProperty ("cdVocalPlacement", vocalDefault)); }
    /** undoable: in the same undo step as the vocal moves that go with it (just made). */
    void setVocalPlacement (int i, bool undoable = false)
    { session.edit().state.setProperty ("cdVocalPlacement", juce::jlimit (0, 4, i), undoable ? &session.edit().getUndoManager() : nullptr); }
    static int vocalPlacementByName (const juce::String& n)
    {
        for (int i = 0; i < 5; ++i)
            if (n.trim().equalsIgnoreCase (vocalPlacements()[(size_t) i].name) || n.trim().replace ("_", " ").equalsIgnoreCase (vocalPlacements()[(size_t) i].name)) return i;
        return -1;
    }
    /** A new placement after the mix: the vocals move there now (lead vocals, their doubles and the backing vocals, by
        the difference, as one undoable change), so it can be heard before REFINE or MASTER. Before a mix it's only
        remembered for MIX. Returns how far they moved (dB). */
    double changeVocalPlacement (int i)
    {
        i = juce::jlimit (0, 4, i);
        const int was = vocalPlacement();
        if (i == was) return 0.0;
        if (isRunning()) throw CommandError ("Crucible is working (" + runKind.toStdString() + "): set vocals when it's done");
        const double delta = vocalPlacements()[(size_t) i].db - vocalPlacements()[(size_t) was].db;
        juce::Array<juce::var> steps;
        bool bandMoved = false;
        if (stage() != "stems")
        {
            auto s = control.run ("session", {});
            juce::Array<juce::var> vox, band;
            double topVox = -100;
            if (auto* ts = s["tracks"].getArray())
                for (auto& t : *ts)
                {
                    const auto role = t["role"].toString();
                    if (role == "Lead Vocal" || role == "Backing Vocal") { vox.add (t); topVox = juce::jmax (topVox, (double) t["volume_db"]); }
                    else if (role != "FX" && ! (bool) t.getProperty ("mute", false)) band.add (t);   // FX stay put: they follow the lead
                }
            // a fader stops at +6 dB: when a vocal can't go up that far, the band comes down instead (the same move)
            bandMoved = ! vox.isEmpty() && topVox + delta > 6.0;
            for (auto& t : bandMoved ? band : vox)
                steps.add (obj ({ { "command", "set-track" }, { "track", t["id"] }, { "change_db", bandMoved ? -delta : delta } }));
            if (vox.isEmpty()) steps.clear();
        }
        if (! steps.isEmpty())
            control.run ("batch", obj ({ { "steps", steps },
                                         { "reason", juce::String ("Vocals ") + vocalPlacements()[(size_t) was].name + " to " + vocalPlacements()[(size_t) i].name + ": "
                                                     + (bandMoved ? "the band down " + juce::String (std::abs (delta), 1) + " dB (the vocals' faders are near the top)"
                                                                  : "every vocal " + juce::String (delta > 0 ? "up " : "down ") + juce::String (std::abs (delta), 1) + " dB") } }));
        setVocalPlacement (i, ! steps.isEmpty());
        return steps.isEmpty() ? 0.0 : delta;
    }
    /** How far the vocals move from the balance table's places (which are Balanced). */
    double vocalShift() const { return vocalPlacements()[(size_t) vocalPlacement()].db - vocalPlacements()[(size_t) vocalDefault].db; }

    /** Lazy Mode: START MIX, or START REFINE after your turn, goes on through MASTER by itself (the session remembers it). */
    /** API Mode: true when Claude is to review a Lazy MIX before MASTER; the run stops at the mix and the view goes on after. */
    std::function<bool()> holdForReview;
    bool lazyMode() const { return (bool) session.edit().state.getProperty ("cdLazy", false); }
    /** How MIX lays out the drums left to right: as the audience sees the kit (the default: hi-hat on the right for a
        right-handed drummer) or as the drummer sits (hi-hat on the left). Mix > Drum Perspective; used by the next MIX. */
    bool drumsAudienceView() const { return ! (bool) session.edit().state.getProperty ("cdDrummerView", false); }
    void setDrumsAudienceView (bool a) { session.edit().state.setProperty ("cdDrummerView", ! a, nullptr); }
    /** A stereo stem's left against right (dB, above 0: the left is louder) in one band, lo..hi Hz (hi 0: no top).
        0 when it can't be read or isn't stereo. Reads at most the first 10 minutes. */
    static double bandLeftOverRightDb (const juce::File& f, float lo, float hi)
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd { fm.createReaderFor (f) };
        if (rd == nullptr || rd->numChannels < 2 || rd->sampleRate <= 0) return 0.0;
        const int chunk = 65536;
        const juce::int64 len = juce::jmin (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 600));
        juce::AudioBuffer<float> b (2, chunk);
        using IIR = juce::dsp::IIR::Filter<float>;
        IIR h[2][2], l[2][2];   // two 2nd-order stages each side: 24 dB/oct
        for (auto& side : h) for (auto& st : side) *st.coefficients = *juce::dsp::IIR::Coefficients<float>::makeHighPass (rd->sampleRate, lo, 0.7071f);
        if (hi > 0) for (auto& side : l) for (auto& st : side) *st.coefficients = *juce::dsp::IIR::Coefficients<float>::makeLowPass (rd->sampleRate, hi, 0.7071f);
        double e[2] { 0, 0 };
        for (juce::int64 pos = 0; pos < len; pos += chunk)
        {
            const int n = (int) juce::jmin ((juce::int64) chunk, len - pos);
            rd->read (&b, 0, n, pos, true, true);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < n; ++i)
                {
                    float v = h[c][1].processSample (h[c][0].processSample (b.getSample (c, i)));
                    if (hi > 0) v = l[c][1].processSample (l[c][0].processSample (v));
                    e[c] += (double) v * v;
                }
        }
        if (e[0] < 1e-9 || e[1] < 1e-9) return 0.0;
        return 10.0 * std::log10 (e[0] / e[1]);
    }
    /** Which way a set of stereo drum stems was mixed: > 0 as the drummer sits (hi-hat and high toms on the left),
        < 0 as the audience sees it, 0 can't tell. Read first from a stereo toms stem (the high toms' band leans the
        other way from the floor tom's: in "Freedom" 152 Hz toms left, 101 Hz right, an 8 dB difference), else from the
        overheads' high end (the hi-hat side is the louder). A cymbals stem isn't used: crashes and the ride sit both sides. */
    static double drumStemsDrummerSide (const juce::Array<juce::var>& wideDrums)
    {
        auto fileOf = [] (const juce::var& t) { auto* cl = t["clips"].getArray(); return cl != nullptr && ! cl->isEmpty() ? juce::File ((*cl)[0]["file"].toString()) : juce::File(); };
        for (auto& t : wideDrums)
            if (t["role"].toString() == "Toms")
            {
                const auto f = fileOf (t);
                const double d = bandLeftOverRightDb (f, 140.0f, 300.0f) - bandLeftOverRightDb (f, 60.0f, 110.0f);
                if (std::abs (d) >= 3.0) return d;
            }
        for (auto& t : wideDrums)
            if (t["role"].toString() == "Overheads" || t["role"].toString() == "Drums")
                if (const double d = bandLeftOverRightDb (fileOf (t), 6000.0f, 0.0f); std::abs (d) >= 1.5) return d;
        return 0.0;
    }
    /** Pitch correction in this MIX: the user answers when starting MIX (Claude passes pitch=true/false). On unless
        it's turned off there; off, MIX adds no Pitch anywhere. */
    bool withPitch = false;
    void setLazyMode (bool on) { session.edit().state.setProperty ("cdLazy", on, nullptr); }
    bool isRunning() const { return inStep || ! tasks.empty(); }   // the step in progress counts: MIX isn't done until it ends
    bool inAStep() const { return inStep; }
    /** In the middle of a render that STOP can cut short. */
    bool busyRendering() const { return inStep && rendering; }
    bool rendering = false;
    /** STOP on the working window: nothing more is done. What was done so far stays (and can be undone). Stopped
        during the passes of MIX or REFINE, the mix counts as mixed, and whatever the user changes next is kept by
        REFINE; stopped earlier in MIX, MIX starts over. */
    void stop()
    {
        if (tasks.empty() && ! inStep) return;
        stopTimer();
        tasks.clear();
        if (inStep) { stopping = true; RenderControl::stop = true; }   // the render in progress ends now
        if (runKind == "master") stagesFrom (1, true);   // the stages heard again, as far as they got
        const auto where = doingNow;
        if ((runKind == "mix" || runKind == "refine") && pass > 0)
        {
            session.edit().state.setProperty (stageId, "mixed", nullptr);
            saveSnapshot();   // what the user changes from here on is theirs: REFINE keeps it
            session.edit().state.removeProperty (mixMarkId, nullptr);   // unfinished: REFINE has work to do even if nothing changes
            summary.add ("You stopped it at \"" + where + "\". Make your changes, then REFINE carries on and keeps them.");
        }
        else if (runKind == "export")
        {
            restoreAfterExport();
            summary.add ("You stopped the export at \"" + where + "\". The files already written stay.");
        }
        else if (runKind == "master")
            summary.add ("You stopped MASTER at \"" + where + "\". Change what you like, then MASTER again.");
        else
            summary.add ("You stopped MIX at \"" + where + "\", before its passes. START MIX to begin again.");
        doingNow = "Stopped";
        finished();
        if (! inStep) { unfreezeMix(); RenderControl::keepWindowAlive = false; analysis::breatheHook() = nullptr; }   // else when the step ends
        if (onProgress) onProgress();
    }
    const juce::String& kind() const { return runKind; }
    int passNow() const { return pass; }
    /** Stops (another session is being opened). */
    void cancel()
    {
        stopTimer();
        if (! tasks.empty()) { tasks.clear(); error = "stopped (the session changed)"; }
        holdPlayback = nullptr;
        mixFxOff.clear(); proxy = nullptr;   // nothing of the old Edit kept past it (an effect that outlives its Edit crashes)
    }
    /** The reference isn't the one this mix was made toward: the next MIX starts over from the stems. */
    bool startsOver() const
    {
        if (stage() == "stems") return false;
        const auto was = session.edit().state[Session::mixedTowardId].toString(), now = session.referenceKey();
        return was.isNotEmpty() && now.isNotEmpty() && was != now;
    }
    /** Anything that shapes the mix is different from how the last MIX or REFINE left it (or that one didn't finish, or
        the mix is from before Crucible kept track): there's something for REFINE to do. Quick: nothing is listened to. */
    bool mixTouched()
    {
        const auto was = session.edit().state[mixMarkId].toString();
        if (! oldCleanups().isEmpty()) return true;
        return was.isEmpty() || was != mixMark (control.run ("session", {}));
    }
    /** Nothing but a Claude review's fixes since the mix: REFINE leaves it all alone (the mix goes out as it is, and on to
        MASTER). Refitting the rest around them would undo what the review was for (the user's call, 2026-12-23). */
    bool onlyReviewed()
    {
        const auto was = session.edit().state["cdReviewMark"].toString();
        return was.isNotEmpty() && oldCleanups().isEmpty() && was == mixMark (control.run ("session", {}));
    }
    /** Tracks whose Clean-up (still on) was read by an older rule than this version's. */
    static constexpr int cleanRule = 2;
    juce::StringArray oldCleanups() const
    {
        juce::StringArray out;
        if ((int) session.edit().state.getProperty (cleanRuleId, 0) >= cleanRule) return out;
        for (auto* t : session.tracks())
            if (auto* cu = dynamic_cast<CleanupEffect*> (Session::firstOfKind (*t, "cleanup")); cu != nullptr && cu->isEnabled() && cleanup::ruleFor (Session::role (*t)) != nullptr)
                out.add (t->itemID.toString());
        return out;
    }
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
        return obj ({ { "stage", stage() }, { "mix_starts_over", startsOver() }, { "running", isRunning() }, { "doing", runKind }, { "step", doingNow },
                      { "progress", round3 (fraction) }, { "pass", pass }, { "summary", juce::var (summary) },
                      { "error", error.isEmpty() ? juce::var() : juce::var (error) }, { "kept_as_you_left_them", juce::var (lockedNames) },
                      { "master_file", masterFile.getFullPathName() }, { "exported", juce::var (exported) }, { "lazy_mode", lazyMode() },
                      { "vocals", juce::String (vocalPlacements()[(size_t) vocalPlacement()].name) },
                      { "sound", session.sound() == 0 ? juce::String ("Reference") : session.soundName() },
                      { "review_request", session.edit().state.getProperty ("cdReviewRequest").toString() } });
    }

private:
    //==============================================================================
    struct Base { const char* kind; juce::var settings; double mix; };
    /** What each folder's own chain (its bus) starts with. The tracks are summed into it, then its level. */
    static const std::map<juce::String, std::vector<Base>>& busBase()
    {
        static const std::map<juce::String, std::vector<Base>> m {
            // the kit hits as one; half dry, half glued (parallel compression)
            { "Drums", { { "dominatrix", obj ({ { "discipline", 0.5 }, { "saturation", 0.2 }, { "type", 0 }, { "analog", 0.2 }, { "ceiling", 2 } }), 0.5 } } },
            // the wall of guitars sits as one; a little low-mid mud out of the sum
            { "Rhythm Guitars", { { "dominatrix", obj ({ { "discipline", 0.25 }, { "saturation", 0.1 }, { "type", 0 }, { "analog", 0.0 }, { "ceiling", 2 } }), 1.0 },
                                  { "eq", obj ({ { "highpass_hz", 80 }, { "mid3_hz", 350 }, { "mid3_db", -1.5 }, { "mid3_q", 1.0 } }), 1.0 } } },
            // one space and one echo for the lead vocals: the damped plate, a short tail (1.5 s) that darkens as it fades,
            // late enough to leave the words clear, as wide as the plate is (no more), and turned down a little while the
            // singer sings so it blooms between the lines. (Up to 1.0.9: the Iron Plate at 2.6 s and 14%, see oldReverbs.)
            { "Lead Vocals", { { "reverb", obj ({ { "space", 8 }, { "size", reverbSize (1.5) }, { "sync", 1 }, { "predelay_ms", 40 }, { "lowcut_hz", 300 }, { "highcut_hz", 8000 },
                                                  { "width", 0.6 }, { "duck", 0.35 } }), 0.10 },
                               { "delay", obj ({ { "mode", 1 }, { "sync", 6 }, { "time_ms", 375 }, { "feedback", 0.2 }, { "tone_hz", 4000 } }), 0.08 } } },
            // the backing vocals glued, de-essed together, and set back a little further than the lead
            { "Backing Vocals", { { "dominatrix", obj ({ { "discipline", 0.3 }, { "saturation", 0.1 }, { "type", 0 }, { "analog", 0.0 }, { "ceiling", 2 } }), 1.0 },
                                  { "de-esser", obj ({ { "freq_hz", 6000 }, { "amount_db", 6 }, { "threshold_db", -14 } }), 1.0 },
                                  { "reverb", obj ({ { "space", 13 }, { "size", reverbSize (2.0) }, { "sync", 1 }, { "predelay_ms", 20 }, { "lowcut_hz", 300 }, { "highcut_hz", 7000 },
                                                     { "width", 0.7 } }), 0.16 } } } };   // the Chapel: a soft hall behind the lead
        return m;
    }
    static const std::map<juce::String, std::vector<Base>>& roleBase()
    {
        static const std::map<juce::String, std::vector<Base>> m {
            { "Lead Vocal", { { "eq", obj ({ { "character", 1 }, { "highpass_hz", 90 } }), 1.0 },
                              { "leveler", obj ({ { "sections", 1 }, { "range_db", 6 }, { "speed", 0.5 }, { "gate_db", -50 } }), 1.0 },
                              { "compressor", obj ({ { "mode", 1 }, { "threshold_db", -22 }, { "ratio", 3 }, { "attack_ms", 5 }, { "release_ms", 120 }, { "sc_hpf_hz", 100 }, { "colour", 0.4 } }), 1.0 },
                        { "saturation", obj ({ { "mode", 0 }, { "drive_db", 3 }, { "tone_hz", 16000 }, { "auto_gain", 1 }, { "output_db", 0 } }), 0.25 },
                              { "de-esser", obj ({ { "freq_hz", 5500 }, { "amount_db", 6 }, { "threshold_db", -10 } }), 1.0 },
                              { "resonance", obj ({ { "depth_db", 3 }, { "low_hz", 800 }, { "high_hz", 6000 } }), 1.0 } } },   // its reverb and echo: the Lead Vocals bus
            { "Backing Vocal", { { "eq", obj ({ { "character", 1 }, { "highpass_hz", 120 } }), 1.0 },
                                 { "leveler", obj ({ { "sections", 1 }, { "range_db", 3 }, { "speed", 0.4 }, { "gate_db", -50 } }), 1.0 },
                                 { "compressor", obj ({ { "mode", 1 }, { "threshold_db", -22 }, { "ratio", 4 }, { "attack_ms", 5 }, { "release_ms", 120 }, { "sc_hpf_hz", 120 }, { "colour", 0.4 } }), 1.0 },
                                 { "de-esser", obj ({ { "freq_hz", 5500 }, { "amount_db", 8 }, { "threshold_db", -12 } }), 1.0 } } },   // reverb: the Backing Vocals bus
            { "Lead Guitar", { { "deadair", obj ({ { "release", 0.25 } }), 1.0 },
                               { "eq", obj ({ { "character", 2 }, { "highpass_hz", 90 }, { "lowpass_hz", 12000 } }), 1.0 },
                               { "leveler", obj ({ { "sections", 1 }, { "range_db", 5 }, { "speed", 0.3 }, { "gate_db", -45 } }), 1.0 },
                               { "compressor", obj ({ { "mode", 2 }, { "threshold_db", -20 }, { "ratio", 3 }, { "attack_ms", 10 }, { "release_ms", 150 }, { "sc_hpf_hz", 100 }, { "colour", 0.4 } }), 1.0 },
                               { "resonance", obj ({ { "depth_db", 4 }, { "low_hz", 1500 }, { "high_hz", 8000 } }), 1.0 },
                               { "delay", obj ({ { "mode", 1 }, { "sync", 6 }, { "time_ms", 375 }, { "feedback", 0.25 }, { "tone_hz", 4500 } }), 0.12 },
                               { "reverb", obj ({ { "space", 14 }, { "size", reverbSize (1.8) }, { "sync", 1 }, { "predelay_ms", 25 }, { "lowcut_hz", 300 }, { "highcut_hz", 7000 },
                                                  { "width", 0.6 } }), 0.08 } } },   // the Opera House, under the echo
            { "Rhythm Guitar", { { "deadair", obj ({ { "release", 0.6 } }), 1.0 },
                                 { "eq", obj ({ { "character", 2 }, { "highpass_hz", 80 }, { "lowpass_hz", 13000 } }), 1.0 },
                                 { "compressor", obj ({ { "mode", 3 }, { "threshold_db", -19 }, { "ratio", 2.5 }, { "attack_ms", 15 }, { "release_ms", 150 }, { "sc_hpf_hz", 120 }, { "colour", 0.3 } }), 1.0 },
                                 { "resonance", obj ({ { "depth_db", 4 }, { "low_hz", 1500 }, { "high_hz", 8000 } }), 1.0 } } },
            { "Acoustic Guitar", { { "eq", obj ({ { "character", 1 }, { "highpass_hz", 80 } }), 1.0 },
                                   { "compressor", obj ({ { "mode", 1 }, { "threshold_db", -21 }, { "ratio", 3 }, { "attack_ms", 10 }, { "release_ms", 150 }, { "sc_hpf_hz", 80 }, { "colour", 0.4 } }), 1.0 },
                                   { "resonance", obj ({ { "depth_db", 3 }, { "low_hz", 200 }, { "high_hz", 6000 } }), 1.0 } } },
            { "Bass", { { "eq", obj ({ { "character", 1 }, { "highpass_hz", 35 } }), 1.0 },
                        { "multiband", obj ({ { "mode", 0 }, { "low_hz", 120 }, { "high_hz", 2500 }, { "low_threshold_db", -22 }, { "low_ratio", 3 } }), 1.0 },
                        { "compressor", obj ({ { "mode", 1 }, { "threshold_db", -21 }, { "ratio", 4 }, { "attack_ms", 20 }, { "release_ms", 150 }, { "sc_hpf_hz", 20 }, { "colour", 0.4 } }), 1.0 },
                        { "saturation", obj ({ { "mode", 1 }, { "drive_db", 6 }, { "tone_hz", 8000 }, { "auto_gain", 1 }, { "output_db", 0 } }), 0.4 } } },
            { "Kick", { { "eq", obj ({ { "character", 2 }, { "highpass_hz", 30 } }), 1.0 },
                        { "transient", obj ({ { "attack_db", 3 }, { "sustain_db", -2 } }), 1.0 },
                        { "compressor", obj ({ { "mode", 2 }, { "threshold_db", -16 }, { "ratio", 4 }, { "attack_ms", 15 }, { "release_ms", 100 }, { "sc_hpf_hz", 20 }, { "colour", 0.4 } }), 1.0 },
                        { "clipper", obj ({ { "drive_db", 1.5 }, { "ceiling_db", -6 }, { "shape", 0 } }), 1.0 } } },
            { "Snare", { { "eq", obj ({ { "character", 2 }, { "highpass_hz", 80 } }), 1.0 },
                         { "transient", obj ({ { "attack_db", 3 }, { "sustain_db", 0 } }), 1.0 },
                         { "compressor", obj ({ { "mode", 2 }, { "threshold_db", -16 }, { "ratio", 4 }, { "attack_ms", 10 }, { "release_ms", 120 }, { "sc_hpf_hz", 60 }, { "colour", 0.4 } }), 1.0 },
                        { "saturation", obj ({ { "mode", 0 }, { "drive_db", 5 }, { "tone_hz", 14000 }, { "auto_gain", 1 }, { "output_db", 0 } }), 0.3 },
                         { "clipper", obj ({ { "drive_db", 1.5 }, { "ceiling_db", -6 }, { "shape", 0 } }), 1.0 },
                         { "reverb", obj ({ { "space", 9 }, { "size", reverbSize (1.0) }, { "sync", 1 }, { "predelay_ms", 10 }, { "lowcut_hz", 350 }, { "width", 0.6 } }), 0.08 } } },   // the Gold Foil: a short, tight plate
            { "Toms", { { "eq", obj ({ { "character", 2 }, { "highpass_hz", 60 } }), 1.0 },
                        { "compressor", obj ({ { "mode", 2 }, { "threshold_db", -16 }, { "ratio", 4 }, { "attack_ms", 10 }, { "release_ms", 150 }, { "sc_hpf_hz", 40 }, { "colour", 0.4 } }), 1.0 },
                        { "clipper", obj ({ { "drive_db", 1.5 }, { "ceiling_db", -6 }, { "shape", 0 } }), 1.0 } } },
            { "Overheads", { { "eq", obj ({ { "character", 1 }, { "highpass_hz", 200 } }), 1.0 },
                             { "compressor", obj ({ { "mode", 3 }, { "threshold_db", -18 }, { "ratio", 2.5 }, { "attack_ms", 10 }, { "release_ms", 150 }, { "sc_hpf_hz", 150 }, { "colour", 0.3 } }), 1.0 } } },
            { "Room", { { "compressor", obj ({ { "mode", 2 }, { "threshold_db", -24 }, { "ratio", 20 }, { "attack_ms", 1 }, { "release_ms", 200 }, { "sc_hpf_hz", 20 }, { "colour", 0.6 } }), 0.4 } } },
            { "Hi-Hat", { { "eq", obj ({ { "character", 2 }, { "highpass_hz", 300 } }), 1.0 },
                          { "compressor", obj ({ { "mode", 3 }, { "threshold_db", -18 }, { "ratio", 2.5 }, { "attack_ms", 5 }, { "release_ms", 100 }, { "sc_hpf_hz", 200 }, { "colour", 0.3 } }), 1.0 } } },
            { "Cymbals", { { "eq", obj ({ { "character", 2 }, { "highpass_hz", 250 } }), 1.0 },
                           { "compressor", obj ({ { "mode", 3 }, { "threshold_db", -18 }, { "ratio", 2.5 }, { "attack_ms", 10 }, { "release_ms", 150 }, { "sc_hpf_hz", 200 }, { "colour", 0.3 } }), 1.0 } } },
            { "Drums", { { "eq", obj ({ { "character", 2 }, { "highpass_hz", 30 } }), 1.0 },
                         { "compressor", obj ({ { "mode", 3 }, { "threshold_db", -18 }, { "ratio", 3 }, { "attack_ms", 15 }, { "release_ms", 120 }, { "sc_hpf_hz", 60 }, { "colour", 0.3 } }), 1.0 } } },
            { "Percussion", { { "eq", obj ({ { "character", 2 }, { "highpass_hz", 150 } }), 1.0 },
                              { "compressor", obj ({ { "mode", 3 }, { "threshold_db", -18 }, { "ratio", 3 }, { "attack_ms", 5 }, { "release_ms", 120 }, { "sc_hpf_hz", 120 }, { "colour", 0.3 } }), 1.0 } } },
            { "Keys", { { "eq", obj ({ { "character", 1 }, { "highpass_hz", 60 } }), 1.0 },
                        { "compressor", obj ({ { "mode", 4 }, { "threshold_db", -20 }, { "ratio", 2.5 }, { "attack_ms", 15 }, { "release_ms", 200 }, { "sc_hpf_hz", 60 }, { "colour", 0.4 } }), 1.0 },
                        { "saturation", obj ({ { "mode", 0 }, { "drive_db", 4 }, { "tone_hz", 14000 }, { "auto_gain", 1 }, { "output_db", 0 } }), 0.3 } } },
            { "Piano", { { "eq", obj ({ { "character", 1 }, { "highpass_hz", 50 } }), 1.0 },
                         { "compressor", obj ({ { "mode", 4 }, { "threshold_db", -20 }, { "ratio", 2.5 }, { "attack_ms", 15 }, { "release_ms", 200 }, { "sc_hpf_hz", 50 }, { "colour", 0.4 } }), 1.0 },
                        { "saturation", obj ({ { "mode", 0 }, { "drive_db", 4 }, { "tone_hz", 14000 }, { "auto_gain", 1 }, { "output_db", 0 } }), 0.3 } } },
            { "Synth", { { "eq", obj ({ { "character", 1 }, { "highpass_hz", 50 } }), 1.0 },
                         { "compressor", obj ({ { "mode", 4 }, { "threshold_db", -20 }, { "ratio", 2.5 }, { "attack_ms", 15 }, { "release_ms", 200 }, { "sc_hpf_hz", 50 }, { "colour", 0.4 } }), 1.0 } } },
            { "Strings", { { "eq", obj ({ { "highpass_hz", 60 } }), 1.0 },
                           { "reverb", obj ({ { "space", 14 }, { "size", reverbSize (2.4) }, { "sync", 1 }, { "predelay_ms", 20 }, { "highcut_hz", 8000 }, { "width", 0.7 } }), 0.15 } } } };
        return m;
    }
    /** The starting effects for this kind of track or bus, in the profile's own style. */
    static std::vector<Base> styled (int style, const juce::String& owner, std::vector<Base> v)
    {
        if (style == 0) return v;
        auto find = [&] (const char* kind) -> Base* { for (auto& b : v) if (juce::String (b.kind) == kind) return &b; return nullptr; };
        auto put = [&] (const char* kind, std::initializer_list<std::pair<const char*, double>> vals, double mix = -1.0)
        {
            if (auto* b = find (kind))
            {
                b->settings = b->settings.clone();
                for (auto& [k, x] : vals) b->settings.getDynamicObject()->setProperty (k, x);
                if (mix >= 0) b->mix = mix;
            }
        };
        auto drop = [&] (const char* kind) { v.erase (std::remove_if (v.begin(), v.end(), [&] (const Base& b) { return juce::String (b.kind) == kind; }), v.end()); };
        auto colour = [&] (int mode, double drive, double tone, double mix)
        {
            if (find ("dominatrix")) return;   // a bus has its own glue
            if (find ("saturation")) { put ("saturation", { { "mode", mode }, { "drive_db", drive }, { "tone_hz", tone } }, mix); return; }
            auto at = std::find_if (v.begin(), v.end(), [] (const Base& b) { return juce::String (b.kind) == "compressor"; });
            Base b { "saturation", obj ({ { "mode", mode }, { "drive_db", drive }, { "tone_hz", tone }, { "auto_gain", 1 }, { "output_db", 0 } }), mix };
            v.insert (at == v.end() ? v.end() : at + 1, b);
        };
        const bool drum = juce::StringArray { "Kick", "Snare", "Toms", "Drums" }.contains (owner), over = juce::StringArray { "Overheads", "Hi-Hat", "Cymbals", "Percussion" }.contains (owner);
        if (style == 1)
        {   // clean and quick: FET and VCA, sharp hits, short bright spaces tucked back
            if (owner == "Lead Vocal")    { put ("compressor", { { "mode", 2 }, { "ratio", 4 }, { "attack_ms", 3 }, { "release_ms", 80 }, { "colour", 0.3 } }); put ("saturation", { { "mode", 2 }, { "drive_db", 3 } }, 0.15); }
            if (owner == "Backing Vocal") put ("compressor", { { "mode", 3 }, { "attack_ms", 3 }, { "release_ms", 90 }, { "colour", 0.2 } });
            if (owner == "Bass")          { put ("compressor", { { "mode", 2 }, { "attack_ms", 8 }, { "release_ms", 90 } }); put ("saturation", { { "mode", 2 }, { "drive_db", 8 }, { "tone_hz", 10000 } }, 0.4); }
            if (owner == "Kick" || owner == "Snare") { put ("transient", { { "attack_db", 5 }, { "sustain_db", -4 } }); put ("saturation", { { "mode", 2 }, { "drive_db", 4 } }, 0.2); }
            if (owner == "Room")          put ("compressor", {}, 0.25);
            if (owner == "Snare")         put ("reverb", { { "size", reverbSize (0.7) } }, 0.06);
            if (owner == "Lead Vocals")   put ("reverb", { { "size", reverbSize (1.1) }, { "predelay_ms", 50 }, { "highcut_hz", 11000 }, { "width", 0.8 }, { "duck", 0.5 } }, 0.08);
            if (owner == "Backing Vocals") put ("reverb", { { "space", 8 }, { "size", reverbSize (1.2) }, { "highcut_hz", 10000 }, { "width", 0.9 } }, 0.12);
        }
        else if (style == 2)
        {   // thick: tube and tape on the low end and guitars, a big drum room, darker spaces
            if (owner == "Lead Vocal")    { put ("compressor", { { "mode", 2 }, { "ratio", 4 }, { "colour", 0.6 } }); put ("saturation", { { "mode", 1 }, { "drive_db", 5 } }, 0.3); }
            if (owner == "Bass")          put ("saturation", { { "mode", 1 }, { "drive_db", 9 }, { "tone_hz", 6000 } }, 0.55);
            if (owner == "Rhythm Guitar") colour (1, 4, 9000, 0.3);
            if (owner == "Kick")          { put ("transient", { { "attack_db", 3 }, { "sustain_db", 2 } }); colour (0, 6, 9000, 0.4); }
            if (owner == "Snare")         { put ("transient", { { "attack_db", 3 }, { "sustain_db", 3 } }); put ("reverb", { { "space", 12 }, { "size", reverbSize (1.3) } }, 0.13); }
            if (owner == "Toms")          colour (0, 6, 9000, 0.4);
            if (owner == "Room")          put ("compressor", { { "colour", 0.9 } }, 0.75);
            if (owner == "Lead Vocals")   put ("reverb", { { "size", reverbSize (1.7) }, { "highcut_hz", 5500 } }, 0.11);
            if (owner == "Backing Vocals") put ("reverb", { { "highcut_hz", 5000 } }, 0.18);
        }
        else
        {   // slow and round: opto and vari-mu, tape and tube on everything, no clippers or sharpened hits, more of the room
            drop ("transient"); drop ("clipper"); drop ("resonance");
            put ("eq", { { "character", 1 } });
            if (owner == "Lead Vocal")    { put ("compressor", { { "threshold_db", -24 }, { "attack_ms", 15 }, { "release_ms", 250 }, { "colour", 0.8 } }); put ("saturation", { { "mode", 1 }, { "drive_db", 6 }, { "tone_hz", 9000 } }, 0.5); }
            else if (owner == "Backing Vocal") { put ("compressor", { { "colour", 0.8 }, { "release_ms", 220 } }); colour (0, 6, 8000, 0.5); }
            else if (owner == "Bass")     { put ("compressor", { { "release_ms", 250 }, { "colour", 0.8 } }); put ("saturation", { { "mode", 1 }, { "drive_db", 7 }, { "tone_hz", 4500 } }, 0.55); }
            else if (drum)                { put ("compressor", { { "mode", 4 }, { "ratio", 2.5 }, { "attack_ms", 20 }, { "release_ms", 220 }, { "colour", 0.8 } }); colour (0, 8, 8000, 0.6); }
            else if (over)                { put ("compressor", { { "mode", 4 }, { "attack_ms", 15 }, { "release_ms", 250 }, { "colour", 0.7 } }); colour (0, 5, 9000, 0.5); }
            else if (owner == "Room")     put ("compressor", { { "mode", 4 }, { "ratio", 4 }, { "attack_ms", 15 }, { "release_ms", 250 }, { "colour", 0.8 } }, 0.8);
            else if (owner == "Lead Guitar") { put ("compressor", { { "mode", 1 }, { "colour", 0.7 } }); put ("delay", { { "mode", 2 }, { "tone_hz", 3000 } }, 0.15); colour (1, 4, 8000, 0.4); }
            else if (owner == "Rhythm Guitar") { put ("compressor", { { "mode", 4 }, { "release_ms", 220 }, { "colour", 0.7 } }); colour (0, 5, 8000, 0.5); }
            else if (find ("compressor")) { put ("compressor", { { "colour", 0.7 } }); colour (0, 5, 9000, 0.5); }
            if (owner == "Snare")         put ("reverb", { { "space", 11 }, { "size", reverbSize (0.7) } }, 0.16);   // the Attic
            if (owner == "Lead Vocals")   { put ("reverb", { { "size", reverbSize (2.2) }, { "predelay_ms", 60 }, { "highcut_hz", 5000 }, { "width", 0.4 }, { "duck", 0.0 } }, 0.17); put ("delay", { { "mode", 2 }, { "tone_hz", 2800 } }); }
            if (owner == "Backing Vocals") put ("reverb", { { "size", reverbSize (2.4) }, { "highcut_hz", 4500 }, { "width", 0.5 } }, 0.24);
            put ("dominatrix", { { "saturation", 0.35 } });
        }
        return v;
    }
    /** How far this kind of track sits from its usual level in the profile's style (dB). */
    static double styleLevel (int style, const juce::String& role)
    {
        if (role == "Room")      return style == 1 ? -4.0 : style == 2 ? 2.5 : style == 3 ? 5.0 : 0.0;
        if (role == "Overheads") return style == 1 ? 0.5 : style == 3 ? 1.5 : 0.0;
        if (role == "Kick")      return style == 1 ? 0.5 : style == 3 ? -1.0 : 0.0;
        return 0.0;
    }
    /** The reverb SIZE that gives a tail this many seconds long (rounded as a session stores it). */
    static double reverbSize (double seconds) { return std::round (ReverbEffect::sizeFor (seconds) * 1000.0) / 1000.0; }
    /** What MIX gave these up to 1.0.9, before the studio spaces. A new MIX swaps a reverb that is still exactly this
        (nobody has touched it) for today's pick; one the user changed stays as it is. */
    struct OldReverb { const char* owner; int space; double size, predelay, lowcut, mix; };
    static const std::vector<OldReverb>& oldReverbs()
    {
        static const std::vector<OldReverb> v { { "Lead Vocals", 5, 0.45, 30, 250, 0.14 }, { "Backing Vocals", 3, 0.6, 15, 300, 0.22 },
                                                { "Lead Guitar", 6, 0.5, 20, 300, 0.1 }, { "Snare", 0, 0.3, 10, 300, 0.08 }, { "Strings", 3, 0.6, 20, 200, 0.15 } };
        return v;
    }
    /** For a new MIX: the settings that bring an untouched reverb from before the studio spaces up to today's pick (void: leave it). */
    static juce::var reverbToSwap (const juce::String& owner, const juce::var& have, const Base& now)
    {
        if (! have.isObject() || juce::String (now.kind) != "reverb") return {};
        for (auto& o : oldReverbs())
        {
            if (owner != o.owner) continue;
            const auto st = have["settings"];
            const auto near = [] (double a, double b, double by) { return std::abs (a - b) <= by; };
            if ((int) st.getProperty ("space", -1) == o.space && near ((double) st.getProperty ("size", -1.0), o.size, 0.002)
                && near ((double) st.getProperty ("predelay_ms", -1.0), o.predelay, 0.05) && near ((double) st.getProperty ("lowcut_hz", -1.0), o.lowcut, 0.5)
                && near ((double) st.getProperty ("highcut_hz", 9000.0), 9000.0, 0.5) && near ((double) st.getProperty ("width", 1.0), 1.0, 0.002)
                && near ((double) have.getProperty ("mix", -1.0), o.mix, 0.002))
                return now.settings.clone();
        }
        return {};
    }
    /** For a new MIX: a reverb exactly as 1.0.10 gave it, from before SYNC, follows the tempo now. One the user has changed,
        or has switched SYNC off on, stays. */
    static bool reverbToSync (const juce::var& have, const Base& now)
    {
        if (! have.isObject() || juce::String (now.kind) != "reverb" || ! (bool) have.getProperty ("before_sync", false)) return false;
        if (std::abs ((double) have.getProperty ("mix", -1.0) - now.mix) > 0.002) return false;
        for (auto& w : now.settings.getDynamicObject()->getProperties())
            if (w.name.toString() != "sync")
            {
                const double want = (double) w.value;
                if (std::abs ((double) have["settings"].getProperty (w.name, -1.0e9) - want) > 0.002 + 0.0005 * std::abs (want)) return false;
            }
        return true;
    }
    static juce::String spaceName (int space)
    {
        juce::String n (after::spaces()[(size_t) juce::jlimit (0, after::numBuiltInSpaces() - 1, space)].name);
        juce::StringArray words;
        for (auto& w : juce::StringArray::fromTokens (n.toLowerCase(), " ", "")) words.add (w.substring (0, 1).toUpperCase() + w.substring (1));
        return words.joinIntoString (" ");
    }
public:
    /** What a new MIX would set this owner's reverb to (a folder's name or a track type), when the reverb is one MIX
        gave before the studio spaces and nobody has touched it since; void otherwise. */
    static juce::var reverbSwapFor (const juce::String& owner, const juce::var& have)
    {
        for (auto* m : { &busBase(), &roleBase() })
            if (auto it = m->find (owner); it != m->end())
                for (auto& b : it->second)
                    if (auto up = reverbToSwap (owner, have, b); up.isObject()) return up;
        return {};
    }
    /** Whether a new MIX would turn SYNC on for this owner's reverb. */
    static bool reverbSyncFor (const juce::String& owner, const juce::var& have)
    {
        for (auto* m : { &busBase(), &roleBase() })
            if (auto it = m->find (owner); it != m->end())
                for (auto& b : it->second) if (reverbToSync (have, b)) return true;
        return false;
    }
private:
    /** Per role: the threshold and ratio that catch the peaks of a stem gain staged to -18 dBFS. */
    static std::pair<double, double> compAnchor (const juce::String& role)
    {
        static const std::map<juce::String, std::pair<double, double>> m {
            { "Lead Vocal", { -22, 3 } }, { "Backing Vocal", { -22, 4 } }, { "Acoustic Guitar", { -21, 3 } }, { "Bass", { -21, 4 } },
            { "Kick", { -16, 4 } }, { "Snare", { -16, 4 } }, { "Drums", { -18, 3 } }, { "Room", { -24, 20 } },
            { "Toms", { -16, 4 } }, { "Overheads", { -18, 2.5 } }, { "Percussion", { -18, 3 } }, { "Hi-Hat", { -18, 2.5 } }, { "Cymbals", { -18, 2.5 } },
            { "Rhythm Guitar", { -19, 2.5 } }, { "Lead Guitar", { -20, 3 } }, { "Keys", { -20, 2.5 } }, { "Piano", { -20, 2.5 } },
            { "Synth", { -20, 2.5 } }, { "Strings", { -22, 2 } } };
        auto it = m.find (role);
        return it != m.end() ? it->second : std::pair<double, double> { stagedDb - 4, 3 };
    }
    static bool dynamicRole (const juce::String& r)
    {
        return juce::StringArray { "Lead Vocal", "Backing Vocal", "Bass", "Kick", "Snare", "Drums", "Acoustic Guitar", "Room", "Toms", "Overheads", "Hi-Hat", "Cymbals",
                                   "Percussion", "Rhythm Guitar", "Lead Guitar", "Keys", "Piano", "Synth", "Strings" }.contains (r);
    }
    /** Where each kind of track sits in a rock mix (loudness against the lead vocal, in LU). Several tracks of
        one kind share it (two rhythm guitars each sit 3 LU lower, together where one would be). */
    /** The role a track is balanced as: a hat or a cymbal filed as "Drums" or "Other" (or "Overheads") still sits
        where a hat or cymbal does, well under the kick and snare. */
    static juce::String balanceRole (const juce::var& t)
    {
        const auto role = t["role"].toString();
        if (role != "Drums" && role != "Other" && role != "Overheads" && role != "Percussion") return role;
        const auto g = guessRole (t["name"].toString());
        return g == "Hi-Hat" || g == "Cymbals" ? g : role;
    }
public:
    static double balanceTarget (const juce::String& role)
    {
        static const std::map<juce::String, double> m {
            { "Lead Vocal", 1.0 }, { "Backing Vocal", -5 }, { "Lead Guitar", -2 }, { "Rhythm Guitar", -2 }, { "Acoustic Guitar", -5 },
            { "Bass", -4 }, { "Kick", -4.5 }, { "Snare", -3 }, { "Toms", -10 }, { "Overheads", -7 }, { "Room", -10 }, { "Drums", 0 },
            { "Hi-Hat", -13 }, { "Cymbals", -13 },
            { "Percussion", -10 }, { "Keys", -6 }, { "Piano", -6 }, { "Synth", -6 }, { "Strings", -7 }, { "FX", -14 }, { "Other", -6 } };
        auto it = m.find (role);
        return it != m.end() ? it->second : -6.0;
    }
private:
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
    /** "39_LeadVox2DT1" -> "leadvox2": the name without its take number, spaces or double-track mark. */
    static juce::String doubleBase (const juce::String& name)
    {
        auto n = name.toLowerCase().retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789");
        n = n.trimCharactersAtStart ("0123456789");   // "39_" take numbers
        for (auto* mark : { "double", "dbl", "dt" })
        {
            auto core = n.trimCharactersAtEnd ("0123456789");
            if (core.endsWith (mark) && core.length() > juce::String (mark).length() + 1) return core.dropLastCharacters (juce::String (mark).length());
        }
        return n;
    }
    static bool isDoubleTake (const juce::String& name)
    {
        auto n = name.toLowerCase().retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789").trimCharactersAtStart ("0123456789");
        return doubleBase (name) != n;
    }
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
                                         pushId { "cdDynPush" }, clipPushId { "cdClipPush" }, alignedId { "cdAligned" }, masteringId { "cdMastering" },
                                         cleanedId { "cdCleaned" }, cleanRuleId { "cdCleanRule" }, mixMarkId { "cdMixMark" }, mixCopyId { "cdMixCopy" };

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
    // the tone pass's gap to the reference in each band, pass by pass (this MIX or REFINE), and the bands it gave up on
    // because they weren't getting closer: the reference probably doesn't fit the song (from "Freedom - Johnny Swain")
    std::map<int, std::vector<double>> toneGap;
    std::set<int> stuckBands;
    std::map<juce::String, Measure> trackM;   // by track id
    std::map<juce::String, double> peakCache; // source file -> its true peak
    std::map<juce::String, std::vector<bool>> activityCache;   // track id -> when it plays
    juce::File refCachedFile; juce::Time refCachedTime; Measure refCached;
    double lastGain = 0, lastLufs = 0;
    bool limited = false;   // MASTER stopped short of its loudness rather than limit harder

    juce::String nameOf (const juce::String& id) const
    {
        if (id == "master") return "the master";
        for (auto* t : session.tracks()) if (t->itemID.toString() == id) return t->getName();
        for (auto* f : session.folders()) if (f->itemID.toString() == id) return "the " + f->getName() + " bus";
        return id;
    }
    te::AudioTrack* trackById (const juce::String& id) const
    {
        for (auto* t : session.tracks()) if (t->itemID.toString() == id) return t;
        return nullptr;
    }
    /** The loudest true peak in a track's source files (read once, then remembered). */
    double sourcePeakDb (const juce::var& t)
    {
        double peak = -100.0;
        if (auto* clips = t.getProperty ("clips", {}).getArray())
            for (auto& c : *clips)
            {
                const auto path = c["file"].toString();
                auto it = peakCache.find (path);
                if (it == peakCache.end())
                {
                    const double pk = analysis::truePeakOfFile (juce::File (path));   // read a piece at a time
                    it = peakCache.emplace (path, pk).first;
                }
                peak = juce::jmax (peak, it->second);
            }
        return peak;
    }
    /** How much the track's EQ changes its loudest peak (dB): a low cut takes rumble's peaks out, a boost adds. For a
        clipper after the EQ, whose ceiling goes by the peaks that reach it. Read once per EQ setting, then remembered. */
    double eqPeakChangeDb (const juce::var& t)
    {
        const auto eq = fxOf (t, "eq");
        if (! eq.isObject() || ! (bool) eq.getProperty ("on", true)) return 0.0;
        static const char* ids[19] { "character", "highpass_hz", "low_hz", "low_db", "mid1_hz", "mid1_db", "mid1_q", "mid2_hz", "mid2_db", "mid2_q",
                                     "mid3_hz", "mid3_db", "mid3_q", "mid4_hz", "mid4_db", "mid4_q", "high_hz", "high_db", "lowpass_hz" };
        float v[19];
        juce::String key;
        for (int i = 0; i < 19; ++i)
        {
            const auto x = eq["settings"].getProperty (ids[i], {});
            if (i == 0) v[i] = (float) juce::jmax (0, x.isString() ? juce::StringArray::fromTokens (eqd::characterChoices(), "|", "").indexOf (x.toString()) : (int) x);
            else if (x.isVoid()) return 0.0;
            else v[i] = (float) (double) x;
            key << juce::String (v[i], 3) << " ";
        }
        double before = 0, after = 0;
        if (auto* clips = t.getProperty ("clips", {}).getArray())
            for (auto& c : *clips)
            {
                const auto path = c["file"].toString();
                auto it = eqPeaks.find (path + key);
                if (it == eqPeaks.end())
                {
                    std::pair<double, double> pk { 0.0, 0.0 };
                    juce::AudioFormatManager fm; fm.registerBasicFormats();
                    if (std::unique_ptr<juce::AudioFormatReader> rd { fm.createReaderFor (juce::File (path)) })
                    {
                        const int block = 65536, chans = juce::jlimit (1, 2, (int) rd->numChannels);
                        juce::AudioBuffer<float> buf (chans, block);
                        std::vector<std::array<double, 5>> co;
                        auto flat = [&] (int b) { return (b == 0 && v[1] <= 20.5f) || (b == 1 && std::abs (v[3]) < 0.05f) || (b >= 2 && b <= 5 && std::abs (v[5 + (b - 2) * 3]) < 0.05f)
                                                         || (b == 6 && std::abs (v[17]) < 0.05f) || (b == 7 && v[18] >= 19999.0f); };
                        for (int b = 0; b < 8; ++b) if (! flat (b)) co.push_back (EqEffect::bandNumbers (b, v, rd->sampleRate));
                        std::vector<std::array<double, 2>> z (co.size() * (size_t) chans, { 0.0, 0.0 });
                        for (juce::int64 at = 0; at < rd->lengthInSamples; at += block)
                        {
                            const int n = (int) juce::jmin ((juce::int64) block, rd->lengthInSamples - at);
                            rd->read (&buf, 0, n, at, true, true);
                            for (int ch = 0; ch < chans; ++ch)
                                for (int i = 0; i < n; ++i)
                                {
                                    double x = buf.getSample (ch, i);
                                    pk.first = juce::jmax (pk.first, std::abs (x));
                                    for (size_t b = 0; b < co.size(); ++b)
                                    {
                                        auto& q = z[b * (size_t) chans + (size_t) ch]; const auto& k = co[b];
                                        const double y = k[0] * x + q[0];
                                        q[0] = k[1] * x - k[3] * y + q[1]; q[1] = k[2] * x - k[4] * y;
                                        x = y;
                                    }
                                    pk.second = juce::jmax (pk.second, std::abs (x));
                                }
                        }
                    }
                    it = eqPeaks.emplace (path + key, pk).first;
                }
                before = juce::jmax (before, it->second.first); after = juce::jmax (after, it->second.second);
            }
        return before > 1.0e-6 && after > 1.0e-6 ? 20.0 * std::log10 (after / before) : 0.0;
    }
    std::map<juce::String, std::pair<double, double>> eqPeaks;
    /** What the band is and how much of the song it plays (for reference suggestions): how many parts of each kind,
        and the share of the song where drums, bass and electric guitars all play, where the drums play, and where only
        quieter parts (no drums) play. A song with a full band most of the way needs references like that, not a ballad
        whose band comes in at the end (from "Freedom - Johnny Swain" and "My Immortal"). */
    juce::var lineup()
    {
        activityCache.clear();
        auto s = control.run ("session", {});
        std::map<juce::String, int> count;
        auto isDrum = [] (const juce::String& r) { return juce::StringArray { "Kick", "Snare", "Toms", "Overheads", "Room", "Drums", "Hi-Hat", "Cymbals" }.contains (r); };
        auto isElecGtr = [] (const juce::String& r) { return r == "Rhythm Guitar" || r == "Lead Guitar"; };
        std::vector<int> drums, bass, gtrs, any;
        auto mark = [] (std::vector<int>& v, const std::vector<bool>& a) { if (v.size() < a.size()) v.resize (a.size(), 0); for (size_t k = 0; k < a.size(); ++k) if (a[k]) v[k] = 1; };
        for (auto& t : *s["tracks"].getArray())
        {
            if ((bool) t["mute"] || isDi (t["name"].toString())) continue;
            const auto r = balanceRole (t);
            ++count[r];
            const auto& act = activityOf (t);
            mark (any, act);
            if (isDrum (r)) mark (drums, act);
            if (r == "Bass") mark (bass, act);
            if (isElecGtr (r)) mark (gtrs, act);
        }
        int heard = 0, drumsOn = 0, fullOn = 0;
        for (size_t k = 0; k < any.size(); ++k)
        {
            if (! any[k]) continue;
            ++heard;
            const bool d = k < drums.size() && drums[k], b = k < bass.size() && bass[k], g = k < gtrs.size() && gtrs[k];
            if (d) ++drumsOn;
            if (d && b && g) ++fullOn;
        }
        auto* roles = new juce::DynamicObject();
        for (auto& [r, n] : count) roles->setProperty (r, n);
        auto share = [heard] (int n) { return heard > 0 ? std::round (100.0 * n / heard) / 100.0 : 0.0; };
        int elec = 0; for (auto& [r, n] : count) if (isElecGtr (r)) elec += n;
        return obj ({ { "parts", juce::var (roles) }, { "electric_guitars", elec },
                      { "drums_share", share (drumsOn) }, { "full_band_share", share (fullOn) },
                      { "without_drums_share", share (heard - drumsOn) } });
    }

    /** When a track plays: one flag per half second of the song (from its source files, read once). */
    const std::vector<bool>& activityOf (const juce::var& t)
    {
        const auto id = t["id"].toString();
        auto it = activityCache.find (id);
        if (it != activityCache.end()) return it->second;
        std::vector<bool> act;
        if (auto* clips = t.getProperty ("clips", {}).getArray())
            for (auto& c : *clips)
            {
                juce::AudioFormatManager fm; fm.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (juce::File (c["file"].toString())));
                if (rd == nullptr || rd->sampleRate <= 0) continue;
                const int block = (int) (rd->sampleRate * 0.5);
                const auto n = (int) (rd->lengthInSamples / block);
                std::vector<double> rms ((size_t) juce::jmax (0, n), 0.0);
                juce::AudioBuffer<float> b ((int) juce::jmin (2u, rd->numChannels), block);
                double top = 0;
                for (int k = 0; k < n; ++k)
                {
                    if (k % 16 == 0) analysis::breathe();
                    rd->read (&b, 0, block, (juce::int64) k * block, true, true);
                    double sum = 0;
                    for (int ch = 0; ch < b.getNumChannels(); ++ch) { auto* d = b.getReadPointer (ch); for (int i = 0; i < block; ++i) sum += (double) d[i] * d[i]; }
                    rms[(size_t) k] = sum / (block * b.getNumChannels());
                    top = juce::jmax (top, rms[(size_t) k]);
                }
                const int start = (int) std::round (((double) c["start"] - (double) c.getProperty ("offset", 0.0)) / 0.5);
                for (int k = 0; k < n; ++k)
                {
                    const int at = start + k;
                    if (at < 0) continue;
                    if ((int) act.size() <= at) act.resize ((size_t) at + 1, false);
                    if (rms[(size_t) k] > top * 0.003) act[(size_t) at] = true;   // within 25 dB of its loudest
                }
            }
        // what clean-up silences isn't the track playing: a tom's bleed between its hits doesn't count
        if (auto* tr = trackById (id))
            if (auto* cu = dynamic_cast<CleanupEffect*> (Session::firstOfKind (*tr, "cleanup")); cu != nullptr && cu->isEnabled())
            {
                std::vector<float> quiet (act.size(), 0.0f);   // how much of each half second is silenced
                for (auto& q : cu->quiet())
                {
                    if (q.breath) continue;
                    for (int k = juce::jmax (0, (int) (q.start / 0.5)); k < (int) act.size() && k * 0.5 < q.end; ++k)
                        quiet[(size_t) k] += (float) juce::jmax (0.0, juce::jmin (q.end, (k + 1) * 0.5) - juce::jmax (q.start, k * 0.5));
                }
                for (size_t k = 0; k < act.size(); ++k) if (quiet[k] >= 0.4f) act[k] = false;
            }
        return activityCache.emplace (id, std::move (act)).first->second;
    }
    /** Where a track's peaks sit after its input trim (and a transient shaper's push): what a clipper's ceiling is set from. */
    double peakAfterTrimDb (const juce::var& t)
    {
        double pk = sourcePeakDb (t);
        auto trim = fxOf (t, "trim");
        if (trim.isObject() && (bool) trim.getProperty ("on", true)) pk += (double) trim["settings"]["gain_db"];
        auto tr = fxOf (t, "transient");
        if (tr.isObject() && (bool) tr.getProperty ("on", true)) pk += juce::jmax (0.0, (double) tr["settings"]["attack_db"]);
        return pk;
    }
    static bool sustainedRole (const juce::String& role)
    {
        return role.contains ("Vocal") || role.contains ("Guitar") || role == "Bass" || juce::StringArray { "Keys", "Piano", "Strings" }.contains (role);
    }
    /** How dense the mix should arrive at mastering (peak-to-loudness, dB): as dense as the reference, or as the master's
        own target (-1 dBTP at -9 LUFS: 8 dB) if that's denser, plus what the master's clipper and limiter cleanly add. */
    double planPlr() const { return juce::jmin (refM.plr, masterPeakDb - masterLufs) + masterMoreSquash; }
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
    {   // a removal counts only if it was made on purpose (an older session's lock without that record doesn't)
        auto it = locks.find (trackId);
        return it != locks.end() && it->second.removed.contains (kind) && session.removedOnPurpose (ownerKeyFor (trackId), kind);
    }
    /** The key a removal is remembered under: a track's id, "folder:<name>" for a bus, or "master". */
    juce::String ownerKeyFor (const juce::String& id) const
    {
        if (id == "master") return id;
        for (auto* f : session.folders()) if (f->itemID.toString() == id) return "folder:" + f->getName();
        return id;
    }
    juce::StringArray goneBack;   // effects that went missing without being removed on purpose: put back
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
        if (what != "mix" && what != "refine" && what != "master" && what != "export") throw CommandError ("mix, refine, master or export");
        if (session.tracks().isEmpty()) throw CommandError ("add stems first");
        activityCache.clear();   // clips may have moved since
        trackHeard.clear(); listensSaved = 0;
        // playback is set aside once for the whole stage: without this the engine took the session's playback down and
        // built it up again (every effect of every track) around each of the stage's renders
        holdPlayback = std::make_unique<te::Edit::ScopedRenderStatus> (session.edit(), true);
        readTarget();
        RenderControl::stop = false; stopping = false;
        runKind = what; error = {}; summary.clear(); fraction = 0; pass = 0; failures = 0; prevScore = 1.0e9; masterFile = juce::File();
        if (what != "export") { session.stageBefore = session.changes.isEmpty() ? 0 : session.changes.getLast().id; session.stageName = what; }
        toneGap.clear(); stuckBands.clear();
        tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("crucible_automix");
        tmp.createDirectory();
        loadLocks();
        thenExport = false; exported.clear();
        if (what == "master") tasks.push_back ([this] { masterStart(); });
        else if (what == "export") tasks.push_back ([this] { exportStart(); });
        else tasks.push_back ([this, what] { mixStart (what == "refine"); });
    }
    void step()
    {
        if (tasks.empty()) return;
        auto t = std::move (tasks.front());
        tasks.pop_front();
        inStep = true;
        try { t(); }
        catch (const std::exception& e)
        {
            if (! stopping) { error = e.what(); doingNow = "Stopped: " + error; }   // STOP isn't an error
            tasks.clear();
        }
        inStep = false;
        if (stopping) { stopping = false; RenderControl::stop = false; tasks.clear(); }
        if (tasks.empty()) { unfreezeMix(); finished(); RenderControl::keepWindowAlive = false; analysis::breatheHook() = nullptr; }
        if (onProgress) onProgress();
    }
    bool inStep = false, stopping = false;
    std::unique_ptr<te::Edit::ScopedRenderStatus> holdPlayback;
    void timerCallback() override
    {
        stopTimer();
        step();
        if (! tasks.empty()) startTimer (5);
    }
    void finished()
    {
        holdPlayback = nullptr;   // playback comes back
        for (auto& f : tmp.findChildFiles (juce::File::findFiles, false, "*.wav")) f.deleteFile();
        if (error.isEmpty()) fraction = 1.0;
    }

    //==============================================================================
    // What the user changed since Crucible's last pass: kept as they left it
    juce::var snapshotOf (const juce::var& s) const
    {
        auto* root = new juce::DynamicObject();
        const auto mastering = masteringIds();
        auto fxMap = [&mastering] (const juce::var& chain)
        {
            auto* m = new juce::DynamicObject();
            if (auto* c = chain.getArray())
                for (auto& e : *c)
                    if (! mastering.contains (e["id"].toString()))   // MASTER's own stages aren't part of the mix
                    m->setProperty (e["id"].toString(), e["type"].toString() + "|" + (((bool) e["on"]) ? "1" : "0") + "|"
                                    + juce::String ((double) e["mix"], 3) + "|" + juce::JSON::toString (e["settings"], true));
            return juce::var (m);
        };
        if (auto* a = s["tracks"].getArray())
            for (auto& t : *a)
                root->setProperty (t["id"].toString(), obj ({ { "volume", t["volume_db"] }, { "pan", t["pan"] }, { "mute", t["mute"] },
                                                              { "fx", fxMap (t["chain"]) } }));
        root->setProperty ("master", obj ({ { "fx", fxMap (s["master"]["chain"]) } }));
        if (auto* f = s["folders"].getArray())   // the folders' own chains (buses), by the folder's id
            for (auto& x : *f) root->setProperty (x["id"].toString(), obj ({ { "fx", fxMap (x["chain"]) } }));
        auto* folders = new juce::DynamicObject();
        if (auto* f = s["folders"].getArray())
            for (auto& x : *f) folders->setProperty (x["name"].toString(), juce::String ((double) x["volume_db"], 2) + "|" + (((bool) x["mute"]) ? "1" : "0"));
        root->setProperty ("folders", juce::var (folders));
        return juce::var (root);
    }
    /** The ids of the master effects MASTER put in (its stages). */
    juce::StringArray masteringIds() const
    {
        juce::StringArray ids;
        for (auto* fx : session.masterChain())
            if ((bool) fx->state[masteringId]) ids.add (fx->itemID.toString());
        return ids;
    }
    /** The whole mix in one mark: every level, pan, mute, effect and trim, the clips, buses and section levels, where
        the vocals sit and the reference. More than findUserChanges looks at (that one finds what to keep): a new stem, a
        moved clip or a second change to a kept effect counts here too. The master fader and MASTER's stages don't, nor
        do solo, names and notes: REFINE has nothing to do about those. */
    juce::String mixMark (const juce::var& s) const
    {
        juce::String m = juce::JSON::toString (snapshotOf (s), true);
        if (auto* a = s["tracks"].getArray())
            for (auto& t : *a)
            {
                m << "|" << t["id"].toString() << t["role"].toString() << "/" << t["folder"].toString() << "/" << t["trim_db"].toString();
                if (auto* cl = t["clips"].getArray())
                    for (auto& c : *cl)
                        m << ";" << c["file"].toString().replaceCharacter ('\\', '/').fromLastOccurrenceOf ("/", false, false) << "," << c["start"].toString()
                          << "," << c["end"].toString() << "," << c["offset"].toString() << "," << c["fade_in"].toString() << "," << c["fade_out"].toString()
                          << "," << c["fade_shapes"].toString();
            }
        if (auto* a = s["sections"].getArray())
            for (auto& x : *a)
                if (std::abs ((double) x["gain_db"]) > 0.001)
                    m << "|section " << x["start"].toString() << "-" << x["end"].toString() << " " << x["gain_db"].toString();
        m << "|vocals " << vocalPlacement() << "|" << session.referenceKey();
        return juce::String (m.length()) + "-" + juce::String::toHexString (m.hashCode64());
    }
    /** A copy of the mix (-6 dBFS true peak, no mastering) in the exports folder. */
    void saveMixCopy (const juce::String& ending, const juce::String& words)
    {
        auto dir = exportFolder();
        dir.createDirectory();
        auto out = dir.getNonexistentChildFile (songName() + ending, ".wav", false);
        if (! session.renderMix (out, 24)) return;
        exported.add (out.getFullPathName());
        summary.add (words + out.getFullPathName());
        session.edit().state.setProperty (mixCopyId, out.getFullPathName(), nullptr);
    }
    /** REFINE after a Claude review, with nothing changed by the user: the fixes stay exactly as made, nothing is refitted;
        only the mix's level is set again, and a copy goes to Bounces. */
    void keepReviewed()
    {
        summary.add ("Claude's fixes from the review are kept exactly as made. Nothing else in the mix was touched: only its level was set again for MASTER.");
        masteringOff();
        fraction = 0.5;
        say ("Setting the mix to -6 dBFS (headroom for mastering)");
        control.run ("headroom", obj ({ { "peak_db", mixPeakDb } }));
        say ("Saving a copy of the mix");
        saveMixCopy (" - Reviewed Mix", "A copy of the mix with Claude's fixes: ");
        session.edit().state.setProperty (stageId, "mixed", nullptr);
        session.edit().state.removeProperty ("cdReviewMark", nullptr);
        if (session.edit().state["cdReviewRequest"].toString() == "after_mix") session.edit().state.removeProperty ("cdReviewRequest", nullptr);
        saveSnapshot();
        if (stopping) return;
        session.edit().state.setProperty (mixMarkId, mixMark (control.run ("session", {})), nullptr);
        try { control.run ("keep", obj ({ { "change", "all" } })); } catch (const std::exception&) {}
        if (lazyMode())
        {
            runKind = "master"; fraction = 0; pass = 0; masterFile = juce::File();
            tasks.push_back ([this] { masterStart(); });
            say ("Claude's fixes kept; mastering next");
            return;
        }
        say ("Claude's fixes kept: ready for MASTER");
    }
    /** Lazy Mode's START REFINE with nothing changed since the last MIX or REFINE: the mix stays exactly as it is. */
    void skipRefine()
    {
        summary.add ("No changes since the mix, so REFINE was skipped: the mix stays exactly as it was.");
        masteringOff();
        if (const auto had = session.edit().state[mixCopyId].toString(); had.isNotEmpty() && juce::File::isAbsolutePath (had) && juce::File (had).existsAsFile())
            summary.add ("A copy of the mix: " + had);
        else
        {
            say ("Saving a copy of the mix");
            saveMixCopy (" - Mix", "A copy of the mix: ");
        }
        if (stopping) return;
        runKind = "master"; fraction = 0; pass = 0; masterFile = juce::File();
        tasks.push_back ([this] { masterStart(); });
        say ("Nothing to refine; mastering next (Lazy Mode)");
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
        const auto mastering = masteringIds();
        auto diffFx = [&] (const juce::String& id, const juce::var& was, const juce::var& chain, const juce::String& who)
        {
            auto& l = locks[id];
            juce::StringArray seen;
            if (auto* c = chain.getArray())
                for (auto& e : *c)
                {
                    const auto fid = e["id"].toString();
                    seen.add (fid);
                    if (mastering.contains (fid)) continue;   // MASTER's stages are Crucible's, not the user's changes
                    const auto now = e["type"].toString() + "|" + (((bool) e["on"]) ? "1" : "0") + "|" + juce::String ((double) e["mix"], 3)
                                     + "|" + juce::JSON::toString (e["settings"], true);
                    if (! was.hasProperty (fid))
                    { if (! l.fx.contains (fid)) { l.fx.add (fid); found.add (who + ": added " + e["type"].toString()); } }
                    else if (was[juce::Identifier (fid)].toString() != now && ! l.fx.contains (fid))
                    { l.fx.add (fid); found.add (who + ": " + e["type"].toString() + " settings"); }
                }
            if (auto* o = was.getDynamicObject())
                for (auto& nv : o->getProperties())
                    if (! seen.contains (nv.name.toString()) && ! mastering.contains (nv.name.toString()))
                    {
                        const auto kind = nv.value.toString().upToFirstOccurrenceOf ("|", false, false);
                        // only a removal made on purpose (by you, or Claude with your OK) is kept; anything that went
                        // missing another way (a bug, a crash) is put back by the passes
                        if (! session.removedOnPurpose (ownerKeyFor (id), kind)) { goneBack.addIfNotAlreadyThere (who + ": " + kind); continue; }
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
        if (auto* f = s["folders"].getArray())
            for (auto& x : *f)
                if (auto was = snap[juce::Identifier (x["id"].toString())]; was.isObject())
                    diffFx (x["id"].toString(), was["fx"], x["chain"], "the " + x["name"].toString() + " folder");
        // a folder's level (or mute) the user moved: its tracks' faders are kept, so the passes don't undo it
        if (auto* f = s["folders"].getArray())
            for (auto& x : *f)
            {
                const auto name = x["name"].toString();
                const auto was = snap["folders"][juce::Identifier (name)].toString();
                const auto now = juce::String ((double) x["volume_db"], 2) + "|" + (((bool) x["mute"]) ? "1" : "0");
                if (was.isEmpty() || was == now) continue;
                bool any = false;
                if (auto* ts = s["tracks"].getArray())
                    for (auto& t : *ts)
                        if (t["folder"].toString() == name)
                        {
                            auto& l = locks[t["id"].toString()];
                            if (! l.fader) { l.fader = true; any = true; }
                        }
                if (any) found.add ("the " + name + " folder's level");
            }
        return found;
    }

    //==============================================================================
    Measure measureReference()
    {
        if (const int i = session.sound(); i > 0) return soundProfiles()[(size_t) (i - 1)].measure();   // a sound was picked: no song needed
        auto f = session.activeReference();
        if (! f.existsAsFile())
            throw CommandError ("pick a sound in the SOUND lane, or add a reference song there: Crucible mixes toward it");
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
    /** MIX after the reference was changed: a full start over. Every effect comes off (the tracks', the buses', the
        master's), and every fader, pan, bus level and section level goes back to zero, the user's own changes with them:
        they were made against the old reference's mix. What stays is about the stems, not the mix: clips, clean-up, the
        drums' alignment, mutes, sections and notes. The old mix is kept as a version. */
    void startOver()
    {
        say ("New " + juce::String (session.sound() > 0 ? "sound" : "reference") + ": starting over from the stems");
        const auto was = session.edit().state[Session::mixedTowardId].toString();
        const auto base = "Mixed toward " + was.replaceCharacter ('\\', '/').fromLastOccurrenceOf ("/", false, false).upToLastOccurrenceOf (".", false, false);
        auto version = base;
        for (int n = 2; session.versions().contains (version); ++n) version = base + " (" + juce::String (n) + ")";   // never over an earlier one
        {   // the version is the old mix, so it's kept with the sound (or reference) it was mixed toward
            const int now = session.sound();
            const int then = was.startsWith ("Sound/") ? soundByName (was.fromFirstOccurrenceOf ("/", false, false)) : 0;
            session.edit().state.setProperty (Session::soundId, juce::jmax (0, then), nullptr);
            session.saveVersion (version, false);
            session.edit().state.setProperty (Session::soundId, now, nullptr);
        }
        locks.clear(); saveLocks();
        session.edit().getUndoManager().beginNewTransaction ("Start over for the new reference");
        int gone = 0;
        auto wipe = [&] (const juce::Array<CDEffect*>& chain)
        {
            juce::ReferenceCountedArray<te::Plugin> hold;
            for (auto* fx : chain) hold.add (fx);
            for (auto* fx : chain)
                if (const juce::String kind (fx->kind()); kind != "cleanup" && kind != "phase") { Session::removeEffect (*fx); ++gone; }
        };
        for (auto* t : session.tracks())
        {
            wipe (Session::chain (*t));
            if (auto* v = t->getVolumePlugin()) { v->setVolumeDb (0.0f); v->setPan (0.0f); }
        }
        for (auto* f : session.folders()) { wipe (Session::busChain (*f)); Session::setFolderVolumeDb (*f, 0.0); }
        wipe (session.masterChain());
        session.setMasterVolumeDb (0.0);
        session.edit().state.setProperty (pushId, 0.0, nullptr);
        session.edit().state.setProperty (clipPushId, 0.0, nullptr);
        for (auto* p : { "cdMasterWidth", "cdMasterClippers", "cdMasterGlue" }) session.edit().state.removeProperty (p, nullptr);
        summary.add ((session.sound() > 0 ? "The sound changed" : "The reference changed") + juce::String (", so the mix started over from the stems: every effect, level and pan of the last mix came off (")
                     + juce::String (gone) + " effects), your own changes too. The last mix is kept as the version \"" + version + "\".");
    }

    void mixStart (bool refine)
    {
        say (refine ? "Looking at your changes" : "Getting the stems ready");
        auto s = control.run ("session", {});
        refM = measureReference();
        {   // bands an earlier run gave up on are looked at again
            auto rc = session.edit().state.getChildWithName ("CDREFCHECK");
            for (int i = rc.getNumChildren(); --i >= 0;) if (rc.getChild (i).hasType ("STUCK")) rc.removeChild (i, nullptr);
            if (rc.isValid() && rc.getNumChildren() == 0) session.edit().state.removeChild (rc, nullptr);
        }
        const bool mixedBefore = session.edit().state[snapId].toString().isNotEmpty();
        if (refine && ! mixedBefore) refine = false, runKind = "mix";
        if (refine && onlyReviewed()) { keepReviewed(); return; }
        if (refine && lazyMode() && ! mixTouched()) { skipRefine(); return; }
        session.edit().state.removeProperty ("cdReviewMark", nullptr);
        session.edit().state.removeProperty (mixMarkId, nullptr);   // until this one finishes
        if (session.edit().state["cdReviewRequest"].toString() == "after_mix") session.edit().state.removeProperty ("cdReviewRequest", nullptr);   // the mix has moved on
        session.edit().state.removeProperty (mixCopyId, nullptr);
        if (refine)
        {
            goneBack.clear();
            auto found = findUserChanges (s);
            saveLocks();
            if (! goneBack.isEmpty())
                summary.add ("Put back (they went missing, but weren't removed by you or Claude): " + goneBack.joinIntoString ("; ") + ".");
            if (found.isEmpty()) summary.add ("You hadn't changed anything since the last pass: the whole mix was fitted again.");
            else summary.add ("Kept as you left them: " + found.joinIntoString ("; ") + ". Everything else was fitted around them.");
        }
        else if (startsOver()) startOver();
        else
        {
            locks.clear(); saveLocks();
            session.edit().state.setProperty (pushId, 0.0, nullptr);
            session.edit().state.setProperty (clipPushId, 0.0, nullptr);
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

        if (! refine)
        {
            // silence before and after the song: room for the first hit, and for the last chord and echoes to fade away
            if (session.leadIn() < 0.05)
            {
                say ("Adding a lead-in");
                control.run ("song", obj ({ { "lead_in", 0.5 }, { "reason", "The stems start right at 0:00: half a second of silence before "
                                                                              "the song, so its first hit isn't cut and nothing starts the instant you press play" } }));
                summary.add ("Added a 0.5 s lead-in (the stems started right at 0:00).");
            }
            if (session.songTail() < 0.05)
                control.run ("song", obj ({ { "tail", 2.0 }, { "reason", "Two seconds of silence after the song, so its last chord and echoes fade away" } }));
            if (! (bool) session.edit().state[cleanedId])
            {
                say ("Checking the stems are in time with the drums");
                try
                {
                    auto r = control.run ("sync", {});
                    int moved = 0;
                    if (auto* ts = r["result"]["tracks"].getArray()) for (auto& t : *ts) if ((double) t["moved_ms"] != 0.0) ++moved;
                    if (moved > 0) summary.add ("Moved " + juce::String (moved) + " stem" + (moved == 1 ? "" : "s") + " back in time with the drums (each came out a little late or early).");
                }
                catch (const std::exception&) {}   // no drums: nothing to line up to
                say ("Cleaning up bleed and noise between parts");
                auto r = control.run ("clean-up", {});
                double secs = 0; int n = 0;
                if (auto* ts = r["result"]["tracks"].getArray())
                    for (auto& t : *ts) if ((double) t.getProperty ("silenced_seconds", 0.0) > 0) { ++n; secs += (double) t["silenced_seconds"]; }
                if (n > 0) summary.add ("Cleaned up " + juce::String (n) + " track" + (n == 1 ? "" : "s") + ": " + juce::String (secs, 0)
                                        + " s of bleed and noise silenced between parts (breaths lowered, not cut).");
                session.edit().state.setProperty (cleanedId, true, nullptr);
                session.edit().state.setProperty (cleanRuleId, cleanRule, nullptr);
            }
        }
        if (const auto old = oldCleanups(); ! old.isEmpty())
        {   // cleaned before 1.0.4, which could silence soft held notes: read again, where Clean-up is still on
            say ("Checking the clean-up again");
            juce::Array<juce::var> ids; for (auto& id : old) ids.add (id);
            control.run ("clean-up", obj ({ { "tracks", ids }, { "reason", "Read again: an earlier version could take a soft held note for bleed and silence it" } }));
            summary.add ("Checked the clean-up again on " + juce::String (old.size()) + " track" + (old.size() == 1 ? "" : "s") + ": soft held notes an earlier version could have silenced are back.");
        }
        session.edit().state.setProperty (cleanRuleId, cleanRule, nullptr);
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
        // the mix glue on the master: a gentle bus compressor the passes set from the mix's loudness
        if (mixGlue() == nullptr && ! removedByUser ("master", "dominatrix") && ! removedByUser ("master", "compressor"))
            steps.add (obj ({ { "command", "add-effect" }, { "track", "master" }, { "type", "dominatrix" }, { "position", 2 },
                              { "settings", obj ({ { "discipline", 0.3 }, { "saturation", session.sound() == 3 ? 0.4 : session.sound() == 2 ? 0.25 : session.sound() == 1 ? 0.08 : 0.15 },
                                                   { "type", session.sound() == 2 ? 2 : 0 }, { "analog", 0.0 }, { "ceiling", 2 } }) },
                              { "reason", "Mix glue (Dominatrix) on the whole mix, its compressor following the music (punchy parts keep their "
                                          "attack), with a touch of tape saturation; it holds the mix together and brings its loudest moments in, "
                                          "so mastering has little left to do" } }));
        // starting chains
        int added = 0;
        for (auto& t : *heard.getArray())
        {
            const auto id = t["id"].toString(), role = t["role"].toString();
            auto it = roleBase().find (role);
            if (it == roleBase().end()) continue;
            for (auto& b : styled (session.sound(), role, it->second))
            {
                if (auto have = fxOf (t, b.kind); ! have.isVoid())
                {
                    // MIX AGAIN starts the tone over: the EQ's band moves from the last mix (made toward whatever reference
                    // was picked then) go back to this track type's start, so the passes work toward the reference now,
                    // not from where the old one left them (they had only partly come back after a reference swap)
                    if (juce::String (b.kind) == "eq" && runKind == "mix" && ! fxLocked (id, have))
                    {
                        auto reset = obj ({});
                        for (auto* k : { "low_db", "mid1_db", "mid2_db", "mid4_db", "high_db" })
                        {
                            const double want = (double) b.settings.getProperty (k, 0.0), now = (double) have["settings"].getProperty (k, 0.0);
                            if (std::abs (now - want) > 0.05) reset.getDynamicObject()->setProperty (k, want);
                        }
                        if (reset.getDynamicObject()->getProperties().size() > 0)
                            steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", have["id"] }, { "settings", reset },
                                              { "reason", t["name"].toString() + "'s EQ starts over for the new mix (its tone moves from the last mix are cleared)" } }));
                    }
                    // and the cuts after the EQ that the last mix eased for its boosts (the vocal carve, the Resonance
                    // Suppressor, the De-esser) go back to this track type's start too: left eased, a MIX AGAIN toward a
                    // darker reference kept 8 dB too much upper mids in the swap check
                    if (runKind == "mix" && ! fxLocked (id, have))
                    {
                        const juce::String kind (b.kind);
                        auto reset = obj ({});
                        for (auto* k : { "band1_db", "band2_db", "depth_db", "amount_db" })
                        {
                            if (! ((kind == "dynamic-eq" && juce::String (k).startsWith ("band")) || (kind == "resonance" && juce::String (k) == "depth_db")
                                   || (kind == "de-esser" && juce::String (k) == "amount_db")) || ! b.settings.hasProperty (k)) continue;
                            const double want = (double) b.settings[k], now = (double) have["settings"].getProperty (k, want);
                            if (now < want - 0.05) reset.getDynamicObject()->setProperty (k, want);
                        }
                        if (reset.getDynamicObject()->getProperties().size() > 0)
                            steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", have["id"] }, { "settings", reset },
                                              { "reason", t["name"].toString() + "'s " + juce::String (kind == "dynamic-eq" ? "vocal carve" : kind == "resonance" ? "Resonance Suppressor" : "De-esser")
                                                          + " goes back to its start for the new mix (the last mix had eased it for a boost)" } }));
                    }
                    // a reverb from before the studio spaces, still exactly as MIX set it: a new MIX gives it today's
                    if (runKind == "mix" && ! fxLocked (id, have))
                        if (auto up = reverbToSwap (role, have, b); up.isObject())
                            steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", have["id"] }, { "settings", up }, { "mix", b.mix },
                                              { "reason", t["name"].toString() + "'s reverb moves from the " + spaceName ((int) have["settings"]["space"]) + " to the "
                                                          + spaceName ((int) b.settings["space"]) + ": a shorter tail that darkens as it fades, made for a " + role.toLowerCase() } }));
                    if (runKind == "mix" && ! fxLocked (id, have) && reverbToSync (have, b))
                        steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", have["id"] }, { "settings", obj ({ { "sync", 1 } }) },
                                          { "reason", t["name"].toString() + "'s reverb follows the tempo now: its tail is gone on a beat" } }));
                    // a compressor from before the modes (the plain, Digital sound): a new MIX gives it this track type's mode
                    if (juce::String (b.kind) == "eq" && (bool) have.getProperty ("before_modes", false) && ! fxLocked (id, have)
                        && b.settings.hasProperty ("character") && (int) b.settings["character"] != eqd::clean)
                        steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", have["id"] }, { "settings", obj ({ { "character", b.settings["character"] } }) },
                                          { "reason", t["name"].toString() + "'s EQ gets the " + juce::String (eqd::characterName ((int) b.settings["character"]))
                                                      + " character, the one for a " + role.toLowerCase() + " (it was the Clean one from before the characters)" } }));
                    if (juce::String (b.kind) == "compressor" && (bool) have.getProperty ("before_modes", false) && ! fxLocked (id, have))
                    {
                        auto up = obj ({});
                        for (auto* k : { "mode", "attack_ms", "release_ms", "sc_hpf_hz", "colour" })
                            if (b.settings.hasProperty (k)) up.getDynamicObject()->setProperty (k, b.settings[k]);
                        if ((int) b.settings["mode"] == comp::fet && (double) b.settings["ratio"] >= 19.5) up.getDynamicObject()->setProperty ("ratio", b.settings["ratio"]);
                        steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", have["id"] }, { "settings", up },
                                          { "reason", t["name"].toString() + "'s compressor gets the " + comp::modeName ((int) b.settings["mode"])
                                                      + " mode, the one for a " + role.toLowerCase() + " (it was the plain one from before the modes)" } }));
                    }
                    continue;
                }
                if (removedByUser (id, b.kind)) continue;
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
                                                       { "band2_q", 1.0 }, { "threshold_db", -32 }, { "attack_ms", 5 }, { "release_ms", 150 } }) },
                                  { "reason", "Makes room for " + lead["name"].toString() + ": " + t["name"].toString()
                                              + " dips around 2.5 kHz only while the vocal sings there" } }));
            // MIX AGAIN: a vocal carve the last mix eased for a boost goes back to where it starts
            if (const auto dyn = fxOf (t, "dynamic-eq"); runKind == "mix" && lead.isObject() && dyn.isObject() && ! fxLocked (id, dyn)
                && juce::StringArray { "Rhythm Guitar", "Lead Guitar", "Acoustic Guitar", "Keys", "Piano", "Synth" }.contains (role))
            {
                auto reset = obj ({});
                const double b1 = (double) dyn["settings"].getProperty ("band1_db", 4.0), b2 = (double) dyn["settings"].getProperty ("band2_db", 2.0);
                if (std::abs ((double) dyn["settings"].getProperty ("band1_hz", 0.0) - 2500.0) < 1.0 && b1 < 3.95) reset.getDynamicObject()->setProperty ("band1_db", 4.0);
                if (std::abs ((double) dyn["settings"].getProperty ("band2_hz", 0.0) - 1000.0) < 1.0 && b2 < 1.95) reset.getDynamicObject()->setProperty ("band2_db", 2.0);
                if (reset.getDynamicObject()->getProperties().size() > 0)
                    steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", dyn["id"] }, { "settings", reset },
                                      { "reason", t["name"].toString() + "'s vocal carve goes back to its start for the new mix (the last mix had eased it for a boost)" } }));
            }
            if (const auto duck = fxOf (t, "ducker"); runKind == "mix" && role == "Bass" && duck.isObject() && ! fxLocked (id, duck)
                                                       && (double) duck["settings"].getProperty ("depth_db", 5.0) < 4.95)
                steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", duck["id"] }, { "settings", obj ({ { "depth_db", 5 } }) },
                                  { "reason", t["name"].toString() + "'s kick ducking goes back to its start for the new mix (the last mix had eased it for a boost)" } }));
            if (kick.isObject() && role == "Bass" && fxOf (t, "ducker").isVoid() && ! removedByUser (id, "ducker"))
                steps.add (obj ({ { "command", "add-effect" }, { "track", id }, { "type", "ducker" }, { "key", kick["id"] },
                                  { "settings", obj ({ { "depth_db", 5 }, { "crossover_hz", 150 }, { "threshold_db", -30 }, { "attack_ms", 1 }, { "release_ms", 90 } }) },
                                  { "reason", t["name"].toString() + "'s low end dips on each " + kick["name"].toString() + " hit, so the kick punches through" } }));
        }
        if (! steps.isEmpty()) say ("Building the chains");
        applyAll (steps); steps.clear();
        if (added > 0) summary.add ("Built starting chains (" + juce::String (added) + " effects) for what's on each track.");

        // pitch: unless the user turned it off when starting MIX; a vocal gets Pitch (Natural, the song's key)
        // only where held notes are clearly off
        if (withPitch) addPitchWhereNeeded (heard);

        // the folders as buses: each family summed through its own chain
        if (session.folders().isEmpty()) control.run ("folders", obj ({ { "action", "group" } }));
        s = control.run ("session", {});
        int busFx = 0;
        if (auto* fs = s["folders"].getArray())
            for (auto& f : *fs)
            {
                auto it = busBase().find (f["name"].toString());
                if (it == busBase().end()) continue;
                const auto fid = f["id"].toString();
                for (auto& b : styled (session.sound(), f["name"].toString(), it->second))
                {
                    // a bus reverb from before the studio spaces, still exactly as MIX set it: a new MIX gives it today's
                    if (const auto have = fxOf (f, b.kind); runKind == "mix" && have.isObject() && ! fxLocked ("folder:" + f["name"].toString(), have) && ! fxLocked (fid, have))
                        if (auto up = reverbToSwap (f["name"].toString(), have, b); up.isObject())
                            steps.add (obj ({ { "command", "set-effect" }, { "folder", f["name"] }, { "effect", have["id"] }, { "settings", up }, { "mix", b.mix },
                                              { "reason", "The " + f["name"].toString() + " reverb moves from the " + spaceName ((int) have["settings"]["space"]) + " to the "
                                                          + spaceName ((int) b.settings["space"]) + ": a shorter tail that darkens as it fades, and it no longer sits on top of the words" } }));
                    if (const auto have = fxOf (f, b.kind); runKind == "mix" && reverbToSync (have, b) && ! fxLocked ("folder:" + f["name"].toString(), have) && ! fxLocked (fid, have))
                        steps.add (obj ({ { "command", "set-effect" }, { "folder", f["name"] }, { "effect", have["id"] }, { "settings", obj ({ { "sync", 1 } }) },
                                          { "reason", "The " + f["name"].toString() + " reverb follows the tempo now: its tail is gone on a beat" } }));
                    if (! fxOf (f, b.kind).isVoid() || removedByUser (fid, b.kind)) continue;
                    if (juce::String (b.kind) == "reverb" || juce::String (b.kind) == "delay")   // one shared space: the tracks' own go
                        if (auto* ts = s["tracks"].getArray())
                            for (auto& t : *ts)
                                if (t["folder"].toString() == f["name"].toString())
                                    if (auto e = fxOf (t, b.kind); ! e.isVoid() && ! fxLocked (t["id"].toString(), e))
                                        steps.add (obj ({ { "command", "remove-effect" }, { "track", t["id"] }, { "effect", e["id"] }, { "by_crucible", true },
                                                          { "reason", t["name"].toString() + "'s own " + juce::String (b.kind) + " goes: the "
                                                                      + f["name"].toString() + " folder has one shared " + juce::String (b.kind) + " for all of them" } }));
                    steps.add (obj ({ { "command", "add-effect" }, { "folder", f["name"] }, { "type", b.kind }, { "settings", b.settings.clone() }, { "mix", b.mix },
                                      { "reason", "The " + f["name"].toString() + " folder is a bus: its tracks summed through a "
                                                  + juce::String (b.kind) + " together, so they sit as one" } }));
                    ++busFx;
                }
            }
        if (! steps.isEmpty()) { say ("Building the folders' chains"); applyAll (steps); steps.clear(); }
        if (busFx > 0) summary.add ("Built the folders' own chains (" + juce::String (busFx) + " effects): drum glue, guitar glue, one reverb and echo for the lead vocals, the backing vocals glued and set back.");
        fraction = 0.1;
        tasks.push_back ([this] { passStart (1); });
    }

    /** Which named section a moment falls in ("" when none). */
    juce::String sectionAt (double t)
    {
        for (auto sec : session.sections())
            if (t >= (double) sec["start"] && t < (double) sec["end"]) return sec["name"].toString();
        return {};
    }
    static constexpr double pitchClearlyOff = 30.0;   // cents: a held note this far from its note is clearly off
    /** Pitch on each sung vocal that needs it: at least one held note clearly off (30 cents or more). Notes only a
        little off are left to the singer; the effect then tunes the held notes it finds (Natural keeps slides,
        scoops and vibrato). Says where: "3 flat notes in Chorus 2". */
    void addPitchWhereNeeded (const juce::var& heard)
    {
        juce::Array<juce::var> steps;
        juce::StringArray where;
        for (auto& t : *heard.getArray())
        {
            const auto id = t["id"].toString(), role = t["role"].toString();
            if (role != "Lead Vocal" && role != "Backing Vocal") continue;
            if (! fxOf (t, "pitch").isVoid() || removedByUser (id, "pitch")) continue;
            auto* tr = trackById (id);
            if (tr == nullptr) continue;
            say ("Listening to the pitch of " + tr->getName());
            auto cv = PitchEffect::check (*tr);
            if (cv == nullptr) continue;
            // the clearly-off notes, counted by section
            std::map<juce::String, std::pair<int, int>> bySection;   // section -> (flat, sharp)
            juce::StringArray order;
            int off = 0;
            for (auto& m : cv->moved)
            {
                if (std::abs (m.cents) < pitchClearlyOff) continue;
                ++off;
                auto sec = sectionAt (m.time);
                if (sec.isEmpty()) sec = "at " + timeText (m.time);
                if (! order.contains (sec)) order.add (sec);
                auto& c = bySection[sec];
                (m.cents > 0 ? c.first : c.second) += 1;
            }
            if (off == 0) continue;
            juce::StringArray parts;
            for (auto& sec : order)
            {
                const auto c = bySection[sec];
                juce::StringArray kinds;
                if (c.first > 0) kinds.add (juce::String (c.first) + " flat");
                if (c.second > 0) kinds.add (juce::String (c.second) + " sharp");
                const int n = c.first + c.second;
                parts.add (kinds.joinIntoString (" and ") + " note" + (n == 1 ? "" : "s") + (sec.startsWith ("at ") ? " " : " in ") + sec);
            }
            // tuning comes first: right after clean-up (or the gain staging trim), before the compressor hears it
            int pos = 1;
            for (auto* kind : { "cleanup", "trim" })
                if (auto* fx = Session::firstOfKind (*tr, kind)) { pos = juce::jmax (pos, Session::chainOf (*fx).indexOf (fx) + 2); }
            steps.add (obj ({ { "command", "add-effect" }, { "track", id }, { "type", "pitch" }, { "position", pos },
                              { "settings", obj ({ { "style", 0 }, { "speed_ms", 60 }, { "amount", 0.8 }, { "tolerance_cents", 15 }, { "key", 0 }, { "scale", 0 } }) },
                              { "reason", tr->getName() + " has held notes clearly off (" + parts.joinIntoString (", ")
                                          + "): Pitch, set to Natural, tunes the held notes to the song's key and leaves slides, scoops and vibrato alone" } }));
            where.add (tr->getName() + ": " + parts.joinIntoString (", "));
        }
        if (steps.isEmpty()) return;
        say ("Adding pitch correction");
        applyAll (steps);
        summary.add ("Added Pitch (Natural) where held notes were clearly off. " + where.joinIntoString ("; ") + ".");
    }
    static juce::String timeText (double t)
    {
        const int s = (int) std::floor (t);
        return juce::String (s / 60) + ":" + juce::String (s % 60).paddedLeft ('0', 2);
    }

    /** The user's section level moves (raise the chorus...), switched off quietly while MIX and REFINE measure: the
        passes judge the mix as it was before them, so they don't squeeze the moves back. On again after (the
        headroom at the end, the mastering and the exports hear them). */
    struct SectionLevelsAside
    {
        explicit SectionLevelsAside (Session& s)
        {
            for (auto* fx : s.masterChain())
                if (fx->state.hasProperty ("cdSectionLevel") && fx->isEnabled()) { fx->setAside (true); off.add (fx); }
        }
        ~SectionLevelsAside() { for (auto* fx : off) fx->setAside (false); }
        juce::Array<CDEffect*> off;
    };
    /** How much the user's section level moves change the sound at time t (a factor: 1 = no change), with the same
        short fades the master's section trims use. */
    /** The user's section level moves as they stand: each a gain (a factor) over its time ranges. Read once. */
    struct SectionMove { double lin; std::vector<juce::Range<double>> ranges; };
    std::vector<SectionMove> sectionMoves()
    {
        std::vector<SectionMove> out;
        for (auto* fx : session.masterChain())
        {
            if (! fx->state.hasProperty ("cdSectionLevel") || ! fx->isEnabled()) continue;
            out.push_back ({ juce::Decibels::decibelsToGain ((double) fx->stored (fx->indexOf ("gain_db"))), fx->sections() });
        }
        return out;
    }
    /** How much the moves change the sound at time t (a factor: 1 = no change), with the same short fades the
        master's section trims use. */
    static double sectionGainAt (const std::vector<SectionMove>& moves, double t)
    {
        double g = 1.0;
        const double ramp = 0.01;
        for (auto& mv : moves)
            for (auto& r : mv.ranges)
            {
                if (t <= r.getStart() - ramp || t >= r.getEnd() + ramp) continue;
                const double gate = juce::jlimit (0.0, 1.0, juce::jmin ((t - (r.getStart() - ramp)) / ramp, ((r.getEnd() + ramp) - t) / ramp));
                g *= 1.0 + gate * (mv.lin - 1.0);
            }
        return g;
    }
    bool anySectionLevels()
    {
        for (auto* fx : session.masterChain()) if (fx->state.hasProperty ("cdSectionLevel") && fx->isEnabled()) return true;
        return false;
    }
    void applySectionLevels (juce::AudioBuffer<float>& b, double sr)
    {
        const auto moves = sectionMoves();   // read once, not for every sample
        if (moves.empty()) return;
        const double ramp = 0.01;
        for (auto& mv : moves)
            for (auto& r : mv.ranges)
            {   // only the samples inside each range (and its fades) are touched
                const int from = juce::jmax (0, (int) std::floor ((r.getStart() - ramp) * sr)), to = juce::jmin (b.getNumSamples(), (int) std::ceil ((r.getEnd() + ramp) * sr) + 1);
                for (int i = from; i < to; ++i)
                {
                    const double t = i / sr;
                    if (t <= r.getStart() - ramp || t >= r.getEnd() + ramp) continue;
                    const double gate = juce::jlimit (0.0, 1.0, juce::jmin ((t - (r.getStart() - ramp)) / ramp, ((r.getEnd() + ramp) - t) / ramp));
                    const float g = (float) (1.0 + gate * (mv.lin - 1.0));
                    for (int c = 0; c < b.getNumChannels(); ++c) b.getWritePointer (c)[i] *= g;
                }
            }
    }

public:
    /** For the checks: false judges a track by how loud it is where it plays, as before 1.0.4. */
    bool weighBySongPart = true;
    bool tidyChains = true; // (for the tests: off is easing cuts only on the tracks being boosted, and clippers ahead of the EQ, as before 1.0.7)
    bool widen = true;      // (for the tests: off is panning and widening as before 1.0.7)
    bool oneOfEach = true;  // (for the tests: off is MASTER with an EQ and a glue in every stage, as before 1.0.6)
    bool subApart = true;   // (for the tests: off is how MASTER treated the low end before 1.0.5)
private:
    /** How much less (or more) a track gives the whole song than the stretch it was measured on: a boom that plays 8
        seconds of 5 minutes hardly moves the song's sub, however loud it is there. In dB, added to its level when the
        tone pass asks which tracks carry a band. (From "Droid - Boss Fight", Dec 2026: two short lead vocals took 9 dB
        cuts at 300 Hz and a one-minute effect the sub's, while the gaps hardly moved and the kick wasn't touched.) */
    static double songPartDb (const std::vector<bool>& act, juce::Range<double> win, double songSeconds)
    {
        const int a0 = (int) (win.getStart() / 0.5), a1 = juce::jmax (a0 + 1, (int) (win.getEnd() / 0.5));
        int inWin = 0, all = 0;
        for (int b = 0; b < (int) act.size(); ++b) if (act[(size_t) b]) { ++all; if (b >= a0 && b < a1) ++inWin; }
        if (all == 0 || inWin == 0 || songSeconds <= 0.5) return 0.0;   // can't tell: as measured
        const double inSong = all / juce::jmax (1.0, songSeconds / 0.5), inStretch = inWin / (double) (a1 - a0);
        return juce::jlimit (-24.0, 3.0, 10.0 * std::log10 (inSong / inStretch));
    }
    /** A track's level in a band as the whole song hears it. */
    double songLevel (const juce::var& t, double level) const
    {
        const auto it = songPart.find (t["id"].toString());
        return weighBySongPart && it != songPart.end() ? level + it->second : level;
    }
    std::map<juce::String, double> songPart;
public:
    /** For the tests: how much of a band each track holds in the mix (as last listened to), biggest first. */
    juce::String carriersOf (int band)
    {
        std::vector<std::pair<double, juce::String>> all; double total = 0;
        auto ss = control.run ("session", {});
        for (auto& t : *ss["tracks"].getArray())
            if (auto it = trackM.find (t["id"].toString()); it != trackM.end() && it->second.ok)
            {
                const double p = std::pow (10.0, songLevel (t, it->second.level[band]) / 10.0);
                total += p; all.push_back ({ p, t["name"].toString() });
            }
        std::sort (all.begin(), all.end(), [] (auto& a, auto& b) { return a.first > b.first; });
        juce::String out;
        for (auto& [p, n] : all) if (p > 0.01 * total) out << n << " " << juce::String (juce::roundToInt (100 * p / total)) << "%  ";
        return out + "| the tracks add up to " + juce::String (10.0 * std::log10 (total + 1e-20) - mixM.level[band], 1) + " dB against the mix";
    }
private:

    void passStart (int n)
    {
        pass = n;
        trackM.clear();
        auto mixFile = tmp.getChildFile ("mix.wav");
        say ("Pass " + juce::String (n) + ": playing the mix through");
        bool rendered;
        { SectionLevelsAside aside (session); rendering = true; rendered = session.renderMix (mixFile, 32); rendering = false; }
        if (! rendered) throw CommandError ("the mix couldn't be rendered");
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
            // a track that hardly plays in the mix's loudest 30 seconds (a verse vocal, an intro part) is measured where it
            // does play: its own busiest 30 seconds, so it's judged by its own sound and not by a few stray notes
            juce::Range<double> win = window;
            {
                const auto& act = activityOf (t);
                const int a0 = (int) (window.getStart() / 0.5), a1 = (int) (window.getEnd() / 0.5);
                int inWin = 0, all = 0;
                for (int b = 0; b < (int) act.size(); ++b) if (act[(size_t) b]) { ++all; if (b >= a0 && b < a1) ++inWin; }
                if (all >= 2 && inWin < 0.4 * juce::jmin (all, a1 - a0))   // even a few hits: it's measured where they are
                {
                    const int span = juce::jmax (1, a1 - a0);
                    int best = -1, bestAt = 0, run = 0;
                    for (int b = 0; b < (int) act.size(); ++b)
                    {
                        run += act[(size_t) b] ? 1 : 0;
                        if (b >= span) run -= act[(size_t) (b - span)] ? 1 : 0;
                        if (b >= span - 1 && run > best) { best = run; bestAt = b - span + 1; }
                    }
                    if (best > inWin) win = { bestAt * 0.5, (bestAt + span) * 0.5 };
                }
                songPart[id] = songPartDb (act, win, mixM.seconds);
            }
            tasks.push_back ([this, id, name, k, total, n, win]
            {
                fraction = 0.1 + 0.8 * ((n - 1) + 0.9 * k / (double) juce::jmax (1, total)) / maxPasses;
                say ("Pass " + juce::String (n) + ": listening to " + name + " (" + juce::String (k) + " of " + juce::String (total) + ")");
                if (auto* t = trackById (id))
                {
                    auto f = tmp.getChildFile ("track.wav");
                    SectionLevelsAside aside (session);
                    // nothing it's heard through has changed since it was last listened to: it would measure the same
                    // It's listened to as it arrives at the master (the master's own glue and clipper cost more than the
                    // track did, and a track alone doesn't drive them as the mix does); the master's plain gain is added
                    // to the numbers. A fader that moved since the last listen is added the same way, when nothing
                    // after the fader reacts to level (no effects on its bus).
                    const bool linear = faderIsLinear (*t);
                    const double fader = t->getVolumePlugin() != nullptr ? (double) t->getVolumePlugin()->getVolumeDb() : 0.0;
                    const double master = masterPlainGainDb();
                    const auto key = heardThroughKey (*t, win, linear);
                    if (auto it = trackHeard.find (id); it != trackHeard.end() && it->second.key == key && (! linear || (fader > -60.0 && it->second.faderDb > -60.0)))
                    {
                        trackM[id] = shifted (it->second.m, master + (linear ? fader - it->second.faderDb : 0.0));
                        ++listensSaved;
                        return;
                    }
                    if (session.renderTrack (*t, f, 32, win, false, false))
                    {
                        const auto m = analysis::measureFile (f);
                        trackHeard[id] = { key, m, fader };
                        trackM[id] = shifted (m, master);
                    }
                }
            });
        }
        tasks.push_back ([this, n] { plan (n); });
    }

    /** Everything a track is heard through when it's listened to alone: its own clips, chain and pan, the tracks its
        effects listen to (a key), its folder's chain and level, and where in the song. Not the master (it's listened to
        before it), and not its own fader when a fader move only makes it louder or quieter. The same key: the same sound. */
    struct Heard { juce::int64 key = 0; Measure m; double faderDb = 0; };
    std::map<juce::String, Heard> trackHeard;
    int listensSaved = 0;
    juce::int64 heardThroughKey (te::AudioTrack& t, juce::Range<double> win, bool withoutFader)
    {
        juce::String k;
        auto st = t.state.createCopy();
        if (withoutFader)
            for (auto c : st)
                if (c.hasType (te::IDs::PLUGIN) && c[te::IDs::type].toString() == te::VolumeAndPanPlugin::xmlTypeName) c.removeProperty (te::IDs::volume, nullptr);
        k << st.toXmlString() << "|" << win.getStart() << "-" << win.getEnd() << "|" << session.renderTail();
        for (auto* fx : Session::chain (t))
            if (auto* key = Session::keyOf (*fx)) k << "|key:" << key->state.toXmlString();
        for (auto* f = t.getParentFolderTrack(); f != nullptr; f = f->getParentFolderTrack())
        {
            k << "|bus:" << (int) f->isMuted (false) << (int) f->isSolo (false);
            for (auto* p : f->pluginList.getPlugins()) k << p->state.toXmlString();
        }
        return k.hashCode64();
    }
    /** A fader move only makes this track louder or quieter where it's measured: nothing on its bus reacts to level. */
    static bool faderIsLinear (te::AudioTrack& t)
    {
        for (auto* f = t.getParentFolderTrack(); f != nullptr; f = f->getParentFolderTrack())
            for (auto* fx : Session::busChain (*f)) if (fx->isEnabled()) return false;
        return true;
    }
    /** The master's plain gain (its fader and trims): what a track measured before the master gains on its way out. */
    double masterPlainGainDb()
    {
        double g = session.masterVolumeDb();
        for (auto* fx : session.masterChain())
            if (fx->isEnabled() && juce::String (fx->kind()) == "trim") g += fx->stored (fx->indexOf ("gain_db"));
        return g;
    }
    static Measure shifted (Measure m, double db)
    {
        for (auto* v : { &m.lufs, &m.truePeakDb, &m.topLufs, &m.activeLufs }) if (*v > -99.0) *v += db;
        for (auto& l : m.level) l += db;
        return m;
    }

    /** The mix clipper: the master's clipper that isn't part of the mastering chain. */
    CDEffect* mixClipper()
    {
        for (auto* fx : session.masterChain())
            if (juce::String (fx->kind()) == "clipper" && ! (bool) fx->state[masteringId]) return fx;
        return nullptr;
    }
    /** The mix limiter: the master's limiter that isn't part of the mastering chain. */
    CDEffect* mixLimiter()
    {
        for (auto* fx : session.masterChain())
            if (juce::String (fx->kind()) == "limiter" && ! (bool) fx->state[masteringId]) return fx;
        return nullptr;
    }
    /** The mix glue: the master's compressor that isn't part of the mastering chain. */
    CDEffect* mixGlue()
    {
        for (auto* fx : session.masterChain())
            if ((juce::String (fx->kind()) == "dominatrix" || juce::String (fx->kind()) == "compressor") && ! (bool) fx->state[masteringId]) return fx;
        return nullptr;
    }

    //==============================================================================
    // Pans. The drums sit as the drummer hears them (a right-handed kit): hi-hat left, toms from high (left) to
    // floor (right), ride right, overheads and rooms spread. Guitars and backing vocals are listened to: two tracks
    // that play the same part in separate takes (their loudness moves together, the waveforms don't match) are
    // a double, panned apart; two mics on one source (the waveforms match) stay together.
    struct Env { std::vector<float> db; double rate = 0; };
    static constexpr double envHop = 0.05;   // 50 ms frames
    Env envelopeOf (te::AudioTrack& t) const
    {
        Env e; e.rate = Session::stemRate (t);
        const double len = session.length().inSeconds();
        if (e.rate <= 0 || len <= 0) return e;
        auto x = Session::stemMono (t, 0, len, e.rate);
        const int hop = juce::jmax (1, (int) (e.rate * envHop));
        for (size_t i = 0; i + (size_t) hop <= x.size(); i += (size_t) hop)
        {
            double ss = 0; for (int k = 0; k < hop; ++k) ss += (double) x[i + (size_t) k] * x[i + (size_t) k];
            e.db.push_back ((float) juce::jmax (-80.0, 10.0 * std::log10 (ss / hop + 1e-12)));
        }
        return e;
    }
    /** How alike two tracks' loudness moves over the song (-1..1), where either plays. */
    static double envCorr (const Env& a, const Env& b)
    {
        const size_t n = juce::jmin (a.db.size(), b.db.size());
        double sa = 0, sb = 0; int m = 0;
        for (size_t i = 0; i < n; ++i) if (juce::jmax (a.db[i], b.db[i]) > -50.0f) { sa += a.db[i]; sb += b.db[i]; ++m; }
        if (m < 40) return 0;
        sa /= m; sb /= m;
        double num = 0, da = 0, dbb = 0;
        for (size_t i = 0; i < n; ++i)
            if (juce::jmax (a.db[i], b.db[i]) > -50.0f)
            { const double x = a.db[i] - sa, y = b.db[i] - sb; num += x * y; da += x * x; dbb += y * y; }
        return da > 0 && dbb > 0 ? num / std::sqrt (da * dbb) : 0;
    }
    /** How alike two tracks' waveforms are where both play loudest (0..1, within 5 ms either way): high for two mics on one source. */
    double waveCorr (te::AudioTrack& ta, te::AudioTrack& tb, const Env& a, const Env& b) const
    {
        if (a.rate <= 0 || std::abs (a.rate - b.rate) > 1.0) return 0;
        const size_t n = juce::jmin (a.db.size(), b.db.size());
        const int w = (int) (2.0 / envHop);
        if (n < (size_t) w) return 0;
        double best = -1e9, run = 0; size_t at = 0;
        for (size_t i = 0; i < n; ++i)
        {
            run += juce::jmin (a.db[i], b.db[i]);
            if (i >= (size_t) w) run -= juce::jmin (a.db[i - (size_t) w], b.db[i - (size_t) w]);
            if (i + 1 >= (size_t) w && run > best) { best = run; at = i + 1 - (size_t) w; }
        }
        return waveCorrAt (ta, tb, a.rate, at * envHop);
    }
    /** Whether two tracks are the two sides of a stereo recording: the same in places (one voice in the middle), different
        in others. Two mics on one singer, or a copy, are alike all through. Listens to up to 16 stretches where both play. */
    bool twoSidesOfOne (te::AudioTrack& ta, te::AudioTrack& tb, const Env& a, const Env& b) const
    {
        if (a.rate <= 0 || std::abs (a.rate - b.rate) > 1.0) return false;
        const size_t n = juce::jmin (a.db.size(), b.db.size()), w = (size_t) (2.0 / envHop);
        std::vector<size_t> on;
        for (size_t i = 0; i + w <= n; i += w)
        {
            double q = 0; for (size_t k = 0; k < w; ++k) q += juce::jmin (a.db[i + k], b.db[i + k]);
            if (q / (double) w > -50.0) on.push_back (i);
        }
        if (on.size() < 4) return false;
        const size_t step = juce::jmax ((size_t) 1, on.size() / 16);
        std::vector<double> c;
        for (size_t i = 0; i < on.size(); i += step) c.push_back (waveCorrAt (ta, tb, a.rate, on[i] * envHop));
        std::sort (c.begin(), c.end());
        return c[c.size() / 4] < 0.85;
    }
    double waveCorrAt (te::AudioTrack& ta, te::AudioTrack& tb, double rate, double at) const
    {
        const int L = (int) (0.005 * rate);
        const double from = juce::jmax (0.0, at - 0.005);
        auto x = Session::stemMono (ta, from, 2.0 + 0.01, rate), y = Session::stemMono (tb, from, 2.0 + 0.01, rate);
        const int len = (int) juce::jmin (x.size(), y.size()) - 2 * L;
        if (len <= 0) return 0;
        double ex = 0, ey = 0;
        for (int i = L; i < L + len; ++i) { ex += (double) x[(size_t) i] * x[(size_t) i]; ey += (double) y[(size_t) i] * y[(size_t) i]; }
        if (ex <= 0 || ey <= 0) return 0;
        double top = 0;
        for (int lag = -L; lag <= L; lag += 2)
        {
            double acc = 0;
            for (int i = L; i < L + len; i += 2) acc += (double) x[(size_t) i] * y[(size_t) (i + lag)];
            top = juce::jmax (top, std::abs (acc) * 2.0 / std::sqrt (ex * ey));
        }
        return juce::jmin (1.0, top);
    }

    void planPans (const juce::var& heard, juce::Array<juce::var>& steps, juce::StringArray& found)
    {
        int panned = 0;
        panStart.clear();
        auto pan = [&] (const juce::var& t, double v, const juce::String& why)
        {
            ++panned;
            steps.add (obj ({ { "command", "set-track" }, { "track", t["id"] }, { "pan", std::round (v * 100.0) / 100.0 },
                              { "reason", t["name"].toString() + ": " + why } }));
        };
        // free to pan: centred, or a guitar still where the old rule put its double (45%: it now goes hard left and right)
        const bool audience = drumsAudienceView();
        const double dv = audience ? -1.0 : 1.0;   // the drummer's left is the audience's right
        auto wideStem = [&] (const juce::var& t)
        {   // a stereo stem with its own spread inside (overheads, rooms, all the toms in one)
            auto tm = trackM.find (t["id"].toString());
            return tm != trackM.end() && tm->second.ok && tm->second.sideToMidDb > -15.0;
        };
        auto free = [&] (const juce::var& t)
        {
            if (panLocked (t["id"].toString())) return false;
            const double p = std::abs ((double) t["pan"]);
            return p <= 0.05 || (t["role"].toString().contains ("Guitar") && std::abs (p - 0.45) < 0.006);
        };
        auto lower = [] (const juce::var& t) { return " " + t["name"].toString().toLowerCase().replaceCharacters ("_-.()[]", "       ") + " "; };
        auto has = [&] (const juce::var& t, std::initializer_list<const char*> words) { auto n = lower (t); for (auto* w : words) if (n.contains (w)) return true; return false; };
        juce::Array<juce::var> toms, ohs, rooms, family[4];
        std::map<juce::String, double> wideSynths;   // id -> its width (sides against middle, dB): narrowed before it's spread   // family: rhythm/acoustic guitars, lead guitars, backing vocals, synths and keys
        // double tracks named as such (Vox, Vox DT1, Vox DT2): the original stays in the middle, the doubles go either side
        juce::StringArray handled;
        {
            std::map<juce::String, juce::Array<juce::var>> groups;
            for (auto& t : *heard.getArray())
                if (free (t)) groups[doubleBase (t["name"].toString())].add (t);
            for (auto& [base, ts] : groups)
            {
                juce::Array<juce::var> doubles; juce::var original;
                for (auto& t : ts) (isDoubleTake (t["name"].toString()) ? doubles.add (t) : (void) (original = t));
                if (doubles.isEmpty() || base.isEmpty()) continue;
                std::sort (doubles.begin(), doubles.end(), [] (const juce::var& x, const juce::var& y) { return x["name"].toString() < y["name"].toString(); });
                const auto role = doubles[0]["role"].toString();
                const double amt = role == "Lead Vocal" ? 0.3 : role.contains ("Guitar") ? 0.9 : role == "Backing Vocal" ? 0.6 : 0.5;
                const bool guitar = role.contains ("Guitar");
                const juce::String why = "a double of " + (original.isVoid() ? base : original["name"].toString()) + ": the doubles either side, the original in the middle";
                if (doubles.size() == 1 && ! original.isVoid())
                {   // one double: a guitar and its double go hard left and right (the wall of guitars); others split a little
                    const double v = guitar ? amt : amt * 0.5;
                    pan (original, -v, guitar ? "a double-tracked guitar: the take and its double hard left and right (90%), so the part sounds wide" : why);
                    pan (doubles[0], v, guitar ? "a double-tracked guitar: the take and its double hard left and right (90%), so the part sounds wide" : why);
                    handled.add (original["id"].toString());
                }
                else
                    for (int i = 0; i < doubles.size(); ++i)
                        pan (doubles[i], (i % 2 == 0 ? -1.0 : 1.0) * amt * (1.0 - 0.3 * (i / 2)), why);
                if (! original.isVoid()) handled.add (original["id"].toString());
                for (auto& d : doubles) handled.add (d["id"].toString());
            }
        }
        for (auto& t : *heard.getArray())
        {
            if (! free (t) || handled.contains (t["id"].toString())) continue;
            const auto role = t["role"].toString();
            const int side = sideOf (t["name"].toString());
            const bool drum = Session::isDrumRole (role) || role == "Other";
            if (role == "Hi-Hat" || (drum && has (t, { "hat", " hh ", "hihat" })))
            { pan (t, -0.35 * dv, juce::String ("the hi-hat sits to the ") + (audience ? "right (audience view)" : "drummer's left (drummer's view)")); continue; }
            if (drum && has (t, { "ride" }))
            { pan (t, 0.4 * dv, juce::String ("the ride sits to the ") + (audience ? "left (audience view)" : "drummer's right (drummer's view)")); continue; }
            if (side != 0)
            {   // a pair by name; a drum mic's left and right are the drummer's, so the audience view trades them
                const double amt = role == "Overheads" || role == "Room" ? 1.0 : role.contains ("Guitar") ? 0.9 : 0.6;
                const double v = side * amt * (Session::isDrumRole (role) ? dv : 1.0);
                pan (t, v, "the " + juce::String (side < 0 ? "left" : "right") + " side of a pair (by its name)"
                           + (Session::isDrumRole (role) ? (audience ? ", as the audience sees the kit" : ", as the drummer sits") : juce::String()));
                continue;
            }
            if (role == "Toms" && wideStem (t)) continue;   // all the toms in one stereo stem: already spread inside it
            if (role == "Toms") toms.add (t);
            else if (role == "Overheads" && ! has (t, { "crash", "china", "splash" })) ohs.add (t);
            else if (role == "Room") rooms.add (t);
            else if (role == "Rhythm Guitar" || role == "Acoustic Guitar") family[0].add (t);
            else if (role == "Lead Guitar") family[1].add (t);
            else if (role == "Backing Vocal") family[2].add (t);
            else if (juce::StringArray { "Synth", "Keys", "Piano", "Strings" }.contains (role))
            {   // a synth or keys part that's mostly low end (a sub, a synth bass) stays in the middle; the rest are spread.
                // One that's already wide (a stereo pad) is narrowed first if it's moved, so several wide parts sit side
                // by side instead of all filling left to right on top of each other
                auto tm = trackM.find (t["id"].toString());
                const bool wide = tm != trackM.end() && tm->second.ok && tm->second.sideToMidDb > -15.0;
                const bool low = tm != trackM.end() && tm->second.ok
                                 && 10.0 * std::log10 (std::pow (10.0, tm->second.share[0] / 10.0) + std::pow (10.0, tm->second.share[1] / 10.0)) > -3.0;
                if (! low) family[3].add (t);
                if (wide && ! low) wideSynths[t["id"].toString()] = tm->second.sideToMidDb;
            }
        }
        // toms: high to floor tom, left to right as the drummer sits (right to left as the audience sees them)
        if (! toms.isEmpty())
        {
            std::stable_sort (toms.begin(), toms.end(), [&] (const juce::var& a, const juce::var& b) { return ! has (a, { "floor", " ft ", "low" }) && has (b, { "floor", " ft ", "low" }); });
            for (int i = 0; i < toms.size(); ++i)
            {
                const double v = toms.size() == 1 ? (has (toms[i], { "floor", " ft ", "low" }) ? 0.45 : -0.25) : -0.35 + 0.85 * i / (toms.size() - 1);
                pan (toms[i], v * dv, audience ? "toms run from high on the right to the floor tom on the left (audience view)"
                                               : "toms run from high on the drummer's left to the floor tom on the right (drummer's view)");
            }
        }
        for (auto* pair : { &ohs, &rooms })
            if (pair->size() == 2)
            {
                const double amt = pair == &ohs ? 1.0 : 0.9;
                pan ((*pair)[0], -amt * dv, juce::String ("the overheads (or room mics) spread wide, the first ") + (audience ? "right (audience view)" : "left (drummer's view)"));
                pan ((*pair)[1], amt * dv, juce::String ("the overheads (or room mics) spread wide, the second ") + (audience ? "left (audience view)" : "right (drummer's view)"));
            }
        // stereo drum stems (overheads, rooms, cymbals, all the toms in one) carry their own left and right. Which way
        // they were mixed is read from where the hi-hat is (the louder high end); if it's the other perspective,
        // left and right are traded on all of them (a Stereo Width with Swap L/R)
        {
            juce::Array<juce::var> wide;
            for (auto& t : *heard.getArray())
            {
                const auto role = t["role"].toString();
                if (! Session::isDrumRole (role) || role == "Kick" || role == "Snare" || ! wideStem (t) || panLocked (t["id"].toString())) continue;
                wide.add (t);
            }
            const double hatLeft = wide.isEmpty() ? 0.0 : drumStemsDrummerSide (wide);
            const bool read = hatLeft != 0.0;
            const bool swap = read && (audience ? hatLeft > 0 : hatLeft < 0);
            for (auto& t : wide)
            {
                if (! swap) break;
                const auto w = fxOf (t, "width");
                const auto why = t["name"].toString() + ": left and right traded, so the kit reads " + (audience ? "as the audience sees it" : "as the drummer sits")
                                 + " (the stems were mixed the other way: the high toms and hi-hat were on the " + (hatLeft > 0 ? "left" : "right") + ")";
                if (w.isVoid()) steps.add (obj ({ { "command", "add-effect" }, { "track", t["id"] }, { "type", "width" }, { "settings", obj ({ { "width", 100 }, { "swap", 1 } }) }, { "reason", why } }));
                else steps.add (obj ({ { "command", "set-effect" }, { "track", t["id"] }, { "effect", w["id"] }, { "settings", obj ({ { "swap", 1 } }) }, { "reason", why } }));
            }
            if (swap) summary.add ("Drums: the stereo drum stems were mixed from the " + juce::String (audience ? "drummer's seat" : "audience")
                                   + "; left and right are traded so the kit reads " + (audience ? "as the audience sees it." : "as the drummer sits."));
            }
        // guitars and backing vocals: listen for doubles
        const double amounts[4][3] { { 0.9, 0.7, 0.5 }, { 0.5, 0.3, 0.2 }, { 0.5, 0.3, 0.2 }, { 0.65, 0.5, 0.35 } };   // the first guitar double hard left and right (90%: a little of each in the other side); synth doubles less, so they don't fight the guitars
        const char* what[4] { "guitar", "lead guitar", "backing vocal", "synth or keys part" };
        int doubles = 0;
        for (int f = 0; f < 4; ++f)
        {
            auto& ts = family[f];
            if (ts.size() < 2) continue;
            auto loudOf = [&] (const juce::var& t) { auto tm = trackM.find (t["id"].toString()); return tm != trackM.end() && tm->second.ok ? tm->second.lufs : -100.0; };
            std::vector<Env> env;
            for (auto& t : ts) env.push_back (trackById (t["id"].toString()) ? envelopeOf (*trackById (t["id"].toString())) : Env {});
            // same source (two mics on one amp, a DI and its amp): they move as one
            std::vector<int> group ((size_t) ts.size());
            for (int i = 0; i < ts.size(); ++i) group[(size_t) i] = i;
            struct P { int a, b; double ec; };
            std::vector<P> pairs;
            for (int i = 0; i < ts.size(); ++i)
                for (int j = i + 1; j < ts.size(); ++j)
                {
                    const double ec = envCorr (env[(size_t) i], env[(size_t) j]);
                    if (ec < 0.5) continue;
                    auto* ta = trackById (ts[i]["id"].toString()); auto* tb = trackById (ts[j]["id"].toString());
                    const double wc = ta && tb ? waveCorr (*ta, *tb, env[(size_t) i], env[(size_t) j]) : 0;
                    // two backing vocal tracks alike in places and not in others, as loud as each other, are the two sides of a stereo
                    // recording of the group ("Im Alright"), not two mics on one singer: they go apart
                    const bool twoSides = widen && f == 2 && wc > 0.7 && std::abs (loudOf (ts[i]) - loudOf (ts[j])) < 3.0
                                          && twoSidesOfOne (*ta, *tb, env[(size_t) i], env[(size_t) j]);
                    if (wc > 0.7 && ! twoSides) group[(size_t) j] = group[(size_t) i];   // one source
                    else pairs.push_back ({ i, j, ec });
                }
            std::sort (pairs.begin(), pairs.end(), [] (const P& x, const P& y) { return x.ec > y.ec; });
            std::vector<bool> used ((size_t) ts.size(), false);
            auto members = [&] (int g) { juce::Array<int> m; for (int k = 0; k < ts.size(); ++k) if (group[(size_t) k] == group[(size_t) g]) m.add (k); return m; };
            int k = 0;
            for (auto& pr : pairs)
            {
                if (group[(size_t) pr.a] == group[(size_t) pr.b] || used[(size_t) group[(size_t) pr.a]] || used[(size_t) group[(size_t) pr.b]]) continue;
                used[(size_t) group[(size_t) pr.a]] = used[(size_t) group[(size_t) pr.b]] = true;
                const double amt = amounts[f][juce::jmin (k, 2)];
                ++k; ++doubles;
                const juce::String why = juce::String ("a double-tracked ") + what[f] + " (it plays the same part as "
                                         + ts[pr.b]["name"].toString() + " in a separate take): the two go to opposite sides, so the part sounds wide";
                for (int m : members (pr.a)) pan (ts[m], -amt, why);
                for (int m : members (pr.b)) pan (ts[m], amt, juce::String ("a double-tracked ") + what[f] + " (the other take of "
                                                       + ts[pr.a]["name"].toString() + "): the two go to opposite sides, so the part sounds wide");
            }
            // what's left of this family: spread a little either side
            int left = 0;
            juce::Array<int> rest;
            for (int i = 0; i < ts.size(); ++i) if (group[(size_t) i] == i && ! used[(size_t) i]) rest.add (i);
            if (f == 3 && rest.size() >= 2)
            {   // synths and keys: the one that plays most and loudest stays in the middle (it may be the lead line); the
                // others alternate left and right, a little wider each pair
                auto prominence = [&] (int g)
                {
                    const auto& t = ts[g];
                    int on = 0; for (auto a : activityOf (t)) on += a ? 1 : 0;
                    auto tm = trackM.find (t["id"].toString());
                    const double loud = tm != trackM.end() && tm->second.ok ? (tm->second.activeLufs > -99 ? tm->second.activeLufs : tm->second.lufs) : -100.0;
                    return loud + 10.0 * std::log10 (1.0 + on);
                };
                int lead = rest[0];
                for (int g : rest) if (prominence (g) > prominence (lead)) lead = g;
                static const double spread[] { 0.3, 0.3, 0.45, 0.45, 0.5, 0.5 };
                int i = 0;
                for (int g : rest)
                {
                    if (g == lead) continue;
                    const double v = (i % 2 == 0 ? -1.0 : 1.0) * spread[juce::jmin (i, 5)];
                    ++i;
                    for (int m : members (g)) pan (ts[m], v, "one of several synth or keys parts: spread to one side so they don't pile up in the centre (the most prominent, "
                                                             + ts[lead]["name"].toString() + ", stays in the middle)");
                }
            }
            else if (rest.size() >= 2)
                for (int g : rest)
                {
                    const double v = (left++ % 2 == 0 ? -1.0 : 1.0) * (f == 2 ? 0.3 : 0.35);
                    for (int m : members (g)) pan (ts[m], v, juce::String ("one of several ") + what[f] + " parts: spread a little to one side so they don't pile up in the centre");
                }
        }
        // the wide synths that were moved to a side: narrowed so each holds its own place (the low end mono, below 150 Hz)
        int narrowed = 0;
        if (! wideSynths.empty())
        {
            std::map<juce::String, double> movedTo;
            for (auto& st : steps)
                if (st["command"].toString() == "set-track" && st.hasProperty ("pan")) movedTo[st["track"].toString()] = (double) st["pan"];
            auto sess = control.run ("session", {});
            for (auto& [id, s2m] : wideSynths)
            {
                auto mv = movedTo.find (id);
                if (mv == movedTo.end() || std::abs (mv->second) < 0.05 || removedByUser (id, "width")) continue;
                // about half as wide as a stereo pad usually is (sides 9 dB under the middle), at least 35%
                const int w = (int) std::round (juce::jlimit (35.0, 80.0, 100.0 * std::pow (10.0, (-9.0 - s2m) / 20.0)));
                juce::var t;
                if (auto* ts = sess["tracks"].getArray()) for (auto& x : *ts) if (x["id"].toString() == id) t = x;
                const juce::String name = t["name"].toString();
                const juce::String why = name + " is a wide stereo part (its sides " + juce::String (s2m, 1) + " dB against its middle"
                                         + (s2m > 0 ? ", wider than it is centred: parts of it cancel in mono" : "")
                                         + "): narrowed to " + juce::String (w) + "% so it holds its own side of the mix next to the other synths, with its low end mono";
                auto settings = obj ({ { "width", w }, { "mono_below_hz", 150 } });
                auto e = fxOf (t, "width");
                if (e.isVoid()) steps.add (obj ({ { "command", "add-effect" }, { "track", id }, { "type", "width" }, { "settings", settings }, { "reason", why } }));
                else steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", e["id"] }, { "settings", settings }, { "reason", why } }));
                ++narrowed;
            }
        }
        if (narrowed > 0) found.add ("narrowed " + juce::String (narrowed) + " wide synth" + (narrowed == 1 ? "" : "s") + " so they sit side by side");
        if (panned > 0) found.add ("panned " + juce::String (panned) + " track" + (panned == 1 ? "" : "s")
                                   + (doubles > 0 ? " (" + juce::String (doubles) + " double" + (doubles == 1 ? "" : "s") + " found)" : juce::String()));
    }

    /** After the first pass: a mix whose body (200 Hz to 2 kHz) is narrower than the reference's has what MIX already put to
        the sides moved further out. (From "Im Alright", Dec 2026: 5 dB narrower than the reference there and as wide as it
        above 3 kHz: an acoustic pair at 60% and a backing pair at 30 to 50%.) Doubled guitars go as far as hard left and
        right, a backing pair to 80%, single parts to 70%. The centre stays the centre: lead vocals, drums, bass, and whatever the user panned. */
    std::map<juce::String, double> panStart;   // where MIX first put each track it moved further out
    void planWidth (const juce::var& heard, juce::Array<juce::var>& steps, juce::StringArray& found)
    {
        if (refM.bodyWidthDb < -30.0) return;   // a mono reference (or none measured)
        const double gap = refM.bodyWidthDb - mixM.bodyWidthDb;
        if (gap < 1.5 || mixM.topWidthDb > refM.topWidthDb + 1.0) return;   // (the top already wider: more would only spread the cymbals and strings)
        int moved = 0;
        for (auto& t : *heard.getArray())
        {
            const auto role = t["role"].toString();
            const double p = t["pan"], a = std::abs (p);
            if (a < 0.1 || panLocked (t["id"].toString())) continue;
            if (! role.contains ("Guitar") && ! juce::StringArray { "Backing Vocal", "Synth", "Keys", "Piano", "Strings" }.contains (role)) continue;
            const double first = panStart.emplace (t["id"].toString(), a).first->second;
            const double most = first < 0.45 ? 0.7 : role == "Backing Vocal" ? 0.8 : 1.0;   // (a pair's halves start at 50% or more, a single part's under it)
            const double to = std::round (juce::jmin (juce::jmax (a, most), a + juce::jmin (0.3, 0.06 * gap)) * 100.0) / 100.0;
            if (to - a < 0.02) continue;
            ++moved;
            steps.add (obj ({ { "command", "set-track" }, { "track", t["id"] }, { "pan", p < 0 ? -to : to },
                              { "reason", t["name"].toString() + ": further to its side (" + juce::String (juce::roundToInt (100 * a)) + "% to " + juce::String (juce::roundToInt (100 * to))
                                          + "%): between 200 Hz and 2 kHz the mix is " + juce::String (gap, 1) + " dB narrower than the reference" } }));
        }
        if (moved > 0) found.add ("spread " + juce::String (moved) + " track" + (moved == 1 ? "" : "s") + " wider (the mix's body was " + juce::String (gap, 1) + " dB narrower than the reference)");
    }

    /** The lead vocal lines and the harmonies, by listening rather than by name: of the vocals called "lead" (not
        doubles), the one that sings most is a lead line, and so is each that sings at other times (a verse vocal, a
        chorus vocal: each is the lead in its part). One that mostly sings while a lead line does is a harmony, and so
        are its doubles: they're balanced like backing vocals, under the lead. */
    std::set<juce::String> harmonyIds (const juce::var& heard)
    {
        std::set<juce::String> out;
        std::vector<juce::var> mains;
        for (auto& t : *heard.getArray())
            if (t["role"].toString() == "Lead Vocal" && ! isDouble (t["name"].toString())) mains.push_back (t);
        auto count = [this] (const juce::var& t) { int c = 0; for (auto a : activityOf (t)) c += a ? 1 : 0; return c; };
        std::stable_sort (mains.begin(), mains.end(), [&] (const juce::var& a, const juce::var& b) { return count (a) > count (b); });
        std::vector<bool> leadLines;
        for (auto& m : mains)
        {
            const auto& act = activityOf (m);
            int mine = 0, both = 0;
            for (size_t k = 0; k < act.size(); ++k) if (act[k]) { ++mine; if (k < leadLines.size() && leadLines[k]) ++both; }
            if (mine > 0 && both > 0.3 * mine) { out.insert (m["id"].toString()); continue; }
            if (leadLines.size() < act.size()) leadLines.resize (act.size(), false);
            for (size_t k = 0; k < act.size(); ++k) if (act[k]) leadLines[k] = true;
        }
        std::set<juce::String> harmonyBases;
        for (auto& m : mains) if (out.count (m["id"].toString())) harmonyBases.insert (doubleBase (m["name"].toString()));
        for (auto& t : *heard.getArray())
            if (t["role"].toString() == "Lead Vocal" && isDouble (t["name"].toString()) && harmonyBases.count (doubleBase (t["name"].toString())))
                out.insert (t["id"].toString());
        return out;
    }

    void plan (int n)
    {
        say ("Pass " + juce::String (n) + ": comparing with the reference");
        auto s = control.run ("session", {});
        auto heard = heardTracks (s);
        {   // harmonies called "lead" are balanced as the backing vocals they are
            const auto harm = harmonyIds (heard);
            if (! harm.empty())
            {
                juce::Array<juce::var> list;
                for (auto& t : *heard.getArray())
                {
                    if (! harm.count (t["id"].toString())) { list.add (t); continue; }
                    auto c = t.clone();
                    c.getDynamicObject()->setProperty ("role", "Backing Vocal");
                    c.getDynamicObject()->setProperty ("harmony", true);
                    list.add (c);
                }
                heard = list;
                if (n == 1) summary.add ("Heard " + juce::String ((int) harm.size()) + " of the \"lead\" vocals as harmonies (they sing under a lead line): balanced like backing vocals.");
            }
        }
        juce::Array<juce::var> steps;
        juce::StringArray found;

        // 1. balance: each kind of track where it sits in a rock mix
        double balanceErr = 0; int moved = 0;
        {
            struct B { juce::var t; double L, T; };
            std::vector<B> active;
            juce::StringArray unheard;
            for (auto& t : *heard.getArray())
            {
                auto it = trackM.find (t["id"].toString());
                if (it == trackM.end() || ! it->second.ok || it->second.lufs < -60) { unheard.add (t["name"].toString()); continue; }
                active.push_back ({ t, it->second.activeLufs > -99 ? it->second.activeLufs : it->second.lufs, 0 });   // as loud as it is while it plays
            }
            if (n == 1 && ! unheard.isEmpty())
                summary.add ("Too quiet to measure where they were listened to, so their faders stay where they are: " + unheard.joinIntoString (", ") + ".");
            std::vector<double> offs;
            // tracks of one kind share its place only while they play together: a verse vocal and a chorus vocal
            // each sit where one lead vocal does; a vocal and its doubles share it
            std::map<juce::String, double> together;
            for (auto& b : active)
            {
                double c = 1.0;
                const auto& mine = activityOf (b.t);
                int playing = 0; for (auto a : mine) playing += a ? 1 : 0;
                const bool bDouble = b.t["role"].toString() == "Lead Vocal" && isDouble (b.t["name"].toString());
                for (auto& o : active)
                {
                    if (&o == &b || o.t["role"].toString() != b.t["role"].toString()) continue;
                    if (bDouble != (o.t["role"].toString() == "Lead Vocal" && isDouble (o.t["name"].toString()))) continue;   // a lead's doubles don't take its place
                    const auto& theirs = activityOf (o.t);
                    int both = 0;
                    for (size_t k = 0; k < juce::jmin (mine.size(), theirs.size()); ++k) both += mine[k] && theirs[k] ? 1 : 0;
                    c += playing > 0 ? (double) both / playing : 1.0;
                }
                together[b.t["id"].toString()] = c;
            }
            for (auto& b : active)
            {
                b.T = balanceTarget (balanceRole (b.t)) + styleLevel (session.sound(), balanceRole (b.t)) - 10.0 * std::log10 (juce::jmax (1.0, together[b.t["id"].toString()]));
                if (b.t["role"].toString() == "Lead Vocal" || b.t["role"].toString() == "Backing Vocal")
                    b.T += vocalShift();   // where the vocals sit: the whole vocal group moves together
                if (b.t["role"].toString() == "Lead Vocal" && isDouble (b.t["name"].toString())) b.T -= leadDoubleUnder;   // a double sits under its lead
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
                // the kit against itself: hats, cymbals and toms never end up near the snare, whatever the other moves
                // (or the user's level changes elsewhere) did to the anchor
                {
                    std::map<juce::String, double> after, afterTop;   // id -> its loudness while it plays (and its loudest moment), once the moves are made
                    for (auto& b : active)
                    {
                        const auto& tm = trackM[b.t["id"].toString()];
                        after[b.t["id"].toString()] = b.L;
                        afterTop[b.t["id"].toString()] = tm.topLufs > -99 ? tm.topLufs : b.L;
                    }
                    for (auto& [t, m0] : moves) { after[t["id"].toString()] += m0 + shift; afterTop[t["id"].toString()] += m0 + shift; }
                    double snare = -1000, snareTop = -1000;
                    for (auto& b : active) if (balanceRole (b.t) == "Snare")
                    {
                        snare = juce::jmax (snare, after[b.t["id"].toString()]);
                        snareTop = juce::jmax (snareTop, afterTop[b.t["id"].toString()]);
                    }
                    if (snare > -999)
                        for (auto& b : active)
                        {
                            const auto r = balanceRole (b.t);
                            const double gap = r == "Hi-Hat" ? 10.0 : r == "Cymbals" ? 8.0 : r == "Toms" ? 3.0 : -1.0;
                            const auto id = b.t["id"].toString();
                            if (gap < 0 || faderLocked (id)) continue;
                            // while it plays, and at its loudest (a tom fill or a crash on its own is judged by its hits, not by the silence around them)
                            const double topGap = r == "Hi-Hat" ? 8.0 : r == "Cymbals" ? 5.0 : 2.0;
                            const double over = juce::jmax (after[id] - (snare - gap), afterTop[id] - (snareTop - topGap));
                            if (over <= 0.5) continue;
                            bool found2 = false;
                            for (auto& mv : moves) if (mv.first["id"].toString() == id) { mv.second -= over; found2 = true; }
                            if (! found2) moves.push_back ({ b.t, -over - shift });
                        }
                    // the vocals, like the kit: the lead vocal on top; its doubles, the backing and harmony vocals tucked under it
                    double lead = -1000;
                    for (auto& b : active)
                        if (b.t["role"].toString() == "Lead Vocal" && ! isDouble (b.t["name"].toString())) lead = juce::jmax (lead, after[b.t["id"].toString()]);
                    if (lead > -999)
                    {
                        auto lower = [&] (const juce::var& t, double by)
                        {
                            const auto id = t["id"].toString();
                            after[id] -= by;
                            for (auto& mv : moves) if (mv.first["id"].toString() == id) { mv.second -= by; return; }
                            moves.push_back ({ t, -by - shift });
                        };
                        // the backing vocals together stay well under the lead, however many there are
                        double sum = 0; int count = 0;
                        for (auto& b : active)
                            if (b.t["role"].toString() == "Backing Vocal" && ! faderLocked (b.t["id"].toString())) { sum += std::pow (10.0, after[b.t["id"].toString()] / 10.0); ++count; }
                        const double together2 = count > 0 ? 10.0 * std::log10 (sum) : -1000, over2 = together2 - (lead - backingAllUnder);
                        if (count > 0 && over2 > 0.5)
                            for (auto& b : active)
                                if (b.t["role"].toString() == "Backing Vocal" && ! faderLocked (b.t["id"].toString())) lower (b.t, over2);
                        // and each one (and each lead double) under the lead on its own
                        for (auto& b : active)
                        {
                            const auto id = b.t["id"].toString();
                            if (faderLocked (id)) continue;
                            const bool backing = b.t["role"].toString() == "Backing Vocal";
                            const bool dbl = b.t["role"].toString() == "Lead Vocal" && isDouble (b.t["name"].toString());
                            if (! backing && ! dbl) continue;
                            const double over = after[id] - (lead - (dbl ? leadDoubleUnder : backingEachUnder));
                            if (over > 0.5) lower (b.t, over);
                        }
                        // FX tucked in: risers, hits and noises sit well under the lead vocal while they play, and even their
                        // loudest moment stays under it (an effect that only plays now and then is judged by its hits)
                        for (auto& b : active)
                        {
                            const auto id = b.t["id"].toString();
                            if (b.t["role"].toString() != "FX" || faderLocked (id)) continue;
                            const double over = juce::jmax (after[id] - (lead - fxUnderLead), afterTop[id] - (lead - fxTopUnderLead));
                            if (over > 0.5) lower (b.t, over);
                        }
                    }
                }
                for (auto& [t, m0] : moves)
                {
                    const double m = std::round ((m0 + shift) * 10.0) / 10.0;
                    if (std::abs (m) < 0.1) continue;
                    ++moved;
                    steps.add (obj ({ { "command", "set-track" }, { "track", t["id"] }, { "change_db", m },
                                      { "reason", t["name"].toString() + " sat " + juce::String (std::abs (m0), 1) + " dB " + (m0 > 0 ? "below" : "above")
                                                  + " where a " + balanceRole (t).toLowerCase() + " belongs against the rest of the mix (while it plays, loudest 30 seconds); the fader moves "
                                                  + (m > 0 ? "+" : "") + juce::String (m, 1) + " dB" } }));
                }
                if (moved > 0) found.add ("balanced " + juce::String (moved) + " fader" + (moved == 1 ? "" : "s"));
            }
        }

        // 2. tone: each band that's off moves on the tracks that carry most of it. A boost stops at +6 dB on any one
        //    track (a cut at -9): when the biggest carriers have no room left, the next ones take it, so the mix gets
        //    there without one track turned harsh (from "Skin to Skin": 3 kHz at +9 dB on a guitar and the lead vocal,
        //    and every pass after that "boosting" them again to the same 9 dB).
        static constexpr double toneBoostMax = 6.0, toneCutMax = -9.0;
        // a lead vocal keeps its body: its low mids are cut 4 dB at most (more makes a voice thin)
        auto cutFloor = [&] (const juce::var& t, int band)
        { return weighBySongPart && band == 2 && t["role"].toString() == "Lead Vocal" ? -4.0 : toneCutMax; };
        // what a track's tone EQ already has in this band: kept only if the band sits at this frequency
        // (a cut made at 300 Hz isn't carried to 1 kHz); samePlace says whether it does
        auto toneNow = [this] (const juce::var& t, int band, bool* samePlace = nullptr)
        {
            const auto key = juce::Identifier (bandEq (band).first);
            const auto placement = bandEq (band).second;
            auto eq = fxOf (t, "eq");
            if (samePlace != nullptr) *samePlace = eq.isObject();
            if (! eq.isObject()) return 0.0;
            double current = (double) eq["settings"].getProperty (key, 0.0);
            if (auto* pl = placement.getDynamicObject())
                for (auto& nv : pl->getProperties())
                    if (nv.name.toString().endsWith ("_hz") && std::abs ((double) eq["settings"].getProperty (nv.name, 0.0) - (double) nv.value) > 0.02 * (double) nv.value)
                    {
                        if (samePlace != nullptr) *samePlace = false;
                        return 0.0;
                    }
            return current;
        };
        // a boost is only heard if the effects after the EQ don't take it straight back out: the vocal carve (Dynamic EQ),
        // the Resonance Suppressor and the De-esser all cut in the upper mids and presence. When a band needs boosting,
        // those cuts in it are eased first on the tracks that carry it (Dec 2026, "Error 404": the guitars' +6 dB at
        // 3 kHz met a 4 dB carve at 2.5 kHz that ran nearly all the time, and the upper mids stayed 3 to 6 dB short).
        std::map<juce::String, std::map<juce::String, std::pair<juce::var, juce::String>>> eases;   // track -> effect id -> (settings, why)
        auto easeCuts = [&] (const juce::var& t, int band, double room, bool boosted = true)   // how much it could ease (dB); adds the steps
        {
            const double lo = Measure::bandLo[band] / 1.25, hi = Measure::bandHi[band] * 1.25;
            const auto id = t["id"].toString(), name = t["name"].toString();
            const juce::String words = Measure::bandWords[band];
            double eased = 0;
            auto ease = [&] (const juce::var& fx, const char* key, double floor, double step, const juce::String& what)
            {
                if (! fx.isObject() || fxLocked (id, fx) || ! (bool) fx.getProperty ("on", true)) return;
                auto& slot = eases[id][fx["id"].toString()];
                if (! slot.first.isObject()) slot.first = obj ({});
                const double now = slot.first.hasProperty (key) ? (double) slot.first[key] : (double) fx["settings"].getProperty (key, 0.0);
                if (now <= floor + 0.05) return;
                const double to = std::round (juce::jmax (floor, now - juce::jmin (step, room)) * 10.0) / 10.0;
                slot.first.getDynamicObject()->setProperty (key, to);
                slot.second = name + "'s " + what + " eased from " + juce::String (now, 1) + " to " + juce::String (to, 1) + " dB: it was cutting the "
                              + words + (boosted ? " the tone pass is boosting (the mix is short of them against the reference)" : ", which the mix is short of against the reference");
                eased = juce::jmax (eased, now - to);
            };
            const auto dyn = fxOf (t, "dynamic-eq");
            for (auto* b : { "1", "2" })
            {
                const double hz = (double) dyn["settings"].getProperty (juce::String ("band") + b + "_hz", 0.0);
                if (dyn.isObject() && hz >= lo && hz <= hi)
                    ease (dyn, (juce::String ("band") + b + "_db").toRawUTF8(), boosted ? 1.0 : 2.0, 2.0, "vocal carve");   // (one that isn't boosted keeps more room for the vocal)
            }
            const auto res = fxOf (t, "resonance");
            if (res.isObject() && (double) res["settings"].getProperty ("low_hz", 200.0) < hi && (double) res["settings"].getProperty ("high_hz", 12000.0) > lo)
                ease (res, "depth_db", 2.0, 1.0, "Resonance Suppressor");
            // the kick ducking on the bass takes the low end out at every kick: short of sub or bass, it eases as well
            const auto duck = fxOf (t, "ducker");
            if (tidyChains && duck.isObject() && band <= 1 && (double) duck["settings"].getProperty ("crossover_hz", 150.0) > Measure::bandLo[band])
                ease (duck, "depth_db", 3.0, 1.0, "kick ducking");
            const auto de = fxOf (t, "de-esser");
            if (boosted && de.isObject() && (double) de["settings"].getProperty ("freq_hz", 5500.0) < hi && band >= 5)
                ease (de, "amount_db", 3.0, 1.5, "De-esser");
            return eased;
        };
        double toneErr = 0;
        std::map<juce::String, std::map<juce::String, std::tuple<double, int, juce::String>>> eqMoves;   // track -> gain key -> (move, band, why)
        juce::String worst; double worstD = 0;
        for (int band = 0; band < Measure::numBands; ++band)
        {
            const double d = mixM.share[band] - refM.share[band];
            auto& gaps = toneGap[band];
            gaps.push_back (std::abs (d));
            // a band a little over, next to one that's short: cut it first (the short one's share rises with it, the
            // way an engineer clears the mud before reaching for brightness)
            bool shortNext = false;
            for (int nb : { band - 1, band + 1 })
                if (nb >= 0 && nb < Measure::numBands && mixM.share[nb] - refM.share[nb] <= -2.0) shortNext = true;
            if (std::abs (d) < (d > 0 && shortNext ? 1.0 : 1.5)) continue;
            // moved on each of the last passes and no closer (within 1 dB of where it was two passes ago): moving it
            // again only spreads cuts or boosts onto more tracks. Leave it, and say the reference probably doesn't fit.
            const size_t n = gaps.size();
            // before giving up on a band that needs boosting: is there still a way to reach it (a carrier with EQ room, or
            // a cut after its EQ that can be eased)? Then it isn't the reference's fault yet: keep going (at most 8 passes)
            bool stillAWay = false;
            if (d < 0 && n < 8)
                for (auto& t : *heard.getArray())
                {
                    auto it = trackM.find (t["id"].toString());
                    if (it == trackM.end() || ! it->second.ok || it->second.level[band] < -120 || fxLocked (t["id"].toString(), fxOf (t, "eq"))) continue;
                    if (balanceRole (t) == "Hi-Hat" || balanceRole (t) == "Cymbals") continue;
                    const double share = std::pow (10.0, (songLevel (t, it->second.level[band]) - mixM.level[band]) / 10.0);
                    if (share < 0.02) continue;
                    const auto dyn = fxOf (t, "dynamic-eq"), res = fxOf (t, "resonance");
                    const double lo = Measure::bandLo[band] / 1.25, hi = Measure::bandHi[band] * 1.25;
                    const bool carve = dyn.isObject() && (((double) dyn["settings"].getProperty ("band1_hz", 0.0) >= lo && (double) dyn["settings"].getProperty ("band1_hz", 0.0) <= hi
                                                           && (double) dyn["settings"].getProperty ("band1_db", 0.0) > 1.05)
                                                          || ((double) dyn["settings"].getProperty ("band2_hz", 0.0) >= lo && (double) dyn["settings"].getProperty ("band2_hz", 0.0) <= hi
                                                              && (double) dyn["settings"].getProperty ("band2_db", 0.0) > 1.05));
                    const bool resCut = res.isObject() && (double) res["settings"].getProperty ("depth_db", 0.0) > 2.05
                                        && (double) res["settings"].getProperty ("low_hz", 200.0) < hi && (double) res["settings"].getProperty ("high_hz", 12000.0) > lo;
                    if (toneNow (t, band) < toneBoostMax - 0.05 || carve || resCut) { stillAWay = true; break; }
                }
            if (stuckBands.count (band) > 0
                || (! stillAWay && n >= 3 && gaps[n - 2] >= 1.5 && gaps[n - 3] >= 1.5 && std::abs (d) >= 3.0
                    && gaps[n - 3] - gaps[n - 1] < juce::jmax (1.0, 0.15 * gaps[n - 3])))   // under 15 % of the gap closed in two passes
            {
                if (stuckBands.insert (band).second)
                {
                    const auto words = juce::String (Measure::bandWords[band]);
                    const auto line = words.substring (0, 1).toUpperCase() + words.substring (1) + ": still " + juce::String (std::abs (d), 1)
                                    + " dB " + (d > 0 ? "over" : "under") + " the reference after " + juce::String ((int) n) + " passes of "
                                    + (d > 0 ? "cuts" : "boosts") + ". Crucible stopped moving it: the reference probably doesn't fit this song.";
                    // only a gap as big as the ones the reference check flags says anything about the reference; a few
                    // dB is just as close as this mix gets
                    const bool misfit = std::abs (d) >= RefFit::bandGapDb;
                    found.add (words + " left " + juce::String (std::abs (d), 1) + " dB " + (d > 0 ? "over" : "under")
                               + " the reference (not getting closer" + (misfit ? ": the reference may not fit)" : ")"));
                    if (misfit && session.sound() == 0) RefFit::noteStuck (session.edit().state, session.activeReference().getFileNameWithoutExtension(), line);
                    if (session.onChangesChanged) session.onChangesChanged();
                }
                continue;
            }
            toneErr += std::abs (d) - 1.5;
            if (std::abs (d) > std::abs (worstD)) { worstD = d; worst = Measure::bandWords[band]; }
            std::vector<std::pair<double, juce::var>> powers;
            for (auto& t : *heard.getArray())
            {
                auto it = trackM.find (t["id"].toString());
                if (it == trackM.end() || ! it->second.ok || it->second.level[band] < -120) continue;
                if (fxLocked (t["id"].toString(), fxOf (t, "eq")) || removedByUser (t["id"].toString(), "eq")) continue;
                if (d < 0 && (balanceRole (t) == "Hi-Hat" || balanceRole (t) == "Cymbals")) continue;   // brightness never comes from turning up the hats
                powers.push_back ({ std::pow (10.0, songLevel (t, it->second.level[band]) / 10.0), t });
            }
            if (powers.empty()) continue;
            std::sort (powers.begin(), powers.end(), [] (auto& a, auto& b) { return a.first > b.first; });
            double total = 0; for (auto& p : powers) total += p.first;
            double covered = 0;
            double move = juce::jlimit (-6.0, 6.0, -d * 0.7);
            if (move > 0 && tidyChains)
            {   // short of a band: first let through what the instruments' own cuts take out of it, on every track that
                // carries it, not only the one about to be boosted ("Im Alright", Dec 2026: the electric guitar boosted 3 dB
                // at 3 kHz while both acoustics' Resonance Suppressors took 2.5 dB out there). The boost shrinks by about
                // what that gives back; the next pass measures what's left.
                double back = 0;
                for (auto& [pw, t] : powers)
                    if (pw >= 0.05 * total && ! t["role"].toString().contains ("Vocal")) back += 0.5 * easeCuts (t, band, move, false) * pw / total;
                move = juce::jmax (0.0, move - back);
                if (move < 0.3) continue;
            }
            int picked = 0, full = 0;
            for (size_t k = 0; k < powers.size() && picked < (full > 0 ? 4 : 2); ++k)
            {
                auto& t = powers[k].second;
                const auto key = juce::String (bandEq (band).first);
                // a track that hardly carries the band (under 5 % of it, like a vocal's 60 Hz) isn't moved for it:
                // cutting or boosting there changes nothing you'd hear in that band. When the main carriers have no
                // room left, the smaller ones (down to 2 %) share the boost
                if (powers[k].first < (full > 0 && move > 0 ? 0.02 : 0.05) * total) break;
                if (move > 0) easeCuts (t, band, move);   // the cuts after the EQ in this band first
                // a track already at the limit in this direction has no room: the next carrier takes it
                const double now = toneNow (t, band);
                if (move > 0 ? now >= toneBoostMax - 0.05 : now <= cutFloor (t, band) + 0.05)
                {
                    ++full;
                    covered += powers[k].first;   // it still carries its share; it just can't move
                    if (move > 0 && now > toneBoostMax + 0.05)   // past the limit from before: back to it, the next tracks take the rest
                        eqMoves[t["id"].toString()][key] = { toneBoostMax - now, band,
                            "A boost stops at +6 dB on one track: " + t["name"].toString() + "'s " + Measure::bandWords[band]
                            + " comes back from " + juce::String (now, 1) + " dB to it, and the next tracks that carry the " + Measure::bandWords[band] + " take the rest" };
                    if (move < 0 && now < cutFloor (t, band) - 0.05)   // a lead vocal cut further before: back to its limit
                        eqMoves[t["id"].toString()][key] = { cutFloor (t, band) - now, band,
                            "A lead vocal keeps its body: " + t["name"].toString() + "'s " + Measure::bandWords[band] + " come back from "
                            + juce::String (now, 1) + " to " + juce::String (cutFloor (t, band), 1) + " dB, and the other tracks that carry them are cut instead" };
                    continue;
                }
                ++picked;
                const juce::String why = "The mix has " + juce::String (std::abs (d), 1) + " dB " + (d > 0 ? "more " : "less ") + Measure::bandWords[band]
                                         + " than the reference (" + Measure::bandHints[band] + "); " + t["name"].toString() + " carries most of it, so "
                                         + (move < 0 ? "cut " : "boost ") + juce::String (std::abs (move), 1) + " dB there";
                auto& slots = eqMoves[t["id"].toString()];
                if (slots.count (key) == 0 || std::abs (move) > std::abs (std::get<0> (slots[key]))) slots[key] = { move, band, why };
                covered += powers[k].first;
                if (covered >= 0.6 * total && picked > 0 && full == 0) break;
            }
            if (picked == 0)
                found.add (juce::String (Measure::bandWords[band]) + ": no track has room left to " + (move > 0 ? "boost (+6 dB at most on one track)" : "cut")
                           + "; MASTER's tone stages take the rest");
        }
        // humps: a third of an octave that sticks out over the reference by 2.5 dB or more (and more than its band does)
        // is cut there, on the tracks that carry it, with the EQ's spare bell (mid 4, about two thirds of an octave wide)
        {
            int at = -1; double most = 0;
            for (int i = 0; i < Measure::numThirds; ++i)
            {
                const double fc = Measure::thirdHz (i);
                if (fc < 150.0 || fc > 6000.0) continue;
                int band = 0; while (band < Measure::numBands - 1 && fc >= Measure::bandHi[band]) ++band;
                const double d3 = mixM.thirdShare[i] - refM.thirdShare[i], dBand = mixM.share[band] - refM.share[band];
                if (d3 >= 2.5 && d3 > dBand + 1.0 && d3 > most) { most = d3; at = i; }
            }
            if (at >= 0)
            {
                const double fc = Measure::thirdHz (at);
                std::vector<std::pair<double, juce::var>> carriers;
                double total = 0;
                for (auto& t : *heard.getArray())
                {
                    auto it = trackM.find (t["id"].toString());
                    if (it == trackM.end() || ! it->second.ok || fxLocked (t["id"].toString(), fxOf (t, "eq")) || removedByUser (t["id"].toString(), "eq")) continue;
                    const double pw = std::pow (10.0, songLevel (t, it->second.thirdLevel[at]) / 10.0);
                    total += pw;
                    // never on a lead vocal: where it sits is the user's choice (Vocal Placement), and a cut this
                    // narrow on it pulled a chorus line 3 dB under the verse's in the harmonies check
                    if (t["role"].toString() == "Lead Vocal") continue;
                    carriers.push_back ({ pw, t });
                }
                std::sort (carriers.begin(), carriers.end(), [] (auto& a, auto& b) { return a.first > b.first; });
                int cut = 0;
                for (auto& [pw, t] : carriers)
                {
                    if (cut >= 3 || pw < 0.12 * total) break;
                    const auto eq = fxOf (t, "eq");
                    const double hz = eq.isObject() ? (double) eq["settings"].getProperty ("mid4_hz", 0.0) : 0.0,
                                 now = eq.isObject() ? (double) eq["settings"].getProperty ("mid4_db", 0.0) : 0.0;
                    const bool free = std::abs (now) < 0.05;
                    if (! free && std::abs (std::log2 (juce::jmax (1.0, hz) / fc)) >= 0.2) continue;   // its spare bell is cutting somewhere else
                    const double from = free ? 0.0 : now;
                    const double to = std::round (juce::jmax (-6.0, from - juce::jmin (4.0, most * 0.7)) * 10.0) / 10.0;
                    if (std::abs (to - from) < 0.05) continue;
                    const auto why = "The mix has a hump around " + juce::String (juce::roundToInt (fc)) + " Hz, " + juce::String (most, 1)
                                     + " dB over the reference (more than the band around it); " + t["name"].toString() + " carries it, so cut "
                                     + juce::String (from - to, 1) + " dB there (to " + juce::String (to, 1) + " dB)";
                    auto settings = obj ({ { "mid4_hz", std::round (free ? fc : hz) }, { "mid4_q", 2.0 }, { "mid4_db", to } });
                    if (eq.isObject())
                        steps.add (obj ({ { "command", "set-effect" }, { "track", t["id"] }, { "effect", eq["id"] }, { "settings", settings }, { "reason", why } }));
                    else
                        steps.add (obj ({ { "command", "add-effect" }, { "track", t["id"] }, { "type", "eq" }, { "position", 1 + (t["trim_db"].isVoid() ? 0 : 1) },
                                          { "settings", settings }, { "reason", why } }));
                    ++cut;
                }
                if (cut > 0) found.add ("cut a " + juce::String (most, 1) + " dB hump at " + juce::String (juce::roundToInt (fc)) + " Hz on " + juce::String (cut) + " track" + (cut == 1 ? "" : "s"));
                toneErr += most - 2.5;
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
                const auto placement = bandEq (std::get<1> (mv)).second;
                bool samePlace = false;
                const double current = toneNow (t, std::get<1> (mv), &samePlace);
                // a boost stops at +6 dB (one already past it, from before, comes back to it), a cut at -9
                const double target = std::round (juce::jlimit (cutFloor (t, std::get<1> (mv)), toneBoostMax, current + std::get<0> (mv)) * 10.0) / 10.0;
                if (samePlace && std::abs (target - current) < 0.05) continue;   // nothing would change: no step
                settings->setProperty (key, target);
                if (auto* pl = placement.getDynamicObject())
                    for (auto& nv : pl->getProperties()) settings->setProperty (nv.name, nv.value);
                whys.add (std::get<2> (mv).replace (" dB there", " dB there (to " + juce::String (target, 1) + " dB)")
                          + (current > toneBoostMax + 0.05 && target < current && ! std::get<2> (mv).contains ("stops at +6") ? "; a boost stops at +6 dB on one track" : ""));
            }
            if (whys.isEmpty()) { delete settings; continue; }
            if (eq.isObject())
                steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", eq["id"] }, { "settings", juce::var (settings) },
                                  { "reason", whys.joinIntoString (". ") } }));
            else
                steps.add (obj ({ { "command", "add-effect" }, { "track", id }, { "type", "eq" }, { "position", 1 + (t["trim_db"].isVoid() ? 0 : 1) },
                                  { "settings", juce::var (settings) }, { "reason", whys.joinIntoString (". ") } }));
        }
        int easedCount = 0;
        for (auto& [id, fxs] : eases)
            for (auto& [fxId, sw] : fxs)
                if (sw.first.isObject() && sw.first.getDynamicObject()->getProperties().size() > 0)
                {
                    steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", fxId }, { "settings", sw.first }, { "reason", sw.second } }));
                    ++easedCount;
                }
        if (easedCount > 0) found.add ("eased " + juce::String (easedCount) + " cut" + (easedCount == 1 ? "" : "s") + " after the EQs in bands the mix is short of");
        if (worst.isNotEmpty()) found.add ("tone: " + worst + " " + (worstD > 0 ? "+" : "") + juce::String (worstD, 1) + " dB vs the reference");

        // 3. dynamics, in two parts. The compressors (on the tracks, and the mix glue on the master) even out how much
        //    the loudness moves (the loudness range) until it's close to the reference's. They can't bring the peaks
        //    in (their attack lets hits through), so the clippers do: on the drums, and lightly on the whole mix, until
        //    the mix's peak-to-loudness is within about 3 dB of the reference's. Mastering then has little left to do.
        double dynErr = 0;
        {
            double push = (double) session.edit().state.getProperty (pushId, 0.0);
            double clipPush = (double) session.edit().state.getProperty (clipPushId, 0.0);
            const double dL = mixM.lra - (refM.lra + 1.0);
            if (std::abs (dL) >= 1.0)
            {
                dynErr += std::abs (dL) - 1.0;
                push = juce::jlimit (-6.0, 16.0, push + 0.8 * dL);
                session.edit().state.setProperty (pushId, push, nullptr);
                found.add ("loudness range " + juce::String (mixM.lra, 1) + " LU (the reference " + juce::String (refM.lra, 1) + ")");
            }
            const double dP = mixM.plr - planPlr();
            if (std::abs (dP) >= 1.0)
            {
                dynErr += std::abs (dP) - 1.0;
                clipPush = juce::jlimit (0.0, 12.0, clipPush + 0.8 * dP);
                session.edit().state.setProperty (clipPushId, clipPush, nullptr);
                found.add ("peaks " + juce::String (std::abs (dP), 1) + " dB " + (dP > 0 ? "too high" : "too low") + " for their loudness");
            }
            for (auto& t : *heard.getArray())
            {
                const auto role = t["role"].toString(), id = t["id"].toString();
                if (dynamicRole (role))
                {
                    auto comp = fxOf (t, "compressor");
                    if (comp.isObject() && ! fxLocked (id, comp))
                    {
                        const auto [anchor, base] = compAnchor (role);
                        const double thr = std::round ((push >= 0 ? anchor - juce::jmin (8.0, push / 2) : anchor + juce::jmin (4.0, -push / 2)) * 10.0) / 10.0;
                        // FET at 20:1 is "all buttons in" (the room mic): its ratio stays, only the threshold moves
                        const bool allIn = (int) comp["settings"]["mode"] == comp::fet && (double) comp["settings"]["ratio"] >= 19.5;
                        const double ratio = allIn ? (double) comp["settings"]["ratio"]
                                                   : std::round ((push >= 0 ? juce::jmin (8.0, base + juce::jmin (4.0, push / 3)) : juce::jmax (1.5, base - juce::jmin (2.0, -push / 3))) * 10.0) / 10.0;
                        if (std::abs ((double) comp["settings"]["threshold_db"] - thr) >= 0.5 || std::abs ((double) comp["settings"]["ratio"] - ratio) >= 0.25)
                            steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", comp["id"] },
                                              { "settings", obj ({ { "threshold_db", thr }, { "ratio", ratio } }) },
                                              { "reason", t["name"].toString() + " reaches its compressor at about -18 dBFS (gain staged); " + juce::String (thr, 1) + " dB at "
                                                          + juce::String (ratio, 1) + ":1 " + (push >= 0 ? "evens out how much it moves" : "gives back its movement")
                                                          + ", so the mix's loudness moves about as much as the reference's" } }));
                    }
                }
                // clippers: a ceiling set under the track's own peaks (where they are after its trim), so they really shave
                // that much off, whatever level the stem came in at. Drums always; any other spiky track (booms, hits,
                // synth stabs) once it's far more peaky than the reference allows. Not the vocals.
                auto clip = fxOf (t, "clipper");
                // on a track whose clipper isn't the end of its starting chain (overheads, percussion, effects, synths), it
                // goes right after the EQ: ahead of it, it spent itself on low rumble the EQ then cut, and the peaks came
                // back ("Im Alright", Dec 2026: 6 dB shaved off the overheads, 5 of it back after the EQ)
                const auto eqNow = fxOf (t, "eq");
                const bool afterEq = tidyChains && eqNow.isObject() && ! juce::StringArray { "Kick", "Snare", "Toms" }.contains (balanceRole (t));
                const double peakIn = peakAfterTrimDb (t) + (afterEq && (clip.isObject() || ! sustainedRole (role)) ? eqPeakChangeDb (t) : 0.0);
                if (afterEq && clip.isObject() && ! fxLocked (id, clip) && ! fxLocked (id, eqNow) && (int) clip["number"] < (int) eqNow["number"])
                    steps.add (obj ({ { "command", "move-effect" }, { "track", id }, { "effect", clip["id"] }, { "position", eqNow["number"] },
                                      { "reason", t["name"].toString() + "'s clipper goes after its EQ, so it shaves the peaks that are left once the EQ has cut the rumble" } }));
                double shave = 0;
                juce::String what;
                // sustained parts (guitars, bass, keys, vocals) are never clipped: on a dense sound it's heard as distortion
                const bool sustained = sustainedRole (role);
                auto tm = trackM.find (id);
                if (clip.isObject() && (bool) clip.getProperty ("on", true))
                {
                    if (Session::isDrumRole (role))
                    {
                        shave = juce::jlimit (0.0, 12.0, 2.0 + 0.7 * clipPush);   // drum hits take hard clipping without it being heard
                        what = "the drums stop setting the mix's peaks";
                    }
                    else if (sustained)
                    {
                        shave = -3.0;   // a clipper an earlier MIX put here: its ceiling goes above the peaks, so it does nothing
                        what = "a sustained part isn't clipped (it would be heard as distortion; its limiter holds the peaks instead)";
                    }
                    else if (tm != trackM.end() && tm->second.ok)
                    {
                        shave = juce::jlimit (0.0, 6.0, 0.5 * (tm->second.plr - (planPlr() + 4.0)) + 0.5 * juce::jmax (0.0, clipPush - 3.0));
                        what = "its spikes don't set the mix's peaks";
                    }
                }
                const bool spiky = tm != trackM.end() && tm->second.ok && ! sustained
                                   && tm->second.plr > planPlr() + 6.0;
                if (spiky && ! clip.isObject() && ! removedByUser (id, "clipper"))
                {
                    shave = juce::jlimit (1.0, 6.0, 0.5 * (tm->second.plr - (planPlr() + 4.0)) + 0.5 * juce::jmax (0.0, clipPush - 3.0));
                    if (peakIn > -60.0)
                        steps.add (obj ({ { "command", "add-effect" }, { "track", id }, { "type", "clipper" }, { "position", afterEq ? (int) eqNow["number"] + 1 : fxOf (t, "trim").isObject() ? (int) fxOf (t, "trim")["number"] + 1 : 1 },
                                          { "settings", obj ({ { "drive_db", 0.0 }, { "ceiling_db", std::round ((peakIn - shave) * 10.0) / 10.0 }, { "shape", 1 } }) },
                                          { "reason", t["name"].toString() + " peaks " + juce::String (tm->second.plr, 1) + " dB over its loudness (the reference's mix: about "
                                                      + juce::String (planPlr(), 0) + "); a clipper right after its " + (afterEq ? "EQ" : "trim") + " shaves " + juce::String (shave, 1)
                                                      + " dB off those spikes, so they don't set the mix's peaks" } }));
                }
                else if (clip.isObject() && ! fxLocked (id, clip) && (shave > 0 || ! what.isEmpty()) && peakIn > -60.0)
                {
                    const double ceil = std::round (juce::jlimit (-36.0, 0.0, peakIn - shave) * 10.0) / 10.0;
                    const juce::String said = shave < 0 ? juce::String ("above") : juce::String (shave, 1) + " dB under";
                    if (std::abs ((double) clip["settings"]["ceiling_db"] - ceil) >= 0.3 || std::abs ((double) clip["settings"]["drive_db"]) > 0.05)
                        steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", clip["id"] },
                                          { "settings", obj ({ { "drive_db", 0.0 }, { "ceiling_db", ceil } }) },
                                          { "reason", t["name"].toString() + "'s clipper: its ceiling " + said + " its loudest hit ("
                                                      + juce::String (peakIn, 1) + " dBFS after its " + (afterEq ? "EQ" : "trim") + "), shaving the very tops (too short to hear), so " + what } }));
                }
                // sustained parts: a look-ahead limiter right after the trim turns the loudest moments down smoothly
                // (no clipping, so a dense guitar or a held vocal stays clean), so they don't set the mix's peaks
                if (sustained && dynamicRole (role) && tm != trackM.end() && tm->second.ok && peakIn > -60.0)
                {
                    const double hold = std::round (juce::jlimit (0.0, 6.0, 0.5 * juce::jmax (0.0, tm->second.plr - (planPlr() + 4.0))
                                                                             + 0.4 * juce::jmax (0.0, clipPush - 2.0)) * 10.0) / 10.0;
                    auto lim = fxOf (t, "limiter");
                    const double in = std::round (juce::jlimit (0.0, 30.0, -1.0 - (peakIn - hold)) * 10.0) / 10.0;   // the held peak reaches -1
                    auto settings = obj ({ { "gain_db", in }, { "ceiling_db", -1.0 }, { "release_ms", 80 }, { "output_db", -in } });
                    const juce::String why = t["name"].toString() + "'s peak limiter: holds its loudest moments " + juce::String (hold, 1)
                                             + " dB down, smoothly (it looks ahead, so nothing is clipped), so they don't set the mix's peaks";
                    if (! lim.isObject() && hold >= 1.0 && ! removedByUser (id, "limiter"))
                    {
                        int at = fxOf (t, "trim").isObject() ? (int) fxOf (t, "trim")["number"] + 1 : 1;
                        steps.add (obj ({ { "command", "add-effect" }, { "track", id }, { "type", "limiter" }, { "position", at },
                                          { "settings", settings }, { "reason", why } }));
                    }
                    else if (lim.isObject() && ! fxLocked (id, lim)
                             && std::abs ((double) lim["settings"]["gain_db"] - in) >= 0.3)
                        steps.add (obj ({ { "command", "set-effect" }, { "track", id }, { "effect", lim["id"] }, { "settings", settings }, { "reason", why } }));
                }
            }
            const double into = mixM.lufs - session.masterVolumeDb();   // the mix's loudness on the master, before its level
            if (auto* glue = mixGlue())
                if (juce::String (glue->kind()) == "dominatrix")
                {
                    if (! fxLocked ("master", obj ({ { "id", glue->itemID.toString() } })))
                    {   // Dominatrix sets its own threshold from the music: only how firmly it holds the mix
                        const double disc = std::round (juce::jlimit (0.15, 0.75, 0.3 + 0.03 * push) * 100.0) / 100.0;
                        if (std::abs (glue->stored (glue->indexOf ("discipline")) - disc) >= 0.03)
                            steps.add (obj ({ { "command", "set-effect" }, { "track", "master" }, { "effect", glue->itemID.toString() },
                                              { "settings", obj ({ { "discipline", disc } }) },
                                              { "reason", "Mix glue (Dominatrix): discipline at " + juce::String (juce::roundToInt (disc * 100)) + "%, "
                                                          + "so the whole mix's loud and quiet parts sit a little closer together" } }));
                    }
                }
                else if (! fxLocked ("master", obj ({ { "id", glue->itemID.toString() } })))
                {
                    const double thr = std::round (juce::jlimit (-40.0, -3.0, into + 8.0 - 0.5 * juce::jmax (0.0, push)) * 10.0) / 10.0;
                    const double ratio = std::round (juce::jlimit (2.0, 4.0, 2.0 + juce::jmax (0.0, push) / 6.0) * 10.0) / 10.0;
                    if (std::abs (glue->stored (glue->indexOf ("threshold_db")) - thr) >= 0.5 || std::abs (glue->stored (glue->indexOf ("ratio")) - ratio) >= 0.25)
                        steps.add (obj ({ { "command", "set-effect" }, { "track", "master" }, { "effect", glue->itemID.toString() },
                                          { "settings", obj ({ { "threshold_db", thr }, { "ratio", ratio } }) },
                                          { "reason", "Mix glue: " + juce::String (ratio, 1) + ":1 from " + juce::String (thr, 1)
                                                      + " dB, so the whole mix's loud and quiet parts sit a little closer together" } }));
                }
            // the mix clipper on the master: only once the drum clippers alone aren't enough
            const double mixDrive = std::round (juce::jlimit (0.0, 3.0, 0.3 * (clipPush - 1.5)) * 10.0) / 10.0;   // the whole mix: gently (guitars crunch)
            auto* mc = mixClipper();
            if (mixDrive > 0.2 || mc != nullptr)
                if (mc == nullptr || ! fxLocked ("master", obj ({ { "id", mc->itemID.toString() } })))
                {
                    const double ceil = std::round (juce::jlimit (-24.0, 0.0, mixM.truePeakDb - session.masterVolumeDb()) * 10.0) / 10.0;
                    auto settings = obj ({ { "drive_db", mixDrive }, { "ceiling_db", ceil }, { "shape", 1 } });
                    const juce::String why = "Mix clipper: shaves " + juce::String (mixDrive, 1) + " dB off the very tops of the whole mix's peaks "
                                             "(whatever the drum clippers didn't catch), too short to hear";
                    if (mc == nullptr)
                    {
                        int at = 0;
                        if (auto* g = mixGlue()) at = session.masterChain().indexOf (g) + 2;   // just after the glue
                        auto a = obj ({ { "command", "add-effect" }, { "track", "master" }, { "type", "clipper" }, { "settings", settings }, { "reason", why } });
                        if (at > 0) a.getDynamicObject()->setProperty ("position", at);
                        steps.add (a);
                    }
                    else if (std::abs (mc->stored (mc->indexOf ("drive_db")) - mixDrive) >= 0.3 || std::abs (mc->stored (mc->indexOf ("ceiling_db")) - ceil) >= 0.5)
                        steps.add (obj ({ { "command", "set-effect" }, { "track", "master" }, { "effect", mc->itemID.toString() }, { "settings", settings }, { "reason", why } }));
                }
            // the mix limiter, after the mix clipper: what's still too peaky comes down smoothly (it looks ahead, so a
            // dense guitar isn't clipped), only the loudest moments, and the level of the rest stays where it is
            // the peaks are held a set distance over the mix's loudness (not under its last peak, which would ratchet down
            // pass after pass): a little over the planned peak-to-loudness at first, the plan itself once the passes push
            auto* ml = mixLimiter();
            if (clipPush >= 2.5 || ml != nullptr)
                if (ml == nullptr || ! fxLocked ("master", obj ({ { "id", ml->itemID.toString() } })))
                {
                    const double over = planPlr() + juce::jmax (0.0, 4.0 - 0.6 * (clipPush - 2.5));   // from 4 dB over the plan down to the plan
                    const double cap = mixM.lufs - session.masterVolumeDb() + over;                        // on the master, before its level
                    const double in = std::round (juce::jlimit (0.0, 30.0, -1.0 - cap) * 10.0) / 10.0;
                    auto settings = obj ({ { "gain_db", in }, { "ceiling_db", -1.0 }, { "release_ms", 120 }, { "output_db", -in } });
                    const juce::String why = "Mix limiter: holds the whole mix's loudest moments to " + juce::String (over, 1)
                                             + " dB over its loudness, smoothly (it looks ahead, so nothing is clipped); the rest of the mix stays at its level";
                    if (ml == nullptr)
                    {
                        int at = 0;
                        // after the mix clipper (its drive raises the level), before any mastering
                        if (auto* c = mixClipper()) at = session.masterChain().indexOf (c) + 2;
                        else if (auto* g = mixGlue()) at = session.masterChain().indexOf (g) + (mixDrive > 0.2 ? 3 : 2);
                        auto a = obj ({ { "command", "add-effect" }, { "track", "master" }, { "type", "limiter" }, { "settings", settings }, { "reason", why } });
                        if (at > 0) a.getDynamicObject()->setProperty ("position", at);
                        steps.add (a);
                    }
                    else if (std::abs (ml->stored (ml->indexOf ("gain_db")) - in) >= 0.3)
                        steps.add (obj ({ { "command", "set-effect" }, { "track", "master" }, { "effect", ml->itemID.toString() }, { "settings", settings }, { "reason", why } }));
                }
        }

        // 4. pans, on the first pass: the drums from the drummer's seat, pairs by name, doubles found by listening
        if (n == 1) planPans (heard, steps, found);
        else if (widen) planWidth (heard, steps, found);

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
        trace ("listens saved: " + juce::String (listensSaved));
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
                juce::StringArray leftAlone;
                bool misfit = false;
                for (int k = 0; k < Measure::numBands; ++k)
                {
                    if (stuckBands.count (k) > 0) 
                    {   // how far off it ended; only a gap the reference check would flag says the reference may not fit
                        const double off = m.share[k] - refM.share[k];
                        misfit = misfit || std::abs (off) >= RefFit::bandGapDb;
                        leftAlone.add (juce::String (Measure::bandWords[k]) + " (" + juce::String (std::abs (off), 1) + " dB " + (off > 0 ? "over" : "under") + ")");
                        continue;
                    }
                    if (std::abs (m.share[k] - refM.share[k]) > std::abs (worst)) { worst = m.share[k] - refM.share[k]; band = Measure::bandWords[k]; }
                }
                if (leftAlone.isEmpty())
                    summary.add ("Done in " + juce::String (pass) + " pass" + (pass == 1 ? "" : "es") + ": the tone is within " + juce::String (std::abs (worst), 1)
                                 + " dB of the reference in every band (furthest: " + band + "), the true peak is " + juce::String (m.truePeakDb, 1)
                                 + " dBFS, ready for your changes and then MASTER.");
                else
                    summary.add ("Done in " + juce::String (pass) + " pass" + (pass == 1 ? "" : "es") + ": left alone because they weren't getting closer: "
                                 + leftAlone.joinIntoString (", ") + (misfit ? " (the reference may not fit this song: see CHANGES)" : ", as close to the reference as this mix gets")
                                 + (band.isNotEmpty() ? juce::String ("; the other bands are within ") + juce::String (std::abs (worst), 1) + " dB" : juce::String())
                                 + ". The true peak is " + juce::String (m.truePeakDb, 1) + " dBFS.");
            }
        }
        session.edit().state.setProperty (stageId, "mixed", nullptr);
        // (a REFINE only bends the old mix toward a new reference: the next MIX still starts over)
        if (runKind == "mix") session.edit().state.setProperty (Session::mixedTowardId, session.referenceKey(), nullptr);
        if (runKind == "refine" || (runKind == "mix" && lazyMode() && ! stopping))
        {   // a copy of the mix (-6 dBFS true peak, no mastering), in the exports folder, so you have it: after REFINE, and
            // after a Lazy MIX (it goes straight on to MASTER, so there's no REFINE to save one)
            const bool refined = runKind == "refine";
            saveMixCopy (refined ? " - Refined Mix" : " - Mix", refined ? "A copy of the refined mix: " : "A copy of the mix: ");
        }
        saveSnapshot();
        if (! stopping) session.edit().state.setProperty (mixMarkId, mixMark (control.run ("session", {})), nullptr);
        try { control.run ("keep", obj ({ { "change", "all" } })); } catch (const std::exception&) {}
        if ((runKind == "mix" || runKind == "refine") && ! stopping)
        {
            const auto& vp = vocalPlacements()[(size_t) vocalPlacement()];
            summary.add (juce::String ("Vocals: ") + vp.name + " (" + vp.sound + "). Change it in Mix > Vocal Placement, then REFINE.");
        }
        if (runKind == "mix" && lazyMode() && ! stopping && holdForReview && holdForReview())
        {   // API Mode: Claude reviews the mix and makes its fixes first; REFINE and MASTER follow (DawView::mixReviewDone)
            summary.add ("Lazy Mode: Claude reviews the mix first, then straight on through MASTER.");
            say ("Mixed: Claude reviews it, then on to MASTER (Lazy Mode)");
            return;
        }
        if ((runKind == "mix" || runKind == "refine") && lazyMode() && ! stopping)
        {   // Lazy Mode: no stop for the user; straight on to MASTER (after REFINE: your changes kept, as REFINE keeps them)
            const bool fromRefine = runKind == "refine";
            summary.add (fromRefine ? "Lazy Mode: straight on to MASTER, your changes kept."
                                    : "Lazy Mode: straight on to MASTER, no stop for your changes.");
            runKind = "master"; fraction = 0; pass = 0; masterFile = juce::File();
            tasks.push_back ([this] { masterStart(); });
            say (fromRefine ? "Refined; mastering next (Lazy Mode)" : "Mixed; mastering next (Lazy Mode)");
            return;
        }
        if (runKind == "mix" && ! stopping) session.edit().state.setProperty ("cdReviewRequest", "after_mix", nullptr);   // Claude reviews the mix before the user's turn, unasked
        say (runKind == "refine" ? "Refined around your changes" : "Mixed: your turn");
    }


    //==============================================================================
    /** The mastering chain's effect of this kind: the last one (in staged mastering, the final stage's). */
    CDEffect* masteringFx (const juce::String& kind)
    {
        CDEffect* last = nullptr;
        for (auto* fx : session.masterChain())
            if ((bool) fx->state[masteringId] && juce::String (fx->kind()) == kind) last = fx;
        return last;
    }
    static inline const juce::Identifier masterStageId { "cdMasterStage" };
    /** The effect of this kind in mastering stage k (0: before the stages: the trim and the tone). */
    CDEffect* stageFx (int k, const juce::String& kind)
    {
        for (auto* fx : session.masterChain())
            if ((bool) fx->state[masteringId] && (int) fx->state.getProperty (masterStageId, 0) == k && juce::String (fx->kind()) == kind) return fx;
        return nullptr;
    }
    /** Adds an effect to stage k, at the end of that stage (before the next stage and the meters). */
    /** The order inside a mastering stage: what shapes the sound first, then the clipper, the limiter last. */
    static int placeInStage (const juce::String& kind)
    {
        static const juce::StringArray order { "trim", "dynamic-eq", "eq", "ms-eq", "dominatrix", "clipper", "limiter" };
        const int i = order.indexOf (kind);
        return i < 0 ? 4 : i;
    }
    int stagePlace (CDEffect& fx) const { return 10 * (int) fx.state.getProperty (masterStageId, 0) + placeInStage (fx.kind()); }
    /** Puts the mastering effects back in order in a session whose last master (1.0.7 or earlier) added one after its stage's limiter. */
    void orderStages()
    {
        for (int guard = 0; guard < 100; ++guard)
        {
            CDEffect* before = nullptr; CDEffect* late = nullptr;
            for (auto* fx : session.masterChain())
            {
                if (! (bool) fx->state[masteringId]) continue;
                if (before != nullptr && stagePlace (*fx) < stagePlace (*before)) { late = fx; break; }
                before = fx;
            }
            if (late == nullptr) return;
            int to = 0;
            for (auto* fx : session.masterChain())
            {
                if ((bool) fx->state[masteringId] && stagePlace (*fx) > stagePlace (*late)) break;
                ++to;
            }
            control.run ("move-effect", obj ({ { "track", "master" }, { "effect", late->itemID.toString() }, { "position", to + 1 },
                                               { "reason", "Ahead of its stage's clipper and limiter, so the limiter holds the peaks it leaves" } }));
        }
    }
    CDEffect* addToStage (int k, const juce::String& kind, const juce::var& settings, const juce::String& why)
    {
        // after the last mastering effect of an earlier stage, or of this one that belongs ahead of it (a repeat MASTER can
        // need an effect the last one didn't: after the stage's limiter it would lift the peaks the limiter just held)
        int at = 0, i = 0;
        for (auto* fx : session.masterChain())
        {
            ++i;
            if ((bool) fx->state[masteringId] && stagePlace (*fx) <= 10 * k + placeInStage (kind)) at = i;
        }
        if (at == 0) at = session.masterChain().size();   // after the mix's own effects
        auto* fx = addMastering (kind, settings, why, at + 1);
        fx->state.setProperty (masterStageId, k, nullptr);
        return fx;
    }
    /** The stages' effects on or off, quietly (to listen to the mix as it arrives at a stage). */
    void stagesFrom (int k, bool on)
    {
        for (auto* fx : session.masterChain())
            if ((bool) fx->state[masteringId] && (int) fx->state.getProperty (masterStageId, 0) >= k) fx->setOnQuietly (on);
    }
    /** Where a stage's limiter starts working: the loudest peak coming out of its clipper. */
    double limiterInPeak (int k)
    {
        if (auto* c = stageFx (k, "clipper"))
            if (c->isEnabled()) return c->stored (c->indexOf ("ceiling_db")) + c->stored (c->indexOf ("output_db"));
        return clipInPeak[(size_t) juce::jlimit (0, 7, k)];
    }
public:
    /** How hard stage k's limiter works at the loudest peaks (dB), and the most it may. */
    double stageLimiting (int k)
    {
        auto* lim = stageFx (k, "limiter");
        if (lim == nullptr) return 0.0;
        return juce::jmax (0.0, lim->stored (lim->indexOf ("gain_db")) - (lim->stored (lim->indexOf ("ceiling_db")) - limiterInPeak (k)));
    }
    int masterStages() const { return numStages; }
    static double stageLimitCap (int k, int n) { return k == n ? 4.0 : 3.0; }
    static constexpr double stageClipCap = 2.0;
    struct StageResult { int stage = 0; double lufs = -100, peak = -100, limiting = 0, clip = 0; juce::String controlled; };
    const std::vector<StageResult>& stageResults() const { return stageLog; }
private:
    int numStages = 3;
    std::array<Measure, 8> stageIn {}, stageOut {};
    std::array<double, 8> clipInPeak {};
    std::vector<StageResult> stageLog;
    double mixLufsAtMaster = -100, mixPlrAtMaster = 10, stageShare[5] {};
    CDEffect* addMastering (const juce::String& kind, const juce::var& settings, const juce::String& why, int position = 0)
    {
        auto a = obj ({ { "track", "master" }, { "type", kind }, { "settings", settings }, { "reason", why } });
        if (position > 0) a.getDynamicObject()->setProperty ("position", position);
        auto r = control.run ("add-effect", a);
        const auto id = r["result"]["id"].toString();
        for (auto* fx : session.masterChain())
            if (fx->itemID.toString() == id) { fx->state.setProperty (masteringId, true, nullptr); return fx; }
        throw CommandError ("the " + kind.toStdString() + " couldn't be added to the master (" + juce::JSON::toString (r["result"], true).substring (0, 300).toStdString() + ")");
    }
    void setMastering (CDEffect* fx, const juce::var& settings, const juce::String& why)
    {
        control.run ("set-effect", obj ({ { "track", "master" }, { "effect", fx->itemID.toString() }, { "settings", settings }, { "on", true }, { "reason", why } }));
    }
    // MASTER renders the mix once (the stems, their chains and the mix's own master effects), then works on that:
    // each round renders one stand-in track through the mastering chain instead of every stem again.
    te::AudioTrack* proxy = nullptr;
    juce::Array<juce::ReferenceCountedObjectPtr<CDEffect>> mixFxOff;   // the mix's master effects, already in the stand-in
    bool preFresh = false;   // an export run: the mix rendered for one target serves the next (nothing in it changes between them)
    void freezeMix (bool reuse = false)
    {
        unfreezeMix();
        std::vector<std::pair<juce::ReferenceCountedObjectPtr<CDEffect>, bool>> mOn;
        for (auto* fx : session.masterChain())
            if ((bool) fx->state[masteringId]) { mOn.push_back ({ fx, fx->isEnabled() }); fx->setOnQuietly (false); }
        auto pre = tmp.getChildFile ("premaster.wav");
        bool ok = true;
        if (! (reuse && preFresh && pre.existsAsFile()))
        {
            say (reuse ? "Exporting the master: rendering the mix once" : "Mastering: rendering the mix once");
            rendering = true;
            ok = session.renderMix (pre, 32);
            rendering = false;
        }
        preFresh = reuse && ok;
        for (auto& [fx, on] : mOn) fx->setOnQuietly (on);
        if (! ok) throw CommandError ("the mix couldn't be rendered");
        for (auto* fx : session.masterChain())
            if (! (bool) fx->state[masteringId] && fx->isEnabled()) { mixFxOff.add (fx); fx->setAside (true); }
        proxy = session.addProxyTrack (pre);
    }
    void unfreezeMix()
    {
        if (proxy != nullptr || ! mixFxOff.isEmpty()) session.removeProxyTracks();
        proxy = nullptr;
        for (auto& fx : mixFxOff) fx->setAside (false);
        mixFxOff.clear();
    }
    Measure renderMeasure (const juce::String& what)
    {
        say (what);
        auto f = tmp.getChildFile ("master.wav");
        rendering = true;
        bool ok;
        if (proxy != nullptr)
        {
            proxy->setMute (false);
            ok = session.renderTrack (*proxy, f, 32, {}, true);
            proxy->setMute (true);
        }
        else ok = session.renderMix (f, 32);
        rendering = false;
        if (! ok) throw CommandError ("the mix couldn't be rendered");
        auto m = analysis::measureFile (f);
        if (! m.ok) throw CommandError ("the mix is too short or silent to master");
        return m;
    }

    // MASTER in stages. The climb from the mix's loudness to the target is shared between 2 to 4 stages, each a small
    // chain of its own (dynamic EQ, tone EQ, Dominatrix glue, Cutthroat, a limiter), none working hard: each stage's
    // limiter takes at most 3 dB (the last 4), its clipper at most 2. After each stage the master is measured: a band
    // that jumped out compared with the stage's input (or sits well over the reference) is held by the next stage's
    // dynamic EQ before that stage pushes; the tone is nudged toward the reference a little at every stage.
    void masterStart()
    {
        if (stage() == "stems") throw CommandError ("press MIX first: the master is made from a finished mix");
        refM = measureReference();
        limited = false;
        stageLog.clear();
        toneRounds = 0;
        mixGlued = false;
        for (auto* fx : session.masterChain())
            if (! (bool) fx->state[masteringId] && fx->isEnabled() && juce::String (fx->kind()) == "dominatrix") mixGlued = true;
        // the mix's level moves into the mastering chain; the master fader goes to 0 dB
        const double mixLevel = session.masterVolumeDb();
        auto* trim = stageFx (0, "trim");
        if (trim == nullptr) trim = masteringFx ("trim");
        if (trim == nullptr)
        {
            trim = addMastering ("trim", obj ({ { "gain_db", juce::jlimit (-24.0, 24.0, mixLevel) } }),
                                 "The mix comes into the mastering chain at the level it was finished at (true peak -6 dBFS)");
            trim->state.setProperty (masterStageId, 0, nullptr);
        }
        else
            setMastering (trim, obj ({ { "gain_db", juce::jlimit (-24.0, 24.0, trim->stored (trim->indexOf ("gain_db")) + mixLevel) } }),
                          "The mix comes into the mastering chain at the level it was finished at");
        if (std::abs (mixLevel) > 0.05)
            control.run ("set-master", obj ({ { "volume_db", 0.0 }, { "reason", "The master fader at 0 dB: the mastering chain sets the level now" } }));
        // an older, single-stage master (or its glue compressor): the stages replace it
        for (auto* fx : session.masterChain())
            if ((bool) fx->state[masteringId] && ! fx->state.hasProperty (masterStageId) && juce::String (fx->kind()) != "trim")
                control.run ("remove-effect", obj ({ { "track", "master" }, { "effect", fx->itemID.toString() }, { "by_crucible", true },
                                                     { "reason", "The single-stage mastering chain makes way for mastering in stages" } }));
        if (! trim->state.hasProperty (masterStageId)) trim->state.setProperty (masterStageId, 0, nullptr);
        orderStages();
        trim->setOnQuietly (true);
        stagesFrom (1, false);   // listen to the mix as it arrives
        if (auto* eq = stageFx (0, "eq")) eq->setOnQuietly (false);
        fraction = 0.08;
        freezeMix();
        tasks.push_back ([this] { masterPlan(); });
    }

    void masterPlan()
    {
        auto m = renderMeasure ("Mastering: listening to the mix");
        if (m.truePeakDb < -7.0)
        {   // the mix arrives quieter than it should (true peak -6 dBFS): the stage-0 trim brings it up first, so the stages
            // climb from a healthy level instead of making up gain inside the chain (sessions mixed before the Mix level trim)
            if (auto* trim = stageFx (0, "trim"))
            {
                const double lift = std::round (juce::jmin (24.0 - trim->stored (trim->indexOf ("gain_db")), -6.0 - m.truePeakDb) * 10.0) / 10.0;
                if (lift > 0.5)
                {
                    setMastering (trim, obj ({ { "gain_db", trim->stored (trim->indexOf ("gain_db")) + lift } }),
                                  "The mix arrived " + juce::String (lift, 1) + " dB lower than it should (true peak " + juce::String (m.truePeakDb, 1)
                                  + " dBFS): brought up to -6 dBFS before the stages");
                    m.lufs += lift; m.truePeakDb += lift; m.topLufs += lift;   // a level change only: the shape is the same
                    for (auto& l : m.level) l += lift;
                }
            }
        }
        mixLufsAtMaster = m.lufs;
        mixPlrAtMaster = m.plr;
        const double need = masterLufs - m.lufs;   // how much louder the master has to get
        numStages = need <= 5.0 ? 2 : need <= 11.0 ? 3 : 4;
        static const double shares[5][4] { {}, {}, { 0.55, 0.45 }, { 0.40, 0.35, 0.25 }, { 0.30, 0.28, 0.24, 0.18 } };
        for (int k = 0; k < 5; ++k) stageShare[k] = 0;
        for (int k = 0; k < numStages; ++k) stageShare[k + 1] = shares[numStages][k];
        // stages left over from a longer plan go
        for (auto* fx : session.masterChain())
            if ((bool) fx->state[masteringId] && (int) fx->state.getProperty (masterStageId, 0) > numStages)
                control.run ("remove-effect", obj ({ { "track", "master" }, { "effect", fx->itemID.toString() }, { "by_crucible", true }, { "reason", "Fewer stages this time" } }));
        if (oneOfEach)   // one EQ (before the stages) and one glue: those an earlier version put in every stage go
            for (auto* fx : session.masterChain())
                if (const juce::String kind (fx->kind()); (bool) fx->state[masteringId] && (int) fx->state.getProperty (masterStageId, 0) >= 1
                      && (kind == "eq" || (kind == "dominatrix" && ((int) fx->state.getProperty (masterStageId, 0) > 1 || glueAmount() <= 0.0))))
                    control.run ("remove-effect", obj ({ { "track", "master" }, { "effect", fx->itemID.toString() }, { "by_crucible", true },
                                                         { "reason", kind == "eq" ? "One mastering EQ, before the stages, does all of the tone" : "One glue is enough: each more flattens the drums a little" } }));
        summary.add ("Mastering in " + juce::String (numStages) + " stages: the mix arrives at " + juce::String (m.lufs, 1) + " LUFS (true peak "
                     + juce::String (m.truePeakDb, 1) + " dBFS) and has " + juce::String (need, 1) + " dB to climb to " + juce::String (masterLufs, 0)
                     + " LUFS; each stage takes a share, none working hard.");
        if (m.plr > planPlr() + 2.0)
            summary.add ("The mix reached mastering " + juce::String (m.plr - planPlr(), 1) + " dB more dynamic than planned (peak-to-loudness "
                         + juce::String (m.plr, 1) + " dB, the reference " + juce::String (refM.plr, 1) + "); the stages make up the difference gently.");
        // the tone, before the stages: half of the way toward the reference (each stage nudges the rest)
        toneEq (0, m, 0.5, 3.0);
        stageIn[1] = m;
        if (auto* eq = stageFx (0, "eq")) if (eq->isEnabled()) stageIn[1] = renderMeasure ("Mastering: the tone set, listening again");
        fraction = 0.15;
        tasks.push_back ([this] { stageStart (1); });
    }

public:
    /** How far a master is from the reference, in one number (dB): its tone band by band, a tenth of the width gap, and its
        punch: 0.3 of what it's flatter than the reference by, 0.1 of what it's spikier by (the first half dB either way is
        free). Tone and width alone couldn't tell a master from the same one squashed. -1: unknown. */
    static double masterGap (const juce::var& against)
    {
        auto* o = against["band_share_db"].getDynamicObject();
        if (o == nullptr || o->getProperties().isEmpty()) return -1.0;
        double sum = 0; for (auto& nv : o->getProperties()) sum += std::abs ((double) nv.value);
        const double punch = against.hasProperty ("punch_db") ? (double) against["punch_db"] : 0.0;
        return sum / o->getProperties().size() + 0.1 * std::abs ((double) against["side_to_mid_db"])
               + (punch < 0 ? 0.3 : 0.1) * juce::jmax (0.0, std::abs (punch) - 0.5);
    }
    /** MASTER's low shelf goes by the sub alone (at 50 Hz) when the sub and the bass pull apart; else by both (100 Hz). */
    static bool lowEndApart (double sub, double bass) { return std::abs (sub - bass) >= 2.5 && std::abs (sub) >= 1.0; }
private:
    /** Broad tone moves toward the reference in stage k's EQ: `part` of the difference, never more than `most` dB. */
    void toneEq (int k, const Measure& m, double part, double most)
    {
        auto d = [&] (int b) { return m.share[b] - refM.share[b]; };
        auto move = [&] (double diff) { return std::abs (diff) < 1.0 ? 0.0 : std::round (juce::jlimit (-most, most, -part * diff) * 10.0) / 10.0; };
        // a move for each band (the sub and the bass share the low shelf): the mids had none, and the upper mids and
        // presence were averaged into one, so a mix with one over and the other under was left as it was
        // The low shelf goes by both, unless they pull apart: averaged, a sub that's over and a bass that's short cancel
        // out and nothing moves ("Droid - Boss Fight", Dec 2026: mastered with the sub 4 dB over and the bass 1.6 short).
        // Then it sits under the bass and goes by the sub.
        const bool apart = subApart && lowEndApart (d (0), d (1));
        const double low = apart ? move (d (0)) : move (0.5 * (d (0) + d (1))), lowMid = move (d (2)), mids = move (d (3)), upper = move (d (4)),
                     presence = move (d (5)), air = move (d (6));
        auto* eq = stageFx (k, "eq");
        if (low == 0 && lowMid == 0 && mids == 0 && upper == 0 && presence == 0 && air == 0)
        {   // already close: no tone move (an EQ left from an earlier master goes flat, not on with its old settings)
            if (eq != nullptr && k == 0)
            {
                setMastering (eq, obj ({ { "low_db", 0.0 }, { "mid1_db", 0.0 }, { "mid2_db", 0.0 }, { "mid3_db", 0.0 }, { "mid4_db", 0.0 }, { "high_db", 0.0 } }),
                              "Tone before the stages: the mix is already within 1 dB of the reference in every band");
                eq->setOnQuietly (true);
            }
            return;
        }
        const double was[4] { eq ? eq->stored (eq->indexOf ("low_db")) : 0.0, eq ? eq->stored (eq->indexOf ("mid1_db")) : 0.0,
                              eq ? eq->stored (eq->indexOf ("mid2_db")) : 0.0, eq ? eq->stored (eq->indexOf ("high_db")) : 0.0 };
        // set fresh each time from what's measured (the mix is measured with this EQ off), never added onto an earlier
        // master's settings: after a few MASTERs (or a new reference) those piled up against the cap
        juce::ignoreUnused (was);
        const double cap = k == 0 ? 3.0 : 1.5;
        auto settings = obj ({ { "low_db", juce::jlimit (-cap, cap, low) }, { "low_hz", apart ? 50 : 100 },
                               { "mid1_db", juce::jlimit (-cap, cap, lowMid) }, { "mid1_hz", 350 }, { "mid1_q", 0.7 },
                               { "mid3_db", juce::jlimit (-cap, cap, mids) }, { "mid3_hz", 1000 }, { "mid3_q", 0.7 },
                               { "mid2_db", juce::jlimit (-cap, cap, upper) }, { "mid2_hz", 2800 }, { "mid2_q", 0.9 },
                               { "mid4_db", juce::jlimit (-cap, cap, presence) }, { "mid4_hz", 5600 }, { "mid4_q", 0.9 },
                               { "high_db", juce::jlimit (-cap, cap, air) }, { "high_hz", 10000 } });
        const juce::String why = (k == 0 ? juce::String ("Tone before the stages: ") : "Stage " + juce::String (k) + " nudges the tone: ")
                                 + "broad moves toward the reference ("
                                 + (apart ? "sub " + juce::String (d (0), 1) + " dB, bass " + juce::String (d (1), 1) : "low end " + juce::String (0.5 * (d (0) + d (1)), 1)) + " dB, low mids " + juce::String (d (2), 1)
                                 + ", mids " + juce::String (d (3), 1) + ", upper mids " + juce::String (d (4), 1)
                                 + ", presence " + juce::String (d (5), 1) + ", air " + juce::String (d (6), 1) + " dB against it)";
        if (eq == nullptr) eq = addToStage (k, "eq", settings, why);
        else setMastering (eq, settings, why);
    }

    /** The bands that jumped out at the last stage (or sit well over the reference): what the next stage holds. */
    struct Pop { int band; double score, rise, over; };
    std::vector<Pop> popsBetween (const Measure& in, const Measure& out) const
    {
        std::vector<Pop> pops;
        for (int b = 1; b < Measure::numBands; ++b)
        {
            const double rise = out.share[b] - in.share[b], over = out.share[b] - refM.share[b];
            const double score = juce::jmax (0.0, rise) + 0.5 * juce::jmax (0.0, over - 1.0);
            if (score >= 0.75 && (rise > 0.3 || over > 2.0)) pops.push_back ({ b, score, rise, over });
        }
        std::sort (pops.begin(), pops.end(), [] (const Pop& a, const Pop& b) { return a.score > b.score; });
        if (pops.size() > 2) pops.resize (2);
        return pops;
    }
    static double bandCentreHz (int b) { return juce::jmin (12000.0, std::sqrt (Measure::bandLo[b] * Measure::bandHi[b])); }

    void stageStart (int k)
    {
        const int n = numStages;
        say ("Mastering: stage " + juce::String (k) + " of " + juce::String (n));
        stagesFrom (k + 1, false);
        StageResult res; res.stage = k;
        const auto& in = stageIn[(size_t) k];
        // 1. hold what popped out at the stage before (dynamic EQ: only when it jumps out)
        auto pops = k > 1 ? popsBetween (stageIn[(size_t) k - 1], in) : popsBetween (refM, in);
        if (k == 1) pops.clear();   // stage 1: the tone EQ has already set the balance
        if (! pops.empty())
        {
            auto settings = obj ({ { "band1_hz", bandCentreHz (pops[0].band) }, { "band1_q", 1.0 },
                                   { "band1_db", std::round (juce::jlimit (1.5, 4.0, 1.5 * pops[0].score) * 10.0) / 10.0 },
                                   { "band2_hz", pops.size() > 1 ? bandCentreHz (pops[1].band) : 1000.0 }, { "band2_q", 1.0 },
                                   { "band2_db", pops.size() > 1 ? std::round (juce::jlimit (1.5, 4.0, 1.5 * pops[1].score) * 10.0) / 10.0 : 0.0 },
                                   { "threshold_db", std::round (juce::jlimit (-60.0, -6.0, in.lufs - 8.0) * 10.0) / 10.0 },
                                   { "attack_ms", 10 }, { "release_ms", 120 } });
            juce::StringArray names;
            for (auto& p : pops) names.add (juce::String (Measure::bandWords[p.band]) + " (" + (p.rise > 0.3 ? "up " + juce::String (p.rise, 1) + " dB at the last stage"
                                                                                                            : juce::String (p.over, 1) + " dB over the reference") + ")");
            res.controlled = names.joinIntoString (", ");
            const juce::String why = "Stage " + juce::String (k) + " holds what jumped out: " + res.controlled + "; a dynamic EQ cuts it only when it pokes out";
            if (auto* dyn = stageFx (k, "dynamic-eq")) setMastering (dyn, settings, why);
            else addToStage (k, "dynamic-eq", settings, why);
        }
        else if (auto* dyn = stageFx (k, "dynamic-eq")) dyn->setOnQuietly (false);
        // 2. a nudge of tone toward the reference
        if (k > 1 && ! oneOfEach) toneEq (k, in, 0.5, 1.5);
        // 2b. width toward the reference (stage 1 only): the sides above 2 kHz up or down, at most 2 dB; under 120 Hz stays mono
        if (k == 1)
        {
            const double diff = refM.sideToMidDb - in.sideToMidDb;   // more than 0: the mix is narrower than the reference
            const auto asked = session.edit().state["cdMasterWidth"];   // from Claude's review or the user (adjust-master)
            // the body and the top each by their own gap: a mix can be as wide as the reference in the cymbals and 5 dB
            // narrower where the guitars and voices are, and lifting only the top does nothing for that
            const bool known = refM.sideToMidDb > -30.0 && in.sideToMidDb > -30.0;
            const double bodyGap = known ? refM.bodyWidthDb - in.bodyWidthDb : 0.0, topGap = known ? refM.topWidthDb - in.topWidthDb : 0.0;
            auto part = [] (double g, double most) { return std::abs (g) < 1.5 ? 0.0 : std::round (juce::jlimit (-2.0, most, 0.6 * g) * 10.0) / 10.0; };
            if (widen && (! asked.isVoid() ? std::abs ((double) asked) > 0.05 : part (bodyGap, 3.0) != 0.0 || part (topGap, 2.0) != 0.0))
            {
                const double body = ! asked.isVoid() ? (double) asked : part (bodyGap, 3.0),
                             top = ! asked.isVoid() ? std::round (5.0 * (double) asked) / 10.0 : part (topGap, 2.0);
                auto settings = obj ({ { "side_cut_hz", 120 }, { "side_mid_hz", 600 }, { "side_mid_db", body }, { "side_high_hz", 2000 }, { "side_high_db", top }, { "side_db", 0.0 },
                                       { "mid_low_db", 0.0 }, { "mid_mid_db", 0.0 }, { "mid_high_db", 0.0 } });
                auto way = [] (double db) { return juce::String (db > 0 ? "+" : "") + juce::String (db, 1) + " dB"; };
                const juce::String why = ! asked.isVoid() ? "Width as asked for: a Mid/Side EQ takes the sides " + way (body) + " around 600 Hz and " + way (top) + " above 2 kHz (the low end stays mono)"
                    : "Width toward the reference: the body (200 Hz to 2 kHz) is " + juce::String (std::abs (bodyGap), 1) + " dB " + (bodyGap > 0 ? "narrower" : "wider") + " and the top "
                      + juce::String (std::abs (topGap), 1) + " dB " + (topGap > 0 ? "narrower" : "wider") + ", so a Mid/Side EQ takes the sides " + way (body) + " around 600 Hz and " + way (top)
                      + " above 2 kHz (the low end stays mono)";
                if (auto* ms = stageFx (k, "ms-eq")) setMastering (ms, settings, why);
                else addToStage (k, "ms-eq", settings, why);
                res.controlled = res.controlled.isEmpty() ? juce::String ("width") : res.controlled + ", width";
            }
            else if (! widen && (! asked.isVoid() ? std::abs ((double) asked) > 0.05 : std::abs (diff) > 2.0 && refM.sideToMidDb > -60.0 && in.sideToMidDb > -60.0))
            {
                const double db = ! asked.isVoid() ? (double) asked : std::round (juce::jlimit (-2.0, 2.0, 0.5 * diff) * 10.0) / 10.0;
                auto settings = obj ({ { "side_cut_hz", 120 }, { "side_high_hz", 2000 }, { "side_high_db", db }, { "side_mid_db", asked.isVoid() ? 0.0 : std::round (5.0 * db) / 10.0 }, { "side_db", 0.0 },
                                       { "mid_low_db", 0.0 }, { "mid_mid_db", 0.0 }, { "mid_high_db", 0.0 } });
                const juce::String why = "The mix is " + juce::String (std::abs (diff), 1) + " dB " + (diff > 0 ? "narrower" : "wider") + " than the reference: "
                                         "a Mid/Side EQ " + (db > 0 ? "lifts" : "lowers") + " the sides above 2 kHz by " + juce::String (std::abs (db), 1)
                                         + " dB (the low end stays mono). Panning does more for a narrow arrangement than this can";
                if (auto* ms = stageFx (k, "ms-eq")) setMastering (ms, settings, why);
                else addToStage (k, "ms-eq", settings, why);
                res.controlled = res.controlled.isEmpty() ? juce::String ("width") : res.controlled + ", width";
            }
            else if (auto* ms = stageFx (k, "ms-eq")) ms->setOnQuietly (false);
        }
        // 3. Dominatrix: gentle glue, a touch of tape early on. Once: in stage 1, and only when the mix has none of its own
        if (! oneOfEach || (k == 1 && glueAmount() > 0.0))
        {
            const double disc = oneOfEach ? glueAmount() : std::round ((0.15 + 0.05 * (k - 1)) * 100.0) / 100.0, sat = k == 1 ? 0.1 : k == 2 ? 0.05 : 0.0;
            auto settings = obj ({ { "discipline", disc }, { "saturation", sat }, { "type", 0 }, { "analog", 0.0 }, { "ceiling", 2 }, { "output_db", 0.0 } });
            const juce::String why = "Stage " + juce::String (k) + " glue (Dominatrix) at " + juce::String (juce::roundToInt (disc * 100)) + "% discipline"
                                     + (sat > 0 ? ", " + juce::String (juce::roundToInt (sat * 100)) + "% tape" : juce::String()) + ", working lightly";
            if (auto* d = stageFx (k, "dominatrix")) setMastering (d, settings, why);
            else addToStage (k, "dominatrix", settings, why);
        }
        // the clipper and limiter wait while the stage's front end is measured
        for (auto* kind : { "clipper", "limiter" }) if (auto* fx = stageFx (k, kind)) fx->setOnQuietly (false);
        fraction = 0.15 + 0.8 * (k - 1) / n;
        tasks.push_back ([this, k] { stageDynamics (k); });
    }

    void stageDynamics (int k)
    {
        const int n = numStages;
        auto a = renderMeasure ("Mastering: stage " + juce::String (k) + ", before its clipper");
        // Cutthroat: shaves a little off the very tops, level otherwise unchanged
        double cum = 0; for (int j = 1; j <= k; ++j) cum += stageShare[j];
        const double target = k == n ? masterLufs : mixLufsAtMaster + (masterLufs - mixLufsAtMaster) * cum;
        const double climb = target - a.lufs;
        const auto clippers = session.edit().state["cdMasterClippers"];
        const double drive = std::round (juce::jlimit (0.3, stageClipCap, 0.35 * climb) * (clippers.isVoid() ? 1.0 : (double) clippers) * 10.0) / 10.0;
        const double ceil = std::round (juce::jlimit (-36.0, 0.0, a.truePeakDb) * 10.0) / 10.0;
        auto clip = obj ({ { "drive_db", drive }, { "ceiling_db", ceil }, { "output_db", -drive }, { "mode", 0 }, { "shape", 1 } });
        const juce::String cwhy = "Stage " + juce::String (k) + "'s clipper shaves " + juce::String (drive, 1) + " dB off the very tops (too short to hear), the rest at the same level";
        if (auto* c = stageFx (k, "clipper")) setMastering (c, clip, cwhy);
        else addToStage (k, "clipper", clip, cwhy);
        clipInPeak[(size_t) juce::jlimit (0, 7, k)] = a.truePeakDb;
        // the limiter: up to this stage's share of the climb. Its ceiling brings the peaks in by its share too (the
        // mix's peak-to-loudness down to the target's, a part at each stage), never past the target's peak
        const double plrIn = mixPlrAtMaster, plrEnd = masterPeakDb - masterLufs;
        const double plrHere = plrIn - juce::jmax (0.0, plrIn - plrEnd) * cum;
        const double ceiling = std::round (juce::jlimit (-12.0, masterPeakDb - 0.3, target + plrHere - 0.3) * 100.0) / 100.0;
        const double first = juce::jlimit (0.0, 30.0, climb);
        auto lim = obj ({ { "gain_db", std::round (first * 100.0) / 100.0 }, { "ceiling_db", ceiling }, { "release_ms", k == n ? 100 : 150 }, { "output_db", 0.0 } });
        const juce::String lwhy = "Stage " + juce::String (k) + "'s limiter brings it up toward " + juce::String (target, 1) + " LUFS";
        if (auto* l = stageFx (k, "limiter")) setMastering (l, lim, lwhy);
        else addToStage (k, "limiter", lim, lwhy);
        lastGain = 0; lastLufs = a.lufs;
        fraction = 0.15 + 0.8 * (k - 0.6) / n;
        tasks.push_back ([this, k, target] { stageLevel (k, target, 1); });
    }

    void stageLevel (int k, double target, int round)
    {
        const int n = numStages;
        auto* lim = stageFx (k, "limiter");
        if (lim == nullptr) throw CommandError ("stage " + std::to_string (k) + "'s limiter is missing");
        auto m = renderMeasure ("Mastering: stage " + juce::String (k) + " of " + juce::String (n) + ", setting its level (" + juce::String (round) + ")");
        const double gain = lim->stored (lim->indexOf ("gain_db")), ceiling = lim->stored (lim->indexOf ("ceiling_db"));
        const double peakGoal = k == n ? masterPeakDb : juce::jmin (masterPeakDb, ceiling + 0.3);
        const bool loudOk = std::abs (m.lufs - target) <= (k == n ? 0.3 : 0.5), peakOk = m.truePeakDb <= peakGoal + 0.02;
        const double cap = stageLimitCap (k, n);
        bool done = (loudOk && peakOk) || round >= 6;
        double slope = 1.0;
        if (! done && std::abs (gain - lastGain) > 0.05) slope = juce::jlimit (0.15, 1.0, (m.lufs - lastLufs) / (gain - lastGain));
        lastGain = gain; lastLufs = m.lufs;
        double newGain = juce::jlimit (0.0, 30.0, std::round ((gain + juce::jlimit (-6.0, 12.0, (target - m.lufs) / slope)) * 100.0) / 100.0);
        const double newCeiling = peakOk ? ceiling : juce::jlimit (-12.0, 0.0, ceiling - (m.truePeakDb - peakGoal) - 0.05);
        const double maxGain = std::floor ((newCeiling - limiterInPeak (k) + cap) * 100.0) / 100.0;   // its share, never more
        bool capped = false;
        if (newGain > maxGain) { newGain = maxGain; capped = true; }
        if (gain > maxGain + 0.05 && round < 6) done = false;                                    // past its share: back to it
        else if (! done && capped && gain >= maxGain - 0.05 && peakOk) done = true;   // this stage has done its share
        if (! done)
        {
            setMastering (lim, obj ({ { "gain_db", newGain }, { "ceiling_db", std::round (newCeiling * 100.0) / 100.0 } }),
                          "Stage " + juce::String (k) + " measured " + juce::String (m.lufs, 1) + " LUFS (true peak " + juce::String (m.truePeakDb, 1)
                          + " dBFS); its limiter's gain goes to " + juce::String (newGain, 1) + " dB, toward " + juce::String (target, 1) + " LUFS");
            tasks.push_back ([this, k, target, round] { stageLevel (k, target, round + 1); });
            return;
        }
        // the stage is set: what it did, and on to the next
        StageResult res; res.stage = k; res.lufs = m.lufs; res.peak = m.truePeakDb; res.limiting = stageLimiting (k);
        if (auto* c = stageFx (k, "clipper")) res.clip = c->stored (c->indexOf ("drive_db"));
        if (auto* dyn = stageFx (k, "dynamic-eq")) if (dyn->isEnabled())
        {
            auto pops = k > 1 ? popsBetween (stageIn[(size_t) k - 1], stageIn[(size_t) k]) : std::vector<Pop> {};
            juce::StringArray names; for (auto& p : pops) names.add (Measure::bandWords[p.band]);
            res.controlled = names.joinIntoString (", ");
        }
        stageLog.push_back (res);
        summary.add ("Stage " + juce::String (k) + ": " + juce::String (m.lufs, 1) + " LUFS, true peak " + juce::String (m.truePeakDb, 1) + " dBFS; the clipper "
                     + juce::String (res.clip, 1) + " dB, the limiter up to " + juce::String (res.limiting, 1) + " dB"
                     + (res.controlled.isNotEmpty() ? "; held " + res.controlled : juce::String()) + ".");
        stageOut[(size_t) k] = m;
        if (k < n)
        {
            stageIn[(size_t) k + 1] = m;
            fraction = 0.15 + 0.8 * k / n;
            tasks.push_back ([this, k] { stageStart (k + 1); });
            return;
        }
        if (oneOfEach && toneRounds < 2 && toneAgain (m))
        {   // the one EQ was moved: the last limiter is set again for what comes out now
            ++toneRounds;
            stageLog.pop_back();
            summary.remove (summary.size() - 1);
            lastGain = gain; lastLufs = m.lufs;
            tasks.push_back ([this, k, target] { stageLevel (k, target, 1); });
            return;
        }
        if (m.lufs < masterLufs - 0.3) limited = true;
        tasks.push_back ([this, m] { masterFinish (m); });
    }
    int toneRounds = 0;
    bool mixGlued = false;   // the mix has its own glue on the master bus: mastering adds none
    /** The one mastering glue's discipline (0: none): what was asked for (adjust-master), else none on a mix that's glued already. */
    double glueAmount() const
    {
        const auto asked = session.edit().state["cdMasterGlue"];
        return ! asked.isVoid() ? (double) asked : mixGlued ? 0.0 : 0.15;
    }
    /** After the stages: moves the one mastering EQ by what the glue, clippers and limiters did to the tone, in place of an
        EQ in every stage. False when every band is close enough, or has no room left. */
    // as far as the EQs in every stage could go together (3 dB before the stages, 1.5 in each after the first): with 3 dB
    // the low mids of "Droid - Boss Fight" stayed 2.3 dB over, where 1.0.5 had got them to 1.3
    static constexpr double toneReach = 6.0;
    bool toneAgain (const Measure& m)
    {
        auto* eq = stageFx (0, "eq");
        auto now = [&] (const char* id) { return eq != nullptr && eq->isEnabled() ? eq->stored (eq->indexOf (id)) : 0.0; };
        auto d = [&] (int b) { return m.share[b] - refM.share[b]; };
        const bool deep = now ("low_hz") < 75.0 && std::abs (now ("low_db")) > 0.05;   // the shelf already sits under the bass
        const bool apart = deep || (std::abs (now ("low_db")) < 0.05 && subApart && lowEndApart (d (0), d (1)));
        auto* set = new juce::DynamicObject();
        juce::var settings (set);
        juce::StringArray moved;
        auto put = [&] (const char* id, double diff, const juce::String& name)
        {
            const double was = now (id), to = std::abs (diff) < 0.6 ? was : std::round (juce::jlimit (-toneReach, toneReach, was - 0.7 * diff) * 10.0) / 10.0;
            set->setProperty (id, to);
            if (std::abs (to - was) >= 0.25) moved.add (name + " " + (diff > 0 ? "+" : "") + juce::String (diff, 1));
        };
        put ("low_db", apart ? d (0) : 0.5 * (d (0) + d (1)), apart ? "sub" : "low end");
        put ("mid1_db", d (2), "low mids"); put ("mid3_db", d (3), "mids"); put ("mid2_db", d (4), "upper mids");
        put ("mid4_db", d (5), "presence"); put ("high_db", d (6), "air");
        if (moved.isEmpty()) return false;
        for (auto& [id, v] : { std::pair<const char*, double> { "low_hz", apart ? 50 : 100 }, { "mid1_hz", 350 }, { "mid1_q", 0.7 }, { "mid3_hz", 1000 }, { "mid3_q", 0.7 },
                               { "mid2_hz", 2800 }, { "mid2_q", 0.9 }, { "mid4_hz", 5600 }, { "mid4_q", 0.9 }, { "high_hz", 10000 } }) set->setProperty (id, v);
        const juce::String why = "The mastering EQ again, by what came out after the limiters (" + moved.joinIntoString (", ") + " dB against the reference)";
        if (eq == nullptr) addToStage (0, "eq", settings, why); else setMastering (eq, settings, why);
        return true;
    }

    void masterFinish (const Measure& m)
    {
        fraction = 0.95;
        unfreezeMix();   // the real thing from here: every stem through the whole chain
        say ("Exporting the master");
        auto dir = session.isProject() ? session.bouncesFolder()
                                       : juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("CDMC Crucible").getChildFile ("Bounces");
        dir.createDirectory();
        auto base = session.file() != juce::File() ? session.file().getFileNameWithoutExtension() : juce::String ("Mix");
        masterFile = dir.getNonexistentChildFile (base + " - Master", ".wav", false);
        if (! session.renderMix (masterFile, 24)) throw CommandError ("the master couldn't be exported");
        double most = 0; for (auto& r : stageLog) most = juce::jmax (most, r.limiting);
        summary.add ("Mastered to " + juce::String (m.lufs, 1) + " LUFS with the true peak at " + juce::String (m.truePeakDb, 1) + " dBFS, in "
                     + juce::String (numStages) + " stages (no limiter took more than " + juce::String (most, 1) + " dB). Exported: " + masterFile.getFileName());
        if (limited)
            summary.add ("Stopped at " + juce::String (m.lufs, 1) + " LUFS, short of " + juce::String (masterLufs, 0) + ": every stage did its share without "
                         "pushing harder (each limiter at most 3 dB, the last 4). The mix is still more dynamic than the reference: REFINE after pushing "
                         "the compressors and clippers harder, then MASTER again, to get louder cleanly.");
        if (refM.plr - m.plr > 2.0)
            summary.add ("The master swings less than the reference (peak-to-loudness " + juce::String (m.plr, 1) + " dB against "
                         + juce::String (refM.plr, 1) + "): it may sound squashed. Check it against REF.");
        session.edit().state.setProperty (stageId, "mastered", nullptr);
        session.edit().state.setProperty ("cdReviewRequest", "after_master", nullptr);   // Claude reviews the master next, unasked
        // changes made after the mix and mastered without a REFINE stay the user's: the next REFINE keeps them
        findUserChanges (control.run ("session", {}));
        saveLocks();
        saveSnapshot();
        if (thenExport) { thenExport = false; queueExport(); }
        try { control.run ("keep", obj ({ { "change", "all" } })); } catch (const std::exception&) {}
        say ("Mastered");
    }

    //==============================================================================
    // EXPORT: mixed stems (each track with its chain and level, without the master's processing), the mix (without
    // mastering, true peak -6 dBFS) and the master for each target (its loudness, peak, bit depth and rate).
public:
    struct ExportOpts { bool stems = false, mix = false; juce::StringArray masters; juce::File folder; };
    /** Where exports go unless asked: the project's Bounces folder. */
    juce::File exportFolder() const
    {
        return session.isProject() ? session.bouncesFolder()
                                   : juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("CDMC Crucible").getChildFile ("Bounces");
    }
    juce::String songName() const
    {
        return session.file() != juce::File() ? safeName (session.file().getFileNameWithoutExtension()) : juce::String ("Mix");
    }
    static juce::String safeName (const juce::String& n)
    {
        juce::String out;
        for (auto c : n) out << (juce::CharacterFunctions::isLetterOrDigit (c) || c == ' ' || c == '-' || c == '_' || c == '.' ? juce::String::charToString (c) : juce::String ("-"));
        return out.trim().isEmpty() ? juce::String ("Untitled") : out.trim();
    }
    const juce::StringArray& exportedFiles() const { return exported; }
    /** The master MASTER exported this sitting (none yet: an empty file). */
    juce::File masterFileNow() const { return masterFile; }
    /** The review rounds went back to an earlier master. */
    void setMasterFile (const juce::File& f) { masterFile = f; }

private:
    ExportOpts exportOpts;
    juce::StringArray exported;
    bool thenExport = false;
    struct StemTmp { juce::File file; juce::String name; float peak = 0; };
    std::vector<StemTmp> stemTmps;
    struct Saved { CDEffect* fx; int index; float value; };
    std::vector<Saved> savedParams;
    std::vector<std::pair<CDEffect*, bool>> savedOn;
    int exportSteps = 1, exportDone = 0;

    void exportStart()
    {
        auto& o = exportOpts;
        if (! o.folder.createDirectory()) throw CommandError ("the export folder can't be made: " + o.folder.getFullPathName().toStdString());
        const bool needMaster = ! o.masters.isEmpty() && (stage() != "mastered" || masteringFx ("limiter") == nullptr);
        if (needMaster)
        {
            if (stage() == "stems") throw CommandError ("press MIX first: there's no mix to master yet");
            summary.add ("Mastering first (the masters are made from it), then exporting.");
            thenExport = true;
            masterStart();
            return;
        }
        queueExport();
    }
    void queueExport()
    {
        auto& o = exportOpts;
        stemTmps.clear();
        exportDone = 0;
        exportSteps = (o.mix ? 1 : 0) + o.masters.size();
        if (o.stems)
        {
            auto tracks = stemTracks();
            exportSteps += tracks.size() + 1;
            int n = 0;
            for (auto* t : tracks)
            {
                ++n;
                const auto name = juce::String (n).paddedLeft ('0', 2) + " " + safeName (t->getName());
                auto id = t->itemID;
                tasks.push_back ([this, id, name] { exportStem (id, name); });
            }
            tasks.push_back ([this] { writeStems(); });
        }
        if (o.mix) tasks.push_back ([this] { exportMix(); });
        preFresh = false;
        for (auto& id : o.masters) tasks.push_back ([this, id] { exportMaster (Targets::find (id)); });
        tasks.push_back ([this] { exportFinish(); });
    }
    juce::Array<te::AudioTrack*> stemTracks()
    {
        juce::Array<te::AudioTrack*> out;
        for (auto* t : session.tracks())
            if (! t->isMuted (true) && ! isDi (t->getName()) && ! t->getClips().isEmpty()) out.add (t);
        return out;
    }
    void stepDone() { ++exportDone; fraction = juce::jlimit (0.0, 0.99, (double) exportDone / (double) juce::jmax (1, exportSteps)); }

    void exportStem (te::EditItemID id, const juce::String& name)
    {
        te::AudioTrack* t = nullptr;
        for (auto* x : session.tracks()) if (x->itemID == id) t = x;
        if (t == nullptr) { stepDone(); return; }
        say ("Exporting stems: " + t->getName());
        StemTmp st;
        st.file = tmp.getChildFile ("stem_" + juce::String ((int) stemTmps.size()) + ".wav");
        st.name = name;
        if (! session.renderTrack (*t, st.file, 32, {}, false)) throw CommandError ("the stem " + t->getName().toStdString() + " couldn't be rendered");
        juce::AudioBuffer<float> b; double sr = 0;
        if (readWav (st.file, b, sr)) { applySectionLevels (b, sr); st.peak = b.getMagnitude (0, b.getNumSamples()); }
        stemTmps.push_back (st);
        stepDone();
    }
    void writeStems()
    {
        say ("Exporting stems: writing the files");
        float top = 0;
        for (auto& st : stemTmps) top = juce::jmax (top, st.peak);
        // the same level for all of them (so they still add up to the mix); turned down together only if one would clip
        const float g = top > 0.966f ? 0.966f / top : 1.0f;   // -0.3 dBFS
        auto dir = exportOpts.folder.getChildFile (songName() + " - Stems");
        dir.createDirectory();
        for (auto& st : stemTmps)
        {
            juce::AudioBuffer<float> b; double sr = 0;
            if (! readWav (st.file, b, sr)) continue;
            applySectionLevels (b, sr);   // the section moves (a raised chorus) are on the master: each stem carries them too
            b.applyGain (g);
            auto out = dir.getChildFile (st.name + ".wav");
            if (! writeWav (out, b, sr, 24, false)) throw CommandError ("couldn't write " + out.getFullPathName().toStdString());
            exported.add (out.getFullPathName());
            st.file.deleteFile();
        }
        summary.add ("Stems: " + juce::String ((int) stemTmps.size()) + " tracks, each with its own chain, level and pan"
                     + (anySectionLevels() ? juce::String (" and your section level moves") : juce::String()) + ", without the master's processing, in "
                     + dir.getFileName() + (g < 1.0f ? " (all turned down " + juce::String (juce::Decibels::gainToDecibels (g), 1) + " dB together, so none clips)" : juce::String()) + ".");
        stepDone();
    }
    /** Mastering out of the way (quietly, put back after): the mix as it goes into the master. */
    void masteringOffQuietly()
    {
        for (auto* fx : session.masterChain())
            if ((bool) fx->state[masteringId] && fx->isEnabled()) { savedOn.push_back ({ fx, true }); fx->setOnQuietly (false); }
    }
    void restoreAfterExport()
    {
        for (auto& [fx, on] : savedOn) if (session.masterChain().contains (fx)) fx->setOnQuietly (on);
        savedOn.clear();
        for (auto& sp : savedParams) if (session.masterChain().contains (sp.fx)) sp.fx->setQuietly (sp.index, sp.value);
        savedParams.clear();
    }
    void exportMix()
    {
        say ("Exporting the mix");
        masteringOffQuietly();
        const double vol = session.masterVolumeDb();
        auto f = tmp.getChildFile ("mix_export.wav");
        const bool ok = session.renderMix (f, 32);
        restoreAfterExport();
        if (! ok) throw CommandError ("the mix couldn't be rendered");
        juce::AudioBuffer<float> b; double sr = 0;
        if (! readWav (f, b, sr)) throw CommandError ("the mix couldn't be read back");
        auto m = analysis::measure (b, sr);
        const double gain = -6.0 - m.truePeakDb;   // true peak -6 dBFS: headroom for mastering
        b.applyGain (juce::Decibels::decibelsToGain ((float) gain));
        auto out = exportOpts.folder.getChildFile (songName() + " - Mix.wav");
        if (! writeWav (out, b, sr, 24, false)) throw CommandError ("couldn't write " + out.getFullPathName().toStdString());
        exported.add (out.getFullPathName());
        f.deleteFile();
        summary.add ("Mix: without the mastering chain, true peak -6 dBFS (" + juce::String (m.lufs + gain, 1) + " LUFS), 24-bit: " + out.getFileName()
                     + (std::abs (vol) > 0.05 ? "" : ""));
        stepDone();
    }
    void keepParam (CDEffect* fx, const juce::String& id)
    {
        for (auto& sp : savedParams) if (sp.fx == fx && sp.index == fx->indexOf (id)) return;
        savedParams.push_back ({ fx, fx->indexOf (id), fx->stored (fx->indexOf (id)) });
    }
    void exportMaster (const Target& t)
    {
        if (t.id.isEmpty()) { stepDone(); return; }
        say ("Exporting the master: " + t.name);
        auto* lim = masteringFx ("limiter");
        if (lim == nullptr) throw CommandError ("there's no mastering chain: press MASTER first");
        auto* clip = masteringFx ("clipper");
        keepParam (lim, "gain_db"); keepParam (lim, "ceiling_db"); keepParam (lim, "output_db");
        double outDb = lim->stored (lim->indexOf ("output_db"));
        const double rate = t.rate > 0 ? t.rate : session.sessionRate();
        const double clipCeil = clip != nullptr && clip->isEnabled() ? clip->stored (clip->indexOf ("ceiling_db")) + clip->stored (clip->indexOf ("output_db")) : -6.0;
        double gain = lim->stored (lim->indexOf ("gain_db")), ceiling = t.peakDb - 0.3;
        lim->setQuietly (lim->indexOf ("ceiling_db"), (float) ceiling);
        auto probe = tmp.getChildFile ("target.wav");
        Measure m;
        bool capped = false;
        double eased = 0;
        // the tries work on a stand-in (the mix rendered once, for every target of this export): only the mastering
        // chain runs each time, not every stem again. A target at another sample rate is rendered whole.
        const bool standIn = std::abs (rate - session.sessionRate()) < 1.0;
        try
        {
            if (standIn) freezeMix (true);
            for (int round = 0; round < 6; ++round)
            {
                bool ok;
                rendering = true;
                if (proxy != nullptr) { proxy->setMute (false); ok = session.renderTrack (*proxy, probe, 32, {}, true); proxy->setMute (true); }
                else ok = session.renderMix (probe, 32, {}, rate);
                rendering = false;
                if (! ok) throw CommandError ("the master couldn't be rendered");
                m = analysis::measureFile (probe);
                if (! m.ok) throw CommandError ("the master is too short or silent");
                const bool loudOk = std::abs (m.lufs - t.lufs) <= 0.3, peakOk = m.truePeakDb <= t.peakDb + 0.02;
                if (loudOk && peakOk) break;
                // quieter: less limiter gain (about dB for dB); louder: more, never past what limits cleanly
                const double maxGain = ceiling - clipCeil + maxLimiting;
                if (t.lufs < m.lufs && ! (! peakOk && loudOk))
                {   // a quieter target: the last limiter is eased back first, so the master keeps more of its dynamics and
                    // its peaks stay near the target's; only what's left after that comes off the output
                    const double down = m.lufs - t.lufs;
                    if (gain > 0.05)
                    {
                        const double g2 = juce::jmax (0.0, gain - down);
                        eased += gain - g2; gain = g2;
                        lim->setQuietly (lim->indexOf ("gain_db"), (float) gain);
                    }
                    else
                    {
                        outDb = juce::jlimit (-30.0, 0.0, outDb - down);
                        lim->setQuietly (lim->indexOf ("output_db"), (float) outDb);
                    }
                    if (! peakOk) { ceiling = juce::jlimit (-12.0, 0.0, ceiling - (m.truePeakDb - t.peakDb) - 0.05); lim->setQuietly (lim->indexOf ("ceiling_db"), (float) ceiling); }
                    continue;
                }
                double next = gain + (t.lufs - m.lufs) / (t.lufs < m.lufs ? 1.0 : 0.8);
                if (next > maxGain) { next = maxGain; capped = true; }
                next = juce::jlimit (0.0, 30.0, next);
                if (! peakOk) ceiling = juce::jlimit (-12.0, 0.0, ceiling - (m.truePeakDb - t.peakDb) - 0.05);
                if (std::abs (next - gain) < 0.05 && peakOk) break;
                gain = next;
                lim->setQuietly (lim->indexOf ("gain_db"), (float) gain);
                lim->setQuietly (lim->indexOf ("ceiling_db"), (float) ceiling);
            }
            unfreezeMix();
        }
        catch (...) { rendering = false; unfreezeMix(); restoreAfterExport(); throw; }
        // the file itself is the real thing (every stem through everything), and what's reported is read from it
        auto out = exportOpts.folder.getChildFile (songName() + " - Master - " + t.fileTag() + ".wav");
        rendering = true;
        const bool wrote = session.renderMix (out, t.bits, {}, rate, t.bits == 16);
        rendering = false;
        if (! wrote) { restoreAfterExport(); throw CommandError ("couldn't write " + out.getFullPathName().toStdString()); }
        if (auto fm = analysis::measureFile (out); fm.ok) m = fm;
        exported.add (out.getFullPathName());
        probe.deleteFile();
        restoreAfterExport();
        summary.add (t.name + ": " + juce::String (m.lufs, 1) + " LUFS, true peak " + juce::String (m.truePeakDb, 1) + " dBFS, "
                     + (t.bits == 32 ? juce::String ("32-bit float") : juce::String (t.bits) + "-bit" + (t.bits == 16 ? " dithered" : ""))
                     + " at " + juce::String (rate / 1000.0, 1) + " kHz: " + out.getFileName()
                     + (eased > 0.2 ? " (the last limiter eased " + juce::String (eased, 1) + " dB for this quieter target)" : juce::String())
                     + (capped && m.lufs < t.lufs - 0.3 ? " (short of " + juce::String (t.lufs, 0) + " LUFS: any louder would crunch)" : juce::String()));
        stepDone();
    }
    void exportFinish()
    {
        restoreAfterExport();
        summary.add ("Exported " + juce::String (exported.size()) + " file" + (exported.size() == 1 ? "" : "s") + " to " + exportOpts.folder.getFullPathName());
        say ("Exported");
    }

    static bool readWav (const juce::File& f, juce::AudioBuffer<float>& b, double& sr)
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
        if (r == nullptr) return false;
        b.setSize ((int) juce::jmax (1u, r->numChannels), (int) r->lengthInSamples);
        r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
        sr = r->sampleRate;
        return true;
    }
    static bool writeWav (const juce::File& f, const juce::AudioBuffer<float>& b, double sr, int bits, bool)
    {
        f.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
        if (os == nullptr) return false;
        auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (b.getNumChannels()).withBitsPerSample (bits));
        if (w == nullptr) return false;
        return w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
};
} // namespace cdd

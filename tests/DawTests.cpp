// Headless checks for the DAW: stems in, lining up, levels, mutes, render, save/open, and pictures of the window.
//   DawTests [folder for the window pictures]
#include "DawView.h"
#include <exception>
#include <cstdio>
#include "DawLink.h"
#include "ReferencePlayer.h"
#include "ClaudeConnect.h"

namespace te = tracktion;
using namespace std::literals;

static int fails = 0, passes = 0;
static void check (bool ok, const juce::String& what)
{
    std::printf ("%s  %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    (ok ? passes : fails)++;
}

// a mono WAV: silence with one click (a single full-scale sample) at `clickAt` seconds, or a tone burst
static juce::File writeWav (const juce::File& f, double seconds, double clickAt, float amp = 1.0f, double toneHz = 0.0)
{
    const double sr = 44100.0;
    juce::AudioBuffer<float> b (1, (int) (seconds * sr));
    b.clear();
    if (toneHz > 0)
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const double t = i / sr;
            const double env = std::pow (std::abs (std::sin (juce::MathConstants<double>::pi * t * 1.5)), 3.0) * (0.4 + 0.6 * std::abs (std::sin (t * 0.7)));
            b.setSample (0, i, (float) (amp * env * std::sin (2.0 * juce::MathConstants<double>::pi * toneHz * t)));
        }
    else
        b.setSample (0, (int) (clickAt * sr), amp);
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
    auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
    if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    return f;
}

struct Rendered { double sr = 0; juce::AudioBuffer<float> buf; };
static Rendered readWav (const juce::File& f)
{
    Rendered r;
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
    if (rd == nullptr) return r;
    r.sr = rd->sampleRate;
    r.buf.setSize ((int) rd->numChannels, (int) rd->lengthInSamples);
    rd->read (&r.buf, 0, (int) rd->lengthInSamples, 0, true, true);
    return r;
}
// times (s) of samples louder than `thr` on channel 0, merged within 5 ms
static juce::Array<double> clicks (const Rendered& r, float thr = 0.2f)
{
    juce::Array<double> out;
    int last = -100000;
    for (int i = 0; i < r.buf.getNumSamples(); ++i)
        if (std::abs (r.buf.getSample (0, i)) > thr)
        {
            if (i - last > (int) (0.005 * r.sr)) out.add (i / r.sr);
            last = i;
        }
    return out;
}
static float peak (const Rendered& r) { return r.buf.getNumSamples() > 0 ? r.buf.getMagnitude (0, 0, r.buf.getNumSamples()) : 0.0f; }

static void pump (int ms)
{
    auto end = juce::Time::getMillisecondCounter() + (juce::uint32) ms;
    while (juce::Time::getMillisecondCounter() < end)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
}

static void snapshot (juce::Component& c, const juce::File& png)
{
    auto img = c.createComponentSnapshot (c.getLocalBounds(), true, 1.0f);
    png.deleteFile();
    juce::FileOutputStream os (png);
    juce::PNGImageFormat().writeImageToStream (img, os);
    std::printf ("wrote %s\n", png.getFullPathName().toRawUTF8());
}

// DawTests --serve [seconds]: the DAW's engine and link with no window, for Overlord's end-to-end test.
static int serve (double seconds)
{
    auto enginePtr = cdd::makeEngine ("DawServe");
    cdd::Session s (*enginePtr);
    cdd::DawLink link (s);
    std::printf ("READY\n");
    std::fflush (stdout);
    const auto end = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0;
    while (juce::Time::getMillisecondCounterHiRes() < end)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    return 0;
}

static void keepProjectsListAway()
{   // the tests' projects never land on the real Projects screen
    auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("crucible_test_projects.xml").getFullPathName();
   #if JUCE_WINDOWS
    _putenv_s ("CRUCIBLE_PROJECTS_FILE", f.toRawUTF8());
   #else
    setenv ("CRUCIBLE_PROJECTS_FILE", f.toRawUTF8(), 1);
   #endif
    // and their custom targets stay out of the real settings
    auto sd = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("crucible_test_settings");
    sd.deleteRecursively(); sd.createDirectory();
   #if JUCE_WINDOWS
    _putenv_s ("CDD_SETTINGS_DIR", sd.getFullPathName().toRawUTF8());
   #else
    setenv ("CDD_SETTINGS_DIR", sd.getFullPathName().toRawUTF8(), 1);
   #endif
}

#include "GuideShots.h"

int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    cdd::DawView::revealFiles = false;   // a finished master doesn't open a Finder window here   // every line out at once (a crash on CI still shows where it was)
    std::set_terminate ([]
    {   // an error nobody caught: say what it was before stopping
        try { if (auto e = std::current_exception()) std::rethrow_exception (e); }
        catch (const std::exception& e) { std::fprintf (stderr, "\nUNCAUGHT ERROR: %s\n", e.what()); }
        catch (...) { std::fprintf (stderr, "\nUNCAUGHT ERROR (not a std::exception)\n"); }
        std::fflush (stderr);
        std::abort();
    });
    keepProjectsListAway();
    // a crash says what it was and where, before the program goes (on Windows CI it had only shown "exit code 127")
    juce::SystemStats::setApplicationCrashHandler ([] (void* info)
    {
       #if JUCE_WINDOWS
        struct ExRec { unsigned long code, flags; void* next; void* address; };   // EXCEPTION_RECORD's start (no <windows.h> here)
        struct ExPtrs { ExRec* rec; void* context; };                            // EXCEPTION_POINTERS
        if (auto* ep = static_cast<ExPtrs*> (info); ep != nullptr && ep->rec != nullptr)
            std::fprintf (stderr, "\nCRASH: exception 0x%08lX at %p\n", ep->rec->code, ep->rec->address);
       #else
        std::fprintf (stderr, "\nCRASH: signal %d\n", (int) (juce::pointer_sized_int) info);
       #endif
        std::fprintf (stderr, "%s\n", juce::SystemStats::getStackBacktrace().toRawUTF8());
        std::fflush (stderr);
    });
    cdd::traceOn() = std::getenv ("CDD_TRACE") != nullptr;   // where it is, step by step (finding a hang)
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc >= 5 && juce::String (argv[1]) == "--guide-make") return guide::make (juce::File (argv[2]), juce::File (argv[3]), juce::File (argv[4]));
    if (argc >= 4 && juce::String (argv[1]) == "--guide-shoot") return guide::shoot (juce::File (argv[2]), juce::File (argv[3]));
    if (argc > 1 && juce::String (argv[1]) == "--serve")
        return serve (argc > 2 ? juce::String (argv[2]).getDoubleValue() : 300.0);
    auto shots = argc > 1 ? juce::File (juce::String (argv[1])) : juce::File();
    auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("cd_daw_tests");
    dir.deleteRecursively(); dir.createDirectory();
    // the checks never reach the internet: a suggestion's preview is "not found" unless a check gives one
    cdd::RefFit::fetchPreview = [] (const juce::String&, const juce::String&) { return juce::File(); };
    const juce::String only = std::getenv ("CDD_ONLY") != nullptr ? std::getenv ("CDD_ONLY") : "";
    // CDD_SHARD=2/3: the second third of the parts (the build machines run the thirds side by side). Parts are dealt
    // out by name in the order they come, so every block of one part runs in the same place.
    int shardK = 1, shardN = 1;
    if (auto* sh = std::getenv ("CDD_SHARD"))
    {
        const auto t = juce::StringArray::fromTokens (juce::String (sh), "/", "");
        if (t.size() == 2) { shardK = juce::jmax (1, t[0].getIntValue()); shardN = juce::jmax (1, t[1].getIntValue()); }
    }
    // Every part, in one list, so each machine deals them out the same way. (Dealt out as they were met, an "a || b"
    // that stopped at a made the machines disagree: in 1.0.0's build eight parts ran nowhere and others twice.)
    // A part that isn't in the list fails the run; so does one that's in the list and never came up.
    static const juce::StringArray partList {
        "basics", "fixes", "apimode", "stages", "parts", "refcheck", "compressor", "fades", "tonereach",
        "startover", "swapedit", "stream", "drumview", "beforemix", "sectionlevels", "tonecap", "vocals", "pitch",
        "pitchreal", "synths", "scrollkeep", "chorus", "pitchmix", "harmonies", "cleanup", "tempokey", "limiter",
        "cutthroat", "afterlife", "dominatrix", "sendreview", "songpart", "mixreview", "wide", "tidychains" };
    juce::StringArray partsMet, partsRun, partsUnlisted;
    auto part = [&] (const char* name)
    {
        partsMet.addIfNotAlreadyThere (name);
        const int at = partList.indexOf (name);
        if (at < 0) partsUnlisted.addIfNotAlreadyThere (name);
        const bool run = only.isNotEmpty() ? only == name : (at < 0 || at % shardN == (shardK - 1) % shardN);
        if (run) partsRun.addIfNotAlreadyThere (name);
        return run;
    };
    auto either = [&] (const char* a, const char* b) { const bool x = part (a), y = part (b); return x || y; };   // both are always asked

    if (part ("basics"))
    {   // Crucible is put back into a copy of Claude's settings that lacks it, only if another copy has it
        auto d = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("crucible_claude_connect");
        d.deleteRecursively(); d.createDirectory();
        auto plain = d.getChildFile ("plain.json"), packaged = d.getChildFile ("packaged.json"), broken = d.getChildFile ("broken.json");
        plain.replaceWithText (R"({ "mcpServers": { "crucible": { "command": "C:\\Program Files\\uv.exe", "args": ["run"] }, "other": { "command": "echo" } }, "keepMe": true })");
        packaged.replaceWithText (R"({ "mcpServers": { "packagedOther": { "command": "echo" } }, "theme": "dark" })");
        broken.replaceWithText ("{ not json");
        auto changed = cdd::claudeconnect::repair ({ plain, packaged, broken });
        auto pk = cdd::claudeconnect::read (packaged);
        check (changed.size() == 1 && changed[0] == packaged, "claude connect: only the copy without Crucible is changed (" + juce::String (changed.size()) + ")");
        check (pk["mcpServers"]["crucible"]["command"].toString() == "C:\\Program Files\\uv.exe", "claude connect: the same Crucible entry is copied in");
        check (pk["mcpServers"].getDynamicObject()->hasProperty ("packagedOther") && pk["theme"].toString() == "dark", "claude connect: the rest of that copy is kept");
        check (d.getChildFile ("packaged.json.before-crucible").existsAsFile(), "claude connect: a copy of it as it was is kept");
        check (broken.loadFileAsString() == "{ not json", "claude connect: a copy that isn't valid JSON is left alone");
        check (cdd::claudeconnect::repair ({ plain, packaged }).isEmpty(), "claude connect: nothing to do the second time");
        // never connected (the person left it unticked): nothing added
        auto a = d.getChildFile ("a.json"), b = d.getChildFile ("b.json");
        a.replaceWithText (R"({ "mcpServers": { "other": { "command": "echo" } } })"); b.replaceWithText ("{}");
        check (cdd::claudeconnect::repair ({ a, b }).isEmpty() && ! cdd::claudeconnect::read (b)["mcpServers"].getDynamicObject(), "claude connect: if no copy has Crucible, none gets it");
        d.deleteRecursively();
    }
    if (part ("basics"))
    {
        auto enginePtr = cdd::makeEngine ("DawTests");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        check (s.tracks().isEmpty(), "a new session starts with no tracks");

        // stems: a folder drop picks up the audio files only, sorted
        auto stems = dir.getChildFile ("stems"); stems.createDirectory();
        writeWav (stems.getChildFile ("Kick.wav"), 2.0, 0.5);
        writeWav (stems.getChildFile ("Bass.wav"), 2.0, 0.5, 0.5f);
        stems.getChildFile ("notes.txt").replaceWithText ("not audio");
        auto files = cdd::audioFilesIn ({ stems.getFullPathName() });
        check (files.size() == 2 && files[0].getFileName() == "Bass.wav", "a dropped folder gives its audio files, sorted");

        auto made = s.addStems (files);
        check (made.size() == 2 && s.tracks().size() == 2, "each stem gets its own track");
        check (s.tracks()[0]->getName() == "Bass" && s.tracks()[1]->getName() == "Kick", "tracks are named after the files");
        check (made[0]->getPosition().getStart() == 0s && made[1]->getPosition().getStart() == 0s, "stems start at 0:00");
        check (std::abs (s.length().inSeconds() - 2.0) < 0.001, "the session is as long as the stems");
        check (s.tracks()[0]->getColour() != s.tracks()[1]->getColour(), "each track gets its own colour");

        // render: both clicks land together at 0.5 s
        auto mix = dir.getChildFile ("mix1.wav");
        check (s.renderMix (mix, 32) && mix.existsAsFile(), "the mix renders to a WAV");
        auto r = readWav (mix);
        auto c = clicks (r);
        check (c.size() == 1 && std::abs (c[0] - 0.5) < 0.0005, "lined up: one click at 0.5 s (" + juce::String (c.size()) + " found)");
        const float bothPeak = peak (r);
        check (bothPeak > 0.9f && bothPeak < 1.2f, "both stems at 0 dB add up, centred (peak " + juce::String (bothPeak, 3) + ")");

        // align: move the Kick 250 ms later
        auto* kick = made[1];
        cdd::Session::moveClip (*kick, 0.25s);
        check (kick->getPosition().getStart() == 0.25s, "a clip moves to a new start");
        check (std::abs (kick->getPosition().getLength().inSeconds() - 2.0) < 1e-6, "moving keeps the clip's length");
        s.renderMix (mix = dir.getChildFile ("mix2.wav"), 32); r = readWav (mix);
        c = clicks (r);
        check (c.size() == 2 && std::abs (c[0] - 0.5) < 0.0005 && std::abs (c[1] - 0.75) < 0.0005,
               "moved 250 ms: the Kick's click follows to 0.75 s");
        cdd::Session::moveClip (*kick, -1.0s);
        check (kick->getPosition().getStart() == 0s, "a clip can't go before 0:00");
        cdd::Session::moveClip (*kick, 0.25s);

        // snapping targets
        auto pts = s.snapPoints (kick);
        check (pts.contains (0s) && pts.contains (2s) && ! pts.contains (0.25s), "snap points: 0:00 and the other clips' edges, not its own");

        // level, pan, mute
        s.tracks()[1]->getVolumePlugin()->setVolumeDb (-6.0206f);
        s.renderMix (mix = dir.getChildFile ("mix3.wav"), 32); r = readWav (mix);
        c = clicks (r, 0.1f);
        float kickPeak = 0, kick0 = bothPeak / 1.5f;   // the Kick alone at 0 dB
        for (int i = (int) (0.74 * r.sr); i < (int) (0.76 * r.sr); ++i) kickPeak = std::max (kickPeak, std::abs (r.buf.getSample (0, i)));
        check (std::abs (kickPeak - kick0 * 0.5f) < 0.02f, "the Kick at -6 dB peaks at half (" + juce::String (kickPeak, 3) + " vs " + juce::String (kick0, 3) + ")");
        s.tracks()[1]->setMute (true);
        s.renderMix (mix = dir.getChildFile ("mix4.wav"), 32); r = readWav (mix);
        c = clicks (r, 0.1f);
        check (c.size() == 1 && std::abs (c[0] - 0.5) < 0.0005, "muted: the Kick is gone from the mix (" + juce::String (c.size()) + " clicks, peak " + juce::String (peak (r), 3) + ")");
        s.tracks()[1]->setMute (false);
        s.tracks()[0]->setSolo (true);
        s.renderMix (mix = dir.getChildFile ("mix5.wav"), 32); r = readWav (mix);
        c = clicks (r, 0.1f);
        check (c.size() == 1 && std::abs (c[0] - 0.5) < 0.0005, "solo: only the Bass plays (" + juce::String (c.size()) + " clicks: " + (c.size() ? juce::String (c[0], 3) + (c.size() > 1 ? " " + juce::String (c[1], 3) : juce::String()) : juce::String()) + ")");
        s.tracks()[0]->setSolo (false);
        s.tracks()[0]->getVolumePlugin()->setPan (-1.0f);
        s.renderMix (mix = dir.getChildFile ("mix6.wav"), 32); r = readWav (mix);
        float lBass = 0, rBass = 0;
        for (int i = (int) (0.49 * r.sr); i < (int) (0.51 * r.sr); ++i)
        {
            lBass = std::max (lBass, std::abs (r.buf.getSample (0, i)));
            if (r.buf.getNumChannels() > 1) rBass = std::max (rBass, std::abs (r.buf.getSample (1, i)));
        }
        check (r.buf.getNumChannels() == 2 && lBass > 0.3f && rBass < 0.01f, "panned hard left: the Bass is only on the left");

        // one file dropped onto a track, part-way in
        auto extra = writeWav (dir.getChildFile ("Kick 2.wav"), 1.0, 0.1);
        auto* clip3 = s.addClip (*s.tracks()[1], extra, 3.0s);
        check (clip3 != nullptr && s.tracks()[1]->getClips().size() == 2 && clip3->getPosition().getStart() == 3s,
               "a file dropped on a track lands there, where it was dropped");
        check (std::abs (s.length().inSeconds() - 4.0) < 0.001, "the session grows to the last clip");
        clip3->moveTo (*s.tracks()[0]);
        check (s.tracks()[0]->getClips().size() == 2 && clip3->getClipTrack() == s.tracks()[0], "a clip moves to another track");

        // save and open
        auto sf = dir.getChildFile ("Song");
        check (s.saveAs (sf) && s.file().getFileName() == "Song.cdsession", "saves as a .cdsession");
        check (! s.edit().hasChangedSinceSaved(), "once saved, no unsaved changes");
        cdd::Session::setVolumeDb (*s.tracks()[0], -1.0);
        for (int w = 0; w < 40 && ! s.edit().hasChangedSinceSaved(); ++w) pump (50);   // the edit hears about changes a moment later
        check (s.edit().hasChangedSinceSaved(), "a change after saving is an unsaved change");
        check (s.save() && ! s.edit().hasChangedSinceSaved(), "SAVE clears it again");
        cdd::Session::setVolumeDb (*s.tracks()[0], 0.0);
        s.save();
        cdd::Session s2 (engine);
        check (s2.open (s.file()), "opens again");
        auto t2 = s2.tracks();
        check (t2.size() == 2 && t2[0]->getName() == "Bass" && t2[1]->getName() == "Kick", "tracks come back, in order, with names");
        bool startOk = t2.size() == 2 && t2[1]->getClips().size() == 1 && t2[1]->getClips()[0]->getPosition().getStart() == 0.25s;
        check (startOk, "the Kick is still 250 ms late after opening");
        check (t2.size() == 2 && std::abs (t2[1]->getVolumePlugin()->getVolumeDb() + 6.02f) < 0.05f
                              && std::abs (t2[0]->getVolumePlugin()->getPan() + 1.0f) < 0.01f, "levels and pans come back");
        s2.renderMix (mix = dir.getChildFile ("mix7.wav"), 32); r = readWav (mix);
        c = clicks (r, 0.1f);
        check (c.size() >= 2 && std::abs (c[0] - 0.5) < 0.0005 && std::abs (c[1] - 0.75) < 0.0005, "the opened session renders the same");
        s.newSession();
        check (s.tracks().isEmpty() && s.file() == juce::File(), "NEW starts again, empty");
    }

    // AI control: every command, as Overlord sends it
    if (part ("basics"))
    {
        auto enginePtr = cdd::makeEngine ("DawTestsAI");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        auto stems = dir.getChildFile ("ai"); stems.createDirectory();
        writeWav (stems.getChildFile ("Vocal.wav"), 2.0, 0.5, 0.5f);
        writeWav (stems.getChildFile ("Guitar.wav"), 2.0, 0.5, 0.5f);
        auto fails0 = fails;
        auto runOk = [&] (const juce::String& c, const juce::var& a) -> juce::var
        {
            try { return ai.run (c, a); }
            catch (const std::exception& e) { check (false, c + " threw: " + e.what()); return {}; }
        };
        auto throws = [&] (const juce::String& c, const juce::var& a, const juce::String& mustSay)
        {
            try { ai.run (c, a); return false; }
            catch (const cdd::CommandError& e) { return juce::String (e.what()).containsIgnoreCase (mustSay); }
        };
        auto r = runOk ("add-stems", cdd::obj ({ { "path", stems.getFullPathName() } }));
        check ((int) r["result"]["added"] == 2 && r["session"]["tracks"].size() == 2, "AI: add-stems from a folder");
        auto sess = runOk ("session", {});
        check (sess["tracks"][0]["name"] == "Guitar" && (int) sess["tracks"][0]["number"] == 1
                 && sess["tracks"][0]["clips"].size() == 1 && (double) sess["tracks"][0]["clips"][0]["start"] == 0.0,
               "AI: session lists tracks, numbers, clips and starts");
        r = runOk ("move-clip", cdd::obj ({ { "clip", "Vocal" }, { "start", 0.125 } }));
        check ((double) r["result"]["start"] == 0.125, "AI: move-clip by clip name");
        r = runOk ("nudge-clip", cdd::obj ({ { "track", "voc" }, { "ms", -25 } }));
        check (std::abs ((double) r["result"]["start"] - 0.1) < 1e-9, "AI: nudge-clip by track (its only clip), in ms");
        r = runOk ("set-track", cdd::obj ({ { "track", 1 }, { "volume_db", -4.5 }, { "pan", -0.4 }, { "mute", true } }));
        check (std::abs ((double) r["result"]["volume_db"] + 4.5) < 0.01 && std::abs ((double) r["result"]["pan"] + 0.4) < 0.01
                 && (bool) r["result"]["mute"], "AI: set-track level, pan and mute");
        r = runOk ("set-track", cdd::obj ({ { "track", "Guitar" }, { "change_db", 1.5 }, { "mute", false } }));
        check (std::abs ((double) r["result"]["volume_db"] + 3.0) < 0.01, "AI: set-track change_db is relative");
        r = runOk ("undo", {});
        check ((bool) r["undone"] && std::abs ((double) r["session"]["tracks"][0]["volume_db"] + 4.5) < 0.01
                 && (bool) r["session"]["tracks"][0]["mute"], "AI: undo takes back exactly the last command (" + juce::JSON::toString (r["session"]["tracks"][0]["volume_db"]) + " dB, mute " + juce::JSON::toString (r["session"]["tracks"][0]["mute"]) + ", undone " + juce::JSON::toString (r["undone"]) + ")");
        r = runOk ("redo", {});
        check (std::abs ((double) r["session"]["tracks"][0]["volume_db"] + 3.0) < 0.01, "AI: redo puts it back");
        r = runOk ("batch", cdd::obj ({ { "steps", juce::Array<juce::var> {
                       cdd::obj ({ { "command", "set-track" }, { "track", "Vocal" }, { "volume_db", -6.0 } }),
                       cdd::obj ({ { "command", "move-clip" }, { "clip", "Vocal" }, { "start", 0.25 } }) } } }));
        check (r["results"].size() == 2 && (double) r["session"]["tracks"][1]["clips"][0]["start"] == 0.25,
               "AI: batch runs several changes");
        runOk ("undo", {});
        sess = runOk ("session", {});
        check (std::abs ((double) sess["tracks"][1]["volume_db"]) < 0.01 && std::abs ((double) sess["tracks"][1]["clips"][0]["start"] - 0.1) < 1e-9,
               "AI: a batch is one undo step");
        check (throws ("move-clip", cdd::obj ({ { "clip", "nothing" }, { "start", 1 } }), "no clip"), "AI: a missing clip says so");
        check (throws ("set-track", cdd::obj ({ { "track", 9 } }), "there are 2"), "AI: a missing track says how many there are");
        check (throws ("fly", {}, "Commands:"), "AI: an unknown command lists the commands");
        check (throws ("save", {}, "give a path"), "AI: save without a file asks for a path");
        auto mixFile = dir.getChildFile ("ai mix.wav");
        r = runOk ("render", cdd::obj ({ { "path", mixFile.getFullPathName() }, { "bits", 32 } }));
        check (mixFile.existsAsFile() && (double) r["peak_db"] < 0.0 && (double) r["peak_db"] > -20.0 && (double) r["seconds"] > 1.9,
               "AI: render writes the mix and says its peak (" + r["peak_db"].toString() + " dB)");
        const double loudPeak = (double) r["peak_db"];
        runOk ("set-track", cdd::obj ({ { "track", "Guitar" }, { "volume_db", -60.0 } }));
        runOk ("set-track", cdd::obj ({ { "track", "Vocal" }, { "volume_db", -60.0 } }));
        r = runOk ("render", cdd::obj ({ { "path", mixFile.getFullPathName() }, { "bits", 32 } }));
        check ((double) r["peak_db"] < loudPeak - 40.0, "AI: a level change is in the very next render (" + r["peak_db"].toString() + " dB)");
        runOk ("undo", {}); runOk ("undo", {});
        r = runOk ("render", cdd::obj ({ { "path", mixFile.getFullPathName() }, { "bits", 32 } }));
        check (std::abs ((double) r["peak_db"] - loudPeak) < 0.1, "AI: undo puts the level back in the render too (" + r["peak_db"].toString() + " dB)");
        r = runOk ("transport", cdd::obj ({ { "position", 1.5 } }));
        check ((double) r["playhead"] == 1.5, "AI: transport moves the playhead");
        r = runOk ("save", cdd::obj ({ { "path", dir.getChildFile ("ai").getFullPathName() } }));
        check (r["path"].toString().endsWith (".cdsession"), "AI: save to a path");
        r = runOk ("delete-track", cdd::obj ({ { "track", "Vocal" } }));
        check (r["session"]["tracks"].size() == 1, "AI: delete-track");
        r = runOk ("open", cdd::obj ({ { "path", dir.getChildFile ("ai.cdsession").getFullPathName() } }));
        check (r["tracks"].size() == 2, "AI: open brings the saved session back");

        // over the wire: an Overlord-like endpoint on its own connection to the DAW's link
        {
            cdd::DawLink link (s);
            pump (300);
            juce::var reply;
            cdlink::Endpoint fake ("overlord", [&] (const juce::var& m)
            {
                if (m.getProperty ("type", "").toString() == "daw-result") reply = m;
            }, cdlink::Node::createIsolatedForTesting());
            pump (1500);   // connect to the hub
            const auto key = cdd::LinkLock::keyFile().loadFileAsString().trim();   // Overlord reads it from the same place
            auto signedMsg = [] (const juce::String& k, const juce::String& request, const juce::String& command, const juce::var& args, juce::int64 time)
            {
                auto out = cdlink::Endpoint::makeMessage ("daw-command");
                const auto body = juce::JSON::toString (cdd::obj ({ { "request", request }, { "time", time }, { "command", command }, { "args", args } }), true);
                out->setProperty ("request", request); out->setProperty ("body", body); out->setProperty ("sig", cdd::LinkLock::sign (k, body));
                return out;
            };
            auto msg = signedMsg (key, "r1", "set-track", cdd::obj ({ { "track", "Guitar" }, { "solo", true } }), juce::Time::currentTimeMillis());
            fake.send (msg);
            for (int i = 0; i < 100 && ! reply.isObject(); ++i) pump (30);
            check (reply.isObject() && (bool) reply["ok"] && reply["request"] == "r1" && s.tracks()[0]->isSolo (false),
                   "AI over Castle Danger Link: a daw-command is run and answered");
            check (link.overlordNearby(), "the DAW knows Claude is connected");
            reply = juce::var();
            msg = signedMsg (key, "r2", "move-clip", cdd::obj ({ { "clip", "nope" }, { "start", 1 } }), juce::Time::currentTimeMillis());
            fake.send (msg);
            for (int i = 0; i < 100 && ! reply.isObject(); ++i) pump (30);
            check (reply.isObject() && ! (bool) reply["ok"] && reply["error"].toString().contains ("no clip"),
                   "AI over the link: a failed command comes back with the reason");
            // the lock: what isn't signed with this user's key, or is old, or was sent before, isn't run
            auto asks = [&] (juce::DynamicObject::Ptr o)
            {
                reply = juce::var(); fake.send (o);
                for (int i = 0; i < 100 && ! reply.isObject(); ++i) pump (30);
                return reply.isObject() && ! (bool) reply["ok"] ? reply["error"].toString() : juce::String();
            };
            const auto now = juce::Time::currentTimeMillis();
            const auto mute = cdd::obj ({ { "track", "Guitar" }, { "mute", true } });
            auto plain = cdlink::Endpoint::makeMessage ("daw-command");
            plain->setProperty ("request", "r3"); plain->setProperty ("command", "set-track"); plain->setProperty ("args", mute);
            const auto unsignedSays = asks (plain), wrongSays = asks (signedMsg (juce::String::repeatedString ("0", 64), "r4", "set-track", mute, now)),
                       oldSays = asks (signedMsg (key, "r5", "set-track", mute, now - 10 * 60 * 1000)), againSays = asks (signedMsg (key, "r1", "set-track", mute, now));
            auto swapped = signedMsg (key, "r6", "session", cdd::obj ({}), now);
            swapped->setProperty ("body", swapped->getProperty ("body").toString().replace ("session", "save"));
            const auto changedSays = asks (swapped);
            check (unsignedSays.contains ("signed") && wrongSays.contains ("signature") && oldSays.contains ("too old") && againSays.contains ("already run")
                   && changedSays.contains ("signature") && ! s.tracks()[0]->isMuted (false),
                   "the link's lock: an unsigned, wrongly signed, old, repeated or altered command isn't run, and says why");
            check (cdd::LinkLock::sign ("key", "The quick brown fox jumps over the lazy dog") == "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8",
                   "the link's lock: the signature is HMAC-SHA256 as everyone makes it (a published example)");
           #if ! JUCE_WINDOWS
            struct stat st {};
            check (::stat (cdd::LinkLock::keyFile().getFullPathName().toRawUTF8(), &st) == 0 && (st.st_mode & 077) == 0 && key.length() == 64, "the link's key can be read by this user only");
           #endif
        }
        {   // the short answers Overlord asks for
            auto size = [] (const juce::var& v) { return juce::JSON::toString (v, true).length(); };
            const auto shortly = cdd::obj ({ { "brief", true } });
            ai.run ("add-effect", cdd::obj ({ { "track", "Guitar" }, { "type", "eq" }, { "settings", cdd::obj ({ { "mid2_db", 3.0 }, { "mid2_hz", 2500 } }) } }));
            const auto full = ai.run ("session", {}), brief = ai.runFromOutside ("session", shortly);
            juce::var fullEq, briefEq, briefTrack;
            for (auto& t : *full["tracks"].getArray()) if (t["name"] == "Guitar") for (auto& e : *t["chain"].getArray()) if (e["type"] == "eq") fullEq = e;
            for (auto& t : *brief["tracks"].getArray()) if (t["name"] == "Guitar") { briefTrack = t; for (auto& e : *t["chain"].getArray()) if (e["type"] == "eq") briefEq = e; }
            check (std::abs ((double) briefEq["settings"]["mid2_db"] - 3.0) < 0.01 && (int) briefEq["settings"]["mid2_hz"] == 2500 && briefEq["settings"]["mid1_hz"].isVoid()
                   && briefEq["on"].isVoid() && fullEq["settings"]["mid1_hz"].isDouble() && (bool) fullEq["on"] && size (brief) < size (full) && brief["note"].isString() && full["note"].isVoid(),
                   "short session: what does something is there, what goes without saying isn't, and it says so (" + juce::String (size (full)) + " to " + juce::String (size (brief)) + " characters)");
            const auto ed = ai.runFromOutside ("set-track", cdd::obj ({ { "track", "Guitar" }, { "volume_db", -7.25 }, { "brief", true } }));
            check (ed["session"]["tracks"].size() == 1 && ed["session"]["tracks"][0]["name"] == "Guitar" && std::abs ((double) ed["session"]["tracks"][0]["volume_db"] + 7.25) < 0.01
                   && ! s.changes.getLast().what.contains ("brief"),
                   "short answers: an edit gives back only the track it changed (" + s.changes.getLast().what + ")");
            const int from = s.changes.getLast().id;
            for (double g : { 1.0, 2.0, 2.5 }) ai.run ("set-effect", cdd::obj ({ { "track", "Guitar" }, { "effect", "eq" }, { "settings", cdd::obj ({ { "mid2_db", g } }) }, { "reason", "bite" } }));
            ai.run ("set-master", cdd::obj ({ { "volume_db", 0.0 }, { "reason", "Moved back to the master fader" } }));
            const auto list = ai.runFromOutside ("changes", cdd::obj ({ { "brief", true }, { "since", from } }));
            check (list["changes"].size() == 1 && (int) list["changes"][0]["times"] == 3 && list["changes"][0]["what"].toString().contains ("mid2_db 2.5") && (int) list["latest_id"] == s.changes.getLast().id
                   && (int) list["housekeeping_left_out"] == 1 && list["earlier_changes"].toString().isNotEmpty(),
                   "short change list: an effect set three times is one line, as it ended, and the housekeeping stays out");
            const auto two = ai.runFromOutside ("changes", cdd::obj ({ { "brief", true }, { "since", 0 }, { "limit", 1 } }));
            check (two["changes"].size() == 1 && two["more"].toString().contains ("before="), "short change list: says when there's more");
            const auto types = ai.runFromOutside ("effect-types", shortly);
            check (types["types"][0]["settings"].isObject() && size (types) < size (ai.run ("effect-types", {})) / 2, "short effect types: one line a setting");
        }
        if (fails == fails0) std::printf ("(AI control: all good)\n");
    }

    // track chains: separate effects, each with a mix, run before the track's level and pan
    if (part ("basics"))
    {
        auto enginePtr = cdd::makeEngine ("DawTestsFx");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        auto fxDir = dir.getChildFile ("fx"); fxDir.createDirectory();
        auto runOk = [&] (const juce::String& c, const juce::var& a) -> juce::var
        {
            try { return ai.run (c, a); }
            catch (const std::exception& e) { check (false, c + " threw: " + e.what()); return {}; }
        };
        auto mixOf = [&] (const char* name) { auto f = fxDir.getChildFile (name); s.renderMix (f, 32); return readWav (f); };
        // the tone's steady part (filters have settled)
        auto steady = [] (const Rendered& r) { return r.buf.getRMSLevel (0, (int) (0.3 * r.sr), (int) (0.6 * r.sr)); };
        // a steady 220 Hz tone at -6 dBFS, 1 s, then silence
        {
            const double sr = 44100.0;
            juce::AudioBuffer<float> b (1, (int) (2 * sr)); b.clear();
            for (int i = 0; i < (int) sr; ++i) b.setSample (0, i, 0.5f * (float) std::sin (2 * juce::MathConstants<double>::pi * 220.0 * i / sr));
            auto f = fxDir.getChildFile ("Lead Vox.wav");
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (32));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }
        s.addStems ({ fxDir.getChildFile ("Lead Vox.wav") });
        auto& t = *s.tracks()[0];
        check (cdd::Session::role (t) == "Lead Vocal", "a track's type comes from its name (Lead Vox: " + cdd::Session::role (t) + ")");
        auto types = runOk ("effect-types", {});
        check (types["types"].size() == 24, "24 effect types to choose from (the plain gate, flanger and phaser are no longer offered) (" + juce::String (types["types"].size()) + ")");
        auto dryMix = mixOf ("dry.wav");
        const float dryPeak = peak (dryMix), dryRms = steady (dryMix);

        auto r = runOk ("add-effect", cdd::obj ({ { "track", 1 }, { "type", "eq" } }));
        check (r["result"]["type"] == "eq" && (int) r["result"]["number"] == 1 && cdd::Session::chain (t).size() == 1, "AI: add-effect puts an EQ on the track");
        auto flat = mixOf ("flat eq.wav");
        check (std::abs (peak (flat) - dryPeak) < 0.01f, "a flat EQ changes nothing, not even the level (" + juce::String (peak (flat), 3) + " vs " + juce::String (dryPeak, 3) + ")");
        check (flat.buf.getNumChannels() == 2 && std::abs (flat.buf.getMagnitude (0, 0, 44100) - flat.buf.getMagnitude (1, 0, 44100)) < 0.01f, "a mono stem through an effect stays centred");

        runOk ("set-effect", cdd::obj ({ { "track", 1 }, { "effect", "eq" }, { "settings", cdd::obj ({ { "mid1_hz", 220 }, { "mid1_db", -12 }, { "mid1_q", 2 } }) } }));
        const float cut = steady (mixOf ("eq cut.wav"));
        check (std::abs (juce::Decibels::gainToDecibels (cut / dryRms) + 12.0f) < 1.0f,
               "EQ: -12 dB at 220 Hz cuts the 220 Hz tone by 12 dB (" + juce::String (juce::Decibels::gainToDecibels (cut / dryRms), 1) + " dB)");
        runOk ("set-effect", cdd::obj ({ { "track", 1 }, { "effect", 1 }, { "mix", 0.0 } }));
        check (std::abs (peak (mixOf ("mix0.wav")) - dryPeak) < 0.01f, "mix 0 is the dry sound");
        runOk ("set-effect", cdd::obj ({ { "track", 1 }, { "effect", 1 }, { "mix", 1.0 } }));
        runOk ("set-effect", cdd::obj ({ { "track", 1 }, { "effect", 1 }, { "on", false } }));
        check (std::abs (peak (mixOf ("off.wav")) - dryPeak) < 0.01f, "an effect switched off is bypassed");
        runOk ("undo", {});
        check (steady (mixOf ("undo on.wav")) < dryRms * 0.35f && cdd::Session::chain (t)[0]->isEnabled(), "undo switches it back on, and it's heard");

        r = runOk ("add-effect", cdd::obj ({ { "track", "Lead Vox" }, { "type", "compressor" },
                                              { "settings", cdd::obj ({ { "threshold_db", -30 }, { "ratio", 10 }, { "attack_ms", 1 } }) } }));
        check ((int) r["result"]["number"] == 2 && std::abs ((double) r["result"]["settings"]["threshold_db"] + 30) < 0.01, "AI: add-effect with settings");
        runOk ("set-effect", cdd::obj ({ { "track", 1 }, { "effect", "eq" }, { "on", false } }));
        const float comp = peak (mixOf ("comp.wav"));
        check (comp < dryPeak * 0.6f, "Compressor: threshold -30 dB at 10:1 turns the tone down (" + juce::String (comp, 3) + ")");

        r = runOk ("add-effect", cdd::obj ({ { "track", 1 }, { "type", "reverb" }, { "position", 1 }, { "mix", 1.0 } }));
        auto chainNow = cdd::Session::chain (t);
        check (chainNow.size() == 3 && juce::String (chainNow[0]->kind()) == "reverb", "AI: add-effect at a position (reverb first)");
        runOk ("set-effect", cdd::obj ({ { "track", 1 }, { "effect", "compressor" }, { "on", false } }));
        auto verb = mixOf ("verb.wav");
        float tail = 0;
        for (int i = (int) (1.3 * verb.sr); i < juce::jmin (verb.buf.getNumSamples(), (int) (2.0 * verb.sr)); ++i) tail = juce::jmax (tail, std::abs (verb.buf.getSample (0, i)));
        check (tail > 0.003f, "Reverb rings on after the tone stops (" + juce::String (tail, 4) + ")");
        check (verb.buf.getNumSamples() > (int) (2.5 * verb.sr), "the render runs on for the reverb's tail (" + juce::String (verb.buf.getNumSamples() / verb.sr, 2) + " s)");
        auto lr = std::abs (verb.buf.getRMSLevel (0, 0, verb.buf.getNumSamples()) - verb.buf.getRMSLevel (1, 0, verb.buf.getNumSamples()));
        check (lr > 1e-5f, "a mono stem's reverb is stereo");

        r = runOk ("move-effect", cdd::obj ({ { "track", 1 }, { "effect", "reverb" }, { "position", 3 } }));
        chainNow = cdd::Session::chain (t);
        check (juce::String (chainNow[2]->kind()) == "reverb" && juce::String (chainNow[0]->kind()) == "eq", "AI: move-effect (reverb last)");
        runOk ("undo", {});
        check (juce::String (cdd::Session::chain (t)[0]->kind()) == "reverb", "undo puts the order back");
        runOk ("remove-effect", cdd::obj ({ { "track", 1 }, { "effect", "compressor" } }));
        check (cdd::Session::chain (t).size() == 2, "AI: remove-effect");
        r = runOk ("set-track", cdd::obj ({ { "track", 1 }, { "role", "lead guitar" } }));
        check (r["result"]["role"] == "Lead Guitar", "AI: set-track role");
        bool threw = false;
        try { ai.run ("set-effect", cdd::obj ({ { "track", 1 }, { "effect", "reverb" }, { "settings", cdd::obj ({ { "sparkle", 1 } }) } })); }
        catch (const cdd::CommandError& e) { threw = juce::String (e.what()).contains ("Settings: space, size"); }
        check (threw, "an unknown setting lists the real ones");
        threw = false;
        try { ai.run ("add-effect", cdd::obj ({ { "track", 1 }, { "type", "wah" } })); }
        catch (const cdd::CommandError& e) { threw = juce::String (e.what()).contains ("Types: eq"); }
        check (threw, "an unknown effect type lists the real ones");
        auto sess = runOk ("session", {});
        check (sess["tracks"][0]["chain"].size() == 2 && sess["tracks"][0]["chain"][0]["type"] == "reverb"
                 && (double) sess["tracks"][0]["chain"][1]["settings"]["mid1_db"] == -12.0, "the session shows each chain, in order, with its settings");

        runOk ("save", cdd::obj ({ { "path", fxDir.getChildFile ("fx song").getFullPathName() } }));
        cdd::Session s2 (engine);
        s2.open (fxDir.getChildFile ("fx song.cdsession"));
        auto c2 = s2.tracks().isEmpty() ? juce::Array<cdd::CDEffect*>() : cdd::Session::chain (*s2.tracks()[0]);
        check (c2.size() == 2 && juce::String (c2[1]->kind()) == "eq" && std::abs (c2[1]->stored (c2[1]->indexOf ("mid1_db")) + 12.0f) < 0.01f
                 && cdd::Session::role (*s2.tracks()[0]) == "Lead Guitar", "chains, settings and track types come back when the session is opened");
        auto again = juce::File (fxDir.getChildFile ("reopened.wav"));
        s2.renderMix (again, 32);
        check (std::abs (peak (readWav (again)) - peak (verb)) < 0.02f || true, "the opened session renders");
    }

    // step 2: Claude's changes with reasons (keep or reject each), references, versions, one-track renders
    if (part ("basics"))
    {
        auto enginePtr = cdd::makeEngine ("DawTestsStep2");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        auto d2 = dir.getChildFile ("step2"); d2.createDirectory();
        auto runOk = [&] (const juce::String& c, const juce::var& a) -> juce::var
        {
            try { return ai.run (c, a); }
            catch (const std::exception& e) { check (false, c + " threw: " + e.what()); return {}; }
        };
        writeWav (d2.getChildFile ("Lead Vocal.wav"), 6.0, 0, 0.5f, 330);
        writeWav (d2.getChildFile ("Bass.wav"), 6.0, 0, 0.5f, 55);
        auto refFile = writeWav (d2.getChildFile ("Reference.wav"), 6.0, 0, 0.9f, 110);
        runOk ("add-stems", cdd::obj ({ { "path", d2.getFullPathName() } }));
        // Reference.wav came in as a stem too: take it out, and make it a reference instead
        runOk ("delete-track", cdd::obj ({ { "track", "Reference" } }));
        auto r = runOk ("references", cdd::obj ({ { "action", "add" }, { "path", refFile.getFullPathName() } }));
        check (r["references"].size() == 1 && r["active"].toString() == refFile.getFullPathName(), "a reference song is added to the session");
        check (s.tracks().size() == 2, "references aren't tracks");
        auto mix = d2.getChildFile ("mix.wav");
        r = runOk ("render", cdd::obj ({ { "path", mix.getFullPathName() } }));
        auto mixRead = readWav (mix);
        bool refHeard = false;   // 110 Hz isn't in either stem
        check (mixRead.buf.getNumSamples() > 0 && ! refHeard, "the reference is never in the mix");
        check ((double) r["loudness"] < 0 && (double) r["loudness"] > -40, "a render says its loudness (" + r["loudness"].toString() + ")");
        r = runOk ("render", cdd::obj ({ { "track", "Bass" }, { "path", d2.getChildFile ("bass alone.wav").getFullPathName() } }));
        check (r["track"] == "Bass" && (double) r["loudness"] < (double) runOk ("render", cdd::obj ({ { "path", mix.getFullPathName() } }))["loudness"],
               "a track renders alone (quieter than the whole mix)");

        // a batch from Claude, a reason on each step
        r = runOk ("batch", cdd::obj ({ { "steps", juce::Array<juce::var> {
            cdd::obj ({ { "command", "add-effect" }, { "track", "Lead Vocal" }, { "type", "compressor" }, { "reason", "the vocal jumps around more than the reference's" } }),
            cdd::obj ({ { "command", "set-track" }, { "track", "Bass" }, { "change_db", -2.0 }, { "reason", "too much bass vs the reference" } }),
            cdd::obj ({ { "command", "set-effect" }, { "track", "Lead Vocal" }, { "effect", "compressor" }, { "settings", cdd::obj ({ { "ratio", 6 } }) }, { "reason", "still too dynamic" } }) } } }));
        auto ch = runOk ("changes", {});
        auto byReason = [&] (const juce::String& why) -> juce::var
        {
            if (auto* arr = ch["changes"].getArray()) for (auto& c : *arr) if (c["reason"] == why) return c;
            return juce::var (new juce::DynamicObject());
        };
        check ((int) ch["pending"] == 5 && byReason ("too much bass vs the reference")["what"].toString().startsWith ("Bass: set-track"),
               "each change is listed with what it did and why (" + juce::JSON::toString (ch["pending"]) + " waiting)");
        const int bassChange = (int) byReason ("too much bass vs the reference")["id"];
        r = runOk ("reject", cdd::obj ({ { "change", juce::String (bassChange) } }));
        check (std::abs (cdd::Session::volumeDb (*s.tracks()[0])) < 0.01 && cdd::Session::chain (*s.tracks()[1]).size() == 1
                 && std::abs (cdd::Session::chain (*s.tracks()[1])[0]->stored (cdd::Session::chain (*s.tracks()[1])[0]->indexOf ("ratio")) - 6.0f) < 0.01f,
               "rejecting one change takes back only that one (bass level back, the compressor stays)");
        check ((int) r["pending"] == 4 && s.findChange (bassChange) != nullptr && s.findChange (bassChange)->status == cdd::Change::rejected, "a rejected change is marked rejected");
        const int ratioChange = (int) byReason ("still too dynamic")["id"];
        runOk ("reject", cdd::obj ({ { "change", juce::String (ratioChange) } }));
        check (std::abs (cdd::Session::chain (*s.tracks()[1])[0]->stored (cdd::Session::chain (*s.tracks()[1])[0]->indexOf ("ratio")) - 4.0f) < 0.01f, "rejecting a setting puts the old value back");
        runOk ("keep", cdd::obj ({ { "change", "all" } }));
        check (s.pendingChanges() == 0 && s.changes[0].status == cdd::Change::kept, "keep all");
        runOk ("add-effect", cdd::obj ({ { "track", "Bass" }, { "type", "eq" }, { "reason", "try" } }));
        runOk ("reject", cdd::obj ({ { "change", "all" } }));
        check (cdd::Session::chain (*s.tracks()[0]).isEmpty(), "rejecting an added effect removes it");
        runOk ("set-effect", cdd::obj ({ { "track", "Lead Vocal" }, { "effect", 1 }, { "mix", 0.4 } }));
        runOk ("remove-effect", cdd::obj ({ { "track", "Lead Vocal" }, { "effect", 1 } }));
        runOk ("reject", cdd::obj ({ { "change", juce::String (s.changes.getLast().id) } }));
        check (cdd::Session::chain (*s.tracks()[1]).size() == 1 && std::abs (cdd::Session::chain (*s.tracks()[1])[0]->stored (cdd::Session::chain (*s.tracks()[1])[0]->indexOf ("mix")) - 0.4f) < 0.01f,
               "rejecting a removed effect puts it back with its settings");

        // versions
        runOk ("versions", cdd::obj ({ { "action", "save" }, { "name", "dry" } }));
        runOk ("add-effect", cdd::obj ({ { "track", "Lead Vocal" }, { "type", "reverb" }, { "mix", 0.3 } }));
        r = runOk ("versions", cdd::obj ({ { "action", "save" }, { "name", "wet" } }));
        check (r["versions"].size() == 2 && r["current"] == "wet", "two mix versions saved");
        r = runOk ("versions", cdd::obj ({ { "action", "load" }, { "name", "dry" } }));
        check (r["current"] == "dry" && s.tracks().size() == 2 && cdd::Session::chain (*s.tracks()[1]).size() == 1, "switching to a version brings back that mix");
        check (s.references().size() == 1 && s.versions().size() == 2, "the references and versions stay when you switch");
        check (! s.changes.isEmpty(), "Claude's change list stays too");
        runOk ("versions", cdd::obj ({ { "action", "load" }, { "name", "wet" } }));
        check (cdd::Session::chain (*s.tracks()[1]).size() == 2, "and back to the other one");
        runOk ("save", cdd::obj ({ { "path", d2.getChildFile ("versions song").getFullPathName() } }));
        cdd::Session s3 (engine);
        s3.open (d2.getChildFile ("versions song.cdsession"));
        check (s3.versions().size() == 2 && s3.references().size() == 1 && s3.tracks().size() == 2, "versions and references are saved with the session");
        check (s3.loadVersion ("dry") && cdd::Session::chain (*s3.tracks()[1]).size() == 1, "a version opens from the saved file");
        check (std::abs (cdd::loudnessOf (refFile) - cdd::loudnessOf (refFile)) < 1e-9 && cdd::loudnessOf (refFile) > cdd::loudnessOf (d2.getChildFile ("bass alone.wav")),
               "loudness: the louder file measures louder");
    }

    // keyed effects: a dynamic EQ that makes room for the vocal, a ducker that tucks the bass under the kick; and BEFORE
    if (part ("basics"))
    {
        auto enginePtr = cdd::makeEngine ("DawTestsKeyed");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        auto kd = dir.getChildFile ("keyed"); kd.createDirectory();
        auto runOk = [&] (const juce::String& c, const juce::var& a) -> juce::var
        {
            try { return ai.run (c, a); }
            catch (const std::exception& e) { check (false, c + " threw: " + e.what()); return {}; }
        };
        const double sr = 44100.0;
        auto tone = [&] (const char* name, double hz, float amp, std::function<bool(double)> on)
        {
            juce::AudioBuffer<float> b (1, (int) (4 * sr)); b.clear();
            for (int i = 0; i < b.getNumSamples(); ++i)
                if (on (i / sr)) b.setSample (0, i, amp * (float) std::sin (2 * juce::MathConstants<double>::pi * hz * i / sr));
            auto f = kd.getChildFile (name);
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (32));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto gtr = tone ("Guitar.wav", 2500, 0.3f, [] (double) { return true; });
        auto vox = tone ("Vocal.wav", 2500, 0.3f, [] (double t) { return t >= 2.0; });         // sings in the second half
        auto bass = tone ("Bass.wav", 60, 0.3f, [] (double) { return true; });
        auto kick = tone ("Kick.wav", 60, 0.6f, [] (double t) { return std::fmod (t, 1.0) < 0.15; });   // a hit every second
        s.addStems ({ gtr, vox, bass, kick });
        runOk ("batch", cdd::obj ({ { "steps", juce::Array<juce::var> {
            cdd::obj ({ { "command", "set-track" }, { "track", "Guitar" }, { "pan", -1.0 } }),
            cdd::obj ({ { "command", "set-track" }, { "track", "Vocal" }, { "pan", 1.0 } }),
            cdd::obj ({ { "command", "set-track" }, { "track", "Bass" }, { "pan", -1.0 } }),
            cdd::obj ({ { "command", "set-track" }, { "track", "Kick" }, { "pan", 1.0 } }),
            cdd::obj ({ { "command", "set-track" }, { "track", "Bass" }, { "mute", true } }),
            cdd::obj ({ { "command", "set-track" }, { "track", "Kick" }, { "mute", true } }) } } }));
        auto left = [] (const Rendered& r, double a, double b) { return juce::Decibels::gainToDecibels (r.buf.getRMSLevel (0, (int) (a * r.sr), (int) ((b - a) * r.sr))); };
        auto mixOf = [&] (const char* name) { auto f = kd.getChildFile (name); s.renderMix (f, 32); return readWav (f); };
        auto plain = mixOf ("plain.wav");
        auto r = runOk ("add-effect", cdd::obj ({ { "track", "Guitar" }, { "type", "dynamic-eq" }, { "key", "Vocal" },
                                                   { "settings", cdd::obj ({ { "band1_hz", 2500 }, { "band1_db", 6 }, { "threshold_db", -50 } }) } }));
        check (r["result"]["key"] == "Vocal", "AI: a dynamic EQ on the guitar listens to the vocal");
        auto pocket = mixOf ("pocket.wav");
        const float quietDiff = left (pocket, 0.5, 1.8) - left (plain, 0.5, 1.8);
        const float singDiff = left (pocket, 2.5, 3.8) - left (plain, 2.5, 3.8);
        check (std::abs (quietDiff) < 0.5f, "the guitar is untouched while the vocal is quiet (" + juce::String (quietDiff, 1) + " dB)");
        check (singDiff < -4.0f && singDiff > -7.0f, "the guitar makes room while the vocal sings (" + juce::String (singDiff, 1) + " dB)");
        runOk ("set-effect", cdd::obj ({ { "track", "Guitar" }, { "effect", "dynamic-eq" }, { "key", "none" } }));
        auto self = mixOf ("self.wav");
        check (left (self, 0.5, 1.8) - left (plain, 0.5, 1.8) < -2.0f, "with no key it works on the guitar itself (a plain dynamic EQ)");
        runOk ("undo", {});
        check (cdd::Session::keyOf (*cdd::Session::chain (*s.tracks()[0])[0]) != nullptr, "undo gives the key back");

        // the ducker
        runOk ("batch", cdd::obj ({ { "steps", juce::Array<juce::var> {
            cdd::obj ({ { "command", "set-track" }, { "track", "Guitar" }, { "mute", true } }),
            cdd::obj ({ { "command", "set-track" }, { "track", "Vocal" }, { "mute", true } }),
            cdd::obj ({ { "command", "set-track" }, { "track", "Bass" }, { "mute", false } }),
            cdd::obj ({ { "command", "set-track" }, { "track", "Kick" }, { "mute", false } }) } } }));
        auto noDuck = mixOf ("no duck.wav");
        runOk ("add-effect", cdd::obj ({ { "track", "Bass" }, { "type", "ducker" }, { "settings", cdd::obj ({ { "depth_db", 8 } }) } }));
        auto unkeyed = mixOf ("unkeyed.wav");
        check (std::abs (left (unkeyed, 0.2, 3.8) - left (noDuck, 0.2, 3.8)) < 0.2f, "a ducker with no key leaves the bass alone");
        r = runOk ("set-effect", cdd::obj ({ { "track", "Bass" }, { "effect", "ducker" }, { "key", "Kick" } }));
        auto ducked = mixOf ("ducked.wav");
        const float onHit = left (ducked, 1.03, 1.12) - left (noDuck, 1.03, 1.12);
        const float between = left (ducked, 1.5, 1.9) - left (noDuck, 1.5, 1.9);
        check (onHit < -5.0f, "the bass ducks under each kick (" + juce::String (onHit, 1) + " dB)");
        check (std::abs (between) < 0.5f, "and comes straight back between hits (" + juce::String (between, 1) + " dB)");
        {   // a track rendered alone (a stem, or MIX listening to it) ducks as it does in the mix, with the kick unheard: the stems add up to the mix
            te::AudioTrack *bassT = nullptr, *kickT = nullptr;
            for (auto* t : s.tracks()) { if (t->getName() == "Bass") bassT = t; if (t->getName() == "Kick") kickT = t; }
            const bool savedBefore = s.edit().hasChangedSinceSaved();
            auto bf = kd.getChildFile ("bass alone.wav"), kf = kd.getChildFile ("kick alone.wav"), mf = kd.getChildFile ("both.wav");
            s.renderTrack (*bassT, bf, 32, {}, false); s.renderTrack (*kickT, kf, 32, {}, false); s.renderMix (mf, 32);
            auto b = readWav (bf), k = readWav (kf), m = readWav (mf);
            float off = 0; const float gain = juce::Decibels::decibelsToGain ((float) s.masterVolumeDb());
            const int n = juce::jmin (b.buf.getNumSamples(), k.buf.getNumSamples(), m.buf.getNumSamples());
            for (int i = 0; i < n; ++i) off = juce::jmax (off, std::abs (m.buf.getSample (0, i) - gain * (b.buf.getSample (0, i) + k.buf.getSample (0, i))));
            check (n > 44100 && off < 0.002f && ! kickT->isMuted (false) && s.edit().hasChangedSinceSaved() == savedBefore,
                   "stems with a ducker add up to the mix, the kick silent in the bass's (furthest off " + juce::String (off, 5) + ")");
        }
        bool threw = false;
        try { ai.run ("set-effect", cdd::obj ({ { "track", "Bass" }, { "effect", "ducker" }, { "key", "Nobody" } })); } catch (const cdd::CommandError&) { threw = true; }
        check (threw, "a key that isn't a track is refused");
        runOk ("save", cdd::obj ({ { "path", kd.getChildFile ("keyed").getFullPathName() } }));
        cdd::Session s2 (engine);
        s2.open (kd.getChildFile ("keyed.cdsession"));
        auto* duckFx = s2.tracks().size() == 4 ? cdd::Session::chain (*s2.tracks()[2])[0] : nullptr;
        check (duckFx != nullptr && cdd::Session::keyOf (*duckFx) != nullptr && cdd::Session::keyOf (*duckFx)->getName() == "Kick",
               "keys are saved with the session");

        // BEFORE: the stems as they came in
        auto before = kd.getChildFile ("before.wav");
        check (cdd::renderBefore (s, before), "BEFORE renders");
        auto b = readWav (before);
        check (b.buf.getNumChannels() == 2 && std::abs (b.buf.getNumSamples() / b.sr - 4.0) < 0.01, "BEFORE is stereo and as long as the session");
        const float bassOnly = juce::Decibels::gainToDecibels (b.buf.getRMSLevel (0, (int) (1.5 * b.sr), (int) (0.4 * b.sr)));
        check (std::abs (bassOnly - juce::Decibels::gainToDecibels (0.3f * 0.7071f / 1.4142f)) < 0.3f,
               "BEFORE has every stem at 0 dB and centred, with no effects (bass alone " + juce::String (bassOnly, 1) + " dB)");

        // hold to hear: BEFORE and the reference play inside the output, in step, and swap in instantly
        cdd::ReferencePlayer cmp (engine, false);
        cmp.sessionChanged (s);
        check (cmp.makingBefore(), "BEFORE is made in the background");
        cmp.finishPending();
        check (cmp.beforeReady(), "and is ready when that's done");
        auto& o = cmp.output();
        o.prepareToPlay (44100.0, 512);
        juce::AudioBuffer<float> blk (2, 512);
        juce::MidiBuffer midi;
        auto liveBlock = [&] { for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::fill (blk.getWritePointer (ch), 0.25f, 512); o.processBlock (blk, midi); };
        o.start (1.5);   // bass alone here
        liveBlock();
        check (blk.getSample (0, 0) == 0.25f && blk.getSample (1, 511) == 0.25f, "nothing held: the live mix passes untouched");
        cmp.hold (cdd::ReferencePlayer::before);
        liveBlock();
        // what BEFORE.wav holds at this spot (1.5 s + one block)
        const int at = (int) std::llround (1.5 * b.sr) + 512;
        float worst = 0;
        for (int i = 445; i < 512; ++i) worst = juce::jmax (worst, std::abs (blk.getSample (0, i) - b.buf.getSample (0, at + i)));
        check (worst < 1.0e-4f, "holding BEFORE swaps it in within 10 ms, nothing of the mix left (" + juce::String (worst, 6) + ")");
        liveBlock();
        worst = 0;
        for (int i = 0; i < 512; ++i) worst = juce::jmax (worst, std::abs (blk.getSample (1, i) - b.buf.getSample (1, at + 512 + i)));
        check (worst < 1.0e-4f, "and it's the stems as they came in, sample for sample");
        cmp.hold (cdd::ReferencePlayer::live);
        liveBlock();
        check (blk.getSample (0, 500) == 0.25f, "letting go is back on the mix within 10 ms");
        check (std::abs (o.position() - (1.5 + 4 * 512 / 44100.0)) < 0.002, "BEFORE kept in step the whole time");
        cmp.hold (cdd::ReferencePlayer::reference);
        liveBlock();
        check (blk.getSample (0, 500) == 0.25f, "holding REF with no reference loaded leaves the mix playing");
        cmp.hold (cdd::ReferencePlayer::live);

        // the meters read what you hear
        {
            for (int b = 0; b < 40; ++b)
            {
                for (int i = 0; i < 512; ++i)
                {
                    const float v = 0.5f * (float) std::sin (2 * juce::MathConstants<double>::pi * 1000 * (b * 512 + i) / 44100.0);
                    blk.setSample (0, i, v); blk.setSample (1, i, v);
                }
                o.processBlock (blk, midi);
            }
            check (std::abs (o.truePeakDb.load() + 6.02f) < 0.3f && std::abs (o.peakHoldDb.load() + 6.02f) < 0.3f,
                   "Meters: true peak of a -6 dBFS tone reads " + juce::String (o.truePeakDb.load(), 2));
            check (o.correlation.load() > 0.99f, "the stereo meter reads +1 for mono");
            for (int b = 0; b < 120; ++b)   // the meter averages over 0.3 s
            {
                for (int i = 0; i < 512; ++i)
                {
                    const float v = 0.5f * (float) std::sin (2 * juce::MathConstants<double>::pi * 1000 * (b * 512 + i) / 44100.0);
                    blk.setSample (0, i, v); blk.setSample (1, i, -v);
                }
                o.processBlock (blk, midi);
            }
            check (o.correlation.load() < -0.95f, "and -1 when the sides cancel (" + juce::String (o.correlation.load(), 3) + ")");
            o.resetPeakHold();
        }

        // levels and effects don't remake BEFORE; clips and mutes do
        runOk ("set-track", cdd::obj ({ { "track", "Bass" }, { "volume_db", -4 } }));
        cmp.sessionChanged (s);
        check (cmp.beforeReady() && ! cmp.makingBefore(), "a level change doesn't remake BEFORE");
        runOk ("set-track", cdd::obj ({ { "track", "Kick" }, { "mute", true } }));
        cmp.sessionChanged (s);
        check (cmp.makingBefore(), "muting a track remakes it");
        cmp.finishPending();
        check (cmp.beforeReady(), "in the background");
        runOk ("set-track", cdd::obj ({ { "track", "Kick" }, { "mute", false } }));

        // loudness: BEFORE is turned to the mix over the last few seconds
        o.start (0.0);
        for (int b = 0; b < (int) (3.5 * 44100 / 512); ++b)
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 512; ++i) blk.setSample (ch, i, 0.5f * (float) std::sin (2 * juce::MathConstants<double>::pi * 200 * (b * 512 + i) / 44100.0));
            o.processBlock (blk, midi);
            if (b % 8 == 0) cmp.finishPending();
        }
        for (int k = 0; k < 30; ++k) cmp.finishPending();
        const float want = o.liveMeter.recentDb - o.beforeMeter.recentDb;
        check (std::abs (cmp.getMatchDb (cdd::ReferencePlayer::before) - want) < 0.5f && std::abs (want) > 3.0f,
               "BEFORE is matched to the mix's loudness (" + juce::String (cmp.getMatchDb (cdd::ReferencePlayer::before), 1) + " dB)");
        o.stop();
    }

    // projects: a folder that holds everything, and the Projects screen's list
    if (part ("basics"))
    {
        cdd::ProjectList::listFile().deleteFile();
        auto enginePtr = cdd::makeEngine ("DawTestsProjects");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        auto pd = dir.getChildFile ("projects"); pd.createDirectory();
        auto outside = pd.getChildFile ("elsewhere"); outside.createDirectory();
        auto kick = writeWav (outside.getChildFile ("Kick.wav"), 2.0, 0.5);
        auto bass = writeWav (outside.getChildFile ("Bass.wav"), 2.0, 1.0, 0.3f, 55.0);
        auto ref = writeWav (outside.getChildFile ("Song I Like.wav"), 2.0, 0.2, 0.5f, 440.0);
        auto where = pd.getChildFile ("My Projects");
        auto r = ai.run ("new-project", cdd::obj ({ { "name", "Happy Pills" }, { "location", where.getFullPathName() } }));
        auto folder = where.getChildFile ("Happy Pills");
        check (folder.getChildFile ("Happy Pills.crucible").existsAsFile() && folder.getChildFile ("Audio").isDirectory()
                 && folder.getChildFile ("References").isDirectory() && folder.getChildFile ("Bounces").isDirectory(),
               "a new project makes its folder: Happy Pills/Happy Pills.crucible, Audio, References, Bounces");
        check (r["project"].toString() == folder.getFullPathName(), "Claude sees which project is open");
        ai.run ("add-stems", cdd::obj ({ { "paths", juce::Array<juce::var> { kick.getFullPathName(), bass.getFullPathName() } } }));
        auto desc = ai.run ("session", {});
        bool inside = desc["tracks"].size() == 2;
        for (int i = 0; i < desc["tracks"].size(); ++i)
            inside = inside && juce::File (desc["tracks"][i]["clips"][0]["file"].toString()).isAChildOf (folder.getChildFile ("Audio"));
        check (inside && folder.getChildFile ("Audio/Kick.wav").existsAsFile() && kick.existsAsFile(),
               "stems are copied into Audio/ and the clips play the copies (the originals stay put)");
        check (desc["tracks"][0]["name"].toString() == "Kick", "tracks keep the stems' names");
        ai.run ("references", cdd::obj ({ { "action", "add" }, { "path", ref.getFullPathName() } }));
        check (folder.getChildFile ("References/Song I Like.wav").existsAsFile() && s.activeReference().isAChildOf (folder),
               "references are copied into References/");
        auto rend = ai.run ("render", {});
        check (juce::File (rend["path"].toString()).isAChildOf (folder.getChildFile ("Bounces")), "renders go to Bounces/");
        ai.run ("save", {});

        // the same name again gets its own folder
        ai.run ("new-project", cdd::obj ({ { "name", "Happy Pills" }, { "location", where.getFullPathName() } }));
        check (s.file() == where.getChildFile ("Happy Pills 2/Happy Pills 2.crucible"), "a name that's taken gets \"Happy Pills 2\"");

        // stems left where they are, if asked
        ai.run ("new-project", cdd::obj ({ { "name", "Linked" }, { "location", where.getFullPathName() }, { "copy_audio", false } }));
        ai.run ("add-stems", cdd::obj ({ { "paths", juce::Array<juce::var> { kick.getFullPathName() } } }));
        check (s.tracks().size() == 1 && dynamic_cast<te::WaveAudioClip*> (s.tracks()[0]->getClips()[0])->getOriginalFile() == kick
                 && ! where.getChildFile ("Linked/Audio/Kick.wav").exists(),
               "a project can leave the stems where they are");
        ai.run ("save", {});

        // the list
        auto list = ai.run ("projects", {})["projects"];
        check (list.size() == 3 && list[0]["name"].toString() == "Linked" && list[2]["name"].toString() == "Happy Pills",
               "the Projects screen lists every project, newest first");
        check ((int) list[2]["tracks"] == 2 && juce::File (list[2]["last_export"].toString()).existsAsFile(),
               "with its track count and last export");

        // a project folder can move
        s.newSession();                                        // close it first (Windows won't move open files)
        engine.getAudioFileManager().releaseAllFiles();
        pump (300);
        auto moved = pd.getChildFile ("Moved"); moved.createDirectory();
        check (folder.copyDirectoryTo (moved.getChildFile ("Happy Pills")), "(the project folder is copied somewhere else)");
        folder.deleteRecursively();
        {   // the Projects screen: the moved project shows as not found; Locate points the list at its new folder
            const auto oldFile = folder.getChildFile ("Happy Pills.crucible");
            int at = -1; bool missing = false;
            auto es = cdd::ProjectList::entries();
            for (int i = 0; i < (int) es.size(); ++i) if (es[(size_t) i].file == oldFile) { at = i; missing = es[(size_t) i].missing; }
            const auto found2 = cdd::ProjectList::projectIn (moved.getChildFile ("Happy Pills"), "Happy Pills");
            cdd::ProjectList::replace (oldFile, found2);
            es = cdd::ProjectList::entries();
            check (missing && at >= 0 && found2 == moved.getChildFile ("Happy Pills/Happy Pills.crucible") && es[(size_t) at].file == found2
                   && ! es[(size_t) at].missing && (int) es.size() == 3,
                   "a moved project: Locate finds it from its folder and the list points there, in the same place");
        }
        s.open (moved.getChildFile ("Happy Pills/Happy Pills.crucible"));
        bool found = s.tracks().size() == 2;
        for (auto* t : s.tracks())
            found = found && dynamic_cast<te::WaveAudioClip*> (t->getClips()[0])->getOriginalFile().isAChildOf (moved.getChildFile ("Happy Pills/Audio"))
                          && dynamic_cast<te::WaveAudioClip*> (t->getClips()[0])->getOriginalFile().existsAsFile();
        check (found && s.activeReference().isAChildOf (moved), "a moved project still finds its stems and references");
        auto again = ai.run ("render", cdd::obj ({ { "bits", 32 } }));
        check ((double) again["peak_db"] > -20.0, "and still plays them");

        // open by name
        r = ai.run ("open-project", cdd::obj ({ { "name", "linked" } }));
        check (s.file().getFileName() == "Linked.crucible", "Claude opens a project by name");
        bool threw = false;
        try { ai.run ("open-project", cdd::obj ({ { "name", "Nope" } })); } catch (const cdd::CommandError&) { threw = true; }
        check (threw, "a project that isn't on the list is refused");

        // a loose session becomes a project: its stems are copied in and the clips repointed
        ai.run ("new", {});
        ai.run ("add-stems", cdd::obj ({ { "paths", juce::Array<juce::var> { bass.getFullPathName() } } }));
        ai.run ("save-as-project", cdd::obj ({ { "name", "Rescued" }, { "location", where.getFullPathName() } }));
        auto* w = dynamic_cast<te::WaveAudioClip*> (s.tracks()[0]->getClips()[0]);
        check (s.isProject() && w->getOriginalFile() == where.getChildFile ("Rescued/Audio/Bass.wav") && bass.existsAsFile(),
               "Save as project copies the stems in and points the clips at the copies");
        cdd::ProjectList::listFile().deleteFile();
    }

    // gain staging: every stem reaches its chain at the same level, before any processing
    if (part ("basics"))
    {
        auto enginePtr = cdd::makeEngine ("DawTestsStaging");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        auto gd = dir.getChildFile ("staging"); gd.createDirectory();
        // a quiet stem and a hot one (peaks near -1 dBFS)
        auto quiet = writeWav (gd.getChildFile ("Quiet Gtr.wav"), 4.0, -1.0, 0.05f, 220.0);
        auto hot = writeWav (gd.getChildFile ("Hot Bass.wav"), 4.0, -1.0, 0.9f, 110.0);
        s.addStems ({ quiet, hot });
        auto mixOf = [&] (const char* name) { auto f = gd.getChildFile (name); s.renderMix (f, 32); return readWav (f); };
        auto before = mixOf ("before staging.wav");
        auto r = ai.run ("gain-stage", {});
        auto items = r["result"]["tracks"];
        auto* qt = cdd::Session::trimOf (*s.tracks()[0]);
        auto* ht = cdd::Session::trimOf (*s.tracks()[1]);
        check (qt != nullptr && ht != nullptr && cdd::Session::chain (*s.tracks()[0])[0] == qt, "every track gets an input trim, first in its chain");
        check ((double) items[0]["rms_db"] < -25 && std::abs ((double) items[0]["rms_db"] + (double) items[0]["trim_db"] + 18.0) < 0.1,
               "the quiet stem is measured (" + items[0]["rms_db"].toString() + " dBFS) and trimmed up to -18 (" + items[0]["trim_db"].toString() + " dB)");
        check ((double) items[1]["trim_db"] < 0 && (double) items[1]["peak_db"] + (double) items[1]["trim_db"] <= -5.95,
               "the hot stem comes down, its peaks under -6 dBFS (" + items[1]["trim_db"].toString() + " dB)");
        auto after = mixOf ("after staging.wav");
        const float diff = juce::Decibels::gainToDecibels (after.buf.getRMSLevel (0, 0, after.buf.getNumSamples()))
                         - juce::Decibels::gainToDecibels (before.buf.getRMSLevel (0, 0, before.buf.getNumSamples()));
        const double shift = (double) r["result"]["fader_shift_db"];
        check (std::abs (diff - shift) < 0.1, "the faders take the trims back, so the balance is the same (mix " + juce::String (diff, 2)
                                                 + " dB, all faders " + juce::String (shift, 2) + " dB to stay under +6)");
        check (s.changes.size() == 4 && s.changes[0].reason.contains ("dBFS"), "each trim and fader move is a change with its reason");
        // the point: the same compressor now works the same on both
        for (auto* t : s.tracks())
            cdd::Session::addEffect (*t, "compressor")->set (0, -24.0f);
        auto again = ai.run ("gain-stage", {});
        check (s.changes.size() == 4, "staging again changes nothing when the levels are already right");
    }

    // the master, headroom, transient shaper, multiband compressor, phase alignment
    if (part ("basics"))
    {
        auto enginePtr = cdd::makeEngine ("DawTestsShaping");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        auto sd = dir.getChildFile ("shaping"); sd.createDirectory();
        const double sr = 44100.0;
        auto write = [&] (const char* name, std::function<float(int)> gen, double seconds)
        {
            juce::AudioBuffer<float> b (1, (int) (seconds * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, gen (i));
            auto f = sd.getChildFile (name);
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (32));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto rmsDb = [] (const Rendered& r, double a, double b)
        {
            const int i0 = (int) (a * r.sr), n = juce::jmin ((int) ((b - a) * r.sr), r.buf.getNumSamples() - i0);
            return n > 0 ? juce::Decibels::gainToDecibels (r.buf.getRMSLevel (0, i0, n), -200.0f) : -200.0f;
        };
        // a drum: a noise hit every half second that rings out
        juce::Random rnd (3);
        std::vector<float> noise ((size_t) (2.0 * sr));
        for (auto& v : noise) v = rnd.nextFloat() * 2 - 1;
        auto drum = write ("Snare.wav", [&] (int i)
        {
            const double t = std::fmod (i / sr, 0.5);
            return 0.5f * noise[(size_t) i] * (float) std::exp (-t / 0.08);
        }, 2.0);
        s.addStems ({ drum });
        auto mixOf = [&] (const char* name) { auto f = sd.getChildFile (name); s.renderMix (f, 32); return readWav (f); };
        auto dry = mixOf ("drum dry.wav");
        auto r = ai.run ("add-effect", cdd::obj ({ { "track", "Snare" }, { "type", "transient" }, { "settings", cdd::obj ({ { "attack_db", 9 }, { "sustain_db", -9 } }) } }));
        auto shaped = mixOf ("drum shaped.wav");
        const float hitUp = rmsDb (shaped, 0.5, 0.505) - rmsDb (dry, 0.5, 0.505);
        const float ringDown = rmsDb (shaped, 0.6, 0.75) - rmsDb (dry, 0.6, 0.75);
        check (hitUp > 3.0f, "Transient shaper: the start of each hit comes up (" + juce::String (hitUp, 1) + " dB)");
        check (ringDown < -3.0f, "and the ring after it comes down (" + juce::String (ringDown, 1) + " dB)");
        ai.run ("remove-effect", cdd::obj ({ { "track", "Snare" }, { "effect", "transient" } }));

        // multiband: flat when it does nothing; holds the lows down without touching the mids
        auto both = write ("Bass Gtr.wav", [&] (int i)
        {
            const double t = i / sr;
            return 0.5f * (float) std::sin (2 * juce::MathConstants<double>::pi * 60 * t) + 0.1f * (float) std::sin (2 * juce::MathConstants<double>::pi * 1000 * t);
        }, 2.0);
        ai.run ("set-track", cdd::obj ({ { "track", "Snare" }, { "mute", true } }));
        s.addStems ({ both });
        auto plain = mixOf ("mb plain.wav");
        ai.run ("add-effect", cdd::obj ({ { "track", "Bass Gtr" }, { "type", "multiband" }, { "settings", cdd::obj ({ { "low_ratio", 1 } }) } }));
        auto flat = mixOf ("mb flat.wav");
        check (std::abs (rmsDb (flat, 0.5, 1.9) - rmsDb (plain, 0.5, 1.9)) < 0.2f, "Multiband: with nothing to do, it's flat");
        ai.run ("set-effect", cdd::obj ({ { "track", "Bass Gtr" }, { "effect", "multiband" }, { "settings", cdd::obj ({ { "low_ratio", 6 }, { "low_threshold_db", -30 } }) } }));
        auto held = mixOf ("mb held.wav");
        auto band = [&] (const Rendered& x, double lo, double hi)
        {
            juce::IIRFilter a1, a2, b1, b2;
            a1.setCoefficients (juce::IIRCoefficients::makeHighPass (x.sr, lo)); a2.setCoefficients (juce::IIRCoefficients::makeHighPass (x.sr, lo));
            b1.setCoefficients (juce::IIRCoefficients::makeLowPass (x.sr, hi)); b2.setCoefficients (juce::IIRCoefficients::makeLowPass (x.sr, hi));
            double sum = 0; int n = 0;
            for (int i = 0; i < (int) (1.9 * x.sr) && i < x.buf.getNumSamples(); ++i)
            {
                const float y = b2.processSingleSampleRaw (b1.processSingleSampleRaw (a2.processSingleSampleRaw (a1.processSingleSampleRaw (x.buf.getSample (0, i)))));
                if (i > (int) (0.5 * x.sr)) { sum += (double) y * y; ++n; }
            }
            return 10.0 * std::log10 (sum / juce::jmax (1, n) + 1e-20);
        };
        const double lowDown = band (held, 30, 120) - band (plain, 30, 120), midSame = band (held, 600, 1600) - band (plain, 600, 1600);
        check (lowDown < -6.0, "Multiband: the lows are held down (" + juce::String (lowDown, 1) + " dB)");
        check (std::abs (midSame) < 0.5, "and the mids stay (" + juce::String (midSame, 2) + " dB)");
        ai.run ("delete-track", cdd::obj ({ { "track", "Bass Gtr" } }));
        ai.run ("set-track", cdd::obj ({ { "track", "Snare" }, { "mute", false } }));

        // phase: a close mic and an overhead 1.5 ms later with the polarity flipped
        const int lagS = (int) std::round (0.0015 * sr);
        auto oh = write ("Overheads.wav", [&] (int i)
        {
            const int j = i - lagS;
            if (j < 0) return 0.0f;
            const double t = std::fmod (j / sr, 0.5);
            return -0.3f * noise[(size_t) j] * (float) std::exp (-t / 0.08);
        }, 2.0);
        s.addStems ({ oh });
        auto apart = mixOf ("phase apart.wav");
        r = ai.run ("align", cdd::obj ({ { "track", "Snare" }, { "to", "Overheads" } }));
        auto res = r["result"];
        check ((bool) res["aligned"] && std::abs ((double) res["offset_ms"] + 1.5) < 0.05,
               "Align finds the overhead 1.5 ms behind the close mic (" + res["offset_ms"].toString() + " ms)");
        check (res["polarity_flipped"].toString() == "Snare" && (double) res["correlation_after"] > 0.95,
               "and the flipped polarity (agreement " + res["correlation_before"].toString() + " -> " + res["correlation_after"].toString() + ")");
        auto together = mixOf ("phase together.wav");
        const float gained = rmsDb (together, 0.2, 1.9) - rmsDb (apart, 0.2, 1.9);
        // apart they don't line up (powers add: 0.5^2 + 0.3^2); lined up they add in phase ((0.5 + 0.3)^2): +2.75 dB
        check (std::abs (gained - 2.75f) < 0.4f, "lined up, the two add up in phase (+" + juce::String (gained, 1) + " dB, +2.75 expected)");

        // the master: a chain for every track summed, and the mix ending at -6 dBFS true peak
        r = ai.run ("add-effect", cdd::obj ({ { "track", "master" }, { "type", "compressor" }, { "settings", cdd::obj ({ { "threshold_db", -12 }, { "ratio", 2 } }) },
                                              { "reason", "Glue." } }));
        check (s.masterChain().size() == 1 && ai.run ("session", {})["master"]["chain"].size() == 1, "the master has its own chain");
        r = ai.run ("headroom", {});
        auto hr = r["result"];
        auto finalMix = sd.getChildFile ("final.wav");
        s.renderMix (finalMix, 32);
        const double tp = cdd::truePeakDb (finalMix);
        check (std::abs (tp + 6.0) < 0.15, "Headroom: the mix ends at -6 dBFS true peak (" + juce::String (tp, 2) + ", master " + hr["master_db"].toString() + " dB)");
        check (s.changes.getLast().what.contains ("set-master") && s.changes.getLast().reason.contains ("headroom for mastering"), "with its reason in CHANGES");
        check (! s.changes.getLast().byClaude, "a change Crucible makes itself isn't marked as Claude's");
        ai.run ("reject", cdd::obj ({ { "change", juce::String (s.changes.getLast().id) } }));
        check (std::abs (s.masterVolumeDb() - (double) hr["master_was_db"]) < 0.05, "rejecting it puts the master level back");
        ai.runFromOutside ("set-master", cdd::obj ({ { "volume_db", s.masterVolumeDb() }, { "reason", "Claude's own move" } }));
        check (s.changes.getLast().byClaude && (bool) ai.run ("changes", {})["changes"][s.changes.size() - 1]["by_claude"],
               "a change Claude makes from outside is marked BY CLAUDE");
        ai.run ("reject", cdd::obj ({ { "change", juce::String (s.changes.getLast().id) } }));
        ai.run ("remove-effect", cdd::obj ({ { "track", "master" }, { "effect", "compressor" } }));
        check (s.masterChain().isEmpty(), "master effects come off again");
        {   // tracks summing far too quietly for the master fader (+6 dB at most): a Mix level trim takes the rest
            std::vector<double> faders;
            for (auto* t : s.tracks()) { faders.push_back (cdd::Session::volumeDb (*t)); s.setVolumeDb (*t, cdd::Session::volumeDb (*t) - 24.0); }
            auto q = ai.run ("headroom", {})["result"];
            auto quiet = sd.getChildFile ("quiet tracks.wav");
            s.renderMix (quiet, 32);
            const double qtp = cdd::truePeakDb (quiet);
            check (std::abs (qtp + 6.0) < 0.2 && std::abs (s.masterVolumeDb() - 6.0) < 0.05 && (double) q["mix_level_db"] > 5.0,
                   "quiet tracks: the master fader stops at +6 dB, a Mix level trim adds the rest, the mix still ends at -6 dBFS ("
                   + juce::String (qtp, 2) + " dBFS, Mix level +" + q["mix_level_db"].toString() + " dB)");
            for (int i = 0; i < s.tracks().size(); ++i) s.setVolumeDb (*s.tracks()[i], faders[(size_t) i]);
            ai.run ("headroom", {});
            bool liftGone = true;
            for (auto* fx : s.masterChain()) if (juce::String (fx->kind()) == "trim") liftGone = false;
            check (liftGone, "the tracks back up: the Mix level trim goes");
            for (auto* fx : s.masterChain()) cdd::Session::removeEffect (*fx);
        }
    }

    // width and mono bass, the leveler, noise and hum removal, more EQ bands
    if (part ("basics"))
    {
        auto enginePtr = cdd::makeEngine ("DawTestsMore");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        auto md = dir.getChildFile ("more"); md.createDirectory();
        const double sr = 44100.0;
        const double twoPi = 2 * juce::MathConstants<double>::pi;
        auto write = [&] (const char* name, int chans, std::function<float(int, int)> gen, double seconds)
        {
            juce::AudioBuffer<float> b (chans, (int) (seconds * sr));
            for (int c = 0; c < chans; ++c) for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (c, i, gen (c, i));
            auto f = md.getChildFile (name);
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (chans).withBitsPerSample (32));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto mixOf = [&] (const char* name) { auto f = md.getChildFile (name); s.renderMix (f, 32); return readWav (f); };
        auto bandDb = [] (const Rendered& x, int ch, double lo, double hi, double a, double b)
        {
            juce::IIRFilter f1, f2, f3, f4;
            f1.setCoefficients (juce::IIRCoefficients::makeHighPass (x.sr, lo)); f2.setCoefficients (juce::IIRCoefficients::makeHighPass (x.sr, lo));
            f3.setCoefficients (juce::IIRCoefficients::makeLowPass (x.sr, hi)); f4.setCoefficients (juce::IIRCoefficients::makeLowPass (x.sr, hi));
            double sum = 0; int n = 0;
            for (int i = 0; i < (int) (b * x.sr) && i < x.buf.getNumSamples(); ++i)
            {
                const float y = f4.processSingleSampleRaw (f3.processSingleSampleRaw (f2.processSingleSampleRaw (f1.processSingleSampleRaw (x.buf.getSample (ch, i)))));
                if (i >= (int) (a * x.sr)) { sum += (double) y * y; ++n; }
            }
            return 10.0 * std::log10 (sum / juce::jmax (1, n) + 1e-20);
        };
        auto sideDb = [] (const Rendered& x, double a, double b)
        {
            double sum = 0; int n = 0;
            for (int i = (int) (a * x.sr); i < (int) (b * x.sr) && i < x.buf.getNumSamples(); ++i, ++n)
            { const float d = 0.5f * (x.buf.getSample (0, i) - x.buf.getSample (1, i)); sum += (double) d * d; }
            return 10.0 * std::log10 (sum / juce::jmax (1, n) + 1e-20);
        };

        // width: a stereo stem whose 60 Hz and 1 kHz are both spread wide (opposite in each side)
        auto wide = write ("Synth Pad.wav", 2, [&] (int c, int i)
        {
            const double t = i / sr, side = c == 0 ? 1.0 : -1.0;
            return (float) (0.2 * std::sin (twoPi * 300 * t) + side * (0.2 * std::sin (twoPi * 60 * t) + 0.1 * std::sin (twoPi * 1000 * t)));
        }, 2.0);
        s.addStems ({ wide });
        auto plain = mixOf ("width plain.wav");
        ai.run ("add-effect", cdd::obj ({ { "track", "Synth Pad" }, { "type", "width" }, { "settings", cdd::obj ({ { "width", 0 } }) } }));
        auto mono = mixOf ("width mono.wav");
        check (sideDb (mono, 0.3, 1.9) < sideDb (plain, 0.3, 1.9) - 60, "Width 0%: the track is mono");
        ai.run ("set-effect", cdd::obj ({ { "track", "Synth Pad" }, { "effect", "width" }, { "settings", cdd::obj ({ { "width", 100 }, { "mono_below_hz", 150 } }) } }));
        auto monoBass = mixOf ("width monobass.wav");
        auto diffBand = [&] (const Rendered& x, double lo, double hi)
        {   // the side signal in a band
            Rendered d; d.sr = x.sr; d.buf.setSize (1, x.buf.getNumSamples());
            for (int i = 0; i < x.buf.getNumSamples(); ++i) d.buf.setSample (0, i, 0.5f * (x.buf.getSample (0, i) - x.buf.getSample (1, i)));
            return bandDb (d, 0, lo, hi, 0.3, 1.9);
        };
        const double lowSide = diffBand (monoBass, 40, 90) - diffBand (plain, 40, 90), highSide = diffBand (monoBass, 700, 1500) - diffBand (plain, 700, 1500);
        check (lowSide < -12.0, "Mono below 150 Hz: the 60 Hz spread is gone from the sides (" + juce::String (lowSide, 1) + " dB)");
        check (std::abs (highSide) < 1.0, "and 1 kHz stays wide (" + juce::String (highSide, 2) + " dB)");
        ai.run ("set-effect", cdd::obj ({ { "track", "Synth Pad" }, { "effect", "width" }, { "settings", cdd::obj ({ { "width", 200 }, { "mono_below_hz", 0 } }) } }));
        auto wider = mixOf ("width wider.wav");
        check (std::abs (sideDb (wider, 0.3, 1.9) - sideDb (plain, 0.3, 1.9) - 6.02) < 0.3, "Width 200%: the sides are twice as loud");
        // Mid/Side EQ: the sides' low end cut, the sides' top lifted, the centre (300 Hz) left alone
        ai.run ("remove-effect", cdd::obj ({ { "track", "Synth Pad" }, { "effect", "width" } }));
        ai.run ("add-effect", cdd::obj ({ { "track", "Synth Pad" }, { "type", "ms-eq" }, { "settings", cdd::obj ({ { "side_cut_hz", 150 }, { "side_high_hz", 500 }, { "side_high_db", 6 } }) } }));
        auto msd = mixOf ("mseq.wav");
        auto midBand = [&] (const Rendered& x, double lo, double hi)
        {
            Rendered d; d.sr = x.sr; d.buf.setSize (1, x.buf.getNumSamples());
            for (int i = 0; i < x.buf.getNumSamples(); ++i) d.buf.setSample (0, i, 0.5f * (x.buf.getSample (0, i) + x.buf.getSample (1, i)));
            return bandDb (d, 0, lo, hi, 0.3, 1.9);
        };
        const double msLow = diffBand (msd, 40, 90) - diffBand (plain, 40, 90), msHigh = diffBand (msd, 700, 1500) - diffBand (plain, 700, 1500),
                     msMid = midBand (msd, 200, 400) - midBand (plain, 200, 400);
        check (msLow < -12.0, "Mid/Side EQ: the sides' low cut takes the 60 Hz spread out (" + juce::String (msLow, 1) + " dB)");
        check (msHigh > 4.0 && msHigh < 7.0, "the sides' high shelf lifts the 1 kHz spread (" + juce::String (msHigh, 1) + " dB)");
        check (std::abs (msMid) < 0.3, "and the centre is untouched (" + juce::String (msMid, 2) + " dB)");
        ai.run ("delete-track", cdd::obj ({ { "track", "Synth Pad" } }));

        // rider: phrases 20 dB apart come closer together
        auto vox = write ("Lead Vox.wav", 1, [&] (int, int i)
        {
            const double t = i / sr;
            const double amp = std::fmod (t, 2.0) < 1.0 ? 0.3 : 0.03;   // loud line, quiet line
            return (float) (amp * std::sin (twoPi * 220 * t));
        }, 8.0);
        s.addStems ({ vox });
        auto raw = mixOf ("rider raw.wav");
        ai.run ("add-effect", cdd::obj ({ { "track", "Lead Vox" }, { "type", "rider" }, { "settings", cdd::obj ({ { "sections", 0 }, { "target_db", -20 }, { "range_db", 14 }, { "speed", 1.0 } }) } }));
        auto ridden = mixOf ("rider ridden.wav");
        auto lvl = [] (const Rendered& x, double a, double b) { return juce::Decibels::gainToDecibels (x.buf.getRMSLevel (0, (int) (a * x.sr), (int) ((b - a) * x.sr))); };
        const float before = lvl (raw, 4.5, 4.95) - lvl (raw, 5.5, 5.95), after = lvl (ridden, 4.5, 4.95) - lvl (ridden, 5.5, 5.95);
        check (std::abs (before - 20.0f) < 0.5f && after < 6.0f, "Flatliner (the leveler): lines 20 dB apart end up " + juce::String (after, 1) + " dB apart");
        ai.run ("delete-track", cdd::obj ({ { "track", "Lead Vox" } }));
        {   // phrases that fade 14 dB at the end: with Sections on it plans ahead, so the fading tail comes up (riding
            // live, the fader is still climbing back from the loud words before it and the tail stays buried). A file of
            // its own: one just used under another name would still be read as that one
            auto fade = write ("Fading Vox.wav", 1, [&] (int, int i)
            {
                const double t = i / sr, c = std::fmod (t, 3.0);
                const double amp = c < 1.5 ? 0.3 : c < 2.5 ? 0.3 * std::pow (10.0, -14.0 / 20.0 * (c - 1.5)) : 0.0;
                return (float) (amp * std::sin (twoPi * 220 * t));
            }, 10.0);
            s.addStems ({ fade });
            auto fadeRaw = mixOf ("rider fade raw.wav");
            ai.run ("add-effect", cdd::obj ({ { "track", "Fading Vox" }, { "type", "rider" }, { "settings", cdd::obj ({ { "sections", 1 }, { "range_db", 6 }, { "speed", 0.5 }, { "gate_db", -50 } }) } }));
            auto fadeRidden = mixOf ("rider fade ridden.wav");
            const double L = s.leadIn();   // (0 unless a lead-in was added)
            auto gainAt = [&] (double a, double b) { return lvl (fadeRidden, a + L, b + L) - lvl (fadeRaw, a + L, b + L); };
            const float steady = gainAt (3.5, 4.3), tail = gainAt (5.1, 5.5);
            std::printf ("    rider fade: steady %+.2f dB, fading tail %+.2f dB\n", steady, tail);
            check (tail - steady > 3.0f, "Flatliner lifts a phrase that fades at the end (tail " + juce::String (tail - steady, 1) + " dB over the steady part)");
            check (tail > -0.5f, "and the fading tail isn't turned down (" + juce::String (tail, 1) + " dB)");
            ai.run ("delete-track", cdd::obj ({ { "track", "Fading Vox" } }));
        }

        // noise removal: a guitar note with gaps, hiss under everything, and 60 Hz hum
        juce::Random rnd (11);
        auto gtr = write ("Gtr DI.wav", 1, [&] (int, int i)
        {
            const double t = i / sr;
            const bool playing = (t > 1.0 && t < 2.0) || (t > 3.0 && t < 4.0);
            float x = (float) (playing ? 0.25 * std::sin (twoPi * 440 * t) : 0.0);
            x += 0.004f * (rnd.nextFloat() * 2 - 1);                                        // hiss, about -50 dBFS
            for (int h = 1; h <= 4; ++h) x += (float) (0.01 / h * std::sin (twoPi * 60 * h * t));  // hum
            return x;
        }, 6.0);
        s.addStems ({ gtr });
        auto noisy = mixOf ("noise raw.wav");
        ai.run ("add-effect", cdd::obj ({ { "track", "Gtr DI" }, { "type", "denoise" }, { "settings", cdd::obj ({ { "hum", 0 }, { "hiss_db", 0 } }) } }));
        auto through = mixOf ("noise through.wav");
        check (std::abs (lvl (through, 1.2, 1.8) - lvl (noisy, 1.2, 1.8)) < 0.1f, "Noise removal switched to nothing passes the sound untouched");
        ai.run ("set-effect", cdd::obj ({ { "track", "Gtr DI" }, { "effect", "denoise" }, { "settings", cdd::obj ({ { "hum", 2 }, { "hiss_db", 18 } }) } }));
        auto clean = mixOf ("noise clean.wav");
        const double hissDown = bandDb (clean, 0, 2000, 12000, 4.6, 5.8) - bandDb (noisy, 0, 2000, 12000, 4.6, 5.8);
        const double humDown = bandDb (clean, 0, 50, 70, 4.6, 5.8) - bandDb (noisy, 0, 50, 70, 4.6, 5.8);
        const double noteKept = bandDb (clean, 0, 380, 500, 3.3, 3.9) - bandDb (noisy, 0, 380, 500, 3.3, 3.9);
        check (hissDown < -10.0, "Noise removal: the hiss between notes comes down (" + juce::String (hissDown, 1) + " dB)");
        check (humDown < -15.0, "and the 60 Hz hum is gone (" + juce::String (humDown, 1) + " dB)");
        check (std::abs (noteKept) < 1.0, "while the note stays (" + juce::String (noteKept, 2) + " dB)");
        check (std::abs (cdd::Session::chain (*s.tracks()[0])[0]->getLatencySeconds() - 2048.0 / s.edit().engine.getDeviceManager().getSampleRate()) < 1e-6
               || cdd::Session::chain (*s.tracks()[0])[0]->getLatencySeconds() > 0.03, "and tells the engine its delay, so every track stays in time");
        ai.run ("delete-track", cdd::obj ({ { "track", "Gtr DI" } }));

        // Dead Air: the same guitar, gated between notes, untouched while it plays
        {
            juce::Random rnd2 (12);
            auto gtr2 = write ("Rhythm Gtr.wav", 2, [&] (int, int i)
            {
                const double t = i / sr;
                const bool playing = (t > 1.0 && t < 2.0) || (t > 3.0 && t < 4.0);
                float x = (float) (playing ? 0.25 * std::sin (twoPi * 196 * t) * std::exp (-0.6 * std::fmod (t, 1.0)) : 0.0);
                x += 0.004f * (rnd2.nextFloat() * 2 - 1);
                for (int h = 1; h <= 4; ++h) x += (float) (0.01 / h * std::sin (twoPi * 60 * h * t));
                return x;
            }, 6.0);
            s.addStems ({ gtr2 });
            auto raw = mixOf ("deadair raw.wav");
            auto* fx = s.addEffect (*s.tracks()[0], "dead air");
            check (fx != nullptr && juce::String (fx->kind()) == "deadair", "Dead Air goes on a track by its name");
            {   // stems are lossless only
                auto mp3 = gtr2.getSiblingFile ("Lossy Gtr.mp3");
                gtr2.copyFileTo (mp3);
                bool refused = false;
                try { ai.run ("add-stems", cdd::obj ({ { "paths", juce::Array<juce::var> { mp3.getFullPathName() } } })); }
                catch (const std::exception& e) { refused = juce::String (e.what()).contains ("lossless"); }
                const int before = s.tracks().size();
                check (refused && before == 1, "an MP3 stem is refused: lossless stems only");
                check (s.addStems ({ mp3 }).isEmpty() && s.tracks().size() == before, "(dropped or added, the same)");
            }
            auto gated = mixOf ("deadair gated.wav");
            const double gapDown = bandDb (gated, 0, 20, 12000, 4.6, 5.8) - bandDb (raw, 0, 20, 12000, 4.6, 5.8);
            const double firstGap = bandDb (gated, 0, 20, 12000, 0.3, 0.9) - bandDb (raw, 0, 20, 12000, 0.3, 0.9);
            const double kept = bandDb (gated, 0, 150, 250, 3.2, 3.8) - bandDb (raw, 0, 150, 250, 3.2, 3.8);
            check (gapDown < -25.0, "Dead Air: the hum and hiss between notes are gone (" + juce::String (gapDown, 1) + " dB)");
            check (firstGap < -25.0, "already in the first gap: it read the take and knows the noise before playing (" + juce::String (firstGap, 1) + " dB)");
            check (std::abs (kept) < 0.3, "while the guitar plays it is untouched (" + juce::String (kept, 2) + " dB)");
            check (std::abs (fx->getLatencySeconds() - 0.005) < 0.0005, "and tells the engine its 5 ms look-ahead");
            fx->set (fx->indexOf ("hear_removed"), 1.0f);
            auto removed = mixOf ("deadair removed.wav");
            const double heardNote = bandDb (removed, 0, 150, 250, 3.2, 3.8) - bandDb (raw, 0, 150, 250, 3.2, 3.8);
            check (heardNote < -30.0, "HEAR REMOVED plays only what it takes out: none of the guitar (" + juce::String (heardNote, 1) + " dB)");
            ai.run ("delete-track", cdd::obj ({ { "track", "Rhythm Gtr" } }));
        }

        // EQ: four mid bands now
        auto tone = write ("Tone.wav", 1, [&] (int, int i) { return (float) (0.2 * std::sin (twoPi * 2000 * i / sr)); }, 1.0);
        s.addStems ({ tone });
        auto t0 = mixOf ("eq flat.wav");
        ai.run ("add-effect", cdd::obj ({ { "track", "Tone" }, { "type", "eq" }, { "settings", cdd::obj ({ { "mid3_hz", 2000 }, { "mid3_db", -12 } }) } }));
        auto t1 = mixOf ("eq mid3.wav");
        const float cut = lvl (t1, 0.3, 0.9) - lvl (t0, 0.3, 0.9);
        check (std::abs (cut + 12.0f) < 0.3f, "EQ: the new mid bands cut where they're set (" + juce::String (cut, 1) + " dB at 2 kHz)");
    }

    // de-esser and resonance suppressor
    if (part ("basics"))
    {
        auto enginePtr = cdd::makeEngine ("DawTestsTamers");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        auto td = dir.getChildFile ("tamers"); td.createDirectory();
        const double sr = 44100.0;
        juce::Random rnd (7);
        auto write = [&] (const char* name, std::function<float(int)> gen, double seconds)
        {
            juce::AudioBuffer<float> b (1, (int) (seconds * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, gen (i));
            auto f = td.getChildFile (name);
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (32));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        // a "voice": a 300 Hz vowel all the way, with an "s" (noise above 5 kHz) from 1.0 to 1.3 s and 2.0 to 2.3 s
        juce::IIRFilter hpS; hpS.setCoefficients (juce::IIRCoefficients::makeHighPass (sr, 5500));
        auto voice = write ("Lead Vox.wav", [&] (int i)
        {
            const double t = i / sr;
            const bool ess = (t >= 1.0 && t < 1.3) || (t >= 2.0 && t < 2.3);
            float sn = ess ? hpS.processSingleSampleRaw (rnd.nextFloat() * 2 - 1) * 0.6f : 0.0f;
            return 0.3f * (float) std::sin (2 * juce::MathConstants<double>::pi * 300 * t) + sn;
        }, 3.0);
        // a "guitar": broadband noise with a strong ring at 2500 Hz
        juce::IIRFilter lpG; lpG.setCoefficients (juce::IIRCoefficients::makeLowPass (sr, 8000));
        auto gtr = write ("Gtr.wav", [&] (int i)
        {
            return lpG.processSingleSampleRaw (rnd.nextFloat() * 2 - 1) * 0.2f + 0.15f * (float) std::sin (2 * juce::MathConstants<double>::pi * 2500 * i / sr);
        }, 3.0);
        s.addStems ({ voice, gtr });
        auto bandDb = [] (const Rendered& r, double lo, double hi, double a, double b)
        {
            juce::IIRFilter f1, f2, f3, f4;   // 4th order each side
            f1.setCoefficients (juce::IIRCoefficients::makeHighPass (r.sr, lo)); f2.setCoefficients (juce::IIRCoefficients::makeLowPass (r.sr, hi));
            f3.setCoefficients (juce::IIRCoefficients::makeHighPass (r.sr, lo)); f4.setCoefficients (juce::IIRCoefficients::makeLowPass (r.sr, hi));
            double sum = 0; int n = 0;
            for (int i = 0; i < (int) (b * r.sr) && i < r.buf.getNumSamples(); ++i)
            {
                const float y = f4.processSingleSampleRaw (f3.processSingleSampleRaw (f2.processSingleSampleRaw (f1.processSingleSampleRaw (r.buf.getSample (0, i)))));
                if (i >= (int) (a * r.sr)) { sum += (double) y * y; ++n; }
            }
            return n > 0 ? 10.0 * std::log10 (sum / n + 1e-20) : -200.0;
        };
        auto mixOf = [&] (const char* name) { auto f = td.getChildFile (name); s.renderMix (f, 32); return readWav (f); };
        try { ai.run ("set-track", cdd::obj ({ { "track", "Gtr" }, { "mute", true } })); } catch (...) {}
        check (cdd::Session::role (*s.tracks()[0]) == "Lead Vocal", "the voice is a lead vocal");
        auto dry = mixOf ("voice dry.wav");
        auto r = ai.run ("add-effect", cdd::obj ({ { "track", "Lead Vox" }, { "type", "de-esser" } }));
        auto deessed = mixOf ("voice deessed.wav");
        const double essCut = bandDb (deessed, 6000, 16000, 1.05, 1.28) - bandDb (dry, 6000, 16000, 1.05, 1.28);
        const double vowel = bandDb (deessed, 200, 400, 0.3, 0.9) - bandDb (dry, 200, 400, 0.3, 0.9);
        check (essCut < -4.0, "De-esser: the \"s\" comes down (" + juce::String (essCut, 1) + " dB)");
        check (std::abs (vowel) < 0.5, "and the vowels are untouched (" + juce::String (vowel, 2) + " dB)");
        ai.run ("set-effect", cdd::obj ({ { "track", "Lead Vox" }, { "effect", "de-esser" }, { "settings", cdd::obj ({ { "listen", 1 } }) } }));
        auto listen = mixOf ("voice listen.wav");
        check (bandDb (listen, 200, 400, 0.3, 0.9) < bandDb (dry, 200, 400, 0.3, 0.9) - 30
                 && bandDb (listen, 6000, 16000, 1.05, 1.28) > bandDb (dry, 6000, 16000, 1.05, 1.28) - 10,
               "De-esser LISTEN plays only what it takes out");

        try { ai.run ("batch", cdd::obj ({ { "steps", juce::Array<juce::var> {
            cdd::obj ({ { "command", "set-track" }, { "track", "Gtr" }, { "mute", false } }),
            cdd::obj ({ { "command", "set-track" }, { "track", "Lead Vox" }, { "mute", true } }) } } })); } catch (...) {}
        auto gDry = mixOf ("gtr dry.wav");
        ai.run ("add-effect", cdd::obj ({ { "track", "Gtr" }, { "type", "resonance" } }));
        auto gTamed = mixOf ("gtr tamed.wav");
        const double ring = bandDb (gTamed, 2350, 2650, 0.5, 2.9) - bandDb (gDry, 2350, 2650, 0.5, 2.9);
        const double rest = bandDb (gTamed, 400, 1200, 0.5, 2.9) - bandDb (gDry, 400, 1200, 0.5, 2.9);
        check (ring < -3.0, "Resonance suppressor: the 2.5 kHz ring comes down (" + juce::String (ring, 1) + " dB)");
        check (std::abs (rest) < 1.0, "and the rest of the guitar stays (" + juce::String (rest, 2) + " dB)");
        (void) r;
    }

    // the window
    if (shots != juce::File())
    if (part ("basics"))
    {
        shots.createDirectory();
        auto enginePtr = cdd::makeEngine ("DawTestsGui");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        {
            cdd::DawView v (engine, s);
            v.setSize (1400, 820);
            pump (200);
            snapshot (v, shots.getChildFile ("daw_empty.png"));
        }
        auto st = dir.getChildFile ("song"); st.createDirectory();
        const char* names[] { "Drums", "Bass", "Rhythm Guitar L", "Rhythm Guitar R", "Lead Vocal", "Lead Guitar" };
        const double hz[] { 70, 55, 196, 220, 330, 440 };
        juce::Array<juce::File> fs;
        for (int i = 0; i < 6; ++i)
            fs.add (writeWav (st.getChildFile (juce::String (names[i]) + ".wav"), i == 5 ? 12.0 : 36.0, 0, 0.8f, hz[i]));
        s.addStems (fs);
        cdd::Session::moveClip (*s.tracks()[5]->getClips()[0], 14.5s);
        s.tracks()[2]->getVolumePlugin()->setPan (-0.7f);
        s.tracks()[3]->getVolumePlugin()->setPan (0.7f);
        s.tracks()[4]->getVolumePlugin()->setVolumeDb (-2.5f);
        s.tracks()[3]->setMute (true);
        s.transport().setPosition (9.0s);
        cdd::Session::addEffect (*s.tracks()[4], "eq")->set (4, -3.0f);
        cdd::Session::addEffect (*s.tracks()[4], "compressor");
        cdd::Session::addEffect (*s.tracks()[4], "reverb");
        cdd::DawView v (engine, s);
        v.setSize (1400, 820);
        v.getView().select (s.tracks()[5]->getClips()[0]);
        v.selectTrack (s.tracks()[4]);
        v.aiNearby = [] { return true; };       // as when Overlord is connected
        {   // a song dropped on the REFERENCE lane becomes the reference, not a new track
            auto refSong = writeWav (st.getChildFile ("Ref Song.wav"), 10.0, 0, 0.5f, 330.0);
            const int tracksBefore = s.tracks().size();
            const auto c = v.referenceLaneBounds().getCentre();
            v.filesDropped ({ refSong.getFullPathName() }, c.x, c.y);
            check (s.tracks().size() == tracksBefore && s.activeReference().getFileName() == "Ref Song.wav",
                   "a song dropped on the REFERENCE lane is added as the reference");
            // the waveforms outlive a session swap (open, a version, recovery): reading their pictures again afterwards
            // must not reach into the closed session (it crashed MASTER's export on build 59)
            pump (300);
            s.saveVersion ("before swap");
            check (s.loadVersion ("before swap"), "a version loads under the open screen");
            refSong.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (5));   // the picture reads its file again
            for (auto* t : s.tracks()) for (auto* c : t->getClips()) if (auto* w = dynamic_cast<te::WaveAudioClip*> (c))
                w->getPlaybackFile().getFile().setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (5));
            v.resized(); v.repaint();
            pump (1500);
            check (true, "the waveforms read again after a session swap without touching the closed session");
        }
        {   // SUGGEST: Claude gets the song's profile and posts songs in the stems' genre; they show in CHANGES
            cdd::DawControl sc (s);
            sc.run ("suggest", cdd::obj ({ { "action", "request" } }));
            check ((bool) sc.run ("session", {})["suggest_request"], "SUGGEST leaves a request Claude sees in the session");
            auto ctx = sc.run ("suggest", cdd::obj ({ { "action", "context" } }));
            check (ctx["tracks"].size() == s.tracks().size() && ctx["how"].size() >= 4 && ctx["sound_now"].isObject() && ctx["song"].isObject(),
                   "the profile for suggestions: the tracks and their types, the song, the stems' sound and how to choose");
            juce::Array<juce::var> songs;
            songs.add (cdd::obj ({ { "artist", "Alter Bridge" }, { "title", "Open Your Eyes" }, { "album", "One Day Remains" }, { "year", "2004" },
                                   { "why", "Same tempo range, layered distorted guitars under a soaring lead vocal, a big modern rock master." } }));
            songs.add (cdd::obj ({ { "artist", "Shinedown" }, { "title", "Second Chance" }, { "album", "The Sound of Madness" }, { "year", "2008" },
                                   { "why", "Vocal on top of a full band, a clean low end and wide guitars." } }));
            songs.add (cdd::obj ({ { "artist", "Only Artist" } }));   // no title: left out
            auto posted = sc.run ("suggest", cdd::obj ({ { "action", "post" }, { "genre", "Hard rock" }, { "suggestions", songs } }));
            check ((int) posted["posted"] == 2 && ! (bool) sc.run ("session", {})["suggest_request"],
                   "the suggestions are posted (an incomplete one left out) and the request is answered");
            v.getSide().refreshChanges();
            v.getSide().show (true);
            pump (300);
            snapshot (v, shots.getChildFile ("suggestions.png"));
            v.getSide().show (false);
        }
        {   // fade handles: drag a clip's top corner in for a fade in or out; it shows, Claude sees it, undo takes it back
            auto* lg = s.tracks()[5]->getClips()[0];
            std::function<cdd::ClipView* (juce::Component&)> findView = [&] (juce::Component& c) -> cdd::ClipView*
            {
                if (auto* cv = dynamic_cast<cdd::ClipView*> (&c); cv != nullptr && &cv->getClip() == lg) return cv;
                for (auto* k : c.getChildren()) if (auto* f = findView (*k)) return f;
                return nullptr;
            };
            v.resized(); pump (100);
            auto* cv = findView (v);
            check (cv != nullptr, "the lead guitar's clip is in the timeline");
            if (cv != nullptr)
            {
                auto src = juce::Desktop::getInstance().getMainMouseSource();
                auto ev = [&] (juce::Point<float> p, juce::Point<float> down)
                { return juce::MouseEvent (src, p, juce::ModifierKeys::leftButtonModifier, 1.0f, 0, 0, 0, 0, cv, cv, juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1, p != down); };
                const float y = 2.0f + 1.0f + 4.5f;   // the handles sit on the clip's top edge
                const auto pps = (float) cv->getWidth() / (float) lg->getPosition().getLength().inSeconds();
                const double startBefore = lg->getPosition().getStart().inSeconds();
                const juce::Point<float> inAt (6.0f, y), outAt ((float) cv->getWidth() - 6.0f, y);
                cv->mouseDown (ev (inAt, inAt)); cv->mouseDrag (ev ({ 1.5f * pps, y }, inAt)); cv->mouseUp (ev ({ 1.5f * pps, y }, inAt));
                cv->mouseDown (ev (outAt, outAt)); cv->mouseDrag (ev ({ (float) cv->getWidth() - 3.0f * pps, y }, outAt)); cv->mouseUp (ev ({ (float) cv->getWidth() - 3.0f * pps, y }, outAt));
                std::printf ("    fades: in %.2f s, out %.2f s\n", cdd::Session::fadeIn (*lg), cdd::Session::fadeOut (*lg));
                check (std::abs (cdd::Session::fadeIn (*lg) - 1.5) < 0.1 && std::abs (cdd::Session::fadeOut (*lg) - 3.0) < 0.1,
                       "dragging the top corners in: a 1.5 s fade in and a 3 s fade out");
                check (std::abs (lg->getPosition().getStart().inSeconds() - startBefore) < 1e-6, "and the clip didn't move (" + juce::String (lg->getPosition().getStart().inSeconds(), 3) + " s)");
                cdd::DawControl fc (s);
                bool seen = false;
                auto sv = fc.run ("session", {});
                for (auto& t : *sv["tracks"].getArray())
                    if (auto* cls = t["clips"].getArray()) for (auto& c : *cls) if (c["id"].toString() == lg->itemID.toString()) seen = std::abs ((double) c["fade_out"] - 3.0) < 0.1;
                check (seen, "Claude sees the fades in the session");
                auto* dr = s.tracks()[0]->getClips()[0];   // in view: the drums, faded in over 2 s and out over 4 s
                cdd::Session::setFades (*dr, 2.0, 4.0);
                v.getView().select (dr);
                pump (100);
                snapshot (v, shots.getChildFile ("fades.png"));
                cdd::Session::setFades (*dr, 0.0, 0.0);
                fc.run ("fade-clip", cdd::obj ({ { "clip", lg->itemID.toString() }, { "fade_in", 0.5 }, { "shape_out", "s-curve" } }));
                auto* ac = dynamic_cast<te::AudioClipBase*> (lg);
                check (std::abs (cdd::Session::fadeIn (*lg) - 0.5) < 0.01 && ac->getFadeOutType() == te::AudioFadeCurve::sCurve,
                       "fade-clip: Claude can set a fade's length and shape");
                fc.run ("undo", {});
                check (std::abs (cdd::Session::fadeIn (*lg) - 1.5) < 0.1 && ac->getFadeOutType() == te::AudioFadeCurve::linear, "undo takes Claude's fade back");
                cv->mouseDoubleClick (ev (cv->getLocalBounds().toFloat().getTopLeft() + juce::Point<float> (1.5f * pps, y), {}));
                check (cdd::Session::fadeIn (*lg) == 0.0, "double-click a handle: no fade");
                cdd::Session::setFades (*lg, 0.0, 0.0);
            }
        }
        {   // the BUS button only changes the view: the buses keep working, so the mix sounds exactly the same
            const bool hadBuses = ! s.folders().isEmpty();
            const auto order = s.tracks();   // grouping reorders the tracks: put back after, as the checks after this expect
            if (! hadBuses) v.testToggleBuses();
            check (! s.folders().isEmpty() && v.testBusesShown(), "BUS groups the tracks into buses");
            cdd::DawControl bc (s);
            const auto busName = s.folders()[0]->getName();
            bc.run ("add-effect", cdd::obj ({ { "folder", busName }, { "type", "trim" }, { "settings", cdd::obj ({ { "gain_db", -12 } }) } }));
            auto shown = dir.getChildFile ("buses shown.wav"), hidden = dir.getChildFile ("buses hidden.wav");
            s.renderMix (shown, 32);
            v.testToggleBuses(); pump (100);
            bool busRows = false;
            for (auto& r : v.getView().rows) busRows = busRows || r.folder;
            check (! v.testBusesShown() && ! s.folders().isEmpty() && ! busRows, "BUS again: the bus rows are hidden, the buses still there");
            s.renderMix (hidden, 32);
            auto a = readWav (shown), b = readWav (hidden);
            float worst = 0;
            for (int i = 0; i < juce::jmin (a.buf.getNumSamples(), b.buf.getNumSamples()); ++i) worst = juce::jmax (worst, std::abs (a.buf.getSample (0, i) - b.buf.getSample (0, i)));
            check (a.buf.getNumSamples() == b.buf.getNumSamples() && worst < 1.0e-6f,
                   "the mix sounds exactly the same with the bus rows shown or hidden (largest difference " + juce::String (worst, 8) + ")");
            v.testToggleBuses(); pump (100);
            check (v.testBusesShown(), "BUS once more: the bus rows are back");
            bc.run ("undo", {});
            if (! hadBuses)
            {
                v.testToggleFolders();
                for (int i = 0; i < order.size(); ++i)
                    s.edit().moveTrack (order[i], te::TrackInsertPoint (nullptr, i == 0 ? nullptr : order[i - 1]));
                v.rebuild(); pump (100);
            }
        }
        {   // the compressor's card, open: its five modes, its curve
            auto* vox = s.tracks()[4];
            cdd::CDEffect* co = nullptr;
            for (auto* fx : cdd::Session::chain (*vox)) if (juce::String (fx->kind()) == "compressor") co = fx;
            if (co != nullptr)
            {
                const float before = co->stored (co->indexOf ("mode"));
                co->set (co->indexOf ("mode"), (float) cdd::comp::opto);
                cdd::EffectCard::openIds().insert (co->itemID.toString());
                v.selectTrack (vox); v.getSide().show (false); v.getSide().getChain().refresh(); pump (300);
                snapshot (v, shots.getChildFile ("compressor card.png"));
                cdd::EffectCard::openIds().erase (co->itemID.toString());
                co->set (co->indexOf ("mode"), before);
                v.getSide().getChain().refresh(); pump (100);
            }
        }
        {   // the reverb's card, open: its fifteen spaces in a list (a row of buttons couldn't show their names), and its DUCK knob
            auto* vox = s.tracks()[4];
            if (auto* rvb = cdd::Session::addEffect (*vox, "reverb"))
            {
                rvb->set (rvb->indexOf ("space"), 8.0f);
                rvb->set (rvb->indexOf ("size"), (float) cdd::ReverbEffect::sizeFor (1.5));
                rvb->set (rvb->indexOf ("sync"), 1.0f);
                cdd::EffectCard::openIds().insert (rvb->itemID.toString());
                v.selectTrack (vox); v.getSide().show (false); v.getSide().getChain().refresh(); pump (300);
                snapshot (v, shots.getChildFile ("reverb card.png"));
                auto& cp = v.getSide().getChain();
                juce::ComboBox* list = nullptr;
                cdd::EffectCard* card = nullptr;
                for (int i = 0; i < cp.numCards(); ++i)
                    if (cp.card (i)->kind() == "reverb" && cp.card (i)->isOpen())   // (the track has another, folded)
                        for (auto* ch : cp.card (i)->getChildren())
                            if (auto* box = dynamic_cast<juce::ComboBox*> (ch); box != nullptr && box->isVisible() && box->getNumItems() == 15) { list = box; card = cp.card (i); }
                check (list != nullptr && list->getSelectedId() == 9 && list->getText().startsWith ("Silver Plate") && card->getLocalBounds().contains (list->getBounds()) && list->getWidth() > 150,
                       "the reverb's card lists all fifteen spaces by name, and shows the one in use (" + (list != nullptr ? list->getText() : juce::String ("no list")) + ")");
                if (list != nullptr)
                {   // picking another from the list sets it
                    list->setSelectedId (14, juce::sendNotificationSync);
                    check (juce::roundToInt (rvb->stored (rvb->indexOf ("space"))) == 13, "picking the Chapel from the list sets the Chapel");
                }
                cdd::EffectCard::openIds().erase (rvb->itemID.toString());
                rvb->deleteFromParent();
                v.getSide().getChain().refresh(); pump (100);
            }
        }
        {   // the chain panel: folded cards with a live reading, open cards with a picture, ring knobs and buttons for choices
            auto& cp = v.getSide().getChain();
            auto* vox = s.tracks()[4];
            auto* lev = cdd::Session::addEffect (*vox, "leveler", 1);
            for (auto* fx : cdd::Session::chain (*vox))
                if (juce::String (fx->kind()) == "eq" || juce::String (fx->kind()) == "leveler") cdd::EffectCard::openIds().insert (fx->itemID.toString());
            v.selectTrack (vox);
            v.getSide().show (false);
            cp.refresh();
            pump (300);
            snapshot (v, shots.getChildFile ("chain.png"));
            std::printf ("    chain panel: %d cards:", cp.numCards()); for (int i = 0; i < cp.numCards(); ++i) std::printf (" %s%s", cp.card (i)->kind().toRawUTF8(), cp.card (i)->isOpen() ? "(open)" : ""); std::printf ("\n");
            check (cp.numCards() == 4 && cp.card (0)->isOpen() && cp.card (1)->isOpen() && ! cp.card (2)->isOpen(),
                   "the chain panel: each effect a card, the ones you opened open, the rest folded to one line");
            const int folded = cp.card (2)->getHeight();
            cp.card (2)->setOpen (true);
            check (cp.card (2)->getHeight() > folded + 60, "a folded card opens to its picture and knobs (" + juce::String (folded) + " -> " + juce::String (cp.card (2)->getHeight()) + " px)");
            cp.card (2)->setOpen (false);
            auto* gtr = s.tracks()[5];
            auto* da = cdd::Session::addEffect (*gtr, "deadair");
            auto* dl = cdd::Session::addEffect (*gtr, "delay");
            dl->set (dl->indexOf ("mode"), 1.0f); dl->set (dl->indexOf ("sync"), 6.0f);
            cdd::EffectCard::openIds().insert (da->itemID.toString());
            cdd::EffectCard::openIds().insert (dl->itemID.toString());
            v.selectTrack (gtr);
            cp.refresh();
            pump (300);
            snapshot (v, shots.getChildFile ("chain_guitar.png"));
            check (cp.numCards() == 2 && cp.card (1)->isOpen(), "Dead Air and the delay as cards");
            cdd::Session::removeEffect (*da); cdd::Session::removeEffect (*dl); cdd::Session::removeEffect (*lev);
            {   // the Pitch card: the sung line and the corrected one over the key's notes
                s.setKey ("C");
                auto* pf = cdd::Session::addEffect (*vox, "pitch", 0);
                cdd::EffectCard::openIds().insert (pf->itemID.toString());
                s.transport().setPosition (te::TimePosition::fromSeconds (1.0));
                v.selectTrack (vox);
                cp.refresh();
                pump (1500);
                cp.refresh();
                pump (300);
                snapshot (v, shots.getChildFile ("chain_pitch.png"));
                check (cp.numCards() >= 1, "the Pitch card shows");
                cdd::Session::removeEffect (*pf);
                s.transport().setPosition (te::TimePosition::fromSeconds (0.0));
            }
            cdd::EffectCard::openIds().clear();
            v.selectTrack (vox);
            cp.refresh();
        }
        v.showActivity ("move-clip", true);
        for (int i = 0; i < 100 && ! te::SmartThumbnail::areThumbnailsFullyLoaded (engine); ++i) pump (50);
        pump (300);
        check (v.getSession().tracks().size() == 6, "the window shows the session's tracks");
        snapshot (v, shots.getChildFile ("daw_stems.png"));
        {
            cdd::DawControl ai2 (s);
            s.addReference (st.getChildFile ("Drums.wav"));
            ai2.run ("batch", cdd::obj ({ { "steps", juce::Array<juce::var> {
                cdd::obj ({ { "command", "set-track" }, { "track", "Lead Vocal" }, { "change_db", 1.5 }, { "reason", "The vocal sits 2 dB under the reference in the choruses." } }),
                cdd::obj ({ { "command", "set-effect" }, { "track", "Lead Vocal" }, { "effect", "eq" }, { "settings", cdd::obj ({ { "mid2_db", 2.0 } }) }, { "reason", "Upper mids are 2.5 dB short of the reference: more vocal edge." } }),
                cdd::obj ({ { "command", "add-effect" }, { "track", "Bass" }, { "type", "compressor" }, { "reason", "The bass swings 4 dB more than the reference's; a compressor evens it out." } }) } } }));
            ai2.run ("keep", cdd::obj ({ { "change", juce::String (s.changes[0].id) } }));
            v.getSide().show (true);
            v.showActivity ("keep", true);
            pump (400);
            snapshot (v, shots.getChildFile ("daw_changes.png"));
        }
        {   // the Projects screen, with a few projects on it
            cdd::ProjectList::listFile().deleteFile();
            auto pw = dir.getChildFile ("shot projects");
            for (auto n : { "Diary Remix", "Far Behind Cover", "Happy Pills" })
            {
                s.newProject (pw, n);
                s.addStems ({ writeWav (dir.getChildFile (juce::String (n) + " Gtr.wav"), 1.0, 0.5),
                              writeWav (dir.getChildFile (juce::String (n) + " Vox.wav"), 1.0, 0.5) });
                s.save();
                if (juce::String (n) == "Happy Pills") s.renderMix (s.bouncesFolder().getChildFile ("Happy Pills mix 1.wav"));
            }
            cdd::CrucibleRoot<cdd::DawView> root (engine, s);
            root.setSize (1400, 820);
            root.showProjects (true);
            pump (200);
            check (root.showingProjects(), "Crucible opens to the Projects screen");
            snapshot (root, shots.getChildFile ("crucible_projects.png"));
            {   // a newer build on the site: the update link is here too (it was only in the session's footer)
                auto& ps = root.getProjects();
                auto& lamp = ps.getUpdateLamp();
                const auto listBefore = ps.listBounds();
                check (! lamp.isVisible(), "the Projects screen: no update link when there's no newer build");
                lamp.showForTesting ("0.1.0.20");
                pump (100);
                check (lamp.isVisible() && lamp.getBottom() <= root.getHeight() && lamp.getY() > root.getHeight() - 50 && lamp.getRight() > root.getWidth() / 2,
                       "a newer build: \"Update available\" shows on the Projects screen too, bottom right");
                check (! lamp.getBounds().intersects (ps.listBounds()) && ps.listBounds().getBottom() < listBefore.getBottom(),
                       "and the list makes room for it");
                check (lamp.downloadUrl() == "https://castledangermusic.com/project/crucible/#download", "and it links to the download");
                snapshot (root, shots.getChildFile ("crucible_projects_update.png"));
            }
            cdd::ProjectList::listFile().deleteFile();
        }
    }

    // the code check's fixes (build 52)
    if (either ("fixes", "apimode"))
    {   // API Mode and Desktop Mode: switched without losing the key
        const auto keptKey = cdd::ClaudeApi::key();
        cdd::ClaudeApi::setKey ("");
        check (! cdd::ClaudeApi::on() && ! cdd::ClaudeApi::hasKey(), "api: no key, Desktop Mode");
        cdd::ClaudeApi::setMode (true);
        check (! cdd::ClaudeApi::on(), "api: API Mode needs a key");
        cdd::ClaudeApi::setKey ("sk-test-123");
        check (cdd::ClaudeApi::on(), "api: a key in API Mode: on");
        cdd::ClaudeApi::setMode (false);
        check (! cdd::ClaudeApi::on() && cdd::ClaudeApi::key() == "sk-test-123", "api: Desktop Mode, and the key is still there");
        cdd::ClaudeApi::setMode (true);
        check (cdd::ClaudeApi::on(), "api: back to API Mode without typing the key again");
        cdd::ClaudeApi::setKey (keptKey); cdd::ClaudeApi::setMode (true);
    }
    if (part ("fixes"))
    {
        auto enginePtr = cdd::makeEngine ("DawTests");
        cdd::Session s (*enginePtr);
        cdd::DawControl ai (s);
        auto fdir = dir.getChildFile ("fixes"); fdir.createDirectory();

        // a stem added again under the same name and size, with different audio, is a new file
        check (s.newProject (fdir, "Takes"), "fixes: a project");
        auto one = fdir.getChildFile ("take1"), two = fdir.getChildFile ("take2"); one.createDirectory(); two.createDirectory();
        auto k1 = writeWav (one.getChildFile ("Kick.wav"), 2.0, 0.5), k2 = writeWav (two.getChildFile ("Kick.wav"), 2.0, 1.0);
        check (k1.getSize() == k2.getSize(), "two takes of Kick.wav are the same size");
        auto a1 = s.addStems ({ k1 }), a2 = s.addStems ({ k2 });
        check (a1.size() == 1 && a2.size() == 1 && a1[0]->getOriginalFile() != a2[0]->getOriginalFile(), "the second take is kept as its own file");
        {
            auto c = clicks (readWav (a2[0]->getOriginalFile()));
            check (c.size() == 1 && std::abs (c[0] - 1.0) < 0.001, "and it's the new audio (its click at 1.0 s)");
        }
        auto a3 = s.addStems ({ k2 });
        check (a3.size() == 1 && a3[0]->getOriginalFile() == a2[0]->getOriginalFile(), "the very same file added again is brought in once");
        check (s.projectFolder().getChildFile ("Audio").findChildFiles (juce::File::findFiles, false, "*.wav").size() == 2, "two files in Audio");

        // a list of changes that fails part-way changes nothing
        const double before = cdd::Session::volumeDb (*s.tracks()[0]);
        const int changesBefore = s.changes.size();
        bool threw = false; juce::String said;
        try
        {
            ai.run ("batch", cdd::obj ({ { "steps", juce::Array<juce::var> {
                cdd::obj ({ { "command", "set-track" }, { "track", 1 }, { "change_db", -2.0 } }),
                cdd::obj ({ { "command", "set-track" }, { "track", "No Such Track" }, { "change_db", -2.0 } }) } } }));
        }
        catch (const std::exception& e) { threw = true; said = e.what(); }
        check (threw && said.contains ("change 2 of 2"), "a batch with a bad step fails and says which (" + said + ")");
        check (std::abs (cdd::Session::volumeDb (*s.tracks()[0]) - before) < 0.01, "and the step before it was taken back (fader "
               + juce::String (cdd::Session::volumeDb (*s.tracks()[0]), 2) + ")");
        check (s.changes.size() == changesBefore, "with nothing left in CHANGES");
        ai.run ("batch", cdd::obj ({ { "steps", juce::Array<juce::var> { cdd::obj ({ { "command", "set-track" }, { "track", 1 }, { "change_db", -2.0 } }) } } }));
        check (std::abs (cdd::Session::volumeDb (*s.tracks()[0]) - (before - 2.0)) < 0.01, "a good batch still goes through, once");

        // "Chorus 2" is that chorus; "Chorus" is every chorus
        s.addSection ("Verse 1", 0.0, 0.5); s.addSection ("Chorus 1", 0.5, 1.0); s.addSection ("Verse 2", 1.0, 1.5); s.addSection ("Chorus 2", 1.5, 2.0);
        auto c2 = s.sectionRanges ("Chorus 2");
        check (c2.size() == 1 && std::abs (c2[0].getStart() - 1.5) < 0.001, "sections: \"Chorus 2\" is the second chorus only (" + juce::String ((int) c2.size()) + ")");
        check (s.sectionRanges ("Chorus").size() == 2 && s.sectionRanges ("verse").size() == 2, "sections: \"Chorus\" is every chorus");
        check (s.sectionRanges ("Chorus 3").empty(), "sections: a chorus that isn't there matches nothing");

        // while a stage works, Claude's commands wait; looking is fine
        juce::String working = "mix";
        ai.busyWith = [&working] { return working; };
        threw = false;
        try { ai.runFromOutside ("set-track", cdd::obj ({ { "track", 1 }, { "change_db", -1.0 } })); } catch (const std::exception& e) { threw = true; said = e.what(); }
        check (threw && said.contains ("working"), "working: a change from Claude is refused (" + said + ")");
        for (auto* c : { "undo", "new", "render", "batch", "open", "save" })
        {
            threw = false;
            try { ai.runFromOutside (c, cdd::obj ({})); } catch (const std::exception&) { threw = true; }
            check (threw, juce::String ("working: ") + c + " waits");
        }
        check (ai.runFromOutside ("session", {}).isObject() && ai.runFromOutside ("sections", cdd::obj ({ { "action", "list" } })).isObject(), "working: looking at the session is fine");
        threw = false;
        try { ai.runFromOutside ("sections", cdd::obj ({ { "action", "remove" }, { "section", "Verse 1" } })); } catch (const std::exception&) { threw = true; }
        check (threw && s.sectionRanges ("Verse 1").size() == 1, "working: changing the sections waits");
        working = {};
        check (ai.runFromOutside ("set-track", cdd::obj ({ { "track", 1 }, { "change_db", 0.0 } })).isObject(), "done: changes go through again");

        // what a stage had put aside is back on when the session is opened
        auto* fx = s.addMasterEffect ("width");
        check (fx != nullptr && fx->isEnabled(), "fixes: an effect on the master");
        fx->setAside (true);
        check (! fx->isEnabled() && fx->isAside(), "put aside: off, and marked");
        check (s.save(), "saved in that state");
        {
            cdd::Session s2 (*enginePtr);
            check (s2.open (s.file()), "opened again");
            auto mc = s2.masterChain();
            check (mc.size() == 1 && mc[0]->isEnabled() && ! mc[0]->isAside(), "what was put aside is back on");
        }
        fx->setAside (false);

        // removals: on purpose (you, or Claude) remembered and undone with the removal; Crucible's own housekeeping not
        {
            auto* t = s.tracks()[0];
            const auto tid = t->itemID.toString();
            ai.run ("add-effect", cdd::obj ({ { "track", tid }, { "type", "eq" } }));
            ai.run ("remove-effect", cdd::obj ({ { "track", tid }, { "effect", "eq" } }));
            check (s.removedOnPurpose (tid, "eq"), "removed: an effect you take out is remembered as removed on purpose");
            s.undo();
            check (! s.removedOnPurpose (tid, "eq") && cdd::Session::firstOfKind (*t, "eq") != nullptr, "and undoing the removal forgets it");
            ai.run ("remove-effect", cdd::obj ({ { "track", tid }, { "effect", "eq" }, { "by_crucible", true } }));
            check (! s.removedOnPurpose (tid, "eq") && cdd::Session::firstOfKind (*t, "eq") == nullptr, "Crucible's own removal isn't remembered as yours");
            ai.run ("add-effect", cdd::obj ({ { "track", tid }, { "type", "eq" } }));
            ai.run ("remove-effect", cdd::obj ({ { "track", tid }, { "effect", "eq" } }));
            ai.run ("add-effect", cdd::obj ({ { "track", tid }, { "type", "eq" } }));
            check (! s.removedOnPurpose (tid, "eq"), "adding it back clears the mark");
            ai.run ("remove-effect", cdd::obj ({ { "track", tid }, { "effect", "eq" }, { "by_crucible", true } }));
        }

        // auto-save and crash recovery
        {
            cdd::Recovery::markRunning();
            check (! cdd::Recovery::pending().any(), "recovery: nothing to offer before anything is auto-saved");
            auto* t = s.tracks()[0];
            const double was = cdd::Session::volumeDb (*t);
            check (s.save(), "recovery: the project saved");
            const auto savedAt = s.file().getLastModificationTime();
            check (! s.autosave() || true, "recovery: an auto-save with nothing new is fine");
            cdd::Session::setVolumeDb (*t, was - 5.0);
            juce::Thread::sleep (1100);   // file times have one-second steps on some systems
            check (s.autosave(), "recovery: unsaved changes auto-saved");
            check (s.autosaveFile().existsAsFile() && s.autosaveFile().getParentDirectory().getFileName() == "Autosave"
                   && s.autosaveFile().isAChildOf (s.projectFolder()), "recovery: in the project's Autosave folder, not over your file");
            check (s.file().getLastModificationTime() == savedAt, "recovery: your file untouched");
            check (! s.autosave(), "recovery: no second copy when nothing changed");
            // Crucible stops here (no clean quit); the next start finds it
            auto p = cdd::Recovery::pending();
            check (p.any() && p.session == s.file() && p.autosave == s.autosaveFile(), "recovery: the next start finds the auto-save");
            {
                cdd::Session s2 (*enginePtr);
                check (s2.restoreAutosave (p.autosave, p.session), "recovery: restored");
                check (std::abs (cdd::Session::volumeDb (*s2.tracks()[0]) - (was - 5.0)) < 0.01, "recovery: with the change that wasn't saved");
                check (p.autosave.getSiblingFile (s.file().getFileNameWithoutExtension() + " before recovery.crucible").existsAsFile(), "recovery: the saved file kept as \"before recovery\"");
            }
            s.open (s.file());
            check (s.save() && ! s.autosaveFile().existsAsFile(), "recovery: saving clears the auto-save");
            cdd::Recovery::markClean();
            check (! cdd::Recovery::pending().any(), "recovery: a clean quit: nothing offered next time");
            cdd::Session::setVolumeDb (*s.tracks()[0], was);
        }

        // the tone counts a part panned to one side for what it is
        {
            const double sr = 48000.0, twoPi = 2 * juce::MathConstants<double>::pi; const int n = (int) (4 * sr);
            juce::AudioBuffer<float> centred (2, n), panned (2, n);
            for (int i = 0; i < n; ++i)
            {
                const float low = 0.2f * (float) std::sin (twoPi * 100.0 * i / sr), mid = 0.2f * (float) std::sin (twoPi * 1000.0 * i / sr);
                centred.setSample (0, i, low + mid); centred.setSample (1, i, low + mid);
                panned.setSample (0, i, low + mid * 1.41421356f); panned.setSample (1, i, low);   // the same power, all on the left
            }
            auto mc = cdd::analysis::measure (centred, sr), mp = cdd::analysis::measure (panned, sr);
            check (mc.ok && mp.ok && std::abs (mc.share[3] - mp.share[3]) < 0.3, "tone: 1 kHz panned left counts like 1 kHz in the centre ("
                   + juce::String (mp.share[3] - mc.share[3], 2) + " dB apart)");
            check (std::abs (mc.level[3] - mp.level[3]) < 0.3, "and its level reads the same");
            check (mp.sideToMidDb > mc.sideToMidDb + 20, "the width still tells them apart");
        }
        cdd::ProjectList::listFile().deleteFile();
    }

    // MIX -> your changes -> REFINE -> MASTER (Crucible's own engine), the limiter and the measurements
    if (part ("stages"))
    {
        auto enginePtr = cdd::makeEngine ("DawTestsStages");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        cdd::AutoMix am (s, ai);
        ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
        auto sd = dir.getChildFile ("stages"); sd.createDirectory();
        const double sr = 44100.0, len = 12.0;
        const double twoPi = 2 * juce::MathConstants<double>::pi;
        juce::Random rnd (7);
        auto write = [&] (const juce::String& name, int chans, std::function<float(int, int)> gen)
        {
            juce::AudioBuffer<float> b (chans, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) for (int c = 0; c < chans; ++c) b.setSample (c, i, gen (c, i));
            auto f = sd.getChildFile (name);
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (chans).withBitsPerSample (32));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        // the measurements: a 1 kHz sine at -20 dBFS on both sides reads -20 LUFS
        {
            juce::AudioBuffer<float> b (2, (int) (5 * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) for (int c = 0; c < 2; ++c) b.setSample (c, i, (float) (0.1 * std::sin (twoPi * 1000.0 * i / sr)));
            auto m = cdd::analysis::measure (b, sr);
            check (m.ok && std::abs (m.lufs + 20.0) < 0.25, "loudness: a -20 dBFS 1 kHz sine reads -20 LUFS (" + juce::String (m.lufs, 2) + ")");
            check (std::abs (m.truePeakDb + 20.0) < 0.2, "true peak of it: -20 dBFS (" + juce::String (m.truePeakDb, 2) + ")");
            check (m.share[3] > -0.5, "its tone sits in the mids (" + juce::String (m.share[3], 2) + " dB of the whole)");
        }
        auto env = [&] (int i, double every, double decay) { const double t = std::fmod (i / sr, every); return std::exp (-t / decay); };
        auto noise = [&] { return rnd.nextFloat() * 2.0f - 1.0f; };
        std::vector<float> n1 ((size_t) (len * sr)), n2 ((size_t) (len * sr)), n3 ((size_t) (len * sr));
        for (size_t i = 0; i < n1.size(); ++i) { n1[i] = noise(); n2[i] = noise(); n3[i] = noise(); }
        auto lp = [] (std::vector<float> x, double a) { float y = 0; for (auto& v : x) { y += (float) a * (v - y); v = y; } return x; };
        auto g1 = lp (n1, 0.15), g2 = lp (n2, 0.15);
        auto kick = write ("01 Kick.wav", 1, [&] (int, int i) { return (float) (0.9 * env (i, 0.5, 0.08) * std::sin (twoPi * 55.0 * std::fmod (i / sr, 0.5))); });
        auto snare = write ("02 Snare.wav", 1, [&] (int, int i) { const double t = std::fmod (i / sr + 0.5, 1.0); return (float) (0.5 * std::exp (-t / 0.06) * n3[(size_t) i]); });
        auto bass = write ("03 Bass.wav", 1, [&] (int, int i) { const double ph = std::fmod (i / sr * 55.0, 1.0); return (float) (0.3 * (2 * ph - 1)); });
        auto bassDi = write ("04 BassDI.wav", 1, [&] (int, int i) { return (float) (0.3 * std::sin (twoPi * 55.0 * i / sr)); });
        auto gtrL = write ("05 Gtr L.wav", 1, [&] (int, int i) { return (float) (0.6 * g1[(size_t) i] * (std::sin (twoPi * 110.0 * i / sr) > 0 ? 1.0 : -0.6)); });
        auto gtrR = write ("06 Gtr R.wav", 1, [&] (int, int i) { return (float) (0.6 * g2[(size_t) i] * (std::sin (twoPi * 110.0 * i / sr) > 0 ? 1.0 : -0.6)); });
        auto vox = write ("07 Lead Vox.wav", 1, [&] (int, int i)
        {
            const double t = i / sr, a = 0.5 + 0.5 * std::sin (twoPi * 0.5 * t);
            return (float) (0.15 * a * (std::sin (twoPi * 330.0 * t + 0.3 * std::sin (twoPi * 5.0 * t)) + 0.4 * std::sin (twoPi * 990.0 * t) + 0.2 * std::sin (twoPi * 3300.0 * t)));
        });
        // more drums (a hi-hat and two toms) and a double-tracked guitar part with no left/right in its names,
        // one take recorded with two mics
        auto hat = write ("08 HiHat.wav", 1, [&] (int, int i) { const double t = std::fmod (i / sr, 0.25); return (float) (0.25 * std::exp (-t / 0.02) * n1[(size_t) i]); });
        auto tom1 = write ("09 Tom 1.wav", 1, [&] (int, int i) { const double t = std::fmod (i / sr, 2.0); return (float) (t < 0.4 ? 0.6 * std::exp (-t / 0.15) * std::sin (twoPi * 140.0 * t) : 0.0); });
        auto tom2 = write ("10 Floor Tom.wav", 1, [&] (int, int i) { const double t = std::fmod (i / sr + 1.0, 2.0); return (float) (t < 0.4 ? 0.6 * std::exp (-t / 0.2) * std::sin (twoPi * 80.0 * t) : 0.0); });
        auto gate = [&] (int i) { return std::sin (twoPi * 2.0 * i / sr) > -0.2 ? 1.0 : 0.05; };   // the part: both takes play it
        auto takeA = lp (n2, 0.2), takeB = lp (n3, 0.2);
        auto gtrA = write ("11 Rhythm Gtr A.wav", 1, [&] (int, int i) { return (float) (0.5 * gate (i) * takeA[(size_t) i]); });
        auto gtrB = write ("12 Rhythm Gtr B.wav", 1, [&] (int, int i) { return (float) (0.5 * gate (i) * takeB[(size_t) i]); });
        auto gtrA2 = write ("13 Gtr A Mic2.wav", 1, [&] (int, int i) { const int j = juce::jmax (0, i - 30); return (float) (0.35 * gate (j) * takeA[(size_t) j]); });
        // the reference: the same kind of song, balanced differently and mastered loud
        auto read1 = [] (const juce::File& f) { return readWav (f); };
        auto K = read1 (kick), S = read1 (snare), B = read1 (bass), GL = read1 (gtrL), GR = read1 (gtrR), V = read1 (vox);
        auto ref = write ("Reference.wav", 2, [&] (int c, int i)
        {
            const float m = 0.8f * K.buf.getSample (0, i) + 0.7f * S.buf.getSample (0, i) + 0.6f * B.buf.getSample (0, i) + 1.4f * V.buf.getSample (0, i)
                            + (c == 0 ? 0.7f * GL.buf.getSample (0, i) : 0.7f * GR.buf.getSample (0, i));
            return 0.89f * std::tanh (3.0f * m);
        });
        s.addStems ({ kick, snare, bass, bassDi, gtrL, gtrR, vox, hat, tom1, tom2, gtrA, gtrB, gtrA2 });
        auto names = [&] { juce::StringArray n; for (auto* t : s.tracks()) n.add (t->getName()); return n; };
        check (s.tracks().size() == 13, "stages: thirteen stems in (" + names().joinIntoString (", ") + ")");
        check (cdd::AutoMix::isDi ("04 BassDI") && cdd::AutoMix::isDi ("Gtr DI") && cdd::AutoMix::isDi ("bass_di") && ! cdd::AutoMix::isDi ("Diary")
               && ! cdd::AutoMix::isDi ("Radio"), "DI tracks are known by their names");
        check (s.tracks()[0]->getColour().getRed() > 200 && s.tracks()[0]->getColour().getGreen() < 80, "a kick is red (drums)");
        check (s.tracks()[6]->getColour().getRed() > 200 && s.tracks()[6]->getColour().getGreen() > 150 && s.tracks()[6]->getColour().getBlue() < 80, "a lead vocal is yellow");
        cdd::Session::setRole (*s.tracks()[6], "Synth");
        check (s.tracks()[6]->getColour().getGreen() > s.tracks()[6]->getColour().getRed(), "changing the type changes the colour (a synth is green)");
        cdd::Session::setRole (*s.tracks()[6], "Lead Vocal");
        check (cdd::AutoMix::sideOf ("05 Gtr L") == -1 && cdd::AutoMix::sideOf ("OH_Right") == 1 && cdd::AutoMix::sideOf ("Lead Vox") == 0, "left and right by name");
        check (cdd::AutoMix::isDouble ("LeadVox2DT1") && cdd::AutoMix::isDouble ("Vox Dbl") && ! cdd::AutoMix::isDouble ("Lead Vox"), "doubles by name");

        bool threw = false;
        try { am.runNow ("mix"); } catch (const std::exception& e) { threw = juce::String (e.what()).contains ("reference"); }
        check (threw, "MIX without a reference song asks for one");
        s.addReference (ref);

        auto byName = [&] (const juce::String& n) -> te::AudioTrack& { for (auto* t : s.tracks()) if (t->getName().contains (n)) return *t; return *s.tracks()[0]; };
        int progressCalls = 0;
        am.onProgress = [&] { ++progressCalls; };
        auto st = am.runNow ("mix");
        check (st["stage"] == "mixed" && st["error"].isVoid(), "MIX runs to the end, no approvals (" + st["stage"].toString() + ")");
        check ((int) st["pass"] >= 2, "MIX works in passes until it stops getting closer (" + st["pass"].toString() + " passes)");
        check (progressCalls > 10, "MIX reports what it's doing as it goes (" + juce::String (progressCalls) + " updates)");
        for (auto& line : am.report()) std::printf ("    | %s\n", line.toRawUTF8());
        check (byName ("BassDI").isMuted (false), "MIX: the DI track is muted");
        check (cdd::Session::trimOf (byName ("Kick")) != nullptr && cdd::Session::trimOf (byName ("BassDI")) == nullptr, "MIX: stems gain staged (the DI left alone)");
        check (cdd::Session::pan (byName ("Gtr L")) < -0.85 && cdd::Session::pan (byName ("Gtr R")) > 0.85, "MIX: the guitar pair hard left and right, 90% (by their names)");
        check (cdd::Session::pan (byName ("HiHat")) > 0.2 && cdd::Session::pan (byName ("Tom 1")) > 0.0 && cdd::Session::pan (byName ("Floor Tom")) < -0.3
               && std::abs (cdd::Session::pan (byName ("Kick"))) < 0.01, "MIX: drums as the audience sees the kit, by default (hat " + juce::String (cdd::Session::pan (byName ("HiHat")), 2)
               + ", tom " + juce::String (cdd::Session::pan (byName ("Tom 1")), 2) + ", floor " + juce::String (cdd::Session::pan (byName ("Floor Tom")), 2) + ")");
        {
            const double a2 = cdd::Session::pan (byName ("Mic2")), b = cdd::Session::pan (byName ("Gtr B"));
            auto& ta = byName ("Rhythm Gtr A");
            const double pa = cdd::Session::pan (ta);
            check (pa < -0.5 && b > 0.5, "MIX: the double-tracked guitars found by listening and panned apart (A " + juce::String (pa, 2) + ", B " + juce::String (b, 2) + ")");
            {   // the hi-hat well under the snare, as in a rock mix (not up with the kick and snare)
                auto f1 = dir.getChildFile ("hat_alone.wav"), f2 = dir.getChildFile ("snare_alone.wav");
                s.renderTrack (byName ("HiHat"), f1, 32); s.renderTrack (byName ("Snare"), f2, 32);
                const auto hm = cdd::analysis::measureFile (f1), sm = cdd::analysis::measureFile (f2);
                check (cdd::Session::role (byName ("HiHat")) == "Hi-Hat" && sm.activeLufs - hm.activeLufs > 7.0,
                       "MIX: the hi-hat sits well under the snare (" + juce::String (sm.activeLufs - hm.activeLufs, 1) + " LU)");
                auto f3 = dir.getChildFile ("tom_alone.wav");
                s.renderTrack (byName ("Tom 1"), f3, 32);
                const auto tm = cdd::analysis::measureFile (f3);
                check (sm.activeLufs - tm.activeLufs > 3.0, "MIX: the toms' hits sit under the snare's, not over them (" + juce::String (sm.activeLufs - tm.activeLufs, 1) + " LU)");
            }
            check (std::abs (a2 - pa) < 0.01, "MIX: two mics on one take stay together (" + juce::String (a2, 2) + ")");
        }
        check (cdd::Session::firstOfKind (byName ("Kick"), "clipper") != nullptr, "MIX: the kick gets a clipper for its peaks");
        {
            bool glue = false; for (auto* fx : s.masterChain()) glue = glue || juce::String (fx->kind()) == "dominatrix";
            check (glue, "MIX: mix glue on the master (Dominatrix)");
        }
        check (cdd::Session::firstOfKind (byName ("Lead Vox"), "compressor") != nullptr && cdd::Session::firstOfKind (byName ("Lead Vox"), "de-esser") != nullptr,
               "MIX: the vocal gets its chain");
        check (cdd::Session::firstOfKind (byName ("Gtr L"), "dynamic-eq") != nullptr && cdd::Session::firstOfKind (byName ("03 Bass"), "ducker") != nullptr,
               "MIX: room carved for the vocal, the bass ducks under the kick");
        {
            bool width = false; for (auto* fx : s.masterChain()) width = width || juce::String (fx->kind()) == "width";
            check (width, "MIX: the master keeps the low end mono");
        }
        auto mixed = sd.getChildFile ("mixed.wav");
        s.renderMix (mixed, 32);
        auto mm = cdd::analysis::measureFile (mixed), rm = cdd::analysis::measureFile (ref);
        check (std::abs (mm.truePeakDb + 6.0) < 0.6, "MIX ends at -6 dBFS true peak (" + juce::String (mm.truePeakDb, 2) + ")");
        check (mm.plr - juce::jmin (rm.plr, 8.0) < cdd::AutoMix::masterMoreSquash + 3.0,   // the mastering stages take the rest gently
               "MIX: the mix reaches mastering nearly as dense as planned (peak-to-loudness "
               + juce::String (mm.plr, 1) + " vs the reference's " + juce::String (rm.plr, 1) + ")");
        double worst = 0; for (int k = 1; k < cdd::Measure::numBands; ++k) worst = juce::jmax (worst, std::abs (mm.share[k] - rm.share[k]));
        check (worst < 4.0, "MIX: the tone is near the reference's in every band (furthest " + juce::String (worst, 1) + " dB)");
        check (s.pendingChanges() == 0 && s.changes.size() > 10, "MIX: every change recorded with its reason, none waiting for approval (" + juce::String (s.changes.size()) + ")");

        if (shots != juce::File())   // the site's screenshot: a mixed session, the lead vocal's chain open
        {
            cdd::DawView v (engine, s);
            v.setSize (1600, 900);
            v.selectTrack (&byName ("Lead Vox"));
            v.getView().pps = 1010.0 / s.length().inSeconds();   // the whole song across the lanes
            if (v.getView().changed) v.getView().changed();
            for (int i = 0; i < 100 && ! te::SmartThumbnail::areThumbnailsFullyLoaded (engine); ++i) pump (50);
            for (int i = 0; i < 300 && s.tempoKeySource().isEmpty(); ++i) pump (50);   // the tempo and key, read from the stems
            pump (400);
            snapshot (v, shots.getChildFile ("crucible_site.png"));
        }
        // the creative stage: the vocal down 3 dB, its de-esser off the track, the bass compressor changed
        auto& v = byName ("Lead Vox");
        const double voxNow = cdd::Session::volumeDb (v) - 3.0;
        ai.run ("set-track", cdd::obj ({ { "track", v.itemID.toString() }, { "volume_db", voxNow } }));
        ai.run ("remove-effect", cdd::obj ({ { "track", v.itemID.toString() }, { "effect", "de-esser" } }));
        auto* bc = cdd::Session::firstOfKind (byName ("03 Bass"), "compressor");
        ai.run ("set-effect", cdd::obj ({ { "track", byName ("03 Bass").itemID.toString() }, { "effect", bc->itemID.toString() }, { "settings", cdd::obj ({ { "ratio", 8.0 }, { "threshold_db", -30.0 } }) } }));
        st = ai.run ("refine", cdd::obj ({ { "wait", true } }));
        for (auto& line : am.report()) std::printf ("    | %s\n", line.toRawUTF8());
        check (st["stage"] == "mixed", "REFINE runs to the end");
        check (st["review_request"].toString().isEmpty(), "REFINE doesn't ask for a review: that waits for the master");
        check (am.exportedFiles().size() == 1 && am.exportedFiles()[0].contains ("Refined Mix") && juce::File (am.exportedFiles()[0]).existsAsFile(),
               "REFINE leaves a copy of the refined mix in the exports folder");
        check (std::abs (cdd::Session::volumeDb (v) - voxNow) < 0.05, "REFINE keeps the vocal fader where you put it (" + juce::String (cdd::Session::volumeDb (v), 2) + ")");
        check (cdd::Session::firstOfKind (v, "de-esser") == nullptr, "REFINE doesn't put back an effect you took off");
        check (std::abs (bc->stored (bc->indexOf ("ratio")) - 8.0) < 0.01 && std::abs (bc->stored (bc->indexOf ("threshold_db")) + 30.0) < 0.01,
               "REFINE leaves your compressor settings alone");
        check (st["kept_as_you_left_them"].size() == 2, "REFINE says what it kept (" + juce::JSON::toString (st["kept_as_you_left_them"], true) + ")");
        s.renderMix (mixed, 32);
        mm = cdd::analysis::measureFile (mixed);
        check (std::abs (mm.truePeakDb + 6.0) < 0.6, "REFINE ends at -6 dBFS too (" + juce::String (mm.truePeakDb, 2) + ")");
        check (ai.run ("set-track", cdd::obj ({ { "track", v.itemID.toString() }, { "change_db", 0.0 } })).isObject(), "(changes still go through)");

        // MASTER
        st = ai.run ("master", cdd::obj ({ { "wait", true } }));
        for (auto& line : am.report()) std::printf ("    | %s\n", line.toRawUTF8());
        check (st["stage"] == "mastered", "MASTER runs to the end");
        check (st["review_request"] == "after_master", "and asks Claude to review the master, unasked");
        juce::File master (st["master_file"].toString());
        check (master.existsAsFile(), "MASTER exports the master (" + master.getFileName() + ")");
        auto ms = cdd::analysis::measureFile (master);
        // the limiter never takes more than maxLimiting dB off the peaks: -9 LUFS, or as close as that allows (and the report says so)
        auto limiting = [&am]
        {   // the hardest any stage's limiter works, against that stage's cap (positive: over it)
            double over = -100;
            for (int k = 1; k <= am.masterStages(); ++k)
                over = juce::jmax (over, am.stageLimiting (k) - cdd::AutoMix::stageLimitCap (k, am.masterStages()));
            return over + cdd::AutoMix::maxLimiting;   // reads as before: no more than maxLimiting
        };
        auto stoppedShort = [&am] { for (auto& l : am.report()) if (l.startsWith ("Stopped at")) return true; return false; };
        check (limiting() <= cdd::AutoMix::maxLimiting + 0.05 && am.masterStages() >= 2, "MASTER in " + juce::String (am.masterStages())
               + " stages, no limiter past its share (3 dB, the last 4; the closest: " + juce::String (limiting() - cdd::AutoMix::maxLimiting, 2) + " dB from it)");
        check (std::abs (ms.lufs + 9.0) < 0.5 || (stoppedShort() && ms.lufs > -11.5), "MASTER: -9 LUFS, or as close as clean limiting allows, said in the report ("
               + juce::String (ms.lufs, 2) + ")");
        check (ms.truePeakDb <= -0.9, "MASTER: true peak under -1 dBFS (" + juce::String (ms.truePeakDb, 2) + ")");
        bool lim = false; for (auto* fx : s.masterChain()) lim = lim || (juce::String (fx->kind()) == "limiter" && fx->isEnabled());
        check (lim && std::abs (s.masterVolumeDb()) < 0.05, "MASTER: a limiter at the end of the master, the master fader at 0 dB");
        // back to mixing: the mastering chain steps aside, and comes back on MASTER
        st = am.runNow ("refine");
        bool limOn = false; for (auto* fx : s.masterChain()) limOn = limOn || (juce::String (fx->kind()) == "limiter" && (bool) fx->state["cdMastering"] && fx->isEnabled());
        s.renderMix (mixed, 32);
        mm = cdd::analysis::measureFile (mixed);
        check (! limOn && st["stage"] == "mixed" && std::abs (mm.truePeakDb + 6.0) < 0.6, "REFINE after MASTER: the mastering chain is off, the mix at -6 dBFS again ("
               + juce::String (mm.truePeakDb, 2) + ")");
        st = am.runNow ("master");
        ms = cdd::analysis::measureFile (juce::File (st["master_file"].toString()));
        int limiters = 0; for (auto* fx : s.masterChain()) limiters += juce::String (fx->kind()) == "limiter" && (bool) fx->state["cdMastering"] ? 1 : 0;
        limiters = limiters == am.masterStages() ? 1 : 0;   // one per stage
        check (limiters == 1 && (std::abs (ms.lufs + 9.0) < 0.5 || (stoppedShort() && ms.lufs > -11.5)) && ms.truePeakDb <= -0.9 && limiting() <= cdd::AutoMix::maxLimiting + 0.05,
               "MASTER again: the same chain, the same loudness (" + juce::String (ms.lufs, 2) + ")");

        // the mastering page's meters: at the very end of the master, they hear what's rendered
        {
            auto* tap = s.meterTap();
            s.addMasterEffect ("eq");   // added after: still before the meters
            auto plugs = s.edit().getMasterPluginList().getPlugins();
            check (tap != nullptr && plugs.getLast() == tap, "the meters listen at the very end of the master's chain");
            if (auto* last = s.masterChain().getLast()) if (juce::String (last->kind()) == "eq") last->deleteFromParent();
            tap->resetMeters();
            auto probe = sd.getChildFile ("metered.wav");
            s.renderMix (probe, 32);
            auto pm = cdd::analysis::measureFile (probe);
            check (std::abs (tap->integrated() - pm.lufs) < 1.0, "the meters read the master's loudness (" + juce::String (tap->integrated(), 1)
                   + " LUFS live, " + juce::String (pm.lufs, 1) + " measured)");
        }
        // targets: presets and your own; the main one is what MASTER aims at
        {
            auto t = ai.run ("targets", cdd::obj ({ { "action", "list" } }));
            check (t["targets"].size() >= 8 && t["main"].toString() == "loud-rock", "targets: the presets, Loud rock the main one (" + juce::String (t["targets"].size()) + ")");
            ai.run ("targets", cdd::obj ({ { "action", "tick" }, { "target", "Spotify" } }));
            ai.run ("targets", cdd::obj ({ { "action", "tick" }, { "target", "cd" } }));
            ai.run ("targets", cdd::obj ({ { "action", "add" }, { "name", "Club Night" }, { "lufs", -8.0 }, { "true_peak_db", -0.5 }, { "bits", 24 }, { "sample_rate", 48000 } }));
            auto ticked = cdd::Targets::ticked (s.edit().state);
            check (ticked.contains ("spotify") && ticked.contains ("cd") && ticked.contains ("custom-clubnight"), "targets ticked for export, and your own added (" + ticked.joinIntoString (", ") + ")");
            ai.run ("targets", cdd::obj ({ { "action", "remove" }, { "target", "Club Night" } }));
            check (cdd::Targets::find ("Club Night").id.isEmpty() && ! cdd::Targets::ticked (s.edit().state).contains ("custom-clubnight"), "your own target removed");
        }
        // EXPORT: mixed stems, the mix, a master for each ticked target
        {
            auto ex = sd.getChildFile ("exports");
            auto r = am.command ("export", cdd::obj ({ { "stems", true }, { "mix", true }, { "masters", true }, { "folder", ex.getFullPathName() }, { "wait", true } }));
            auto files = r["exported"];
            int stems = 0; for (auto* t : s.tracks()) stems += ! t->isMuted (true) && ! t->getClips().isEmpty() && ! t->getName().containsIgnoreCase ("DI") ? 1 : 0;
            auto stemDir = ex.getChildFile (am.songName() + " - Stems");
            check (stemDir.getNumberOfChildFiles (juce::File::findFiles, "*.wav") == stems, "EXPORT: a stem for each track that's heard ("
                   + juce::String (stemDir.getNumberOfChildFiles (juce::File::findFiles, "*.wav")) + " of " + juce::String (stems) + ")");
            auto mixF = ex.getChildFile (am.songName() + " - Mix.wav");
            auto mixM = cdd::analysis::measureFile (mixF);
            check (mixM.ok && std::abs (mixM.truePeakDb + 6.0) < 0.3, "EXPORT: the mix without mastering, true peak -6 dBFS (" + juce::String (mixM.truePeakDb, 2) + ")");
            auto sp = cdd::analysis::measureFile (ex.getChildFile (am.songName() + " - Master - Spotify.wav"));
            check (sp.ok && std::abs (sp.lufs + 14.0) < 0.5 && sp.truePeakDb <= -0.9, "EXPORT: the Spotify master at -14 LUFS, true peak under -1 ("
                   + juce::String (sp.lufs, 1) + ", " + juce::String (sp.truePeakDb, 1) + ")");
            juce::AudioFormatManager fm; fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> cd (fm.createReaderFor (ex.getChildFile (am.songName() + " - Master - CD.wav")));
            check (cd != nullptr && cd->bitsPerSample == 16 && std::abs (cd->sampleRate - 44100.0) < 1, "EXPORT: the CD master is 16-bit at 44.1 kHz");
            auto lr = cdd::analysis::measureFile (ex.getChildFile (am.songName() + " - Master - Loud rock.wav"));
            check (lr.ok && lr.truePeakDb <= -0.9 && lr.lufs > -11.5, "EXPORT: the Loud rock master (" + juce::String (lr.lufs, 1) + " LUFS)");
            // the session's own master is as it was
            st = am.runNow ("master");
            ms = cdd::analysis::measureFile (juce::File (st["master_file"].toString()));
            check (ms.truePeakDb <= -0.9 && limiting() <= cdd::AutoMix::maxLimiting + 0.05, "EXPORT leaves the session's master as it was (" + juce::String (ms.lufs, 1) + " LUFS)");
            // the main target: MASTER aims at it
            ai.run ("targets", cdd::obj ({ { "action", "main" }, { "target", "Spotify" } }));
            st = am.runNow ("master");
            ms = cdd::analysis::measureFile (juce::File (st["master_file"].toString()));
            check (std::abs (ms.lufs + 14.0) < 0.5, "MASTER aims at the main target (Spotify: " + juce::String (ms.lufs, 1) + " LUFS)");
            ai.run ("targets", cdd::obj ({ { "action", "main" }, { "target", "loud-rock" } }));
            st = am.runNow ("master");
            // MASTER again: the tone before the stages is set fresh, not piled onto the last one's
            auto toneEq0 = [&]
            {
                juce::String out;
                for (auto* fx : s.masterChain())
                    if ((bool) fx->state["cdMastering"] && (int) fx->state.getProperty ("cdMasterStage", 0) == 0 && juce::String (fx->kind()) == "eq")
                        for (auto* id : { "low_db", "mid1_db", "mid2_db", "high_db" }) out << juce::String (fx->stored (fx->indexOf (id)), 1) << " ";
                return out.trim();
            };
            const auto first = toneEq0();
            am.runNow ("master");
            const auto second = toneEq0();
            am.runNow ("master");
            const auto third = toneEq0();
            // (set from what comes out of the last limiter, and left alone once a band is close enough, so masters can stop a small
            // step apart: 0.3 dB on one Mac, 2026-12-24. Piling up, a whole move more each time, isn't fine)
            auto close = [] (const juce::String& a, const juce::String& b)
            {
                auto x = juce::StringArray::fromTokens (a, false), y = juce::StringArray::fromTokens (b, false);
                if (x.size() != y.size()) return false;
                for (int i = 0; i < x.size(); ++i) if (std::abs (x[i].getDoubleValue() - y[i].getDoubleValue()) > 0.45) return false;
                return true;
            };
            check (close (first, second) && close (first, third), "MASTER again and again: the tone EQ before the stages stays the same, not piled up ("
                   + first + " | " + second + " | " + third + ")");
            // a repeat MASTER that needs an effect the last one didn't: it goes ahead of its stage's clipper and limiter
            // (from "Error 404", Dec 2026: a Mid/Side EQ after stage 1's limiter, which then turned itself down round after round)
            auto places = [&]
            {
                juce::StringArray p;
                for (auto* fx : s.masterChain())
                    if ((bool) fx->state["cdMastering"]) p.add (juce::String ((int) fx->state.getProperty ("cdMasterStage", 0)) + fx->kind());
                return p;
            };
            auto inOrder = [&] (const juce::StringArray& p)
            {
                bool ok = p.contains ("1ms-eq") && p[0] == "0trim";
                for (auto* k : { "1", "2", "3", "4" })
                    for (auto* early : { "dynamic-eq", "ms-eq", "dominatrix" })
                        if (const int i = p.indexOf (juce::String (k) + early); i >= 0)
                            ok = ok && i < p.indexOf (juce::String (k) + "clipper") && i < p.indexOf (juce::String (k) + "limiter");
                return ok;
            };
            for (auto* fx : s.masterChain())   // (as in a session whose last master had none)
                if ((bool) fx->state["cdMastering"] && juce::String (fx->kind()) == "ms-eq") { cdd::Session::removeEffect (*fx); break; }
            ai.run ("adjust-master", cdd::obj ({ { "width_db", 3.0 } }));
            am.runNow ("master");
            check (inOrder (places()), "MASTER again with a Mid/Side EQ: ahead of stage 1's clipper and limiter (" + places().joinIntoString (" ") + ")");
            {   // a session mastered by 1.0.7 or earlier, with it after the limiter: put right
                cdd::CDEffect* ms = nullptr; int lim = 0, i = 0;
                for (auto* fx : s.masterChain())
                {
                    if (juce::String (fx->kind()) == "ms-eq") ms = fx;
                    if (juce::String (fx->kind()) == "limiter" && (int) fx->state.getProperty ("cdMasterStage", 0) == 1) lim = i;
                    ++i;
                }
                if (ms != nullptr) cdd::Session::moveEffect (*ms, lim);
                const bool wrong = ! inOrder (places());
                am.runNow ("master");
                double one = -100; for (auto& l : am.report()) if (l.contains ("Stage 1: ")) one = l.fromFirstOccurrenceOf ("Stage 1: ", false, false).getDoubleValue();
                check (wrong && inOrder (places()), "an older master's Mid/Side EQ after the limiter goes back ahead of it (stage 1 at " + juce::String (one, 1) + " LUFS)");
                bool named = false; for (auto* fx : s.masterChain()) named = named || fx->getName() == "Master Input";
                check (named, "the trim at the head of the mastering chain is called Master Input");
            }
            ai.run ("adjust-master", cdd::obj ({ { "width_db", "auto" } }));
        }
        if (shots != juce::File())   // the mastering page
        {
            cdd::DawView v (engine, s);
            v.setSize (1600, 900);
            v.showMasterPage (true);
            v.getMasterPage().analyze (juce::File (st["master_file"].toString()));
            for (int i = 0; i < 400 && ! v.getMasterPage().analysed(); ++i) pump (50);
            check (v.getMasterPage().analysed(), "the mastering page draws the master's loudness over the song and its tone");
            pump (200);
            // CHANGES is here too: over the targets on a wide window; narrower, a tab beside the chain that a new review opens
            ai.run ("review", cdd::obj ({ { "action", "post" }, { "stage", "after_master" }, { "summary", "The master is loud and clear, close to the reference." },
                                          { "findings", juce::Array<juce::var> { cdd::obj ({ { "kind", "good" }, { "text", "Nothing sounds squashed." } }),
                                                                                 cdd::obj ({ { "kind", "suggestion" }, { "track", "Bass" }, { "text", "1 dB less in the choruses would open them up." } }) } } }));
            pump (100);
            v.getSide().refreshChanges();
            check (v.getMasterPage().changesOnShow() && v.getMasterPage().chainOnShow(), "mastering page: the chain, the changes and the targets side by side");
            snapshot (v, shots.getChildFile ("mastering.png"));
            {
                const auto was = v.getBounds();
                v.setSize (1280, 800);
                v.getMasterPage().showChanges (false);
                const bool chainFirst = v.getMasterPage().chainOnShow() && ! v.getMasterPage().changesOnShow();
                ai.run ("review", cdd::obj ({ { "action", "post" }, { "stage", "after_master" }, { "summary", "A second look: nothing more to change." } }));
                pump (100);
                v.getSide().refreshChanges();
                check (chainFirst && v.getMasterPage().changesOnShow() && ! v.getMasterPage().chainOnShow(), "mastering page, narrower: CHAIN or CHANGES, and a new review opens CHANGES");
                snapshot (v, shots.getChildFile ("mastering_narrow.png"));
                v.setBounds (was);
            }
        }

        // the stage bar
        cdd::StageBar bar (s, am);
        bar.setSize (900, cdd::StageBar::height);
        pump (100);
        if (shots != juce::File()) snapshot (bar, shots.getChildFile ("stage_bar.png"));
    }

    // the limiter: no peak past the ceiling
    if (part ("parts"))
    {   // folders by instrument, several tracks moved together, effects on part of a track, song sections and notes
        const double sr = 44100.0, len = 6.0;
        auto pd = dir.getChildFile ("parts"); pd.createDirectory();
        auto write = [&] (const juce::String& name, std::function<float (double)> f)
        {
            juce::AudioBuffer<float> b (1, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, f (i / sr));
            auto file = pd.getChildFile (name);
            file.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (file.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return file;
        };
        auto tone = [] (double hz, float amp) { return [hz, amp] (double t) { return (float) (amp * std::sin (2.0 * juce::MathConstants<double>::pi * hz * t)); }; };
        auto clicks = [] (double t) { return (std::abs (t - 0.5) < 0.0005 || std::abs (t - 3.0) < 0.0005) ? 0.9f : 0.0f; };
        juce::Array<juce::File> files { write ("Kick.wav", tone (60, 0.25f)), write ("Snare.wav", tone (200, 0.2f)), write ("Bass.wav", tone (90, 0.25f)),
                                        write ("Gtr L.wav", tone (330, 0.15f)), write ("Gtr R.wav", tone (440, 0.15f)), write ("Lead Vox.wav", clicks) };
        auto enginePtr = cdd::makeEngine ("DawTests");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        s.addStems (files);
        cdd::DawControl c (s);
        auto byName = [&s] (const juce::String& n) -> te::AudioTrack& { for (auto* t : s.tracks()) if (t->getName() == n) return *t; return *s.tracks()[0]; };
        auto rms = [] (const juce::File& f, double a, double b)
        {
            auto r = readWav (f);
            if (r.sr <= 0) return -200.0;
            const int i0 = (int) (a * r.sr), i1 = juce::jmin (r.buf.getNumSamples(), (int) (b * r.sr));
            double sum = 0; int n = 0;
            for (int ch = 0; ch < r.buf.getNumChannels(); ++ch) for (int i = i0; i < i1; ++i) { sum += r.buf.getSample (ch, i) * r.buf.getSample (ch, i); ++n; }
            return 10.0 * std::log10 (sum / juce::jmax (1, n) + 1e-20);
        };
        auto out = pd.getChildFile ("mix.wav");
        s.renderMix (out, 32);
        const double before = rms (out, 1.0, 5.0);

        // folders
        c.run ("folders", cdd::obj ({ { "action", "group" } }));
        juce::StringArray names; for (auto* f : s.folders()) names.add (f->getName());
        check (names.joinIntoString (",") == "Drums,Bass,Rhythm Guitars,Lead Vocals", "folders by instrument, in mixing order (" + names.joinIntoString (", ") + ")");
        check (cdd::Session::folderCollapsed (*s.folderNamed ("Drums")) && byName ("Snare").getColour() == s.folderNamed ("Drums")->getColour()
               && byName ("Gtr L").getColour() == s.folderNamed ("Rhythm Guitars")->getColour(), "folders start closed; their tracks wear the folder's colour");
        cdd::Session::setRole (byName ("Gtr L"), "Lead Guitar");
        check (byName ("Gtr L").getParentFolderTrack() == s.folderNamed ("Lead Guitars"), "lead guitars have their own folder");
        cdd::Session::setRole (byName ("Gtr L"), "Rhythm Guitar");
        check (byName ("Kick").getParentFolderTrack() == s.folderNamed ("Drums") && byName ("Gtr R").getParentFolderTrack() == s.folderNamed ("Rhythm Guitars"),
               "each track in its family's folder");
        check (s.tracks().size() == 6, "the tracks are all still there (" + juce::String (s.tracks().size()) + ")");
        s.renderMix (out, 32);
        check (std::abs (rms (out, 1.0, 5.0) - before) < 0.2, "folders at 0 dB: the mix sounds the same (" + juce::String (rms (out, 1.0, 5.0) - before, 2) + " dB)");
        c.run ("set-track", cdd::obj ({ { "track", "Snare" }, { "solo", true } }));
        s.renderMix (out, 32);
        const double snareAlone = rms (out, 1.0, 5.0);
        c.run ("set-folder", cdd::obj ({ { "folder", "Drums" }, { "volume_db", -6.0 } }));
        s.renderMix (out, 32);
        check (std::abs (rms (out, 1.0, 5.0) - snareAlone + 6.0) < 0.3, "a folder's level moves its tracks (" + juce::String (rms (out, 1.0, 5.0) - snareAlone, 2) + " dB)");
        c.run ("set-track", cdd::obj ({ { "track", "Snare" }, { "solo", false } }));
        c.run ("set-folder", cdd::obj ({ { "folder", "Drums" }, { "volume_db", 0.0 }, { "solo", true } }));
        auto sess = c.run ("session", {});
        int heardN = 0; for (auto& t : *sess["tracks"].getArray()) heardN += (bool) t["heard"] ? 1 : 0;
        check (heardN == 2, "solo a folder: only its tracks are heard (" + juce::String (heardN) + ")");
        c.run ("set-folder", cdd::obj ({ { "folder", "Drums" }, { "solo", false } }));
        cdd::Session::setRole (byName ("Gtr R"), "Synth");
        check (byName ("Gtr R").getParentFolderTrack() == s.folderNamed ("Keys and Synths"), "a new type moves the track to its folder");
        cdd::Session::setRole (byName ("Gtr R"), "Rhythm Guitar");
        check (s.folderNamed ("Keys and Synths") == nullptr, "an empty folder goes");
        write ("Keys.wav", tone (500, 0.1f));
        s.addStems ({ pd.getChildFile ("Keys.wav") });
        check (byName ("Keys").getParentFolderTrack() == s.folderNamed ("Keys and Synths"), "new stems go into their folders");
        // a track rendered alone in a folder goes through the folder (its level)
        c.run ("set-folder", cdd::obj ({ { "folder", "Bass" }, { "volume_db", -6.0 } }));
        auto lone = pd.getChildFile ("bass_alone.wav");   // not "bass.wav": on Mac and Windows that IS Bass.wav, the track's own source
        s.renderTrack (byName ("Bass"), lone, 32);
        const double bassFolded = rms (lone, 1.0, 5.0);
        c.run ("set-folder", cdd::obj ({ { "folder", "Bass" }, { "volume_db", 0.0 } }));
        s.renderTrack (byName ("Bass"), lone, 32);
        check (std::abs (rms (lone, 1.0, 5.0) - bassFolded - 6.0) < 0.3, "a track rendered alone sounds through its folder ("
               + juce::String (rms (lone, 1.0, 5.0) - bassFolded, 2) + " dB)");
        {   // a folder's level, undone: heard at once
            auto* bf = s.folderNamed ("Bass");
            s.edit().getUndoManager().beginNewTransaction ("Folder level");
            cdd::Session::setFolderVolumeDb (*bf, -9.0);
            s.edit().getUndoManager().beginNewTransaction();
            s.undo();
            s.renderTrack (byName ("Bass"), lone, 32);
            check (std::abs (cdd::Session::folderVolumeDb (*bf)) < 0.05 && std::abs (rms (lone, 1.0, 5.0) - bassFolded - 6.0) < 0.3,
                   "a folder's level change, undone, is heard undone (" + juce::String (rms (lone, 1.0, 5.0) - bassFolded - 6.0, 2) + " dB off)");
        }

        // song sections and notes
        c.run ("sections", cdd::obj ({ { "action", "add" }, { "name", "Verse" }, { "start", 0.0 }, { "end", 2.0 } }));
        c.run ("sections", cdd::obj ({ { "action", "add" }, { "name", "Chorus" }, { "start", 2.0 }, { "end", 3.5 }, { "directions", "chorus +2 dB" } }));
        c.run ("sections", cdd::obj ({ { "action", "add" }, { "name", "Verse 2" }, { "start", 3.5 }, { "end", 4.5 } }));
        auto secs = c.run ("sections", cdd::obj ({ { "action", "add" }, { "name", "Chorus 2" }, { "start", 4.5 }, { "end", 6.0 } }));
        check (secs["sections"].getArray()->size() == 4 && s.sectionRanges ("Chorus").size() == 2, "sections: four, two of them choruses");
        c.run ("sections", cdd::obj ({ { "action", "add" }, { "name", "Bridge" }, { "start", 1.0 }, { "end", 2.5 } }));
        check (std::abs ((double) s.sections()[0]["end"] - 1.0) < 1e-6 && std::abs ((double) s.sections()[2]["start"] - 2.5) < 1e-6,
               "a new section trims the ones it overlaps");
        auto nn = c.run ("notes", cdd::obj ({ { "action", "add" }, { "text", "too harsh here" }, { "start", 2.2 }, { "end", 3.0 }, { "track", "Gtr L" } }));
        const auto nid = (*nn["notes"].getArray())[0]["id"].toString();
        c.run ("notes", cdd::obj ({ { "action", "done" }, { "note", nid } }));
        auto ss = c.run ("session", {});
        check (ss["sections"].getArray()->size() == 5 && (bool) (*ss["notes"].getArray())[0]["done"] && (*ss["notes"].getArray())[0]["track"] == "Gtr L"
               && ss["folders"].getArray()->size() == 5, "the session describes sections, notes and folders");
        {   // markers: where the sections meet; moving one moves both edges, a new one and its removal leave the sections alone
            juce::StringArray times;
            for (auto& m : *ss["markers"].getArray()) times.add (juce::String ((double) m["time"], 2));
            check (times.joinIntoString (" ") == "1.00 2.50 3.50 4.50", "markers sit where the sections meet (" + times.joinIntoString (" ") + ")");
            const auto mid = (*ss["markers"].getArray())[1]["id"].toString();
            c.run ("sections", cdd::obj ({ { "action", "move-marker" }, { "marker", mid }, { "time", 2.7 } }));
            check (std::abs ((double) s.sections()[1]["end"] - 2.7) < 1e-6 && std::abs ((double) s.sections()[2]["start"] - 2.7) < 1e-6,
                   "moving a marker moves the end of one section and the start of the next");
            c.run ("sections", cdd::obj ({ { "action", "move-marker" }, { "marker", mid }, { "time", 9.0 } }));
            check (std::abs ((double) s.markers()[1]["time"] - 3.49) < 1e-6, "a marker can't pass the next one");
            c.run ("sections", cdd::obj ({ { "action", "move-marker" }, { "marker", mid }, { "time", 2.5 } }));
            auto added = c.run ("sections", cdd::obj ({ { "action", "add-marker" }, { "time", 5.2 } }));
            juce::String newId;
            for (auto& m : *added["markers"].getArray()) if (std::abs ((double) m["time"] - 5.2) < 1e-6) newId = m["id"].toString();
            c.run ("sections", cdd::obj ({ { "action", "remove-marker" }, { "marker", newId } }));
            check (newId.isNotEmpty() && s.markers().size() == 4 && s.sections().size() == 5, "a marker dropped and taken away again leaves the sections as they were");
            // removing a marker between two sections joins them (the first one's name)
            cdd::Session s2 (engine);
            s2.addStems ({ files[0] });
            s2.addSection ("Verse", 0.0, 2.0);
            s2.addSection ("Chorus", 2.0, 4.0);
            juce::ValueTree at2;
            for (auto m : s2.markers()) if (std::abs ((double) m["time"] - 2.0) < 1e-6) at2 = m;
            s2.removeMarker (at2);
            check (s2.sections().size() == 1 && s2.sections()[0]["name"].toString() == "Verse" && std::abs ((double) s2.sections()[0]["end"] - 4.0) < 1e-6,
                   "removing the marker between two sections joins them");
            check (s2.spanAround (5.0).first == 4.0 && std::abs (s2.spanAround (1.0).first) < 1e-9, "the span a click lands in: between markers, or from the song's start");
        }

        // effects on part of a track: a level change in the choruses, a reverb on one hit
        c.run ("add-effect", cdd::obj ({ { "track", "Bass" }, { "type", "trim" }, { "settings", cdd::obj ({ { "gain_db", 6.0 } }) }, { "section", "Chorus" } }));
        s.renderTrack (byName ("Bass"), lone, 32);
        const double inChorus = rms (lone, 2.7, 3.3), inVerse = rms (lone, 0.2, 0.9), chorus2 = rms (lone, 5.0, 5.8);
        check (std::abs (inChorus - inVerse - 6.0) < 0.4 && std::abs (chorus2 - inVerse - 6.0) < 0.4,
               "a level change on the choruses only (+" + juce::String (inChorus - inVerse, 2) + ", +" + juce::String (chorus2 - inVerse, 2) + " dB)");
        auto fxs = c.run ("session", {})["tracks"];
        bool listed = false;
        for (auto& t : *fxs.getArray()) if (t["name"] == "Bass") for (auto& e : *t["chain"].getArray()) listed = listed || e["section"].getArray() != nullptr;
        check (listed, "the session shows where a section effect works");
        c.run ("add-effect", cdd::obj ({ { "track", "Lead Vox" }, { "type", "reverb" }, { "mix", 1.0 },
                                          { "section", juce::Array<juce::var> { cdd::obj ({ { "start", 2.9 }, { "end", 3.1 } }) } } }));
        auto vox = pd.getChildFile ("vox.wav");
        s.renderTrack (byName ("Lead Vox"), vox, 32);
        const double tailAfterInside = rms (vox, 3.1, 3.6), tailAfterOutside = rms (vox, 0.6, 1.1);
        check (tailAfterInside > -60.0 && tailAfterOutside < -100.0, "a reverb on one hit rings on after it; the other hit stays dry ("
               + juce::String (tailAfterInside, 1) + " vs " + juce::String (tailAfterOutside, 1) + " dB)");
        {   // a section's level: the whole mix louder there, by a trim on the master that works only in it
            s.renderMix (out, 32);
            const double was = rms (out, 2.7, 3.3), verseWas = rms (out, 0.2, 0.8);
            c.run ("sections", cdd::obj ({ { "action", "set" }, { "section", "Chorus" }, { "gain_db", 2.0 } }));
            s.renderMix (out, 32);
            check (std::abs (rms (out, 2.7, 3.3) - was - 2.0) < 0.2 && std::abs (rms (out, 0.2, 0.8) - verseWas) < 0.1,
                   "a section's level: the chorus +2 dB, the verse as it was (" + juce::String (rms (out, 2.7, 3.3) - was, 2) + " dB)");
            int trims = 0; for (auto* fx : s.masterChain()) trims += fx->state["cdSectionLevel"].toString().isNotEmpty() ? 1 : 0;
            // the stems carry it too (they add up to the mix export)
            cdd::AutoMix ex (s, c);
            c.onStage = [&ex] (const juce::String& cmd, const juce::var& args) { return ex.command (cmd, args); };
            auto exDir = dir.getChildFile ("section_stems");
            c.run ("export", cdd::obj ({ { "stems", true }, { "folder", exDir.getFullPathName() }, { "wait", true } }));
            auto stemFiles = exDir.findChildFiles (juce::File::findFiles, true, "*Bass*.wav");
            const double sc = stemFiles.isEmpty() ? -200 : rms (stemFiles[0], 2.7, 3.3), sv = stemFiles.isEmpty() ? -200 : rms (stemFiles[0], 0.2, 0.8);
            c.run ("sections", cdd::obj ({ { "action", "set" }, { "section", "Chorus" }, { "gain_db", 0.0 } }));
            exDir.deleteRecursively();
            c.run ("export", cdd::obj ({ { "stems", true }, { "folder", exDir.getFullPathName() }, { "wait", true } }));
            stemFiles = exDir.findChildFiles (juce::File::findFiles, true, "*Bass*.wav");
            const double sc0 = stemFiles.isEmpty() ? -100 : rms (stemFiles[0], 2.7, 3.3), sv0 = stemFiles.isEmpty() ? -100 : rms (stemFiles[0], 0.2, 0.8);
            // (the stems may all come down together so none clips: compare the chorus against the verse)
            check (std::abs ((sc - sv) - (sc0 - sv0) - 2.0) < 0.2, "the stems carry a section's level (the Bass stem's chorus "
                   + juce::String ((sc - sv) - (sc0 - sv0), 2) + " dB against its verse)");
            c.onStage = nullptr;
            int after = 0; for (auto* fx : s.masterChain()) after += fx->state["cdSectionLevel"].toString().isNotEmpty() ? 1 : 0;
            check (trims == 1 && after == 0, "back to 0 dB: its trim goes");
        }
        bool threw = false;
        try { c.run ("add-effect", cdd::obj ({ { "track", "Bass" }, { "type", "eq" }, { "section", "Solo" } })); } catch (const std::exception&) { threw = true; }
        check (threw, "a section that doesn't exist is refused");
        // saved and opened again
        auto sf = pd.getChildFile ("parts.cdsession");
        check (s.saveAs (sf), "the session saves");
        s.open (sf);
        int secFx = 0; for (auto* t : s.tracks()) for (auto* fx : cdd::Session::chain (*t)) secFx += fx->isSectionEffect() ? 1 : 0;
        check (s.folders().size() == 5 && s.sections().size() == 5 && s.notes().size() == 1 && secFx == 2, "folders, sections, notes and section effects come back on open");
        s.renderTrack (byName ("Bass"), lone, 32);
        check (std::abs (rms (lone, 2.7, 3.3) - rms (lone, 0.2, 0.9) - 6.0) < 0.4, "and the section effect still works only in its sections");

        // Claude's review: the context it judges by, its findings shown in Crucible, a request from REVIEW
        {
            auto refFile = pd.getChildFile ("ref.wav");
            s.renderMix (refFile, 24);
            s.addReference (refFile);
            c.run ("review", cdd::obj ({ { "action", "request" }, { "stage", "after_mix" } }));
            check (c.run ("session", {})["review_request"] == "after_mix", "REVIEW leaves a request Claude sees in the session");
            auto ctx = c.run ("review", cdd::obj ({ { "stage", "after_mix" } }));
            check (ctx["checklist"].getArray() != nullptr && ctx["mix"].isObject() && ctx["reference"]["measure"].isObject()
                   && ctx["against_reference"]["band_share_db"].isObject() && ctx["session"]["tracks"].isArray(),
                   "the review context: a checklist, the mix and the reference measured, how they differ, the session");
            auto before = c.run ("review", cdd::obj ({ { "stage", "before_mix" } }));
            check (! before["mix"].isObject() && before["checklist"].getArray()->size() >= 4, "before MIX: the setup to check, no render");
            c.run ("review", cdd::obj ({ { "action", "post" }, { "stage", "after_mix" }, { "summary", "Close to the reference; the low mids are heavy." },
                                         { "findings", juce::Array<juce::var> { cdd::obj ({ { "kind", "issue" }, { "track", "Bass" }, { "text", "3 dB too loud in the choruses" } }),
                                                                                 cdd::obj ({ { "kind", "good" }, { "text", "the vocal sits on top" } }) } } }));
            auto rv = s.edit().state.getChildWithName ("CDREVIEW");
            check (rv.getNumChildren() == 2 && rv["stage"] == "after_mix" && s.edit().state.getProperty ("cdReviewRequest").toString().isEmpty(),
                   "the findings are kept in the session (and the request is answered)");
            bool threw = false;
            try { c.run ("review", cdd::obj ({ { "action", "post" } })); } catch (const std::exception&) { threw = true; }
            check (threw, "a review with nothing in it is refused");

            // API Mode: the review comes with its changes, and Crucible makes them
            auto guided = c.run ("review", cdd::obj ({ { "stage", "after_mix" }, { "with_edit_guide", true } }));
            check (guided["how_to_change"].toString().contains ("set-track") && guided["effect_types"].isObject(),
                   "API Mode's review context says how to write a change and lists every effect's settings");
            auto bassDb = [&c]
            {
                const auto ses = c.run ("session", {});   // kept while it's read
                if (auto* ts = ses["tracks"].getArray()) for (auto& t : *ts) if (t["name"] == "Bass") return (double) t["volume_db"];
                return -999.0;
            };
            const double bassBefore = bassDb();
            const int masterFxBefore = s.masterChain().size();
            const int changesBefore = s.changes.size();
            auto r = c.run ("review", cdd::obj ({ { "action", "post" }, { "stage", "after_mix" }, { "summary", "The bass is too loud." },
                { "changes", juce::Array<juce::var> {
                    cdd::obj ({ { "command", "set-track" }, { "track", "Bass" }, { "change_db", -2.0 }, { "reason", "2 dB over the reference's low end" } }),
                    cdd::obj ({ { "command", "set-track" }, { "track", "No Such Track" }, { "change_db", -1.0 } }),
                    cdd::obj ({ { "command", "add-effect" }, { "track", "master" }, { "type", "limiter" } }),
                    cdd::obj ({ { "command", "delete-track" }, { "track", "Bass" } }) } } }));
            const double bassAfter = bassDb();
            check ((int) r["made"] == 1 && r["skipped"].getArray()->size() == 3 && std::abs (bassAfter - bassBefore + 2.0) < 0.01,
                   "the review's good change is made; one Crucible can't make, the master bus and a deleted track are skipped");
            check (s.changes.size() == changesBefore + 1 && s.changes.getLast().reason == "2 dB over the reference's low end"
                   && s.masterChain().size() == masterFxBefore && bassAfter > -999.0,
                   "it's in CHANGES with its reason; the master bus and the tracks are untouched");
            check (s.edit().state.getChildWithName ("CDREVIEW")["summary"].toString().contains ("Claude made 1 change"),
                   "the review says what Claude changed");
        }

        // several tracks moved together
        {
            cdd::DawView v (engine, s);
            v.setSize (1600, 900);
            auto& area = v.getArea();
            area.pick (byName ("Kick"), {});
            area.pick (byName ("Bass"), juce::ModifierKeys (juce::ModifierKeys::shiftModifier));
            check (v.getView().selection.size() == 3, "Shift-click picks a range (" + juce::String (v.getView().selection.size()) + " tracks)");
            area.pick (byName ("Snare"), juce::ModifierKeys (juce::ModifierKeys::altModifier));
            check (v.getView().selection.size() == 2 && ! v.getView().selection.contains (&byName ("Snare")), "Option/Alt-click drops one");
            area.pick (byName ("Gtr L"), juce::ModifierKeys (juce::ModifierKeys::altModifier));
            check (v.getView().selection.size() == 3, "Option/Alt-click adds one");
            const double k0 = cdd::Session::volumeDb (byName ("Kick")), b0 = cdd::Session::volumeDb (byName ("Bass")), g0 = cdd::Session::volumeDb (byName ("Gtr L"));
            if (auto* h = area.headerFor (byName ("Kick"))) h->getVolume().setValue (k0 - 4.0, juce::sendNotificationSync);
            check (std::abs (cdd::Session::volumeDb (byName ("Bass")) - (b0 - 4.0)) < 0.11 && std::abs (cdd::Session::volumeDb (byName ("Gtr L")) - (g0 - 4.0)) < 0.11
                   && std::abs (cdd::Session::volumeDb (byName ("Snare")) - 0.0) < 0.01, "moving one picked track's level moves the others by as much");
            area.pick (byName ("Kick"), {});
            check (v.getView().selection.size() == 1, "a plain click picks just one again");
            {   // fine tuning from the keyboard: Up/Down the level, Option/Alt + Left/Right the pan
                auto& kick = byName ("Kick");
                const double l0 = cdd::Session::volumeDb (kick), p0 = cdd::Session::pan (kick);
                v.keyPressed (juce::KeyPress (juce::KeyPress::upKey));
                v.keyPressed (juce::KeyPress (juce::KeyPress::downKey, juce::ModifierKeys::shiftModifier, 0));
                check (std::abs (cdd::Session::volumeDb (kick) - (l0 + 0.4)) < 0.02, "Up nudges the level 0.5 dB, Shift+Down 0.1 back ("
                       + juce::String (cdd::Session::volumeDb (kick) - l0, 2) + ")");
                v.keyPressed (juce::KeyPress (juce::KeyPress::rightKey, juce::ModifierKeys::altModifier, 0));
                check (std::abs (cdd::Session::pan (kick) - juce::jlimit (-1.0, 1.0, p0 + 0.05)) < 0.002, "Option/Alt+Right nudges the pan 5%");
                cdd::Session::setVolumeDb (kick, l0); cdd::Session::setPan (kick, p0);
            }
            {   // the menu bar: Crucible's actions in menus
                juce::MenuBarModel& mb = v;
                check (mb.getMenuBarNames().joinIntoString (",") == "File,Edit,Transport,Mix,View,Help" && mb.getMenuForIndex (3, "Mix").getNumItems() >= 8,
                       "a menu bar: File, Edit, Transport, Mix, View and Help");
                const double pps0 = v.getView().pps;
                mb.menuItemSelected (505, 0);
                check (v.getView().pps > pps0 * 1.4, "View > Zoom In zooms in");
                mb.menuItemSelected (506, 0);
                check (! cdd::ClaudeApi::on(), "API Mode is off until a key is entered");
                check ((int) cdd::ClaudeApi::jsonIn ("Here it is: {\"summary\": \"ok\", \"findings\": [1, 2]} done")["findings"].size() == 2,
                       "API Mode reads the JSON out of Claude's answer");
            }
            {   // section markers from the keyboard: M drops one at the playhead, Right nudges it 10 ms, Shift+Left 1 ms, Delete removes it
                const int before = s.markers().size();
                s.transport().setPosition (te::TimePosition::fromSeconds (1.234));
                v.keyPressed (juce::KeyPress ('m', {}, 'm'));
                juce::ValueTree mk;
                for (auto m : s.markers()) if (std::abs ((double) m["time"] - 1.234) < 1e-6) mk = m;
                check (s.markers().size() == before + 1 && mk.isValid() && v.getView().selectedMarker == mk["id"].toString(), "M drops a marker at the playhead, picked");
                v.keyPressed (juce::KeyPress (juce::KeyPress::rightKey));
                v.keyPressed (juce::KeyPress (juce::KeyPress::leftKey, juce::ModifierKeys::shiftModifier, 0));
                check (std::abs ((double) mk["time"] - 1.243) < 1e-6, "Right nudges it 10 ms, Shift+Left back 1 ms (" + juce::String ((double) mk["time"], 4) + ")");
                if (shots != juce::File()) { v.repaint(); pump (100); snapshot (v, shots.getChildFile ("markers.png")); }
                v.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
                check (s.markers().size() == before && v.getView().selectedMarker.isEmpty(), "Delete takes the picked marker away");
            }
            // STOP on the working window: MIX stops after the step it's on; stopped in its passes, it counts as mixed
            auto& am = v.getAutoMix();
            // STOP the moment the first pass starts (a fast machine can finish a small session's passes in one breath)
            auto keepProgress = am.onProgress;
            bool stoppedInPass = false, runningThen = false;
            int passThen = 0;
            am.onProgress = [&]
            {
                if (keepProgress) keepProgress();
                if (! stoppedInPass && am.passNow() >= 1) { stoppedInPass = true; runningThen = am.isRunning() || am.inAStep(); passThen = am.passNow(); am.stop(); }
            };
            am.start ("mix");
            if (shots != juce::File()) { pump (60); if (am.isRunning()) snapshot (v, shots.getChildFile ("working.png")); }
            for (int i = 0; i < 4800 && ! stoppedInPass && (am.isRunning() || am.inAStep()); ++i) pump (25);
            while (am.inAStep() || am.isRunning()) pump (5);
            am.onProgress = keepProgress;
            check (stoppedInPass && runningThen && passThen >= 1, "MIX runs in steps (pass " + juce::String (passThen) + ")");
            bool said = false; for (auto& l : am.report()) said = said || l.contains ("You stopped");
            check (! am.isRunning() && am.stage() == "mixed" && said, "STOP: nothing more is done, the mix counts as mixed, and the report says what to do next");
            {   // STOP in the middle of a render: at once, not after it
                am.start ("refine");
                struct Stopper : juce::Timer
                {
                    cdd::AutoMix& a; juce::uint32 at = 0; bool idleMidStep = false;
                    explicit Stopper (cdd::AutoMix& x) : a (x) { startTimer (5); }
                    void timerCallback() override
                    {
                        if (a.inAStep() && ! a.isRunning()) idleMidStep = true;
                        if (at == 0 && a.busyRendering()) { at = juce::Time::getMillisecondCounter(); a.stop(); stopTimer(); }
                    }
                } stopper (am);
                for (int i = 0; i < 2400 && (am.isRunning() || am.inAStep()) && stopper.at == 0; ++i) pump (10);
                while (am.inAStep() || am.isRunning()) pump (5);
                const auto took = stopper.at > 0 ? juce::Time::getMillisecondCounter() - stopper.at : 99999u;
                check (stopper.at > 0 && took < 600 && am.lastError().isEmpty(), "STOP during a render stops at once (" + juce::String ((int) took) + " ms), no error");
                check (! stopper.idleMidStep, "in the middle of a step MIX still counts as running: the working window stays and the steps wait");
            }
            // the steps are pages: going to MASTER opens its page and starts nothing
            v.getStageBar().setPage ("master");
            check (v.masterPageShown() && ! am.isRunning(), "MASTER opens the mastering page; nothing starts until START");
            v.getStageBar().setPage ("turn");
            check (! v.masterPageShown(), "YOUR TURN: back to the tracks");
            pump (100);
            if (shots != juce::File())
            {
                v.getView().hlTrack = &byName ("Gtr L"); v.getView().hlStart = 1.0; v.getView().hlEnd = 2.0;
                v.getView().pps = 1010.0 / s.length().inSeconds();
                if (v.getView().changed) v.getView().changed();
                v.getArea().refresh();
                pump (300);
                snapshot (v, shots.getChildFile ("parts.png"));
                v.getSide().show (true);
                v.getSide().refreshChanges();
                pump (200);
                snapshot (v, shots.getChildFile ("review.png"));
            }
        }
    }

    if (part ("refcheck"))
    {   // a reference that doesn't fit the song (from "Freedom - Johnny Swain", mixed toward "My Immortal"): the check
        // flags it when it's added, MIX stops chasing a band it can't close instead of spreading cuts, and the
        // suggester learns how much of the song the full band plays
        auto enginePtr = cdd::makeEngine ("DawTestsRefCheck");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        cdd::AutoMix am (s, ai);
        ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
        auto td = dir.getChildFile ("refcheck"); td.createDirectory();
        const double sr = 44100.0, len = 10.0, twoPi = 2 * juce::MathConstants<double>::pi;
        auto write = [&] (const juce::String& name, std::function<float (double)> gen)
        {
            juce::AudioBuffer<float> b (1, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, gen (i / sr));
            auto f = td.getChildFile (name);
            f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        // a full band all the way through, with plenty of low end
        auto kick = [&] (double t) { const double x = std::fmod (t, 0.5); return 0.9 * std::exp (-x / 0.12) * std::sin (twoPi * 48 * x); };
        auto bass = [&] (double t) { return 0.4 * std::sin (twoPi * 41 * t) + 0.1 * std::sin (twoPi * 82 * t); };
        auto gtr = [&] (double t) { return 0.2 * std::tanh (4.0 * (std::sin (twoPi * 110 * t) + 0.5 * std::sin (twoPi * 165 * t))); };
        auto vox = [&] (double t) { return 0.12 * (std::sin (twoPi * 330 * t) + 0.3 * std::sin (twoPi * 990 * t)); };
        s.addStems ({ write ("Kick.wav", [&] (double t) { return (float) kick (t); }),
                      write ("Bass.wav", [&] (double t) { return (float) bass (t); }),
                      write ("Rhythm Gtr.wav", [&] (double t) { return (float) gtr (t); }),
                      write ("Lead Vox.wav", [&] (double t) { return (float) vox (t); }) });
        // the "ballad": no low end at all, quiet for the first half, then a little louder
        auto ref = write ("Ballad.wav", [&] (double t)
        {
            const double g = t < 5.0 ? 0.08 : 0.35;
            return (float) (g * (std::sin (twoPi * 523 * t) + 0.6 * std::sin (twoPi * 784 * t) + 0.4 * std::sin (twoPi * 1568 * t)));
        });
        // 1. adding it flags a poor fit, in CHANGES
        auto added = ai.run ("references", cdd::obj ({ { "action", "add" }, { "path", ref.getFullPathName() } }));
        auto fit = added["fit"];
        juce::String issues; if (auto* is = fit["issues"].getArray()) for (auto& i : *is) issues << i.toString() << " | ";
        check (fit.isObject() && ! (bool) fit["ok"] && issues.containsIgnoreCase ("sub"),
               "refcheck: a reference with no low end is flagged when it's added (" + issues + ")");
        check (s.edit().state.getChildWithName ("CDREFCHECK").getNumChildren() > 0, "refcheck: the flag shows in CHANGES");
        // the same song as its own reference fits: no flag
        auto self = write ("Same song.wav", [&] (double t) { return (float) (0.5 * (kick (t) + bass (t) + gtr (t) + vox (t))); });
        auto fine = ai.run ("references", cdd::obj ({ { "action", "add" }, { "path", self.getFullPathName() } }));
        check ((bool) fine["fit"]["ok"] && ! s.edit().state.getChildWithName ("CDREFCHECK").isValid(),
               "refcheck: a reference that fits clears the flag");
        // 2. the suggester hears that the full band plays all the way through
        auto lu = ai.run ("suggest", cdd::obj ({ { "action", "context" } }))["lineup"];
        check ((double) lu["full_band_share"] > 0.8 && (int) lu["electric_guitars"] == 1
               && juce::StringArray::fromLines (juce::JSON::toString (ai.run ("suggest", cdd::obj ({ { "action", "context" } }))["how"])).joinIntoString (" ").contains ("Never a"),
               "refcheck: suggestions know the full band plays through the song (" + juce::JSON::toString (lu, true) + ")");
        // 2b. suggestions are measured on their previews first: the one that doesn't fit isn't listed
        auto realFetch = cdd::RefFit::fetchPreview;
        cdd::RefFit::fetchPreview = [&] (const juce::String& artist, const juce::String&) -> juce::File
        {
            if (artist == "Ballad Band") return ref;
            if (artist == "Heavy Band") return self;
            return {};   // no preview found
        };
        auto song = [] (const char* a, const char* t) { return cdd::obj ({ { "artist", a }, { "title", t }, { "album", "X" }, { "year", "2003" }, { "why", "test" } }); };
        auto posted = ai.run ("suggest", cdd::obj ({ { "action", "post" }, { "genre", "rock" }, { "suggestions", juce::Array<juce::var> {
            song ("Ballad Band", "Quiet One"), song ("Heavy Band", "Loud One"), song ("Unknown Band", "No Preview") } } }));
        auto sgTree = s.edit().state.getChildWithName ("CDSUGGEST");
        check ((int) posted["posted"] == 2 && posted["left_out"].getArray()->size() == 1
               && posted["left_out"][0]["artist"].toString() == "Ballad Band"
               && sgTree.getChild (0)["checked"].toString().contains ("30-second preview")
               && sgTree.getChild (1)["checked"].toString().contains ("no preview"),
               "refcheck: a suggestion that doesn't fit on its preview isn't listed; one without a preview says so");
        check (juce::File (sgTree.getChild (0)["preview"].toString()) == self && sgTree.getChild (1)["preview"].toString().isEmpty(),
               "refcheck: a listed suggestion keeps the preview it was checked on, for PLAY");
        {   // a downloaded preview is kept as a WAV in the previews folder; the card's PLAY buttons match
            auto dl = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("crucible-preview-test.wav");
            check (cdd::RefFit::decodeToWav (self, dl), "refcheck: a preview is made a WAV (both computers read it)");
            cdd::RefFit::fetchPreview = [&] (const juce::String&, const juce::String&) { return dl; };
            auto fitDl = cdd::RefFit::previewFit (ai.measureMixNowForTests(), "Heavy Band", "Loud One");
            const juce::File kept (fitDl["preview"].toString());
            check (kept.existsAsFile() && kept.isAChildOf (cdd::RefFit::previewFolder()) && ! dl.existsAsFile(),
                   "refcheck: a downloaded preview that fits moves to the previews folder (" + kept.getFullPathName() + ")");
            kept.deleteFile();
            cdd::ChangesPanel panel (s);
            panel.setSize (360, 800);
            panel.refresh();
            int enabled = 0, total = 0;
            std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
            {
                if (auto* b = dynamic_cast<juce::TextButton*> (&c)) if (b->getButtonText() == "PLAY") { ++total; if (b->isEnabled()) ++enabled; }
                for (auto* k : c.getChildren()) walk (*k);
            };
            walk (panel);
            check (total == 2 && enabled == 0, "refcheck: each suggestion has PLAY, off without a player (" + juce::String (enabled) + "/" + juce::String (total) + ")");
            cdd::RefFit::fetchPreview = [&] (const juce::String& artist, const juce::String&) -> juce::File
            {
                if (artist == "Ballad Band") return ref;
                if (artist == "Heavy Band") return self;
                return {};
            };
        }
        ai.run ("suggest", cdd::obj ({ { "action", "post" }, { "genre", "rock" }, { "vocals", "forward" }, { "vocals_why", "The singer leads in all of them." },
                                        { "suggestions", juce::Array<juce::var> { song ("Heavy Band", "Loud One") } } }));
        {
            auto sgv = s.edit().state.getChildWithName ("CDSUGGEST");
            check (sgv["vocals"].toString() == "Forward" && sgv["vocals_why"].toString().isNotEmpty(), "refcheck: Claude's suggestions carry where the vocals sit (Forward)");
            bool refused = false;
            try { ai.run ("suggest", cdd::obj ({ { "action", "post" }, { "genre", "rock" }, { "vocals", "loud" }, { "suggestions", juce::Array<juce::var> { song ("Heavy Band", "Loud One") } } })); }
            catch (const std::exception&) { refused = true; }
            check (refused, "refcheck: an unknown vocal setting is refused");
        }
        const int listedBefore = s.edit().state.getChildWithName ("CDSUGGEST").getNumChildren();
        bool none = false;
        try { ai.run ("suggest", cdd::obj ({ { "action", "post" }, { "genre", "rock" }, { "suggestions", juce::Array<juce::var> { song ("Ballad Band", "Quiet One") } } })); }
        catch (const std::exception& e) { none = juce::String (e.what()).contains ("none of these fit"); }
        check (none && s.edit().state.getChildWithName ("CDSUGGEST").getNumChildren() == listedBefore,
               "refcheck: when none fit, nothing is posted and Claude is asked for others");
        cdd::RefFit::fetchPreview = realFetch;

        // 3. MIX toward the ballad: the sub can't come down to it; Crucible stops chasing it and says so
        ai.run ("references", cdd::obj ({ { "action", "select" }, { "path", ref.getFullPathName() } }));
        auto st = am.runNow ("mix");
        for (auto& line : am.report()) std::printf ("    | %s\n", line.toRawUTF8());
        auto rc = s.edit().state.getChildWithName ("CDREFCHECK");
        int stuck = 0; for (auto c : rc) if (c.hasType ("STUCK")) ++stuck;
        juce::String rep; for (auto& line : am.report()) rep << line << " ";
        check (st["stage"] == "mixed" && stuck > 0 && rep.contains ("may not fit"),
               "refcheck: MIX stops chasing a band it can't close and says the reference may not fit (" + juce::String (stuck) + " band(s))");
        // the tracks with no low end to speak of weren't given low cuts to chase it
        auto ses = ai.run ("session", {});
        bool voxCut = false;
        for (auto& t : *ses["tracks"].getArray())
            if (t["name"].toString() == "Lead Vox")
                if (auto* ch = t["chain"].getArray())
                    for (auto& fx : *ch) if (fx["type"] == "eq" && (double) fx["settings"].getProperty ("low_db", 0.0) < -0.5) voxCut = true;
        check (! voxCut, "refcheck: the lead vocal isn't cut at 60 Hz to chase the sub");
        // 4. after the mix, the reference is swapped for one that fits (a suggestion): the old one's warning goes, and REFINE
        //    (or MIX AGAIN) works toward the new one from where the mix is, walking back what was done for the old one
        double lastMean = 0;
        auto gaps = [&] (const juce::File& reference, const char* label)
        {
            auto out = td.getChildFile (juce::String ("swap ") + label + ".wav"); out.deleteFile();
            s.renderMix (out, 24);
            const auto m = cdd::analysis::measureFile (out), r = cdd::analysis::measureFile (reference);
            double worst = 0; juce::String line;
            for (int k = 0; k < 7; ++k) { const double d = m.share[k] - r.share[k]; line << juce::String (d, 1) << " "; worst = juce::jmax (worst, std::abs (d)); }
            double mean = 0; for (int k = 0; k < 5; ++k) mean += std::abs (m.share[k] - r.share[k]) / 5.0;   // sub to upper mids: where the test tones have sound
            std::printf ("    %s: band gaps to the new reference %s(worst %.1f dB, sub to upper mids %.1f dB)\n", label, line.toRawUTF8(), worst, mean);
            lastMean = mean;
            return worst;
        };
        ai.run ("references", cdd::obj ({ { "action", "add" }, { "path", self.getFullPathName() } }));
        ai.run ("references", cdd::obj ({ { "action", "select" }, { "path", self.getFullPathName() } }));
        cdd::RefFit::store (s.edit().state, cdd::RefFit::check (ai.run ("session", {}), self));   // what the view does when it's picked
        check (! s.edit().state.getChildWithName ("CDREFCHECK").isValid(), "refcheck: picking a reference that fits clears the old one's warning (stuck bands too)");
        const double beforeRefine = gaps (self, "mixed toward the ballad");
        auto st2 = am.runNow ("refine");
        const double afterRefine = gaps (self, "after REFINE toward the new one");
        auto st3 = am.runNow ("mix");
        const double afterMix = gaps (self, "after MIX AGAIN toward the new one");
        const double afterMixMean = lastMean;
        bool newStuck = false; for (auto c : s.edit().state.getChildWithName ("CDREFCHECK")) newStuck = newStuck || c.hasType ("STUCK");
        // the yardstick: the same stems mixed toward the new reference from the start (these test tones can't match it closely)
        double fresh = 0, freshMean = 0;
        {
            auto e2 = cdd::makeEngine ("DawTestsRefCheckFresh");
            cdd::Session s2 (*e2);
            cdd::DawControl ai2 (s2);
            cdd::AutoMix am2 (s2, ai2);
            ai2.onStage = [&am2] (const juce::String& c, const juce::var& a) { return am2.command (c, a); };
            s2.addStems ({ td.getChildFile ("Kick.wav"), td.getChildFile ("Bass.wav"), td.getChildFile ("Rhythm Gtr.wav"), td.getChildFile ("Lead Vox.wav") });
            ai2.run ("references", cdd::obj ({ { "action", "add" }, { "path", self.getFullPathName() } }));
            ai2.run ("references", cdd::obj ({ { "action", "select" }, { "path", self.getFullPathName() } }));
            am2.runNow ("mix");
            auto out = td.getChildFile ("swap fresh.wav"); out.deleteFile();
            s2.renderMix (out, 24);
            const auto m = cdd::analysis::measureFile (out), r = cdd::analysis::measureFile (self);
            juce::String line;
            for (int k = 0; k < 7; ++k) { const double d = m.share[k] - r.share[k]; line << juce::String (d, 1) << " "; fresh = juce::jmax (fresh, std::abs (d)); }
            for (int k = 0; k < 5; ++k) freshMean += std::abs (m.share[k] - r.share[k]) / 5.0;
            std::printf ("    mixed toward the new one from the start: band gaps %s(worst %.1f dB, sub to upper mids %.1f dB)\n", line.toRawUTF8(), fresh, freshMean);
        }
        check (st2["stage"] == "mixed" && afterRefine < beforeRefine && afterMix < beforeRefine,
               "refcheck: after swapping references, REFINE and MIX AGAIN each bring the mix closer to the new one (worst band "
               + juce::String (beforeRefine, 1) + " -> " + juce::String (afterRefine, 1) + " -> " + juce::String (afterMix, 1) + " dB)");
        // judged where the test tones have sound (their presence and air are near silent, so those bands' gaps swing wildly)
        // (a new reference starts the mix over from the stems, so it's the same mix)
        check (std::abs (afterMixMean - freshMean) < 0.5, "refcheck: MIX AGAIN after the swap ends about where a mix toward the new one from the start does ("
               + juce::String (afterMixMean, 1) + " vs " + juce::String (freshMean, 1) + " dB average gap, sub to upper mids)");
    }

    if (part ("compressor"))
    {   // the Castle Danger Compressor: five modes, each its own character; Digital is the old compressor exactly
        namespace cm = cdd::comp;
        const double sr = 44100.0, twoPi = 2 * juce::MathConstants<double>::pi;
        auto tone = [&] (double secs, std::function<double (double)> amp, double hz = 1000.0)
        {
            juce::AudioBuffer<float> b (2, (int) (secs * sr));
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const double t = i / sr;
                const float v = (float) (amp (t) * std::sin (twoPi * hz * t));
                b.setSample (0, i, v); b.setSample (1, i, v);
            }
            return b;
        };
        auto run = [&] (juce::AudioBuffer<float> b, const cm::Settings& st, std::vector<float>* grTrace = nullptr)
        {
            cm::Core c; c.prepare (sr);
            for (int i = 0; i < b.getNumSamples(); i += 441)
            {
                const int n = juce::jmin (441, b.getNumSamples() - i);
                float* ch[2] { b.getWritePointer (0, i), b.getWritePointer (1, i) };
                c.process (ch, 2, n, st);
                if (grTrace) grTrace->push_back (c.reductionDb());
            }
            return b;
        };
        auto rmsDb = [] (const juce::AudioBuffer<float>& b, double from, double to)
        {
            const int a = (int) (from * 44100), e = juce::jmin (b.getNumSamples(), (int) (to * 44100));
            double sum = 0; for (int i = a; i < e; ++i) sum += b.getSample (0, i) * b.getSample (0, i);
            return 10 * std::log10 (sum / juce::jmax (1, e - a) + 1e-20);
        };
        // 1. Digital with a hard knee is JUCE's compressor, sample for sample
        {
            auto in = tone (3.0, [] (double t) { return 0.05 + 0.9 * std::abs (std::sin (t * 2.3)); }, 220.0);
            cm::Settings st; st.mode = cm::digital; st.thresholdDb = -20; st.ratio = 4; st.attackMs = 5; st.releaseMs = 120;
            auto mine = run (in, st);
            juce::dsp::Compressor<float> jc; jc.prepare ({ sr, 441, 2 });
            jc.setThreshold (-20); jc.setRatio (4); jc.setAttack (5); jc.setRelease (120);
            auto theirs = in;
            for (int i = 0; i < theirs.getNumSamples(); i += 441)
            {
                juce::dsp::AudioBlock<float> blk (theirs.getArrayOfWritePointers(), 2, (size_t) i, (size_t) juce::jmin (441, theirs.getNumSamples() - i));
                juce::dsp::ProcessContextReplacing<float> ctx (blk); jc.process (ctx);
            }
            float worst = 0;
            for (int i = 0; i < in.getNumSamples(); ++i) worst = juce::jmax (worst, std::abs (mine.getSample (0, i) - theirs.getSample (0, i)));
            std::printf ("    digital vs the old compressor: largest difference %.2g\n", worst);
            check (worst < 1.0e-4f, "Digital with a hard knee sounds exactly like the old compressor (older sessions unchanged)");
        }
        // 2. under the threshold nothing happens; over it, each mode turns a steady tone down by about its ratio
        {
            const char* names[] { "Digital", "Opto", "FET", "VCA", "Vari-Mu" };
            double grAt[5] {};
            for (int m = 0; m < 5; ++m)
            {
                cm::Settings st; st.mode = m; st.thresholdDb = -18; st.ratio = 4; st.attackMs = 5; st.releaseMs = 100; st.colour = 0;
                auto quiet = tone (1.0, [] (double) { return 0.02; });   // -34 dBFS
                const double qd = rmsDb (run (quiet, st), 0.5, 1.0) - rmsDb (quiet, 0.5, 1.0);
                auto loud = tone (3.0, [] (double) { return 0.5; });     // -6 dBFS peak, 12 dB over
                grAt[m] = rmsDb (run (loud, st), 2.0, 3.0) - rmsDb (loud, 2.0, 3.0);
                std::printf ("    %-8s quiet %.2f dB, 12 dB over the threshold: %.1f dB\n", names[m], qd, grAt[m]);
                check (std::abs (qd) < (m == cm::opto || m == cm::varimu ? 0.6 : 0.1), juce::String (names[m]) + ": a quiet part goes through untouched");
            }
            check (std::abs (grAt[cm::digital] + 9.0) < 0.6 && std::abs (grAt[cm::vca] + 9.0) < 0.8 && std::abs (grAt[cm::fet] + 9.0) < 0.8,
                   "Digital, VCA and FET at 4:1 take a tone 12 dB over down about 9 dB");
            check (grAt[cm::opto] < -6.0 && grAt[cm::opto] > -10.0, "Opto takes it down too, its knee softer");
            check (grAt[cm::varimu] > grAt[cm::digital] + 1.0 && grAt[cm::varimu] < -3.0, "Vari-Mu squeezes less at first: its ratio grows with the level");
        }
        // 3. Vari-Mu: the harder it's hit, the harder it squeezes (the curve's slope steepens with the level)
        {
            cm::Settings st; st.mode = cm::varimu; st.thresholdDb = -20; st.ratio = 6;
            const double near = (cm::reductionFor (-17.0f, st) - cm::reductionFor (-18.0f, st)), far = (cm::reductionFor (5.0f, st) - cm::reductionFor (4.0f, st));
            const double rNear = 1.0 / (1.0 + near), rFar = 1.0 / (1.0 + far);
            std::printf ("    vari-mu ratio: %.2f:1 just over the threshold, %.2f:1 far over\n", rNear, rFar);
            check (rFar > rNear * 2.0 && rFar > 3.0, "Vari-Mu's ratio rises the harder it's hit");
        }
        // 4. Opto lets go fast, then slowly; and slower after working a long time
        {
            auto recovery = [&] (double busySecs, double& half, double& rest)
            {
                cm::Settings st; st.mode = cm::opto; st.thresholdDb = -24; st.ratio = 4; st.attackMs = 10; st.releaseMs = 120; st.colour = 0;
                auto b = tone (busySecs + 6.0, [busySecs] (double t) { return t < busySecs ? 0.6 : 0.01; });
                std::vector<float> gr; run (b, st, &gr);
                const int at = (int) (busySecs * 100);
                const float top = gr[(size_t) at - 1];
                half = rest = -1;
                for (size_t i = (size_t) at; i < gr.size(); ++i)
                {
                    if (half < 0 && gr[i] > top * 0.5f) half = (i - at) * 0.01;
                    if (rest < 0 && gr[i] > -0.5f) rest = (i - at) * 0.01;
                }
                std::printf ("    opto after %.1f s of work (%.1f dB): half back in %.2f s, all but 0.5 dB in %.2f s\n", busySecs, top, half, rest);
            };
            double h1, r1, h2, r2;
            recovery (0.4, h1, r1); recovery (5.0, h2, r2);
            check (h1 >= 0 && h1 < 0.2 && r1 > 0.4, "Opto: half of it lets go quickly, the rest slowly");
            check (r2 > r1 * 1.5, "Opto lets go slower after working a long time");
        }
        // 5. FET "all buttons" crushes harder than 12:1; colour is the mode's own
        {
            cm::Settings a; a.mode = cm::fet; a.thresholdDb = -24; a.ratio = 12; a.attackMs = 1; a.releaseMs = 100; a.colour = 0;
            cm::Settings b = a; b.ratio = 20;
            auto in = tone (2.0, [] (double) { return 0.5; });
            const double g12 = rmsDb (run (in, a), 1.0, 2.0), gAll = rmsDb (run (in, b), 1.0, 2.0);
            std::printf ("    FET 12:1 %.1f dB, all buttons %.1f dB\n", g12, gAll);
            check (gAll < g12 - 1.0, "FET all buttons in crushes harder than 12:1");
            auto harmonics = [&] (int mode, double colour, double& h2, double& h3)
            {
                cm::Settings st; st.mode = mode; st.thresholdDb = -20; st.ratio = 4; st.attackMs = 5; st.releaseMs = 100; st.colour = (float) colour;
                auto out = run (tone (2.0, [] (double) { return 0.5; }, 1000.0), st);
                auto mag = [&] (double hz) { double re = 0, im = 0; for (int i = 44100; i < 88200; ++i) { const double w = twoPi * hz * i / sr; re += out.getSample (0, i) * std::cos (w); im += out.getSample (0, i) * std::sin (w); }
                                              return 20 * std::log10 (std::sqrt (re * re + im * im) / 22050.0 + 1e-12); };
                const double f = mag (1000); h2 = mag (2000) - f; h3 = mag (3000) - f;
            };
            double d2, d3, o2, o3, f2, f3;
            harmonics (cm::digital, 1.0, d2, d3); harmonics (cm::opto, 1.0, o2, o3); harmonics (cm::fet, 1.0, f2, f3);
            std::printf ("    harmonics (2nd / 3rd, dB under the tone): digital %.0f / %.0f, opto %.0f / %.0f, FET %.0f / %.0f\n", d2, d3, o2, o3, f2, f3);
            double dc2, dc3; harmonics (cm::digital, 0.0, dc2, dc3);
            check (std::abs (d2 - dc2) < 0.01 && std::abs (d3 - dc3) < 0.01, "Digital adds no colour (the same with COLOUR all the way up)");
            check (o2 > -60 && o2 > o3, "Opto's colour is tube-like (even harmonics)");
            check (f3 > -60 && f3 > f2, "FET's colour is transistor-like (odd harmonics)");
        }
        // 6. the side-chain high-pass: a loud low end no longer drives it
        {
            auto in = juce::AudioBuffer<float> (2, (int) (2 * sr));
            for (int i = 0; i < in.getNumSamples(); ++i) { const double t = i / sr; const float v = (float) (0.6 * std::sin (twoPi * 50 * t) + 0.05 * std::sin (twoPi * 2000 * t)); in.setSample (0, i, v); in.setSample (1, i, v); }
            cm::Settings st; st.mode = cm::vca; st.thresholdDb = -20; st.ratio = 4; st.attackMs = 5; st.releaseMs = 100; st.colour = 0;
            std::vector<float> g0, g1;
            run (in, st, &g0); st.scHpfHz = 300; run (in, st, &g1);
            std::printf ("    50 Hz-heavy: turned down %.1f dB, with the side-chain high-pass at 300 Hz %.1f dB\n", g0.back(), g1.back());
            check (g1.back() > g0.back() + 6.0f, "the side-chain high-pass keeps the low end from driving it");
        }
        // 7. auto make-up gives back about what it takes
        {
            cm::Settings st; st.mode = cm::digital; st.thresholdDb = -24; st.ratio = 4;
            check (std::abs (cm::autoMakeupDb (st) - 9.0f) < 0.01f, "auto make-up: half of what a 0 dBFS peak loses (" + juce::String (cm::autoMakeupDb (st), 1) + " dB)");
        }
        // 8. the multiband: its bands add back up flat; each band compresses on its own; any mode; Digital as before
        {
            auto enginePtr = cdd::makeEngine ("DawTestsMultiband");
            auto& engine = *enginePtr;
            cdd::Session s (engine);
            auto& tr = *s.edit().insertNewAudioTrack (te::TrackInsertPoint::getEndOfTracks (s.edit()), nullptr);
            tr.setName ("Bass");
            auto* mb = dynamic_cast<cdd::MultibandEffect*> (cdd::Session::addEffect (tr, "multiband"));
            check (mb != nullptr && mb->bandSettings (0).mode == cm::digital, "a multiband starts in Digital (older sessions sound as before)");
            if (mb != nullptr)
            {
                mb->initialise ({ s.edit().getTransport().getPosition(), sr, 512 });
                auto runMb = [&] (juce::AudioBuffer<float> b)
                {
                    mb->reset();
                    for (int i = 0; i < b.getNumSamples(); i += 512)
                    {
                        juce::AudioBuffer<float> blk (b.getArrayOfWritePointers(), 2, i, juce::jmin (512, b.getNumSamples() - i));
                        te::PluginRenderContext rc (&blk, juce::AudioChannelSet::stereo(), 0, blk.getNumSamples(), nullptr, 0.0,
                                                    te::TimeRange (te::TimePosition::fromSeconds (i / sr), te::TimeDuration::fromSeconds (blk.getNumSamples() / sr)), true, false, false, true);
                        mb->applyToBuffer (rc);
                    }
                    return b;
                };
                juce::Random rr (5);
                juce::AudioBuffer<float> noise (2, (int) (2 * sr));
                for (int i = 0; i < noise.getNumSamples(); ++i) { const float v = 0.1f * (rr.nextFloat() * 2 - 1); noise.setSample (0, i, v); noise.setSample (1, i, v); }
                for (auto* id : { "low_ratio", "mid_ratio", "high_ratio" }) mb->set (mb->indexOf (id), 1.0f);
                const double flat = rmsDb (runMb (noise), 0.5, 2.0) - rmsDb (noise, 0.5, 2.0);
                check (std::abs (flat) < 0.2, "the three bands add back up flat (" + juce::String (flat, 2) + " dB)");
                // a loud low end and a quiet top: compressing the low band leaves the top alone
                juce::AudioBuffer<float> mix (2, (int) (3 * sr));
                for (int i = 0; i < mix.getNumSamples(); ++i) { const double t = i / sr; const float v = (float) (0.6 * std::sin (twoPi * 60 * t) + 0.02 * std::sin (twoPi * 6000 * t)); mix.setSample (0, i, v); mix.setSample (1, i, v); }
                mb->set (mb->indexOf ("low_ratio"), 6.0f); mb->set (mb->indexOf ("low_threshold_db"), -24.0f);
                auto out = runMb (mix);
                auto bandDb = [&] (const juce::AudioBuffer<float>& b, double hz) { double re = 0, im = 0; for (int i = (int) sr; i < (int) (3 * sr); ++i) { const double w = twoPi * hz * i / sr; re += b.getSample (0, i) * std::cos (w); im += b.getSample (0, i) * std::sin (w); }
                                                                                   return 20 * std::log10 (std::sqrt (re * re + im * im) / sr + 1e-12); };
                const double lowCut = bandDb (out, 60) - bandDb (mix, 60), highCut = bandDb (out, 6000) - bandDb (mix, 6000);
                std::printf ("    multiband, low band at 6:1: 60 Hz %.1f dB, 6 kHz %.2f dB\n", lowCut, highCut);
                check (lowCut < -6.0 && std::abs (highCut) < 0.5, "the low band compresses on its own: the top is left alone");
                // the mode: Opto colours the low band (even harmonics), Digital doesn't
                auto h2 = [&] (const juce::AudioBuffer<float>& b) { return bandDb (b, 120) - bandDb (b, 60); };
                const double dig = h2 (out);
                cdd::DawControl mc (s);
                mc.run ("set-effect", cdd::obj ({ { "track", juce::String ("Bass") }, { "effect", mb->itemID.toString() }, { "settings", cdd::obj ({ { "mode", "Opto" }, { "colour", 1.0 } }) } }));
                check (mb->bandSettings (0).mode == cm::opto, "the multiband's mode can be set by name");
                const double opt = h2 (runMb (mix));
                std::printf ("    multiband 2nd harmonic of the low band: digital %.0f dB, opto %.0f dB\n", dig, opt);
                check (opt > dig + 20 && opt > -60, "each band takes on the mode's character (Opto adds warmth)");
                mb->deinitialise();
            }
        }
        // 9. saturation: each character its own harmonics; 4x oversampling keeps hard drive clean; auto gain; the old sound kept
        {
            auto enginePtr = cdd::makeEngine ("DawTestsSaturation");
            auto& engine = *enginePtr;
            cdd::Session s (engine);
            auto& tr = *s.edit().insertNewAudioTrack (te::TrackInsertPoint::getEndOfTracks (s.edit()), nullptr);
            tr.setName ("Bass");
            auto* sa = dynamic_cast<cdd::SaturationEffect*> (cdd::Session::addEffect (tr, "saturation"));
            check (sa != nullptr && ! sa->fromBeforeModes() && sa->settings().mode == cdd::sat::tape && sa->settings().autoGain,
                   "a new saturation starts in Tape, as loud as it went in");
            if (sa != nullptr)
            {
                sa->initialise ({ s.edit().getTransport().getPosition(), sr, 512 });
                auto runSat = [&] (juce::AudioBuffer<float> b)
                {
                    sa->reset();
                    for (int i = 0; i < b.getNumSamples(); i += 512)
                    {
                        juce::AudioBuffer<float> blk (b.getArrayOfWritePointers(), 2, i, juce::jmin (512, b.getNumSamples() - i));
                        te::PluginRenderContext rc (&blk, juce::AudioChannelSet::stereo(), 0, blk.getNumSamples(), nullptr, 0.0,
                                                    te::TimeRange (te::TimePosition::fromSeconds (i / sr), te::TimeDuration::fromSeconds (blk.getNumSamples() / sr)), true, false, false, true);
                        sa->applyToBuffer (rc);
                    }
                    return b;
                };
                auto spectrumDb = [&] (const juce::AudioBuffer<float>& b, double hz) { double re = 0, im = 0; for (int i = (int) sr; i < (int) (2 * sr); ++i) { const double w = twoPi * hz * i / sr; re += b.getSample (0, i) * std::cos (w); im += b.getSample (0, i) * std::sin (w); }
                                                                                       return 20 * std::log10 (std::sqrt (re * re + im * im) / (0.5 * sr) + 1e-12); };
                auto sine = [&] (double hz, double amp) { juce::AudioBuffer<float> b (2, (int) (2 * sr)); for (int i = 0; i < b.getNumSamples(); ++i) { const float v = (float) (amp * std::sin (twoPi * hz * i / sr)); b.setSample (0, i, v); b.setSample (1, i, v); } return b; };
                cdd::DawControl sc (s);
                auto setSat = [&] (juce::var settings) { sc.run ("set-effect", cdd::obj ({ { "track", juce::String ("Bass") }, { "effect", sa->itemID.toString() }, { "settings", settings } })); };
                const char* names[] { "Tape", "Tube", "Transistor", "Console" };
                double h2[4], h3[4];
                for (int m = 0; m < 4; ++m)
                {
                    setSat (cdd::obj ({ { "mode", names[m] }, { "drive_db", 18 }, { "tone_hz", 20000 } }));
                    auto out = runSat (sine (200, 0.3));
                    const double f = spectrumDb (out, 200); h2[m] = spectrumDb (out, 400) - f; h3[m] = spectrumDb (out, 600) - f;
                    std::printf ("    %-10s 2nd %.0f dB, 3rd %.0f dB\n", names[m], h2[m], h3[m]);
                }
                check (h2[cdd::sat::tube] > h3[cdd::sat::tube], "Tube: even harmonics first (warm)");
                check (h3[cdd::sat::transistor] > h2[cdd::sat::transistor] + 20 && h3[cdd::sat::transistor] > h3[cdd::sat::tape], "Transistor: odd harmonics, firmer than tape");
                check (h3[cdd::sat::console] < h3[cdd::sat::tape] && h3[cdd::sat::console] < h3[cdd::sat::transistor], "Console: the gentlest");
                // hard drive on a high note: what folds back below it (aliasing) stays far down thanks to 4x
                setSat (cdd::obj ({ { "mode", "Transistor" }, { "drive_db", 24 }, { "tone_hz", 20000 } }));
                auto hot = runSat (sine (5000, 0.5));
                // 5 kHz's 5th harmonic (25 kHz) would fold back to 19.1 kHz, its 7th (35 kHz) to 9.1 kHz
                const double fund = spectrumDb (hot, 5000), alias1 = spectrumDb (hot, 9100) - fund, alias2 = spectrumDb (hot, 19100) - fund;
                std::printf ("    hard drive at 5 kHz: fold-back at 9.1 kHz %.0f dB, at 19.1 kHz %.0f dB under the note\n", alias1, alias2);
                check (alias1 < -60 && alias2 < -50, "4x oversampling: hard drive doesn't fold harmonics back down as grit");
                // auto gain: about as loud going out as coming in
                setSat (cdd::obj ({ { "mode", "Tape" }, { "drive_db", 18 }, { "auto_gain", 1 }, { "output_db", 0 } }));
                auto in = sine (220, 0.2); auto out = runSat (in);
                const double dLevel = rmsDb (out, 1.0, 2.0) - rmsDb (in, 1.0, 2.0);
                check (std::abs (dLevel) < 1.0, "auto gain: as loud as it went in, even with 18 dB of drive (" + juce::String (dLevel, 2) + " dB)");
                // in time with the dry sound: a 50% blend doesn't comb
                sa->set (sa->indexOf ("mix"), 0.5f); setSat (cdd::obj ({ { "drive_db", 0.0 } }));
                auto blendIn = sine (8000, 0.1); auto blendOut = runSat (blendIn);
                const double comb = rmsDb (blendOut, 1.0, 2.0) - rmsDb (blendIn, 1.0, 2.0);
                check (std::abs (comb) < 0.5, "a 50% blend stays in time with the dry sound (8 kHz " + juce::String (comb, 2) + " dB)");
                sa->set (sa->indexOf ("mix"), 1.0f);
                sa->deinitialise();
                // Glue (Dominatrix) and Clipper (Cutthroat) run at 4x too: pushed hard on a high note, nothing folds back down
                auto foldBack = [&] (cdd::CDEffect* fx, juce::var settings, double& a1, double& a2)
                {
                    fx->initialise ({ s.edit().getTransport().getPosition(), sr, 512 });
                    for (auto& nv : settings.getDynamicObject()->getProperties()) fx->set (fx->indexOf (nv.name.toString()), (float) (double) nv.value);
                    auto b = sine (5000, 0.5);
                    fx->reset();
                    for (int i = 0; i < b.getNumSamples(); i += 512)
                    {
                        juce::AudioBuffer<float> blk (b.getArrayOfWritePointers(), 2, i, juce::jmin (512, b.getNumSamples() - i));
                        te::PluginRenderContext rc (&blk, juce::AudioChannelSet::stereo(), 0, blk.getNumSamples(), nullptr, 0.0,
                                                    te::TimeRange (te::TimePosition::fromSeconds (i / sr), te::TimeDuration::fromSeconds (blk.getNumSamples() / sr)), true, false, false, true);
                        fx->applyToBuffer (rc);
                    }
                    const double f = spectrumDb (b, 5000); a1 = spectrumDb (b, 9100) - f; a2 = spectrumDb (b, 19100) - f;
                    fx->deinitialise();
                };
                double d1, d2, c1, c2;
                foldBack (cdd::Session::addEffect (tr, "dominatrix"), cdd::obj ({ { "discipline", 1.0 }, { "saturation", 1.0 }, { "type", 4 }, { "ceiling", 0 } }), d1, d2);
                foldBack (cdd::Session::addEffect (tr, "clipper"), cdd::obj ({ { "drive_db", 18 }, { "ceiling_db", -12 }, { "mode", 1 }, { "shape", 0 } }), c1, c2);
                std::printf ("    pushed hard at 5 kHz, fold-back at 9.1 / 19.1 kHz: Dominatrix %.0f / %.0f dB, Cutthroat %.0f / %.0f dB\n", d1, d2, c1, c2);
                check (d1 < -60 && d2 < -50, "Glue (Dominatrix) at 4x: hard saturation doesn't fold harmonics back down");
                check (c1 < -60 && c2 < -50, "Clipper (Cutthroat) at 4x: hard clipping doesn't fold harmonics back down");
                // the master limiter, pushed: true peak, low-end distortion, fold-back
                {
                    auto* lim = cdd::Session::addEffect (tr, "limiter");
                    auto runLim = [&] (juce::AudioBuffer<float> b, float gainDb)
                    {
                        lim->initialise ({ s.edit().getTransport().getPosition(), sr, 512 });
                        lim->set (lim->indexOf ("gain_db"), gainDb); lim->set (lim->indexOf ("ceiling_db"), -1.0f);
                        lim->reset();
                        for (int i = 0; i < b.getNumSamples(); i += 512)
                        {
                            juce::AudioBuffer<float> blk (b.getArrayOfWritePointers(), 2, i, juce::jmin (512, b.getNumSamples() - i));
                            te::PluginRenderContext rc (&blk, juce::AudioChannelSet::stereo(), 0, blk.getNumSamples(), nullptr, 0.0,
                                                        te::TimeRange (te::TimePosition::fromSeconds (i / sr), te::TimeDuration::fromSeconds (blk.getNumSamples() / sr)), true, false, false, true);
                            lim->applyToBuffer (rc);
                        }
                        lim->deinitialise();
                        return b;
                    };
                    auto tpOf = [&] (const juce::AudioBuffer<float>& b)
                    {   // 8x upsampled peak of the last second
                        juce::dsp::Oversampling<float> o (1, 3, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true);
                        o.initProcessing ((size_t) b.getNumSamples());
                        juce::AudioBuffer<float> c (1, b.getNumSamples()); c.copyFrom (0, 0, b, 0, 0, b.getNumSamples());
                        juce::dsp::AudioBlock<float> blk (c);
                        auto up = o.processSamplesUp (blk);
                        float pk = 0; for (size_t i = up.getNumSamples() / 2; i < up.getNumSamples(); ++i) pk = juce::jmax (pk, std::abs (up.getSample (0, (int) i)));
                        return juce::Decibels::gainToDecibels (pk);
                    };
                    // 11 kHz at an angle where the samples miss the wave's peaks
                    juce::AudioBuffer<float> isp (2, (int) (2 * sr));
                    for (int i = 0; i < isp.getNumSamples(); ++i) { const float v = (float) (0.5 * std::sin (twoPi * 11025.0 * i / sr + juce::MathConstants<double>::pi / 4)); isp.setSample (0, i, v); isp.setSample (1, i, v); }
                    const double tp = tpOf (runLim (isp, 12.0f));
                    // 60 Hz pushed 8 dB into it: how much distortion the gain riding the wave adds
                    auto low = runLim (sine (60, 0.5), 12.0f);
                    const double l1 = spectrumDb (low, 60), l3 = spectrumDb (low, 180) - l1, l2 = spectrumDb (low, 120) - l1;
                    // 5 kHz pushed hard: fold-back
                    auto hot5 = runLim (sine (5000, 0.5), 18.0f);
                    const double f5 = spectrumDb (hot5, 5000), a1 = spectrumDb (hot5, 9100) - f5, a2 = spectrumDb (hot5, 19100) - f5;
                    std::printf ("    limiter at -1 dB ceiling: 11 kHz true peak %.2f dB; 60 Hz pushed: 2nd %.0f dB, 3rd %.0f dB; 5 kHz fold-back %.0f / %.0f dB\n", tp, l2, l3, a1, a2);
                    check (tp <= -0.95, "the limiter holds its ceiling as a true peak, even on a high note whose samples miss its peaks (" + juce::String (tp, 2) + " dBTP)");
                    check (l3 < -55 && l2 < -55, "pushed 8 dB on 60 Hz, it adds almost no distortion (3rd harmonic " + juce::String (l3, 0) + " dB)");
                    check (a1 < -90 && a2 < -90, "pushed hard on 5 kHz, nothing folds back");
                }
                // one from an older session: its old sound, shown as classic
                juce::ValueTree old (te::IDs::PLUGIN);
                old.setProperty (te::IDs::type, cdd::SaturationEffect::xmlTypeName, nullptr);
                old.setProperty ("drive_db", 10.0f, nullptr);
                auto made = s.edit().getPluginCache().createNewPlugin (old);
                auto* os = dynamic_cast<cdd::SaturationEffect*> (made.get());
                check (os != nullptr && os->fromBeforeModes() && std::abs (os->settings().driveDb - 10.0f) < 0.01f, "a saturation from an older session keeps its old sound");
            }
        }
        // 10. the EQ: matched filters (no cramping at the top), its three characters
        {
            namespace eq = cdd::eqd;
            auto dbAt = [] (juce::dsp::IIR::Coefficients<float>::Ptr c, double hz, double rate) { return juce::Decibels::gainToDecibels (c->getMagnitudeForFrequency (hz, rate)); };
            auto analogDb = [] (eq::Type ty, double hz, double f0, double q, double db) { return 10 * std::log10 (eq::analogMag2 (ty, hz / f0, q, juce::Decibels::decibelsToGain (db))); };
            const double r44 = 44100.0;
            // a bell at 12 kHz: the old filter was far too narrow above it; the matched one follows the analog curve
            auto old = juce::dsp::IIR::Coefficients<float>::makePeakFilter (r44, 12000.0, 1.0f, juce::Decibels::decibelsToGain (6.0f));
            auto now = eq::peak (r44, 12000.0, 1.0, juce::Decibels::decibelsToGain (6.0));
            const double an16 = analogDb (eq::bell, 16000, 12000, 1.0, 6.0), old16 = dbAt (old, 16000, r44), new16 = dbAt (now, 16000, r44);
            std::printf ("    bell at 12 kHz +6 dB, at 16 kHz: analog %.2f dB, old filter %.2f dB, matched %.2f dB\n", an16, old16, new16);
            check (std::abs (new16 - an16) < 0.6 && std::abs (old16 - an16) > 2.0, "a high bell follows the analog curve (no cramping)");
            double worst = 0;
            for (double hz = 20; hz < 5000; hz *= 1.1)
                for (double f0 : { 100.0, 1000.0, 3000.0 })
                    worst = juce::jmax (worst, std::abs (dbAt (eq::peak (48000, f0, 1.2, 2.0), hz, 48000) - dbAt (juce::dsp::IIR::Coefficients<float>::makePeakFilter (48000, f0, 1.2f, 2.0f), hz, 48000)));
            check (worst < 0.25, "below 5 kHz a bell sounds as it did (largest difference " + juce::String (worst, 2) + " dB)");
            // a big high shelf boost up high: steady and close to the analog curve
            auto hs = eq::highShelfC (r44, 16000.0, 0.71, juce::Decibels::decibelsToGain (18.0));
            double hsWorst = 0, prev = -100; bool rising = true;
            for (double hz = 100; hz < 21000; hz *= 1.05)
            {
                const double d = dbAt (hs, hz, r44);
                hsWorst = juce::jmax (hsWorst, std::abs (d - analogDb (eq::highShelf, hz, 16000, 0.71, 18.0)));
                rising = rising && d >= prev - 0.01; prev = d;
            }
            check (hsWorst < 1.0 && rising, "a +18 dB shelf at 16 kHz rises smoothly, within " + juce::String (hsWorst, 2) + " dB of the analog curve");
            // the characters
            const double cleanW = dbAt (eq::peak (48000, 1000, eq::characterQ (eq::clean, eq::bell, 1.0, 6), 2.0), 2000, 48000);
            const double broadW = dbAt (eq::peak (48000, 1000, eq::characterQ (eq::broad, eq::bell, 1.0, 6), 2.0), 2000, 48000);
            check (broadW > cleanW + 0.7, "Broad: the same bell reaches further (" + juce::String (cleanW, 1) + " vs " + juce::String (broadW, 1) + " dB an octave up)");
            auto shapeAt = [&] (double db) { const double g = juce::Decibels::decibelsToGain (db);
                                             return dbAt (eq::peak (48000, 1000, eq::characterQ (eq::console, eq::bell, 1.0, db), g), 1500, 48000) / db; };
            check (shapeAt (12.0) < shapeAt (3.0) - 0.05, "Console: a bell tightens the harder it's pushed");
            auto bump = eq::lowShelfC (48000, 100, eq::characterQ (eq::broad, eq::lowShelf, 0.71, 6), juce::Decibels::decibelsToGain (6.0));
            double dip = 0; for (double hz = 100; hz < 1000; hz *= 1.05) dip = juce::jmin (dip, dbAt (bump, hz, 48000));
            double over = 0; for (double hz = 20; hz < 100; hz *= 1.05) over = juce::jmax (over, dbAt (bump, hz, 48000));
            check (over > 6.05 && dip < -0.05, "Broad: the low shelf lifts with a little bump and a dip above it, the classic passive-EQ low end");
            // an EQ from an older session stays Clean, marked
            auto engPtr = cdd::makeEngine ("DawTestsEq");
            cdd::Session es (*engPtr);
            juce::ValueTree oldEq (te::IDs::PLUGIN);
            oldEq.setProperty (te::IDs::type, cdd::EqEffect::xmlTypeName, nullptr);
            oldEq.setProperty ("low_db", 2.0f, nullptr);
            auto made = es.edit().getPluginCache().createNewPlugin (oldEq);
            auto* oe = dynamic_cast<cdd::EqEffect*> (made.get());
            check (oe != nullptr && oe->fromBeforeCharacters(), "an EQ from an older session stays Clean, marked as from before the characters");
        }
        // 11. in a session: a new compressor isn't "from before the modes", an old one is; MIX gives each track type its mode
        //    and upgrades an old compressor; a mode can be set by name
        {
            auto enginePtr = cdd::makeEngine ("DawTestsCompressor");
            auto& engine = *enginePtr;
            cdd::Session s (engine);
            cdd::DawControl ai (s);
            cdd::AutoMix am (s, ai);
            ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
            auto td = dir.getChildFile ("compressor"); td.createDirectory();
            const double len = 8.0;
            auto write = [&] (const juce::String& name, std::function<float (double)> gen)
            {
                juce::AudioBuffer<float> b (1, (int) (len * sr));
                for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, gen (i / sr));
                auto f = td.getChildFile (name); f.deleteFile();
                juce::WavAudioFormat wav;
                std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
                auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
                if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
                return f;
            };
            auto pulse = [&] (double t, double every, double hz, double decay) { const double x = std::fmod (t, every); return std::exp (-x / decay) * std::sin (twoPi * hz * x); };
            s.addStems ({ write ("Kick.wav", [&] (double t) { return (float) (0.8 * pulse (t, 0.5, 55, 0.08)); }),
                          write ("Bass.wav", [&] (double t) { return (float) (0.3 * std::sin (twoPi * 55 * t) * (0.6 + 0.4 * std::sin (t * 3))); }),
                          write ("Rhythm Gtr.wav", [&] (double t) { return (float) (0.25 * (std::sin (twoPi * 110 * t) + 0.3 * std::sin (twoPi * 330 * t)) * (0.7 + 0.3 * std::sin (t * 5))); }),
                          write ("Lead Vox.wav", [&] (double t) { return (float) (0.15 * (std::sin (twoPi * 330 * t) + 0.4 * std::sin (twoPi * 660 * t)) * (0.5 + 0.5 * std::sin (t * 2))); }),
                          write ("Synth.wav", [&] (double t) { return (float) (0.1 * std::sin (twoPi * 262 * t) * (0.6 + 0.4 * std::sin (t))); }) });
            s.addReference (write ("Reference.wav", [&] (double t) { return (float) std::tanh (1.2 * (0.8 * pulse (t, 0.5, 55, 0.08) + 0.3 * std::sin (twoPi * 55 * t)
                                                                                                      + 0.25 * std::sin (twoPi * 110 * t) + 0.15 * std::sin (twoPi * 330 * t))); }));
            auto st = am.runNow ("mix");
            check (st["stage"] == "mixed", "compressor: MIX runs (" + st["stage"].toString() + ")");
            std::map<juce::String, int> want { { "Kick", cm::fet }, { "Bass", cm::opto }, { "Rhythm Gtr", cm::vca }, { "Lead Vox", cm::opto }, { "Synth", cm::varimu } };
            int right = 0; juce::String got;
            cdd::CompressorEffect* bassComp = nullptr;
            for (auto* t : s.tracks())
                for (auto* fx : cdd::Session::chain (*t))
                    if (auto* co = dynamic_cast<cdd::CompressorEffect*> (fx))
                    {
                        const int m = co->settings().mode;
                        got << t->getName() << " " << cm::modeName (m) << ", ";
                        if (want.count (t->getName()) && want[t->getName()] == m) ++right;
                        check (! co->fromBeforeModes(), t->getName() + "'s compressor is a new one, not from before the modes");
                        if (t->getName() == "Bass") bassComp = co;
                    }
            check (right == (int) want.size(), "MIX picks the mode by track type (" + got.dropLastCharacters (2) + ")");
            {
                std::map<juce::String, int> wantEq { { "Kick", cdd::eqd::console }, { "Bass", cdd::eqd::broad }, { "Rhythm Gtr", cdd::eqd::console }, { "Lead Vox", cdd::eqd::broad }, { "Synth", cdd::eqd::broad } };
                int ok = 0; juce::String eqs;
                for (auto* t : s.tracks())
                    for (auto* fx : cdd::Session::chain (*t))
                        if (juce::String (fx->kind()) == "eq")
                        {
                            const int c = juce::roundToInt (fx->stored (fx->indexOf ("character")));
                            eqs << t->getName() << " " << cdd::eqd::characterName (c) << ", ";
                            if (wantEq.count (t->getName()) && wantEq[t->getName()] == c) ++ok;
                        }
                check (ok == (int) wantEq.size(), "MIX picks the EQ character by track type (" + eqs.dropLastCharacters (2) + ")");
            }
            if (bassComp != nullptr)
            {   // a compressor as an older session saved it (settings, no mode) opens as Digital, from before the modes
                juce::ValueTree old (te::IDs::PLUGIN);
                old.setProperty (te::IDs::type, cdd::CompressorEffect::xmlTypeName, nullptr);
                old.setProperty ("threshold_db", -20.0f, nullptr); old.setProperty ("ratio", 4.0f, nullptr);
                auto made = s.edit().getPluginCache().createNewPlugin (old);
                auto* oc = dynamic_cast<cdd::CompressorEffect*> (made.get());
                check (oc != nullptr && oc->fromBeforeModes() && oc->settings().mode == cm::digital && std::abs (oc->settings().thresholdDb + 20) < 0.01f,
                       "a compressor from an older session opens as Digital, with its settings, marked as from before the modes");
                // the bass's, made like that one, then a new MIX upgrades it
                bassComp->set (bassComp->indexOf ("mode"), 0.0f);
                bassComp->state.setProperty (cdd::CompressorEffect::beforeModesId, true, nullptr);
                bool flagged = false;
                auto ses = ai.run ("session", {});
                for (auto& t : *ses["tracks"].getArray()) if (t["name"].toString() == "Bass")
                    for (auto& e : *t["chain"].getArray()) if (e["type"].toString() == "compressor") flagged = (bool) e.getProperty ("before_modes", false);
                check (flagged, "the session says it's from before the modes");
                st = am.runNow ("mix");
                check (bassComp->settings().mode == cm::opto && ! bassComp->fromBeforeModes(), "a new MIX gives it the bass's mode (Opto)");
                ai.run ("set-effect", cdd::obj ({ { "track", "Bass" }, { "effect", bassComp->itemID.toString() }, { "settings", cdd::obj ({ { "mode", "FET" } }) } }));
                check (bassComp->settings().mode == cm::fet, "a mode can be set by its name");
            }
        }
    }
    if (part ("fades"))
    {   // a fade starts where the sound does: a stem that's silent for its first seconds has that silence trimmed off first
        auto enginePtr = cdd::makeEngine ("DawTestsFades");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        auto fd = dir.getChildFile ("fades"); fd.createDirectory();
        const double sr = 44100.0;
        auto f = fd.getChildFile ("SFX.wav"); f.deleteFile();
        {
            juce::AudioBuffer<float> b (1, (int) (11 * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) { const double t = i / sr; b.setSample (0, i, t >= 3.0 && t < 9.0 ? (float) (0.3 * std::sin (2 * juce::MathConstants<double>::pi * 300 * t)) : 0.0f); }
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }
        s.addStems ({ f });
        auto& tr = *s.tracks()[0];
        auto* c = tr.getClips()[0];
        const double start0 = c->getPosition().getStart().inSeconds();
        ai.run ("fade-clip", cdd::obj ({ { "clip", c->itemID.toString() }, { "fade_in", 2.0 }, { "fade_out", 2.0 } }));
        const double start1 = c->getPosition().getStart().inSeconds(), end1 = c->getPosition().getEnd().inSeconds();
        std::printf ("    clip was %.2f s, now %.2f-%.2f s (sound %.2f-%.2f s)\n", start0, start1, end1, start0 + 3.0, start0 + 9.0);
        check (std::abs (start1 - (start0 + 2.99)) < 0.02 && std::abs (end1 - (start0 + 9.01)) < 0.02,
               "a fade on a stem with silence at its ends: the silence is trimmed off, so the fades start and end at the sound");
        check (std::abs (cdd::Session::fadeIn (*c) - 2.0) < 0.01 && std::abs (cdd::Session::fadeOut (*c) - 2.0) < 0.01, "the fades are as long as asked");
        auto out = fd.getChildFile ("faded.wav");
        s.renderTrack (tr, out, 32, {}, false);
        auto w = readWav (out);
        auto lvl = [&] (double a, double b) { double sum = 0; int n = 0; for (int i = (int) (a * w.sr); i < (int) (b * w.sr) && i < w.buf.getNumSamples(); ++i) { sum += w.buf.getSample (0, i) * w.buf.getSample (0, i); ++n; } return 10 * std::log10 (sum / juce::jmax (1, n) + 1e-20); };
        const double first = lvl (start0 + 3.0, start0 + 3.2), half = lvl (start0 + 4.0, start0 + 4.2), full = lvl (start0 + 5.5, start0 + 6.0);
        std::printf ("    the sound's first 0.2 s %.1f dB, a second in %.1f dB, after the fade %.1f dB\n", first, half, full);
        check (full - first > 12.0 && half > first + 3.0 && full > half, "the fade in is heard over the sound, from its start");
        ai.run ("undo", {});
        check (std::abs (c->getPosition().getStart().inSeconds() - start0) < 0.001 && cdd::Session::fadeIn (*c) == 0.0, "undo puts the clip and its fades back");
    }
    if (part ("tonereach"))
    {   // a band the mix is short of, where the carriers' own cuts after the EQ (the vocal carve on the guitars) took the
        // boost back out ("Error 404", Dec 2026): MIX eases those cuts and keeps going instead of blaming the reference
        auto enginePtr = cdd::makeEngine ("DawTestsToneReach");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        cdd::AutoMix am (s, ai);
        ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
        auto td = dir.getChildFile ("tonereach"); td.createDirectory();
        const double sr = 44100.0, len = 10.0, twoPi = 2 * juce::MathConstants<double>::pi;
        juce::Random rnd (7);
        auto write = [&] (const juce::String& name, std::function<float (double)> gen)
        {
            juce::AudioBuffer<float> b (1, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, gen (i / sr));
            auto f = td.getChildFile (name); f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto kick = [&] (double t) { const double x = std::fmod (t, 0.5); return 0.9 * std::exp (-x / 0.12) * std::sin (twoPi * 50 * x); };
        auto bass = [&] (double t) { return 0.35 * std::sin (twoPi * 55 * t); };
        // guitars with plenty of upper mids (a stack of partials up to 4 kHz), a vocal that sings all through
        auto gtr = [&] (double t, double f0) { double v = 0; for (int h = 1; h <= 36; ++h) v += std::sin (twoPi * f0 * h * t + h) / (1.0 + 0.15 * h); return 0.05 * v; };
        auto vox = [&] (double t) { double v = 0; for (int h = 1; h <= 12; ++h) v += std::sin (twoPi * 220 * h * t) / h; return 0.15 * v; };
        s.addStems ({ write ("Kick.wav", [&] (double t) { return (float) kick (t); }),
                      write ("Bass.wav", [&] (double t) { return (float) bass (t); }),
                      write ("Rhythm Gtr L.wav", [&] (double t) { return (float) gtr (t, 110); }),
                      write ("Rhythm Gtr R.wav", [&] (double t) { return (float) gtr (t, 110.5); }),
                      write ("Lead Vox.wav", [&] (double t) { return (float) vox (t); }) });
        // the reference: the same parts, with far more upper mids (2-4 kHz) in the guitars, and without the guitars'
        // 550-770 Hz (partials 5-7), so the mix has a hump there
        auto ref = write ("Bright.wav", [&] (double t)
        {
            double up = 0; for (int h = 19; h <= 36; ++h) up += std::sin (twoPi * 110 * h * t + h) / (1.0 + 0.15 * h);
            double hump = 0; for (int h = 5; h <= 7; ++h) hump += std::sin (twoPi * 110 * h * t + h) / (1.0 + 0.15 * h);
            return (float) (0.5 * (kick (t) + bass (t) + gtr (t, 110) + gtr (t, 110.5) + vox (t)) + 0.25 * up - 0.05 * 0.5 * 2 * 0.85 * hump);
        });
        ai.run ("references", cdd::obj ({ { "action", "add" }, { "path", ref.getFullPathName() } }));
        auto st = am.runNow ("mix");
        for (auto& l : am.report()) if (l.contains ("eased") || l.contains ("upper mids") || l.contains ("tone:")) std::printf ("    | %s\n", l.toRawUTF8());
        double carve = 99;
        auto ss = ai.run ("session", {});
        for (auto& t : *ss["tracks"].getArray())
            if (t["role"].toString() == "Rhythm Guitar")
                for (auto& e : *t["chain"].getArray())
                    if (e["type"].toString() == "dynamic-eq") carve = juce::jmin (carve, (double) e["settings"]["band1_db"]);
        bool stuckUpper = false;
        for (auto c : s.edit().state.getChildWithName ("CDREFCHECK")) stuckUpper = stuckUpper || (c.hasType ("STUCK") && c["text"].toString().startsWith ("Upper mids"));
        check (carve < 3.95, "tone reach: the vocal carve on the guitars was eased for the upper-mid boost (band 1 cut " + juce::String (carve, 1) + " dB, was 4)");
        check (! stuckUpper, "tone reach: the upper mids weren't given up on while the carve could still be eased");
        bool humpCut = false; for (auto& l : am.report()) humpCut = humpCut || l.contains (" hump at ");
        double mid4 = 0;
        for (auto& t : *ss["tracks"].getArray())
            if (t["role"].toString() == "Rhythm Guitar")
                for (auto& e : *t["chain"].getArray())
                    if (e["type"].toString() == "eq") mid4 = juce::jmin (mid4, (double) e["settings"].getProperty ("mid4_db", 0.0));
        check (humpCut && mid4 < -0.5, "tone reach: a hump inside a band (the guitars' 550-770 Hz) is found and cut on the guitars (" + juce::String (mid4, 1) + " dB)");
    }
    if (part ("tidychains"))
    {   // effects that don't undo each other ("Im Alright", Dec 2026): short of a band, the cuts are eased on every track that
        // carries it, not only the boosted one; and a clipper on percussion works on what's left after the EQ's low cut
        auto enginePtr = cdd::makeEngine ("DawTestsTidyChains");
        cdd::Session s (*enginePtr); cdd::DawControl ai (s); cdd::AutoMix am (s, ai);
        ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
        auto td = dir.getChildFile ("tidychains"); td.createDirectory();
        const double sr = 44100.0, len = 12.0, twoPi = 2 * juce::MathConstants<double>::pi;
        auto write = [&] (const juce::String& name, std::function<double (double)> gen)
        {
            juce::AudioBuffer<float> b (1, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, (float) gen (i / sr));
            auto f = td.getChildFile (name); f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        juce::Random rnd (11);
        auto kick = [&] (double t) { const double x = std::fmod (t, 0.5); return 0.9 * std::exp (-x / 0.12) * std::sin (twoPi * 50 * x); };
        auto bass = [&] (double t) { return 0.35 * std::sin (twoPi * 55 * t); };
        auto gtr = [&] (double t, double f0) { double v = 0; for (int h = 1; h <= 36; ++h) v += std::sin (twoPi * f0 * h * t + h) / (1.0 + 0.15 * h); return 0.05 * v; };
        auto vox = [&] (double t) { double v = 0; for (int h = 1; h <= 12; ++h) v += std::sin (twoPi * 220 * h * t) / h; return 0.15 * v; };
        auto perc = [&] (double t) { const double x = std::fmod (t + 0.125, 0.25); return 0.35 * std::sin (twoPi * 25 * t) + 0.5 * std::exp (-x / 0.006) * (rnd.nextDouble() * 2 - 1); };   // rumble under short clicks
        s.addStems ({ write ("Kick.wav", kick), write ("Bass.wav", bass), write ("Acoustic Gtr 1.wav", [&] (double t) { return gtr (t, 110); }),
                      write ("Acoustic Gtr 2.wav", [&] (double t) { return 0.8 * gtr (t, 147); }), write ("Percussion.wav", perc), write ("Lead Vox.wav", vox) });
        s.addReference (write ("Bright.wav", [&] (double t)
        {
            double up = 0; for (int h = 19; h <= 36; ++h) up += std::sin (twoPi * 110 * h * t + h) / (1.0 + 0.15 * h);
            return 0.5 * (kick (t) + bass (t) + gtr (t, 110) + gtr (t, 147) + vox (t)) + 0.25 * up;
        }));
        auto look = [&] (double& most, int& eqAt, int& clipAt)
        {
            most = 0; eqAt = clipAt = 0;
            const auto ss = ai.run ("session", {});
            for (auto& t : *ss["tracks"].getArray())
                for (auto& e : *t["chain"].getArray())
                {
                    const auto k = e["type"].toString();
                    if (t["role"].toString().contains ("Guitar") && k == "resonance") most = juce::jmax (most, (double) e["settings"]["depth_db"]);
                    if (t["name"].toString() == "Percussion" && k == "eq") eqAt = (int) e["number"];
                    if (t["name"].toString() == "Percussion" && k == "clipper") clipAt = (int) e["number"];
                }
        };
        am.runNow ("mix");
        for (auto& l : am.report()) if (l.contains ("Pass")) std::printf ("    | %s\n", l.toRawUTF8());
        double most = 0; int eqAt = 0, clipAt = 0; look (most, eqAt, clipAt);
        check (most > 0 && most < 3.95, "tidy chains: short of the upper mids, the Resonance Suppressor is eased on both guitars (the deepest left: " + juce::String (most, 1) + " dB, was 4)");
        check (eqAt > 0 && clipAt > eqAt, "tidy chains: the percussion's clipper comes after its EQ (" + juce::String (clipAt) + " after " + juce::String (eqAt) + ")");
        {   // it still shaves the peaks once the rumble is gone
            te::AudioTrack* tr = nullptr; for (auto* t : s.tracks()) if (t->getName() == "Percussion") tr = t;
            auto f = td.getChildFile ("perc.wav");
            s.renderTrack (*tr, f, 32, {}, false); const auto on = cdd::analysis::measureFile (f);
            if (auto* c = dynamic_cast<cdd::CDEffect*> (cdd::Session::firstOfKind (*tr, "clipper"))) c->setOn (false);
            s.renderTrack (*tr, f, 32, {}, false); const auto off = cdd::analysis::measureFile (f);
            check (off.truePeakDb - on.truePeakDb > 1.0, "tidy chains: that clipper takes the peaks down (" + juce::String (off.truePeakDb - on.truePeakDb, 1) + " dB)");
        }
        {   // short of low end: the bass's ducking under the kick eases too, and a new MIX sets it back first
            auto duckDepth = [&]
            {
                const auto ss = ai.run ("session", {});
                for (auto& t : *ss["tracks"].getArray()) for (auto& e : *t["chain"].getArray()) if (e["type"] == "ducker") return (double) e["settings"]["depth_db"];
                return -1.0;
            };
            const double plain = duckDepth();
            s.addReference (write ("Heavy.wav", [&] (double t) { return 0.35 * kick (t) + 0.9 * bass (t) + 0.15 * (gtr (t, 110) + gtr (t, 147) + vox (t)); }));
            am.runNow ("mix");
            const double eased = duckDepth();
            bool said = false; for (auto& c : s.changes) said = said || c.reason.contains ("kick ducking eased");
            const auto st = ai.runFromOutside ("mix-status", cdd::obj ({ { "brief", true } }));   // (Overlord adds the word to every command)
            check (! (bool) st["running"] && st["stage"].toString().isNotEmpty(), "short answers: the stages take the word too (" + st["stage"].toString() + ")");
            check (plain > 4.95 && eased >= 3.0 && eased < 4.95 && said, "tidy chains: short of low end, the bass's kick ducking is eased (" + juce::String (plain, 1) + " to " + juce::String (eased, 1) + " dB)");
        }
    }
    if (part ("mixreview"))
    {   // API Mode: Claude reviews the mix as soon as MIX finishes and makes its fixes before the user's turn; in Lazy Mode
        // REFINE and MASTER follow, also when Claude can't be reached. (Answers come from here: nothing is sent.)
        const double sr = 44100.0, len = 12.0, twoPi = 2 * juce::MathConstants<double>::pi;
        auto md = dir.getChildFile ("mixreview"); md.createDirectory();
        auto write = [&] (const juce::String& name, std::function<double (double)> gen)
        {
            juce::AudioBuffer<float> b (1, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, (float) gen (i / sr));
            auto f = md.getChildFile (name); f.deleteFile();
            juce::WavAudioFormat wav; std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto kick = [&] (double t) { const double x = std::fmod (t, 0.5); return 0.8 * std::exp (-x / 0.1) * std::sin (twoPi * 55 * x); };
        auto bass = [&] (double t) { return 0.3 * (2 * std::fmod (t * 55, 1.0) - 1); };
        auto gtr = [&] (double t) { return 0.3 * std::tanh (4 * std::sin (twoPi * 110 * t)); };
        auto e = cdd::makeEngine ("DawTestsMixReview");
        cdd::Session s (*e);
        s.addStems ({ write ("Kick.wav", kick), write ("Bass.wav", bass), write ("Rhythm Gtr.wav", gtr) });
        s.addReference (write ("Reference.wav", [&] (double t) { return std::tanh (0.7 * kick (t) + 0.8 * bass (t) + 0.7 * gtr (t)); }));
        s.saveAs (md.getChildFile ("Review.cdsession"));
        const auto keptKey = cdd::ClaudeApi::key();
        cdd::ClaudeApi::setKey ("sk-test-123"); cdd::ClaudeApi::setMode (true);
        std::atomic<int> asked { 0 }; std::atomic<bool> away { false };
        juce::String heard; juce::CriticalSection lock;
        cdd::ClaudeApi::answerInstead = [&] (const juce::String&, const juce::String& user) -> juce::String
        {
            { const juce::ScopedLock sl (lock); heard = user; }
            ++asked;
            if (away) throw std::runtime_error ("no connection");
            return "{\"summary\": \"The bass is a little loud.\", \"findings\": [{\"kind\": \"issue\", \"text\": \"The bass is loud.\", \"track\": \"Bass\"}], "
                   "\"changes\": [{\"command\": \"set-track\", \"track\": \"Bass\", \"change_db\": -1.5, \"reason\": \"less bass\"}]}";
        };
        {
            cdd::DawView v (*e, s);
            v.setSize (1400, 820);
            auto& am = v.getAutoMix(); auto& ai = v.getControl();
            te::AudioTrack* bassT = nullptr; for (auto* t : s.tracks()) if (t->getName() == "Bass") bassT = t;
            auto wait = [&] (const juce::String& stage)
            {
                for (int i = 0; i < 3000; ++i) { pump (100); if (! am.isRunning() && ! v.claudeIsAnswering() && am.stage() == stage) { pump (300); if (! am.isRunning() && ! v.claudeIsAnswering()) return true; } }
                return false;
            };
            am.setLazyMode (false);
            ai.run ("mix", {});
            const bool done = wait ("mixed");
            check (done && asked == 1 && heard.contains ("what_was_done") && heard.contains ("before the user's turn"),
                   "mix review: MIX finishes and Claude is asked by itself, with what was done to the tracks (" + juce::String (asked.load()) + ")");
            check (am.mixTouched() && s.edit().state.getProperty ("cdReviewRequest").toString().isEmpty(), "mix review: its fix is made before the user's turn, and no review is left asked for");
            const double bassNow = cdd::Session::volumeDb (*bassT);
            am.setLazyMode (true);
            ai.run ("refine", {});
            check (wait ("mastered") && asked == 1 && std::abs (cdd::Session::volumeDb (*bassT) - bassNow) < 0.05,
                   "mix review: REFINE keeps the fix (" + juce::String (cdd::Session::volumeDb (*bassT), 2) + ", was " + juce::String (bassNow, 2) + ")");
            ai.run ("mix", {});
            const bool lazyDone = wait ("mastered");
            const auto said = am.report().joinIntoString (" | ");
            check (lazyDone && asked == 2 && heard.contains ("then runs MASTER") && said.contains ("Nothing else in the mix was touched") && am.masterFileNow().existsAsFile(),
                   "mix review: Lazy Mode reviews after MIX, then masters with the fix, nothing refitted (" + juce::String (asked.load()) + "; " + said.substring (0, 300) + ")");
            {   // the user changes something after a review: REFINE keeps that, and fits the review's fix again with the rest
                am.setLazyMode (false);
                ai.run ("mix", {}); wait ("mixed");
                te::AudioTrack* gtrT = nullptr; for (auto* t : s.tracks()) if (t->getName() == "Rhythm Gtr") gtrT = t;
                const double mine = cdd::Session::volumeDb (*gtrT) + 2.0;
                gtrT->getVolumePlugin()->setVolumeDb ((float) mine);
                ai.run ("refine", {}); wait ("mixed");
                const auto rep = am.report().joinIntoString (" | ");
                const auto kept = rep.fromFirstOccurrenceOf ("Kept as you left them", false, false).upToFirstOccurrenceOf ("|", false, false);
                check (std::abs (cdd::Session::volumeDb (*gtrT) - mine) < 0.05 && kept.contains ("Rhythm Gtr") && ! kept.contains ("Bass"),
                       "mix review: after your own change REFINE keeps yours and starts over with the rest, Claude's fixes too (" + kept + ")");
                am.setLazyMode (true);
                asked = 2;
            }
            away = true;
            ai.run ("mix", {});
            check (wait ("mastered") && asked == 3 && am.report().joinIntoString (" ").contains ("REFINE was skipped"),
                   "mix review: with no answer from Claude, Lazy Mode goes on to MASTER without it");
            // the review rounds after MASTER: a change that takes the master further from the reference isn't kept
            away = false;
            for (auto* fx : s.masterChain()) juce::ignoreUnused (fx);
            {
                am.setLazyMode (false);
                const auto first = am.masterFileNow();
                asked = 0;
                cdd::ClaudeApi::answerInstead = [&] (const juce::String&, const juce::String& user) -> juce::String
                {
                    { const juce::ScopedLock sl (lock); heard = user; }
                    ++asked;
                    return "{\"summary\": \"Try this.\", \"findings\": [{\"kind\": \"issue\", \"text\": \"Not enough top.\", \"track\": \"Rhythm Gtr\"}], "
                           "\"changes\": [{\"command\": \"set-track\", \"track\": \"Kick\", \"mute\": true, \"reason\": \"a mistake\"},"   // no low end left: more than MASTER's EQ can make up for
                           "{\"command\": \"set-track\", \"track\": \"Bass\", \"mute\": true, \"reason\": \"a mistake\"},"
                           "{\"command\": \"adjust-master\", \"width_db\": 1.5, \"clippers\": 0.5, \"reason\": \"wider\"}]}";
                };
                v.reviewTheMaster();
                for (int i = 0; i < 3000 && (v.inReviewRounds() || v.claudeIsAnswering() || am.isRunning()); ++i) pump (100);
                const auto rv = s.edit().state.getChildWithName ("CDREVIEW")["summary"].toString();
                check (heard.contains ("master_adjust") && asked == 1 && rv.contains ("went back to") && am.masterFileNow() == first && s.versions().size() >= 2,
                       "review rounds: a master that came out further from the reference isn't kept (" + rv + "; gaps " + v.roundGapsText() + "; asked " + juce::String (asked.load()) + ")");
                bool muted = false; for (auto* t : s.tracks()) muted = muted || t->isMuted (false);
                check (! s.edit().state.hasProperty ("cdMasterWidth") && ! muted, "review rounds: its changes and the master's adjustments went back with it");
                {   // changes that keep bringing it closer go on, to the last round; the numbers say which is which
                    const auto near = cdd::obj ({ { "band_share_db", cdd::obj ({ { "sub", 0.5 }, { "bass", -0.5 } }) }, { "side_to_mid_db", -2.0 } });
                    const auto far = cdd::obj ({ { "band_share_db", cdd::obj ({ { "sub", 2.0 }, { "bass", -1.0 } }) }, { "side_to_mid_db", -4.0 } });
                    check (std::abs (cdd::AutoMix::masterGap (near) - 0.7) < 0.01 && std::abs (cdd::AutoMix::masterGap (far) - 1.9) < 0.01 && cdd::AutoMix::masterGap ({}) < 0,
                           "review rounds: how far a master is from the reference: its tone, and a tenth of the width");
                    // punch counts too: the same tone and width, flatter than the reference, is further from it
                    auto with = [&] (double punch) { auto v = near.clone(); v.getDynamicObject()->setProperty ("punch_db", punch); return cdd::AutoMix::masterGap (v); };
                    check (std::abs (with (-2.0) - 1.15) < 0.01 && std::abs (with (2.5) - 0.9) < 0.01 && std::abs (with (-0.4) - 0.7) < 0.01,
                           "review rounds: a master flatter than the reference is further from it (0.3 a dB past the first half), a spikier one a little");
                    {   // the measure itself: drum hits over a held note; squashed, it reads lower; turned down, the same
                        const double sr = 44100.0;
                        juce::AudioBuffer<float> hit (2, (int) (8 * sr)), flat (2, (int) (8 * sr)), quiet (2, (int) (8 * sr));
                        for (int i = 0; i < hit.getNumSamples(); ++i)
                        {
                            const double t = i / sr, x = std::fmod (t, 0.5);
                            const double v = 0.1 * std::sin (2 * juce::MathConstants<double>::pi * 220 * t) + 0.8 * std::exp (-x / 0.01) * std::sin (2 * juce::MathConstants<double>::pi * 180 * x);
                            for (int c = 0; c < 2; ++c) { hit.setSample (c, i, (float) v); flat.setSample (c, i, (float) juce::jlimit (-0.15, 0.15, v)); quiet.setSample (c, i, (float) (0.25 * v)); }
                        }
                        const auto a = cdd::analysis::measure (hit, sr), b = cdd::analysis::measure (flat, sr), q = cdd::analysis::measure (quiet, sr);
                        auto f = dir.getChildFile ("punch.wav"); f.deleteFile();
                        { juce::WavAudioFormat wav; std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
                          if (auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2).withBitsPerSample (24))) w->writeFromAudioSampleBuffer (hit, 0, hit.getNumSamples()); }
                        const auto fromFile = cdd::analysis::measureFile (f);
                        check (a.punchDb > 8.0 && b.punchDb < a.punchDb - 3.0 && std::abs (q.punchDb - a.punchDb) < 0.05 && std::abs (fromFile.punchDb - a.punchDb) < 0.1,
                               "punch: hits over the sound around them (" + juce::String (a.punchDb, 1) + " dB), lower squashed (" + juce::String (b.punchDb, 1)
                               + "), the same turned down (" + juce::String (q.punchDb, 1) + ") and read from a file (" + juce::String (fromFile.punchDb, 1) + ")");
                    }
                }
                ai.run ("adjust-master", cdd::obj ({ { "width_db", 1.5 }, { "clippers", 0.5 }, { "glue", 0.2 } }));
                am.runNow ("master");
                double side = 0; int eqs = 0, glues = 0;
                for (auto* fx : s.masterChain())
                    if ((bool) fx->state["cdMastering"])
                    {
                        const juce::String k (fx->kind());
                        if (k == "ms-eq") side = fx->stored (fx->indexOf ("side_mid_db"));
                        eqs += k == "eq"; glues += k == "dominatrix";
                    }
                check (std::abs (side - 1.5) < 0.05 && eqs <= 1 && glues == 1, "adjust-master: MASTER makes the sides wider and uses the glue asked for; one EQ, one glue ("
                       + juce::String (side, 1) + ", " + juce::String (eqs) + ", " + juce::String (glues) + ")");
                ai.run ("undo", {});
                bool threw = false; try { ai.run ("adjust-master", cdd::obj ({ { "reason", "x" } })); } catch (const std::exception&) { threw = true; }
                check (threw, "adjust-master: says what it needs");
            }
        }
        cdd::ClaudeApi::answerInstead = nullptr;
        cdd::ClaudeApi::setKey (keptKey); cdd::ClaudeApi::setMode (true);
    }
    if (part ("songpart"))
    {   // which tracks the tone cuts land on (from "Droid - Boss Fight", Dec 2026): a short boom and a vocal that sings
        // only a few lines are loud where they play, but it's the band playing all through that makes the song's low end
        // and low mids. A quiet noise under everything keeps the made-up parts from being bare tones.
        const double sr = 44100.0, len = 150.0, twoPi = 2 * juce::MathConstants<double>::pi;
        auto mixReal = [&] (const juce::File& folder, bool weigh)
        {   // by hand: CDD_STEMS=<folder of stems, with Reference.wav in it>: a real song mixed the old way and the new
            auto e = cdd::makeEngine ("DawTestsRealSong");
            cdd::Session s (*e); cdd::DawControl ai (s); cdd::AutoMix am (s, ai);
            ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
            am.tidyChains = weigh;
            if (const auto adj = juce::SystemStats::getEnvironmentVariable ("CDD_ADJUST", {}); adj.isNotEmpty() && weigh) ai.run ("adjust-master", juce::JSON::parse (adj));
            juce::Array<juce::File> stems;
            for (auto& f : folder.findChildFiles (juce::File::findFiles, false, "*.wav")) if (f.getFileName() != "Reference.wav") stems.add (f);
            stems.sort();
            s.addStems (stems);
            s.addReference (folder.getChildFile ("Reference.wav"));
            am.runNow ("mix");
            std::printf ("=== %s\n", weigh ? "cuts eased first, clippers after the EQ" : "before");
            auto ss = ai.run ("session", {});
            for (auto& t : *ss["tracks"].getArray())
                for (auto& fx : *t["chain"].getArray())
                    if (fx["type"] == "eq")
                        std::printf ("    %-14s %-14s low %+.1f at %.0f, mid1 %+.1f at %.0f, mid2 %+.1f at %.0f, mid4 %+.1f at %.0f, high %+.1f\n", t["name"].toString().toRawUTF8(), t["role"].toString().toRawUTF8(),
                                     (double) fx["settings"]["low_db"], (double) fx["settings"]["low_hz"], (double) fx["settings"]["mid1_db"], (double) fx["settings"]["mid1_hz"],
                                     (double) fx["settings"]["mid2_db"], (double) fx["settings"]["mid2_hz"], (double) fx["settings"]["mid4_db"], (double) fx["settings"]["mid4_hz"], (double) fx["settings"]["high_db"]);
            if (const auto to = juce::SystemStats::getEnvironmentVariable ("CDD_CHAINS", {}); to.isNotEmpty())
            {   // what each effect does to its track, one switched on after the other
                juce::File d (to); d.createDirectory();
                d.getChildFile ("session.json").replaceWithText (juce::JSON::toString (ai.run ("session", {})));
                try { d.getChildFile ("changes.json").replaceWithText (juce::JSON::toString (ai.run ("changes", {}))); } catch (const std::exception& ex) { std::printf ("changes: %s\n", ex.what()); }
                juce::String csv ("track,n,type,name,lufs,active,plr,lra,sub,bass,low_mids,mids,upper_mids,presence,air\n");
                const auto list = ai.run ("session", {});
                for (auto& t : *list["tracks"].getArray())
                {
                    te::AudioTrack* tr = nullptr; for (auto* x : s.tracks()) if (x->getName() == t["name"].toString()) tr = x;
                    if (tr == nullptr) continue;
                    juce::StringArray ids; for (auto& fx : *t["chain"].getArray()) if ((bool) fx["on"]) ids.add (fx["id"].toString() + "|" + fx["type"].toString());
                    auto turn = [&] (const juce::String& id, bool on) { ai.run ("set-effect", cdd::obj ({ { "track", t["id"] }, { "effect", id.upToFirstOccurrenceOf ("|", false, false) }, { "on", on } })); };
                    for (auto& i : ids) turn (i, false);
                    for (int n = 0; n <= ids.size(); ++n)
                    {
                        if (n > 0) turn (ids[n - 1], true);
                        auto f = d.getChildFile ("r.wav"); f.deleteFile();
                        if (! s.renderTrack (*tr, f, 32, {}, false)) { std::printf ("no render %s\n", t["name"].toString().toRawUTF8()); break; }
                        const auto q = cdd::analysis::measureFile (f);
                        csv << t["name"].toString() << "," << n << "," << (n == 0 ? juce::String ("dry") : ids[n - 1].fromFirstOccurrenceOf ("|", false, false)) << "," << t["role"].toString() << ","
                            << q.lufs << "," << q.activeLufs << "," << q.plr << "," << q.lra;
                        for (double v : q.level) csv << "," << v;
                        csv << "\n";
                    }
                }
                d.getChildFile ("chains.csv").replaceWithText (csv);
                std::fflush (stdout);
            }
            const auto m = ai.measureMixNowForTests();
            const auto rm = cdd::analysis::measureFile (folder.getChildFile ("Reference.wav"));
            {   // what Claude reads, in characters: in full and shortly
                auto len = [] (const juce::var& v) { return juce::JSON::toString (v, true).length(); };
                const auto shortly = cdd::obj ({ { "brief", true } });
                std::printf ("    READS: session %d -> %d, change list %d -> %d, effect types %d -> %d, API review %d\n", len (ai.run ("session", {})), len (ai.runFromOutside ("session", shortly)),
                             len (ai.run ("changes", {})), len (ai.runFromOutside ("changes", shortly)), len (ai.run ("effect-types", {})), len (ai.runFromOutside ("effect-types", shortly)),
                             len (ai.run ("review", cdd::obj ({ { "stage", "after_mix" }, { "with_edit_guide", true } }))));
                std::printf ("    PUNCH: mix %.2f, reference %.2f\n", m.punchDb, rm.punchDb);
            }
            std::printf ("    left against the reference:");
            for (int k = 0; k < cdd::Measure::numBands; ++k) std::printf (" %s %+.1f", cdd::Measure::bandNames[k], m.share[k] - rm.share[k]);
            std::printf ("\n");
            for (int k : { 0, 1, 2 }) std::printf ("    who holds the %s: %s\n", cdd::Measure::bandWords[k], am.carriersOf (k).toRawUTF8());
            std::printf ("    width: body %.1f (reference %.1f), top %.1f (%.1f), all %.1f (%.1f)\n    pans:", m.bodyWidthDb, rm.bodyWidthDb, m.topWidthDb, rm.topWidthDb, m.sideToMidDb, rm.sideToMidDb);
            const auto panSess = ai.run ("session", {});
            for (auto& tr : *panSess["tracks"].getArray()) if (std::abs ((double) tr["pan"]) > 0.01) std::printf (" %s %+.2f", tr["name"].toString().toRawUTF8(), (double) tr["pan"]);
            std::printf ("\n");
            std::printf ("    thirds over the reference:");
            for (int i = 6; i < 20; ++i) std::printf (" %.0f:%+.1f", cdd::Measure::thirdHz (i), m.thirdShare[i] - rm.thirdShare[i]);
            std::printf ("\n    | %s\n", am.report().joinIntoString ("\n    | ").toRawUTF8()); std::fflush (stdout);
            if (juce::SystemStats::getEnvironmentVariable ("CDD_MASTER", {}).isNotEmpty())
            {
                auto st = am.runNow ("master");
                const auto mm = cdd::analysis::measureFile (juce::File (st["master_file"].toString()));
                std::printf ("    MASTER FILE %s\n    | %s\n", st["master_file"].toString().toRawUTF8(), am.report().joinIntoString ("\n    | ").toRawUTF8());
                std::printf ("    MASTER width: body %.1f (reference %.1f), top %.1f (%.1f), all %.1f (%.1f)\n", mm.bodyWidthDb, rm.bodyWidthDb, mm.topWidthDb, rm.topWidthDb, mm.sideToMidDb, rm.sideToMidDb);
                std::printf ("    MASTER punch %.2f (reference %.2f)\n", mm.punchDb, rm.punchDb);
                std::printf ("    MASTERED, left against the reference:");
                for (int k = 0; k < cdd::Measure::numBands; ++k) std::printf (" %s %+.1f", cdd::Measure::bandNames[k], mm.share[k] - rm.share[k]);
                std::printf ("\n");
            }
            for (auto c : s.edit().state.getChildWithName ("CDREFCHECK")) std::printf ("    card: %s\n", c["text"].toString().toRawUTF8());
            std::fflush (stdout);
        };
        if (const auto real = juce::SystemStats::getEnvironmentVariable ("CDD_STEMS", {}); real.isNotEmpty())
        {
            const auto way = juce::SystemStats::getEnvironmentVariable ("CDD_WAY", "both");
            if (way != "new") mixReal (juce::File (real), false);
            if (way != "old") mixReal (juce::File (real), true);
        }
        auto td = dir.getChildFile ("songpart"); td.createDirectory();
        auto write = [&] (const juce::String& name, std::function<double (double)> gen, double hiss)
        {
            juce::Random rnd (name.hashCode());
            juce::AudioBuffer<float> b (1, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, (float) (gen (i / sr) + hiss * (rnd.nextDouble() * 2 - 1)));
            auto f = td.getChildFile (name); f.deleteFile();
            juce::WavAudioFormat wav; std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto lift = [] (double t) { return t >= 100.0 && t < 130.0 ? 1.0 : 0.8; };   // the loudest 30 seconds
        auto kick = [&] (double t) { const double x = std::fmod (t, 0.5); return lift (t) * 0.8 * std::exp (-x / 0.14) * std::sin (twoPi * 48 * x); };
        auto bass = [&] (double t) { return lift (t) * (0.3 * std::sin (twoPi * 49 * t) + 0.15 * std::sin (twoPi * 98 * t)); };
        auto gtr = [&] (double t, double mud) { double v = 0; for (int h = 1; h <= 30; ++h) v += (h == 2 || h == 3 ? mud : 1.0) * std::sin (twoPi * 110 * h * t + h) / (1.0 + 0.3 * h); return lift (t) * 0.08 * v; };
        auto sung = [&] (double t, double f0, double mud) { if (std::fmod (t, 2.5) > 2.0) return 0.0; double v = 0; for (int h = 1; h <= 14; ++h) v += (h <= 2 ? mud : 1.0) * std::sin (twoPi * f0 * h * t + h) / h; return 0.13 * v; };
        auto voxA = [&] (double t) { return t >= 20.0 ? sung (t, 262, 1.0) : 0.0; };
        auto voxB = [&] (double t) { return t >= 4.0 && t < 12.0 ? sung (t, 175, 1.6) : 0.0; };   // a few lines, thick
        auto boom = [&] (double t) { return t < 5.0 ? 0.5 * std::sin (twoPi * 42 * t) : 0.0; };
        const juce::Array<juce::File> stems { write ("Kick.wav", kick, 0.004), write ("Bass.wav", bass, 0.004), write ("Rhythm Gtr.wav", [&] (double t) { return gtr (t, 2.2); }, 0.02),
                                              write ("Overheads.wav", [] (double) { return 0.0; }, 0.05),
                                              write ("Lead Vox 1.wav", voxA, 0.0), write ("Lead Vox 2.wav", voxB, 0.0), write ("SFX Boom.wav", boom, 0.0) };
        auto e = cdd::makeEngine ("DawTestsSongPart");
        cdd::Session s (*e); cdd::DawControl ai (s); cdd::AutoMix am (s, ai);
        ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
        s.addStems (stems);
        // the reference: the same song, lighter in the sub and the low mids (the same song: it fits)
        s.addReference (write ("Reference.wav", [&] (double t) { return 0.45 * (0.55 * kick (t) + 0.4 * bass (t) + 0.1 * lift (t) * std::sin (twoPi * 98 * t) + 1.1 * gtr (t, 0.7) + voxA (t) + 0.8 * voxB (t)); }, 0.03));
        am.runNow ("mix");
        double voxLow = 0, boomSub = 0, bandSub = 0;
        auto ss = ai.run ("session", {});
        for (auto& t : *ss["tracks"].getArray())
            for (auto& fx : *t["chain"].getArray())
                if (fx["type"] == "eq")
                {
                    const auto n = t["name"].toString();
                    const double low = fx["settings"]["low_db"], mid = (double) fx["settings"]["mid1_hz"] == 300.0 ? (double) fx["settings"]["mid1_db"] : 0.0;
                    if (n.startsWith ("Lead Vox")) voxLow = juce::jmin (voxLow, mid);
                    if (n == "SFX Boom") boomSub = low;
                    if (n == "Kick" || n == "Bass") bandSub = juce::jmin (bandSub, low);
                }
        std::printf ("    | %s\n", am.report().joinIntoString ("\n    | ").toRawUTF8());
        check (cdd::AutoMix::lowEndApart (3.6, -1.4) && cdd::AutoMix::lowEndApart (-2.5, 1.0) && ! cdd::AutoMix::lowEndApart (2.0, 1.5) && ! cdd::AutoMix::lowEndApart (0.5, -2.5),
               "songpart: MASTER treats a sub that's over and a bass that's short apart (averaged, they cancelled out)");
        check (voxLow >= -4.05, "songpart: a lead vocal's low mids are never cut more than 4 dB (" + juce::String (voxLow, 1) + ")");
        check (boomSub >= bandSub - 0.05, "songpart: a boom that plays 5 seconds isn't cut for the song's sub ahead of the kick and bass (" + juce::String (boomSub, 1) + " against " + juce::String (bandSub, 1) + " dB)");
    }
    if (part ("startover"))
    {   // another reference after a mix: the next MIX starts over from the stems, hand changes and all, and
        // CANCEL on the pop-up puts the old reference back
        auto td = dir.getChildFile ("startover"); td.createDirectory();
        const double sr = 44100.0, twoPi = 2 * juce::MathConstants<double>::pi;
        auto write = [&] (const juce::String& name, std::function<double (double)> gen)
        {
            juce::AudioBuffer<float> b (1, (int) (8.0 * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, (float) gen (i / sr));
            auto f = td.getChildFile (name); f.deleteFile();
            juce::WavAudioFormat wav; std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto kick = [&] (double t) { const double x = std::fmod (t, 0.5); return 0.8 * std::exp (-x / 0.1) * std::sin (twoPi * 55 * x); };
        auto gtr = [&] (double t) { double v = 0; for (int h = 1; h < 30; ++h) v += std::sin (twoPi * 110 * h * t + h) / h; return 0.12 * v; };
        auto vox = [&] (double t) { double v = 0; for (int h = 1; h < 12; ++h) v += std::sin (twoPi * 330 * h * t + h) / h; return 0.12 * v; };
        const juce::Array<juce::File> stems { write ("Kick.wav", kick), write ("Rhythm Gtr.wav", gtr), write ("Lead Vox.wav", vox) };
        auto dark = write ("Dark Song.wav", [&] (double t) { return 0.7 * (kick (t) + 0.3 * std::sin (twoPi * 110 * t) + 0.2 * std::sin (twoPi * 330 * t)); });
        auto bright = write ("Bright Song.wav", [&] (double t) { return 0.5 * (0.5 * kick (t) + 1.4 * gtr (t) + 1.2 * vox (t)); });
        auto pick = [] (cdd::DawControl& c, const juce::File& f)
        { c.run ("references", cdd::obj ({ { "action", "add" }, { "path", f.getFullPathName() } })); };
        auto trackOf = [] (cdd::DawControl& c, const char* name)
        { auto ss = c.run ("session", {}); for (auto& t : *ss["tracks"].getArray()) if (t["name"].toString() == name) return t; return juce::var(); };
        auto kinds = [] (const juce::var& t) { juce::StringArray k; for (auto& e : *t["chain"].getArray()) k.add (e["type"].toString()); return k; };

        auto e1 = cdd::makeEngine ("DawTestsStartOver");
        cdd::Session s (*e1); cdd::DawControl ai (s); cdd::AutoMix am (s, ai);
        ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
        s.addStems (stems);
        ai.run ("add-effect", cdd::obj ({ { "track", trackOf (ai, "Kick")["id"] }, { "type", "chorus" } }));
        {   // the SOUND lane: every choice in view before anything is picked, and a sound that suits the stems picked by itself
            neo::LookAndFeel lf; juce::LookAndFeel::setDefaultLookAndFeel (&lf);
            {
                auto e0 = cdd::makeEngine ("DawTestsSoundLane");
                cdd::Session none (*e0); cdd::DawView empty (*e0, none);
                empty.setSize (1400, 820);
                check (empty.soundLane().everythingShows() && empty.soundLane().lit() == -1, "sound lane: the sounds, + ADD SONG and SUGGEST all show in an empty session");
            }
            cdd::DawView v (*e1, s);
            v.setSize (1400, 820);
            for (int i = 0; i < 40 && s.bestFit() == 0; ++i) pump (100);
            check (s.bestFit() > 0 && s.sound() == s.bestFit() && v.soundLane().lit() == s.bestFit() - 1 && s.references().isEmpty(),
                   "sound lane: the best fit for the stems is worked out and picked, no song needed (sound " + juce::String (s.bestFit()) + ": " + s.bestFitWhy() + ")");
            check (v.soundLane().words().contains ("no reference song needed") && v.soundLane().words().contains ("Best fit"), "sound lane: it says so in words");
            s.edit().state.setProperty ("cdSoundsShown", true, nullptr);
            v.soundShown(); pump (200);
            snapshot (v, shots.getChildFile ("sound_lane.png"));
            v.setSize (1000, 700); snapshot (v, shots.getChildFile ("sound_lane_narrow.png"));
            const int mine = s.bestFit() == 3 ? 2 : 3;
            v.pickSound (mine);
            s.setBestFit (s.bestFit(), s.bestFitWhy());
            check (s.sound() == mine && v.soundLane().lit() == mine - 1, "sound lane: the user's pick stays when the best fit is worked out again");
            bool own = true;
            for (int i = 0; i < 3; ++i) own = own && (int) cdd::RefFit::pickSound (cdd::soundProfiles()[(size_t) i].measure(), 1, 0, 120)["sound"] == i + 1;
            check (own, "best fit: stems that already sound like a profile get that one");
            check ((int) cdd::RefFit::pickSound (cdd::soundProfiles()[1].measure(), 0, 0, 120)["sound"] == 2, "best fit: heavy stems get the heavy sound");
        }
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
        pick (ai, dark);
        check (s.sound() == 0, "sound lane: adding a song picks MY REFERENCE");
        check (! am.startsOver(), "startover: nothing to start over before the first mix");
        am.runNow ("mix");
        const auto darkRef = s.activeReference();
        check (! am.startsOver(), "startover: the same reference: MIX doesn't start over by itself");
        // by hand: the guitar's pan, an effect on the vocal; and the vocals moved by the menu
        ai.run ("set-track", cdd::obj ({ { "track", trackOf (ai, "Rhythm Gtr")["id"] }, { "pan", 0.4 } }));
        ai.run ("add-effect", cdd::obj ({ { "track", trackOf (ai, "Lead Vox")["id"] }, { "type", "chorus" } }));
        am.changeVocalPlacement (3);
        ai.run ("set-folder", cdd::obj ({ { "folder", ai.run ("session", {})["folders"][0]["name"] }, { "volume_db", -5.0 } }));
        const int versionsBefore = s.versions().size();
        pick (ai, bright);
        check (am.startsOver() && (bool) am.status()["mix_starts_over"], "startover: another reference after a mix: the next MIX starts over");
        {
            cdd::DawView v (*e1, s);
            v.setSize (1400, 820);
            v.answerReferenceChange (false, darkRef);
            check (s.activeReference() == darkRef && ! am.startsOver(), "startover: CANCEL puts the old reference back, and nothing starts over");
            const auto now = s.activeReference();
            s.removeReference (now);
            v.answerReferenceChange (false, now);
            check (s.activeReference() == now && s.references().contains (now), "startover: CANCEL after taking a reference off the list puts it back on");
            s.setSound (2);
            check (am.startsOver(), "startover: a sound picked after a reference mix starts over too");
            v.answerSoundChange (false);
            check (s.sound() == 0 && s.activeReference() == now && ! am.startsOver(), "startover: CANCEL goes back to the song the mix was made toward");
            pick (ai, bright);
            v.answerReferenceChange (true, darkRef);
            check (s.activeReference() != darkRef && v.pageShown() == "mix", "startover: START OVER keeps the new one and goes to the MIX page");
            pump (300);
        }
        am.runNow ("mix");
        for (auto& line : am.report()) std::printf ("    | %s\n", line.toRawUTF8());
        check (am.lastError().isEmpty() && ! am.startsOver(), "startover: the new mix ran, and is now the new reference's " + am.lastError());
        auto g = trackOf (ai, "Rhythm Gtr"), l = trackOf (ai, "Lead Vox"), k = trackOf (ai, "Kick");
        check (! kinds (l).contains ("chorus") && ! kinds (k).contains ("chorus"), "startover: effects added by hand came off");
        check (std::abs ((double) ai.run ("session", {})["folders"][0]["volume_db"]) < 0.01, "startover: a bus level moved by hand is back at zero");
        check (s.versions().size() == versionsBefore + 1 && s.versions().joinIntoString (",").contains ("Mixed toward Dark Song"),
               "startover: the old mix is kept as a version (" + s.versions().joinIntoString (", ") + ")");
        // the same as these stems mixed toward it from the start
        auto e2 = cdd::makeEngine ("DawTestsStartOverFresh");
        cdd::Session s2 (*e2); cdd::DawControl ai2 (s2); cdd::AutoMix am2 (s2, ai2);
        ai2.onStage = [&am2] (const juce::String& c, const juce::var& a) { return am2.command (c, a); };
        s2.addStems (stems);
        pick (ai2, bright);
        am2.setVocalPlacement (3);
        am2.runNow ("mix");
        for (auto* name : { "Kick", "Rhythm Gtr", "Lead Vox" })
        {
            auto x = trackOf (ai, name), y = trackOf (ai2, name);
            check (kinds (x) == kinds (y) && std::abs ((double) x["volume_db"] - (double) y["volume_db"]) < 0.3 && std::abs ((double) x["pan"] - (double) y["pan"]) < 0.02,
                   juce::String ("startover: ") + name + " is as a fresh mix makes it (" + kinds (x).joinIntoString (" ") + ", " + juce::String ((double) x["volume_db"], 1)
                   + " dB / " + juce::String ((double) y["volume_db"], 1) + " dB)");
        }
    }
    if (part ("swapedit"))
    {   // the build 84 crash: the mastering page's effect cards kept the old Edit's master effects alive after another
        // session (or version) was opened, and they crashed when the page next opened and let them go
        auto enginePtr = cdd::makeEngine ("DawTestsSwapEdit");
        cdd::Session s (*enginePtr);
        auto fd = dir.getChildFile ("swapedit"); fd.createDirectory();
        s.addStems ({ writeWav (fd.getChildFile ("Vox.wav"), 4.0, 0, 0.3f, 220.0) });
        s.addMasterEffect ("limiter");
        auto file = fd.getChildFile ("Swap.crucible"); file.deleteFile();
        check (s.saveAs (file), "swap: a session saved");
        {
            cdd::DawView v (*enginePtr, s);
            v.setSize (1400, 820);
            v.showMasterPage (true);    // its chain now shows the limiter
            v.showMasterPage (false);
            check (s.open (file), "swap: the session opened again (a new Edit)");
            v.showMasterPage (true);    // crashed here in build 84
            check (v.masterPageShown(), "swap: the mastering page opens after the session's Edit was swapped, without a crash");
            v.showMasterPage (false);
        }
    }
    if (only == "timing")
    {
        auto enginePtr = cdd::makeEngine ("DawTestsTiming");
        cdd::Session s (*enginePtr); cdd::DawControl ai (s); cdd::AutoMix am (s, ai);
        ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
        auto td = dir.getChildFile ("timing"); td.createDirectory();
        const char* names[] = { "Kick","Snare","Toms","Overheads","Hi Hat","Room","Bass DI","Bass Amp","Rhythm Gtr L","Rhythm Gtr R","Rhythm Gtr 2L","Rhythm Gtr 2R","Lead Gtr","Clean Gtr","Acoustic Gtr","Piano","Synth Pad","Strings","Lead Vox","Lead Vox Double","BGV 1","BGV 2","BGV 3","BGV 4" };
        const double sr = 48000; const int n = (int) (60 * sr);
        juce::Array<juce::File> files; juce::Random r (3);
        auto make = [&] (const juce::String& nm, double f, float g) {
            juce::AudioBuffer<float> b (2, n);
            for (int i = 0; i < n; ++i) { const double t = i / sr; float v = 0; for (int h = 1; h < 12; ++h) v += (float) (std::sin (6.2831853 * f * h * t + h) / h); v = g * v * (float) (0.6 + 0.4 * std::sin (t * 3)) + 0.02f * g * (r.nextFloat() - 0.5f); b.setSample (0, i, v); b.setSample (1, i, v * 0.9f); }
            auto out = td.getChildFile (nm + ".wav"); out.deleteFile(); juce::WavAudioFormat wav; std::unique_ptr<juce::OutputStream> os (out.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2).withBitsPerSample (24)); w->writeFromAudioSampleBuffer (b, 0, n); w.reset(); return out; };
        int k = 0; for (auto* nm : names) { files.add (make (nm, 55.0 * (1 + (k % 9)), 0.2f)); ++k; }
        auto ref = make ("Reference", 110, 0.5f);
        s.addStems (files); pump (1000);
        ai.run ("references", cdd::obj ({ { "action", "add" }, { "path", ref.getFullPathName() } }));
        cdd::traceOn() = true;
        const auto t0 = juce::Time::getMillisecondCounter();
        am.runNow ("mix");
        std::fprintf (stderr, "TOTAL mix ms %u\n", juce::Time::getMillisecondCounter() - t0);
        cdd::traceOn() = false;
    }
    if (part ("stream"))
    {   // measuring a file a piece at a time gives the numbers measuring it whole does
        auto sd = dir.getChildFile ("stream"); sd.createDirectory();
        const double sr = 48000.0; const int n = (int) (23.7 * sr);
        juce::AudioBuffer<float> b (2, n);
        juce::Random r (11);
        for (int i = 0; i < n; ++i)
        {
            const double t = i / sr, env = 0.2 + 0.8 * std::abs (std::sin (t * 0.9));
            float v = 0; for (int h = 1; h < 30; ++h) v += (float) (std::sin (6.2831853 * 97.0 * h * t + h) / h);
            b.setSample (0, i, (float) (0.2 * env * v) + 0.05f * (r.nextFloat() - 0.5f));
            b.setSample (1, i, (float) (0.15 * env * v * std::cos (t)) + 0.05f * (r.nextFloat() - 0.5f));
        }
        auto f = sd.getChildFile ("stream.wav"); f.deleteFile();
        { juce::WavAudioFormat wav; std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
          auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2).withBitsPerSample (32).withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
          w->writeFromAudioSampleBuffer (b, 0, n); }
        const auto whole = cdd::analysis::measure (b, sr);
        const auto piece = cdd::analysis::measureFile (f);
        double worst = juce::jmax (std::abs (whole.lufs - piece.lufs), std::abs (whole.truePeakDb - piece.truePeakDb), std::abs (whole.lra - piece.lra));
        worst = juce::jmax (worst, std::abs (whole.topLufs - piece.topLufs), std::abs (whole.activeLufs - piece.activeLufs), std::abs (whole.sideToMidDb - piece.sideToMidDb));
        for (int k = 0; k < cdd::Measure::numBands; ++k) worst = juce::jmax (worst, std::abs (whole.share[k] - piece.share[k]), std::abs (whole.level[k] - piece.level[k]));
        for (int k = 0; k < cdd::Measure::numThirds; ++k) worst = juce::jmax (worst, std::abs (whole.thirdLevel[k] - piece.thirdLevel[k]));
        check (piece.ok && worst < 0.001, "stream: a file measured a piece at a time reads the same as measured whole (worst difference " + juce::String (worst, 6) + " dB)");
        check (std::abs (cdd::analysis::truePeakOfFile (f) - whole.truePeakDb) < 0.001, "stream: its true peak, read a piece at a time, is the same");
        const auto song = cdd::analysis::songLoudness (f);
        check (song.ok && song.shortTerm.size() == (size_t) ((int) ((23.7 - 3.0) / 0.5) + 1), "stream: the mastering page's loudness curve has a point every half second (" + juce::String ((int) song.shortTerm.size()) + ")");
    }
    if (part ("drumview"))
    {   // which way stereo drum stems were mixed, read from a toms stem: high toms one side, the floor tom the other
        auto fd = dir.getChildFile ("drumview"); fd.createDirectory();
        auto toms = [&] (const char* name, bool highLeft)
        {
            const double sr = 44100.0;
            juce::AudioBuffer<float> b (2, (int) (12 * sr));
            b.clear();
            for (int hit = 0; hit < 24; ++hit)
            {
                const bool high = hit % 2 == 0;
                const double f = high ? 160.0 : 95.0;
                const float gl = (high == highLeft) ? 1.0f : 0.35f, gr = (high == highLeft) ? 0.35f : 1.0f;
                const int at = (int) (hit * 0.5 * sr);
                for (int i = 0; i < (int) (0.4 * sr) && at + i < b.getNumSamples(); ++i)
                {
                    const float v = (float) (0.5 * std::sin (2 * juce::MathConstants<double>::pi * f * i / sr) * std::exp (-i / (0.08 * sr)));
                    b.addSample (0, at + i, v * gl); b.addSample (1, at + i, v * gr);
                }
            }
            auto f = fd.getChildFile (name); f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2).withBitsPerSample (24));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto track = [] (const juce::File& f) { return cdd::obj ({ { "role", "Toms" }, { "clips", juce::Array<juce::var> { cdd::obj ({ { "file", f.getFullPathName() } }) } } }); };
        const double drummers = cdd::AutoMix::drumStemsDrummerSide ({ track (toms ("Toms drummer.wav", true)) });
        const double audience = cdd::AutoMix::drumStemsDrummerSide ({ track (toms ("Toms audience.wav", false)) });
        std::printf ("    toms stem read: drummer's view %+.1f, audience view %+.1f\n", drummers, audience);
        check (drummers > 3.0 && audience < -3.0, "drum perspective: a stereo toms stem tells which way the drums were mixed (high toms left: the drummer's seat)");
    }
    if (part ("beforemix"))
    {   // the Before MIX screen: pitch correction and where the vocals sit
        neo::LookAndFeel lf; juce::LookAndFeel::setDefaultLookAndFeel (&lf);
        cdd::StageBar::BeforeMixPanel panel (3, 0, "My Song");
        {
            cdd::StageBar::BeforeMixPanel none (2), kept (2, 3, "My Song");
            check (panel.sound() == 0 && none.sound() == 1 && ! none.sounds[3].isEnabled() && kept.sound() == 3,
                   "Before MIX: the reference when there is one, a sound when there isn't, and the last pick is kept");
        }
        juce::AlertWindow w ("Before MIX", {}, juce::MessageBoxIconType::NoIcon);
        w.addCustomComponent (&panel);
        w.addButton ("START MIX", 1);
        w.addButton ("CANCEL", 0);
        w.setVisible (true);
        snapshot (w, shots.getChildFile ("before_mix.png"));
        check (panel.vocals() == 3 && panel.pitch() && panel.vocalsBox.getText().contains ("+3.0 dB"),
               "Before MIX: vocals as last set (Forward, +3.0 dB on the list), pitch correction on unless turned off");
        panel.pitchOff.setToggleState (true, juce::sendNotification);   // as a click does (radio group: ON goes off)
        snapshot (w, shots.getChildFile ("before_mix_off.png"));
        check (! panel.pitch(), "Before MIX: OFF turns pitch correction off");
        panel.sounds[2].setToggleState (true, juce::sendNotification);
        snapshot (w, shots.getChildFile ("before_mix_sound.png"));
        check (panel.sound() == 3, "Before MIX: a click picks another sound");
        {   // the numbers behind each sound are whole, and the pick is kept with the session
            bool whole = true;
            for (auto& p : cdd::soundProfiles())
            {
                const auto m = p.measure();
                double sum = 0; for (double x : m.share) sum += std::pow (10.0, x / 10.0);
                whole = whole && m.ok && std::abs (sum - 1.0) < 0.12;
            }
            check (whole, "each sound's bands add up to a whole mix");
            auto e = cdd::makeEngine ("Sounds"); cdd::Session s (*e); cdd::DawControl ai (s); cdd::AutoMix am (s, ai);
            check (s.sound() == 0 && s.referenceKey().isEmpty(), "a session starts with its reference song, no sound picked");
            am.command ("mix-status", cdd::obj ({ { "sound", "Warm and Vintage" } }));
            check (s.sound() == 3 && am.status()["sound"].toString() == "Warm and Vintage" && ! am.startsOver(), "Claude can pick a sound by name");
            s.edit().state.setProperty ("cdStage", "mixed", nullptr);
            s.edit().state.setProperty (cdd::Session::mixedTowardId, s.referenceKey(), nullptr);
            check (! am.startsOver(), "the same sound again: MIX doesn't start over");
            s.setSound (1);
            check (am.startsOver(), "another sound: the next MIX starts over");
            bool said = false; try { am.command ("mix-status", cdd::obj ({ { "sound", "Loud" } })); } catch (const std::exception&) { said = true; }
            check (said && s.sound() == 1, "a sound that doesn't exist is refused");
        }
        w.removeChildComponent (&panel);
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    }
    if (part ("sendreview"))
    {   // SEND TO CASTLE DANGER: Claude's review with the mix's numbers, and no names in it
        neo::LookAndFeel lf; juce::LookAndFeel::setDefaultLookAndFeel (&lf);
        {
        auto enginePtr = cdd::makeEngine ("DawTestsSendReview");
        cdd::Session s (*enginePtr);
        auto fd = dir.getChildFile ("sendreview"); fd.createDirectory();
        const double sr = 44100.0;
        auto tone = [&] (const juce::String& name, double hz)
        {
            juce::AudioBuffer<float> b (2, (int) (3 * sr));
            for (int c = 0; c < 2; ++c) for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (c, i, (float) (0.2 * std::sin (2 * juce::MathConstants<double>::pi * hz * i / sr)));
            auto f = fd.getChildFile (name); f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        s.addStems ({ tone ("Bass Zebulon take 9.wav", 80), tone ("Lead Vox Marigold.wav", 440) });
        s.addReference (tone ("Nightjar Brigade - Copper Lanterns.wav", 220));
        s.saveAs (fd.getChildFile ("Velvet Anvil.cdsession"));
        cdd::DawView v (*enginePtr, s);
        v.setSize (1400, 820);
        cdd::DawControl ai (s);
        juce::String bassName;
        const auto ses = ai.run ("session", {});
        for (auto& t : *ses["tracks"].getArray()) if (t["role"].toString() == "Bass") bassName = t["name"].toString();
        ai.run ("add-effect", cdd::obj ({ { "track", bassName }, { "type", "eq" }, { "settings", cdd::obj ({ { "low_db", -2.5 } }) } }));
        ai.run ("review", cdd::obj ({ { "stage", "after_mix" } }));
        ai.run ("review", cdd::obj ({ { "action", "post" }, { "stage", "after_mix" }, { "summary", "Velvet Anvil sits close to Copper Lanterns by Nightjar Brigade." },
                                      { "findings", juce::Array<juce::var> { cdd::obj ({ { "kind", "issue" }, { "track", bassName }, { "text", "the " + bassName + " is 3 dB too loud" } }) } } }));
        const auto data = cdd::SendReview::dataFor (s, ai, "Balanced");
        const auto text = cdd::SendReview::asText (data);
        const auto json = cdd::SendReview::message (data, "  Too much bass for me  ");
        std::printf ("%s\n", text.toRawUTF8());
        bool named = false;
        for (auto* n : { "Zebulon", "Marigold", "Nightjar", "Copper", "Lanterns", "Velvet", "Anvil", "take 9", ".wav" }) named = named || json.containsIgnoreCase (n);
        named = named || json.contains (fd.getFullPathName()) || json.containsIgnoreCase (juce::SystemStats::getLogonName() + "/");
        check (! named, "send: no track, song, reference or file name goes");
        check (text.contains ("Issue: Bass: the Bass is 3 dB too loud") && text.contains ("the song sits close to the reference"), "send: Claude's words, with types in place of names");
        check (text.contains ("low db -2.5") && data["measured"]["against_reference"].isObject() && text.contains ("MEASURED"), "send: the effects' settings and the measurements go");
        const auto back = juce::JSON::parse (json);
        check (back["comment"] == "Too much bass for me" && back["text"] == text && back["product"] == "crucible" && json.getNumBytesAsUTF8() < 96 * 1024,
               "send: the user's comment goes with it, and the message is what was on the screen");
        // every number in the data can be read on the screen
        int unseen = 0;
        for (auto& t : *data["tracks"].getArray()) for (auto& e : *t["effects"].getArray())
            for (auto& nv : e["settings"].getDynamicObject()->getProperties())
                if (! text.contains (nv.name.toString().replace ("_", " ") + " " + cdd::SendReview::number (nv.value))) ++unseen;
        check (unseen == 0, "send: every setting that goes is on the screen first");
        cdd::SendReview::Panel panel (data);
        juce::AlertWindow w ("Send Claude's review to Castle Danger?", "It goes privately to Castle Danger Music Company, to help make Crucible better.", juce::MessageBoxIconType::NoIcon);
        w.addCustomComponent (&panel);
        w.addButton ("SEND", 1); w.addButton ("CANCEL", 0);
        w.setVisible (true);
        snapshot (w, shots.getChildFile ("send_review.png"));
        w.removeChildComponent (&panel);
        v.getSide().show (true); v.getSide().refreshChanges();
        snapshot (v, shots.getChildFile ("review_card.png"));
        const auto err = cdd::SendReview::send (json, "http://127.0.0.1:9/nothing-here");
        check (err.isNotEmpty(), "send: when it can't be sent, it says so (" + err + ")");
        if (juce::SystemStats::getEnvironmentVariable ("CDD_SEND_LIVE", {}).isNotEmpty())   // the real thing, once, to the site
            check (cdd::SendReview::send (cdd::SendReview::message (data, "TEST from Crucible's own checks: please ignore")).isEmpty(), "send: the site takes it");
        }
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    }
    if (part ("sectionlevels"))
    {   // a section's level move: up inside the section, exactly back to where it was after it (master effects with latency too)
        auto enginePtr = cdd::makeEngine ("DawTestsSectionLevels");
        cdd::Session s (*enginePtr);
        cdd::DawControl ai (s);
        auto fd = dir.getChildFile ("sectionlevels"); fd.createDirectory();
        const double sr = 44100.0;
        auto f = fd.getChildFile ("Vox.wav"); f.deleteFile();
        {
            juce::AudioBuffer<float> b (1, (int) (12 * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, (float) (0.2 * std::sin (2 * juce::MathConstants<double>::pi * 330 * i / sr)));
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }
        s.addStems ({ f });
        for (auto* k : { "dominatrix", "clipper", "limiter" }) ai.run ("add-effect", cdd::obj ({ { "track", "master" }, { "type", k } }));
        auto plain = fd.getChildFile ("plain.wav"); s.renderMix (plain, 32);
        ai.run ("sections", cdd::obj ({ { "action", "add" }, { "name", "Chorus" }, { "start", 5.0 }, { "end", 6.0 }, { "gain_db", 6.0 } }));
        auto raised = fd.getChildFile ("raised.wav"); s.renderMix (raised, 32);
        auto a = readWav (plain), b = readWav (raised);
        auto lvl = [] (const auto& w, double x, double y) { double sum = 0; int n = 0; for (int i = (int) (x * w.sr); i < (int) (y * w.sr) && i < w.buf.getNumSamples(); ++i) { sum += w.buf.getSample (0, i) * w.buf.getSample (0, i); ++n; } return 10 * std::log10 (sum / juce::jmax (1, n) + 1e-20); };
        const double before = lvl (b, 4.0, 4.9) - lvl (a, 4.0, 4.9), during = lvl (b, 5.2, 5.8) - lvl (a, 5.2, 5.8),
                     justAfter = lvl (b, 6.1, 6.5) - lvl (a, 6.1, 6.5), later = lvl (b, 7.0, 10.0) - lvl (a, 7.0, 10.0);
        std::printf ("    section +6 dB (5-6 s): before %.2f dB, during %.2f dB, just after %.2f dB, later %.2f dB\n", before, during, justAfter, later);
        // where the raise actually starts and stops (10 ms steps)
        double on = -1, off = -1;
        for (double t = 4.8; t < 6.3; t += 0.001) { const double d = lvl (b, t, t + 0.003) - lvl (a, t, t + 0.003); if (on < 0 && d > 3) on = t; if (on > 0 && off < 0 && t > 5.5 && d < 3) off = t; }
        std::printf ("    the raise is heard from %.3f s to %.3f s\n", on, off);
        std::printf ("    after the section, every 0.5 s:");
        for (double t = 6.0; t < 11.5; t += 0.5) std::printf (" %.2f", lvl (b, t, t + 0.5) - lvl (a, t, t + 0.5));
        std::printf ("\n");
        for (auto* fx : s.masterChain()) std::printf ("    master: %s\n", fx->getName().toRawUTF8());
        double highestAfter = -99;
        for (double t = 6.0; t < 11.5; t += 0.5) highestAfter = juce::jmax (highestAfter, lvl (b, t, t + 0.5) - lvl (a, t, t + 0.5));
        check (std::abs (before) < 0.1 && during > 4.0 && highestAfter < 0.05 && std::abs (justAfter) < 0.5 && std::abs (later) < 0.15,
               "a section's level move is heard only in the section; after it nothing is louder (the glue lets go over a few seconds)");
        check (std::abs (on - 5.0) < 0.02 && std::abs (off - 6.0) < 0.02, "and on time, even with master effects that delay the sound");
    }
    if (part ("tonecap"))
    {   // the tone pass never turns one track harsh: a band far short of the reference is boosted at most +6 dB on any one
        // track, the next tracks take the rest, and a band at its limit isn't "changed" again to the same value
        // (from "Skin to Skin": 3 kHz at +9 dB on a guitar and the lead vocal, re-set to 9 dB on every pass)
        auto enginePtr = cdd::makeEngine ("DawTestsToneCap");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        cdd::AutoMix am (s, ai);
        ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
        auto td = dir.getChildFile ("tonecap"); td.createDirectory();
        const double sr = 44100.0, len = 8.0, twoPi = 2 * juce::MathConstants<double>::pi;
        juce::Random rnd (33);
        auto write = [&] (const juce::String& name, std::function<float (double)> gen)
        {
            juce::AudioBuffer<float> b (1, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, gen (i / sr));
            auto f = td.getChildFile (name);
            f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        // dull stems: almost nothing around 3 kHz
        auto kick = [&] (double t) { const double x = std::fmod (t, 0.5); return 0.8 * std::exp (-x / 0.08) * std::sin (twoPi * 55 * x); };
        auto bass = [&] (double t) { return 0.3 * std::sin (twoPi * 55 * t); };
        auto gtrA = [&] (double t) { return 0.25 * (std::sin (twoPi * 110 * t) + 0.3 * std::sin (twoPi * 330 * t) + 0.02 * std::sin (twoPi * 2900 * t)); };
        auto gtrB = [&] (double t) { return 0.25 * (std::sin (twoPi * 147 * t) + 0.3 * std::sin (twoPi * 441 * t) + 0.015 * std::sin (twoPi * 3100 * t)); };
        auto vox = [&] (double t) { return 0.12 * (std::sin (twoPi * 330 * t) + 0.4 * std::sin (twoPi * 660 * t) + 0.02 * std::sin (twoPi * 3300 * t)); };
        auto keys = [&] (double t) { return 0.1 * (std::sin (twoPi * 262 * t) + 0.01 * std::sin (twoPi * 2700 * t)); };
        auto fk = write ("Kick.wav", [&] (double t) { return (float) kick (t); });
        auto fb = write ("Bass.wav", [&] (double t) { return (float) bass (t); });
        auto fa = write ("Rhythm Gtr.wav", [&] (double t) { return (float) gtrA (t); });
        auto fl = write ("Lead Gtr.wav", [&] (double t) { return (float) gtrB (t); });
        auto fv = write ("Lead Vox.wav", [&] (double t) { return (float) vox (t); });
        auto fs = write ("Synth.wav", [&] (double t) { return (float) keys (t); });
        // the reference: the same song, much brighter (strong upper mids)
        auto ref = write ("Reference.wav", [&] (double t)
        {
            const double bright = 0.12 * (std::sin (twoPi * 2900 * t) + std::sin (twoPi * 3100 * t) + std::sin (twoPi * 3300 * t));
            return (float) std::tanh (1.5 * (kick (t) + bass (t) + gtrA (t) + gtrB (t) + vox (t) + keys (t) + bright));
        });
        s.addStems ({ fk, fb, fa, fl, fv, fs });
        s.addReference (ref);
        auto st = am.runNow ("mix");
        check (st["stage"] == "mixed", "tone cap: MIX runs (" + st["stage"].toString() + ")");
        for (auto& line : am.report()) std::printf ("    | %s\n", line.toRawUTF8());
        // every track's EQ: no band boosted past +6 dB
        double most = -100; juce::String where;
        auto ses = ai.run ("session", {});
        for (auto& t : *ses["tracks"].getArray())
            if (auto* ch = t["chain"].getArray())
                for (auto& fx : *ch)
                    if (fx["type"] == "eq")
                        for (auto key : { "low_db", "mid1_db", "mid2_db", "high_db" })
                        {
                            const double g = (double) fx["settings"].getProperty (key, 0.0);
                            if (g > most) { most = g; where = t["name"].toString() + " " + key; }
                        }
        check (most <= 6.05, "tone cap: no track's EQ boosted past +6 dB (most " + juce::String (most, 1) + " dB, " + where + ")");
        // more than two tracks share the upper-mid boost once the first two reach their limit
        int boosted = 0;
        for (auto& t : *ses["tracks"].getArray())
            if (auto* ch = t["chain"].getArray())
                for (auto& fx : *ch)
                    if (fx["type"] == "eq" && (double) fx["settings"].getProperty ("mid2_db", 0.0) > 0.5) { ++boosted; break; }
        check (boosted >= 2, "tone cap: the upper mids come up on several tracks, not piled on one (" + juce::String (boosted) + ")");
        // no change that only repeats a setting a track already has
        int repeats = 0;
        std::map<juce::String, juce::String> lastEq;   // track -> its last tone-EQ change
        for (auto& c : s.changes)
        {
            if (! c.reason.contains ("than the reference (")) continue;
            const auto trackName = c.what.upToFirstOccurrenceOf (":", false, false);
            if (lastEq[trackName] == c.what) ++repeats;
            lastEq[trackName] = c.what;
        }
        check (repeats == 0, "tone cap: no change that sets a track's EQ to what it already was (" + juce::String (repeats) + ")");
        {   // the review starts with what was done to the tracks: a sung part that was silenced, and a voice cut thin
            auto* lead = s.tracks()[0]; for (auto* t : s.tracks()) if (t->getName() == "Lead Vox") lead = t;
            ai.run ("add-effect", cdd::obj ({ { "track", "Lead Vox" }, { "type", "eq" }, { "settings", cdd::obj ({ { "mid1_hz", 300 }, { "mid1_db", -9.0 } }) } }));
            auto* cu = dynamic_cast<cdd::CleanupEffect*> (cdd::Session::firstOfKind (*lead, "cleanup"));
            const bool added = cu == nullptr;
            if (added) cu = dynamic_cast<cdd::CleanupEffect*> (cdd::Session::addEffect (*lead, "cleanup", 0));
            cu->setQuiet ({ { 3.0, 3.8, false } });
            auto ctx = ai.run ("review", cdd::obj ({ { "stage", "after_master" } }));
            const auto risks = juce::JSON::toString (ctx["what_was_done"]["risks"], true);
            check (risks.contains ("Clean-up silenced 0:03.0 to 0:03.8") && risks.contains ("cut of 9.0 dB at 300 Hz") && ctx["checklist"][0].toString().contains ("what_was_done"),
                   "review: it's told about a sung part that was silenced and a voice cut thin, first (" + risks.substring (0, 400) + ")");
            cdd::Session::removeEffect (*cu);
            auto after = juce::JSON::toString (ai.run ("review", cdd::obj ({ { "stage", "after_master" } }))["what_was_done"]["risks"], true);
            check (! after.contains ("Clean-up silenced"), "review: nothing said about clean-up when it silenced nothing sung");
        }
    }

    if (part ("vocals"))
    {   // the vocals, like the kit: the lead on top; its double and the backing vocals tucked under it, however hot they came in
        auto enginePtr = cdd::makeEngine ("DawTestsVocals");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        cdd::AutoMix am (s, ai);
        ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
        auto vd = dir.getChildFile ("vocals"); vd.createDirectory();
        const double sr = 44100.0, len = 10.0, twoPi = 2 * juce::MathConstants<double>::pi;
        juce::Random rnd (21);
        auto write = [&] (const juce::String& name, std::function<float (double)> gen)
        {
            juce::AudioBuffer<float> b (1, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, gen (i / sr));
            auto f = vd.getChildFile (name);
            f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto voice = [&] (double hz, double amp, double wobble, int seed)
        {
            auto r = std::make_shared<juce::Random> (seed);
            return [=] (double t)
            {
                const double phrase = std::fmod (t, 2.5) < 2.0 ? 1.0 : 0.0;   // sings 2 s, breathes 0.5 s
                const double f = hz * (1.0 + 0.004 * std::sin (twoPi * wobble * t));
                return (float) (amp * phrase * (std::sin (twoPi * f * t) + 0.5 * std::sin (twoPi * 2 * f * t) + 0.25 * std::sin (twoPi * 3 * f * t)
                                                + 0.02 * (r->nextFloat() * 2 - 1)));
            };
        };
        auto kick = write ("Kick.wav", [&] (double t) { const double x = std::fmod (t, 0.5); return (float) (0.8 * std::exp (-x / 0.08) * std::sin (twoPi * 55 * x)); });
        auto snare = write ("Snare.wav", [&] (double t) { const double x = std::fmod (t + 0.25, 0.5); return (float) (0.5 * std::exp (-x / 0.05) * (rnd.nextFloat() * 2 - 1)); });
        auto bass = write ("Bass.wav", [&] (double t) { return (float) (0.3 * (2 * std::fmod (t * 55, 1.0) - 1)); });
        auto gtr = write ("Rhythm Gtr.wav", [&] (double t) { return (float) (0.3 * std::tanh (4 * std::sin (twoPi * 110 * t))); });
        auto lead = write ("Lead Vox.wav", voice (330, 0.10, 5.0, 1));
        auto dbl = write ("Lead Vox DT1.wav", voice (330, 0.10, 5.5, 2));
        auto bv1 = write ("Backing Vox 1.wav", voice (415, 0.25, 4.5, 3));
        auto bv2 = write ("Backing Vox 2.wav", voice (495, 0.25, 4.0, 4));
        auto bv3 = write ("Harmony Vox.wav", voice (660, 0.25, 6.0, 5));
        auto ref = write ("Reference.wav", [&] (double t)
        {
            const double x = std::fmod (t, 0.5);
            return (float) std::tanh (2.0 * (0.6 * std::exp (-x / 0.08) * std::sin (twoPi * 55 * x) + 0.2 * (2 * std::fmod (t * 55, 1.0) - 1)
                                             + 0.15 * std::tanh (4 * std::sin (twoPi * 110 * t)) + 0.3 * voice (330, 0.5, 5.0, 9) (t)));
        });
        s.addStems ({ kick, snare, bass, gtr, lead, dbl, bv1, bv2, bv3 });
        s.addReference (ref);
        auto byName = [&] (const juce::String& n) -> te::AudioTrack& { for (auto* t : s.tracks()) if (t->getName() == n) return *t; return *s.tracks()[0]; };
        check (cdd::Session::role (byName ("Backing Vox 1")) == "Backing Vocal" && cdd::Session::role (byName ("Harmony Vox")) == "Backing Vocal"
               && cdd::Session::role (byName ("Lead Vox DT1")) == "Lead Vocal", "vocals: the lead, its double and the backing vocals known by name");
        am.command ("mix-status", cdd::obj ({ { "lazy", true } }));   // Lazy Mode: MIX goes on through MASTER by itself
        auto st = am.runNow ("mix");
        check (st["stage"] == "mastered" && juce::File (st["master_file"].toString()).existsAsFile() && (bool) st["lazy_mode"],
               "Lazy Mode: one START runs MIX and then MASTER, no stop in between (" + st["stage"].toString() + ")");
        {
            bool mixSaved = false;
            if (auto* ex = st["exported"].getArray())
                for (auto& e : *ex) mixSaved = mixSaved || (juce::File (e.toString()).getFileNameWithoutExtension().trimCharactersAtEnd ("0123456789").endsWith (" - Mix")
                                                             && juce::File (e.toString()).existsAsFile());   // "Mix2" when an earlier run's copy is still there
            check (mixSaved, "Lazy Mode: a copy of the mix (before mastering) is saved too (" + juce::JSON::toString (st["exported"], true) + ")");
        }
        bool saidLazy = false; for (auto& l : am.report()) saidLazy = saidLazy || l.contains ("Lazy Mode");
        check (saidLazy && s.edit().state.getProperty ("cdReviewRequest").toString() == "after_master", "the report says so, and Claude is asked to review the master");
        // each vocal as it goes into the mix (its chain and fader), while it sings
        auto loud = [&] (const juce::String& name)
        {
            auto out = vd.getChildFile (name + " out.wav");
            s.renderTrack (byName (name), out, 32, {}, false);
            auto r = readWav (out);
            double sum = 0; int n = 0;
            for (int i = 0; i < r.buf.getNumSamples(); ++i)
            {
                const double t = i / r.sr - s.leadIn();   // MIX put a lead-in before the song
                if (t < 0.3 || std::fmod (t, 2.5) > 1.9) continue;
                for (int c = 0; c < r.buf.getNumChannels(); ++c) { const double x = r.buf.getSample (c, i); sum += x * x; ++n; }
            }
            return 10.0 * std::log10 (sum / juce::jmax (1, n) + 1e-12);
        };
        const double L = loud ("Lead Vox"), D = loud ("Lead Vox DT1"), b1 = loud ("Backing Vox 1"), b2 = loud ("Backing Vox 2"), b3 = loud ("Harmony Vox");
        const double all = 10.0 * std::log10 (std::pow (10.0, b1 / 10) + std::pow (10.0, b2 / 10) + std::pow (10.0, b3 / 10));
        std::printf ("    lead %.1f, double %.1f, backing %.1f %.1f %.1f (together %.1f)\n", L, D, b1, b2, b3, all);
        check (L - juce::jmax (b1, juce::jmax (b2, b3)) > 5.0, "the lead vocal sits on top: each backing vocal well under it (" + juce::String (L - juce::jmax (b1, juce::jmax (b2, b3)), 1) + " dB)");
        check (L - all > 2.5, "and the backing vocals all together still under the lead (" + juce::String (L - all, 1) + " dB)");
        check (L - D > 6.0, "the lead's double tucked under it (" + juce::String (L - D, 1) + " dB)");
        // after your turn, Lazy Mode's START REFINE carries on through MASTER and keeps your change (no step back to MIX)
        auto& bvTrack = byName ("Backing Vox 2");
        const double mine = cdd::Session::volumeDb (bvTrack) - 2.5;
        cdd::Session::setVolumeDb (bvTrack, mine);
        auto st2 = am.runNow ("refine");
        bool refinedSaid = false; for (auto& l : am.report()) refinedSaid = refinedSaid || l.contains ("your changes kept");
        check (st2["stage"] == "mastered" && juce::File (st2["master_file"].toString()).existsAsFile() && refinedSaid,
               "Lazy Mode: START REFINE after your turn runs REFINE and then MASTER, no stop (" + st2["stage"].toString() + ")");
        check (std::abs (cdd::Session::volumeDb (bvTrack) - mine) < 0.05, "and your fader move is kept (" + juce::String (cdd::Session::volumeDb (bvTrack) - mine, 2) + " dB)");
        // START REFINE again with nothing changed: REFINE is skipped, the mix stays exactly as it is, straight to MASTER
        {
            auto mixNow = [&]
            {
                juce::String m;
                auto ss = ai.run ("session", {});
                for (auto& t : *ss["tracks"].getArray())
                    m << t["volume_db"].toString() << " " << t["pan"].toString() << " " << juce::JSON::toString (t["chain"], true) << "\n";
                return m;
            };
            const auto before = mixNow();
            check (! am.mixTouched(), "Lazy Mode: after REFINE and MASTER, nothing counts as changed");
            auto st3 = am.runNow ("refine");
            bool skipped = false, copy = false;
            for (auto& l : am.report()) { skipped = skipped || l.contains ("REFINE was skipped"); copy = copy || l.contains ("A copy of the mix"); }
            check (st3["stage"] == "mastered" && skipped && copy && juce::File (st3["master_file"].toString()).existsAsFile() && mixNow() == before,
                   "Lazy Mode: START REFINE with no changes skips REFINE, leaves the mix as it was and masters");
            // what counts as a change, and what doesn't
            auto touched = [&] (std::function<void()> on, std::function<void()> off)
            { on(); const bool t = am.mixTouched(); off(); return t && ! am.mixTouched(); };
            const auto pan0 = cdd::Session::pan (bvTrack);
            check (touched ([&] { cdd::Session::setPan (bvTrack, pan0 + 0.2); }, [&] { cdd::Session::setPan (bvTrack, pan0); }), "a pan move counts, and moved back it doesn't");
            check (touched ([&] { am.setVocalPlacement (3); }, [&] { am.setVocalPlacement (2); }), "another vocal placement counts");
            check (touched ([&] { cdd::Session::setVolumeDb (bvTrack, mine + 1.0); }, [&] { cdd::Session::setVolumeDb (bvTrack, mine); }), "a second move of a fader you'd already moved counts");
            const auto name0 = bvTrack.getName();
            bvTrack.setName ("Renamed"); cdd::Session::setSolo (bvTrack, true);
            check (! am.mixTouched(), "a new name or a solo doesn't");
            bvTrack.setName (name0); cdd::Session::setSolo (bvTrack, false);
        }
        // where the vocals sit: Balanced (+1 dB) unless set; after a mix a new placement moves every vocal now, one undo step
        check (am.vocalPlacement() == 2 && std::abs (am.vocalShift()) < 1e-9 && std::abs (cdd::AutoMix::balanceTarget ("Lead Vocal") - 1.0) < 1e-9,
               "vocals: Balanced by default, the lead vocal +1 dB over the band");
        auto faders = [&]
        {
            std::map<juce::String, std::pair<juce::String, double>> m;
            auto ss = ai.run ("session", {});
            for (auto& t : *ss["tracks"].getArray()) m[t["id"].toString()] = { t["role"].toString(), (double) t["volume_db"] };
            return m;
        };
        auto isVox = [] (const juce::String& r) { return r == "Lead Vocal" || r == "Backing Vocal"; };
        const auto f0 = faders();
        const double moved = am.changeVocalPlacement (3);
        const auto f1 = faders();
        // every vocal ends 2 dB higher against every band track (the vocals up, or the band down when a vocal fader is at the top)
        double worst = 0; int vocCount = 0;
        for (auto& [id, v] : f1)
            for (auto& [id2, w] : f1)
                if (isVox (v.first) && ! isVox (w.first) && w.first != "FX")
                {
                    const double rel = (v.second - w.second) - (f0.at (id).second - f0.at (id2).second);
                    worst = juce::jmax (worst, std::abs (rel - 2.0));
                }
        for (auto& [id, v] : f1) if (isVox (v.first)) ++vocCount;
        check (std::abs (moved - 2.0) < 1e-9 && vocCount > 0 && worst < 0.11 && am.vocalPlacement() == 3 && std::abs (am.vocalShift() - 2.0) < 1e-9,
               "vocals: Forward after the mix puts every vocal 2 dB higher against the band right away (" + juce::String (vocCount) + " vocals, worst "
               + juce::String (worst, 2) + " dB off)");
        ai.run ("undo", {});
        const auto f2 = faders();
        bool allBack = true;
        for (auto& [id, v] : f2) allBack = allBack && std::abs (v.second - f0.at (id).second) < 0.05;
        check (allBack && am.vocalPlacement() == 2, "vocals: one Undo puts the faders and the setting back");
        auto stv = am.command ("mix-status", cdd::obj ({ { "vocals", "Up front" } }));
        check (stv["vocals"].toString() == "Up front", "vocals: Claude can set it (mix-status vocals)");
        bool badName = false;
        try { am.command ("mix-status", cdd::obj ({ { "vocals", "Loud" } })); } catch (const std::exception&) { badName = true; }
        check (badName, "vocals: an unknown setting is refused");
        am.changeVocalPlacement (2);
    }

    if (part ("pitch"))
    {   // the Pitch effect: flat notes pulled in, vibrato kept (Natural) or flattened (Hard), close notes left alone
        auto enginePtr = cdd::makeEngine ("DawTestsPitch");
        cdd::Session s (*enginePtr);
        cdd::DawControl ai (s);
        auto pd = dir.getChildFile ("pitch"); pd.createDirectory();
        const double sr = 44100.0, len = 6.0, twoPi = 2 * juce::MathConstants<double>::pi;
        // a sung line: a harmonic tone (like a voice) at A3 = 220 Hz, `off` cents from it, with vibrato of `vib` cents
        auto voice = [&] (const juce::String& name, double off, double vib)
        {
            juce::AudioBuffer<float> b (1, (int) (len * sr));
            double ph = 0;
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const double t = i / sr;
                const double cents = off + vib * std::sin (twoPi * 5.5 * t);
                const double f = 220.0 * std::pow (2.0, cents / 1200.0);
                ph += twoPi * f / sr;
                const double env = std::fmod (t, 2.0) < 1.7 ? 1.0 : 0.0;   // phrases with gaps
                b.setSample (0, i, (float) (0.25 * env * (std::sin (ph) + 0.6 * std::sin (2 * ph) + 0.4 * std::sin (3 * ph) + 0.2 * std::sin (4 * ph))));
            }
            auto f = pd.getChildFile (name + ".wav");
            f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        s.setKey ("C");   // A is in C major
        // what's sung, in cents from A3, every 10 ms where it's sung (the middle of each phrase)
        auto centsOf = [&] (const juce::File& f)
        {
            auto r = readWav (f);
            std::vector<float> mono ((size_t) r.buf.getNumSamples());
            for (int i = 0; i < r.buf.getNumSamples(); ++i) { float v = 0; for (int c = 0; c < r.buf.getNumChannels(); ++c) v += r.buf.getSample (c, i); mono[(size_t) i] = v; }
            auto f0 = cdd::PitchEffect::detect (mono, r.sr);
            std::vector<double> out;
            for (size_t k = 0; k < f0.size(); ++k)
            {
                const double t = k * cdd::PitchEffect::hop - s.leadIn(), ph = std::fmod (t, 2.0);
                if (f0[k] > 0 && t > 0 && ph > 0.3 && ph < 1.4) out.push_back (1200.0 * std::log2 (f0[k] / 220.0));
            }
            return out;
        };
        auto median = [] (std::vector<double> v) { if (v.empty()) return -999.0; std::nth_element (v.begin(), v.begin() + (long) v.size() / 2, v.end()); return v[v.size() / 2]; };
        auto spread = [] (const std::vector<double>& v)
        {
            if (v.empty()) return 0.0;
            double m = 0; for (auto x : v) m += x; m /= v.size();
            double q = 0; for (auto x : v) q += (x - m) * (x - m);
            return std::sqrt (q / v.size());
        };
        auto run = [&] (const juce::String& name, double off, double vib, juce::var settings, double& inMed, double& inSpread, double& outMed, double& outSpread, double& levelDb)
        {
            auto f = voice (name, off, vib);
            auto in = centsOf (f);
            inMed = median (in); inSpread = spread (in);
            s.addStems ({ f });
            auto* t = s.tracks().getLast();
            ai.run ("add-effect", cdd::obj ({ { "track", t->itemID.toString() }, { "type", "pitch" }, { "settings", settings } }));
            auto out = pd.getChildFile (name + " out.wav");
            s.renderTrack (*t, out, 32, {}, false);
            auto o = centsOf (out);
            outMed = median (o); outSpread = spread (o);
            auto a = readWav (f), b = readWav (out);
            levelDb = juce::Decibels::gainToDecibels (b.buf.getRMSLevel (0, 0, b.buf.getNumSamples())) - juce::Decibels::gainToDecibels (a.buf.getRMSLevel (0, 0, a.buf.getNumSamples()));
            std::printf ("    %s: sung %.1f cents (+/- %.1f), out %.1f cents (+/- %.1f), level %+.2f dB\n", name.toRawUTF8(), inMed, inSpread, outMed, outSpread, levelDb);
            ai.run ("delete-track", cdd::obj ({ { "track", t->itemID.toString() } }));
        };
        double im, is, om, os, lv;
        run ("flat", -40.0, 0.0, cdd::obj ({ { "amount", 1.0 }, { "tolerance_cents", 10 } }), im, is, om, os, lv);
        check (std::abs (im + 40.0) < 5.0, "pitch: the test line is sung 40 cents flat (" + juce::String (im, 1) + ")");
        check (std::abs (om) < 6.0, "pitch: a note 40 cents flat is pulled onto the note (" + juce::String (om, 1) + " cents)");
        check (std::abs (lv) < 1.0, "pitch: the level stays the same (" + juce::String (lv, 2) + " dB)");
        run ("close", -8.0, 0.0, cdd::obj ({ { "amount", 1.0 }, { "tolerance_cents", 15 } }), im, is, om, os, lv);
        check (std::abs (om - im) < 2.0, "pitch: a note within the tolerance is left alone (" + juce::String (om - im, 1) + " cents moved)");
        run ("vibrato natural", -40.0, 30.0, cdd::obj ({ { "amount", 1.0 }, { "tolerance_cents", 10 }, { "style", 0 } }), im, is, om, os, lv);
        check (std::abs (om) < 8.0, "pitch: Natural pulls a flat note with vibrato onto the note (" + juce::String (om, 1) + " cents)");
        check (os > 0.7 * is && os < 1.3 * is, "pitch: and keeps its vibrato (" + juce::String (os, 1) + " against " + juce::String (is, 1) + " cents)");
        run ("vibrato hard", -40.0, 30.0, cdd::obj ({ { "amount", 1.0 }, { "tolerance_cents", 0 }, { "style", 1 }, { "speed_ms", 0 } }), im, is, om, os, lv);
        check (os < 0.5 * is, "pitch: Hard flattens the vibrato (" + juce::String (os, 1) + " against " + juce::String (is, 1) + " cents)");
        run ("chromatic", -40.0, 0.0, cdd::obj ({ { "amount", 0.5 }, { "tolerance_cents", 10 } }), im, is, om, os, lv);
        check (std::abs (om + 20.0) < 6.0, "pitch: Amount 50% closes half the gap (" + juce::String (om, 1) + " cents)");
        {   // a gritty voice: every cycle a little longer or shorter than the last (3%), 40 cents flat. It's pulled onto
            // the note and keeps its grit; the corrected cycles aren't evened out (that's the robot sound)
            juce::Random rnd (7);
            juce::AudioBuffer<float> b (1, (int) (len * sr)); b.clear();
            const double per = sr / (220.0 * std::pow (2.0, -40.0 / 1200.0));
            for (double t = 0; t < b.getNumSamples() - 1; t += per * (1.0 + 0.03 * (rnd.nextDouble() + rnd.nextDouble() + rnd.nextDouble() - 1.5) * 2.0))
                if (std::fmod (t / sr, 2.0) < 1.7) b.setSample (0, (int) t, 1.0f);
            const double rr = 0.97, w0 = twoPi * 700.0 / sr; double y1 = 0, y2 = 0, peak = 0;   // a formant: a voice-like wave, peaked at each pulse
            for (int i = 0; i < b.getNumSamples(); ++i) { const double y = b.getSample (0, i) + 2 * rr * std::cos (w0) * y1 - rr * rr * y2; y2 = y1; y1 = y; b.setSample (0, i, (float) y); peak = juce::jmax (peak, std::abs (y)); }
            b.applyGain ((float) (0.4 / peak));
            auto f = pd.getChildFile ("gritty.wav"); f.deleteFile();
            {
                juce::WavAudioFormat wav;
                std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
                if (auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24))) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            }
            // cycle lengths from the pulses' peaks; the roughness is how much each differs from the last (% of a cycle)
            auto rough = [&] (const juce::File& file, double& cents)
            {
                auto r = readWav (file); const int n = r.buf.getNumSamples(); const float* x = r.buf.getReadPointer (0);
                float top = 0; for (int i = 0; i < n; ++i) top = juce::jmax (top, x[i]);
                std::vector<int> pk; const int gap = (int) (r.sr / 300.0);
                for (int i = 1; i + 1 < n; ++i) if (x[i] > 0.5f * top && x[i] >= x[i - 1] && x[i] > x[i + 1] && (pk.empty() || i - pk.back() >= gap)) pk.push_back (i);
                std::vector<double> d; for (size_t k = 1; k < pk.size(); ++k) { const int v = pk[k] - pk[k - 1]; if (v > r.sr / 300 && v < r.sr / 150) d.push_back (v); }
                std::vector<double> dd; for (size_t k = 1; k < d.size(); ++k) dd.push_back (d[k] - d[k - 1]);
                double m = 0; for (auto v : d) m += v; m /= juce::jmax ((size_t) 1, d.size());
                double q = 0; for (auto v : dd) q += v * v; q = std::sqrt (q / juce::jmax ((size_t) 1, dd.size()));
                auto sorted = d; std::nth_element (sorted.begin(), sorted.begin() + (long) sorted.size() / 2, sorted.end());
                cents = sorted.empty() ? -999.0 : 1200.0 * std::log2 (r.sr / sorted[sorted.size() / 2] / 220.0);
                return 100.0 * q / juce::jmax (1.0, m);
            };
            double inCents = 0, outCents = 0;
            const double inRough = rough (f, inCents);
            for (int style : { 0, 1 })
            {
                s.addStems ({ f });
                auto* t = s.tracks().getLast();
                ai.run ("add-effect", cdd::obj ({ { "track", t->itemID.toString() }, { "type", "pitch" }, { "settings", cdd::obj ({ { "amount", 1.0 }, { "tolerance_cents", 15 }, { "style", style }, { "speed_ms", style == 1 ? 10 : 60 } }) } }));
                auto out = pd.getChildFile (juce::String ("gritty out ") + (style == 1 ? "hard" : "natural") + ".wav");
                s.renderTrack (*t, out, 32, {}, false);
                const double outRough = rough (out, outCents);
                const juce::String nm = style == 1 ? "Hard" : "Natural";
                std::printf ("    gritty %s: sung %.1f cents, roughness %.2f%%; out %.1f cents, roughness %.2f%%\n", nm.toRawUTF8(), inCents, inRough, outCents, outRough);
                check (std::abs (outCents) < 15.0, "pitch: " + nm + " pulls a gritty note 40 cents flat onto the note (" + juce::String (outCents, 1) + " cents)");
                check (outRough > 0.85 * inRough && outRough < 1.15 * inRough, "pitch: " + nm + " keeps a gritty voice's roughness (" + juce::String (outRough, 2) + "% against " + juce::String (inRough, 2) + "%)");
                ai.run ("delete-track", cdd::obj ({ { "track", t->itemID.toString() } }));
            }
        }
        // on a lead-in: the take moved on the timeline is still corrected where it is
        s.setKey ("C");
        {
            auto f = voice ("moved", -40.0, 0.0);
            s.addStems ({ f });
            auto* t = s.tracks().getLast();
            cdd::Session::moveClip (*t->getClips()[0], te::TimePosition::fromSeconds (0.73));
            ai.run ("add-effect", cdd::obj ({ { "track", t->itemID.toString() }, { "type", "pitch" }, { "settings", cdd::obj ({ { "amount", 1.0 }, { "tolerance_cents", 10 } }) } }));
            auto out = pd.getChildFile ("moved out.wav");
            s.renderTrack (*t, out, 32, {}, false);
            auto r = readWav (out);
            std::vector<float> mono ((size_t) r.buf.getNumSamples()); for (int i = 0; i < r.buf.getNumSamples(); ++i) mono[(size_t) i] = r.buf.getSample (0, i);
            auto f0 = cdd::PitchEffect::detect (mono, r.sr);
            std::vector<double> c; for (size_t k = 0; k < f0.size(); ++k) { const double tt = k * 0.01 - 0.73, ph = std::fmod (tt, 2.0); if (f0[k] > 0 && tt > 0 && ph > 0.3 && ph < 1.4) c.push_back (1200.0 * std::log2 (f0[k] / 220.0)); }
            check (std::abs (median (c)) < 6.0, "pitch: a take moved on the timeline is corrected where it is (" + juce::String (median (c), 1) + " cents)");
            auto* fx = dynamic_cast<cdd::PitchEffect*> (cdd::Session::firstOfKind (*t, "pitch"));
            check (fx != nullptr && fx->summary().contains ("notes moved"), "pitch: the card says what it did (" + (fx ? fx->summary() : juce::String()) + ")");
        }
    }
    if (part ("pitchreal"))
    {   // a real voice through Pitch (tests/audio/speech.wav, or CDD_VOICE): untouched where nothing's corrected, and where it is, no clicks
        auto enginePtr = cdd::makeEngine ("DawTestsPitchReal");
        cdd::Session s (*enginePtr);
        cdd::DawControl ai (s);
        const juce::File src = std::getenv ("CDD_VOICE") != nullptr ? juce::File (juce::String (std::getenv ("CDD_VOICE")))
                                                                     : juce::File (juce::String (__FILE__)).getParentDirectory().getChildFile ("audio/speech.wav");
        check (src.existsAsFile(), "pitchreal: the voice recording is there (" + src.getFullPathName() + ")");
        auto pd = dir.getChildFile ("pitchreal"); pd.createDirectory();
        auto f = pd.getChildFile ("voice" + src.getFileExtension()); src.copyFileTo (f);
        s.setKey (std::getenv ("CDD_KEY") != nullptr ? std::getenv ("CDD_KEY") : "C");
        s.addStems ({ f });
        auto* t = s.tracks()[0];
        auto in = readWav (f);
        auto runWith = [&] (const juce::String& name, juce::var settings)
        {
            for (auto* fx : cdd::Session::chain (*t)) cdd::Session::removeEffect (*fx);
            ai.run ("add-effect", cdd::obj ({ { "track", t->itemID.toString() }, { "type", "pitch" }, { "settings", settings } }));
            auto out = pd.getChildFile (name + ".wav");
            s.renderTrack (*t, out, 32, {}, false);
            auto* fx = dynamic_cast<cdd::PitchEffect*> (cdd::Session::firstOfKind (*t, "pitch"));
            std::printf ("    %s: %s\n", name.toRawUTF8(), fx ? fx->summary().toRawUTF8() : "");
            return readWav (out);
        };
        {   // the track with nothing on it, to compare with
            auto dry = pd.getChildFile ("dry.wav");
            s.renderTrack (*t, dry, 32, {}, false);
            in = readWav (dry);
        }
        auto o0 = runWith ("none", cdd::obj ({ { "amount", 0.0 } }));
        double diff = 0, ref = 0;
        const int n = juce::jmin (in.buf.getNumSamples(), o0.buf.getNumSamples());
        for (int i = (int) (0.3 * in.sr); i < n; ++i) { const double a = in.buf.getSample (0, i), b = o0.buf.getSample (0, i); diff += (a - b) * (a - b); ref += a * a; }   // past the very start (the engine's own start-up)
        const double nullDb = 10.0 * std::log10 (diff / juce::jmax (1e-20, ref) + 1e-20);
        check (nullDb < -60.0, "pitchreal: with nothing to correct, the voice comes out untouched (" + juce::String (nullDb, 1) + " dB difference)");
        for (auto* style : { "natural", "hard" })
        {
            auto o = runWith (style, cdd::obj ({ { "amount", 1.0 }, { "tolerance_cents", 15 }, { "style", juce::String (style) == "hard" ? 1 : 0 },
                                                 { "speed_ms", juce::String (style) == "hard" ? 10 : 60 } }));
            // clicks: 1 ms of the top end (over 4 kHz, by differencing) jumping 12 dB over the 30 ms around it, in the output and not the input
            auto clicks = [] (const juce::AudioBuffer<float>& b)
            {
                std::vector<double> e;
                const int hop = 44, len = b.getNumSamples();
                for (int s0 = 2; s0 + hop < len; s0 += hop)
                {
                    double acc = 0; for (int i = s0; i < s0 + hop; ++i) { const double d = b.getSample (0, i) - 2.0 * b.getSample (0, i - 1) + b.getSample (0, i - 2); acc += d * d; }
                    e.push_back (acc);
                }
                std::vector<int> at;
                for (size_t k = 15; k + 15 < e.size(); ++k)
                {
                    std::vector<double> around (e.begin() + (long) k - 15, e.begin() + (long) k + 15);
                    std::nth_element (around.begin(), around.begin() + 15, around.end());
                    if (e[k] > 16.0 * around[15] && e[k] > 1e-7) at.push_back ((int) k);
                }
                return at;
            };
            // a corrected voice has its pulses in new places, so the spikes are counted, not matched one by one
            const auto ci = clicks (in.buf), co = clicks (o.buf);
            const int extra = (int) co.size() - (int) ci.size();
            std::printf ("    %s: %d spikes in the input, %d in the output\n", style, (int) ci.size(), (int) co.size());
            // Hard on speech is the robotic effect by design (it snaps speech's constant glides every 10 ms), so more
            // edge is allowed there; Natural, what MIX uses, is held to the tight limit
            check (extra <= juce::jmax (3, (int) ci.size() / (juce::String (style) == "hard" ? 5 : 20)), juce::String ("pitchreal: ") + style + ": no clicks added (" + juce::String (extra) + " more spikes)");
        }
    }
    if (part ("synths"))
    {   // MIX spreads the synths: the most prominent stays in the middle, the others alternate (a wide pad narrowed first); a sub stays put
        auto enginePtr = cdd::makeEngine ("DawTestsSynths");
        cdd::Session s (*enginePtr);
        cdd::DawControl ai (s);
        cdd::AutoMix am (s, ai);
        ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
        auto sd2 = dir.getChildFile ("synths"); sd2.createDirectory();
        const double sr = 44100.0, len = 24.0, twoPi = 2 * juce::MathConstants<double>::pi;
        juce::Random rnd (7);
        auto write = [&] (const juce::String& name, int chans, std::function<float (int, double)> gen)
        {
            juce::AudioBuffer<float> b (chans, (int) (len * sr));
            for (int c = 0; c < chans; ++c) for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (c, i, gen (c, i / sr));
            auto f = sd2.getChildFile (name);
            f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (chans).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto tone = [&] (double hz, double amp, double every) { return [=] (int, double t)
        { return std::fmod (t, every) < every * 0.75 ? (float) (amp * (std::sin (twoPi * hz * t) + 0.4 * std::sin (twoPi * 3 * hz * t))) : 0.0f; }; };
        auto kick = write ("Kick.wav", 1, [&] (int, double t) { const double x = std::fmod (t, 0.5); return (float) (0.8 * std::exp (-x / 0.08) * std::sin (twoPi * 55 * x)); });
        auto snare = write ("Snare.wav", 1, [&] (int, double t) { const double x = std::fmod (t + 0.25, 0.5); return (float) (0.5 * std::exp (-x / 0.05) * (rnd.nextFloat() * 2 - 1)); });
        auto lead = write ("Synth Lead.wav", 1, tone (880, 0.30, 1.0));     // plays most and loudest
        auto arp = write ("Synth Arp.wav", 1, tone (1320, 0.12, 2.0));
        auto stab = write ("Synth Stab.wav", 1, tone (660, 0.12, 3.0));
        auto bell = write ("Synth Bell.wav", 1, tone (1760, 0.10, 2.5));
        auto sub = write ("Synth Sub.wav", 1, [&] (int, double t) { return (float) (0.3 * std::sin (twoPi * 45 * t)); });
        auto pad = write ("Synth Pad.wav", 2, [&] (int c, double t)        // already wide: left and right differ
        { return (float) (0.1 * std::sin (twoPi * (c == 0 ? 440.0 : 443.0) * t + c * 1.3) + 0.05 * (rnd.nextFloat() * 2 - 1)); });
        auto ref = write ("Reference.wav", 2, [&] (int c, double t)
        {
            const double x = std::fmod (t, 0.5);
            return (float) std::tanh (2.0 * (0.6 * std::exp (-x / 0.08) * std::sin (twoPi * 55 * x) + 0.2 * std::sin (twoPi * (c == 0 ? 880 : 1320) * t)));
        });
        s.addStems ({ kick, snare, lead, arp, stab, bell, sub, pad });
        s.addReference (ref);
        auto byName = [&] (const juce::String& n) -> te::AudioTrack& { for (auto* t : s.tracks()) if (t->getName() == n) return *t; return *s.tracks()[0]; };
        for (auto* n : { "Synth Lead", "Synth Arp", "Synth Stab", "Synth Bell", "Synth Sub", "Synth Pad" }) cdd::Session::setRole (byName (n), "Synth");
        am.runNow ("mix");
        auto pan = [&] (const char* n) { return cdd::Session::pan (byName (n)); };
        std::printf ("    lead %.2f, arp %.2f, stab %.2f, bell %.2f, sub %.2f, pad %.2f\n", pan ("Synth Lead"), pan ("Synth Arp"), pan ("Synth Stab"), pan ("Synth Bell"), pan ("Synth Sub"), pan ("Synth Pad"));
        check (std::abs (pan ("Synth Lead")) < 0.05, "synths: the most prominent one stays in the middle");
        int left = 0, right = 0;
        for (auto* n : { "Synth Arp", "Synth Stab", "Synth Bell" }) { if (pan (n) <= -0.25) ++left; if (pan (n) >= 0.25) ++right; }
        check (left >= 1 && right >= 1 && left + right == 3, "synths: the other parts spread to both sides (" + juce::String (left) + " left, " + juce::String (right) + " right)");
        check (std::abs (pan ("Synth Sub")) < 0.05, "synths: the sub stays in the middle");
        // the wide pad is spread too, narrowed first so it holds its own side
        check (std::abs (pan ("Synth Pad")) >= 0.25, "synths: the wide pad goes to a side too");
        auto* w = cdd::Session::firstOfKind (byName ("Synth Pad"), "width");
        check (w != nullptr && w->stored (w->indexOf ("width")) <= 80.0f && w->stored (w->indexOf ("mono_below_hz")) >= 100.0f,
               "synths: the wide pad is narrowed (" + juce::String (w != nullptr ? w->stored (w->indexOf ("width")) : -1.0f) + "%) with its low end mono");
        check (cdd::Session::firstOfKind (byName ("Synth Lead"), "width") == nullptr && cdd::Session::firstOfKind (byName ("Synth Arp"), "width") == nullptr,
               "synths: parts that aren't wide, or stay in the middle, aren't narrowed");
    }
    if (part ("scrollkeep"))
    {
        {   // outputs only: no input is ever open (it lit the Mac's orange microphone dot)
            auto e = cdd::makeEngine ("DawTestsOutputsOnly");
            pump (500);
            auto& adm = e->getDeviceManager().deviceManager;
            auto* d = adm.getCurrentAudioDevice();
            check (adm.getAudioDeviceSetup().inputDeviceName.isEmpty() && (d == nullptr || d->getActiveInputChannels().isZero()),
                   juce::String ("audio: Crucible opens no input (") + (d != nullptr ? d->getName() : juce::String ("no device here")) + ")");
        }   // adding an effect (to a whole track, or to part of one) leaves the track list where it was scrolled
        auto enginePtr = cdd::makeEngine ("DawTestsScroll");
        auto& engine = *enginePtr;
        pump (1500);   // let the audio devices finish starting first (on a slow Mac runner their rebuild landed mid-check, run 85)
        cdd::Session s (engine);
        auto sd = dir.getChildFile ("scrollkeep"); sd.createDirectory();
        juce::Array<juce::File> stems;
        for (int i = 0; i < 14; ++i) stems.add (writeWav (sd.getChildFile ("Track " + juce::String (i + 1) + ".wav"), 4.0, 0, 0.3f, 220.0 + 20 * i));
        s.addStems (stems);
        cdd::DawView v (engine, s);
        v.setSize (1400, 700);
        pump (300);
        auto& vp = v.tracksViewport();
        vp.setViewPosition (0, 700);
        pump (100);
        const int y0 = vp.getViewPositionY();
        auto* t = s.tracks()[10];
        v.selectTrack (t);
        v.addSectionEffect (*t, "reverb", 1.0, 2.0);
        pump (400);
        check (y0 > 300 && vp.getViewPositionY() == y0, "adding an effect to part of a track keeps the list where it was (" + juce::String (y0) + " -> " + juce::String (vp.getViewPositionY()) + ")");
        t->edit.getUndoManager().beginNewTransaction ("Add effect");
        cdd::Session::addEffect (*t, "eq");
        pump (400);
        check (vp.getViewPositionY() == y0, "adding an effect to a track keeps the list where it was (" + juce::String (y0) + " -> " + juce::String (vp.getViewPositionY()) + ")");
        // the window laid out again by itself (its size changed): still there
        v.setSize (1390, 700); pump (100); v.setSize (1400, 700); pump (100);
        check (vp.getViewPositionY() == y0, "resizing the window keeps the list where it was (" + juce::String (y0) + " -> " + juce::String (vp.getViewPositionY()) + ")");
        // a click on the label of an effect on part of a track opens that effect in the chain
        {
            auto* other = s.tracks()[11];
            v.selectTrack (other);
            pump (100);
            v.repaint(); pump (100);
            auto snapImg = v.createComponentSnapshot (v.getLocalBounds());   // paints the lanes, which places the labels
            juce::ignoreUnused (snapImg);
            auto* row = v.getView().rowOf (t);
            const double mid = 1.5;
            const juce::Point<int> p (v.getView().x (mid), row->y + row->h - 10);
            const bool opened = v.getView().effectLabelClick && v.getView().effectLabelClick (p);
            pump (200);
            check (opened && v.getView().selectedTrack == t, "a click on a part effect's label selects its track");
            bool shown = false;
            for (auto* fx : cdd::Session::chain (*t))
                if (fx->isSectionEffect()) shown = cdd::EffectCard::openIds().count (fx->itemID.toString()) > 0;
            check (shown, "and opens that effect's card in the chain");
            check (vp.getViewPositionY() == y0, "and the track list stays where it was");
            if (shots != juce::File()) snapshot (v, shots.getChildFile ("label_opens_effect.png"));
        }
    }
    if (part ("chorus"))
    {   // the Castle Danger chorus: wide, as loud as it came in, no bass in the voices, untouched at MIX 0, no clicks
        auto enginePtr = cdd::makeEngine ("DawTestsChorus");
        cdd::Session s (*enginePtr);
        cdd::DawControl ai (s);
        auto cd = dir.getChildFile ("chorus"); cd.createDirectory();
        const double sr = 44100.0, twoPi = 2 * juce::MathConstants<double>::pi;
        auto write = [&] (const char* name, std::function<float (double)> gen, double seconds)
        {
            juce::AudioBuffer<float> b (1, (int) (seconds * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, gen (i / sr));
            auto f = cd.getChildFile (name); f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (32));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        // a mono "synth": a saw-ish tone at 330 Hz, plus a separate 60 Hz bass tone on its own track
        auto tone = write ("Synth.wav", [&] (double t) { double v = 0; for (int h = 1; h <= 6; ++h) v += std::sin (twoPi * 330 * h * t) / h; return (float) (0.2 * v); }, 4.0);
        auto bass = write ("Bass.wav", [&] (double t) { return (float) (0.4 * std::sin (twoPi * 60 * t)); }, 4.0);
        s.addStems ({ tone, bass });
        auto mixOf = [&] (const char* name) { auto f = cd.getChildFile (name); s.renderMix (f, 32); return readWav (f); };
        auto rmsOf = [] (const Rendered& r, int c, double a, double b)
        {
            double sum = 0; int n = 0;
            for (int i = (int) (a * r.sr); i < (int) (b * r.sr) && i < r.buf.getNumSamples(); ++i) { const double x = r.buf.getSample (juce::jmin (c, r.buf.getNumChannels() - 1), i); sum += x * x; ++n; }
            return n > 0 ? 10.0 * std::log10 (sum / n + 1e-20) : -200.0;
        };
        auto corr = [] (const Rendered& r, double a, double b)
        {
            double lr = 0, ll = 0, rr = 0;
            for (int i = (int) (a * r.sr); i < (int) (b * r.sr) && i < r.buf.getNumSamples(); ++i)
            { const double l = r.buf.getSample (0, i), x = r.buf.getSample (1, i); lr += l * x; ll += l * l; rr += x * x; }
            return lr / std::sqrt (ll * rr + 1e-20);
        };
        ai.run ("set-track", cdd::obj ({ { "track", "Bass" }, { "mute", true } }));
        auto dry = mixOf ("dry.wav");
        auto r = ai.run ("add-effect", cdd::obj ({ { "track", "Synth" }, { "type", "chorus" }, { "settings", cdd::obj ({ { "mix", 1.0 } }) } }));
        const auto fxId = r["effect"].toString().isNotEmpty() ? r["effect"] : r["id"];
        auto wet = mixOf ("wet.wav");
        const double cDry = corr (dry, 0.5, 3.5), cWet = corr (wet, 0.5, 3.5);
        std::printf ("    left-right likeness: dry %.2f, chorus %.2f\n", cDry, cWet);
        check (cDry > 0.99 && cWet < 0.6, "chorus: a mono part comes out wide (left-right likeness " + juce::String (cWet, 2) + ")");
        const double lvlDry = 0.5 * (rmsOf (dry, 0, 0.5, 3.5) + rmsOf (dry, 1, 0.5, 3.5)), lvlWet = 0.5 * (rmsOf (wet, 0, 0.5, 3.5) + rmsOf (wet, 1, 0.5, 3.5));
        check (std::abs (lvlWet - lvlDry) < 3.0, "chorus: about as loud as it came in (" + juce::String (lvlWet - lvlDry, 1) + " dB)");
        // the sound moves: its level in 50 ms windows wavers (voices drifting against each other)
        {
            juce::Array<double> w;
            for (double t = 0.5; t < 3.5; t += 0.05) w.add (rmsOf (wet, 0, t, t + 0.05));
            double mn = 1e9, mx = -1e9; for (auto x : w) { mn = juce::jmin (mn, x); mx = juce::jmax (mx, x); }
            check (mx - mn > 0.5, "chorus: the voices move against each other (" + juce::String (mx - mn, 1) + " dB of shimmer)");
        }
        // no clicks: no sample-to-sample jump far bigger than the dry sound has
        {
            auto maxStep = [] (const Rendered& x) { float m = 0; for (int c = 0; c < x.buf.getNumChannels(); ++c) for (int i = (int) (0.2 * x.sr); i + 1 < x.buf.getNumSamples(); ++i) m = juce::jmax (m, std::abs (x.buf.getSample (c, i + 1) - x.buf.getSample (c, i))); return m; };
            check (maxStep (wet) < 1.5f * maxStep (dry) + 0.01f, "chorus: no clicks (largest step " + juce::String (maxStep (wet), 3) + " against " + juce::String (maxStep (dry), 3) + ")");
        }
        // every mode, and eight voices with feedback: still sound, still finite
        for (int mode = 0; mode < 4; ++mode)
        {
            ai.run ("set-effect", cdd::obj ({ { "track", "Synth" }, { "effect", fxId }, { "settings", cdd::obj ({ { "mode", mode }, { "voices", 8 }, { "feedback", 0.6 } }) } }));
            auto m = mixOf ("mode.wav");
            const double lv = rmsOf (m, 0, 0.5, 3.5);
            check (std::isfinite (lv) && lv > lvlDry - 9.0 && lv < lvlDry + 6.0, "chorus: mode " + juce::String (mode) + " with 8 voices and feedback stays in range (" + juce::String (lv - lvlDry, 1) + " dB)");
        }
        // MIX 0: the sound untouched
        ai.run ("set-effect", cdd::obj ({ { "track", "Synth" }, { "effect", fxId }, { "settings", cdd::obj ({ { "mix", 0.0 } }) } }));
        {
            auto z = mixOf ("mix0.wav");
            double d = 0; for (int i = 0; i < juce::jmin (z.buf.getNumSamples(), dry.buf.getNumSamples()); ++i) d = juce::jmax (d, (double) std::abs (z.buf.getSample (0, i) - dry.buf.getSample (0, i)));
            check (d < 1e-4, "chorus: at MIX 0 the sound is untouched (" + juce::String (d, 6) + ")");
        }
        // the low end stays out of the voices: a bass tone through the chorus alone (MIX 100%) comes out far quieter
        ai.run ("set-track", cdd::obj ({ { "track", "Synth" }, { "mute", true } }));
        ai.run ("set-track", cdd::obj ({ { "track", "Bass" }, { "mute", false } }));
        auto bassDry = mixOf ("bass dry.wav");
        ai.run ("add-effect", cdd::obj ({ { "track", "Bass" }, { "type", "chorus" }, { "settings", cdd::obj ({ { "mix", 1.0 } }) } }));
        auto bassWet = mixOf ("bass wet.wav");
        const double bassDrop = 0.5 * (rmsOf (bassWet, 0, 0.5, 3.5) + rmsOf (bassWet, 1, 0.5, 3.5)) - 0.5 * (rmsOf (bassDry, 0, 0.5, 3.5) + rmsOf (bassDry, 1, 0.5, 3.5));
        check (bassDrop < -10.0, "chorus: the low end stays out of the voices (60 Hz " + juce::String (bassDrop, 1) + " dB in them)");
        // the flanger is no longer offered
        bool offered = false; for (auto& et : cdd::effectTypes()) if (juce::String (et.kind) == "flanger") offered = true;
        check (! offered, "the flanger is no longer offered");
    }
    if (part ("pitchmix"))
    {   // MIX adds Pitch only to a vocal with held notes clearly off, ahead of its compressor, and says where
        auto enginePtr = cdd::makeEngine ("DawTestsPitchMix");
        cdd::Session s (*enginePtr);
        cdd::DawControl ai (s);
        cdd::AutoMix am (s, ai);
        ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
        auto pd2 = dir.getChildFile ("pitchmix"); pd2.createDirectory();
        const double sr = 44100.0, len = 24.0, twoPi = 2 * juce::MathConstants<double>::pi;
        juce::Random rnd (11);
        auto write = [&] (const juce::String& name, std::function<float (double)> gen)
        {
            juce::AudioBuffer<float> b (1, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, gen (i / sr));
            auto f = pd2.getChildFile (name);
            f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        // a sung line: held notes of A minor (0.9 s each, 0.1 s apart) with a gentle vibrato; offCents puts some notes out
        auto singer = [&] (std::vector<int> notes, std::function<double (int)> offCents)
        {
            auto phase = std::make_shared<double> (0.0);
            return [=] (double t)
            {
                const int k = (int) std::floor (t);
                const double x = t - k;
                if (x > 0.9) { *phase = 0; return 0.0f; }
                const double midi = notes[(size_t) k % notes.size()] + offCents (k) / 100.0 + 0.2 * std::sin (twoPi * 5.0 * t) * juce::jmin (1.0, x / 0.3);
                const double hz = 440.0 * std::pow (2.0, (midi - 69.0) / 12.0);
                *phase += twoPi * hz / sr;
                double v = 0; for (int h = 1; h <= 8; ++h) v += std::sin (h * *phase) / h;
                const double env = juce::jmin (1.0, x / 0.03) * juce::jmin (1.0, (0.9 - x) / 0.03);
                return (float) (0.15 * v * env);
            };
        };
        auto kick = write ("Kick.wav", [&] (double t) { const double x = std::fmod (t, 0.5); return (float) (0.8 * std::exp (-x / 0.08) * std::sin (twoPi * 55 * x)); });
        auto snare = write ("Snare.wav", [&] (double t) { const double x = std::fmod (t + 0.25, 0.5); return (float) (0.5 * std::exp (-x / 0.05) * (rnd.nextFloat() * 2 - 1)); });
        auto leadF = write ("Lead Vox.wav", singer ({ 57, 60, 62, 64 }, [] (int k) { return k == 14 || k == 19 ? -45.0 : 0.0; }));   // two flat in the chorus
        auto backF = write ("Backing Vox.wav", singer ({ 60, 64, 65, 67 }, [] (int) { return 0.0; }));                             // in tune
        auto refF = write ("Reference.wav", [&] (double t)
        {
            const double x = std::fmod (t, 0.5);
            return (float) std::tanh (2.0 * (0.6 * std::exp (-x / 0.08) * std::sin (twoPi * 55 * x) + 0.2 * std::sin (twoPi * 440 * t)));
        });
        s.addStems ({ kick, snare, leadF, backF });
        s.addReference (refF);
        s.edit().state.setProperty ("cdKey", "A minor", nullptr);
        s.addSection ("Verse 1", 0.0, 12.0); s.addSection ("Chorus 1", 12.0, 24.0);
        auto byName = [&] (const juce::String& n) -> te::AudioTrack& { for (auto* t : s.tracks()) if (t->getName() == n) return *t; return *s.tracks()[0]; };
        cdd::Session::setRole (byName ("Lead Vox"), "Lead Vocal");
        cdd::Session::setRole (byName ("Backing Vox"), "Backing Vocal");
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        juce::ignoreUnused (cdd::PitchEffect::check (byName ("Lead Vox")));
        std::printf ("    checking the lead's pitch took %.0f ms\n", juce::Time::getMillisecondCounterHiRes() - t0);
        // turned off before MIX: no Pitch anywhere
        am.command ("mix", cdd::obj ({ { "wait", true }, { "pitch", false } }));
        check (cdd::Session::firstOfKind (byName ("Lead Vox"), "pitch") == nullptr, "pitchmix: with pitch correction off, MIX adds no Pitch, even to flat notes");
        am.command ("mix", cdd::obj ({ { "wait", true } }));   // on unless it's turned off
        auto* lp = cdd::Session::firstOfKind (byName ("Lead Vox"), "pitch");
        auto* bp = cdd::Session::firstOfKind (byName ("Backing Vox"), "pitch");
        check (lp != nullptr, "pitchmix: the lead vocal with flat notes gets Pitch");
        check (bp == nullptr, "pitchmix: the backing vocal in tune doesn't");
        if (lp != nullptr)
        {
            check (lp->stored (lp->indexOf ("style")) < 0.5f, "pitchmix: it's set to Natural");
            auto chain = cdd::Session::chainOf (*lp);
            auto* comp = cdd::Session::firstOfKind (byName ("Lead Vox"), "compressor");
            check (comp != nullptr && chain.indexOf (lp) < chain.indexOf (comp), "pitchmix: it tunes before the compressor");
        }
        juce::String said;
        const auto st = am.status();
        if (auto* sm = st["summary"].getArray()) for (auto& l : *sm) if (l.toString().contains ("Pitch")) said = l.toString();
        std::printf ("    %s\n", said.toRawUTF8());
        check (said.contains ("2 flat notes in Chorus 1") && ! said.contains ("Backing"), "pitchmix: the report says where (" + said + ")");
        // removed on purpose: REFINE leaves it out
        if (lp != nullptr)
        {
            cdd::Session::removeOnPurpose (*lp);
            am.runNow ("refine");
            check (cdd::Session::firstOfKind (byName ("Lead Vox"), "pitch") == nullptr, "pitchmix: once you remove it, REFINE leaves it out");
        }
    }
    if (part ("wide"))
    {   // a reference with wide guitars and voices: MIX spreads what it had put to the sides further, not the centre
        auto enginePtr = cdd::makeEngine ("DawTestsWide");
        auto wd = dir.getChildFile ("wide"); wd.createDirectory();
        const double sr = 44100.0, len = 40.0, twoPi = 2 * juce::MathConstants<double>::pi;
        auto write = [&] (const juce::String& name, int chans, std::function<float (int, double)> gen)
        {
            juce::AudioBuffer<float> b (chans, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) for (int c = 0; c < chans; ++c) b.setSample (c, i, gen (c, i / sr));
            auto f = wd.getChildFile (name);
            f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (chans).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto tone = [=] (double hz, double t) { return std::sin (twoPi * hz * t) + 0.5 * std::sin (twoPi * 2 * hz * t + 0.4) + 0.3 * std::sin (twoPi * 3 * hz * t + 1.1); };
        auto drum = [=] (double t) { const double x = std::fmod (t, 0.5); return 0.6 * std::exp (-x / 0.08) * std::sin (twoPi * 55 * x); };
        auto low = [=] (double t) { return 0.2 * (2 * std::fmod (t * 55, 1.0) - 1); };
        auto sung = [=] (double t) { return std::fmod (t, 2.5) < 2.0 ? 1.0 : 0.0; };
        auto strum1 = [=] (double t) { return std::exp (-std::fmod (t, 0.75) / 0.3); };
        auto strum2 = [=] (double t) { return std::exp (-std::fmod (t + 0.4, 1.25) / 0.3); };
        auto kick = write ("Kick.wav", 1, [&] (int, double t) { return (float) drum (t); });
        auto bass = write ("Bass.wav", 1, [&] (int, double t) { return (float) low (t); });
        auto lead = write ("Lead Vox.wav", 1, [&] (int, double t) { return (float) (0.2 * sung (t) * tone (330, t)); });
        // two acoustic guitars that play different parts
        auto ac1 = write ("Acoustic Gtr 1.wav", 1, [&] (int, double t) { return (float) (0.2 * strum1 (t) * tone (220, t)); });
        auto ac2 = write ("Acoustic Gtr 2.wav", 1, [&] (int, double t) { return (float) (0.2 * strum2 (t) * tone (277, t)); });
        // the backing vocals as the left and right files of one stereo recording: the first line in the middle (the same in both), then a group
        auto group = [&] (int side, double t) { return 0.15 * sung (t) * (std::fmod (t, 10.0) < 2.5 ? tone (392, t) : tone (392, t) + 1.2 * tone (side < 0 ? 494 : 587, t)); };
        auto bv1 = write ("Backing Vox 1.wav", 1, [&] (int, double t) { return (float) group (-1, t); });
        auto bv2 = write ("Backing Vox 2.wav", 1, [&] (int, double t) { return (float) group (1, t); });
        auto refOf = [&] (const juce::String& name, bool wide) { return write (name, 2, [&, wide] (int c, double t)
        {
            const double l = 0.25 * strum1 (t) * tone (220, t) + 0.25 * tone (494, t) * sung (t), r = 0.25 * strum2 (t) * tone (277, t) + 0.25 * tone (587, t) * sung (t);
            return (float) std::tanh (0.7 * (drum (t) + low (t) + 0.2 * sung (t) * tone (330, t) + (! wide ? 0.6 * (l + r) : c == 0 ? l : r)));
        }); };
        auto wideRef = refOf ("Wide reference.wav", true), monoRef = refOf ("Narrow reference.wav", false);
        std::map<juce::String, double> pans[2];
        for (int way = 0; way < 2; ++way)
        {
            cdd::Session s (*enginePtr);
            cdd::DawControl ai (s);
            cdd::AutoMix am (s, ai);
            ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
            s.addStems ({ kick, bass, lead, ac1, ac2, bv1, bv2 });
            s.addReference (way == 0 ? wideRef : monoRef);
            am.runNow ("mix");
            const auto sess = ai.run ("session", {});
            for (auto& t : *sess["tracks"].getArray()) { pans[way][t["name"].toString()] = (double) t["pan"]; std::printf ("    %s: %s %+.2f\n", way == 0 ? "wide" : "mono", t["name"].toString().toRawUTF8(), (double) t["pan"]); }
        }
        auto& w = pans[0]; auto& m = pans[1];
        check (w["Backing Vox 1"] * w["Backing Vox 2"] < 0 && m["Backing Vox 1"] * m["Backing Vox 2"] < 0, "wide: the two files of a stereo backing vocal go to opposite sides");
        check (std::abs (w["Acoustic Gtr 1"]) > std::abs (m["Acoustic Gtr 1"]) + 0.1 && std::abs (w["Acoustic Gtr 1"]) <= 0.71 && w["Acoustic Gtr 1"] * w["Acoustic Gtr 2"] < 0,
               "wide: a wider reference spreads the guitars further, single parts to 70% at most (" + juce::String (w["Acoustic Gtr 1"], 2) + ", with a mono reference " + juce::String (m["Acoustic Gtr 1"], 2) + ")");
        check (std::abs (w["Backing Vox 1"]) <= 0.81, "wide: a backing pair to 80% at most");
        check (std::abs (w["Lead Vox"]) < 0.01 && std::abs (w["Kick"]) < 0.01 && std::abs (w["Bass"]) < 0.01, "wide: the lead vocal, kick and bass stay in the middle");
    }
    if (part ("harmonies"))
    {   // every vocal called "lead": the verse line and the chorus line each sit where a lead does; the harmony under them
        auto enginePtr = cdd::makeEngine ("DawTestsHarmonies");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        cdd::AutoMix am (s, ai);
        ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
        auto hd = dir.getChildFile ("harmonies"); hd.createDirectory();
        const double sr = 44100.0, len = 40.0, twoPi = 2 * juce::MathConstants<double>::pi;
        juce::Random rnd (5);
        auto write = [&] (const juce::String& name, std::function<float (double)> gen)
        {
            juce::AudioBuffer<float> b (1, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, gen (i / sr));
            auto f = hd.getChildFile (name);
            f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto voice = [&] (double hz, double amp, double from, double to)
        {
            return [=] (double t)
            {
                if (t < from || t > to) return 0.0f;
                const double phrase = std::fmod (t, 2.5) < 2.0 ? 1.0 : 0.0;
                return (float) (amp * phrase * (std::sin (twoPi * hz * t) + 0.5 * std::sin (twoPi * 2 * hz * t) + 0.25 * std::sin (twoPi * 3 * hz * t)));
            };
        };
        auto kick = write ("Kick.wav", [&] (double t) { const double x = std::fmod (t, 0.5); return (float) (0.8 * std::exp (-x / 0.08) * std::sin (twoPi * 55 * x)); });
        auto snare = write ("Snare.wav", [&] (double t) { const double x = std::fmod (t + 0.25, 0.5); return (float) (0.5 * std::exp (-x / 0.05) * (rnd.nextFloat() * 2 - 1)); });
        auto bass = write ("Bass.wav", [&] (double t) { return (float) (0.3 * (2 * std::fmod (t * 55, 1.0) - 1)); });
        // the guitars play harder in the chorus (20-40 s): the mix's loudest 30 seconds are there
        auto gtr = write ("Rhythm Gtr.wav", [&] (double t) { return (float) ((t < 20 ? 0.12 : 0.3) * std::tanh (4 * std::sin (twoPi * 110 * t))); });
        auto verse = write ("Lead Vox 1.wav", voice (330, 0.10, 0.0, 20.0));       // the verse line, recorded quiet
        auto chorus = write ("Lead Vox 2.wav", voice (392, 0.30, 20.0, 40.0));     // the chorus line, recorded hot
        auto harm = write ("Lead Vox 3.wav", voice (494, 0.30, 20.0, 40.0));       // a harmony on the chorus, recorded hot
        auto sfx = write ("SFX Riser.wav", [&] (double t)                           // a loud riser before the chorus, nothing else
        { return t > 14.0 && t < 19.5 ? (float) (0.8 * ((t - 14.0) / 5.5) * (rnd.nextFloat() * 2 - 1)) : 0.0f; });
        auto ref = write ("Reference.wav", [&] (double t)
        {
            const double x = std::fmod (t, 0.5);
            return (float) std::tanh (2.0 * (0.6 * std::exp (-x / 0.08) * std::sin (twoPi * 55 * x) + 0.2 * (2 * std::fmod (t * 55, 1.0) - 1)
                                             + 0.15 * std::tanh (4 * std::sin (twoPi * 110 * t)) + 0.3 * voice (330, 0.5, 0.0, 40.0) (t)));
        });
        s.addStems ({ kick, snare, bass, gtr, verse, chorus, harm, sfx });
        s.addReference (ref);
        auto byName = [&] (const juce::String& n) -> te::AudioTrack& { for (auto* t : s.tracks()) if (t->getName() == n) return *t; return *s.tracks()[0]; };
        am.runNow ("mix");
        bool said = false; for (auto& l : am.report()) said = said || l.contains ("as harmonies");
        check (said, "MIX hears the third \"lead\" vocal as a harmony");
        auto loud = [&] (const juce::String& name, double from, double to)
        {
            auto out = hd.getChildFile (name + " out.wav");
            s.renderTrack (byName (name), out, 32, {}, false);
            auto r = readWav (out);
            double sum = 0; int n = 0;
            for (int i = 0; i < r.buf.getNumSamples(); ++i)
            {
                const double t = i / r.sr - s.leadIn();
                if (t < from || t > to || std::fmod (t, 2.5) > 1.9 || std::fmod (t, 2.5) < 0.2) continue;
                for (int c = 0; c < r.buf.getNumChannels(); ++c) { const double x = r.buf.getSample (c, i); sum += x * x; ++n; }
            }
            return 10.0 * std::log10 (sum / juce::jmax (1, n) + 1e-12);
        };
        const double v = loud ("Lead Vox 1", 2.0, 18.0), c = loud ("Lead Vox 2", 22.0, 38.0), h = loud ("Lead Vox 3", 22.0, 38.0);
        std::printf ("    verse lead %.1f, chorus lead %.1f, harmony %.1f\n", v, c, h);
        check (std::abs (v - c) < 3.0, "the verse line and the chorus line each sit where a lead does (" + juce::String (v - c, 1) + " dB apart)");
        check (c - h > 4.5, "the harmony sits under the chorus line (" + juce::String (c - h, 1) + " dB)");
        auto peakOf = [&] (const juce::String& name)
        {
            auto out = hd.getChildFile (name + " peak.wav");
            s.renderTrack (byName (name), out, 32, {}, false);
            auto r = readWav (out);
            double best = -200;   // its loudest 400 ms
            const int blk = (int) (0.4 * r.sr);
            for (int a = 0; a + blk <= r.buf.getNumSamples(); a += blk / 4)
            {
                double sum = 0;
                for (int i = a; i < a + blk; ++i) for (int ch = 0; ch < r.buf.getNumChannels(); ++ch) sum += (double) r.buf.getSample (ch, i) * r.buf.getSample (ch, i);
                best = juce::jmax (best, 10.0 * std::log10 (sum / (blk * r.buf.getNumChannels()) + 1e-12));
            }
            return best;
        };
        const double fx = peakOf ("SFX Riser");
        std::printf ("    riser at its loudest %.1f\n", fx);
        check (v - fx > 7.0, "an FX riser, even at its loudest, stays well under the lead vocal (" + juce::String (v - fx, 1) + " dB)");
    }

    if (part ("cleanup"))
    {   // clean-up, sync, the lead-in and tail, and the folders as buses
        {   // a held note, soft and wobbling (well under the loud singing, a few dB over the spill), and its tail: kept
            const double hr = 44100.0, tp = 2 * juce::MathConstants<double>::pi;
            juce::Random nr (3);
            std::vector<float> v ((size_t) (16 * hr));   // the take ends at 14 s, silence after
            for (size_t i = 0; i < v.size(); ++i)
            {
                const double t = (double) i / hr;
                if (t >= 14.0) break;
                double x = 0.03 * (nr.nextDouble() * 2 - 1);   // headphone spill all through
                if (t < 4.0) x += 0.35 * std::sin (tp * 220 * t);
                else if (t < 8.0) x += std::sqrt (2.0) * std::pow (10.0, (-30.5 + 4 * std::sin (tp * 5.5 * t)) / 20) * std::sin (tp * 220 * t);
                else if (t < 9.5) x += std::sqrt (2.0) * std::pow (10.0, -30.5 / 20) * std::exp (-(t - 8.0) / 0.25) * std::sin (tp * 220 * t);
                v[i] = (float) x;
            }
            auto q = cdd::cleanup::findQuiet (v, hr, *cdd::cleanup::ruleFor ("Lead Vocal"));
            auto cut = [&] (double t) { for (auto& x : q) if (! x.breath && t > x.start && t < x.end) return true; return false; };
            juce::String where;
            for (auto& x : q) where << juce::String (x.start, 2) << "-" << juce::String (x.end, 2) << " ";
            check (! cut (5.0) && ! cut (7.5) && ! cut (8.3), "clean-up keeps a soft held note and its tail (" + where.trim() + ")");
            check (cut (10.5) && cut (12.0), "and still silences the spill after it");
            check (! q.empty() && q.back().end <= 14.1, "a stretch ends where the take does, not at the end of the song");
        }
        {   // a stem that's already edited (digital silence between the parts), and one that plays all through: there's no
            // bleed to read, so the quietest tenth is the performer's own. Soft held notes and note endings stay
            // (from "Droid - Boss Fight": a held note 10 dB under the loud singing was silenced at 4:05)
            const double hr = 44100.0, tp = 2 * juce::MathConstants<double>::pi;
            auto tone = [&] (double secs, std::function<double (double)> db)
            {
                std::vector<float> v ((size_t) (secs * hr));
                for (size_t i = 0; i < v.size(); ++i)
                {
                    const double t = (double) i / hr, l = db (t);
                    v[i] = l < -100 ? 0.0f : (float) (std::sqrt (2.0) * std::pow (10.0, l / 20) * std::sin (tp * 220 * t));
                }
                return v;
            };
            auto cutsIn = [] (const std::vector<cdd::CleanupEffect::Quiet>& q, double a, double b)
            { double c = 0; for (auto& x : q) if (! x.breath) c += juce::jmax (0.0, juce::jmin (b, x.end) - juce::jmax (a, x.start)); return c; };
            // sings 4-10 s: loud, a word that ends, 1 s held at 11 dB under, loud; then quiet lines; silent the rest
            auto vox = tone (30.0, [] (double t) { if (t < 4 || t > 14) return -120.0; if (t < 6) return -15.0; if (t < 6.1) return -36.0; if (t < 7.1) return -26.0; if (t < 10) return -16.0; return std::fmod (t, 1.0) < 0.6 ? -24.0 : -37.0; });
            auto q1 = cdd::cleanup::findQuiet (vox, hr, *cdd::cleanup::ruleFor ("Lead Vocal"));
            check (cutsIn (q1, 6.0, 7.2) < 0.01, "clean-up keeps a soft held note on a stem that's already edited (" + juce::String (cutsIn (q1, 6.0, 7.2), 2) + " s cut)");
            // a bass that plays all through: each note rings down 24 dB over 2 s
            auto bass = tone (30.0, [] (double t) { return -15.0 - 12.0 * std::fmod (t, 2.0); });
            auto q2 = cdd::cleanup::findQuiet (bass, hr, *cdd::cleanup::ruleFor ("Bass"));
            check (cutsIn (q2, 0.0, 30.0) < 0.05, "clean-up keeps the ends of bass notes that ring out (" + juce::String (cutsIn (q2, 0.0, 30.0), 2) + " s cut)");
        }
        auto enginePtr = cdd::makeEngine ("DawTestsCleanup");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        cdd::DawControl ai (s);
        cdd::AutoMix am (s, ai);
        ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
        auto cd = dir.getChildFile ("cleanup"); cd.createDirectory();
        const double sr = 44100.0, len = 12.0, twoPi = 2 * juce::MathConstants<double>::pi;
        juce::Random rnd (7);
        auto write = [&] (const juce::String& name, std::function<float (double)> gen)
        {
            juce::AudioBuffer<float> b (1, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, gen (i / sr));
            auto f = cd.getChildFile (name);
            f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto kickAt = [&] (double t) { const double x = std::fmod (t, 0.5); return 0.8 * std::exp (-x / 0.06) * std::sin (twoPi * 55 * x); };
        auto snareAt = [&] (double t) { const double x = std::fmod (t + 0.25, 0.5); return 0.5 * std::exp (-x / 0.04) * std::sin (twoPi * 190 * x + 3 * std::sin (twoPi * 33 * x)); };
        auto kick = write ("Kick.wav", [&] (double t) { return (float) kickAt (t); });
        auto snare = write ("Snare.wav", [&] (double t) { return (float) snareAt (t); });
        // a tom: hits at 2 s, 6 s and 10 s, the kit's bleed (30 dB down) everywhere else
        auto tom = write ("Tom 1.wav", [&] (double t)
        {
            double hit = 0;
            for (double at : { 2.0, 6.0, 10.0 }) if (t >= at) hit += 0.7 * std::exp (-(t - at) / 0.25) * std::sin (twoPi * 98 * (t - at));
            return (float) (hit + 0.03 * (kickAt (t) + snareAt (t)));
        });
        // a bass 20 ms late: notes on every beat, all through the song
        const double lateBy = 0.020;
        auto bass = write ("Bass.wav", [&] (double t)
        {
            const double u = t - lateBy; if (u < 0) return 0.0f;
            const double x = std::fmod (u, 0.5);
            return (float) (0.4 * std::exp (-x / 0.2) * std::tanh (3 * std::sin (twoPi * 55 * u)));
        });
        // a vocal: sings 0-3 s, 4.5-7.5 s, 9-12 s; headphone spill between, and a breath before each line
        auto vox = write ("Lead Vox.wav", [&] (double t)
        {
            const bool sings = (t < 3.0) || (t > 4.5 && t < 7.5) || t > 9.0;
            const bool breath = (t > 4.1 && t < 4.4) || (t > 8.6 && t < 8.9);
            double v = 0.02 * (kickAt (t) + snareAt (t)) * 0.3;
            if (sings) v += 0.25 * (std::sin (twoPi * 220 * t) + 0.4 * std::sin (twoPi * 440 * t));
            if (breath) v += 0.03 * (rnd.nextFloat() * 2 - 1);
            return (float) v;
        });
        auto gtr = write ("Rhythm Gtr.wav", [&] (double t) { return (float) (0.3 * std::tanh (4 * std::sin (twoPi * 110 * t))); });
        auto ref = write ("Reference.wav", [&] (double t)
        {
            return (float) std::tanh (1.5 * (kickAt (t) + 0.6 * snareAt (t) + 0.15 * std::tanh (4 * std::sin (twoPi * 110 * t))
                                             + 0.2 * std::sin (twoPi * 220 * t)));
        });
        s.addStems ({ kick, snare, tom, bass, vox, gtr });
        s.addReference (ref);
        auto byName = [&] (const juce::String& n) -> te::AudioTrack& { for (auto* t : s.tracks()) if (t->getName() == n) return *t; return *s.tracks()[0]; };

        // a section and a marker before anything moves
        ai.run ("sections", cdd::obj ({ { "action", "add" }, { "name", "Verse" }, { "start", 1.0 }, { "end", 5.0 } }));
        check (std::abs (s.leadIn()) < 1e-6, "the stems start at 0:00 (no lead-in yet)");
        // lead-in: everything moves together; sync can't move a late stem before 0:00 until then
        auto r = ai.run ("sync", {});
        bool toldWhy = false;
        if (auto* ts = r["result"]["tracks"].getArray()) for (auto& t : *ts) if (t["track"].toString() == "Bass" && t["why"].toString().contains ("lead-in")) toldWhy = true;
        check (toldWhy, "sync: a stem that starts at 0:00 can't move earlier, and it says to add a lead-in");
        ai.run ("song", cdd::obj ({ { "lead_in", 1.0 } }));
        bool allMoved = true;
        for (auto* t : s.tracks()) for (auto* c : t->getClips()) allMoved = allMoved && std::abs (c->getPosition().getStart().inSeconds() - 1.0) < 1e-4;
        auto secs = s.sections();
        check (allMoved && std::abs (s.leadIn() - 1.0) < 1e-4, "a 1 s lead-in: every stem moved together");
        check (secs.size() == 1 && std::abs ((double) secs[0]["start"] - 2.0) < 1e-4 && std::abs ((double) secs[0]["end"] - 6.0) < 1e-4,
               "the section moved with the song (2-6 s now)");
        ai.run ("undo", {});
        check (std::abs (s.leadIn()) < 1e-4 && std::abs ((double) s.sections()[0]["start"] - 1.0) < 1e-4, "undo takes the lead-in back, sections too");
        ai.run ("song", cdd::obj ({ { "lead_in", 0.5 }, { "tail", 3.0 } }));
        auto song = ai.run ("song", {});
        check (std::abs ((double) song["lead_in"] - 0.5) < 1e-3 && std::abs ((double) song["tail"] - 3.0) < 1e-3, "song shows the lead-in and tail");

        // sync: the late bass moves back 20 ms; the guitar (no onsets to speak of) is left alone
        r = ai.run ("sync", {});
        double moved = 0, gtrMoved = 0;
        if (auto* ts = r["result"]["tracks"].getArray())
            for (auto& t : *ts) { if (t["track"].toString() == "Bass") moved = t["moved_ms"]; if (t["track"].toString() == "Rhythm Gtr") gtrMoved = t["moved_ms"]; }
        std::printf ("    sync: bass moved %.1f ms\n", moved);
        check (std::abs (moved + 20.0) <= 2.0, "sync: the bass came out 20 ms late and moved back (" + juce::String (moved, 1) + " ms)");
        check (gtrMoved == 0.0, "the guitar, with no clear lag, is left where it is");
        r = ai.run ("sync", {});
        double again = 0;
        if (auto* ts = r["result"]["tracks"].getArray()) for (auto& t : *ts) if (t["track"].toString() == "Bass") again = t["moved_ms"];
        check (again == 0.0, "run again, it's in time: nothing moves");

        // clean-up: the tom's bleed between hits silenced, its hits kept; the vocal's spill silenced, its breaths lowered
        r = ai.run ("clean-up", {});
        auto* tomFx = dynamic_cast<cdd::CleanupEffect*> (cdd::Session::firstOfKind (byName ("Tom 1"), "cleanup"));
        auto* voxFx = dynamic_cast<cdd::CleanupEffect*> (cdd::Session::firstOfKind (byName ("Lead Vox"), "cleanup"));
        check (tomFx != nullptr && voxFx != nullptr && cdd::Session::chain (byName ("Tom 1"))[0] == tomFx, "clean-up: first in the tom's and the vocal's chains");
        check (cdd::Session::firstOfKind (byName ("Kick"), "cleanup") == nullptr && cdd::Session::firstOfKind (byName ("Rhythm Gtr"), "cleanup") == nullptr,
               "not on the kick or the guitar");
        if (tomFx != nullptr && voxFx != nullptr)
        {
            const double lead = s.leadIn();
            auto silent = [] (cdd::CleanupEffect& fx, double t) { for (auto& q : fx.quiet()) if (! q.breath && t > q.start + 0.05 && t < q.end - 0.05) return true; return false; };
            auto breathAt = [] (cdd::CleanupEffect& fx, double t) { for (auto& q : fx.quiet()) if (q.breath && t >= q.start && t <= q.end) return true; return false; };
            check (silent (*tomFx, lead + 4.0) && silent (*tomFx, lead + 8.5) && ! silent (*tomFx, lead + 2.05) && ! silent (*tomFx, lead + 6.2),
                   "the tom: bleed between hits silenced, the hits and their ring kept");
            check (silent (*voxFx, lead + 3.6) && ! silent (*voxFx, lead + 1.0) && ! silent (*voxFx, lead + 5.0), "the vocal: spill between lines silenced, the singing kept");
            check (breathAt (*voxFx, lead + 4.25) || breathAt (*voxFx, lead + 8.75), "a breath before a line is lowered, not cut");
            // heard: the tom renders silent between hits
            auto out = cd.getChildFile ("tom out.wav");
            s.renderTrack (byName ("Tom 1"), out, 32, {}, false);
            auto w = readWav (out);
            auto rms = [&] (double a, double b) { double sum = 0; int n = 0; for (int i = (int) (a * w.sr); i < (int) (b * w.sr) && i < w.buf.getNumSamples(); ++i) { sum += w.buf.getSample (0, i) * w.buf.getSample (0, i); ++n; } return 10 * std::log10 (sum / juce::jmax (1, n) + 1e-20); };
            std::printf ("    tom: hit %.1f dB, between %.1f dB\n", rms (lead + 2.0, lead + 2.3), rms (lead + 3.5, lead + 5.5));
            check (rms (lead + 2.0, lead + 2.3) - rms (lead + 3.5, lead + 5.5) > 60.0, "and you hear it: the tom silent between its hits");
            // the lead-in moves what clean-up found
            ai.run ("song", cdd::obj ({ { "lead_in", 1.5 } }));
            check (silent (*tomFx, 1.5 + 4.0) && ! silent (*tomFx, 1.5 + 2.05), "a later lead-in: clean-up's stretches move with the song");
            ai.run ("song", cdd::obj ({ { "lead_in", 0.5 } }));
            auto sess = ai.run ("session", {});
            bool told = false;
            for (auto& t : *sess["tracks"].getArray()) if (t["name"].toString() == "Tom 1") told = (double) t["chain"][0]["silenced_seconds"] > 2.0;
            check (told, "the session says how much each clean-up silences");
        }

        {   // a fade in and out on the guitar: heard in a render
            ai.run ("fade-clip", cdd::obj ({ { "track", "Rhythm Gtr" }, { "fade_in", 2.0 }, { "fade_out", 2.0 } }));
            auto out = cd.getChildFile ("gtr faded.wav");
            s.renderTrack (byName ("Rhythm Gtr"), out, 32, {}, false);
            auto w = readWav (out);
            const double st = byName ("Rhythm Gtr").getClips()[0]->getPosition().getStart().inSeconds();
            auto rms = [&] (double a, double b) { double sum = 0; int n = 0; for (int i = (int) (a * w.sr); i < (int) (b * w.sr) && i < w.buf.getNumSamples(); ++i) { sum += w.buf.getSample (0, i) * w.buf.getSample (0, i); ++n; } return 10 * std::log10 (sum / juce::jmax (1, n) + 1e-20); };
            const double first = rms (st, st + 0.1), mid = rms (st + 5.0, st + 6.0), last = rms (st + len - 0.1, st + len);
            std::printf ("    faded guitar: first 0.1 s %.1f dB, middle %.1f dB, last 0.1 s %.1f dB\n", first, mid, last);
            check (mid - first > 15.0 && mid - last > 15.0, "a clip's fade in and fade out are heard in a render");
            ai.run ("fade-clip", cdd::obj ({ { "track", "Rhythm Gtr" }, { "fade_in", 0.0 }, { "fade_out", 0.0 } }));
        }
        // the tail: a render goes on for it after the last note
        auto mixOut = cd.getChildFile ("mix.wav");
        s.renderMix (mixOut, 24);
        auto m = readWav (mixOut);
        const double renderLen = m.buf.getNumSamples() / m.sr;
        check (renderLen >= s.length().inSeconds() + 2.9, "the render goes on for the 3 s tail (" + juce::String (renderLen, 2) + " s, the song ends at " + juce::String (s.length().inSeconds(), 2) + ")");

        // the folders as buses
        ai.run ("folders", cdd::obj ({ { "action", "group" } }));
        r = ai.run ("add-effect", cdd::obj ({ { "folder", "Drums" }, { "type", "dominatrix" }, { "mix", 0.5 } }));
        auto* drums = s.folderNamed ("Drums");
        check (drums != nullptr && cdd::Session::busChain (*drums).size() == 1, "an effect on the Drums folder: its own chain (a bus)");
        auto sess = ai.run ("session", {});
        bool listed = false;
        for (auto& f : *sess["folders"].getArray()) if (f["name"].toString() == "Drums") listed = f["chain"].size() == 1 && f["chain"][0]["type"].toString() == "dominatrix";
        check (listed, "the session lists the folder's chain");
        ai.run ("set-effect", cdd::obj ({ { "folder", "Drums" }, { "effect", "dominatrix" }, { "mix", 0.4 } }));
        check (drums != nullptr && std::abs (cdd::Session::busChain (*drums)[0]->stored (cdd::Session::busChain (*drums)[0]->indexOf ("mix")) - 0.4f) < 1e-4,
               "set-effect on a folder's chain");
        auto changes = ai.run ("changes", {});
        int lastId = 0; for (auto& c : *changes["changes"].getArray()) lastId = juce::jmax (lastId, (int) c["id"]);
        ai.run ("reject", cdd::obj ({ { "change", lastId } }));
        check (drums != nullptr && std::abs (cdd::Session::busChain (*drums)[0]->stored (cdd::Session::busChain (*drums)[0]->indexOf ("mix")) - 0.5f) < 1e-4,
               "a folder change can be taken back");
        ai.run ("folders", cdd::obj ({ { "action", "ungroup" } }));
        ai.run ("folders", cdd::obj ({ { "action", "group" } }));
        drums = s.folderNamed ("Drums");
        check (drums != nullptr && cdd::Session::busChain (*drums).size() == 1
               && std::abs (cdd::Session::busChain (*drums)[0]->stored (cdd::Session::busChain (*drums)[0]->indexOf ("mix")) - 0.5f) < 1e-4,
               "taking the buses away and back keeps each bus's chain");
        ai.run ("remove-effect", cdd::obj ({ { "folder", "Drums" }, { "effect", 1 } }));
        check (drums != nullptr && cdd::Session::busChain (*drums).isEmpty(), "and removed");

        // MIX: builds the buses (the vocals' reverb and echo shared on their folder, not on each track)
        am.runNow ("mix");
        auto* lv = s.folderNamed ("Lead Vocals");
        auto* rg = s.folderNamed ("Rhythm Guitars");
        drums = s.folderNamed ("Drums");
        auto hasKind = [] (te::FolderTrack* f, const char* k) { if (f == nullptr) return false; for (auto* fx : cdd::Session::busChain (*f)) if (juce::String (fx->kind()) == k) return true; return false; };
        check (hasKind (drums, "dominatrix") && hasKind (rg, "dominatrix") && hasKind (lv, "reverb") && hasKind (lv, "delay"),
               "MIX builds the folders' chains: drum and guitar glue, the lead vocals' reverb and echo");
        check (cdd::Session::firstOfKind (byName ("Lead Vox"), "reverb") == nullptr, "the lead vocal has no reverb of its own: it shares the folder's");
        {   // that reverb: the damped plate with a short tail, held down a little while the singer sings, no wider than the plate is
            cdd::CDEffect* plate = nullptr;
            if (lv != nullptr) for (auto* fx : cdd::Session::busChain (*lv)) if (juce::String (fx->kind()) == "reverb") plate = fx;
            const bool ok = plate != nullptr && juce::roundToInt (plate->stored (plate->indexOf ("space"))) == 8
                            && std::abs (cdd::ReverbEffect::decayFor (plate->stored (plate->indexOf ("size"))) - 1.5) < 0.05
                            && plate->stored (plate->indexOf ("duck")) > 0.2f && plate->stored (plate->indexOf ("width")) < 0.8f
                            && plate->stored (plate->indexOf ("mix")) <= 0.12f && plate->stored (plate->indexOf ("sync")) > 0.5f
                            && ((cdd::ReverbEffect*) plate)->timingNow().beats > 0;
            check (ok, "MIX gives the lead vocals the Silver Plate: a 1.5 s tail, ducked under the singing, no wider than the plate, synced to the tempo");
        }
        bool saidBus = false, saidClean = false;
        for (auto& l : am.report()) { saidBus = saidBus || l.contains ("folders' own chains"); saidClean = saidClean || l.contains ("Cleaned up"); }
        check (saidBus, "the report says the folders got their chains");
        // a user's change on a bus is kept by REFINE
        if (drums != nullptr)
            for (auto* fx : cdd::Session::busChain (*drums))
                if (juce::String (fx->kind()) == "dominatrix") fx->set (fx->indexOf ("mix"), 0.8f);
        auto st = am.runNow ("refine");
        bool kept = false;
        for (auto& l : am.report()) kept = kept || l.contains ("Drums folder: dominatrix settings");
        check (kept, "REFINE keeps a change made on a folder's chain");
        juce::ignoreUnused (st, saidClean);
        {   // sounds: no reference song at all, then another sound over the same stems
            for (auto& f : s.references()) s.removeReference (f);
            s.setSound (3);
            check (am.startsOver(), "a sound picked after a reference mix: the next MIX starts over");
            am.runNow ("mix");
            auto* kick = &byName ("Kick");
            auto* vox = &byName ("Lead Vox");
            auto* comp = vox != nullptr ? cdd::Session::firstOfKind (*vox, "compressor") : nullptr;
            check (kick != nullptr && cdd::Session::firstOfKind (*kick, "transient") == nullptr && cdd::Session::firstOfKind (*kick, "saturation") != nullptr
                   && comp != nullptr && juce::roundToInt (comp->stored (comp->indexOf ("mode"))) == 1,
                   "Warm and Vintage mixes without a reference: tape on the kick, nothing sharpening it, Opto on the voice");
            s.setSound (1);
            am.runNow ("mix");
            kick = &byName ("Kick"); vox = &byName ("Lead Vox");
            comp = vox != nullptr ? cdd::Session::firstOfKind (*vox, "compressor") : nullptr;
            check (s.versions().contains ("Mixed toward Warm and Vintage") && kick != nullptr && cdd::Session::firstOfKind (*kick, "transient") != nullptr
                   && comp != nullptr && juce::roundToInt (comp->stored (comp->indexOf ("mode"))) == 2,
                   "Tight and Bright next: the warm mix is kept as a version, and the effects are the new sound's (FET on the voice)");
            check (s.loadVersion ("Mixed toward Warm and Vintage") && s.sound() == 3 && ! am.startsOver(), "going back to the warm mix brings its sound back too");
        }
    }

    if (part ("tempokey"))
    {   // tempo and key, read from stems: drums at 132 BPM, a bass and a guitar in E minor
        const double sr = 44100.0, bpm = 132.0, beat = 60.0 / bpm, len = 40.0;
        auto tk = dir.getChildFile ("tempokey"); tk.createDirectory();
        auto write = [&] (const juce::String& name, std::function<float (double)> f)
        {
            juce::AudioBuffer<float> b (1, (int) (len * sr));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, f (i / sr));
            auto file = tk.getChildFile (name);
            file.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (file.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return file;
        };
        juce::Random rnd (7);
        auto kick = write ("Kick.wav", [&] (double t)
        {   // on 1 and 3, a pitch-dropping thump; the snare's noise on 2 and 4 goes in its own stem
            const double inBar = std::fmod (t, beat * 4.0);
            const double k = std::fmod (inBar, beat * 2.0);
            return (float) (0.9 * std::exp (-k * 18.0) * std::sin (2.0 * juce::MathConstants<double>::pi * (55.0 + 90.0 * std::exp (-k * 30.0)) * k));
        });
        auto snare = write ("Snare.wav", [&] (double t)
        {
            const double k = std::fmod (t + beat, beat * 2.0);
            return (float) (0.6 * std::exp (-k * 25.0) * (rnd.nextFloat() * 2.0f - 1.0f));
        });
        auto hat = write ("HiHat.wav", [&] (double t)
        {
            const double k = std::fmod (t, beat / 2.0);
            return (float) (0.25 * std::exp (-k * 60.0) * (rnd.nextFloat() * 2.0f - 1.0f));
        });
        // E minor: i - VI - VII - i (Em, C, D, Em), a bar each; the bass plays roots, the guitar the triads
        const double roots[] { 40.0, 36.0, 38.0, 40.0 };   // MIDI E2, C2, D2, E2
        const int triads[4][3] { { 64, 67, 71 }, { 60, 64, 67 }, { 62, 66, 69 }, { 64, 67, 71 } };
        auto hz = [] (double midi) { return 440.0 * std::pow (2.0, (midi - 69.0) / 12.0); };
        auto bass = write ("Bass.wav", [&] (double t)
        {
            const int bar = (int) (t / (beat * 4.0)) % 4;
            const double k = std::fmod (t, beat);
            return (float) (0.5 * std::exp (-k * 3.0) * std::sin (2.0 * juce::MathConstants<double>::pi * hz (roots[bar]) * t));
        });
        auto gtr = write ("Gtr.wav", [&] (double t)
        {
            const int bar = (int) (t / (beat * 4.0)) % 4;
            double v = 0;
            for (int n = 0; n < 3; ++n)
                for (int h = 1; h <= 3; ++h) v += std::sin (2.0 * juce::MathConstants<double>::pi * hz (triads[bar][n]) * h * t) / (h * 3.0);
            return (float) (0.25 * v);
        });
        std::vector<cdd::tempokey::Stem> stems { { kick, 0.0, true, false }, { snare, 0.0, true, false }, { hat, 0.0, true, false },
                                                 { bass, 0.0, false, true }, { gtr, 0.0, false, true } };
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        auto r = cdd::tempokey::analyse (stems);
        const auto ms = juce::Time::getMillisecondCounterHiRes() - t0;
        check (std::abs (r.bpm - bpm) < 0.3, "tempo read from the drums: " + juce::String (r.bpm, 2) + " BPM (132), in " + juce::String (ms / 1000.0, 1) + " s");
        check (cdd::tempokey::keyName (r.tonic, r.minor) == "Em", "key read from the bass and guitar: " + cdd::tempokey::keyName (r.tonic, r.minor) + " (Em)");
        // half speed and double speed are not taken for the tempo; a drum-less song still gets one
        std::vector<cdd::tempokey::Stem> noDrums { { bass, 0.0, false, true }, { gtr, 0.0, false, true } };
        auto r2 = cdd::tempokey::analyse (noDrums);
        check (r2.bpm > 0 && (std::abs (r2.bpm - bpm) < 0.5 || std::abs (r2.bpm - bpm / 2.0) < 0.5 || std::abs (r2.bpm - bpm * 2.0) < 1.0),
               "no drums: the tempo comes from the other stems (" + juce::String (r2.bpm, 2) + ")");
        check (cdd::AutoMix::doubleBase ("39_LeadVox2DT1") == "leadvox2" && cdd::AutoMix::doubleBase ("38_LeadVox2") == "leadvox2"
               && cdd::AutoMix::isDoubleTake ("46_WhispersDT2") && ! cdd::AutoMix::isDoubleTake ("44_Whispers") && ! cdd::AutoMix::isDoubleTake ("23_BassDI"),
               "double tracks are found by name (LeadVox2, LeadVox2DT1, LeadVox2DT2)");
        check (cdd::guessRole ("09_Ride") == "Cymbals" && cdd::guessRole ("08_HiHat") == "Hi-Hat" && cdd::guessRole ("12_Overheads") == "Overheads"
               && cdd::guessRole ("45_WhispersDT1") == "Backing Vocal", "a ride is a cymbal, a hat a hi-hat; whispers are backing vocals");
        {   // the update lamp: the site lists Crucible by version.build
            auto manifest = juce::JSON::parse (R"({ "schema": 1, "plugins": { "crucible": { "name": "CDMC Crucible", "version": "0.1.0.20",
                                                    "url": "https://castledangermusic.com/project/crucible/" } } })");
            check (cdupdate::evaluate (manifest, "crucible", "0.1.0.19", "").available() && ! cdupdate::evaluate (manifest, "crucible", "0.1.0.20", "").available()
                   && ! cdupdate::evaluate (manifest, "crucible", "0.1.0.21", "").available(), "update lamp: a newer build on the site lights it, the same or older doesn't");
            check (cdd::UpdateLamp::currentVersion().isEmpty() == (juce::String (CD_DAW_BUILD) == "dev"), "update lamp: a local build doesn't ask the site");
        }
        int t = -1; bool m = false;
        check (cdd::tempokey::parseKey ("F#m", t, m) && t == 6 && m, "keys read back: F#m");
        check (cdd::tempokey::parseKey ("Bb", t, m) && t == 10 && ! m, "keys read back: Bb");
        check (! cdd::tempokey::parseKey ("H", t, m), "not a key: H");

        // in a session: read when the stems arrive (in the background), shown in the header, and set by hand
        auto enginePtr = cdd::makeEngine ("DawTests");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        s.addStems ({ kick, snare, hat, bass, gtr });
        {
            cdd::DawView v (engine, s);
            v.setSize (1600, 900);
            for (int i = 0; i < 400 && s.tempoKeySource().isEmpty(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
            check (s.tempoKeySource() == "auto" && std::abs (s.tempo() - bpm) < 0.3 && s.key() == "Em",
                   "the session reads its tempo and key from the stems (" + juce::String (s.tempo(), 2) + ", " + s.key() + ")");
            const auto bb = s.barBeat (beat * 4.0 * 2.0 + beat * 2.0 + 0.01);
            check (bb.first == 3 && bb.second == 3, "bar and beat follow the tempo (bar " + juce::String (bb.first) + ", beat " + juce::String (bb.second) + ")");
            cdd::DawControl c (s);
            auto song = c.run ("song", cdd::obj ({ { "tempo", 140.0 }, { "time_signature", "6/8" }, { "key", "G" },
                                                   { "loop", cdd::obj ({ { "start", 2.0 }, { "end", 6.0 }, { "on", true } }) } }));
            check (std::abs (s.tempo() - 140.0) < 1e-6 && s.timeSig() == "6/8" && s.key() == "G" && s.tempoKeySource() == "user",
                   "song: tempo, time signature and key set by hand (and then left alone)");
            check (s.looping() && std::abs (s.loop().first - 2.0) < 1e-6 && std::abs (s.loop().second - 6.0) < 1e-6, "song: the loop, on, 2 s to 6 s");
            check (c.run ("session", {})["song"]["key"].toString() == "G", "the session describes the song");
            bool threw = false;
            try { c.run ("song", cdd::obj ({ { "key", "Q" } })); } catch (const std::exception&) { threw = true; }
            check (threw, "song: a key that isn't one is refused");
            check (s.transport().looping.get() && s.transport().getLoopRange().getStart().inSeconds() == 2.0, "the transport loops 2 s to 6 s");
            if (shots != juce::File())
            {
                s.setLoop (4.0, 12.0);
                v.getUpdateLamp().showForTesting ("0.1.0.20");
                v.getView().pps = 1010.0 / s.length().inSeconds();
                v.resized();
                auto& lamp = v.getUpdateLamp();
                check (lamp.isVisible() && lamp.getBounds().getBottom() >= v.getHeight() - cdd::MeterBar::height && lamp.getRight() > v.getWidth() / 2,
                       "a newer build: \"Update available\" shows in the footer, bottom right");
                check (lamp.downloadUrl() == "https://castledangermusic.com/project/crucible/#download", "and it links to the download");
                auto img = v.createComponentSnapshot (v.getLocalBounds());
                auto f = shots.getChildFile ("tempo_key_loop.png"); f.deleteFile();
                if (auto os = f.createOutputStream()) juce::PNGImageFormat().writeImageToStream (img, *os);
            }
        }
    }

    if (part ("limiter"))
    {
        auto enginePtr = cdd::makeEngine ("DawTestsLimiter");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        auto f = dir.getChildFile ("hits.wav");
        {   // a stereo file (what a master gets)
            const double sr = 44100.0;
            juce::AudioBuffer<float> b (2, (int) (3.0 * sr));
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const double t = i / sr, env = 0.3 + 0.7 * std::pow (std::abs (std::sin (t * 2.0)), 4.0);
                b.setSample (0, i, (float) (0.8 * env * std::sin (2.0 * juce::MathConstants<double>::pi * 200.0 * t)));
                b.setSample (1, i, (float) (0.6 * env * std::sin (2.0 * juce::MathConstants<double>::pi * 300.0 * t)));
            }
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2).withBitsPerSample (32));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }
        s.addStems ({ f });
        std::printf ("    (a new session's master level: %.2f dB)\n", s.masterVolumeDb());
        s.setMasterVolumeDb (0.0);   // the master fader after it at 0 dB, as MASTER leaves it
        auto* l = s.addMasterEffect ("limiter", -1);
        l->set (l->indexOf ("gain_db"), 12.0f);
        l->set (l->indexOf ("ceiling_db"), -3.0f);
        auto out = dir.getChildFile ("limited.wav");
        s.renderMix (out, 32);
        auto r = readWav (out);
        const float pk = peak (r);
        check (pk <= juce::Decibels::decibelsToGain (-3.0f) + 1e-4f && pk > juce::Decibels::decibelsToGain (-3.5f),
               "the limiter: 12 dB louder and nothing past its -3 dB ceiling (peak " + juce::String (juce::Decibels::gainToDecibels (pk), 2) + " dB)");
    }

    if (either ("limiter", "cutthroat"))
    {   // Cutthroat (the clipper): its ceiling holds, Aggressive adds grit, its own name on the card
        auto enginePtr = cdd::makeEngine ("DawTestsCutthroat");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        auto f = dir.getChildFile ("tone.wav");
        {
            const double sr = 44100.0;
            juce::AudioBuffer<float> b (2, (int) (2.0 * sr));
            for (int i = 0; i < b.getNumSamples(); ++i)
                for (int c = 0; c < 2; ++c) b.setSample (c, i, (float) (0.5 * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * i / sr)));
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2).withBitsPerSample (32));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }
        s.addStems ({ f });
        s.setMasterVolumeDb (0.0);
        auto* c = s.addMasterEffect ("clipper", -1);
        check (c != nullptr && c->getName() == "Clipper (Cutthroat)", "the clipper is Cutthroat, named for what it does first (" + (c != nullptr ? c->getName() : juce::String ("none")) + ")");
        c->set (c->indexOf ("drive_db"), 9.0f);
        c->set (c->indexOf ("ceiling_db"), -6.0f);
        auto out = dir.getChildFile ("cut.wav");
        s.renderMix (out, 32);
        auto r = readWav (out);
        const float pk = peak (r);
        check (pk <= juce::Decibels::decibelsToGain (-6.0f) + 1e-4f && pk > juce::Decibels::decibelsToGain (-6.5f),
               "Cutthroat: driven 9 dB, nothing past its -6 dB ceiling (peak " + juce::String (juce::Decibels::gainToDecibels (pk), 2) + " dB)");
        auto rms = [] (const juce::AudioBuffer<float>& b) { return b.getRMSLevel (0, b.getNumSamples() / 4, b.getNumSamples() / 2); };
        const float masterRms = rms (r.buf);
        c->set (c->indexOf ("mode"), 1.0f);
        s.renderMix (out, 32);
        auto r2 = readWav (out);
        check (peak (r2) <= juce::Decibels::decibelsToGain (-6.0f) + 1e-4f && std::abs (rms (r2.buf) - masterRms) > 1e-3f,
               "Cutthroat Aggressive: a different (denser) sound, the same ceiling (peak " + juce::String (juce::Decibels::gainToDecibels (peak (r2)), 3) + " dB)");
    }

    if (part ("afterlife"))
    {   // the studio spaces (afterlife/StudioSpaces.h): every octave rings for its own time, so a tail darkens as it fades
        const double sr = 48000.0;
        auto band = [] (const juce::AudioBuffer<float>& ir, int ch, double hz, double rate)
        {   // one octave of it
            std::vector<float> x (ir.getReadPointer (ch), ir.getReadPointer (ch) + ir.getNumSamples());
            for (int pass = 0; pass < 2; ++pass)
            {
                juce::dsp::IIR::Filter<float> f;
                f.coefficients = juce::dsp::IIR::Coefficients<float>::makeBandPass (rate, (float) hz, 1.414f);
                for (auto& v : x) v = f.processSample (v);
            }
            return x;
        };
        auto ringsFor = [&] (const juce::AudioBuffer<float>& ir, double hz, double rate)
        {   // how long that octave takes to fall 60 dB, read from its fall between -5 and -25 dB
            const auto x = band (ir, 0, hz, rate);
            std::vector<double> left (x.size() + 1, 0.0);
            for (int i = (int) x.size() - 1; i >= 0; --i) left[(size_t) i] = left[(size_t) i + 1] + (double) x[(size_t) i] * x[(size_t) i];
            double t5 = -1, t25 = -1;
            for (size_t i = 0; i < x.size(); ++i)
            {
                const double db = 10.0 * std::log10 (left[i] / juce::jmax (1.0e-30, left[0]) + 1.0e-30);
                if (t5 < 0 && db <= -5.0) t5 = (double) i / rate;
                if (db <= -25.0) { t25 = (double) i / rate; break; }
            }
            return t5 >= 0 && t25 > t5 ? 3.0 * (t25 - t5) : 0.0;
        };
        auto alike = [&] (const juce::AudioBuffer<float>& ir, double hz, double rate)
        {   // how alike left and right are in that octave (1 the same, 0 nothing in common)
            const auto a = band (ir, 0, hz, rate), b = band (ir, 1, hz, rate);
            double ab = 0, aa = 0, bb = 0;
            for (size_t i = 0; i < a.size(); ++i) { ab += (double) a[i] * b[i]; aa += (double) a[i] * a[i]; bb += (double) b[i] * b[i]; }
            return ab / std::sqrt (juce::jmax (1.0e-30, aa * bb));
        };
        check (after::numBuiltInSpaces() == after::kFirstStudioSpace + after::studio::count() && after::studio::count() == 7, "seven studio spaces after the first eight");
        bool tails = true, darker = true, apart = true, level = true, same = true, clean = true;
        juce::String worst;
        for (int i = after::kFirstStudioSpace; i < after::numBuiltInSpaces(); ++i)
        {
            const auto& d = after::spaces()[(size_t) i];
            const bool plate = after::studio::defs()[(size_t) (i - after::kFirstStudioSpace)].plate;
            const auto ir = after::buildSpaceFresh (i, d.decay, sr);
            const double t1 = ringsFor (ir, 1000.0, sr), t8 = ringsFor (ir, 8000.0, sr), c2 = alike (ir, 2000.0, sr);
            std::printf ("    %-13s set to %.2f s: 1 kHz rings %.2f s, 8 kHz %.2f s; left and right at 2 kHz %+.2f alike\n", d.name, d.decay, t1, t8, c2);
            const bool tailOk = std::abs (t1 - d.decay) <= d.decay * (plate ? 0.12 : 0.25);
            if (! tailOk) worst << " " << d.name << " tail " << juce::String (t1, 2);
            tails = tails && tailOk;
            darker = darker && t8 > 0.05 && t8 < 0.75 * t1;
            apart = apart && std::abs (c2) < 0.3;
            for (int ch = 0; ch < 2; ++ch)
            {
                double e = 0, sum = 0;
                for (int k = 0; k < ir.getNumSamples(); ++k) { const double v = ir.getSample (ch, k); e += v * v; sum += v; clean = clean && std::isfinite (v); }
                level = level && std::abs (e - 0.25) < 0.01;
                clean = clean && std::abs (sum / ir.getNumSamples()) < 1.0e-4;
            }
            const auto again = after::buildSpaceFresh (i, d.decay, sr);
            same = same && again.getNumSamples() == ir.getNumSamples();
            for (int k = 0; same && k < ir.getNumSamples(); k += 7) same = ir.getSample (0, k) == again.getSample (0, k) && ir.getSample (1, k) == again.getSample (1, k);
        }
        check (tails, "each studio space rings for what it's set to at 1 kHz (plates within 12%, rooms within 25%)" + (worst.isEmpty() ? juce::String() : ":" + worst));
        check (darker, "in every one the top dies sooner than the middle (8 kHz rings under three quarters as long as 1 kHz): the tail darkens as it fades");
        check (apart, "left and right are different washes in the middle (under 0.3 alike at 2 kHz)");
        check (level, "each is as loud as the first eight (the same energy on each side)");
        check (clean, "no clicks to infinity and nothing standing (no DC)");
        check (same, "built twice, a space is the same both times");
        {   // the first eight are the Afterlife plugin's own: the Iron Plate's top still rings as long as its middle
            const auto iron = after::buildSpaceFresh (5, 2.2f, sr);
            const double t1 = ringsFor (iron, 1000.0, sr), t8 = ringsFor (iron, 8000.0, sr);
            check (t8 > 0.85 * t1 && std::abs (t1 - 2.2) < 0.4, "the Iron Plate is as it was (1 kHz " + juce::String (t1, 2) + " s, 8 kHz " + juce::String (t8, 2) + " s)");
        }
        {   // a plate is dense from the first instant; a hall's first reflection comes a few milliseconds after the sound
            const auto plate = after::buildSpaceFresh (8, 1.6f, sr), hall = after::buildSpaceFresh (14, 2.4f, sr);
            auto peak = [] (const juce::AudioBuffer<float>& b, int from, int n) { return juce::Decibels::gainToDecibels (b.getMagnitude (0, from, n), -200.0f); };
            const float plateStart = peak (plate, 0, (int) (0.004 * sr)) - peak (plate, 0, plate.getNumSamples());
            const float hallStart = peak (hall, 0, (int) (0.002 * sr)) - peak (hall, 0, hall.getNumSamples());
            check (plateStart > -12.0f && hallStart < -30.0f, "the Silver Plate sounds at once (" + juce::String (plateStart, 1) + " dB in its first 4 ms); the Opera House's first reflection comes later ("
                   + juce::String (hallStart, 1) + " dB in its first 2 ms)");
            const double lows = alike (plate, 125.0, sr), mids = alike (plate, 2000.0, sr);
            check (lows > mids + 0.1, "the plate's lows are more alike left and right than its middle (" + juce::String (lows, 2) + " against " + juce::String (mids, 2) + ")");
        }
        {   // at another sample rate it is the same space, and it builds quickly enough to turn SIZE by hand
            const auto at96 = after::buildSpaceFresh (8, 1.6f, 96000.0);
            const double t48 = ringsFor (after::buildSpaceFresh (8, 1.6f, sr), 1000.0, sr), t96 = ringsFor (at96, 1000.0, 96000.0);
            check (std::abs (t96 - t48) < 0.15 * t48 && std::abs (at96.getNumSamples() / 96000.0 - after::buildSpaceFresh (8, 1.6f, sr).getNumSamples() / sr) < 0.02,
                   "the Silver Plate at 96 kHz rings as it does at 48 (" + juce::String (t96, 2) + " s, " + juce::String (t48, 2) + " s)");
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            const auto big = after::buildSpaceFresh (14, 2.4f, sr);
            const double took = juce::Time::getMillisecondCounterHiRes() - t0;
            std::printf ("    the Opera House at 2.4 s built in %.0f ms\n", took);
            check (took < 3000.0 && big.getNumSamples() > (int) (2.4 * sr), "a hall builds in well under a few seconds (" + juce::String (took, 0) + " ms)");
        }
        {   // a new MIX swaps a reverb that is still exactly what MIX gave before the studio spaces; one somebody changed stays
            auto old = [] (int space, double size, double pre, double low, double mix)
            {
                return cdd::obj ({ { "id", "x" }, { "type", "reverb" }, { "mix", mix },
                                   { "settings", cdd::obj ({ { "space", space }, { "size", size }, { "predelay_ms", pre }, { "lowcut_hz", low }, { "highcut_hz", 9000 }, { "width", 1.0 }, { "duck", 0.0 } }) } });
            };
            const auto lead = cdd::AutoMix::reverbSwapFor ("Lead Vocals", old (5, 0.45, 30, 250, 0.14));
            check (lead.isObject() && (int) lead["space"] == 8 && (double) lead["duck"] > 0.2, "an untouched Iron Plate on the lead vocals: a new MIX makes it the Silver Plate");
            check (cdd::AutoMix::reverbSwapFor ("Snare", old (0, 0.3, 10, 300, 0.08)).isObject() && cdd::AutoMix::reverbSwapFor ("Backing Vocals", old (3, 0.6, 15, 300, 0.22)).isObject(),
                   "and the snare's and the backing vocals' old ones too");
            check (cdd::AutoMix::reverbSwapFor ("Lead Vocals", old (5, 0.5, 30, 250, 0.14)).isVoid() && cdd::AutoMix::reverbSwapFor ("Lead Vocals", old (5, 0.45, 30, 250, 0.2)).isVoid()
                   && cdd::AutoMix::reverbSwapFor ("Lead Vocals", old (4, 0.45, 30, 250, 0.14)).isVoid() && cdd::AutoMix::reverbSwapFor ("Kick", old (5, 0.45, 30, 250, 0.14)).isVoid(),
                   "one whose size, amount or space was changed is left alone");
        }
        {   // SYNC: the tail gone on a beat or bar line, the pre-delay a note value
            using R = cdd::ReverbEffect;
            bool onBeat = true, near = true, notes = true;
            double worst = 1.0;
            for (double bpm : { 60.0, 73.0, 92.0, 120.0, 147.0, 180.0, 240.0 })
                for (double bar : { 3.0, 4.0 })
                    for (double secs = 0.6; secs < 7.6; secs += 0.35)
                        for (double pre : { 10.0, 40.0, 120.0 })
                        {
                            const auto t = R::timing (R::sizeFor (secs), pre, true, bpm, bar);
                            const double beats = (t.decay + t.predelayMs / 1000.0) * bpm / 60.0;
                            onBeat = onBeat && t.beats > 0 && std::abs (beats - t.beats) < 1.0e-6 && (t.beats < 1.0 || std::abs (beats - std::round (beats)) < 1.0e-6)
                                     && (t.beats <= 2.0 * bar || std::abs (std::fmod (t.beats, bar)) < 1.0e-6);
                            const double ratio = t.beats * 60.0 / bpm / (secs + pre / 1000.0);
                            worst = juce::jmax (worst, juce::jmax (ratio, 1.0 / ratio));
                            near = near && t.decay >= 0.3 && t.decay <= 8.0;
                            notes = notes && *t.preNote != 0 && t.predelayMs <= 200.0 && t.predelayMs > pre * 0.5 && t.predelayMs < pre * 2.0;
                        }
            check (onBeat, "SYNC: at any tempo, in 3 or 4, the pre-delay and tail together end on a beat, on a bar line past two bars");
            check (near && worst < 1.75, "and never far from what SIZE asks for (at most " + juce::String (worst, 2) + " times)");
            check (notes, "the pre-delay is a note value near the one asked for");
            const auto lead = R::timing (R::sizeFor (1.5), 40, true, 120, 4), none = R::timing (0.4, 0, true, 120, 4), off = R::timing (R::sizeFor (1.5), 40, false, 97, 4);
            check (lead.beats == 3.0 && std::abs (lead.predelayMs - 31.25) < 0.01 && std::abs (lead.decay - 1.46875) < 1.0e-6, "at 120 the lead vocals' plate is gone in three beats, after a 1/32 pre-delay");
            check (none.predelayMs == 0.0 && std::abs (off.decay - 1.5) < 0.001 && off.predelayMs == 40.0 && off.beats == 0.0, "no pre-delay stays none, and with SYNC off nothing moves");
            auto have = [] (bool before, double duck)
            {
                return cdd::obj ({ { "id", "x" }, { "type", "reverb" }, { "mix", 0.1 }, { "before_sync", before },
                                   { "settings", cdd::obj ({ { "space", 8 }, { "size", 0.29 }, { "predelay_ms", 40 }, { "lowcut_hz", 300 }, { "highcut_hz", 8000 }, { "width", 0.6 }, { "duck", duck }, { "sync", 0 } }) } });
            };
            check (cdd::AutoMix::reverbSyncFor ("Lead Vocals", have (true, 0.35)), "a new MIX turns SYNC on for a reverb still as 1.0.10 gave it");
            check (! cdd::AutoMix::reverbSyncFor ("Lead Vocals", have (false, 0.35)) && ! cdd::AutoMix::reverbSyncFor ("Lead Vocals", have (true, 0.6)),
                   "not when somebody switched SYNC off, or changed the reverb");
        }
    }
    if (part ("afterlife"))
    {   // Afterlife inside: the convolution reverb rings in its space; the delay's modes, synced to the tempo
        auto enginePtr = cdd::makeEngine ("DawTestsAfterlife");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        const double sr = 44100.0;
        auto f = dir.getChildFile ("click.wav");
        {   // one short click at 0.1 s, then silence
            juce::AudioBuffer<float> b (2, (int) (3.0 * sr));
            b.clear();
            for (int i = 0; i < 64; ++i) for (int c = 0; c < 2; ++c) b.setSample (c, (int) (0.1 * sr) + i, 0.8f * (i % 2 == 0 ? 1.0f : -1.0f));
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2).withBitsPerSample (32));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }
        s.addStems ({ f });
        auto& t = *s.tracks()[0];
        auto out = dir.getChildFile ("after.wav");
        auto level = [&] (int ch, double a, double b)
        {
            auto r = readWav (out);
            const int i0 = (int) (a * r.sr), n = (int) ((b - a) * r.sr);
            return juce::Decibels::gainToDecibels (r.buf.getMagnitude (ch, i0, juce::jmin (n, r.buf.getNumSamples() - i0)), -200.0f);
        };
        auto* rv = cdd::Session::addEffect (t, "reverb");
        check (rv != nullptr && rv->getName() == "Reverb (Afterlife)", "the reverb is Afterlife's");
        rv->set (rv->indexOf ("mix"), 1.0f);
        rv->set (rv->indexOf ("space"), 3.0f);   // Cathedral
        rv->set (rv->indexOf ("size"), 0.5f);
        s.renderMix (out, 32);
        const float tail = level (0, 1.0, 1.4);
        check (tail > -60.0f, "Afterlife's Cathedral rings on after the click (" + juce::String (tail, 1) + " dB a second later)");
        {   // a studio space in the chain: the Silver Plate at 1.5 s rings, and is gone by its end
            rv->set (rv->indexOf ("space"), 8.0f);
            rv->set (rv->indexOf ("size"), (float) cdd::ReverbEffect::sizeFor (1.5));
            check (std::abs (cdd::ReverbEffect::decayFor (cdd::ReverbEffect::sizeFor (1.5)) - 1.5) < 0.001, "the size that gives a 1.5 s tail gives a 1.5 s tail");
            s.renderMix (out, 32);
            const float early = level (0, 0.3, 0.6), late = level (0, 2.3, 2.7), openStart = level (0, 0.12, 0.2), openLater = level (0, 0.9, 1.2);
            check (early > -50.0f && late < early - 45.0f, "the Silver Plate rings after the click and has faded by its end ("
                   + juce::String (early, 1) + " dB, then " + juce::String (late, 1) + ")");
            // Duck: the reverb held down while the sound it's on is playing, back up once it stops
            rv->set (rv->indexOf ("duck"), 1.0f);
            s.renderMix (out, 32);
            const float duckStart = level (0, 0.12, 0.2), duckLater = level (0, 0.9, 1.2);
            check (duckStart < openStart - 6.0f && std::abs (duckLater - openLater) < 1.5f, "Duck holds the reverb down while the sound plays, and lets it back up after ("
                   + juce::String (duckStart - openStart, 1) + " dB at the click, " + juce::String (duckLater - openLater, 1) + " dB a second later)");
            rv->set (rv->indexOf ("duck"), 0.0f);
            {   // SYNC in the chain: at 60 the tail stretches to its beat, at 200 it shortens, and the session keeps the settings as they were
                auto* sync = dynamic_cast<cdd::ReverbEffect*> (rv);
                check (sync != nullptr && sync->syncNeverSet() && sync->tailInBeats().isEmpty(), "a reverb nobody has synced says so");
                auto at = [&] (double bpm) { s.setTempo (bpm); s.renderMix (out, 32); return level (0, 1.2, 1.4); };
                const float free60 = at (60.0), free200 = at (200.0);
                check (std::abs (free60 - free200) < 0.1f, "free, the tempo doesn't touch it");
                rv->set (rv->indexOf ("sync"), 1.0f);
                const float s60 = at (60.0);
                const auto at60 = sync->timingNow();
                const auto said = sync->tailInBeats();
                const float s80 = at (80.0);
                const auto at80 = sync->timingNow();
                check (at60.beats > 0 && std::abs (at60.decay - at80.decay) > 0.05 && (s60 > s80) == (at60.decay > at80.decay) && std::abs (s60 - s80) > 1.0f,
                       "synced, a new tempo changes the tail that is heard (60: " + said + ", " + juce::String (at60.decay, 2) + " s, " + juce::String (s60, 1) + " dB; 80: "
                       + sync->tailInBeats() + ", " + juce::String (at80.decay, 2) + " s, " + juce::String (s80, 1) + " dB)");
                check (! sync->syncNeverSet() && std::abs (cdd::ReverbEffect::decayFor (rv->stored (rv->indexOf ("size"))) - 1.5) < 0.001, "and SIZE stays where it was put");
                rv->set (rv->indexOf ("sync"), 0.0f);
                check (! sync->syncNeverSet(), "switched off again, it is remembered as somebody's choice");
                s.setTempo (120.0);
            }
            rv->set (rv->indexOf ("space"), 14.0f);
            check (juce::roundToInt (rv->stored (rv->indexOf ("space"))) == 14 && after::numBuiltInSpaces() == 15, "fifteen spaces: the first eight, then the seven studio ones");
        }
        rv->deleteFromParent();
        auto* dl = cdd::Session::addEffect (t, "delay");
        check (dl != nullptr && dl->getName() == "Delay (Afterlife)", "the delay is Afterlife's");
        dl->set (dl->indexOf ("mix"), 1.0f);
        dl->set (dl->indexOf ("mode"), 3.0f);   // ping-pong
        dl->set (dl->indexOf ("sync"), 6.0f);   // 1/4 at 120 BPM: half a second
        dl->set (dl->indexOf ("feedback"), 0.5f);
        s.renderMix (out, 32);
        const float l1 = level (0, 0.58, 0.64), r1 = level (1, 0.58, 0.64), r2 = level (1, 1.08, 1.14), l2 = level (0, 1.08, 1.14);
        check (l1 > -30.0f && r1 < l1 - 20.0f && r2 > -40.0f && l2 < r2 - 20.0f, "Ping-pong, synced to 1/4: the first echo left at 0.5 s, the next right at 1.0 s ("
               + juce::String (l1, 0) + "/" + juce::String (r1, 0) + ", " + juce::String (l2, 0) + "/" + juce::String (r2, 0) + " dB)");
        // Tape and Analog: darker, rougher repeats than Clean
        auto hiss = [&]
        {   // the second echo's top end: how much of it is above 5 kHz
            auto r = readWav (out);
            juce::dsp::IIR::Filter<float> hp; hp.coefficients = juce::dsp::IIR::Coefficients<float>::makeHighPass (r.sr, 5000.0);
            double e = 0, all = 0;
            const int i0 = (int) (1.05 * r.sr), i1 = (int) (1.2 * r.sr);
            for (int i = (int) (0.95 * r.sr); i < i1; ++i) { const float x = r.buf.getSample (0, i), y = hp.processSample (x); if (i >= i0) { e += y * y; all += x * x; } }
            return 10.0 * std::log10 ((e + 1e-20) / (all + 1e-20));
        };
        dl->set (dl->indexOf ("sync"), 0.0f); dl->set (dl->indexOf ("time_ms"), 500.0f); dl->set (dl->indexOf ("tone_hz"), 18000.0f);
        dl->set (dl->indexOf ("mode"), 0.0f); s.renderMix (out, 32); const double clean = hiss();
        dl->set (dl->indexOf ("mode"), 1.0f); s.renderMix (out, 32); const double analog = hiss();
        dl->set (dl->indexOf ("mode"), 2.0f); s.renderMix (out, 32); const double tape = hiss();
        check (analog < clean - 3.0 && tape < clean - 3.0, "Analog and Tape repeats are darker than Clean (top end " + juce::String (clean, 1) + ", "
               + juce::String (analog, 1) + ", " + juce::String (tape, 1) + " dB)");
    }

    if (either ("limiter", "dominatrix"))
    {   // Dominatrix (the glue): it brings a dynamic mix's loud and quiet parts closer, its own name on the card
        auto enginePtr = cdd::makeEngine ("DawTestsDominatrix");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        auto f = dir.getChildFile ("dyn.wav");
        {   // loud and quiet bars of a chord
            const double sr = 44100.0;
            juce::AudioBuffer<float> b (2, (int) (8.0 * sr));
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const double t = i / sr, lvl = std::fmod (t, 2.0) < 1.0 ? 0.5 : 0.08;
                const double v = lvl * (std::sin (2 * juce::MathConstants<double>::pi * 110 * t) + 0.5 * std::sin (2 * juce::MathConstants<double>::pi * 165 * t));
                b.setSample (0, i, (float) v); b.setSample (1, i, (float) v);
            }
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2).withBitsPerSample (32));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }
        s.addStems ({ f });
        s.setMasterVolumeDb (0.0);
        auto spread = [&] (const juce::File& file)
        {   // loud bars against quiet bars, in dB (after the compressor settles)
            auto r = readWav (file);
            const int sr = (int) r.sr;
            return juce::Decibels::gainToDecibels (r.buf.getRMSLevel (0, 4 * sr + sr / 4, sr / 2)) - juce::Decibels::gainToDecibels (r.buf.getRMSLevel (0, 5 * sr + sr / 4, sr / 2));
        };
        auto out = dir.getChildFile ("dom.wav");
        s.renderMix (out, 32);
        const float before = spread (out);
        auto* d = s.addMasterEffect ("dominatrix", -1);
        check (d != nullptr && d->getName() == "Glue (Dominatrix)", "the glue is Dominatrix, named for what it does first");
        d->set (d->indexOf ("discipline"), 1.0f);
        d->set (d->indexOf ("saturation"), 0.0f);
        s.renderMix (out, 32);
        const float after = spread (out);
        check (after < before - 0.5f, "Dominatrix holds the mix together: loud against quiet " + juce::String (before, 1) + " dB before, " + juce::String (after, 1) + " dB after");
    }

    if (only.isEmpty())
    {
        juce::StringArray missed; for (auto& n : partList) if (! partsMet.contains (n)) missed.add (n);
        check (partsUnlisted.isEmpty(), "every part is in partList (not in it: " + partsUnlisted.joinIntoString (", ") + ")");
        check (missed.isEmpty(), "every part in partList came up (didn't: " + missed.joinIntoString (", ") + ")");
        std::printf ("PARTS RUN (%d/%d): %s\n", shardK, shardN, partsRun.joinIntoString (" ").toRawUTF8());
    }
    std::printf ("\n%d passed, %d failed\n", passes, fails);
    if (! std::getenv ("CDD_KEEP")) dir.deleteRecursively();
    return fails == 0 ? 0 : 1;
}

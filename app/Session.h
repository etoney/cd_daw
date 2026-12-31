#pragma once
// A session: the stems, their tracks and where each one starts. Built on a Tracktion Engine Edit.
// No window code here, so the tests (and later Overlord) use exactly what the app uses.
#include <juce_audio_utils/juce_audio_utils.h>
#include <tracktion_engine/tracktion_engine.h>
#include <map>
#include "SoundProfiles.h"
#include "Effects.h"
#include "Meters.h"
#include "Projects.h"
#include "TempoKey.h"

namespace cdd
{
namespace te = tracktion;
using namespace std::literals;

inline const juce::String appName = "CDMC Crucible";
inline const juce::String sessionExtension = ".cdsession";   // a loose session (older; still opens)
inline const juce::String projectExtension = ".crucible";    // a project: <Name>/<Name>.crucible with Audio, References, Bounces
inline bool isSessionFile (const juce::File& f) { return f.hasFileExtension (".crucible;.cdsession"); }

inline bool isAudioFile (const juce::File& f)
{
    return f.hasFileExtension ("wav;aif;aiff;flac;mp3;ogg;caf;m4a");
}

/** Stems must be lossless: MP3, OGG and M4A have thrown detail away before the mix starts (references may be any of them). */
inline bool isLosslessFile (const juce::File& f) { return f.hasFileExtension ("wav;aif;aiff;flac;caf;w64"); }
inline const char* losslessNote = "Crucible takes lossless stems only: WAV, AIFF, FLAC or CAF (MP3, OGG and M4A lose detail before the mix starts).";

/** Audio files from a drop: files as given, folders opened (one level), sorted by name. */
inline juce::Array<juce::File> audioFilesIn (const juce::StringArray& paths)
{
    juce::Array<juce::File> out;
    for (auto& p : paths)
    {
        juce::File f (p);
        if (f.isDirectory())
        {
            auto kids = f.findChildFiles (juce::File::findFiles, false);
            kids.sort();
            for (auto& k : kids)
                if (isAudioFile (k)) out.add (k);
        }
        else if (isAudioFile (f))
            out.add (f);
    }
    return out;
}

/** While Crucible renders on its own (MIX, REFINE, MASTER, an export), the window keeps answering, so STOP works at
    once: a render that's stopped ends where it is. */
struct RenderControl
{
    static inline std::atomic<bool> stop { false };     // STOP pressed: the render in progress ends now
    static inline bool keepWindowAlive = false;          // answer the window while rendering (the app, not the tests)
    /** While MIX runs (keepWindowAlive) on the message thread: let the window answer for a moment, at most every 40 ms. */
    static void pump()
    {
        static juce::uint32 last = 0;
        if (! keepWindowAlive || ! juce::MessageManager::getInstance()->isThisTheMessageThread()) return;
        const auto now = juce::Time::getMillisecondCounter();
        if (now - last < 40) return;
        juce::MessageManager::getInstance()->runDispatchLoopUntil (4);
        last = juce::Time::getMillisecondCounter();
    }
};

/** Runs engine jobs (like a mix export) to the end, right where they're asked for. */
struct DawUIBehaviour : public te::UIBehaviour
{
    void runTaskWithProgressBar (te::ThreadPoolJobWithProgress& t) override
    {
        auto traced = juce::Time::getMillisecondCounter();
        trace ("render job: stop " + juce::String ((int) RenderControl::stop.load()) + ", keep alive " + juce::String ((int) RenderControl::keepWindowAlive));
        int runs = 0;
        while (! RenderControl::stop.load() && t.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain)
        {
            ++runs;
            if (juce::Time::getMillisecondCounter() - traced > 5000) { traced = juce::Time::getMillisecondCounter(); trace ("render job still running: " + juce::String (runs) + " runs, progress " + juce::String (t.getCurrentTaskProgress())); }
            RenderControl::pump();   // the window (the working overlay and its STOP) gets a moment
        }
    }
};

/** The engine the app and the tests use. */
/** Room for full chains: a master with its mix and mastering effects, a lead vocal with everything on it. */
struct DawEngineBehaviour : public te::EngineBehaviour
{
    te::EditLimits getEditLimits() override
    {
        te::EditLimits l;
        l.maxNumMasterPlugins = 48;   // the mix's own effects, mastering in up to 4 stages, the meters
        l.maxPluginsOnTrack = 32;
        return l;
    }
    /** The engine would open every input and output by itself: makeEngine opens the outputs only. */
    bool autoInitialiseDeviceManager() override { return false; }
    /** New clips are converted with the engine's best method when their rate isn't the render's. */
    ClipDefaults getClipDefaults() override { ClipDefaults d; d.resamplingQuality = te::ResamplingQuality::sincBest; return d; }
};

inline std::unique_ptr<te::Engine> makeEngine (const juce::String& name)
{
    auto e = std::make_unique<te::Engine> (name, std::make_unique<DawUIBehaviour>(), std::make_unique<DawEngineBehaviour>());
    // outputs only: Crucible never records, and an open input lights the Mac's orange microphone dot
    e->getDeviceManager().initialise (0, 2);
    auto& adm = e->getDeviceManager().deviceManager;
    if (auto setup = adm.getAudioDeviceSetup(); setup.inputDeviceName.isNotEmpty())   // settings saved before this kept one
    {
        setup.inputDeviceName = {}; setup.inputChannels.clear(); setup.useDefaultInputChannels = false;
        adm.setAudioDeviceSetup (setup, true);
    }
    registerEffects (*e);
    e->getPluginManager().createBuiltInType<MeterTap>();
    return e;
}

/** One change Claude made, with its reason, so it can be kept or rejected on its own. */
struct Change
{
    int id = 0;
    juce::String what, reason;
    juce::var inverse;          // daw commands that take it back; void if it can only be undone
    enum Status { pending, kept, rejected } status = pending;
    juce::Time when;
    bool byClaude = false;      // Claude made it (from outside, or a review); otherwise Crucible's MIX, REFINE or MASTER
};

/** Loudness of a file, K-weighted (like LUFS, ungated): for matching a reference to the mix by ear. */
inline double loudnessOf (const juce::File& f)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
    if (rd == nullptr || rd->lengthInSamples <= 0) return -100.0;
    const double sr = rd->sampleRate;
    using C = juce::dsp::IIR::Coefficients<float>;
    auto shelf = C::makeHighShelf (sr, 1681.0, 0.71f, juce::Decibels::decibelsToGain (4.0f));
    auto hp = C::makeHighPass (sr, 38.0, 0.5f);
    const int chans = (int) juce::jmin (2u, rd->numChannels);
    std::vector<juce::dsp::IIR::Filter<float>> f1 ((size_t) chans), f2 ((size_t) chans);
    for (int c = 0; c < chans; ++c) { f1[(size_t) c].coefficients = shelf; f2[(size_t) c].coefficients = hp; }
    juce::AudioBuffer<float> b ((int) rd->numChannels, 65536);
    double sum = 0; juce::int64 n = 0;
    for (juce::int64 pos = 0; pos < rd->lengthInSamples; pos += b.getNumSamples())
    {
        const int len = (int) juce::jmin ((juce::int64) b.getNumSamples(), rd->lengthInSamples - pos);
        rd->read (&b, 0, len, pos, true, true);
        for (int c = 0; c < chans; ++c)
        {
            auto* d = b.getReadPointer (c);
            for (int i = 0; i < len; ++i)
            {
                const float y = f2[(size_t) c].processSample (f1[(size_t) c].processSample (d[i]));
                sum += (double) y * y;
            }
        }
        n += len;
    }
    if (chans == 1) sum *= 2.0;   // a mono file is heard on both sides
    return n > 0 && sum > 0 ? -0.691 + 10.0 * std::log10 (sum / (double) n) : -100.0;
}

/** True peak (dBFS): the highest point between samples too, measured 4x oversampled, as meters for mastering do. */
inline double truePeakDb (const juce::File& f)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
    if (rd == nullptr || rd->lengthInSamples <= 0) return -100.0;
    const int chans = (int) juce::jmin (2u, rd->numChannels), block = 8192;
    juce::dsp::Oversampling<float> os ((size_t) chans, 2, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, false);
    os.initProcessing ((size_t) block);
    juce::AudioBuffer<float> b ((int) rd->numChannels, block);
    float peak = 0;
    for (juce::int64 pos = 0; pos < rd->lengthInSamples + block; pos += block)   // one extra block flushes the filter
    {
        b.clear();
        if (pos < rd->lengthInSamples)
            rd->read (&b, 0, (int) juce::jmin ((juce::int64) block, rd->lengthInSamples - pos), pos, true, true);
        juce::dsp::AudioBlock<float> blk (b.getArrayOfWritePointers(), (size_t) chans, (size_t) block);
        auto up = os.processSamplesUp (blk);
        for (size_t ch = 0; ch < up.getNumChannels(); ++ch)
        {
            auto* d = up.getChannelPointer (ch);
            for (size_t i = 0; i < up.getNumSamples(); ++i) peak = juce::jmax (peak, std::abs (d[i]));
        }
    }
    return juce::Decibels::gainToDecibels ((double) peak, -100.0);
}

class Session
{
public:
    explicit Session (te::Engine& e) : engine (e) { live().add (this); newSession(); }
    ~Session() { live().removeFirstMatchingValue (this); }

    te::Edit& edit() { return *editPtr; }
    te::TransportControl& transport() { return editPtr->getTransport(); }
    const juce::File& file() const { return sessionFile; }
    std::function<void()> onEditChanged;        // a different Edit (new / open): views rebuild
    std::function<void()> onEditAboutToChange;  // views let go of the old Edit's tracks and clips first

    //==============================================================================
    void newSession()
    {
        stopAndRelease();
        sessionFile = juce::File();
        current = {};
        changes.clear(); stageBefore = 0; stageName = {};
        editPtr = te::Edit::createSingleTrackEdit (engine);   // a fresh Edit with no file yet
        for (auto* t : te::getAudioTracks (*editPtr))          // start empty: tracks come with the stems
            editPtr->deleteTrack (t);
        afterLoad();
    }

    bool open (const juce::File& f)
    {
        if (! f.existsAsFile()) return false;
        trace ("open: loading");
        auto loaded = te::loadEditFromFile (engine, f);
        if (loaded == nullptr) return false;
        trace ("open: loaded; the old session goes");
        stopAndRelease();
        editPtr = std::move (loaded);
        trace ("open: swapped");
        sessionFile = f;
        current = {};
        changes.clear(); stageBefore = 0; stageName = {};
        removeProxyTracks();   // left by a MASTER that didn't finish
        for (auto* fx : masterChain()) if (fx->isAside()) fx->setAside (false);   // and what it had put aside is back on
        relocate();
        afterLoad();
        ProjectList::add (f);
        return true;
    }

    bool saveAs (const juce::File& f)
    {
        auto target = f.hasFileExtension (projectExtension) ? f : f.withFileExtension (sessionExtension);
        editPtr->editFileRetriever = [target] { return target; };
        if (target.hasFileExtension (projectExtension))   // where it was saved, so a moved folder can be found again
            editPtr->state.setProperty (savedFolderId, target.getParentDirectory().getFullPathName(), nullptr);
        editPtr->flushState();
        auto xml = editPtr->state.createXml();
        if (xml == nullptr || ! xml->writeTo (target)) return false;
        editPtr->resetChangedStatus();   // saved: "unsaved changes" goes away until the next change
        sessionFile = target;
        autosaveFile().deleteFile();     // saved: the auto-save copy is older than the file now
        lastAutosaveHash = 0;
        ProjectList::add (target);
        return true;
    }
    bool save() { return sessionFile != juce::File() && saveAs (sessionFile); }

    //==============================================================================
    // Auto-save: a copy of the session as it is now, every minute while there are unsaved changes, kept apart from
    // your own file (a project's Autosave folder; an untitled session's in Crucible's own folder). Your file is only
    // ever written when you save. After a crash, the next start offers the copy back.
    juce::File autosaveFile() const
    {
        if (isProject()) return projectFolder().getChildFile ("Autosave").getChildFile (sessionFile.getFileName());
        if (sessionFile != juce::File()) return ProjectList::appFolder().getChildFile ("Autosave").getChildFile (sessionFile.getFileNameWithoutExtension() + sessionExtension);
        return ProjectList::appFolder().getChildFile ("Autosave").getChildFile ("Untitled" + projectExtension);
    }
    /** Writes the auto-save copy (your file and "unsaved changes" are untouched). Returns true when written. */
    bool autosave()
    {
        if (tracks().isEmpty()) return false;
        auto xml = editPtr->state.createXml();   // as stored now: no flush, so nothing about the session changes
        if (xml == nullptr) return false;
        const auto text = xml->toString();
        const auto h = text.hashCode64();
        if (h == lastAutosaveHash && autosaveFile().existsAsFile()) return false;   // nothing new since the last copy
        auto f = autosaveFile();
        if (! f.getParentDirectory().createDirectory()) return false;
        auto tmp = f.getSiblingFile (f.getFileName() + ".writing");
        if (! tmp.replaceWithText (text) || ! tmp.moveFileTo (f)) { tmp.deleteFile(); return false; }
        lastAutosaveHash = h;
        Recovery::noteAutosave (sessionFile, f);
        return true;
    }
    /** Back to a crashed session's auto-save. With a file: the file is kept as "<name> before recovery" in the
        Autosave folder, the copy takes its place and is opened. Untitled: the copy is opened as a new, unsaved session. */
    bool restoreAutosave (const juce::File& autosave, const juce::File& session)
    {
        if (! autosave.existsAsFile()) return false;
        if (session != juce::File())
        {
            if (session.existsAsFile())
            {
                auto keep = autosave.getParentDirectory().getChildFile (session.getFileNameWithoutExtension() + " before recovery" + session.getFileExtension());
                keep.deleteFile();
                session.copyFileTo (keep);
            }
            if (! session.getParentDirectory().createDirectory() || ! autosave.copyFileTo (session)) return false;
            return open (session);
        }
        auto loaded = te::loadEditFromFile (engine, autosave);
        if (loaded == nullptr) return false;
        stopAndRelease();
        editPtr = std::move (loaded);
        sessionFile = juce::File();
        current = {};
        changes.clear(); stageBefore = 0; stageName = {};
        removeProxyTracks();
        for (auto* fx : masterChain()) if (fx->isAside()) fx->setAside (false);
        afterLoad();
        return true;
    }

    //==============================================================================
    // Projects: a folder that holds everything. <Name>/<Name>.crucible, Audio/ (the stems, copied in),
    // References/, Bounces/ (exports and Claude's renders).
    static inline const juce::Identifier copyAudioId { "cdCopyAudio" };
    bool isProject() const { return sessionFile.hasFileExtension (projectExtension); }
    juce::File projectFolder() const { return isProject() ? sessionFile.getParentDirectory() : juce::File(); }
    juce::File bouncesFolder() const { auto d = projectFolder(); if (d == juce::File()) return {}; d = d.getChildFile ("Bounces"); d.createDirectory(); return d; }
    bool copiesAudio() const { return (bool) editPtr->state.getProperty (copyAudioId, true); }

    /** Makes <location>/<name>/ (or "<name> 2" if that's taken) with its folders and an empty session in it. */
    bool newProject (const juce::File& location, const juce::String& name, bool copyAudio = true)
    {
        auto folder = makeProjectFolder (location, name);
        if (folder == juce::File()) return false;
        newSession();
        editPtr->state.setProperty (copyAudioId, copyAudio, nullptr);
        return saveAs (folder.getChildFile (folder.getFileName() + projectExtension));
    }
    /** Turns this session into a project: copies its stems and references in and points the clips at the copies. */
    bool saveAsProject (const juce::File& location, const juce::String& name)
    {
        auto folder = makeProjectFolder (location, name);
        if (folder == juce::File()) return false;
        auto target = folder.getChildFile (folder.getFileName() + projectExtension);
        editPtr->editFileRetriever = [target] { return target; };
        sessionFile = target;
        editPtr->state.setProperty (copyAudioId, true, nullptr);
        for (auto* t : tracks())
            for (auto* c : t->getClips())
                if (auto* w = dynamic_cast<te::WaveAudioClip*> (c))
                {
                    auto src = w->getOriginalFile();
                    auto copy = bringIn (src, "Audio");
                    if (copy != src) w->getSourceFileReference().setToFile (copy, te::SourceFileReference::PathStyle::alwaysAbsolute, false);
                }
        auto refs = editPtr->state.getChildWithName (refsId);
        for (auto r : refs) r.setProperty (fileId, storedPath (bringIn (resolve (r[fileId].toString()), "References")), nullptr);
        return saveAs (target);
    }
    /** The same file, byte for byte? A new take exported under the same name is often the same size, so the size
        alone doesn't say: the contents are compared (a quick hash of each). */
    static bool sameAudio (const juce::File& a, const juce::File& b)
    {
        if (a.getSize() != b.getSize()) return false;
        auto hash = [] (const juce::File& f)
        {
            juce::FileInputStream in (f);
            juce::uint64 h = 1469598103934665603ull;
            if (! in.openedOk()) return h;
            juce::HeapBlock<char> buf (1 << 20);
            for (;;)
            {
                const auto n = in.read (buf, 1 << 20);
                if (n <= 0) break;
                for (int i = 0; i < n; ++i) { h ^= (juce::uint8) buf[i]; h *= 1099511628211ull; }
            }
            return h;
        };
        return hash (a) == hash (b);
    }
    /** A file headed into the project: copied into its folder (once) when this is a project that copies audio. */
    juce::File bringIn (const juce::File& f, const juce::String& sub)
    {
        if (! isProject() || ! copiesAudio() || ! f.existsAsFile()) return f;
        auto dir = projectFolder().getChildFile (sub);
        if (f.isAChildOf (projectFolder())) return f;
        dir.createDirectory();
        auto same = dir.getChildFile (f.getFileName());
        if (same.existsAsFile() && sameAudio (same, f)) return same;   // already brought in
        for (auto& other : dir.findChildFiles (juce::File::findFiles, false, f.getFileNameWithoutExtension() + "*" + f.getFileExtension()))
            if (other != same && sameAudio (other, f)) return other;   // brought in before, under a numbered name
        auto dest = dir.getNonexistentChildFile (f.getFileNameWithoutExtension(), f.getFileExtension(), false);
        return f.copyFileTo (dest) ? dest : f;
    }

    //==============================================================================
    juce::Array<te::AudioTrack*> tracks() const
    {
        auto a = te::getAudioTracks (*editPtr);
        a.removeIf ([] (te::AudioTrack* t) { return (bool) t->state.getProperty ("cdProxy", false); });   // MASTER's stand-in: not a track of yours
        return a;
    }
    /** MASTER's stand-in for the mix: the mix rendered once, on a track of its own (hidden, muted), so each mastering
        round renders one track instead of every stem. */
    te::AudioTrack* addProxyTrack (const juce::File& mix)
    {
        const te::Edit::UndoTransactionInhibitor noUndo (*editPtr);
        auto* t = editPtr->insertNewAudioTrack (te::TrackInsertPoint::getEndOfTracks (*editPtr), nullptr).get();
        if (t == nullptr) return nullptr;
        t->state.setProperty ("cdProxy", true, nullptr);
        t->setName ("(mastering)");
        te::AudioFile af (engine, mix);
        const auto len = te::TimeDuration::fromSeconds (af.getLength());
        t->insertWaveClip ("mix", mix, { { 0s, te::toPosition (len) }, {} }, false);
        t->setMute (true);
        return t;
    }
    void removeProxyTracks()
    {
        const te::Edit::UndoTransactionInhibitor noUndo (*editPtr);
        for (auto* t : te::getAudioTracks (*editPtr))
            if ((bool) t->state.getProperty ("cdProxy", false)) editPtr->deleteTrack (t);
    }

    /** Each file on a new track, starting at `start` (stems: 0:00). Returns the new clips. */
    juce::Array<te::WaveAudioClip*> addStems (const juce::Array<juce::File>& files, te::TimePosition start = 0s)
    {
        juce::Array<te::WaveAudioClip*> made;
        for (auto& given : files)
        {
            if (! isLosslessFile (given)) continue;   // lossless stems only
            te::AudioFile check (engine, given);
            if (! check.isValid()) continue;
            auto f = bringIn (given, "Audio");
            auto* track = editPtr->insertNewAudioTrack (te::TrackInsertPoint::getEndOfTracks (*editPtr), nullptr).get();
            if (track == nullptr) continue;
            track->setName (given.getFileNameWithoutExtension());
            track->state.setProperty (roleId, guessRole (given.getFileNameWithoutExtension()), nullptr);
            track->setColour (roleColour (role (*track), tracks().size() - 1));
            if (auto* c = addClip (*track, f, start)) made.add (c);
        }
        if (! folders().isEmpty()) placeInFolders();   // grouped: new stems go into their folders too
        return made;
    }

    /** One file onto an existing track at a time. */
    te::WaveAudioClip* addClip (te::AudioTrack& track, const juce::File& given, te::TimePosition start)
    {
        if (! isLosslessFile (given)) return nullptr;   // lossless stems only
        auto f = bringIn (given, "Audio");
        te::AudioFile af (engine, f);
        if (! af.isValid()) return nullptr;
        auto len = te::TimeDuration::fromSeconds (af.getLength());
        auto clip = track.insertWaveClip (given.getFileNameWithoutExtension(), f, { { start, start + len }, {} }, false);
        return clip.get();
    }

    // Track settings written straight into the session, so each change is one undo step right away
    // (the engine's own setters update some of these later, or not undoably).
    static void setVolumeDb (te::AudioTrack& t, double db)
    {
        if (auto* vp = t.getVolumePlugin())
        {
            const float v = (float) juce::jlimit (-100.0, 12.0, db);
            vp->state.setProperty (te::IDs::volume, te::decibelsToVolumeFaderPosition (v), &t.edit.getUndoManager());
            vp->setVolumeDb (v);   // the engine hears it now (its own later write is the same value, so no extra undo step)
        }
    }
    static void setPan (te::AudioTrack& t, double pan)
    {
        if (auto* vp = t.getVolumePlugin())
        {
            const float p = (float) juce::jlimit (-1.0, 1.0, pan);
            vp->state.setProperty (te::IDs::pan, p, &t.edit.getUndoManager());
            vp->setPan (p);
        }
    }
    static double volumeDb (te::AudioTrack& t)
    {
        auto* vp = t.getVolumePlugin();
        return vp ? te::volumeFaderPositionToDB ((float) vp->state.getProperty (te::IDs::volume, te::decibelsToVolumeFaderPosition (0.0f))) : 0.0;
    }
    static double pan (te::AudioTrack& t)
    {
        auto* vp = t.getVolumePlugin();
        return vp ? (double) vp->state.getProperty (te::IDs::pan, 0.0f) : 0.0;
    }
    /** Undo / redo change what's stored; this makes the engine hear it too. */
    void syncFromState()
    {
        for (auto* t : tracks())
        {
            if (auto* vp = t->getVolumePlugin())
            {
                vp->setVolumeDb ((float) volumeDb (*t));
                vp->setPan ((float) pan (*t));
            }
            for (auto* fx : chain (*t)) fx->syncFromState();
        }
        for (auto* f : folders())   // the folders' levels and bus chains too (an undone folder move is heard at once)
        {
            if (auto* vp = f->getVolumePlugin()) vp->setVolumeDb ((float) folderVolumeDb (*f));
            for (auto* fx : busChain (*f)) fx->syncFromState();
        }
        for (auto* fx : masterChain()) fx->syncFromState();
        if (auto vp = editPtr->getMasterVolumePlugin()) vp->setVolumeDb ((float) masterVolumeDb());
    }

    //==============================================================================
    // Folders by instrument family: each a submix (a bus) with its own level, mute, solo and chain
    static juce::String familyOf (const juce::String& role)
    {
        if (isDrumRole (role)) return "Drums";
        if (role == "Bass") return "Bass";
        if (role == "Lead Guitar") return "Lead Guitars";
        if (role.contains ("Guitar")) return "Rhythm Guitars";
        if (juce::StringArray { "Keys", "Piano", "Synth", "Strings" }.contains (role)) return "Keys and Synths";
        if (role == "Lead Vocal") return "Lead Vocals";
        if (role.contains ("Vocal")) return "Backing Vocals";
        if (role == "FX") return "FX";
        return "Other";
    }
    static const juce::StringArray& familyOrder()
    {
        static const juce::StringArray f { "Drums", "Bass", "Rhythm Guitars", "Lead Guitars", "Keys and Synths", "Lead Vocals", "Backing Vocals", "FX", "Other" };
        return f;
    }
    static juce::Colour familyColour (const juce::String& family)
    {
        static const std::map<juce::String, juce::uint32> col {
            { "Drums", 0xffe3262b }, { "Bass", 0xff8b5cf6 }, { "Rhythm Guitars", 0xff2f86e8 }, { "Lead Guitars", 0xff5cc8ff },
            { "Keys and Synths", 0xff1fb34a }, { "Lead Vocals", 0xfff2c21b }, { "Backing Vocals", 0xffd98a1a }, { "FX", fxColour }, { "Other", 0xff8e8e95 } };
        auto it = col.find (family);
        return juce::Colour (it != col.end() ? it->second : 0xff8e8e95);
    }
    juce::Array<te::FolderTrack*> folders() const
    {
        juce::Array<te::FolderTrack*> out;
        for (auto* t : te::getAllTracks (*editPtr)) if (auto* f = dynamic_cast<te::FolderTrack*> (t)) out.add (f);
        return out;
    }
    te::FolderTrack* folderNamed (const juce::String& name) const
    {
        for (auto* f : folders()) if (f->getName().equalsIgnoreCase (name)) return f;
        return nullptr;
    }
    static te::FolderTrack* folderOf (te::AudioTrack& t) { return t.getParentFolderTrack(); }
    static double folderVolumeDb (te::FolderTrack& f)
    {
        auto* vp = f.getVolumePlugin();   // what's stored (an undo puts it back), not what the engine last heard
        return vp != nullptr ? (double) te::volumeFaderPositionToDB ((float) vp->state.getProperty (te::IDs::volume, te::decibelsToVolumeFaderPosition (0.0f))) : 0.0;
    }
    static void setFolderVolumeDb (te::FolderTrack& f, double db)
    {
        if (auto* vp = f.getVolumePlugin())
        {
            db = juce::jlimit (-60.0, 12.0, db);
            vp->state.setProperty (te::IDs::volume, te::decibelsToVolumeFaderPosition ((float) db), &f.edit.getUndoManager());
            vp->setVolumeDb ((float) db);
        }
    }
    static void setFolderMute (te::FolderTrack& f, bool on) { f.state.setProperty (te::IDs::mute, on, &f.edit.getUndoManager()); }
    static void setFolderSolo (te::FolderTrack& f, bool on) { f.state.setProperty (te::IDs::solo, on, &f.edit.getUndoManager()); }
    static bool folderCollapsed (te::FolderTrack& f) { return (bool) f.state.getProperty ("cdCollapsed", false); }
    static void setFolderCollapsed (te::FolderTrack& f, bool c) { f.state.setProperty ("cdCollapsed", c, nullptr); }
    /** Every track into the folder for its family (folders made as needed, in mixing order); empty folders go. */
    void placeInFolders()
    {
        auto all = tracks();
        for (auto& fam : familyOrder())
        {
            juce::Array<te::AudioTrack*> members;
            for (auto* t : all) if (familyOf (role (*t)) == fam) members.add (t);
            auto* folder = folderNamed (fam);
            if (members.isEmpty()) { if (folder != nullptr) editPtr->deleteTrack (folder); continue; }
            if (folder == nullptr)
            {
                te::Track* after = nullptr;   // after the folder of the family before it (else at the end)
                for (int i = familyOrder().indexOf (fam); --i >= 0 && after == nullptr;) after = folderNamed (familyOrder()[i]);
                auto made = editPtr->insertNewFolderTrack (after != nullptr ? te::TrackInsertPoint (after->getParentFolderTrack(), after)
                                                                            : te::TrackInsertPoint::getEndOfTracks (*editPtr), nullptr, true);
                folder = made.get();
                if (folder == nullptr) continue;
                folder->setName (fam);
                folder->setColour (familyColour (fam));
                setFolderCollapsed (*folder, true);   // closed to start with: click to open
                restoreBusChain (*folder);            // its chain from before the tracks were taken out, if it had one
            }
            te::Track* prev = nullptr;
            for (auto* t : folder->getAllSubTracks (false)) prev = t;
            for (auto* t : members)
            {
                if (t->getParentFolderTrack() != folder)
                {
                    editPtr->moveTrack (t, te::TrackInsertPoint (folder, prev));
                    prev = t;
                }
                t->setColour (folder->getColour());   // a folder's tracks wear its colour
            }
        }
    }
    /** A bus's chain is kept when the buses are taken away, and comes back when they're made again. */
    static inline const juce::Identifier keptBusesId { "CDKEPTBUSES" };
    void keepBusChain (te::FolderTrack& f)
    {
        auto kept = editPtr->state.getOrCreateChildWithName (keptBusesId, nullptr);
        for (int i = kept.getNumChildren(); --i >= 0;) if (kept.getChild (i)["name"].toString() == f.getName()) kept.removeChild (i, nullptr);
        auto chainNow = busChain (f);
        if (chainNow.isEmpty()) return;
        juce::ValueTree bus ("BUS");
        bus.setProperty ("name", f.getName(), nullptr);
        for (auto* fx : chainNow) { fx->flushPluginStateToValueTree(); bus.appendChild (fx->state.createCopy(), nullptr); }
        kept.appendChild (bus, nullptr);
    }
    void restoreBusChain (te::FolderTrack& f)
    {
        auto kept = editPtr->state.getChildWithName (keptBusesId);
        auto bus = kept.getChildWithProperty ("name", f.getName());
        if (! bus.isValid() || ! busChain (f).isEmpty()) return;
        for (auto st : bus)
        {
            auto copy = st.createCopy();
            copy.removeProperty (te::IDs::id, nullptr);   // a new id: the old one belonged to the removed bus
            if (auto p = editPtr->getPluginCache().getOrCreatePluginFor (copy))
                f.pluginList.insertPlugin (p, f.pluginList.indexOf (f.getVolumePlugin()), nullptr);
        }
        kept.removeChild (bus, nullptr);
    }
    /** Back to a plain list: every track out of its folder, the folders gone (their chains kept for when they come back). */
    void removeFolders()
    {
        for (auto* f : folders()) keepBusChain (*f);
        for (auto* f : folders())
        {
            te::Track* after = f;
            for (auto* t : f->getAllSubTracks (false))
            {
                editPtr->moveTrack (t, te::TrackInsertPoint (*after, false));
                after = t;
            }
        }
        for (auto* f : folders()) editPtr->deleteTrack (f);
        for (auto* t : tracks()) t->setColour (roleColour (role (*t), t->getIndexInEditTrackList()));   // their own colours again
    }

    //==============================================================================
    // Song sections (intro, verse, chorus...) with directions, and notes on the timeline: what Claude acts on
    static inline const juce::Identifier sectionsId { "CDSECTIONS" }, notesId { "CDNOTES" };
    juce::ValueTree sectionsTree() { return editPtr->state.getOrCreateChildWithName (sectionsId, nullptr); }
    juce::ValueTree notesTree()    { return editPtr->state.getOrCreateChildWithName (notesId, nullptr); }
    /** Sections in time order. */
    juce::Array<juce::ValueTree> sections()
    {
        juce::Array<juce::ValueTree> out;
        for (auto c : sectionsTree()) out.add (c);
        std::sort (out.begin(), out.end(), [] (const juce::ValueTree& a, const juce::ValueTree& b) { return (double) a["start"] < (double) b["start"]; });
        return out;
    }
    juce::Array<juce::ValueTree> notes()
    {
        juce::Array<juce::ValueTree> out;
        for (auto c : notesTree()) out.add (c);
        std::sort (out.begin(), out.end(), [] (const juce::ValueTree& a, const juce::ValueTree& b) { return (double) a["start"] < (double) b["start"]; });
        return out;
    }
    juce::String nextItemId (const juce::String& prefix)
    {
        auto& um = editPtr->getUndoManager(); juce::ignoreUnused (um);
        const int n = (int) editPtr->state.getProperty ("cdNextItem", 1);
        editPtr->state.setProperty ("cdNextItem", n + 1, nullptr);
        return prefix + juce::String (n);
    }
    //==============================================================================
    // Markers: dropped with M while the song plays. The spans between them (and the song's start and end) are where
    // sections go: click one to name it. Moving a marker moves the sections' edges that sit on it.
    static inline const juce::Identifier markersId { "CDMARKERS" };
    juce::ValueTree markersTree() { return editPtr->state.getOrCreateChildWithName (markersId, nullptr); }
    juce::Array<juce::ValueTree> markers()
    {
        if (markersTree().getNumChildren() == 0 && sectionsTree().getNumChildren() > 0) markersFromSections();
        juce::Array<juce::ValueTree> out;
        for (auto c : markersTree()) out.add (c);
        std::sort (out.begin(), out.end(), [] (const juce::ValueTree& a, const juce::ValueTree& b) { return (double) a["time"] < (double) b["time"]; });
        return out;
    }
    double songEnd() { return juce::jmax (1.0, length().inSeconds()); }
    /** A marker at this time (none closer than 20 ms to another, none at the very start or end). */
    juce::ValueTree addMarker (double t)
    {
        t = juce::jlimit (0.0, songEnd(), t);
        if (t < 0.02 || t > songEnd() - 0.02) return {};
        for (auto m : markersTree()) if (std::abs ((double) m["time"] - t) < 0.02) return m;
        juce::ValueTree v ("MARKER");
        v.setProperty ("id", nextItemId ("m"), nullptr);
        v.setProperty ("time", t, nullptr);
        markersTree().appendChild (v, &editPtr->getUndoManager());
        return v;
    }
    /** Moves a marker (it stays between its neighbours); the section edges on it go with it. */
    void moveMarker (juce::ValueTree m, double t)
    {
        if (! m.isValid()) return;
        auto& um = editPtr->getUndoManager();
        const double old = m["time"];
        double lo = 0.0, hi = songEnd();
        for (auto o : markers())
        {
            if (o == m) continue;
            const double ot = o["time"];
            if (ot < old) lo = juce::jmax (lo, ot); else hi = juce::jmin (hi, ot);
        }
        t = juce::jlimit (lo + 0.01, hi - 0.01, t);
        for (auto sec : sectionsTree())
        {
            if (std::abs ((double) sec["start"] - old) < 0.001) sec.setProperty ("start", t, &um);
            if (std::abs ((double) sec["end"] - old) < 0.001) sec.setProperty ("end", t, &um);
        }
        m.setProperty ("time", t, &um);
        syncSectionLevels();
    }
    /** Removes a marker: the spans on either side become one (the earlier one's section, if any, takes both). */
    void removeMarker (juce::ValueTree m)
    {
        if (! m.isValid()) return;
        auto& um = editPtr->getUndoManager();
        const double t = m["time"];
        auto [a, b] = spanAround (t);   // the span that starts at it: b is the next edge
        juce::ignoreUnused (a);
        juce::ValueTree before, after;
        for (auto sec : sectionsTree())
        {
            if (std::abs ((double) sec["end"] - t) < 0.001) before = sec;
            if (std::abs ((double) sec["start"] - t) < 0.001) after = sec;
        }
        if (before.isValid()) { if (after.isValid()) sectionsTree().removeChild (after, &um); before.setProperty ("end", b, &um); }
        else if (after.isValid()) after.setProperty ("start", spanBefore (t), &um);
        markersTree().removeChild (m, &um);
        syncSectionLevels();
    }
    /** The span (between markers, or the song's start and end) that holds this time. */
    std::pair<double, double> spanAround (double t)
    {
        double a = 0.0, b = songEnd();
        for (auto m : markers())
        {
            const double mt = m["time"];
            if (mt <= t + 1e-6) a = mt; else { b = mt; break; }
        }
        return { a, b };
    }
    double spanBefore (double t)
    {
        double a = 0.0;
        for (auto m : markers()) { const double mt = m["time"]; if (mt < t - 1e-6) a = mt; }
        return a;
    }
    /** An older session with sections and no markers: markers where its sections begin and end. */
    void markersFromSections()
    {
        for (auto sec : sectionsTree()) { addMarker ((double) sec["start"]); addMarker ((double) sec["end"]); }
    }

    /** A section; one that overlaps it is trimmed (sections don't overlap). Markers go at its edges. */
    juce::ValueTree addSection (const juce::String& name, double start, double end, const juce::String& directions = {})
    {
        if (end < start) std::swap (start, end);
        if (markersTree().getNumChildren() == 0 && sectionsTree().getNumChildren() > 0) markersFromSections();
        addMarker (start); addMarker (end);
        for (int i = markersTree().getNumChildren(); --i >= 0;)   // no marker cuts through the new section
        {
            const double t = markersTree().getChild (i)["time"];
            if (t > start + 0.001 && t < end - 0.001) markersTree().removeChild (i, &editPtr->getUndoManager());
        }
        auto& um = editPtr->getUndoManager();
        auto tree = sectionsTree();
        for (int i = tree.getNumChildren(); --i >= 0;)
        {
            auto c = tree.getChild (i);
            const double a = c["start"], b = c["end"];
            if (b <= start || a >= end) continue;
            if (a >= start && b <= end) tree.removeChild (c, &um);
            else if (a < start) c.setProperty ("end", start, &um);
            else c.setProperty ("start", end, &um);
        }
        juce::ValueTree v ("SECTION");
        v.setProperty ("id", nextItemId ("s"), nullptr);
        v.setProperty ("name", name, nullptr);
        v.setProperty ("start", start, nullptr);
        v.setProperty ("end", end, nullptr);
        v.setProperty ("directions", directions, nullptr);
        tree.appendChild (v, &um);
        return v;
    }
    juce::ValueTree addNote (const juce::String& text, double start, double end, const juce::String& trackId = {})
    {
        if (end < start) std::swap (start, end);
        juce::ValueTree v ("NOTE");
        v.setProperty ("id", nextItemId ("n"), nullptr);
        v.setProperty ("text", text, nullptr);
        v.setProperty ("start", start, nullptr);
        v.setProperty ("end", end, nullptr);
        v.setProperty ("track", trackId, nullptr);
        v.setProperty ("done", false, nullptr);
        notesTree().appendChild (v, &editPtr->getUndoManager());
        return v;
    }
    juce::ValueTree findItem (const juce::ValueTree& tree, const juce::String& idOrName)
    {
        for (auto c : tree) if (c["id"].toString() == idOrName) return c;
        for (auto c : tree) if (c["name"].toString().equalsIgnoreCase (idOrName)) return c;
        return {};
    }
    /** The time ranges of every section with this name ("Chorus" -> each chorus), or the one with this id. */
    std::vector<juce::Range<double>> sectionRanges (const juce::String& idOrName)
    {
        std::vector<juce::Range<double>> out;
        const auto asked = idOrName.trim();
        for (auto c : sections())   // its id
            if (c["id"].toString() == asked) out.push_back ({ (double) c["start"], (double) c["end"] });
        if (! out.empty()) return out;
        // a name with a number ("Chorus 2"): that one. A name without ("Chorus"): every section of that name,
        // numbered or not ("Chorus", "Chorus 2", "Chorus 3")
        const bool numbered = asked.trimCharactersAtEnd (" 0123456789") != asked;
        for (auto c : sections())
        {
            const auto nm = c["name"].toString().trim();
            if (numbered ? nm.equalsIgnoreCase (asked) : nm.trimCharactersAtEnd (" 0123456789").equalsIgnoreCase (asked))
                out.push_back ({ (double) c["start"], (double) c["end"] });
        }
        return out;
    }
    /** A section's level change (dB, whole mix), done by a trim on the master that works only in that section. */
    static double sectionGainDb (const juce::ValueTree& sec) { return (double) sec.getProperty ("gainDb", 0.0); }
    void setSectionGainDb (juce::ValueTree sec, double db)
    {
        sec.setProperty ("gainDb", juce::jlimit (-12.0, 12.0, db), &editPtr->getUndoManager());
        syncSectionLevels();
    }
    /** The master trims match the sections' levels: one per section that has one, at its times; others go. */
    void syncSectionLevels()
    {
        static const juce::Identifier tag { "cdSectionLevel" };
        auto secs = sections();
        for (auto* fx : masterChain())
        {
            const auto id = fx->state[tag].toString();
            if (id.isEmpty()) continue;
            bool keep = false;
            for (auto& sec : secs) keep = keep || (sec["id"].toString() == id && std::abs (sectionGainDb (sec)) > 0.01);
            if (! keep) removeEffect (*fx);
        }
        for (auto& sec : secs)
        {
            const double g = sectionGainDb (sec);
            if (std::abs (g) <= 0.01) continue;
            CDEffect* trim = nullptr;
            for (auto* fx : masterChain()) if (fx->state[tag].toString() == sec["id"].toString()) trim = fx;
            if (trim == nullptr)
            {
                trim = addMasterEffect ("trim", 0);   // first on the master: the glue and mastering hear the change
                if (trim == nullptr) continue;
                trim->state.setProperty (tag, sec["id"].toString(), &editPtr->getUndoManager());
            }
            if (std::abs (trim->stored (trim->indexOf ("gain_db")) - g) > 0.001) trim->set (trim->indexOf ("gain_db"), (float) g);
            auto now = trim->sections();
            const juce::Range<double> want ((double) sec["start"], (double) sec["end"]);
            if (now.size() != 1 || now[0] != want) trim->setSections ({ want });
        }
    }
    static juce::String sectionColourName (const juce::String& name)
    {
        return name.trimCharactersAtEnd (" 0123456789").toLowerCase();
    }
    static juce::Colour sectionColour (const juce::String& name)
    {
        const auto n = sectionColourName (name);
        if (n.contains ("pre")) return juce::Colour (0xffb5562f);
        if (n.contains ("chorus")) return juce::Colour (0xffc0262b);
        if (n.contains ("verse")) return juce::Colour (0xff3d5a80);
        if (n.contains ("bridge")) return juce::Colour (0xff7a4bb8);
        if (n.contains ("solo")) return juce::Colour (0xff2f86e8);
        if (n.contains ("intro") || n.contains ("outro")) return juce::Colour (0xff4a4a52);
        if (n.contains ("break")) return juce::Colour (0xff1f8a4a);
        return juce::Colour (0xff6c6c74);
    }

    //==============================================================================
    // The song's tempo, time signature and key (read from the stems, or set by hand), and the loop
    static bool isDrumRole (const juce::String& r) { return juce::StringArray { "Kick", "Snare", "Toms", "Hi-Hat", "Cymbals", "Overheads", "Room", "Drums", "Percussion" }.contains (r); }
    double tempo() const { return editPtr->tempoSequence.getTempo (0)->getBpm(); }
    void setTempo (double bpm)
    {
        bpm = juce::jlimit (20.0, 300.0, bpm);
        editPtr->tempoSequence.getTempo (0)->setBpm (bpm);
        editPtr->state.setProperty ("cdTempo", bpm, nullptr);
    }
    juce::String timeSig() const { return editPtr->tempoSequence.getTimeSig (0)->getStringTimeSig(); }
    void setTimeSig (const juce::String& ts) { editPtr->tempoSequence.getTimeSig (0)->setStringTimeSig (ts); }
    juce::String key() const { return editPtr->state.getProperty ("cdKey").toString(); }
    void setKey (const juce::String& k) { editPtr->state.setProperty ("cdKey", k, nullptr); }
    /** "auto" once the tempo and key were read from the stems, "user" once set by hand (then they're left alone). */
    juce::String tempoKeySource() const { return editPtr->state.getProperty ("cdTempoKey").toString(); }
    void setTempoKeySource (const juce::String& s) { editPtr->state.setProperty ("cdTempoKey", s, nullptr); }
    /** Bar and beat (from 1) at a time in seconds. */
    std::pair<int, int> barBeat (double seconds) const
    {
        const auto bb = editPtr->tempoSequence.toBarsAndBeats (te::TimePosition::fromSeconds (juce::jmax (0.0, seconds)));
        return { bb.bars + 1, (int) std::floor (bb.beats.inBeats()) + 1 };
    }
    /** What the tempo and key analysis reads: each clip's file, where it starts, and what kind of track it's on. */
    std::vector<tempokey::Stem> stemsForAnalysis()
    {
        std::vector<tempokey::Stem> out;
        for (auto* t : tracks())
        {
            if (t->isMuted (false)) continue;   // DI tracks and anything muted
            const auto r = role (*t);
            for (auto* c : t->getClips())
                if (auto* w = dynamic_cast<te::WaveAudioClip*> (c))
                    out.push_back ({ w->getOriginalFile(), w->getPosition().getStart().inSeconds() - w->getPosition().getOffset().inSeconds(),
                                     isDrumRole (r), ! isDrumRole (r) && r != "FX" });
        }
        return out;
    }
    void setLoop (double from, double to)
    {
        if (to < from) std::swap (from, to);
        transport().setLoopRange ({ te::TimePosition::fromSeconds (juce::jmax (0.0, from)), te::TimePosition::fromSeconds (juce::jmax (0.0, to)) });
    }
    std::pair<double, double> loop() { const auto r = transport().getLoopRange(); return { r.getStart().inSeconds(), r.getEnd().inSeconds() }; }
    bool looping() { return transport().looping.get(); }
    void setLooping (bool on) { transport().looping = on; }

    //==============================================================================
    // What's on the track, and its chain of effects (before its level and pan)
    static inline const juce::Identifier roleId { "cdRole" };
    static juce::String role (te::AudioTrack& t)
    {
        auto r = t.state.getProperty (roleId).toString();
        return r.isNotEmpty() ? r : guessRole (t.getName());
    }
    static void setRole (te::AudioTrack& t, const juce::String& r)
    {
        t.state.setProperty (roleId, r, &t.edit.getUndoManager());
        t.setColour (roleColour (r, t.getIndexInEditTrackList()));   // the colour follows what's on the track
        if (auto* f = t.getParentFolderTrack(); f != nullptr && f->getName() != familyOf (r))
        {
            if (auto* s = sessionOf (t.edit)) s->placeInFolders();   // grouped: it moves to its family's folder
        }
        else if (f != nullptr) t.setColour (f->getColour());
    }
    /** The Session that owns an edit (for static helpers that need it). */
    static Session* sessionOf (te::Edit& e) { for (auto* s : live()) if (&s->edit() == &e) return s; return nullptr; }
    static juce::Array<Session*>& live() { static juce::Array<Session*> l; return l; }
    /** Each kind of track has its colour: drums red, guitars blue, bass purple, vocals yellow, keys and synths green,
        FX orange (others grey). Neighbours of one kind get slightly different shades so they can be told apart. */
    /** FX: a clear orange (it had been 0xfff2961e, too close to the backing vocals' darker yellow). */
    static constexpr juce::uint32 fxColour = 0xffff5e14, oldFxColour = 0xfff2961e;
    static juce::Colour roleColour (const juce::String& r, int index)
    {
        juce::Colour base (0xff8e8e95);
        if (isDrumRole (r)) base = juce::Colour (0xffe3262b);
        else if (r.contains ("Guitar"))                                         base = juce::Colour (0xff2f86e8);
        else if (r == "Bass")                                                   base = juce::Colour (0xff8b5cf6);
        else if (r.contains ("Vocal"))                                          base = juce::Colour (0xfff2c21b);
        else if (juce::StringArray { "Keys", "Piano", "Synth", "Strings" }.contains (r)) base = juce::Colour (0xff1fb34a);
        else if (r == "FX")                                                     base = juce::Colour (fxColour);
        const int k = juce::jmax (0, index) % 3;
        return k == 1 ? base.brighter (0.25f) : k == 2 ? base.darker (0.25f) : base;
    }

    static juce::Array<CDEffect*> chainIn (te::PluginList& list)
    {
        juce::Array<CDEffect*> out;
        for (auto* p : list.getPlugins())
            if (auto* fx = dynamic_cast<CDEffect*> (p)) out.add (fx);
        return out;
    }
    static juce::Array<CDEffect*> chain (te::AudioTrack& t) { return chainIn (t.pluginList); }
    /** A folder's own chain: its tracks summed run through it, then the folder's level (a bus). */
    static juce::Array<CDEffect*> busChain (te::FolderTrack& f) { return chainIn (f.pluginList); }
    static CDEffect* addBusEffect (te::FolderTrack& f, const juce::String& kind, int position = -1)
    {
        return addEffectIn (f.pluginList, f.edit, kind, position, f.getVolumePlugin());
    }
    static te::FolderTrack* busOf (CDEffect& fx) { return dynamic_cast<te::FolderTrack*> (fx.getOwnerTrack()); }
    /** The master's chain: every track summed runs through it, then the master level. */
    juce::Array<CDEffect*> masterChain() { return chainIn (editPtr->getMasterPluginList()); }
    static bool onMaster (CDEffect& fx) { return fx.getOwnerTrack() == nullptr; }
    /** The chain an effect is in (its track's or the master's). */
    static juce::Array<CDEffect*> chainOf (CDEffect& fx)
    {
        if (auto* t = fx.getOwnerTrack()) return chainIn (t->pluginList);   // a track's or a folder's (bus)
        return chainIn (fx.edit.getMasterPluginList());
    }
    CDEffect* addMasterEffect (const juce::String& kind, int position = -1)
    {
        return addEffectIn (editPtr->getMasterPluginList(), *editPtr, kind, position, findMeterTap());   // the meters stay last
    }
    MeterTap* findMeterTap()
    {
        for (auto* p : editPtr->getMasterPluginList().getPlugins()) if (auto* m = dynamic_cast<MeterTap*> (p)) return m;
        return nullptr;
    }
    /** The mastering page's meters: at the very end of the master's chain (put there, or moved back there). */
    MeterTap* meterTap()
    {
        auto& list = editPtr->getMasterPluginList();
        auto* m = findMeterTap();
        if (m == nullptr)
        {
            auto p = editPtr->getPluginCache().createNewPlugin (MeterTap::xmlTypeName, {});
            if (p == nullptr) return nullptr;
            list.insertPlugin (p, -1, nullptr);
            return dynamic_cast<MeterTap*> (p.get());
        }
        auto all = list.getPlugins();
        if (all.getLast() != m)
        {   // something went after it: back to the end
            te::Plugin::Ptr keep (m);
            m->removeFromParent();
            list.insertPlugin (keep, -1, nullptr);
        }
        return m;
    }
    /** The master level (dB), undoable. */
    void setMasterVolumeDb (double db)
    {
        if (auto vp = editPtr->getMasterVolumePlugin())
        {
            const float v = (float) juce::jlimit (-60.0, 6.0, db);
            vp->state.setProperty (te::IDs::volume, te::decibelsToVolumeFaderPosition (v), &editPtr->getUndoManager());
            vp->setVolumeDb (v);
        }
    }
    double masterVolumeDb() const
    {
        if (auto vp = editPtr->getMasterVolumePlugin())
            return te::volumeFaderPositionToDB ((float) vp->state.getProperty (te::IDs::volume, te::decibelsToVolumeFaderPosition (0.0f)));
        return 0.0;
    }
    /** Adds an effect to the track's chain at `position` (0 = first; -1 = last). Returns it, or nullptr for an unknown kind. */
    static CDEffect* addEffect (te::AudioTrack& t, const juce::String& kind, int position = -1)
    {
        return addEffectIn (t.pluginList, t.edit, kind, position, t.getVolumePlugin());
    }
    static CDEffect* addEffectIn (te::PluginList& list, te::Edit& edit, const juce::String& kind, int position, te::Plugin* before)
    {
        const EffectType* type = nullptr;
        auto k = kind.equalsIgnoreCase ("rider") || kind.equalsIgnoreCase ("level rider") || kind.equalsIgnoreCase ("flatliner") ? juce::String ("leveler") : kind;   // its old name, or the plugin's
        if (k.equalsIgnoreCase ("dead air") || k.equalsIgnoreCase ("dead-air") || k.equalsIgnoreCase ("buzzkill") || k.equalsIgnoreCase ("Dead Air (gate)")) k = "deadair";
        if (k.equalsIgnoreCase ("Flatliner (leveler)")) k = "leveler";   // the names before "what it does (its name)"
        if (k.equalsIgnoreCase ("cutthroat") || k.equalsIgnoreCase ("Cutthroat (clipper)")) k = "clipper";
        if (k.equalsIgnoreCase ("Dominatrix (glue)")) k = "dominatrix";
        for (auto& et : effectTypes()) if (k.equalsIgnoreCase (et.kind) || k.equalsIgnoreCase (et.display)) type = &et;
        if (type == nullptr) return nullptr;
        auto existing = chainIn (list);
        int index;
        if (position >= 0 && position < existing.size()) index = list.indexOf (existing[position]);
        else if (before != nullptr) index = list.indexOf (before);   // after the others, before level and pan
        else index = -1;
        auto plugin = edit.getPluginCache().createNewPlugin (type->xml, {});
        if (plugin == nullptr) return nullptr;
        list.insertPlugin (plugin, index, nullptr);
        if (auto* sa = dynamic_cast<SaturationEffect*> (plugin.get())) sa->startNew();   // a new one: Tape, 6 dB, as loud as it went in
        return dynamic_cast<CDEffect*> (plugin.get());
    }
    static void removeEffect (CDEffect& fx) { fx.deleteFromParent(); }
    /** Who an effect belongs to, for remembering removals: a track's id, "folder:<name>" for a bus (its id changes when
        the folders are made again), or "master". */
    static juce::String ownerKeyOf (CDEffect& fx)
    {
        if (auto* f = busOf (fx)) return "folder:" + f->getName();
        if (auto* t = fx.getOwnerTrack()) return t->itemID.toString();
        return "master";
    }
    /** Removed on purpose (by you, or by Claude with your OK): remembered, so REFINE doesn't put it back. Anything that
        goes missing any other way (a bug, a crash) isn't remembered, and REFINE puts it back. Undone with the removal. */
    static inline const juce::Identifier removedId { "CDREMOVED" };
    static void removeOnPurpose (CDEffect& fx)
    {
        auto& e = fx.edit;
        auto* um = &e.getUndoManager();
        auto list = e.state.getOrCreateChildWithName (removedId, nullptr);
        const auto owner = ownerKeyOf (fx);
        const juce::String kind (fx.kind());
        if (! list.getChildWithProperty ("key", owner + "|" + kind).isValid())
        {
            juce::ValueTree r ("REMOVED");
            r.setProperty ("key", owner + "|" + kind, nullptr);
            list.appendChild (r, um);
        }
        fx.deleteFromParent();
    }
    bool removedOnPurpose (const juce::String& ownerKey, const juce::String& kind) const
    {
        return editPtr->state.getChildWithName (removedId).getChildWithProperty ("key", ownerKey + "|" + kind).isValid();
    }
    /** Added back (by anyone): no longer remembered as removed. */
    static void clearRemoved (CDEffect& fx)
    {
        auto list = fx.edit.state.getChildWithName (removedId);
        auto r = list.getChildWithProperty ("key", ownerKeyOf (fx) + "|" + juce::String (fx.kind()));
        if (r.isValid()) list.removeChild (r, &fx.edit.getUndoManager());
    }
    /** What a keyed effect listens to (nullptr: nothing / itself). One undo step. */
    static void setKey (CDEffect& fx, te::AudioTrack* key)
    {
        auto* um = fx.getUndoManager();
        auto wires = fx.state.getChildWithName (te::IDs::SIDECHAINCONNECTIONS);
        if (wires.isValid()) fx.state.removeChild (wires, um);
        if (key == nullptr || key == fx.getOwnerTrack())
        {
            fx.state.removeProperty (te::IDs::sidechainSourceID, um);
            return;
        }
        fx.setSidechainSourceID (key->itemID);
        // the key's left and right both feed the effect's key input
        fx.makeConnection (0, 0, um); fx.makeConnection (1, 1, um);
        fx.makeConnection (2, 2, um); fx.makeConnection (3, 2, um);
    }
    static te::AudioTrack* keyOf (CDEffect& fx)
    {
        if (! fx.keyed() || ! fx.getSidechainSourceID().isValid()) return nullptr;
        return dynamic_cast<te::AudioTrack*> (te::findTrackForID (fx.edit, fx.getSidechainSourceID()));
    }
    /** The tracks the effects on a track (and on its folders) listen to, and what those listen to; muted while this
        lives, quietly: not an undo step, and as they were afterwards. */
    struct KeysUnheard
    {
        juce::Array<te::AudioTrack*> tracks;
        std::vector<std::pair<juce::ValueTree, juce::var>> were;
        explicit KeysUnheard (te::AudioTrack& t)
        {
            auto add = [&] (te::Track& x)
            {
                for (auto* fx : chainIn (x.pluginList))
                    if (fx->isEnabled())
                        if (auto* k = keyOf (*fx); k != nullptr && k != &t) tracks.addIfNotAlreadyThere (k);
            };
            add (t);
            for (auto* f = t.getParentFolderTrack(); f != nullptr; f = f->getParentFolderTrack()) add (*f);
            for (int i = 0; i < tracks.size(); ++i) add (*tracks[i]);   // (grows as it goes)
            for (auto* k : tracks)
                if (! k->isMuted (false))
                {
                    were.push_back ({ k->state, k->state.getProperty (te::IDs::mute) });
                    k->state.setProperty (te::IDs::mute, true, nullptr);
                }
        }
        ~KeysUnheard()
        {
            for (auto& [s, v] : were) { auto st = s; if (v.isVoid()) st.removeProperty (te::IDs::mute, nullptr); else st.setProperty (te::IDs::mute, v, nullptr); }
        }
        KeysUnheard (const KeysUnheard&) = delete;
    };
    static void moveEffect (CDEffect& fx, int position)
    {
        auto c = chainOf (fx);
        if (! c.contains (&fx)) return;
        position = juce::jlimit (0, c.size() - 1, position);
        auto parent = fx.state.getParent();
        const int to = parent.indexOf (c[position]->state);
        parent.moveChild (parent.indexOf (fx.state), to, &fx.edit.getUndoManager());
    }
    /** The longest ring-out of any effect that's heard (reverb, delay): the render goes on that long. */
    double tailSeconds()
    {
        double tail = 0;
        for (auto* t : tracks())
            for (auto* fx : chain (*t))
                if (fx->isEnabled()) tail = juce::jmax (tail, fx->tailSeconds());
        for (auto* f : folders())
            for (auto* fx : busChain (*f))
                if (fx->isEnabled()) tail = juce::jmax (tail, fx->tailSeconds());
        for (auto* fx : masterChain()) if (fx->isEnabled()) tail = juce::jmax (tail, fx->tailSeconds());
        return tail;
    }
    /** How long a render goes on after the last clip ends: the effects' ring-out, or the song's tail setting if that's
        longer (silence after the song, so its last chord and echoes fade away). */
    double renderTail() { return juce::jmax (tailSeconds(), songTail()); }

    //==============================================================================
    // Lead-in and tail: silence before and after the song
    static inline const juce::Identifier tailId { "cdTail" };
    /** Seconds of silence after the song's last note (at least; effect tails may ring longer). */
    double songTail() const { return (double) editPtr->state.getProperty (tailId, 0.0); }
    void setSongTail (double s) { editPtr->state.setProperty (tailId, juce::jlimit (0.0, 30.0, s), &editPtr->getUndoManager()); }
    /** Where the first clip starts: the silence before the song. */
    double leadIn()
    {
        double first = -1;
        for (auto* t : tracks())
            for (auto* c : t->getClips())
            {
                const double a = c->getPosition().getStart().inSeconds();
                first = first < 0 ? a : juce::jmin (first, a);
            }
        return juce::jmax (0.0, first);
    }
    /** Sets the silence before the song: every clip moves by the same amount (so nothing goes out of sync), and the
        song's sections, markers, notes, loop and every effect that works on part of a track move with them. */
    double setLeadIn (double wanted)
    {
        if (tracks().isEmpty()) return 0.0;
        const double by = juce::jlimit (0.0, 30.0, wanted) - leadIn();
        if (std::abs (by) < 0.0005) return 0.0;
        shiftSong (by);
        return by;
    }
    void shiftSong (double by)
    {
        auto& um = editPtr->getUndoManager();
        auto move = [by] (double t) { return juce::jmax (0.0, t + by); };
        for (auto* t : tracks())
            for (auto* c : t->getClips())
                c->setStart (te::TimePosition::fromSeconds (move (c->getPosition().getStart().inSeconds())), false, true);
        for (auto sec : sectionsTree())
        {
            sec.setProperty ("start", move ((double) sec["start"]), &um);
            sec.setProperty ("end", move ((double) sec["end"]), &um);
        }
        for (auto m : markersTree()) m.setProperty ("time", move ((double) m["time"]), &um);
        for (auto n : notesTree())
        {
            n.setProperty ("start", move ((double) n["start"]), &um);
            n.setProperty ("end", move ((double) n["end"]), &um);
        }
        auto shiftParts = [&move] (CDEffect& fx)
        {
            auto r = fx.sections();
            if (r.empty()) return;
            for (auto& x : r) x = { move (x.getStart()), move (x.getEnd()) };
            fx.setSections (r);
        };
        for (auto* t : tracks()) for (auto* fx : chain (*t)) { shiftParts (*fx); fx->shiftTimes (by); }
        for (auto* f : folders()) for (auto* fx : busChain (*f)) shiftParts (*fx);
        for (auto* fx : masterChain()) shiftParts (*fx);
        auto lp = loop();
        if (lp.second > lp.first) setLoop (move (lp.first), move (lp.second));
        if (by > 0) editPtr->getTransport().setPosition (te::TimePosition::fromSeconds (move (editPtr->getTransport().getPosition().inSeconds())));
    }
    bool undo() { const bool ok = editPtr->getUndoManager().undo(); syncFromState(); return ok; }
    bool redo() { const bool ok = editPtr->getUndoManager().redo(); syncFromState(); return ok; }

    /** Heard in the mix: not muted (nor its folder), and soloed (itself or its folder) if anything is. */
    static bool heard (te::AudioTrack& t, bool anySolo)
    {
        bool muted = t.isMuted (false), solo = t.isSolo (false);
        for (auto* f = t.getParentFolderTrack(); f != nullptr; f = f->getParentFolderTrack()) { muted = muted || f->isMuted (false); solo = solo || f->isSolo (false); }
        return ! muted && (! anySolo || solo);
    }
    bool anySolo()
    {
        for (auto* t : tracks()) if (t->isSolo (false)) return true;
        for (auto* f : folders()) if (f->isSolo (false)) return true;
        return false;
    }
    static void setMute (te::AudioTrack& t, bool on) { t.state.setProperty (te::IDs::mute, on, &t.edit.getUndoManager()); }
    static void setSolo (te::AudioTrack& t, bool on) { t.state.setProperty (te::IDs::solo, on, &t.edit.getUndoManager()); }

    static void moveClip (te::Clip& c, te::TimePosition newStart)
    {
        c.setStart (newStart < 0s ? te::TimePosition() : newStart, false, true);
    }

    /** Where the clip's sound starts and ends (seconds from the clip's start), above -60 dBFS; {-1, -1} if silent or
        unreadable. Reads only as far as it needs from each end. */
    static std::pair<double, double> soundBounds (te::Clip& c)
    {
        auto* w = dynamic_cast<te::WaveAudioClip*> (&c);
        if (w == nullptr) return { -1, -1 };
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd { fm.createReaderFor (w->getOriginalFile()) };
        if (rd == nullptr) return { -1, -1 };
        const auto pos = c.getPosition();
        const double sr = rd->sampleRate;
        const auto from = (juce::int64) std::llround (pos.getOffset().inSeconds() * sr);
        const auto len = juce::jmin ((juce::int64) std::llround (pos.getLength().inSeconds() * sr), rd->lengthInSamples - from);
        if (len <= 0) return { -1, -1 };
        const float thr = juce::Decibels::decibelsToGain (-60.0f);
        const int block = juce::jmax (1, (int) (sr * 0.05));
        juce::AudioBuffer<float> b ((int) rd->numChannels, block);
        auto loudAt = [&] (juce::int64 p, int n, bool fromEnd) -> int
        {   // the first (or last) sample in this block over the threshold, or -1
            rd->read (&b, 0, n, from + p, true, true);
            for (int k = 0; k < n; ++k)
            {
                const int i = fromEnd ? n - 1 - k : k;
                for (int ch = 0; ch < b.getNumChannels(); ++ch) if (std::abs (b.getSample (ch, i)) > thr) return i;
            }
            return -1;
        };
        double first = -1, last = -1;
        for (juce::int64 p = 0; p < len && first < 0; p += block)
        {
            const int n = (int) juce::jmin ((juce::int64) block, len - p);
            if (const int i = loudAt (p, n, false); i >= 0) first = (double) (p + i) / sr;
        }
        if (first < 0) return { -1, -1 };
        for (juce::int64 e = len; e > 0 && last < 0; e -= block)
        {
            const auto p = juce::jmax ((juce::int64) 0, e - block);
            if (const int i = loudAt (p, (int) (e - p), true); i >= 0) last = (double) (p + i + 1) / sr;
        }
        return { first, last };
    }
    /** Before a fade: the silence at that end of the clip is trimmed off (non-destructively; the file is untouched), so a
        fade in starts where the sound starts and a fade out ends where it ends. A stem that's silent for its first seconds
        would otherwise spend most of its fade on nothing. Keeps 10 ms. True if it trimmed. */
    static bool trimSilenceFor (te::Clip& c, bool head, bool tail)
    {
        const auto [first, last] = soundBounds (c);
        if (first < 0) return false;
        bool did = false;
        const auto pos = c.getPosition();
        if (tail && pos.getLength().inSeconds() - last > 0.05)
        {
            c.setEnd (pos.getStart() + te::TimeDuration::fromSeconds (last + 0.01), true);
            did = true;
        }
        if (head && first > 0.05)
        {
            c.setStart (c.getPosition().getStart() + te::TimeDuration::fromSeconds (first - 0.01), true, false);
            did = true;
        }
        return did;
    }

    /** A clip's fades (seconds; < 0 leaves one as it is). They can't overlap: together they fit in the clip. */
    static void setFades (te::Clip& c, double in, double out)
    {
        auto* a = dynamic_cast<te::AudioClipBase*> (&c);
        if (a == nullptr) return;
        const double len = c.getPosition().getLength().inSeconds();
        if (in >= 0)  a->setFadeIn (te::TimeDuration::fromSeconds (juce::jlimit (0.0, len - a->getFadeOut().inSeconds(), in)));
        if (out >= 0) a->setFadeOut (te::TimeDuration::fromSeconds (juce::jlimit (0.0, len - a->getFadeIn().inSeconds(), out)));
    }
    static double fadeIn (const te::Clip& c)  { auto* a = dynamic_cast<const te::AudioClipBase*> (&c); return a ? a->getFadeIn().inSeconds() : 0.0; }
    static double fadeOut (const te::Clip& c) { auto* a = dynamic_cast<const te::AudioClipBase*> (&c); return a ? a->getFadeOut().inSeconds() : 0.0; }
    /** Fade shapes by name: linear, fast (rises or falls quickly at first), slow, s-curve. */
    static juce::StringArray fadeShapes() { return { "linear", "fast", "slow", "s-curve" }; }
    static juce::String fadeShapeName (te::AudioFadeCurve::Type t) { return fadeShapes()[juce::jlimit (0, 3, (int) t - 1)]; }
    static te::AudioFadeCurve::Type fadeShape (const juce::String& n)
    {
        const int i = fadeShapes().indexOf (n.toLowerCase());
        return i < 0 ? te::AudioFadeCurve::linear : (te::AudioFadeCurve::Type) (i + 1);
    }

    /** The places a dragged clip snaps to: 0:00, the playhead, and every other clip's start and end. */
    juce::Array<te::TimePosition> snapPoints (const te::Clip* except)
    {
        juce::Array<te::TimePosition> pts { 0s, transport().getPosition() };
        for (auto* t : tracks())
            for (auto* c : t->getClips())
                if (c != except)
                {
                    pts.add (c->getPosition().getStart());
                    pts.add (c->getPosition().getEnd());
                }
        return pts;
    }

    te::TimeDuration length()
    {
        te::TimePosition end = 0s;
        for (auto* t : tracks())
            for (auto* c : t->getClips())
                end = juce::jmax (end, c->getPosition().getEnd());
        return te::toDuration (end);
    }

    //==============================================================================
    /** How loud a track's stems are as printed: RMS over the parts that play (silence left out) and the peak, in dBFS. */
    struct StemLevel { double rmsDb = -100, peakDb = -100; bool ok = false; };
    static StemLevel stemLevel (te::AudioTrack& t)
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        double activeSum = 0; juce::int64 activeN = 0; float peak = 0;
        for (auto* c : t.getClips())
            if (auto* w = dynamic_cast<te::WaveAudioClip*> (c))
                if (std::unique_ptr<juce::AudioFormatReader> rd { fm.createReaderFor (w->getOriginalFile()) })
                {
                    auto pos = c->getPosition();
                    const auto from = (juce::int64) std::llround (pos.getOffset().inSeconds() * rd->sampleRate);
                    const auto len = juce::jmin ((juce::int64) std::llround (pos.getLength().inSeconds() * rd->sampleRate), rd->lengthInSamples - from);
                    const int block = juce::jmax (1, (int) (rd->sampleRate * 0.1));   // 100 ms
                    const int chans = (int) juce::jmin (2u, rd->numChannels);
                    juce::AudioBuffer<float> b ((int) rd->numChannels, block);
                    for (juce::int64 p = 0; p < len; p += block)
                    {
                        const int n = (int) juce::jmin ((juce::int64) block, len - p);
                        rd->read (&b, 0, n, from + p, true, true);
                        double ms = 0;
                        for (int ch = 0; ch < chans; ++ch)
                        {
                            auto* d = b.getReadPointer (ch);
                            for (int i = 0; i < n; ++i) { ms += (double) d[i] * d[i]; peak = juce::jmax (peak, std::abs (d[i])); }
                        }
                        ms /= (double) (n * chans);
                        if (ms > 1.0e-6) { activeSum += ms * n; activeN += n; }   // quieter than -60 dBFS counts as silence
                    }
                }
        StemLevel l;
        if (activeN == 0) return l;
        l.ok = true;
        l.rmsDb = 10.0 * std::log10 (activeSum / (double) activeN);
        l.peakDb = juce::Decibels::gainToDecibels (peak, -100.0f);
        return l;
    }
    /** A track's stems as they sit on the timeline, summed to mono at `rate`, from `start` for `length` seconds. */
    static std::vector<float> stemMono (te::AudioTrack& t, double start, double length, double rate)
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::vector<float> out ((size_t) juce::jmax (0.0, length * rate), 0.0f);
        for (auto* c : t.getClips())
            if (auto* w = dynamic_cast<te::WaveAudioClip*> (c))
                if (std::unique_ptr<juce::AudioFormatReader> rd { fm.createReaderFor (w->getOriginalFile()) })
                {
                    if (std::abs (rd->sampleRate - rate) > 1.0) continue;   // stems at another rate aren't compared
                    auto pos = c->getPosition();
                    const double cs = pos.getStart().inSeconds(), ce = pos.getEnd().inSeconds();
                    const double from = juce::jmax (start, cs), to = juce::jmin (start + length, ce);
                    if (to <= from) continue;
                    const int n = (int) ((to - from) * rate);
                    juce::AudioBuffer<float> b ((int) rd->numChannels, n);
                    rd->read (&b, 0, n, (juce::int64) std::llround ((pos.getOffset().inSeconds() + from - cs) * rate), true, true);
                    const auto at = (size_t) std::llround ((from - start) * rate);
                    // the clip's fades, as they're heard (so a stage measures a faded part as faded)
                    const double fi = w->getFadeIn().inSeconds(), fo = w->getFadeOut().inSeconds();
                    const auto ti = w->getFadeInType(), to2 = w->getFadeOutType();
                    for (int i = 0; i < n && at + (size_t) i < out.size(); ++i)
                    {
                        const double t = from + i / rate;
                        float g = 1.0f;
                        if (fi > 0 && t - cs < fi) g *= te::AudioFadeCurve::alphaToGainForType (ti, (float) ((t - cs) / fi));
                        if (fo > 0 && ce - t < fo) g *= te::AudioFadeCurve::alphaToGainForType (to2, (float) ((ce - t) / fo));
                        float sum = 0;
                        for (int ch = 0; ch < b.getNumChannels(); ++ch) sum += b.getSample (ch, i);
                        out[at + (size_t) i] += g * sum / (float) b.getNumChannels();
                    }
                }
        return out;
    }
    static double stemRate (te::AudioTrack& t)
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        for (auto* c : t.getClips())
            if (auto* w = dynamic_cast<te::WaveAudioClip*> (c))
                if (std::unique_ptr<juce::AudioFormatReader> rd { fm.createReaderFor (w->getOriginalFile()) }) return rd->sampleRate;
        return 0;
    }
    static CDEffect* firstOfKind (te::AudioTrack& t, const char* kind)
    {
        for (auto* fx : chain (t)) if (juce::String (fx->kind()) == kind) return fx;
        return nullptr;
    }

    /** The track's input trim, if it has one (always first in the chain). */
    static CDEffect* trimOf (te::AudioTrack& t)
    {
        for (auto* fx : chain (t)) if (juce::String (fx->kind()) == "trim") return fx;
        return nullptr;
    }

    //==============================================================================
    /** Renders the whole session as you'd hear it (faders, pans, mutes and solos) to a WAV. Blocking.
        24-bit by default; 32 gives float, which never clips. */
    bool renderMix (const juce::File& out, int bitDepth = 24, juce::Range<double> range = {}, double sampleRate = 0.0, bool dither = false)
    {
        transport().stop (false, false);
        auto len = length();
        if (len <= 0s) return false;
        const OfflineRender rendering;
        te::Renderer::Parameters p (*editPtr);   // every track, each with its own mute and solo
        p.tracksToDo = te::toBitSet (te::getAllTracks (*editPtr));
        p.destFile = out;
        p.audioFormat = engine.getAudioFileFormatManager().getWavFormat();
        p.bitDepth = bitDepth;
        p.sampleRateForAudio = sampleRate > 0 ? sampleRate : sessionRate();
        p.ditheringEnabled = dither && bitDepth < 32;
        p.blockSizeForAudio = renderBlock;   // the same on every computer, whatever the audio device's buffer
        p.time = { 0s, te::toPosition (len) + te::TimeDuration::fromSeconds (renderTail()) };   // reverb and echo tails ring out
        if (range.getLength() > 0)   // just part of it (measuring)
            p.time = { te::TimePosition::fromSeconds (range.getStart()), te::TimePosition::fromSeconds (juce::jmin (range.getEnd(), len.inSeconds() + renderTail())) };
        p.usePlugins = true;
        p.useMasterPlugins = true;
        p.canRenderInMono = false;
        out.deleteFile();
        trace ("render mix");
        const bool ok = te::Renderer::renderToFile ("Mix", p) == out && out.existsAsFile();
        trace ("rendered mix");
        return ok && ! RenderControl::stop.load();
    }

    //==============================================================================
    // The changes (Crucible's and Claude's), each with its reason (kept for this sitting; not saved in the file)
    juce::Array<Change> changes;
    int stageBefore = 0;        // the last change before the latest MIX, REFINE or MASTER started, and which it was
    juce::String stageName;
    std::function<void()> onChangesChanged;
    /** While above 0, changes are marked as Claude's (see ClaudeAtWork). */
    int claudeAtWork = 0;
    struct ClaudeAtWork { Session& s; explicit ClaudeAtWork (Session& x) : s (x) { ++s.claudeAtWork; } ~ClaudeAtWork() { --s.claudeAtWork; } };
    int addChange (const juce::String& what, const juce::String& reason, const juce::var& inverse)
    {
        Change c; c.id = ++lastChangeId; c.what = what; c.reason = reason; c.inverse = inverse; c.when = juce::Time::getCurrentTime();
        c.byClaude = claudeAtWork > 0;
        changes.add (c);
        if (onChangesChanged) onChangesChanged();
        return c.id;
    }
    Change* findChange (int id) { for (auto& c : changes) if (c.id == id) return &c; return nullptr; }
    int pendingChanges() const { int n = 0; for (auto& c : changes) if (c.status == Change::pending) ++n; return n; }

    //==============================================================================
    // Reference songs: kept with the session, never in the mix
    static inline const juce::Identifier refsId { "CDREFERENCES" }, refId { "REF" }, fileId { "file" }, activeId { "active" };
    juce::Array<juce::File> references()
    {
        juce::Array<juce::File> out;
        for (auto r : editPtr->state.getChildWithName (refsId)) out.add (resolve (r[fileId].toString()));
        return out;
    }
    juce::File activeReference()
    {
        auto refs = editPtr->state.getChildWithName (refsId);
        for (auto r : refs) if ((bool) r[activeId]) return resolve (r[fileId].toString());
        return refs.getNumChildren() > 0 ? resolve (refs.getChild (0)[fileId].toString()) : juce::File();
    }
    bool addReference (const juce::File& given)
    {
        if (! isAudioFile (given) || ! given.existsAsFile()) return false;
        auto f = bringIn (given, "References");
        auto refs = editPtr->state.getOrCreateChildWithName (refsId, nullptr);
        for (auto r : refs) if (resolve (r[fileId].toString()) == f) { setActiveReference (f); return true; }
        noteMixedToward();
        juce::ValueTree r (refId);
        r.setProperty (fileId, storedPath (f), nullptr);
        refs.appendChild (r, nullptr);
        setActiveReference (f);
        return true;
    }
    void removeReference (const juce::File& f)
    {
        noteMixedToward();
        auto refs = editPtr->state.getChildWithName (refsId);
        for (int i = refs.getNumChildren(); --i >= 0;)
            if (resolve (refs.getChild (i)[fileId].toString()) == f) refs.removeChild (i, nullptr);
    }
    /** The reference the mix was made toward (stored path; empty before a mix). */
    static inline const juce::Identifier mixedTowardId { "cdMixedToward" };
    /** The sound the mix aims at: 0 the reference song, 1 to 3 a sound profile (picked before MIX). */
    static inline const juce::Identifier soundId { "cdSound" };
    int sound() const { return juce::jlimit (0, (int) soundProfiles().size(), (int) editPtr->state.getProperty (soundId, 0)); }
    juce::String soundName() const { return sound() == 0 ? juce::String() : juce::String (soundProfiles()[(size_t) (sound() - 1)].name); }
    /** byItself: Crucible's own pick (the best fit), which gives way to a later best fit; the user's never does. */
    void setSound (int i, bool byItself = false)
    {
        editPtr->state.setProperty (soundAutoId, byItself, nullptr);
        if (i == sound() && editPtr->state.hasProperty (soundId)) return;
        noteMixedToward();
        editPtr->state.setProperty (soundId, juce::jlimit (0, (int) soundProfiles().size(), i), nullptr);
    }
    static inline const juce::Identifier soundAutoId { "cdSoundAuto" }, bestFitId { "cdBestFit" }, bestWhyId { "cdBestFitWhy" };
    /** Nobody has said what to mix toward yet: no reference song and no sound the user picked. */
    bool soundOpen()
    {
        if (editPtr->state["cdStage"].toString().isNotEmpty()) return false;
        if ((bool) editPtr->state[soundAutoId]) return true;
        return sound() == 0 && references().isEmpty();
    }
    /** The sound that suits these stems best (0: not worked out yet), and why. */
    int bestFit() const { return juce::jlimit (0, (int) soundProfiles().size(), (int) editPtr->state.getProperty (bestFitId, 0)); }
    juce::String bestFitWhy() const { return editPtr->state[bestWhyId].toString(); }
    void setBestFit (int i, const juce::String& why)
    {
        editPtr->state.setProperty (bestFitId, i, nullptr);
        editPtr->state.setProperty (bestWhyId, why, nullptr);
        if (i > 0 && soundOpen()) setSound (i, true);
    }
    juce::String referenceKey()
    {
        if (sound() > 0) return "Sound/" + soundName();
        auto f = activeReference(); return f == juce::File() ? juce::String() : storedPath (f); }
    /** A session mixed before this was kept: the reference it has now is the one it was mixed toward. */
    void noteMixedToward()
    {
        if (editPtr->state["cdStage"].toString().isNotEmpty() && editPtr->state[mixedTowardId].toString().isEmpty())
            if (auto k = referenceKey(); k.isNotEmpty()) editPtr->state.setProperty (mixedTowardId, k, nullptr);
    }
    void setActiveReference (const juce::File& f)
    {
        noteMixedToward();
        if (sound() > 0) editPtr->state.setProperty (soundId, 0, nullptr);   // a song picked or added: the mix aims at it
        editPtr->state.setProperty (soundAutoId, false, nullptr);
        for (auto r : editPtr->state.getChildWithName (refsId)) r.setProperty (activeId, resolve (r[fileId].toString()) == f, nullptr);
    }

    //==============================================================================
    // Mix versions: whole snapshots of the session, kept in it, to compare by ear
    static inline const juce::Identifier versionsId { "CDVERSIONS" }, versionId { "VERSION" }, nameId { "name" }, timeId { "time" };
    juce::StringArray versions()
    {
        juce::StringArray out;
        for (auto v : editPtr->state.getChildWithName (versionsId)) out.add (v[nameId].toString());
        return out;
    }
    juce::String currentVersion() const { return current; }
    /** Saves the session as it is now under `name` (replacing a version of that name). */
    void saveVersion (const juce::String& name, bool makeCurrent = true)
    {
        editPtr->flushState();
        auto snap = editPtr->state.createCopy();
        snap.removeChild (snap.getChildWithName (versionsId), nullptr);
        auto vs = editPtr->state.getOrCreateChildWithName (versionsId, nullptr);
        for (int i = vs.getNumChildren(); --i >= 0;) if (vs.getChild (i)[nameId].toString() == name) vs.removeChild (i, nullptr);
        juce::ValueTree v (versionId);
        v.setProperty (nameId, name, nullptr);
        v.setProperty (timeId, juce::Time::getCurrentTime().toISO8601 (true), nullptr);
        v.appendChild (snap, nullptr);
        vs.appendChild (v, nullptr);
        if (makeCurrent) current = name;
    }
    /** Switches the session to a saved version (the versions themselves stay). */
    bool loadVersion (const juce::String& name)
    {
        auto vs = editPtr->state.getChildWithName (versionsId);
        auto v = vs.getChildWithProperty (nameId, name);
        if (! v.isValid() || v.getNumChildren() == 0) return false;
        auto state = v.getChild (0).createCopy();
        state.appendChild (vs.createCopy(), nullptr);
        auto keepFile = sessionFile;
        auto keepChanges = changes;
        auto loaded = loadState (state);
        if (loaded == nullptr) return false;
        stopAndRelease();
        editPtr = std::move (loaded);
        sessionFile = keepFile;
        current = name;
        afterLoad();
        changes = keepChanges;
        return true;
    }
    void deleteVersion (const juce::String& name)
    {
        auto vs = editPtr->state.getChildWithName (versionsId);
        for (int i = vs.getNumChildren(); --i >= 0;) if (vs.getChild (i)[nameId].toString() == name) vs.removeChild (i, nullptr);
        if (current == name) current = {};
    }

    //==============================================================================
    /** One track alone, through its chain, level and pan (for measuring what each track adds). */
    bool renderTrack (te::AudioTrack& t, const juce::File& out, int bitDepth = 32, juce::Range<double> range = {}, bool withMaster = true,
                      bool withKeys = true)
    {
        transport().stop (false, false);
        auto len = length();
        if (len <= 0s) return false;
        const OfflineRender rendering;
        te::Renderer::Parameters p (*editPtr);
        juce::BigInteger which; which.setBit (t.getIndexInEditTrackList());
        for (auto* f = t.getParentFolderTrack(); f != nullptr; f = f->getParentFolderTrack()) which.setBit (f->getIndexInEditTrackList());   // its folder's submix
        // What its effects listen to comes along unheard (muted, a track still feeds the effects keyed to it). Without it
        // the bass didn't duck under the kick nor the guitars dip for the voice when a track was rendered alone, so
        // exported stems didn't add up to the mix (until 1.0.9). Not for MIX's own listening (withKeys false): tried
        // 2026-12-24, it made each listen longer and the mixes no closer ("Im Alright" 0.1 dB further off, "Boss Fight"
        // the same, the test band 2.5 -> 4.6 dB): the passes already measure the whole mix with the keys at work.
        std::unique_ptr<KeysUnheard> keys;
        if (withKeys)
        {
            keys = std::make_unique<KeysUnheard> (t);
            for (auto* k : keys->tracks) which.setBit (k->getIndexInEditTrackList());
        }
        p.tracksToDo = which;
        p.destFile = out;
        p.audioFormat = engine.getAudioFileFormatManager().getWavFormat();
        p.bitDepth = bitDepth;
        p.sampleRateForAudio = sessionRate();
        p.blockSizeForAudio = renderBlock;   // the same on every computer, whatever the audio device's buffer
        p.time = { 0s, te::toPosition (len) + te::TimeDuration::fromSeconds (renderTail()) };
        if (range.getLength() > 0)   // just part of it (measuring)
            p.time = { te::TimePosition::fromSeconds (range.getStart()), te::TimePosition::fromSeconds (juce::jmin (range.getEnd(), len.inSeconds() + renderTail())) };
        p.usePlugins = true;
        p.useMasterPlugins = withMaster;   // without: a stem, as the track goes into the master
        p.canRenderInMono = false;
        out.deleteFile();
        trace ("render track " + t.getName());
        const bool ok = te::Renderer::renderToFile ("Track", p) == out && out.existsAsFile();
        trace ("rendered track");
        return ok && ! RenderControl::stop.load();
    }

    /** Every render works in blocks this long: a small device buffer would only slow it down, and the same session
        comes out the same on any computer. */
    static constexpr int renderBlock = 1024;
    /** The rate the session plays and renders at (the audio device's). */
    double sessionRate() const
    {
        // the stems' own rate (the one most of them have): nothing is converted on the way through, whatever the
        // sound card happens to be set to. No stems yet: the audio device's.
        std::map<int, int> count;
        for (auto* t : te::getAudioTracks (*editPtr))
            for (auto* c : t->getClips())
                if (auto* w = dynamic_cast<te::AudioClipBase*> (c))
                    if (const double r = w->getAudioFile().getSampleRate(); r >= 8000.0) ++count[juce::roundToInt (r)];
        int best = 0, most = 0;
        for (auto& [r, n] : count) if (n > most || (n == most && r > best)) { best = r; most = n; }
        if (best > 0) return (double) best;
        const double sr = engine.getDeviceManager().getSampleRate();
        return sr > 0 ? sr : 44100.0;
    }
    /** Every clip is converted with the engine's best method (sinc) whenever its rate isn't the one being played or
        rendered at; the engine's own default (Lagrange) loses some top end. No undo step. */
    void bestConversion()
    {
        const auto best = juce::VariantConverter<te::ResamplingQuality>::toVar (te::ResamplingQuality::sincBest);
        for (auto* t : te::getAudioTracks (*editPtr))
            for (auto* c : t->getClips())
                if (auto* w = dynamic_cast<te::AudioClipBase*> (c))
                    if (w->getResamplingQuality() != te::ResamplingQuality::sincBest)
                        w->state.setProperty (te::IDs::resamplingQuality, best, nullptr);
    }
    static juce::Colour trackColour (int i)
    {
        static const juce::uint32 cols[] { 0xff2ee6c5, 0xff33b8ff, 0xff8f5bff, 0xffe04fd2, 0xfff6bb45, 0xff4a7dff, 0xff38e08c, 0xffff5470 };
        return juce::Colour (cols[(size_t) juce::jmax (0, i) % std::size (cols)]);
    }

private:
    void stopAndRelease()
    {
        if (editPtr == nullptr) return;
        editPtr->getTransport().stop (false, true);
        if (onEditAboutToChange) onEditAboutToChange();
    }
    void afterLoad()
    {
        editPtr->playInStopEnabled = true;
        // FX tracks from before the new orange get it (only those still in the old FX colours)
        {
            const juce::Colour was (oldFxColour);
            for (auto* t : tracks())
                if (role (*t) == "FX")
                {
                    const auto c = t->getColour();
                    if (c == was || c == was.brighter (0.25f) || c == was.darker (0.25f))
                        t->state.setProperty (te::IDs::colour, roleColour ("FX", t->getIndexInEditTrackList()).toString(), nullptr);   // no undo step
                }
        }
        bestConversion();
        editPtr->getTransport().ensureContextAllocated();
        if (onEditChanged) onEditChanged();
    }

    static inline const juce::Identifier savedFolderId { "cdProjectFolder" };
    /** A project opened from somewhere else than it was saved (the folder moved): its stems move with it. */
    void relocate()
    {
        if (! isProject()) return;
        const juce::File was (editPtr->state[savedFolderId].toString()), now = projectFolder();
        if (was == juce::File() || was == now) return;
        for (auto* t : tracks())
            for (auto* c : t->getClips())
                if (auto* w = dynamic_cast<te::WaveAudioClip*> (c))
                {
                    auto src = juce::File (w->getSourceFileReference().source.get());
                    if (src.isAChildOf (was))
                        w->getSourceFileReference().setToFile (now.getChildFile (src.getRelativePathFrom (was)), te::SourceFileReference::PathStyle::alwaysAbsolute, false);
                }
        editPtr->state.setProperty (savedFolderId, now.getFullPathName(), nullptr);
        editPtr->getUndoManager().clearUndoHistory();
    }
    /** A path kept in the session: relative inside a project, absolute otherwise. */
    juce::String storedPath (const juce::File& f) const
    {
        return isProject() && f.isAChildOf (projectFolder()) ? f.getRelativePathFrom (projectFolder()) : f.getFullPathName();
    }
    juce::File resolve (const juce::String& p) const
    {
        if (juce::File::isAbsolutePath (p)) return juce::File (p);
        return projectFolder() != juce::File() ? projectFolder().getChildFile (p) : juce::File::getCurrentWorkingDirectory().getChildFile (p);
    }
    static juce::File makeProjectFolder (const juce::File& location, const juce::String& name)
    {
        auto clean = juce::File::createLegalFileName (name.trim());
        if (clean.isEmpty()) clean = "Untitled";
        if (! location.createDirectory()) return {};
        auto folder = location.getChildFile (clean);
        for (int n = 2; folder.exists(); ++n) folder = location.getChildFile (clean + " " + juce::String (n));
        if (! folder.createDirectory()) return {};
        for (auto sub : { "Audio", "References", "Bounces" }) folder.getChildFile (sub).createDirectory();
        return folder;
    }

    std::unique_ptr<te::Edit> loadState (const juce::ValueTree& state)
    {
        te::Edit::Options o { engine, state, te::ProjectItemID::createNewID (te::ProjectID {}) };
        o.numAudioTracks = 0;
        auto f = sessionFile;
        if (f != juce::File()) o.editFileRetriever = [f] { return f; };
        return te::Edit::createEdit (std::move (o));
    }

    te::Engine& engine;
    std::unique_ptr<te::Edit> editPtr;
    juce::File sessionFile;
    juce::String current;
    int lastChangeId = 0;
    juce::int64 lastAutosaveHash = 0;
};
} // namespace cdd

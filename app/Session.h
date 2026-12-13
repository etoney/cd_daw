#pragma once
// A session: the stems, their tracks and where each one starts. Built on a Tracktion Engine Edit.
// No window code here, so the tests (and later Overlord) use exactly what the app uses.
#include <juce_audio_utils/juce_audio_utils.h>
#include <tracktion_engine/tracktion_engine.h>
#include "Effects.h"

namespace cdd
{
namespace te = tracktion;
using namespace std::literals;

inline const juce::String sessionExtension = ".cdsession";

inline bool isAudioFile (const juce::File& f)
{
    return f.hasFileExtension ("wav;aif;aiff;flac;mp3;ogg;caf;m4a");
}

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

/** Runs engine jobs (like a mix export) to the end, right where they're asked for. */
struct DawUIBehaviour : public te::UIBehaviour
{
    void runTaskWithProgressBar (te::ThreadPoolJobWithProgress& t) override
    {
        while (t.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain) {}
    }
};

/** The engine the app and the tests use. */
inline std::unique_ptr<te::Engine> makeEngine (const juce::String& name)
{
    auto e = std::make_unique<te::Engine> (name, std::make_unique<DawUIBehaviour>(), nullptr);
    registerEffects (*e);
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

class Session
{
public:
    explicit Session (te::Engine& e) : engine (e) { newSession(); }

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
        changes.clear();
        editPtr = te::Edit::createSingleTrackEdit (engine);   // a fresh Edit with no file yet
        for (auto* t : te::getAudioTracks (*editPtr))          // start empty: tracks come with the stems
            editPtr->deleteTrack (t);
        afterLoad();
    }

    bool open (const juce::File& f)
    {
        if (! f.existsAsFile()) return false;
        auto loaded = te::loadEditFromFile (engine, f);
        if (loaded == nullptr) return false;
        stopAndRelease();
        editPtr = std::move (loaded);
        sessionFile = f;
        current = {};
        changes.clear();
        afterLoad();
        return true;
    }

    bool saveAs (const juce::File& f)
    {
        auto target = f.withFileExtension (sessionExtension);
        editPtr->flushState();
        auto xml = editPtr->state.createXml();
        if (xml == nullptr || ! xml->writeTo (target)) return false;
        sessionFile = target;
        return true;
    }
    bool save() { return sessionFile != juce::File() && saveAs (sessionFile); }

    //==============================================================================
    juce::Array<te::AudioTrack*> tracks() const { return te::getAudioTracks (*editPtr); }

    /** Each file on a new track, starting at `start` (stems: 0:00). Returns the new clips. */
    juce::Array<te::WaveAudioClip*> addStems (const juce::Array<juce::File>& files, te::TimePosition start = 0s)
    {
        juce::Array<te::WaveAudioClip*> made;
        for (auto& f : files)
        {
            te::AudioFile af (engine, f);
            if (! af.isValid()) continue;
            auto all = tracks();
            auto* track = editPtr->insertNewAudioTrack (te::TrackInsertPoint (nullptr, all.isEmpty() ? nullptr : all.getLast()), nullptr).get();
            if (track == nullptr) continue;
            track->setName (f.getFileNameWithoutExtension());
            track->setColour (trackColour (tracks().size() - 1));
            track->state.setProperty (roleId, guessRole (f.getFileNameWithoutExtension()), nullptr);
            if (auto* c = addClip (*track, f, start)) made.add (c);
        }
        return made;
    }

    /** One file onto an existing track at a time. */
    te::WaveAudioClip* addClip (te::AudioTrack& track, const juce::File& f, te::TimePosition start)
    {
        te::AudioFile af (engine, f);
        if (! af.isValid()) return nullptr;
        auto len = te::TimeDuration::fromSeconds (af.getLength());
        auto clip = track.insertWaveClip (f.getFileNameWithoutExtension(), f, { { start, start + len }, {} }, false);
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
    }

    //==============================================================================
    // What's on the track, and its chain of effects (before its level and pan)
    static inline const juce::Identifier roleId { "cdRole" };
    static juce::String role (te::AudioTrack& t)
    {
        auto r = t.state.getProperty (roleId).toString();
        return r.isNotEmpty() ? r : guessRole (t.getName());
    }
    static void setRole (te::AudioTrack& t, const juce::String& r) { t.state.setProperty (roleId, r, &t.edit.getUndoManager()); }

    static juce::Array<CDEffect*> chain (te::AudioTrack& t)
    {
        juce::Array<CDEffect*> out;
        for (auto* p : t.pluginList.getPlugins())
            if (auto* fx = dynamic_cast<CDEffect*> (p)) out.add (fx);
        return out;
    }
    /** Adds an effect to the track's chain at `position` (0 = first; -1 = last). Returns it, or nullptr for an unknown kind. */
    static CDEffect* addEffect (te::AudioTrack& t, const juce::String& kind, int position = -1)
    {
        const EffectType* type = nullptr;
        for (auto& et : effectTypes()) if (kind.equalsIgnoreCase (et.kind) || kind.equalsIgnoreCase (et.display)) type = &et;
        if (type == nullptr) return nullptr;
        auto existing = chain (t);
        int index;
        if (position >= 0 && position < existing.size()) index = t.pluginList.indexOf (existing[position]);
        else if (auto* vp = t.getVolumePlugin()) index = t.pluginList.indexOf (vp);   // after the others, before level and pan
        else index = -1;
        auto plugin = t.edit.getPluginCache().createNewPlugin (type->xml, {});
        if (plugin == nullptr) return nullptr;
        t.pluginList.insertPlugin (plugin, index, nullptr);
        return dynamic_cast<CDEffect*> (plugin.get());
    }
    static void removeEffect (CDEffect& fx) { fx.deleteFromParent(); }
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
    static void moveEffect (te::AudioTrack& t, CDEffect& fx, int position)
    {
        auto c = chain (t);
        if (! c.contains (&fx)) return;
        position = juce::jlimit (0, c.size() - 1, position);
        auto parent = fx.state.getParent();
        const int to = parent.indexOf (c[position]->state);
        parent.moveChild (parent.indexOf (fx.state), to, &t.edit.getUndoManager());
    }
    /** The longest ring-out of any effect that's heard (reverb, delay): the render goes on that long. */
    double tailSeconds()
    {
        double tail = 0;
        for (auto* t : tracks())
            for (auto* fx : chain (*t))
                if (fx->isEnabled()) tail = juce::jmax (tail, fx->tailSeconds());
        return tail;
    }
    bool undo() { const bool ok = editPtr->getUndoManager().undo(); syncFromState(); return ok; }
    bool redo() { const bool ok = editPtr->getUndoManager().redo(); syncFromState(); return ok; }

    static void setMute (te::AudioTrack& t, bool on) { t.state.setProperty (te::IDs::mute, on, &t.edit.getUndoManager()); }
    static void setSolo (te::AudioTrack& t, bool on) { t.state.setProperty (te::IDs::solo, on, &t.edit.getUndoManager()); }

    static void moveClip (te::Clip& c, te::TimePosition newStart)
    {
        c.setStart (newStart < 0s ? te::TimePosition() : newStart, false, true);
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
    /** Renders the whole session as you'd hear it (faders, pans, mutes and solos) to a WAV. Blocking.
        24-bit by default; 32 gives float, which never clips. */
    bool renderMix (const juce::File& out, int bitDepth = 24)
    {
        transport().stop (false, false);
        auto len = length();
        if (len <= 0s) return false;
        te::Renderer::Parameters p (*editPtr);   // every track, each with its own mute and solo
        p.tracksToDo = te::toBitSet (te::getAllTracks (*editPtr));
        p.destFile = out;
        p.audioFormat = engine.getAudioFileFormatManager().getWavFormat();
        p.bitDepth = bitDepth;
        const double sr = engine.getDeviceManager().getSampleRate();
        p.sampleRateForAudio = sr > 0 ? sr : 44100.0;
        p.blockSizeForAudio = juce::jmax (64, engine.getDeviceManager().getBlockSize());
        p.time = { 0s, te::toPosition (len) + te::TimeDuration::fromSeconds (tailSeconds()) };   // reverb and echo tails ring out
        p.usePlugins = true;
        p.useMasterPlugins = true;
        p.canRenderInMono = false;
        out.deleteFile();
        return te::Renderer::renderToFile ("Mix", p) == out && out.existsAsFile();
    }

    //==============================================================================
    // Claude's changes, each with its reason (kept for this sitting; not saved in the file)
    juce::Array<Change> changes;
    std::function<void()> onChangesChanged;
    int addChange (const juce::String& what, const juce::String& reason, const juce::var& inverse)
    {
        Change c; c.id = ++lastChangeId; c.what = what; c.reason = reason; c.inverse = inverse; c.when = juce::Time::getCurrentTime();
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
        for (auto r : editPtr->state.getChildWithName (refsId)) out.add (juce::File (r[fileId].toString()));
        return out;
    }
    juce::File activeReference()
    {
        auto refs = editPtr->state.getChildWithName (refsId);
        for (auto r : refs) if ((bool) r[activeId]) return juce::File (r[fileId].toString());
        return refs.getNumChildren() > 0 ? juce::File (refs.getChild (0)[fileId].toString()) : juce::File();
    }
    bool addReference (const juce::File& f)
    {
        if (! isAudioFile (f) || ! f.existsAsFile()) return false;
        auto refs = editPtr->state.getOrCreateChildWithName (refsId, nullptr);
        for (auto r : refs) if (juce::File (r[fileId].toString()) == f) { setActiveReference (f); return true; }
        juce::ValueTree r (refId);
        r.setProperty (fileId, f.getFullPathName(), nullptr);
        refs.appendChild (r, nullptr);
        setActiveReference (f);
        return true;
    }
    void removeReference (const juce::File& f)
    {
        auto refs = editPtr->state.getChildWithName (refsId);
        for (int i = refs.getNumChildren(); --i >= 0;)
            if (juce::File (refs.getChild (i)[fileId].toString()) == f) refs.removeChild (i, nullptr);
    }
    void setActiveReference (const juce::File& f)
    {
        for (auto r : editPtr->state.getChildWithName (refsId)) r.setProperty (activeId, juce::File (r[fileId].toString()) == f, nullptr);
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
    void saveVersion (const juce::String& name)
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
        current = name;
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
    bool renderTrack (te::AudioTrack& t, const juce::File& out, int bitDepth = 32)
    {
        transport().stop (false, false);
        auto len = length();
        if (len <= 0s) return false;
        te::Renderer::Parameters p (*editPtr);
        juce::BigInteger which; which.setBit (t.getIndexInEditTrackList());
        p.tracksToDo = which;
        p.destFile = out;
        p.audioFormat = engine.getAudioFileFormatManager().getWavFormat();
        p.bitDepth = bitDepth;
        const double sr = engine.getDeviceManager().getSampleRate();
        p.sampleRateForAudio = sr > 0 ? sr : 44100.0;
        p.blockSizeForAudio = juce::jmax (64, engine.getDeviceManager().getBlockSize());
        p.time = { 0s, te::toPosition (len) + te::TimeDuration::fromSeconds (tailSeconds()) };
        p.usePlugins = true;
        p.useMasterPlugins = true;
        p.canRenderInMono = false;
        out.deleteFile();
        return te::Renderer::renderToFile ("Track", p) == out && out.existsAsFile();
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
        editPtr->getTransport().ensureContextAllocated();
        if (onEditChanged) onEditChanged();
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
};
} // namespace cdd

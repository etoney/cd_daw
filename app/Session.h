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

    te::Engine& engine;
    std::unique_ptr<te::Edit> editPtr;
    juce::File sessionFile;
};
} // namespace cdd

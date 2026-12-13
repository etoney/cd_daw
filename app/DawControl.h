#pragma once
// Everything AI can do in the DAW, as commands with JSON arguments and JSON answers.
// Overlord sends them over Castle Danger Link (see DawLink); the tests call them directly.
// Each command that changes the session is one undo step, so whatever Claude did can be undone.
#include "Session.h"

namespace cdd
{
struct CommandError : public std::runtime_error { using std::runtime_error::runtime_error; };

inline juce::var obj (std::initializer_list<std::pair<const char*, juce::var>> kv)
{
    auto* o = new juce::DynamicObject();
    for (auto& [k, v] : kv) o->setProperty (k, v);
    return juce::var (o);
}
inline double round3 (double v) { return std::round (v * 1000.0) / 1000.0; }

class DawControl
{
public:
    explicit DawControl (Session& s) : session (s) {}

    static juce::StringArray commands()
    {
        return { "session", "new", "open", "save", "add-stems", "add-clip", "move-clip", "nudge-clip", "clip-to-track",
                 "delete-clip", "delete-track", "set-track", "transport", "render", "undo", "redo", "batch",
                 "effect-types", "add-effect", "set-effect", "remove-effect", "move-effect" };
    }

    /** Runs one command. Throws CommandError with a message Claude can act on. */
    juce::var run (const juce::String& command, const juce::var& args)
    {
        if (! commands().contains (command))
            throw CommandError ("unknown command '" + command.toStdString() + "'. Commands: "
                                + commands().joinIntoString (", ").toStdString());
        if (command == "session")   return describe();
        if (command == "effect-types") return describeTypes();
        if (command == "undo")      { auto ok = session.undo(); return obj ({ { "undone", ok }, { "session", describe() } }); }
        if (command == "redo")      { auto ok = session.redo(); return obj ({ { "redone", ok }, { "session", describe() } }); }
        if (command == "transport") return transport (args);
        if (command == "render")    return render (args);
        if (command == "new")       { session.newSession(); return describe(); }
        if (command == "open")
        {
            auto f = fileArg (args, "path");
            if (! session.open (f)) throw CommandError ("couldn't open " + f.getFullPathName().toStdString());
            return describe();
        }
        if (command == "save")
        {
            const auto p = args.getProperty ("path", "").toString();
            const bool ok = p.isNotEmpty() ? session.saveAs (absolute (p)) : session.save();
            if (! ok) throw CommandError (p.isEmpty() && session.file() == juce::File()
                                              ? "the session has no file yet: give a path"
                                              : "couldn't save the session");
            return obj ({ { "path", session.file().getFullPathName() } });
        }

        // everything else changes the session: one undo step each
        auto& um = session.edit().getUndoManager();
        um.beginNewTransaction ("Claude: " + command);
        if (command == "batch")
        {
            auto* steps = args.getProperty ("steps", {}).getArray();
            if (steps == nullptr) throw CommandError ("batch needs steps: [{command, ...args}]");
            juce::Array<juce::var> results;
            for (auto& st : *steps)
            {
                const auto c = st.getProperty ("command", "").toString();
                if (c == "batch" || c == "undo" || c == "redo") throw CommandError ("batch can't contain " + c.toStdString());
                results.add (change (c, st));
            }
            return obj ({ { "results", results }, { "session", describe() } });
        }
        auto r = change (command, args);
        return obj ({ { "result", r }, { "session", describe() } });
    }

    //==============================================================================
    juce::var describe()
    {
        juce::Array<juce::var> tr;
        int n = 0;
        bool anySolo = false;
        for (auto* t : session.tracks()) anySolo = anySolo || t->isSolo (false);
        for (auto* t : session.tracks())
        {
            juce::Array<juce::var> cl;
            for (auto* c : t->getClips())
            {
                auto pos = c->getPosition();
                juce::String file;
                if (auto* w = dynamic_cast<te::WaveAudioClip*> (c)) file = w->getOriginalFile().getFullPathName();
                cl.add (obj ({ { "id", c->itemID.toString() }, { "name", c->getName() }, { "file", file },
                               { "start", round3 (pos.getStart().inSeconds()) }, { "end", round3 (pos.getEnd().inSeconds()) },
                               { "length", round3 (pos.getLength().inSeconds()) }, { "offset", round3 (pos.getOffset().inSeconds()) } }));
            }
            tr.add (obj ({ { "number", ++n }, { "id", t->itemID.toString() }, { "name", t->getName() },
                           { "volume_db", round3 (Session::volumeDb (*t)) }, { "pan", round3 (Session::pan (*t)) },
                           { "mute", t->isMuted (false) }, { "solo", t->isSolo (false) },
                           { "heard", ! t->isMuted (false) && (! anySolo || t->isSolo (false)) },
                           { "role", Session::role (*t) },
                           { "chain", describeChain (*t) },
                           { "clips", cl } }));
        }
        auto& tp = session.transport();
        return obj ({ { "app", "Castle Danger DAW" }, { "version", CD_DAW_VERSION },
                      { "file", session.file().getFullPathName() }, { "saved", ! session.edit().hasChangedSinceSaved() },
                      { "length", round3 (session.length().inSeconds()) },
                      { "playhead", round3 (tp.getPosition().inSeconds()) }, { "playing", tp.isPlaying() },
                      { "sample_rate", session.edit().engine.getDeviceManager().getSampleRate() },
                      { "tracks", tr } });
    }

    static juce::var describeEffect (CDEffect& fx, int number)
    {
        auto* settings = new juce::DynamicObject();
        auto& defs = fx.getParamDefs();
        for (int i = 0; i < (int) defs.size(); ++i)
            if (juce::String (defs[(size_t) i].id) != "mix") settings->setProperty (defs[(size_t) i].id, round3 (fx.stored (i)));
        return obj ({ { "number", number }, { "id", fx.itemID.toString() }, { "type", juce::String (fx.kind()) },
                      { "on", fx.isEnabled() }, { "mix", round3 (fx.stored (fx.indexOf ("mix"))) }, { "settings", juce::var (settings) } });
    }
    static juce::var describeChain (te::AudioTrack& t)
    {
        juce::Array<juce::var> out;
        int n = 0;
        for (auto* fx : Session::chain (t)) out.add (describeEffect (*fx, ++n));
        return out;
    }
    juce::var describeTypes()
    {
        // the settings of each type, read from a real one (made and dropped, outside the undo history)
        juce::Array<juce::var> out;
        for (auto& et : effectTypes())
        {
            auto plugin = session.edit().getPluginCache().createNewPlugin (et.xml, {});
            auto* fx = dynamic_cast<CDEffect*> (plugin.get());
            if (fx == nullptr) continue;
            juce::Array<juce::var> ps;
            for (auto& d : fx->getParamDefs())
                ps.add (obj ({ { "name", juce::String (d.id) }, { "label", juce::String (d.name) }, { "min", d.min }, { "max", d.max },
                               { "default", d.def }, { "unit", juce::String (d.unit) } }));
            out.add (obj ({ { "type", juce::String (et.kind) }, { "label", juce::String (et.display) }, { "settings", ps } }));
        }
        return obj ({ { "types", out }, { "roles", juce::var (trackRoles()) },
                      { "note", "Every effect has mix (0 = dry .. 1 = all effect). Effects run in chain order, before the track's level and pan." } });
    }

private:
    juce::var change (const juce::String& command, const juce::var& a)
    {
        if (command == "add-effect")
        {
            auto& t = track (a);
            const auto type = a.getProperty ("type", "").toString();
            auto* fx = Session::addEffect (t, type, a.hasProperty ("position") ? (int) a["position"] - 1 : -1);
            if (fx == nullptr)
            {
                juce::StringArray kinds; for (auto& et : effectTypes()) kinds.add (et.kind);
                throw CommandError ("no effect type '" + type.toStdString() + "'. Types: " + kinds.joinIntoString (", ").toStdString());
            }
            applyEffectSettings (*fx, a);
            return describeEffect (*fx, Session::chain (t).indexOf (fx) + 1);
        }
        if (command == "set-effect")
        {
            auto& t = track (a);
            auto& fx = effect (t, a);
            applyEffectSettings (fx, a);
            return describeEffect (fx, Session::chain (t).indexOf (&fx) + 1);
        }
        if (command == "remove-effect")
        {
            auto& t = track (a);
            auto& fx = effect (t, a);
            const juce::String k (fx.kind());
            Session::removeEffect (fx);
            return obj ({ { "removed", k }, { "track", t.getName() } });
        }
        if (command == "move-effect")
        {
            auto& t = track (a);
            auto& fx = effect (t, a);
            if (! a.hasProperty ("position")) throw CommandError ("move-effect needs position (1 = first in the chain)");
            Session::moveEffect (t, fx, (int) a["position"] - 1);
            return describeChain (t);
        }
        if (command == "add-stems")
        {
            juce::StringArray paths;
            if (auto* arr = a.getProperty ("paths", {}).getArray())
                for (auto& p : *arr) paths.add (absolute (p.toString()).getFullPathName());
            else if (a.hasProperty ("path")) paths.add (absolute (a["path"].toString()).getFullPathName());
            auto files = audioFilesIn (paths);
            if (files.isEmpty()) throw CommandError ("no audio files there (WAV, AIFF, FLAC, MP3, OGG, or a folder of them)");
            auto made = session.addStems (files, te::TimePosition::fromSeconds (seconds (a, "start", 0.0)));
            juce::Array<juce::var> ids;
            for (auto* c : made) ids.add (c->itemID.toString());
            return obj ({ { "added", made.size() }, { "clips", ids } });
        }
        if (command == "add-clip")
        {
            auto& t = track (a);
            auto f = fileArg (a, "path");
            auto* c = session.addClip (t, f, te::TimePosition::fromSeconds (seconds (a, "start", 0.0)));
            if (c == nullptr) throw CommandError ("couldn't read " + f.getFullPathName().toStdString() + " as audio");
            return obj ({ { "clip", c->itemID.toString() } });
        }
        if (command == "move-clip")
        {
            auto& c = clip (a);
            if (! a.hasProperty ("start")) throw CommandError ("move-clip needs start (seconds)");
            Session::moveClip (c, te::TimePosition::fromSeconds (seconds (a, "start", 0.0)));
            return clipInfo (c);
        }
        if (command == "nudge-clip")
        {
            auto& c = clip (a);
            const double by = a.getProperty ("ms", 0.0).operator double() / 1000.0 + a.getProperty ("seconds", 0.0).operator double();
            Session::moveClip (c, te::TimePosition::fromSeconds (c.getPosition().getStart().inSeconds() + by));
            return clipInfo (c);
        }
        if (command == "clip-to-track")
        {
            auto& c = clip (a);
            auto& t = track (a);
            if (! c.moveTo (t) && c.getClipTrack() != &t) throw CommandError ("couldn't move the clip to that track");
            return clipInfo (c);
        }
        if (command == "delete-clip")
        {
            auto& c = clip (a);
            const auto name = c.getName();
            c.removeFromParent();
            return obj ({ { "deleted", name } });
        }
        if (command == "delete-track")
        {
            auto& t = track (a);
            const auto name = t.getName();
            session.edit().deleteTrack (&t);
            return obj ({ { "deleted", name } });
        }
        if (command == "set-track")
        {
            auto& t = track (a);
            if (a.hasProperty ("volume_db")) Session::setVolumeDb (t, (double) a["volume_db"]);
            if (a.hasProperty ("change_db")) Session::setVolumeDb (t, Session::volumeDb (t) + (double) a["change_db"]);
            if (a.hasProperty ("pan")) Session::setPan (t, (double) a["pan"]);
            if (a.hasProperty ("mute")) Session::setMute (t, (bool) a["mute"]);
            if (a.hasProperty ("solo")) Session::setSolo (t, (bool) a["solo"]);
            if (a.hasProperty ("name")) t.setName (a["name"].toString());
            if (a.hasProperty ("role"))
            {
                auto r = a["role"].toString();
                int i = trackRoles().indexOf (r, true);
                if (i < 0) throw CommandError ("role is one of: " + trackRoles().joinIntoString (", ").toStdString());
                Session::setRole (t, trackRoles()[i]);
            }
            return obj ({ { "track", t.getName() }, { "volume_db", round3 (Session::volumeDb (t)) },
                          { "pan", round3 (Session::pan (t)) }, { "mute", t.isMuted (false) }, { "solo", t.isSolo (false) },
                          { "role", Session::role (t) } });
        }
        throw CommandError ("'" + command.toStdString() + "' can't be used here");
    }

    juce::var transport (const juce::var& a)
    {
        auto& tp = session.transport();
        const auto action = a.getProperty ("action", "").toString();
        if (a.hasProperty ("position")) tp.setPosition (te::TimePosition::fromSeconds (juce::jmax (0.0, (double) a["position"])));
        if (action == "play")      tp.play (false);
        else if (action == "stop") tp.stop (false, false);
        else if (action == "start") { tp.stop (false, false); tp.setPosition (0s); }
        else if (action.isNotEmpty() && action != "position")
            throw CommandError ("transport action is play, stop, start or position");
        return obj ({ { "playing", tp.isPlaying() }, { "playhead", round3 (tp.getPosition().inSeconds()) } });
    }

    juce::var render (const juce::var& a)
    {
        if (session.tracks().isEmpty()) throw CommandError ("the session is empty: add stems first");
        juce::File out;
        if (a.getProperty ("path", "").toString().isNotEmpty()) out = absolute (a["path"].toString()).withFileExtension (".wav");
        else
        {
            auto dir = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Overlord").getChildFile ("Bounces");
            dir.createDirectory();
            auto base = session.file() != juce::File() ? session.file().getFileNameWithoutExtension() : juce::String ("Mix");
            out = dir.getNonexistentChildFile (base + " " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H%M%S"), ".wav", false);
        }
        const int bits = (int) a.getProperty ("bits", 24);
        if (bits != 16 && bits != 24 && bits != 32) throw CommandError ("bits is 16, 24 or 32 (float)");
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        if (! session.renderMix (out, bits)) throw CommandError ("the render failed (" + out.getFullPathName().toStdString() + ")");
        const double took = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;

        // quick numbers; Overlord measures properly from the file
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        float peak = 0; double rmsSum = 0; juce::int64 n = 0;
        if (std::unique_ptr<juce::AudioFormatReader> rd { fm.createReaderFor (out) })
        {
            juce::AudioBuffer<float> b ((int) rd->numChannels, 65536);
            for (juce::int64 pos = 0; pos < rd->lengthInSamples; pos += b.getNumSamples())
            {
                const int len = (int) juce::jmin ((juce::int64) b.getNumSamples(), rd->lengthInSamples - pos);
                rd->read (&b, 0, len, pos, true, true);
                for (int ch = 0; ch < b.getNumChannels(); ++ch)
                {
                    peak = juce::jmax (peak, b.getMagnitude (ch, 0, len));
                    auto* d = b.getReadPointer (ch);
                    for (int i = 0; i < len; ++i) rmsSum += (double) d[i] * d[i];
                }
                n += (juce::int64) len * b.getNumChannels();
            }
        }
        const auto db = [] (double v) { return v > 0 ? round3 (20.0 * std::log10 (v)) : -200.0; };
        return obj ({ { "path", out.getFullPathName() }, { "seconds", round3 (session.length().inSeconds()) },
                      { "render_seconds", round3 (took) }, { "bits", bits },
                      { "peak_db", db (peak) }, { "rms_db", db (n > 0 ? std::sqrt (rmsSum / (double) n) : 0.0) } });
    }

    //==============================================================================
    /** A track: its number (1 = top), its id, or its name (exact, then a part of it). */
    te::AudioTrack& track (const juce::var& a)
    {
        const auto v = a.getProperty ("track", {});
        auto all = session.tracks();
        if (v.isInt() || v.isInt64() || v.isDouble())
        {
            const int i = (int) v;
            if (juce::isPositiveAndNotGreaterThan (i, all.size()) && i > 0) return *all[i - 1];
            throw CommandError ("there's no track " + std::to_string (i) + " (there are " + std::to_string (all.size()) + ")");
        }
        const auto s = v.toString().trim();
        if (s.isEmpty()) throw CommandError ("say which track (its number, name or id)");
        for (auto* t : all) if (t->itemID.toString() == s) return *t;
        for (auto* t : all) if (t->getName().equalsIgnoreCase (s)) return *t;
        juce::Array<te::AudioTrack*> part;
        for (auto* t : all) if (t->getName().containsIgnoreCase (s)) part.add (t);
        if (part.size() == 1) return *part[0];
        if (s.containsOnly ("0123456789")) return track (obj ({ { "track", s.getIntValue() } }));
        throw CommandError (part.isEmpty() ? "no track called '" + s.toStdString() + "'"
                                           : "'" + s.toStdString() + "' matches more than one track: say which");
    }

    /** A clip: its id, or its name (the file name, unless renamed), or a track's only clip. */
    te::Clip& clip (const juce::var& a)
    {
        const auto s = a.getProperty ("clip", "").toString().trim();
        if (s.isEmpty() && a.hasProperty ("track"))
        {
            auto& t = track (a);
            if (t.getClips().size() == 1) return *t.getClips()[0];
            throw CommandError ("track '" + t.getName().toStdString() + "' has " + std::to_string (t.getClips().size()) + " clips: say which (clip id or name)");
        }
        if (s.isEmpty()) throw CommandError ("say which clip (its id or name)");
        if (auto* c = te::findClipForID (session.edit(), te::EditItemID::fromString (s))) return *c;
        juce::Array<te::Clip*> hits;
        for (auto* t : session.tracks()) for (auto* c : t->getClips()) if (c->getName().equalsIgnoreCase (s)) hits.add (c);
        if (hits.isEmpty())
            for (auto* t : session.tracks()) for (auto* c : t->getClips()) if (c->getName().containsIgnoreCase (s)) hits.add (c);
        if (hits.size() == 1) return *hits[0];
        throw CommandError (hits.isEmpty() ? "no clip called '" + s.toStdString() + "'"
                                           : "'" + s.toStdString() + "' matches more than one clip: use its id");
    }

    /** An effect in a track's chain: its number (1 = first), its id, or its type if there's only one of it. */
    CDEffect& effect (te::AudioTrack& t, const juce::var& a)
    {
        auto c = Session::chain (t);
        const auto v = a.getProperty ("effect", {});
        if (c.isEmpty()) throw CommandError ("track '" + t.getName().toStdString() + "' has no effects");
        if (v.isInt() || v.isInt64() || v.isDouble())
        {
            const int i = (int) v;
            if (i >= 1 && i <= c.size()) return *c[i - 1];
            throw CommandError ("there's no effect " + std::to_string (i) + " on '" + t.getName().toStdString() + "' (it has " + std::to_string (c.size()) + ")");
        }
        const auto s = v.toString().trim();
        if (s.isEmpty())
        {
            if (c.size() == 1) return *c[0];
            throw CommandError ("say which effect (its number in the chain, its type, or its id)");
        }
        for (auto* fx : c) if (fx->itemID.toString() == s) return *fx;
        juce::Array<CDEffect*> same;
        for (auto* fx : c) if (s.equalsIgnoreCase (fx->kind()) || s.equalsIgnoreCase (fx->getName())) same.add (fx);
        if (same.size() == 1) return *same[0];
        if (s.containsOnly ("0123456789")) return effect (t, obj ({ { "effect", s.getIntValue() } }));
        throw CommandError (same.isEmpty() ? "no " + s.toStdString() + " on '" + t.getName().toStdString() + "'"
                                           : "there's more than one " + s.toStdString() + " on '" + t.getName().toStdString() + "': use its number");
    }
    static void applyEffectSettings (CDEffect& fx, const juce::var& a)
    {
        if (auto* o = a.getProperty ("settings", {}).getDynamicObject())
            for (auto& nv : o->getProperties())
            {
                const int i = fx.indexOf (nv.name.toString());
                if (i < 0)
                {
                    juce::StringArray names; for (auto& d : fx.getParamDefs()) names.add (d.id);
                    throw CommandError (std::string (fx.kind()) + " has no setting '" + nv.name.toString().toStdString()
                                        + "'. Settings: " + names.joinIntoString (", ").toStdString());
                }
                fx.set (i, (float) (double) nv.value);
            }
        if (a.hasProperty ("mix")) fx.set (fx.indexOf ("mix"), (float) (double) a["mix"]);
        if (a.hasProperty ("on")) fx.setOn ((bool) a["on"]);
    }

    static juce::var clipInfo (te::Clip& c)
    {
        auto pos = c.getPosition();
        auto* t = dynamic_cast<te::Track*> (c.getClipTrack());
        return obj ({ { "clip", c.itemID.toString() }, { "name", c.getName() }, { "track", t ? t->getName() : juce::String() },
                      { "start", round3 (pos.getStart().inSeconds()) }, { "end", round3 (pos.getEnd().inSeconds()) } });
    }
    static double seconds (const juce::var& a, const char* key, double def)
    {
        return a.hasProperty (key) ? (double) a[key] : def;
    }
    static juce::File absolute (const juce::String& p)
    {
        auto s = p.trim();
        if (s.startsWith ("~")) s = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName() + s.substring (1);
        return juce::File::isAbsolutePath (s) ? juce::File (s) : juce::File::getCurrentWorkingDirectory().getChildFile (s);
    }
    static juce::File fileArg (const juce::var& a, const char* key)
    {
        const auto p = a.getProperty (key, "").toString();
        if (p.isEmpty()) throw CommandError (std::string ("give a ") + key);
        auto f = absolute (p);
        if (! f.exists()) throw CommandError ("there's nothing at " + f.getFullPathName().toStdString());
        return f;
    }

    Session& session;
};
} // namespace cdd

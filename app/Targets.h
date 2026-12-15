#pragma once
// Mastering targets: the loudness, peak and file format a master is made for. Presets for the usual places a song
// goes, and custom ones the user names (kept for every session, in Crucible's settings). Each session keeps which
// targets are ticked for export, and the main one, which MASTER aims at.
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>

namespace cdd
{
struct Target
{
    juce::String id, name;
    double lufs = -9.0, peakDb = -1.0;
    int bits = 24;           // 16 (dithered), 24 or 32 (float)
    double rate = 0.0;       // sample rate; 0 = the session's
    bool preset = true;
    juce::String note;       // why these numbers (presets)

    /** For the file name: "Skin to Skin - Master - Spotify.wav". Only letters, digits, spaces and - _ . */
    juce::String fileTag() const
    {
        juce::String out;
        for (auto c : name) out << (juce::CharacterFunctions::isLetterOrDigit (c) || c == ' ' || c == '-' || c == '_' || c == '.' ? juce::String::charToString (c) : juce::String ("-"));
        return out.trim();
    }
    juce::String describe() const
    {
        return juce::String (lufs, 0) + " LUFS, " + juce::String (peakDb, 1) + " dBTP, " + (bits == 32 ? juce::String ("32-bit float") : juce::String (bits) + "-bit")
               + (rate > 0 ? ", " + juce::String (rate / 1000.0, 1) + " kHz" : juce::String());
    }
    juce::var toVar() const
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("id", id); o->setProperty ("name", name); o->setProperty ("lufs", lufs); o->setProperty ("true_peak_db", peakDb);
        o->setProperty ("bits", bits); o->setProperty ("sample_rate", rate); o->setProperty ("preset", preset);
        if (note.isNotEmpty()) o->setProperty ("note", note);
        return juce::var (o);
    }
};

class Targets
{
public:
    static const juce::Array<Target>& presets()
    {
        static const juce::Array<Target> p = [] { juce::Array<Target> a; for (auto& t : std::initializer_list<Target> {
            { "loud-rock", "Loud rock", -9.0, -1.0, 24, 0.0, true, "Loud and dense, as rock and metal are mastered" },
            { "spotify", "Spotify", -14.0, -1.0, 24, 0.0, true, "Spotify plays songs at -14 LUFS (louder ones are turned down; they ask for -2 dBTP above -14)" },
            { "youtube", "YouTube", -14.0, -1.0, 24, 48000.0, true, "YouTube plays at about -14 LUFS; 48 kHz recommended" },
            { "apple-music", "Apple Music", -16.0, -1.0, 24, 0.0, true, "Sound Check plays at about -16 LUFS; 24-bit for Apple Digital Masters" },
            { "amazon", "Amazon Music", -14.0, -2.0, 24, 0.0, true, "Amazon normalizes to about -14 LUFS; -2 dBTP is safer for its encoding" },
            { "tidal", "Tidal", -14.0, -1.0, 24, 0.0, true, "Tidal normalizes to -14 LUFS" },
            { "deezer", "Deezer", -15.0, -1.0, 24, 0.0, true, "Deezer plays at about -15 LUFS" },
            { "cd", "CD", -9.0, -0.3, 16, 44100.0, true, "16-bit at 44.1 kHz, dithered, for a CD" },
        }) a.add (t); return a; }();
        return p;
    }

    // custom targets, kept in Crucible's settings (every session sees them)
    static juce::Array<Target> custom()
    {
        juce::Array<Target> out;
        if (auto s = openSettings())
            if (auto x = s->getXmlValue ("customTargets"))
                for (auto* e : x->getChildIterator())
                {
                    Target t;
                    t.id = e->getStringAttribute ("id"); t.name = e->getStringAttribute ("name");
                    t.lufs = e->getDoubleAttribute ("lufs", -14.0); t.peakDb = e->getDoubleAttribute ("peak", -1.0);
                    t.bits = e->getIntAttribute ("bits", 24); t.rate = e->getDoubleAttribute ("rate", 0.0); t.preset = false;
                    if (t.id.isNotEmpty() && t.name.isNotEmpty()) out.add (t);
                }
        return out;
    }
    static void saveCustom (const juce::Array<Target>& list)
    {
        juce::XmlElement x ("TARGETS");
        for (auto& t : list)
        {
            auto* e = x.createNewChildElement ("TARGET");
            e->setAttribute ("id", t.id); e->setAttribute ("name", t.name); e->setAttribute ("lufs", t.lufs); e->setAttribute ("peak", t.peakDb);
            e->setAttribute ("bits", t.bits); e->setAttribute ("rate", t.rate);
        }
        if (auto s = openSettings()) { s->setValue ("customTargets", &x); s->save(); }
    }
    /** Adds or replaces a custom target (by id; a new one gets an id from its name). Returns its id. */
    static juce::String putCustom (Target t)
    {
        auto list = custom();
        t.preset = false;
        t.lufs = juce::jlimit (-30.0, -4.0, t.lufs);
        t.peakDb = juce::jlimit (-6.0, 0.0, t.peakDb);
        t.bits = t.bits == 16 || t.bits == 32 ? t.bits : 24;
        if (t.id.isEmpty())
        {
            auto base = "custom-" + t.name.toLowerCase().retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789");
            t.id = base;
            for (int n = 2; find (t.id).id.isNotEmpty(); ++n) t.id = base + "-" + juce::String (n);
        }
        bool replaced = false;
        for (auto& c : list) if (c.id == t.id) { c = t; replaced = true; }
        if (! replaced) list.add (t);
        saveCustom (list);
        return t.id;
    }
    static void removeCustom (const juce::String& id)
    {
        auto list = custom();
        for (int i = list.size(); --i >= 0;) if (list[i].id == id) list.remove (i);
        saveCustom (list);
    }
    static juce::Array<Target> all()
    {
        auto a = presets();
        a.addArray (custom());
        return a;
    }
    /** By id or by name (any case). An empty id when not found. */
    static Target find (const juce::String& idOrName)
    {
        for (auto& t : all()) if (t.id == idOrName || t.name.equalsIgnoreCase (idOrName)) return t;
        return {};
    }

    // the session's choice
    static inline const juce::Identifier tickedId { "cdTargets" }, mainId { "cdMainTarget" };
    static juce::StringArray ticked (const juce::ValueTree& edit)
    {
        auto s = edit[tickedId].toString();
        auto out = juce::StringArray::fromTokens (s, ",", "");
        out.removeEmptyStrings();
        for (int i = out.size(); --i >= 0;) if (find (out[i]).id.isEmpty()) out.remove (i);
        if (! edit.hasProperty (tickedId)) out.add ("loud-rock");
        return out;
    }
    static void setTicked (juce::ValueTree edit, const juce::StringArray& ids, juce::UndoManager* um = nullptr)
    {
        edit.setProperty (tickedId, ids.joinIntoString (","), um);
    }
    static Target main (const juce::ValueTree& edit)
    {
        auto t = find (edit[mainId].toString());
        return t.id.isNotEmpty() ? t : presets()[0];
    }
    static void setMain (juce::ValueTree edit, const juce::String& id, juce::UndoManager* um = nullptr)
    {
        edit.setProperty (mainId, id, um);
        auto t = ticked (edit);
        if (! t.contains (id)) { t.add (id); setTicked (edit, t, um); }
    }

    /** Crucible's settings file, opened for each read or write (nothing kept open past the app's own shutdown). */
    static std::unique_ptr<juce::PropertiesFile> openSettings()
    {
        juce::PropertiesFile::Options o;
        o.applicationName = "CDMC Crucible";
        o.filenameSuffix = ".settings";
        o.folderName = "Castle Danger Music Company";
        o.osxLibrarySubFolder = "Application Support";
        o.millisecondsBeforeSaving = -1;   // saved when asked, never on a timer
        if (auto* testDir = std::getenv ("CDD_SETTINGS_DIR"))   // the tests keep theirs apart
            return std::make_unique<juce::PropertiesFile> (juce::File (testDir).getChildFile ("crucible.settings"), o);
        return std::make_unique<juce::PropertiesFile> (o);
    }
};
} // namespace cdd

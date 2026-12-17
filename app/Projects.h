#pragma once
// The projects list on the Projects screen: every project opened or made here, newest first.
#include <juce_audio_utils/juce_audio_utils.h>

namespace cdd
{
class ProjectList
{
public:
    struct Entry
    {
        juce::File file;
        juce::String name;
        juce::Time modified;
        int tracks = 0;
        juce::File lastExport;
        bool missing = false;
    };

    /** Where the list is kept (CRUCIBLE_PROJECTS_FILE overrides it, for tests). */
    static juce::File listFile()
    {
        if (auto* env = std::getenv ("CRUCIBLE_PROJECTS_FILE")) if (*env) return juce::File (juce::String::fromUTF8 (env));
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                   .getChildFile ("CDMC Crucible").getChildFile ("projects.xml");
    }
    /** Where new projects are offered first. */
    static juce::File defaultLocation()
    {
        auto last = juce::File (load().getStringAttribute ("lastLocation"));
        return last.isDirectory() ? last : juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("CDMC Crucible");
    }
    static void setLastLocation (const juce::File& d)
    {
        auto x = load();
        x.setAttribute ("lastLocation", d.getFullPathName());
        save (x);
    }

    static juce::Array<juce::File> files()
    {
        juce::Array<juce::File> out;
        auto x = load();
        for (auto* e : x.getChildWithTagNameIterator ("PROJECT")) out.add (juce::File (e->getStringAttribute ("path")));
        return out;
    }
    /** Puts a project (or session) at the top of the list. */
    static void add (const juce::File& f)
    {
        if (f == juce::File()) return;
        auto x = load();
        for (auto* e = x.getFirstChildElement(); e != nullptr;)
        {
            auto* next = e->getNextElement();
            if (e->hasTagName ("PROJECT") && juce::File (e->getStringAttribute ("path")) == f) x.removeChildElement (e, true);
            e = next;
        }
        auto* e = new juce::XmlElement ("PROJECT");
        e->setAttribute ("path", f.getFullPathName());
        x.prependChildElement (e);
        save (x);
    }
    /** A project found somewhere else (its folder moved): the list points there, in the same place on the list. */
    static void replace (const juce::File& was, const juce::File& now)
    {
        auto x = load();
        juce::XmlElement* kept = nullptr;
        for (auto* e : x.getChildWithTagNameIterator ("PROJECT"))
            if (juce::File (e->getStringAttribute ("path")) == was) { e->setAttribute ("path", now.getFullPathName()); kept = e; break; }
        if (kept == nullptr) { add (now); return; }
        for (auto* e = x.getFirstChildElement(); e != nullptr;)   // no second entry for it
        {
            auto* next = e->getNextElement();
            if (e != kept && e->hasTagName ("PROJECT") && juce::File (e->getStringAttribute ("path")) == now) x.removeChildElement (e, true);
            e = next;
        }
        save (x);
    }
    /** The session file in a folder the user points at: the same name as before, else the only project file in it. */
    static juce::File projectIn (const juce::File& chosen, const juce::String& name)
    {
        if (chosen.existsAsFile()) return chosen;
        if (! chosen.isDirectory()) return {};
        for (auto ext : { ".crucible", ".cdsession" })
            if (auto f = chosen.getChildFile (name + ext); f.existsAsFile()) return f;
        auto all = chosen.findChildFiles (juce::File::findFiles, false, "*.crucible;*.cdsession");
        return all.size() == 1 ? all[0] : juce::File();
    }
    /** Off the list (the files stay where they are). */
    static void remove (const juce::File& f)
    {
        auto x = load();
        for (auto* e = x.getFirstChildElement(); e != nullptr;)
        {
            auto* next = e->getNextElement();
            if (e->hasTagName ("PROJECT") && juce::File (e->getStringAttribute ("path")) == f) x.removeChildElement (e, true);
            e = next;
        }
        save (x);
    }

    /** The list with what the screen shows for each. */
    static std::vector<Entry> entries()
    {
        std::vector<Entry> out;
        for (auto& f : files()) out.push_back (describe (f));
        return out;
    }
    static Entry describe (const juce::File& f)
    {
        Entry e;
        e.file = f;
        e.name = f.getFileNameWithoutExtension();
        e.missing = ! f.existsAsFile();
        if (e.missing) return e;
        e.modified = f.getLastModificationTime();
        if (auto xml = juce::XmlDocument::parse (f))
            for (auto* t : xml->getChildWithTagNameIterator ("TRACK")) { juce::ignoreUnused (t); ++e.tracks; }
        auto bounces = f.getParentDirectory().getChildFile ("Bounces");
        if (f.hasFileExtension (".crucible") && bounces.isDirectory())
            for (auto& b : bounces.findChildFiles (juce::File::findFiles, false, "*.wav;*.aif;*.aiff;*.flac;*.mp3"))
                if (e.lastExport == juce::File() || b.getLastModificationTime() > e.lastExport.getLastModificationTime()) e.lastExport = b;
        return e;
    }
    /** A project on the list by name (exact, then partial; case ignored) or by path. */
    static juce::File find (const juce::String& nameOrPath)
    {
        if (juce::File::isAbsolutePath (nameOrPath) && juce::File (nameOrPath).existsAsFile()) return juce::File (nameOrPath);
        auto all = files();
        for (auto& f : all) if (f.getFileNameWithoutExtension().equalsIgnoreCase (nameOrPath)) return f;
        for (auto& f : all) if (f.getFileNameWithoutExtension().containsIgnoreCase (nameOrPath)) return f;
        return {};
    }

    /** Crucible's own folder for this user (next to the projects list). */
    static juce::File appFolder() { return listFile().getParentDirectory(); }

private:
    static juce::XmlElement load()
    {
        if (auto x = juce::XmlDocument::parse (listFile())) if (x->hasTagName ("CRUCIBLEPROJECTS")) return *x;
        return juce::XmlElement ("CRUCIBLEPROJECTS");
    }
    static void save (const juce::XmlElement& x)
    {
        listFile().getParentDirectory().createDirectory();
        x.writeTo (listFile());
    }
};

/** Crash protection. While Crucible runs, a note says so (and which session it last auto-saved, and where); a clean
    quit clears it. Found at the next start: the last run ended without quitting (a crash, a power cut), and if its
    auto-save is newer than the session's file, Crucible offers it back. */
struct Recovery
{
    struct Pending { juce::File session, autosave; juce::Time when; bool any() const { return autosave.existsAsFile(); } };
    static juce::File noteFile() { return ProjectList::appFolder().getChildFile ("recovery.xml"); }
    /** Called at start: what the last run left behind, if it didn't quit cleanly (read before markRunning). */
    static Pending pending()
    {
        Pending p;
        auto x = juce::XmlDocument::parse (noteFile());
        if (x == nullptr || ! x->getBoolAttribute ("running")) return p;
        juce::File a (x->getStringAttribute ("autosave")), s (x->getStringAttribute ("session"));
        if (! a.existsAsFile()) return p;
        if (s.existsAsFile() && s.getLastModificationTime() >= a.getLastModificationTime()) return p;   // saved after it: nothing lost
        p.autosave = a; p.session = s; p.when = a.getLastModificationTime();
        return p;
    }
    static void markRunning() { write (true, {}, {}); }
    static void noteAutosave (const juce::File& session, const juce::File& autosave) { write (true, session, autosave); }
    static void markClean() { write (false, {}, {}); }
private:
    static void write (bool running, const juce::File& session, const juce::File& autosave)
    {
        juce::XmlElement x ("CRUCIBLERECOVERY");
        x.setAttribute ("running", running);
        x.setAttribute ("session", session.getFullPathName());
        x.setAttribute ("autosave", autosave.getFullPathName());
        noteFile().getParentDirectory().createDirectory();
        x.writeTo (noteFile());
    }
};
} // namespace cdd

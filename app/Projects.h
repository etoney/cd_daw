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
} // namespace cdd

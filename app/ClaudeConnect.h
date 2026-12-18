#pragma once
// Keeps Crucible connected to the Claude app on Windows.
//
// Claude for Windows from claude.ai installs as a packaged (MSIX) app. Once it has saved its own settings it reads
// them from its package folder (%LOCALAPPDATA%\Packages\Claude_<id>\LocalCache\Roaming\Claude), not from
// %APPDATA%\Claude, where an older Crucible installer (or Crucible installed before Claude) put the "crucible" entry.
// A Claude reinstall can also leave its own copy without it.
//
// At start, Crucible looks at every copy of Claude's settings. If one has the "crucible" entry (so the person chose to
// connect Crucible to Claude when installing) and another existing copy doesn't, the entry is copied in, everything
// else in that file kept, with a copy of the file as it was. If no copy has it (the person left "Connect Crucible to
// the Claude app" unticked, or took it out), nothing is added.
#include <juce_core/juce_core.h>

namespace cdd::claudeconnect
{
    /** Every copy of Claude's settings on this computer that exists (the plain one first). Windows only; empty elsewhere. */
    inline juce::Array<juce::File> settingsFiles()
    {
        juce::Array<juce::File> out;
       #if JUCE_WINDOWS
        const auto appData = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);   // %APPDATA%
        const auto plain = appData.getChildFile ("Claude").getChildFile ("claude_desktop_config.json");
        if (plain.existsAsFile()) out.add (plain);
        const auto local = juce::File (juce::SystemStats::getEnvironmentVariable ("LOCALAPPDATA", {}));
        if (local.isDirectory())
            for (const auto& d : local.getChildFile ("Packages").findChildFiles (juce::File::findDirectories, false, "Claude_*"))
            {
                const auto f = d.getChildFile ("LocalCache").getChildFile ("Roaming").getChildFile ("Claude").getChildFile ("claude_desktop_config.json");
                if (f.existsAsFile()) out.add (f);
            }
       #endif
        return out;
    }

    inline juce::var read (const juce::File& f)
    {
        const auto text = f.loadFileAsString().trim();
        if (text.isEmpty()) return juce::var (new juce::DynamicObject());
        juce::var v;
        if (juce::JSON::parse (text, v).failed() || v.getDynamicObject() == nullptr) return {};   // not valid: leave it alone
        return v;
    }

    /** Copies the "crucible" entry into every file in `files` that lacks it, if any of them has it. Returns the files
        changed. */
    inline juce::Array<juce::File> repair (const juce::Array<juce::File>& files)
    {
        juce::Array<juce::File> changed;
        juce::var entry;
        for (const auto& f : files)
        {
            const auto v = read (f);
            if (auto* o = v.getDynamicObject())
                if (auto* m = o->getProperty ("mcpServers").getDynamicObject())
                    if (m->hasProperty ("crucible")) { entry = m->getProperty ("crucible"); break; }
        }
        if (entry.getDynamicObject() == nullptr) return changed;   // never connected: the person's choice
        for (const auto& f : files)
        {
            auto v = read (f);
            auto* o = v.getDynamicObject();
            if (o == nullptr) continue;   // not valid JSON: left alone
            auto servers = o->getProperty ("mcpServers");
            if (servers.getDynamicObject() == nullptr) { servers = juce::var (new juce::DynamicObject()); o->setProperty ("mcpServers", servers); }
            if (servers.getDynamicObject()->hasProperty ("crucible")) continue;
            const auto backup = f.getSiblingFile (f.getFileName() + ".before-crucible");
            if (! backup.exists()) f.copyFileTo (backup);
            servers.getDynamicObject()->setProperty ("crucible", entry);
            if (f.replaceWithText (juce::JSON::toString (v) + "\n", false, false, "\n")) changed.add (f);
        }
        return changed;
    }
}

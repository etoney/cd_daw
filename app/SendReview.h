#pragma once
// SEND TO CASTLE DANGER on Claude's review: what Claude found, with the mix's numbers, so Crucible can be improved.
// Only when the user presses it, and only after they've seen everything that goes: Claude's words, the version, Mac or
// Windows, the track types with their levels and effects, and the measurements. Never audio, track, song, reference or
// file names, or anything about the person. A track's own name in Claude's words becomes its type ("Bass"); the names of
// the song, the session and the reference are taken out. A comment of the user's own can go with it.
#include "DawControl.h"
#include "NeonTheme.h"

namespace cdd
{
struct SendReview
{
    static inline const char* address = "https://castledangermusic.com/wp-json/cdm-feedback/v1/suggestion";
    static constexpr int maxComment = 1500;

    /** The names that don't leave the computer, longest first, each with what stands in for it. */
    static std::vector<std::pair<juce::String, juce::String>> standIns (Session& session, const juce::var& ses)
    {
        std::vector<std::pair<juce::String, juce::String>> out;
        auto add = [&out] (const juce::String& name, const juce::String& with)
        { if (name.trim().length() >= 3 && ! name.trim().equalsIgnoreCase (with)) out.push_back ({ name.trim(), with }); };
        if (auto* a = ses["tracks"].getArray())
            for (auto& t : *a) add (t["name"].toString(), roleOf (t));
        auto song = [&add] (const juce::String& name, const juce::String& with)
        {   // "Artist - Title" goes whole and in its parts
            add (name, with);
            for (auto& bit : juce::StringArray::fromTokens (name.replace (" - ", "\n"), "\n", "")) if (bit.trim().length() >= 4) add (bit, with);
        };
        for (auto& f : session.references()) song (f.getFileNameWithoutExtension(), "the reference");
        if (session.file() != juce::File()) song (session.file().getFileNameWithoutExtension(), "the song");
        if (session.projectFolder() != juce::File()) song (session.projectFolder().getFileName(), "the song");
        auto sg = session.edit().state.getChildWithName ("CDSUGGEST");
        for (auto s : sg) { add (s["artist"].toString(), "a suggested artist"); add (s["title"].toString(), "a suggested song"); }
        std::stable_sort (out.begin(), out.end(), [] (auto& x, auto& y) { return x.first.length() > y.first.length(); });
        return out;
    }
    /** Whole words only, any case ("Kick" isn't taken out of "Kicking"). */
    static juce::String without (juce::String text, const std::vector<std::pair<juce::String, juce::String>>& names)
    {
        auto wordy = [] (juce::juce_wchar c) { return juce::CharacterFunctions::isLetterOrDigit (c); };
        for (auto& [name, with] : names)
            for (int at = text.indexOfIgnoreCase (name); at >= 0;)
            {
                const int end = at + name.length();
                const bool whole = (at == 0 || ! wordy (text[at - 1]) || ! wordy (name[0]))
                                   && (end >= text.length() || ! wordy (text[end]) || ! wordy (name.getLastCharacter()));
                if (whole) text = text.substring (0, at) + with + text.substring (end);
                at = text.indexOfIgnoreCase (at + (whole ? with.length() : name.length()), name);
            }
        return text;
    }
    static juce::String roleOf (const juce::var& t)
    {
        const auto r = t["role"].toString();
        return r.isEmpty() ? juce::String ("a track") : r;
    }

    /** Everything that's sent about the review on show (void: there's no review). vocals: where they sit now. */
    static juce::var dataFor (Session& session, DawControl& control, const juce::String& vocals)
    {
        auto rv = session.edit().state.getChildWithName ("CDREVIEW");
        if (! rv.isValid()) return {};
        const auto ses = control.run ("session", {});
        const auto names = standIns (session, ses);
        juce::Array<juce::var> findings, tracks;
        for (auto f : rv)
            findings.add (obj ({ { "kind", f["kind"] }, { "track", typeNamed (f["track"].toString(), ses, names) }, { "text", without (f["text"].toString(), names) } }));
        auto chainOf = [] (const juce::var& chain)
        {
            juce::Array<juce::var> fx;
            if (auto* c = chain.getArray())
                for (auto& e : *c)
                {
                    auto* set = new juce::DynamicObject();
                    juce::var settings (set);
                    if (auto* o = e["settings"].getDynamicObject())   // numbers only
                        for (auto& nv : o->getProperties()) if (nv.value.isDouble() || nv.value.isInt() || nv.value.isBool()) set->setProperty (nv.name, nv.value);
                    fx.add (obj ({ { "type", e["type"] }, { "on", e["on"] }, { "mix", e["mix"] }, { "settings", settings } }));
                }
            return juce::var (fx);
        };
        if (auto* a = ses["tracks"].getArray())
            for (auto& t : *a)
                tracks.add (obj ({ { "type", roleOf (t) }, { "volume_db", t["volume_db"] }, { "pan", t["pan"] }, { "mute", t["mute"] }, { "effects", chainOf (t["chain"]) } }));
        return obj ({ { "stage", rv["stage"] }, { "summary", without (rv["summary"].toString(), names) }, { "changes_claude_made", (int) rv["made"] },
                      { "findings", findings }, { "vocals", vocals },
                      { "measured", juce::JSON::parse (rv["numbers"].toString()) },
                      { "tracks", tracks }, { "master", obj ({ { "effects", chainOf (ses["master"]["chain"]) } }) } });
    }
    /** A finding's track, by its type; a bus or "master" stays as it is, anything else is left out. */
    static juce::String typeNamed (const juce::String& name, const juce::var& ses, const std::vector<std::pair<juce::String, juce::String>>& names)
    {
        if (name.isEmpty()) return {};
        if (auto* a = ses["tracks"].getArray())
            for (auto& t : *a) if (t["name"].toString().equalsIgnoreCase (name) || t["id"].toString() == name) return roleOf (t);
        return without (name, names);
    }

    static juce::String number (const juce::var& v)
    {
        if (v.isBool()) return (bool) v ? "on" : "off";
        const double d = v;
        return juce::String (d, std::abs (d) >= 100.0 ? 0 : 2).contains (".") ? juce::String (d, std::abs (d) >= 100.0 ? 0 : 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".")
                                                                              : juce::String (d, 0);
    }
    /** The numbers under a heading, however they're nested: "band_share_db: sub -1.2, low 0.4". */
    static void numbers (juce::String& out, const juce::String& heading, const juce::var& v, const juce::String& indent)
    {
        auto* o = v.getDynamicObject();
        if (o == nullptr) return;
        juce::StringArray flat;
        for (auto& nv : o->getProperties()) if (nv.value.getDynamicObject() == nullptr && ! nv.value.isVoid()) flat.add (nv.name.toString().replace ("_", " ") + " " + number (nv.value));
        if (! flat.isEmpty()) out << indent << heading << ": " << flat.joinIntoString (", ") << "\n";
        for (auto& nv : o->getProperties())
            if (nv.value.getDynamicObject() != nullptr) numbers (out, (heading + ", " + nv.name.toString()).replace ("_", " "), nv.value, indent);
    }
    /** All of the data in plain words: what the user reads before SEND. */
    static juce::String asText (const juce::var& d)
    {
        juce::String s;
        const auto stage = d["stage"].toString();
        s << "CLAUDE'S REVIEW, " << (stage == "before_mix" ? "BEFORE THE MIX" : stage == "after_master" ? "AFTER THE MASTER" : "AFTER THE MIX") << "\n";
        if (d["summary"].toString().isNotEmpty()) s << d["summary"].toString() << "\n";
        if (auto* f = d["findings"].getArray())
            for (auto& x : *f)
            {
                const auto k = x["kind"].toString(), t = x["track"].toString();
                s << (k == "good" ? "Good: " : k == "issue" ? "Issue: " : "Suggestion: ") << (t.isNotEmpty() ? t + ": " : juce::String()) << x["text"].toString() << "\n";
            }
        s << "Changes Claude made: " << (int) d["changes_claude_made"] << "\n";
        s << "Vocals: " << d["vocals"].toString() << "\n";
        if (d["measured"].isObject()) { s << "\nMEASURED\n"; for (auto& nv : d["measured"].getDynamicObject()->getProperties()) numbers (s, nv.name.toString().replace ("_", " "), nv.value, {}); }
        auto effects = [&s] (const juce::var& chain)
        {
            if (auto* c = chain.getArray())
                for (auto& e : *c)
                {
                    juce::StringArray set;
                    if (auto* o = e["settings"].getDynamicObject()) for (auto& nv : o->getProperties()) set.add (nv.name.toString().replace ("_", " ") + " " + number (nv.value));
                    s << "    " << e["type"].toString() << ((bool) e["on"] ? "" : " (off)") << ", mix " << number (e["mix"]) << (set.isEmpty() ? juce::String() : ": " + set.joinIntoString (", ")) << "\n";
                }
        };
        s << "\nTRACKS (by type, no names)\n";
        if (auto* a = d["tracks"].getArray())
            for (auto& t : *a)
            {
                s << t["type"].toString() << ": " << number (t["volume_db"]) << " dB, pan " << number (t["pan"]) << ((bool) t["mute"] ? ", muted" : "") << "\n";
                effects (t["effects"]);
            }
        if (auto* m = d["master"]["effects"].getArray(); m != nullptr && ! m->isEmpty()) { s << "Master\n"; effects (d["master"]["effects"]); }
        return s;
    }
    static juce::String system()
    {
       #if JUCE_MAC
        return "macOS";
       #elif JUCE_WINDOWS
        return "Windows";
       #else
        return "Linux";
       #endif
    }
    static juce::String versionText() { return juce::String (CD_DAW_VERSION) + " build " + CD_DAW_BUILD; }
    /** The message itself. text is what was on the screen, word for word. */
    static juce::String message (const juce::var& data, const juce::String& comment)
    {
        return juce::JSON::toString (obj ({ { "v", 1 }, { "product", "crucible" }, { "version", versionText() }, { "os", system() },
                                            { "comment", comment.trim().substring (0, maxComment) }, { "text", asText (data) }, { "data", data } }), true);
    }
    /** Sends it (blocking: off the message thread). Empty when it arrived, else why it didn't. */
    static juce::String send (const juce::String& json, const juce::String& to = address)
    {
        int status = 0;
        auto in = juce::URL (to).withPOSTData (json).createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inPostData)
                      .withExtraHeaders ("Content-Type: application/json\r\nUser-Agent: CastleDangerCrucible/1").withConnectionTimeoutMs (15000).withStatusCode (&status));
        if (in == nullptr) return "castledangermusic.com couldn't be reached. Check your internet connection and try again.";
        const auto reply = juce::JSON::parse (in->readEntireStreamAsString());
        if (status >= 200 && status < 300 && (bool) reply["ok"]) return {};
        const auto why = reply["msg"].toString();
        return why.isNotEmpty() ? why : juce::String ("The site couldn't take it just now. Please try again later.");
    }

    /** Before SEND: everything that goes, to read, and room for the user's own words. */
    struct Panel : public juce::Component
    {
        explicit Panel (const juce::var& data)
        {
            what.setMultiLine (true); what.setReadOnly (true); what.setScrollbarsShown (true); what.setCaretVisible (false);
            what.setFont (neo::font (12.0f));
            what.setText ("Crucible " + versionText() + ", " + system() + "\n\n" + asText (data), false);
            comment.setMultiLine (true); comment.setReturnKeyStartsNewLine (true);
            comment.setFont (neo::font (12.5f));
            comment.setInputRestrictions (maxComment);
            comment.setTextToShowWhenEmpty ("What you heard, what you'd like Crucible to do better...", neo::textFaint);
            for (auto* e : { &what, &comment }) addAndMakeVisible (*e);
            setSize (520, 380);
        }
        juce::TextEditor what, comment;
        void resized() override
        {
            auto r = getLocalBounds().reduced (4, 0);
            r.removeFromTop (18);
            comment.setBounds (r.removeFromTop (74));
            r.removeFromTop (14 + 18);
            r.removeFromBottom (22);
            what.setBounds (r);
        }
        void paint (juce::Graphics& g) override
        {
            g.setFont (neo::caps (10.5f)); g.setColour (neo::amber);
            g.drawText ("ANYTHING TO ADD? (OPTIONAL)", 4, 0, getWidth() - 8, 18, juce::Justification::topLeft);
            g.drawText ("WHAT ELSE IS SENT", 4, comment.getBottom() + 14, getWidth() - 8, 18, juce::Justification::topLeft);
            g.setFont (neo::font (11.5f)); g.setColour (neo::textDim);
            g.drawText ("No audio, song, track or file names. Nothing about you, unless you write it above.", 4, getHeight() - 18, getWidth() - 8, 18, juce::Justification::bottomLeft, true);
        }
    };
};
} // namespace cdd

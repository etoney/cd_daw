#pragma once
// Everything AI can do in the DAW, as commands with JSON arguments and JSON answers.
// Overlord sends them over Castle Danger Link (see DawLink); the tests call them directly.
// Each command that changes the session is one undo step, so whatever Claude did can be undone.
#include "Session.h"
#include "Analysis.h"
#include "Targets.h"
#include "Cleanup.h"
#include "RefFit.h"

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

    /** MIX / REFINE / MASTER and their progress (Crucible's own engine, AutoMix, answers these). */
    std::function<juce::var (const juce::String&, const juce::var&)> onStage;

    static juce::StringArray commands()
    {
        return { "session", "new", "open", "save", "add-stems", "add-clip", "move-clip", "nudge-clip", "clip-to-track", "fade-clip",
                 "delete-clip", "delete-track", "set-track", "transport", "render", "undo", "redo", "batch",
                 "effect-types", "add-effect", "set-effect", "remove-effect", "move-effect",
                 "changes", "keep", "reject", "references", "versions",
                 "projects", "new-project", "open-project", "save-as-project", "gain-stage",
                 "set-master", "adjust-master", "headroom", "align", "mix", "refine", "master", "mix-status", "export", "targets", "song",
                 "folders", "set-folder", "sections", "notes", "review", "suggest", "clean-up", "sync" };
    }

    /** Set by AutoMix: is the mix as MIX or REFINE left it (a review's own fixes aside); and: a review just changed it. */
    std::function<bool()> untouchedMix;
    std::function<void()> reviewFixed, reviewStarts, reviewEnds;
    bool reviewing = false;   // Claude asked for the review's measurements, and no stage ran since: its changes are the review's fixes

    /** While MIX, REFINE, MASTER or an export is working, the session is theirs: says what's running ("" when free). */
    std::function<juce::String()> busyWith;
    /** What may still be asked while a stage works: looking, and the stage's own commands (it answers "already working"). */
    static bool allowedWhileBusy (const juce::String& command, const juce::var& args)
    {
        if (juce::StringArray { "session", "mix-status", "effect-types", "changes", "projects", "mix", "refine", "master", "export" }.contains (command)) return true;
        const auto action = args.getProperty ("action", "list").toString();
        if (juce::StringArray { "references", "versions", "targets", "sections", "notes" }.contains (command)) return action == "list";
        if (command == "review" || command == "suggest") return action == "post" || action == "request" || action == "clear";
        return false;
    }

    /** Runs one command from outside (Claude, over the link): refused while a stage is working. */
    juce::var runFromOutside (const juce::String& command, const juce::var& args)
    {
        if (busyWith)
            if (const auto what = busyWith(); what.isNotEmpty() && commands().contains (command) && ! allowedWhileBusy (command, args))
                throw CommandError ("Crucible is working (" + what.toStdString() + "): '" + command.toStdString()
                                    + "' has to wait until it's done. mix-status shows where it is; the user can press STOP");
        // brief: Overlord asks for the short answers (Dec 2026, "Error 404", 45 tracks: the session was 71,000 characters
        // and came back in full after every edit; the change list was 144,000). Made here, at the edge, from the full
        // answer: nothing inside Crucible ever sees a shortened session (the way a change is taken back is worked out
        // from every setting, those at their default too).
        const bool brief = (bool) args.getProperty ("brief", false);
        const auto a = args.clone();
        if (auto* o = a.getDynamicObject()) o->removeProperty ("brief");
        if (command == "mix" || command == "refine" || command == "master" || command == "mix-status" || command == "export")
            return run (command, a);   // Crucible's own stages: their changes are Crucible's
        if (brief && command == "changes") return briefChanges (a);
        const auto before = brief && changesSession (command, a) ? shortSession (describe()) : juce::var();
        Session::ClaudeAtWork claude (session);
        const bool fixes = reviewing && (command == "batch" || reviewCommands().contains (command));
        const bool only = fixes && untouchedMix && untouchedMix();
        auto r = run (command, a);
        if (only && reviewFixed) reviewFixed();
        if (! brief || ! r.isObject()) return r;
        auto* ro = r.getDynamicObject();
        if (command == "effect-types") return shortTypes (r);
        if (ro->hasProperty ("tracks") && ro->hasProperty ("master")) return shortSession (r);   // the session itself (session, new, open...)
        if (command == "keep" || command == "reject") ro->removeProperty ("changes");            // (only what was done)
        if (ro->hasProperty ("effect_types")) ro->setProperty ("effect_types", shortTypes (ro->getProperty ("effect_types")));
        if (ro->getProperty ("session").isObject())
        {
            const auto now = shortSession (ro->getProperty ("session"));
            ro->setProperty ("session", before.isObject() ? whatDiffers (before, now) : now);
        }
        return r;
    }

    //==============================================================================
    static inline const char* briefNote = "Short view. Left out: settings at their default, EQ bands at 0 dB, mix when it's 1, and on, mute, solo and heard "
                                          "when they're the usual (on, not muted, not soloed, heard). A clip starting at 0 with its track's name shows only its id and end. "
                                          "detail=full shows everything.";
    /** Each effect type's settings at their default (read once from a real one of each, as describeTypes does). */
    const std::map<juce::String, double>& defaultsOf (const juce::String& type)
    {
        if (typeDefaults.empty())
            for (auto& et : effectTypes())
            {
                auto plugin = session.edit().getPluginCache().createNewPlugin (et.xml, {});
                if (auto* fx = dynamic_cast<CDEffect*> (plugin.get()))
                    for (auto& d : fx->getParamDefs()) typeDefaults[et.kind][d.id] = d.def;
            }
        return typeDefaults[type];
    }
    std::map<juce::String, std::map<juce::String, double>> typeDefaults;
    /** One effect, shortly: without the settings that go without saying (at their default; the place and width of an EQ
        band at 0 dB), on when it's on, mix when it's 1. */
    juce::var shortEffect (const juce::var& full)
    {
        auto e = full.clone();
        auto* o = e.getDynamicObject();
        if (o == nullptr) return e;
        if ((bool) o->getProperty ("on")) o->removeProperty ("on");
        if (std::abs ((double) o->getProperty ("mix") - 1.0) < 0.0005) o->removeProperty ("mix");
        if (auto* st = o->getProperty ("settings").getDynamicObject())
        {
            const auto& defs = defaultsOf (o->getProperty ("type").toString());
            const auto all = full["settings"];
            juce::StringArray drop;
            for (auto& nv : st->getProperties())
            {
                const auto k = nv.name.toString();
                if (! nv.value.isDouble() && ! nv.value.isInt()) continue;
                const auto d = defs.find (k);
                if (d != defs.end() && std::abs ((double) nv.value - d->second) < 0.0005) { drop.add (k); continue; }
                if (! k.endsWith ("_hz") && ! k.endsWith ("_q")) continue;
                const auto gain = k.upToLastOccurrenceOf ("_", false, false) + "_db";
                if (all.hasProperty (juce::Identifier (gain)) && std::abs ((double) all.getProperty (juce::Identifier (gain), 0.0)) < 0.05) drop.add (k);
            }
            for (auto& k : drop) st->removeProperty (k);
            if (st->getProperties().isEmpty()) o->removeProperty ("settings");
        }
        return e;
    }
    juce::var shortChain (const juce::var& chain)
    {
        juce::Array<juce::var> out;
        if (auto* c = chain.getArray()) for (auto& e : *c) out.add (shortEffect (e));
        return out;
    }
    /** describe(), shortly (see briefNote). Always made from the full description. */
    juce::var shortSession (const juce::var& full)
    {
        auto* in = full.getDynamicObject();
        if (in == nullptr) return full;
        auto* out = new juce::DynamicObject();
        juce::var result (out);
        for (auto& nv : in->getProperties())
        {
            const auto k = nv.name.toString();
            if (k == "tracks")
            {
                juce::Array<juce::var> tr;
                if (auto* l = nv.value.getArray())
                    for (auto& t : *l)
                    {
                        auto* o = new juce::DynamicObject();
                        for (auto& tv : t.getDynamicObject()->getProperties())
                        {
                            const auto tk = tv.name.toString();
                            if (tk == "chain") { o->setProperty (tv.name, shortChain (tv.value)); continue; }
                            if (tk == "trim_db" || ((tk == "mute" || tk == "solo") && ! (bool) tv.value) || (tk == "heard" && (bool) tv.value)
                                || (tk == "folder" && tv.value.isVoid())) continue;
                            if (tk != "clips") { o->setProperty (tv.name, tv.value); continue; }
                            juce::Array<juce::var> cl;
                            if (auto* cs = tv.value.getArray())
                                for (auto& c : *cs)
                                {
                                    auto* b = new juce::DynamicObject();
                                    const auto name = c["name"].toString();
                                    const auto file = juce::File::createFileWithoutCheckingPath (c["file"].toString());
                                    for (auto& cv : c.getDynamicObject()->getProperties())
                                    {
                                        const auto ck = cv.name.toString();
                                        if (ck == "length" || (ck == "name" && name == t["name"].toString()) || ((ck == "start" || ck == "offset") && (double) cv.value == 0.0)) continue;
                                        if (ck == "file") { if (file.getFileNameWithoutExtension() != name) b->setProperty (cv.name, file.getFileName()); continue; }
                                        b->setProperty (cv.name, cv.value);
                                    }
                                    cl.add (juce::var (b));
                                }
                            o->setProperty (tv.name, cl);
                        }
                        tr.add (juce::var (o));
                    }
                out->setProperty (nv.name, tr);
            }
            else if (k == "folders")
            {
                juce::Array<juce::var> fo;
                if (auto* l = nv.value.getArray())
                    for (auto& f : *l)
                    {
                        auto c = f.clone();
                        if (auto* o = c.getDynamicObject()) o->setProperty ("chain", shortChain (f["chain"]));
                        fo.add (c);
                    }
                out->setProperty (nv.name, fo);
            }
            else if (k == "master")
            {
                auto c = nv.value.clone();
                if (auto* o = c.getDynamicObject()) o->setProperty ("chain", shortChain (nv.value["chain"]));
                out->setProperty (nv.name, c);
            }
            else out->setProperty (nv.name, nv.value);
        }
        out->setProperty ("note", briefNote);
        return result;
    }
    /** describeTypes(), one line a setting: "20 to 500 Hz, 120" (least to most, then the default). */
    static juce::var shortTypes (const juce::var& full)
    {
        auto out = full.clone();
        juce::Array<juce::var> types;
        if (auto* l = full["types"].getArray())
            for (auto& t : *l)
            {
                auto* o = new juce::DynamicObject();
                if (auto* ps = t["settings"].getArray())
                    for (auto& d : *ps)
                    {
                        const auto id = d["name"].toString(), unit = d["unit"].toString();
                        if (id == "mix") continue;
                        if (unit.containsChar ('|')) o->setProperty (id, juce::String ("0 to ") + juce::String (juce::roundToInt ((double) d["max"])) + " = " + unit.replace ("|", ", ") + "; " + juce::String (juce::roundToInt ((double) d["default"])));
                        else o->setProperty (id, shortNumber (d["min"]) + " to " + shortNumber (d["max"]) + (unit.isEmpty() ? "" : " " + unit) + ", " + shortNumber (d["default"]));
                    }
                types.add (obj ({ { "type", t["type"] }, { "label", t["label"] }, { "settings", juce::var (o) } }));
            }
        if (auto* o = out.getDynamicObject())
        {
            o->setProperty ("types", types);
            o->setProperty ("note", full["note"].toString() + " Each setting reads: least to most, then its default.");
        }
        return out;
    }
    static bool changesSession (const juce::String& command, const juce::var& a)
    {
        return ! juce::StringArray { "session", "new", "new-project", "open-project", "save-as-project", "open", "save", "effect-types", "changes", "projects", "render",
                                     "review", "suggest", "transport" }.contains (command) && a.isObject();
    }
    /** What an edit changed: the tracks and buses that differ (whole), and anything else about the session that does. */
    static juce::var whatDiffers (const juce::var& before, const juce::var& after)
    {
        auto* out = new juce::DynamicObject();
        juce::var result (out);
        auto text = [] (const juce::var& v) { return juce::JSON::toString (v, true); };
        auto lists = [&] (const char* key, const char* id)
        {
            std::map<juce::String, juce::String> was;
            if (auto* l = before[key].getArray()) for (auto& t : *l) was[t[id].toString()] = text (t);
            juce::Array<juce::var> now; juce::StringArray gone; int same = 0;
            if (auto* l = after[key].getArray())
                for (auto& t : *l)
                {
                    auto it = was.find (t[id].toString());
                    if (it != was.end() && it->second == text (t)) ++same; else now.add (t);
                    if (it != was.end()) was.erase (it);
                }
            for (auto& [k, v] : was) gone.add (k);
            if (! now.isEmpty()) out->setProperty (key, now);
            if (! gone.isEmpty()) out->setProperty (juce::String (key) + "_removed", juce::var (gone));
            if (same > 0) out->setProperty (juce::String (key) + "_unchanged", same);
        };
        lists ("tracks", "id"); lists ("folders", "id");
        if (auto* o = after.getDynamicObject())
            for (auto& nv : o->getProperties())
            {
                const auto k = nv.name.toString();
                if (k == "tracks" || k == "folders" || k == "note" || k == "playhead" || k == "playing") continue;
                if (k == "pending_changes" || text (before[nv.name]) != text (nv.value)) out->setProperty (nv.name, nv.value);
            }
        out->setProperty ("note", "Only what this changed. daw_session shows the rest.");
        return result;
    }
    /** The change list, short: one stage's (the latest, unless `since` = 0 or a change's id), an effect set again and again
        as one line with its last setting, without Crucible's own housekeeping, the newest `limit` of them. */
    juce::var briefChanges (const juce::var& a)
    {
        const int since = a.hasProperty ("since") ? (int) a["since"] : session.stageBefore;
        const int before = (int) a.getProperty ("before", 0), limit = juce::jlimit (1, 500, (int) a.getProperty ("limit", 60));
        const auto track = a.getProperty ("track", "").toString();
        struct Line { juce::String what, reason; int first, last, times; bool byClaude, canReject; Change::Status status; };
        std::vector<Line> lines;
        std::map<juce::String, size_t> at;
        int earlier = 0, housekeeping = 0;
        for (auto& c : session.changes)
        {
            if (before > 0 && c.id >= before) continue;
            if (track.isNotEmpty() && ! c.what.upToFirstOccurrenceOf (":", false, false).equalsIgnoreCase (track)) continue;
            if (c.id <= since) { ++earlier; continue; }
            bool own = false;
            for (auto* w : { "The mastering chain is off while", "Moved back to the master fader", "The mix level comes back to the master fader", "The master fader at 0 dB: the mastering" })
                own = own || c.reason.startsWith (w);
            if (own) { ++housekeeping; continue; }
            // the same effect (or the same track's level and pan) set again: one line, as it ended
            juce::String key;
            if (c.what.contains (": set-effect")) key = c.what.upToFirstOccurrenceOf (",", false, false);
            else if (c.what.contains (": set-track")) key = c.what.upToFirstOccurrenceOf (": set-track", true, false) + c.what.fromFirstOccurrenceOf (": set-track", false, false).trimStart().upToFirstOccurrenceOf (" ", false, false);
            else if (c.what.startsWith ("set-master")) key = "set-master";
            if (key.isNotEmpty()) key << (c.byClaude ? "|claude" : "") << "|" << (int) c.status;
            if (auto it = at.find (key); key.isNotEmpty() && it != at.end())
            {
                auto l = lines[it->second];
                l.what = c.what; l.reason = c.reason; l.last = c.id; ++l.times; l.canReject = ! c.inverse.isVoid();
                lines[it->second].times = 0;   // moves down to where it was last set
                it->second = lines.size(); lines.push_back (l);
                continue;
            }
            if (key.isNotEmpty()) at[key] = lines.size();
            lines.push_back ({ c.what, c.reason, c.id, c.id, 1, c.byClaude, ! c.inverse.isVoid(), c.status });
        }
        lines.erase (std::remove_if (lines.begin(), lines.end(), [] (const Line& l) { return l.times == 0; }), lines.end());
        const int skip = juce::jmax (0, (int) lines.size() - limit);
        juce::Array<juce::var> out;
        for (size_t i = (size_t) skip; i < lines.size(); ++i)
        {
            const auto& l = lines[i];
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", l.last); o->setProperty ("what", l.what);
            if (l.reason.isNotEmpty()) o->setProperty ("reason", l.reason.length() > 220 ? l.reason.substring (0, 217) + "..." : l.reason);
            if (l.times > 1) { o->setProperty ("times", l.times); o->setProperty ("first_id", l.first); }
            if (l.byClaude) o->setProperty ("by_claude", true);
            if (l.status == Change::rejected) o->setProperty ("status", "rejected");
            if (! l.canReject) o->setProperty ("can_reject", false);
            out.add (juce::var (o));
        }
        auto* r = new juce::DynamicObject();
        r->setProperty ("changes", out);
        r->setProperty ("pending", session.pendingChanges());
        r->setProperty ("latest_id", session.changes.isEmpty() ? 0 : session.changes.getLast().id);
        if (since == session.stageBefore && ! a.hasProperty ("since") && session.stageName.isNotEmpty()) r->setProperty ("from", "the latest " + session.stageName.toUpperCase() + " on");
        if (earlier > 0) r->setProperty ("earlier_changes", juce::String (earlier) + " before this (since=0 for all)");
        if (skip > 0) r->setProperty ("more", juce::String (skip) + " older lines left out: ask with before=" + juce::String (lines[(size_t) skip].last) + " or a bigger limit");
        if (housekeeping > 0) r->setProperty ("housekeeping_left_out", housekeeping);
        r->setProperty ("note", "times: set that often since first_id; the line shows its last setting (rejecting it takes back only that one).");
        return juce::var (r);
    }

    /** Runs one command. Throws CommandError with a message Claude can act on. */
    juce::var run (const juce::String& command, const juce::var& args)
    {
        if (! commands().contains (command))
            throw CommandError ("unknown command '" + command.toStdString() + "'. Commands: "
                                + commands().joinIntoString (", ").toStdString());
        if (command == "session")   return describe();
        if (command == "targets") return targetsCmd (args);
        if (command == "mix" || command == "refine" || command == "master" || command == "mix-status" || command == "export")
        {
            if (! onStage) throw CommandError ("the mix stages aren't available here");
            if (command == "mix" || command == "refine" || command == "master") reviewing = false;
            return onStage (command, args);
        }
        if (command == "effect-types") return describeTypes();
        if (command == "changes")    return describeChanges();
        if (command == "keep" || command == "reject") return keepOrReject (command, args);
        if (command == "references") return references (args);
        if (command == "versions")   return versionsCmd (args);
        if (command == "undo")      { auto ok = session.undo(); return obj ({ { "undone", ok }, { "session", describe() } }); }
        if (command == "redo")      { auto ok = session.redo(); return obj ({ { "redone", ok }, { "session", describe() } }); }
        if (command == "transport") return transport (args);
        if (command == "song")      return song (args);
        if (command == "sections")  return sectionsCmd (args);
        if (command == "review")    return reviewCmd (args);
        if (command == "notes")     return notesCmd (args);
        if (command == "suggest")   return suggestCmd (args);
        if (command == "render")    return render (args);
        if (command == "new")       { session.newSession(); return describe(); }
        if (command == "projects")
        {
            juce::Array<juce::var> list;
            for (auto& e : ProjectList::entries())
                list.add (obj ({ { "name", e.name }, { "path", e.file.getFullPathName() }, { "missing", e.missing },
                                 { "modified", e.missing ? juce::String() : e.modified.toISO8601 (true) }, { "tracks", e.tracks },
                                 { "last_export", e.lastExport.getFullPathName() } }));
            return obj ({ { "projects", list }, { "default_location", ProjectList::defaultLocation().getFullPathName() } });
        }
        if (command == "new-project" || command == "save-as-project")
        {
            const auto name = args.getProperty ("name", "").toString().trim();
            if (name.isEmpty()) throw CommandError ("give the project a name");
            const auto loc = args.getProperty ("location", "").toString();
            const auto where = loc.isNotEmpty() ? absolute (loc) : ProjectList::defaultLocation();
            const bool ok = command == "new-project" ? session.newProject (where, name, (bool) args.getProperty ("copy_audio", true))
                                                     : session.saveAsProject (where, name);
            if (! ok) throw CommandError ("couldn't make the project folder in " + where.getFullPathName().toStdString());
            ProjectList::setLastLocation (where);
            return describe();
        }
        if (command == "open-project")
        {
            const auto which = args.getProperty ("name", args.getProperty ("path", "")).toString();
            auto f = ProjectList::find (which);
            if (f == juce::File() || ! session.open (f)) throw CommandError ("no project called \"" + which.toStdString() + "\" (see projects)");
            return describe();
        }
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
            const int changesBefore = session.changes.size();
            int done = 0;
            try
            {
                for (auto& st : *steps)
                {
                    const auto c = st.getProperty ("command", "").toString();
                    if (c == "batch" || c == "undo" || c == "redo") throw CommandError ("batch can't contain " + c.toStdString());
                    if (c == "gain-stage") results.add (gainStage (st));
                    else if (c == "headroom") results.add (headroom (st));
                    else if (c == "align") results.add (align (st));
                    else results.add (recorded (c, st, args.getProperty ("reason", "").toString()));
                    ++done;
                }
            }
            catch (const std::exception& e)
            {   // all or nothing: the steps already made are taken back, so trying again doesn't make them twice
                const bool anything = um.getNumActionsInCurrentTransaction() > 0;
                um.beginNewTransaction();
                if (anything && um.undo()) session.syncFromState();
                while (session.changes.size() > changesBefore) session.changes.removeLast();
                if (session.onChangesChanged) session.onChangesChanged();
                throw CommandError ("change " + std::to_string (done + 1) + " of " + std::to_string (steps->size()) + " failed: " + e.what()
                                    + (done > 0 ? ". The " + std::to_string (done) + " before it were taken back: nothing changed" : std::string (". Nothing changed")));
            }
            return obj ({ { "results", results }, { "session", describe() } });
        }
        if (command == "gain-stage") { auto g = gainStage (args); return obj ({ { "result", g }, { "session", describe() } }); }
        if (command == "headroom")   { auto h = headroom (args);  return obj ({ { "result", h }, { "session", describe() } }); }
        if (command == "align")      { auto h = align (args);     return obj ({ { "result", h }, { "session", describe() } }); }
        if (command == "clean-up")   { auto h = cleanUp (args);   return obj ({ { "result", h }, { "session", describe() } }); }
        if (command == "sync")       { auto h = syncStems (args); return obj ({ { "result", h }, { "session", describe() } }); }
        auto r = recorded (command, args, {});
        return obj ({ { "result", r }, { "session", describe() } });
    }

    /** Phase alignment: lines `track` up with `to` (two mics on the same source: a close drum and the overheads,
        a guitar DI and its amp). Finds the offset (up to max_ms, default 10) and polarity where they agree most,
        then delays whichever one is early and flips polarity if they're opposed, with a Phase effect first in its chain. */
    juce::var align (const juce::var& a)
    {
        auto& t = track (a);
        auto& ref = track (obj ({ { "track", a.getProperty ("to", {}) } }));
        if (&t == &ref) throw CommandError ("align a track to a different track");
        const double rate = Session::stemRate (t);
        if (rate <= 0 || std::abs (Session::stemRate (ref) - rate) > 1.0) throw CommandError ("both tracks need stems at the same sample rate");
        const double maxMs = juce::jlimit (0.5, 20.0, (double) a.getProperty ("max_ms", 10.0));
        const int L = (int) std::ceil (maxMs * 0.001 * rate);
        // the loudest 4 seconds of the reference track, where both are playing
        const double len = session.length().inSeconds();
        auto whole = Session::stemMono (ref, 0, len, rate);
        const int win = (int) juce::jmin ((double) whole.size(), 4.0 * rate), hop = (int) (0.5 * rate);
        double best = -1; int bestAt = 0;
        for (int s0 = 0; s0 + win <= (int) whole.size(); s0 += juce::jmax (1, hop))
        {
            double e = 0; for (int i = 0; i < win; i += 8) e += (double) whole[(size_t) (s0 + i)] * whole[(size_t) (s0 + i)];
            if (e > best) { best = e; bestAt = s0; }
        }
        if (win < 2 * L || best <= 0) throw CommandError ("not enough sound on '" + ref.getName().toStdString() + "' to compare");
        const double from = bestAt / rate - L / rate;
        auto x = Session::stemMono (t, juce::jmax (0.0, from), (win + 2 * L) / rate, rate);
        auto r = Session::stemMono (ref, juce::jmax (0.0, from), (win + 2 * L) / rate, rate);
        const int off = from < 0 ? (int) std::llround (-from * rate) : 0;   // window starts at 0:00: shift what we index
        auto at = [&] (const std::vector<float>& v, int i) { i -= off; return i >= 0 && i < (int) v.size() ? v[(size_t) i] : 0.0f; };
        double ex = 0, er = 0;
        for (int i = L; i < L + win; ++i) { ex += (double) at (x, i) * at (x, i); er += (double) at (r, i) * at (r, i); }
        if (ex <= 0 || er <= 0) throw CommandError ("one of the tracks is silent where they'd be compared");
        // lag > 0: `track` is late against `to`
        std::vector<double> c ((size_t) (2 * L + 1));
        for (int lag = -L; lag <= L; ++lag)
        {
            double acc = 0;
            for (int i = L; i < L + win; ++i) acc += (double) at (r, i) * at (x, i + lag);
            c[(size_t) (lag + L)] = acc / std::sqrt (ex * er);
        }
        int k = 0;
        for (int i = 1; i < (int) c.size(); ++i) if (std::abs (c[(size_t) i]) > std::abs (c[(size_t) k])) k = i;
        double frac = 0;   // between samples
        if (k > 0 && k < (int) c.size() - 1)
        {
            const double y0 = std::abs (c[(size_t) k - 1]), y1 = std::abs (c[(size_t) k]), y2 = std::abs (c[(size_t) k + 1]);
            const double d = y0 - 2 * y1 + y2;
            if (std::abs (d) > 1e-12) frac = juce::jlimit (-0.5, 0.5, 0.5 * (y0 - y2) / d);
        }
        const double lagSamples = (k - L) + frac, lagMs = lagSamples / rate * 1000.0;
        const double corrNow = c[(size_t) L], corrBest = c[(size_t) k];
        const bool flip = corrBest < 0;
        if (std::abs (corrBest) < 0.2)
            return obj ({ { "aligned", false }, { "correlation", round3 (corrBest) },
                          { "why", "the two tracks have too little in common to line up (they may not share a source)" } });
        // delay the early one; flip the moved one if they're opposed
        auto& early = lagMs > 0 ? ref : t;
        auto& flipOn = t;
        const double delayMs = std::abs (lagMs);
        auto setPhase = [&] (te::AudioTrack& on, double ms, bool inv, const juce::String& reason)
        {
            const auto id = on.itemID.toString();
            if (auto* fx = Session::firstOfKind (on, "phase"))
                recorded ("set-effect", obj ({ { "track", id }, { "effect", fx->itemID.toString() }, { "settings", obj ({ { "delay_ms", ms }, { "invert", inv ? 1 : 0 } }) }, { "reason", reason } }), {});
            else
                recorded ("add-effect", obj ({ { "track", id }, { "type", "phase" }, { "position", 1 }, { "settings", obj ({ { "delay_ms", ms }, { "invert", inv ? 1 : 0 } }) }, { "reason", reason } }), {});
        };
        const juce::String why = t.getName() + " and " + ref.getName() + " agree only " + juce::String (corrNow, 2) + " as they are; "
                               + (delayMs >= 0.01 ? early.getName() + " arrives " + juce::String (delayMs, 2) + " ms early" : juce::String ("they're in time"))
                               + (flip ? " and the polarity is opposed" : "") + ". Lined up they agree " + juce::String (std::abs (corrBest), 2)
                               + ", so they add up instead of cancelling (a fuller, punchier sound)";
        if (delayMs >= 0.01) setPhase (early, delayMs, &early == &flipOn ? flip : (Session::firstOfKind (early, "phase") ? (Session::firstOfKind (early, "phase")->stored (0) >= 0.5f) : false), why);
        if (flip && &early != &flipOn) setPhase (flipOn, Session::firstOfKind (flipOn, "phase") ? Session::firstOfKind (flipOn, "phase")->stored (Session::firstOfKind (flipOn, "phase")->indexOf ("delay_ms")) : 0.0, true, why);
        if (flip && delayMs < 0.01) setPhase (flipOn, 0.0, true, why);
        return obj ({ { "aligned", true }, { "track", t.getName() }, { "to", ref.getName() }, { "offset_ms", round3 (lagMs) },
                      { "delayed", delayMs >= 0.01 ? juce::var (early.getName()) : juce::var() }, { "polarity_flipped", flip ? juce::var (flipOn.getName()) : juce::var() },
                      { "correlation_before", round3 (corrNow) }, { "correlation_after", round3 (std::abs (corrBest)) } });
    }

    /** Clean-up: on the tracks given (default: every heard tom, vocal and bass track), finds where each has nothing of
        its own and puts a Clean-up effect first in its chain that silences those stretches (short fades) and lowers
        breaths. action: run (default), off (switch it off), remove. Already-cleaned tracks are read again on run. */
    juce::var cleanUp (const juce::var& a)
    {
        const auto action = a.getProperty ("action", "run").toString();
        juce::Array<te::AudioTrack*> which;
        if (auto* arr = a.getProperty ("tracks", {}).getArray()) for (auto& v : *arr) which.add (&track (obj ({ { "track", v } })));
        else if (a.hasProperty ("track")) which.add (&track (a));
        else
        {
            const bool solo = session.anySolo();
            for (auto* t : session.tracks()) if (Session::heard (*t, solo) && cleanup::ruleFor (Session::role (*t)) != nullptr) which.add (t);
        }
        juce::Array<juce::var> out;
        for (auto* t : which)
        {
            auto* fx = dynamic_cast<CleanupEffect*> (Session::firstOfKind (*t, "cleanup"));
            if (action == "off" || action == "remove")
            {
                if (fx == nullptr) continue;
                if (action == "off") fx->setOn (false); else Session::removeEffect (*fx);
                session.addChange (t->getName() + ": clean-up " + action, a.getProperty ("reason", "Asked for").toString(), {});
                out.add (obj ({ { "track", t->getName() }, { "done", action } }));
                continue;
            }
            if (action != "run") throw CommandError ("clean-up action is run, off or remove");
            const auto* rule = cleanup::ruleFor (Session::role (*t));
            if (rule == nullptr)
            {
                out.add (obj ({ { "track", t->getName() }, { "skipped", "clean-up is for toms, vocals and bass (overheads, room and cymbals keep their bleed; guitars have their gate, Dead Air)" } }));
                continue;
            }
            const double rate = Session::stemRate (*t);
            if (rate <= 0) continue;
            auto mono = Session::stemMono (*t, 0.0, session.length().inSeconds(), rate);
            auto quiet = cleanup::findQuiet (mono, rate, *rule);
            if (quiet.empty())
            {
                if (fx != nullptr) fx->setQuiet ({});
                out.add (obj ({ { "track", t->getName() }, { "silenced_seconds", 0 }, { "why", "nothing to clean: no stretches of only bleed or noise" } }));
                continue;
            }
            if (fx == nullptr) fx = dynamic_cast<CleanupEffect*> (Session::addEffect (*t, "cleanup", 0));
            if (fx == nullptr) continue;
            fx->setQuiet (quiet);
            fx->setOn (true);
            const auto [secs, breaths] = fx->totals();
            const auto what = t->getName() + ": clean-up, " + juce::String (secs, 1) + " s silenced"
                              + (breaths > 0 ? ", " + juce::String (breaths) + " breaths lowered" : juce::String());
            session.addChange (what, a.getProperty ("reason", "Silences the stretches where " + t->getName()
                                                    + " has only bleed or noise (short fades, nothing deleted), so it doesn't muddy the mix").toString(), {});
            out.add (obj ({ { "track", t->getName() }, { "silenced_seconds", round3 (secs) }, { "breaths_lowered", breaths },
                            { "stretches", (int) quiet.size() } }));
        }
        return obj ({ { "tracks", out } });
    }

    /** Sync: a whole stem that came out a little late or early (up to max_ms, default 50) moved back in time against
        the drums (the kick and snare, else the overheads). Only a lag that's the same all through the song counts: a
        player's feel is left alone. Tracks default to every heard bass, guitar, keys and percussion track. */
    juce::var syncStems (const juce::var& a)
    {
        const bool solo = session.anySolo();
        juce::Array<te::AudioTrack*> refs;
        for (auto* t : session.tracks()) if (Session::heard (*t, solo) && (Session::role (*t) == "Kick" || Session::role (*t) == "Snare")) refs.add (t);
        if (refs.isEmpty()) for (auto* t : session.tracks()) if (Session::heard (*t, solo) && (Session::role (*t) == "Overheads" || Session::role (*t) == "Drums")) refs.add (t);
        if (refs.isEmpty()) throw CommandError ("sync needs drums to line up to (a kick, snare, overheads or drums track)");
        const double rate = Session::stemRate (*refs[0]), len = session.length().inSeconds();
        std::vector<float> ref ((size_t) (len * rate), 0.0f);
        for (auto* r : refs)
        {
            if (std::abs (Session::stemRate (*r) - rate) > 1.0) continue;
            auto m = Session::stemMono (*r, 0.0, len, rate);
            for (size_t i = 0; i < ref.size() && i < m.size(); ++i) ref[i] += m[i];
        }
        juce::Array<te::AudioTrack*> which;
        if (auto* arr = a.getProperty ("tracks", {}).getArray()) for (auto& v : *arr) which.add (&track (obj ({ { "track", v } })));
        else
            for (auto* t : session.tracks())
                if (Session::heard (*t, solo) && juce::StringArray { "Bass", "Rhythm Guitar", "Lead Guitar", "Acoustic Guitar", "Keys", "Piano",
                                                                     "Synth", "Percussion" }.contains (Session::role (*t)))
                    which.add (t);
        const int maxMs = juce::jlimit (5, 100, (int) a.getProperty ("max_ms", 50));
        juce::Array<juce::var> out;
        for (auto* t : which)
        {
            if (std::abs (Session::stemRate (*t) - rate) > 1.0) continue;
            auto lag = cleanup::stemLag (Session::stemMono (*t, 0.0, len, rate), ref, rate, maxMs);
            if (lag.ms == 0.0) { out.add (obj ({ { "track", t->getName() }, { "moved_ms", 0 } })); continue; }
            bool room = true;
            for (auto* c : t->getClips()) room = room && c->getPosition().getStart().inSeconds() - lag.ms / 1000.0 >= 0.0;
            if (! room)
            {
                out.add (obj ({ { "track", t->getName() }, { "moved_ms", 0 }, { "late_ms", lag.ms },
                                { "why", "it starts at 0:00, so it can't move earlier: give the song a lead-in first (song lead_in)" } }));
                continue;
            }
            const auto why = t->getName() + " came out " + juce::String (std::abs (lag.ms), 0) + " ms " + (lag.ms > 0 ? "late" : "early")
                             + " against the drums, the same all through the song: moved back in time";
            for (auto* c : t->getClips())
                recorded ("nudge-clip", obj ({ { "clip", c->itemID.toString() }, { "ms", -lag.ms }, { "reason", why } }), {});
            out.add (obj ({ { "track", t->getName() }, { "moved_ms", -lag.ms }, { "sure", round3 (lag.sure) } }));
        }
        return obj ({ { "tracks", out }, { "against", refs[0]->getName() } });
    }

    /** The end of a mix: the master level set so the mix's true peak lands at `peak_db` (default -6 dBFS),
        headroom for a mastering chain later. Renders the mix to measure it; one change with its reason. */
    static inline const juce::Identifier mixLevelId { "cdMixLevel" };
    juce::var headroom (const juce::var& a)
    {
        if (session.tracks().isEmpty()) throw CommandError ("the session is empty: add stems first");
        const double target = (double) a.getProperty ("peak_db", -6.0);
        auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("crucible_headroom", ".wav", false);
        if (! session.renderMix (tmp, 32)) throw CommandError ("the mix couldn't be rendered to measure it");
        const double peak = truePeakDb (tmp);
        tmp.deleteFile();
        if (peak <= -99.0) throw CommandError ("the mix is silent");
        // the master fader goes up to +6 dB; past that, a Mix level trim at the end of the mix's own chain (before any
        // mastering) takes the rest, so the mix always ends at the target and reaches MASTER at a healthy level
        CDEffect* lift = nullptr;
        for (auto* fx : session.masterChain()) if ((bool) fx->state[mixLevelId]) lift = fx;
        const double liftWas = lift != nullptr ? lift->stored (lift->indexOf ("gain_db")) : 0.0;
        const double was = session.masterVolumeDb();
        const double wanted = was + liftWas + (target - peak);
        const double now = juce::jlimit (-60.0, 6.0, std::round (wanted * 10.0) / 10.0);
        const double liftNow = juce::jlimit (0.0, 24.0, std::round ((wanted - now) * 10.0) / 10.0);
        const double expected = peak + (now + liftNow - was - liftWas);
        juce::String reason = "The mix peaks at " + juce::String (peak, 1) + " dBFS (true peak); the master level goes from "
                              + juce::String (was, 1) + " to " + juce::String (now, 1) + " dB so it ends at " + juce::String (expected, 1)
                              + " dBFS, leaving headroom for mastering";
        if (liftNow > 0.05) reason << " (the master level stops at +6 dB: a Mix level trim adds the other " + juce::String (liftNow, 1) + " dB)";
        if (std::abs (now - was) >= 0.05)
            recorded ("set-master", obj ({ { "volume_db", now }, { "reason", reason } }), {});
        if (lift != nullptr && liftNow < 0.05)   // the fader does it alone: an idle trim in the chain only puzzles
            recorded ("remove-effect", obj ({ { "track", "master" }, { "effect", lift->itemID.toString() }, { "by_crucible", true },
                                              { "reason", "Mix level: the master fader reaches the level by itself, so the extra trim isn't needed" } }), {});
        else if (std::abs (liftNow - liftWas) >= 0.05)
        {
            const juce::String why = "Mix level: the tracks sum " + juce::String (liftNow, 1) + " dB under where the mix should end, more than the master "
                                     "fader can add (+6 dB), so this trim at the end of the mix's chain brings it up to " + juce::String (expected, 1)
                                     + " dBFS. Nothing in the mix changes but its level";
            if (lift != nullptr)
                recorded ("set-effect", obj ({ { "track", "master" }, { "effect", lift->itemID.toString() }, { "settings", obj ({ { "gain_db", liftNow } }) }, { "reason", why } }), {});
            else
            {
                int at = 0;   // after the mix's own effects, before the mastering stages
                auto chain = session.masterChain();
                for (int i = 0; i < chain.size(); ++i) if (! (bool) chain[i]->state["cdMastering"]) at = i + 1;
                auto r = recorded ("add-effect", obj ({ { "track", "master" }, { "type", "trim" }, { "position", at + 1 },
                                                        { "settings", obj ({ { "gain_db", liftNow } }) }, { "reason", why } }), {});
                for (auto* fx : session.masterChain())
                    if (fx->itemID.toString() == r.getProperty ("id", "").toString()) fx->state.setProperty (mixLevelId, true, nullptr);
            }
        }
        return obj ({ { "true_peak_db", round3 (peak) }, { "master_was_db", round3 (was) }, { "master_db", round3 (now) }, { "mix_level_db", round3 (liftNow) },
                      { "peak_now_db", round3 (expected) }, { "target_db", target } });
    }

    /** Gain staging: each stem's input trim set so it reaches its chain at `target_db` (RMS of the parts that play,
        default -18 dBFS) with peaks no higher than `peak_ceiling_db` (default -6). With keep_balance (default) each
        fader moves the other way, so what you hear stays balanced while the effects see even levels.
        Each trim is its own change in CHANGES, with its reason. */
    juce::var gainStage (const juce::var& a)
    {
        const double target = (double) a.getProperty ("target_db", -18.0), ceiling = (double) a.getProperty ("peak_ceiling_db", -6.0);
        const bool keep = (bool) a.getProperty ("keep_balance", true);
        juce::Array<te::AudioTrack*> which;
        if (auto* names = a.getProperty ("tracks", {}).getArray())
            for (auto& n : *names) which.add (&track (obj ({ { "track", n } })));
        else which = session.tracks();
        struct Plan { te::AudioTrack* t; Session::StemLevel lvl; double trim, was; bool capped; CDEffect* existing; };
        std::vector<Plan> plans;
        juce::Array<juce::var> staged;
        for (auto* t : which)
        {
            const auto lvl = Session::stemLevel (*t);
            if (! lvl.ok) continue;
            double trim = target - lvl.rmsDb;
            const bool capped = lvl.peakDb + trim > ceiling;
            if (capped) trim = ceiling - lvl.peakDb;
            trim = juce::jlimit (-24.0, 24.0, std::round (trim * 10.0) / 10.0);
            auto* existing = Session::trimOf (*t);
            const double was = existing != nullptr ? existing->stored (existing->indexOf ("gain_db")) : 0.0;
            plans.push_back ({ t, lvl, trim, was, capped, existing });
            staged.add (obj ({ { "track", t->getName() }, { "rms_db", round3 (lvl.rmsDb) }, { "peak_db", round3 (lvl.peakDb) },
                               { "trim_db", trim }, { "was_db", round3 (was) } }));
        }
        // the faders take the trims back; if one would go past its top (+6 dB), every fader comes down by
        // the same amount instead, so the balance holds (the whole mix is a little quieter, nothing else changes)
        double shift = 0;
        if (keep)
        {
            const double top = 6.0;
            double highest = -1000;
            for (auto* t : session.tracks())
            {
                double v = Session::volumeDb (*t);
                for (auto& p : plans) if (p.t == t) v -= p.trim - p.was;
                highest = juce::jmax (highest, v);
            }
            if (highest > top) shift = top - highest;
        }
        for (auto& p : plans)
        {
            const double delta = p.trim - p.was;
            if (std::abs (delta) < 0.1 && p.existing != nullptr) continue;
            auto* t = p.t;
            juce::String reason = t->getName() + " averages " + juce::String (p.lvl.rmsDb, 1) + " dBFS (peaks " + juce::String (p.lvl.peakDb, 1)
                                  + "); a trim of " + (p.trim >= 0 ? "+" : "") + juce::String (p.trim, 1) + " dB brings it to "
                                  + juce::String (p.lvl.rmsDb + p.trim, 1) + " dBFS before its effects, so the compressor and the other level-driven effects respond as they're set";
            if (p.capped) reason << " (held to keep its peaks under " << juce::String (ceiling, 0) << " dBFS)";
            const auto id = t->itemID.toString();
            if (p.existing == nullptr)
                recorded ("add-effect", obj ({ { "track", id }, { "type", "trim" }, { "position", 1 }, { "settings", obj ({ { "gain_db", p.trim } }) }, { "reason", reason } }), {});
            else
                recorded ("set-effect", obj ({ { "track", id }, { "effect", p.existing->itemID.toString() }, { "settings", obj ({ { "gain_db", p.trim } }) }, { "reason", reason } }), {});
        }
        if (keep)
            for (auto* t : session.tracks())
            {
                double move = shift;
                for (auto& p : plans) if (p.t == t) move -= p.trim - p.was;
                if (std::abs (move) < 0.05) continue;
                recorded ("set-track", obj ({ { "track", t->itemID.toString() }, { "change_db", move },
                                             { "reason", shift != 0 ? "The faders take back the trims (all " + juce::String (-shift, 1)
                                                                        + " dB lower so none goes past its top), so " + t->getName() + " sits where it was in the mix"
                                                                    : "The fader takes back the trim, so " + t->getName() + " sits where it was in the mix" } }), {});
            }
        return obj ({ { "target_db", target }, { "peak_ceiling_db", ceiling }, { "keep_balance", keep }, { "fader_shift_db", round3 (shift) }, { "tracks", staged } });
    }

    //==============================================================================
    juce::var describe()
    {
        juce::Array<juce::var> tr;
        int n = 0;
        bool anySolo = false;
        for (auto* t : session.tracks()) anySolo = anySolo || t->isSolo (false);
        for (auto* f : session.folders()) anySolo = anySolo || f->isSolo (false);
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
                if (auto* ac = dynamic_cast<te::AudioClipBase*> (c); ac != nullptr && (ac->getFadeIn() > te::TimeDuration() || ac->getFadeOut() > te::TimeDuration()))
                {
                    auto* o = cl.getReference (cl.size() - 1).getDynamicObject();
                    o->setProperty ("fade_in", round3 (ac->getFadeIn().inSeconds()));
                    o->setProperty ("fade_out", round3 (ac->getFadeOut().inSeconds()));
                    o->setProperty ("fade_shapes", Session::fadeShapeName (ac->getFadeInType()) + " in, " + Session::fadeShapeName (ac->getFadeOutType()) + " out");
                }
            }
            tr.add (obj ({ { "number", ++n }, { "id", t->itemID.toString() }, { "name", t->getName() },
                           { "volume_db", round3 (Session::volumeDb (*t)) }, { "pan", round3 (Session::pan (*t)) },
                           { "mute", t->isMuted (false) }, { "solo", t->isSolo (false) },
                           { "heard", Session::heard (*t, anySolo) },
                           { "role", Session::role (*t) },
                           { "folder", t->getParentFolderTrack() != nullptr ? juce::var (t->getParentFolderTrack()->getName()) : juce::var() },
                           { "trim_db", [t] { auto* tr = Session::trimOf (*t); return tr != nullptr ? juce::var (round3 (tr->stored (tr->indexOf ("gain_db")))) : juce::var(); }() },
                           { "chain", describeChain (*t) },
                           { "clips", cl } }));
        }
        auto& tp = session.transport();
        return obj ({ { "app", appName }, { "version", CD_DAW_VERSION }, { "build", CD_DAW_BUILD },
                      { "file", session.file().getFullPathName() }, { "project", session.projectFolder().getFullPathName() }, { "saved", ! session.edit().hasChangedSinceSaved() },
                      { "length", round3 (session.length().inSeconds()) },
                      { "playhead", round3 (tp.getPosition().inSeconds()) }, { "playing", tp.isPlaying() },
                      { "song", describeSong() },
                      { "sections", describeSections() }, { "markers", describeMarkers() }, { "notes", describeNotes() }, { "folders", describeFolders() },
                      { "review_request", session.edit().state.getProperty ("cdReviewRequest").toString() },
                      { "suggest_request", (bool) session.edit().state.getProperty ("cdSuggestRequest", false) },
                      { "sample_rate", session.edit().engine.getDeviceManager().getSampleRate() },
                      { "references", [this] { juce::Array<juce::var> r; for (auto& f : session.references()) r.add (f.getFullPathName()); return r; }() },
                      { "active_reference", session.activeReference().getFullPathName() },
                      { "versions", juce::var (session.versions()) }, { "current_version", session.currentVersion() },
                      { "pending_changes", session.pendingChanges() },
                      { "master", obj ({ { "volume_db", round3 (session.masterVolumeDb()) }, { "chain", describeChainOf (session.masterChain()) } }) },
                      { "tracks", tr } });
    }

    static juce::var describeEffect (CDEffect& fx, int number)
    {
        auto* settings = new juce::DynamicObject();
        auto& defs = fx.getParamDefs();
        for (int i = 0; i < (int) defs.size(); ++i)
            if (juce::String (defs[(size_t) i].id) != "mix") settings->setProperty (defs[(size_t) i].id, round3 (fx.stored (i)));
        auto r = obj ({ { "number", number }, { "id", fx.itemID.toString() }, { "type", juce::String (fx.kind()) },
                        { "on", fx.isEnabled() }, { "mix", round3 (fx.stored (fx.indexOf ("mix"))) }, { "settings", juce::var (settings) } });
        if (fx.isSectionEffect())
        {
            juce::Array<juce::var> secs;
            for (auto& r : fx.sections()) secs.add (obj ({ { "start", round3 (r.getStart()) }, { "end", round3 (r.getEnd()) } }));
            r.getDynamicObject()->setProperty ("section", secs);
        }
        if (fx.keyed())
        {
            auto* k = Session::keyOf (fx);
            r.getDynamicObject()->setProperty ("key", k ? juce::var (k->getName()) : juce::var());
        }
        if (auto* pf = dynamic_cast<PitchEffect*> (&fx))
        {
            pf->checkSettings();
            r.getDynamicObject()->setProperty ("did", pf->summary());
        }
        if (auto* co = dynamic_cast<CompressorEffect*> (&fx); co != nullptr && co->fromBeforeModes())
            r.getDynamicObject()->setProperty ("before_modes", true);
        if (auto* eq = dynamic_cast<EqEffect*> (&fx); eq != nullptr && eq->fromBeforeCharacters())
            r.getDynamicObject()->setProperty ("before_modes", true);   // an EQ from before the characters (Clean)   // saved before the modes: the plain (Digital, hard knee) sound
        if (auto* rv = dynamic_cast<ReverbEffect*> (&fx))
        {
            if (rv->syncNeverSet()) r.getDynamicObject()->setProperty ("before_sync", true);
            if (const auto beats = rv->tailInBeats(); beats.isNotEmpty())   // what SYNC makes of size and predelay_ms
                r.getDynamicObject()->setProperty ("tail", beats + " (" + juce::String (rv->timingNow().decay, 2) + " s after a " + juce::String (juce::roundToInt (rv->timingNow().predelayMs)) + " ms pre-delay)");
        }
        if (auto* cu = dynamic_cast<CleanupEffect*> (&fx))
        {
            const auto [secs, breaths] = cu->totals();
            r.getDynamicObject()->setProperty ("silenced_seconds", round3 (secs));
            r.getDynamicObject()->setProperty ("breaths_lowered", breaths);
        }
        return r;
    }
    static juce::var describeChain (te::AudioTrack& t) { return describeChainOf (Session::chain (t)); }
    static juce::var describeChainOf (const juce::Array<CDEffect*>& c)
    {
        juce::Array<juce::var> out;
        int n = 0;
        for (auto* fx : c) out.add (describeEffect (*fx, ++n));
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
    /** A number for reading: two decimals at most, no trailing zeros ("5.300000667572021" is 5.3). */
    static juce::String shortNumber (double v)
    {
        auto t = juce::String (v, 2);
        if (t.containsChar ('.')) t = t.trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
        return t == "-0" ? juce::String ("0") : t;
    }

    juce::var describeChanges()
    {
        juce::Array<juce::var> out;
        for (auto& c : session.changes)
            out.add (obj ({ { "id", c.id }, { "what", c.what }, { "reason", c.reason },
                            { "status", c.status == Change::pending ? "pending" : c.status == Change::kept ? "kept" : "rejected" },
                            { "by_claude", c.byClaude },
                            { "can_reject", ! c.inverse.isVoid() } }));
        return obj ({ { "changes", out }, { "pending", session.pendingChanges() } });
    }

private:
    /** Runs a change and records it (with its reason and how to take it back) for the CHANGES panel. */
    juce::var recorded (const juce::String& command, const juce::var& a, const juce::String& batchReason)
    {
        auto inverse = inverseBefore (command, a);
        auto result = change (command, a);
        inverse = inverseAfter (command, a, result, inverse);
        auto reason = a.getProperty ("reason", "").toString();
        if (reason.isEmpty()) reason = batchReason;
        session.addChange (summary (command, a), reason, inverse);
        return result;
    }

    /** What a change did, in a line. */
    juce::String summary (const juce::String& command, const juce::var& a)
    {
        juce::String who;
        if (a.hasProperty ("track") || a.hasProperty ("folder")) { try { who = ownerName (a); } catch (...) { who = a["track"].toString(); } }
        juce::StringArray bits;
        if (auto* o = a.getDynamicObject())
            for (auto& nv : o->getProperties())
            {
                const auto k = nv.name.toString();
                if (k == "command" || k == "track" || k == "folder" || k == "reason") continue;
                if (auto* so = nv.value.getDynamicObject())
                {
                    for (auto& sv : so->getProperties()) bits.add (sv.name.toString() + " " + (sv.value.isDouble() ? shortNumber (sv.value) : juce::JSON::toString (sv.value, true)));
                }
                else if (! nv.value.isArray())
                    bits.add (k + " " + (nv.value.isDouble() ? shortNumber (nv.value) : juce::JSON::toString (nv.value, true).unquoted()));
            }
        return (who.isNotEmpty() ? who + ": " : juce::String()) + command + (bits.isEmpty() ? juce::String() : "  " + bits.joinIntoString (", "));
    }

    /** How to take a change back, worked out before it's made. Void: it can only be undone. */
    juce::var inverseBefore (const juce::String& command, const juce::var& a)
    {
        try
        {
            if (command == "set-track")
            {
                auto& t = track (a);
                auto* o = new juce::DynamicObject();
                o->setProperty ("command", "set-track"); o->setProperty ("track", t.itemID.toString());
                if (a.hasProperty ("volume_db") || a.hasProperty ("change_db")) o->setProperty ("volume_db", Session::volumeDb (t));
                if (a.hasProperty ("pan")) o->setProperty ("pan", Session::pan (t));
                if (a.hasProperty ("mute")) o->setProperty ("mute", t.isMuted (false));
                if (a.hasProperty ("solo")) o->setProperty ("solo", t.isSolo (false));
                if (a.hasProperty ("name")) o->setProperty ("name", t.getName());
                if (a.hasProperty ("role")) o->setProperty ("role", Session::role (t));
                return juce::Array<juce::var> { juce::var (o) };
            }
            if (command == "set-effect")
            {
                auto& fx = effect (a);
                auto* settings = new juce::DynamicObject();
                if (auto* so = a.getProperty ("settings", {}).getDynamicObject())
                    for (auto& nv : so->getProperties())
                        if (int i = fx.indexOf (nv.name.toString()); i >= 0) settings->setProperty (nv.name, fx.stored (i));
                auto* o = new juce::DynamicObject();
                o->setProperty ("command", "set-effect"); o->setProperty ("track", ownerId (fx)); o->setProperty ("effect", fx.itemID.toString());
                o->setProperty ("settings", juce::var (settings));
                if (a.hasProperty ("mix")) o->setProperty ("mix", fx.stored (fx.indexOf ("mix")));
                if (a.hasProperty ("on")) o->setProperty ("on", fx.isEnabled());
                if (a.hasProperty ("key")) { auto* k = Session::keyOf (fx); o->setProperty ("key", k ? juce::var (k->itemID.toString()) : juce::var ("none")); }
                return juce::Array<juce::var> { juce::var (o) };
            }
            if (command == "remove-effect")
            {
                auto& fx = effect (a);
                auto* settings = new juce::DynamicObject();
                for (int i = 0; i < (int) fx.getParamDefs().size(); ++i)
                    if (juce::String (fx.getParamDefs()[(size_t) i].id) != "mix") settings->setProperty (fx.getParamDefs()[(size_t) i].id, fx.stored (i));
                auto step = obj ({ { "command", "add-effect" }, { "track", ownerId (fx) }, { "type", juce::String (fx.kind()) },
                                   { "position", Session::chainOf (fx).indexOf (&fx) + 1 }, { "settings", juce::var (settings) },
                                   { "mix", fx.stored (fx.indexOf ("mix")) }, { "on", fx.isEnabled() } });
                if (fx.keyed()) step.getDynamicObject()->setProperty ("key", Session::keyOf (fx) ? juce::var (Session::keyOf (fx)->itemID.toString()) : juce::var ("none"));
                return juce::Array<juce::var> { step };
            }
            if (command == "move-effect")
            {
                auto& fx = effect (a);
                return juce::Array<juce::var> { obj ({ { "command", "move-effect" }, { "track", ownerId (fx) }, { "effect", fx.itemID.toString() },
                                                       { "position", Session::chainOf (fx).indexOf (&fx) + 1 } }) };
            }
            if (command == "adjust-master")
            {
                auto* o = new juce::DynamicObject();
                o->setProperty ("command", "adjust-master");
                for (auto& [arg, prop, lo, hi] : masterAdjusts())
                    if (a.hasProperty (arg)) o->setProperty (arg, session.edit().state.hasProperty (prop) ? session.edit().state[prop] : juce::var ("auto"));
                return juce::Array<juce::var> { juce::var (o) };
            }
            if (command == "set-master")
                return juce::Array<juce::var> { obj ({ { "command", "set-master" }, { "volume_db", round3 (session.masterVolumeDb()) } }) };
            if (command == "fade-clip")
            {
                auto& c = clip (a);
                auto* ac = dynamic_cast<te::AudioClipBase*> (&c);
                if (ac == nullptr) return {};
                return juce::Array<juce::var> { obj ({ { "command", "fade-clip" }, { "clip", c.itemID.toString() },
                    { "fade_in", ac->getFadeIn().inSeconds() }, { "fade_out", ac->getFadeOut().inSeconds() },
                    { "shape_in", Session::fadeShapeName (ac->getFadeInType()) }, { "shape_out", Session::fadeShapeName (ac->getFadeOutType()) } }) };
            }
            if (command == "move-clip" || command == "nudge-clip" || command == "clip-to-track")
            {
                auto& c = clip (a);
                juce::Array<juce::var> steps;
                if (command == "clip-to-track")
                    if (auto* tr = dynamic_cast<te::Track*> (c.getClipTrack()))
                        steps.add (obj ({ { "command", "clip-to-track" }, { "clip", c.itemID.toString() }, { "track", tr->itemID.toString() } }));
                steps.add (obj ({ { "command", "move-clip" }, { "clip", c.itemID.toString() }, { "start", c.getPosition().getStart().inSeconds() } }));
                return steps;
            }
        }
        catch (const CommandError&) {}   // the change itself will report the problem
        return {};
    }
    /** Changes that make something new are taken back by removing what they made. */
    juce::var inverseAfter (const juce::String& command, const juce::var&, const juce::var& result, juce::var inverse)
    {
        if (command == "add-effect")
            if (auto fx = te::findPluginForID (session.edit(), te::EditItemID::fromString (result["id"].toString())); fx != nullptr)
                return juce::Array<juce::var> { obj ({ { "command", "remove-effect" }, { "track", fx->getOwnerTrack() ? fx->getOwnerTrack()->itemID.toString() : juce::String ("master") },
                                                       { "effect", result["id"] } }) };
        if (command == "add-clip")
            return juce::Array<juce::var> { obj ({ { "command", "delete-clip" }, { "clip", result["clip"] } }) };
        if (command == "add-stems")
        {
            juce::Array<juce::var> steps;
            if (auto* ids = result["clips"].getArray())
                for (auto& id : *ids)
                    if (auto* c = te::findClipForID (session.edit(), te::EditItemID::fromString (id.toString())))
                        if (auto* t = dynamic_cast<te::Track*> (c->getClipTrack()))
                            steps.add (obj ({ { "command", "delete-track" }, { "track", t->itemID.toString() } }));
            return steps;
        }
        return inverse;
    }

    juce::var keepOrReject (const juce::String& command, const juce::var& a)
    {
        const auto which = a.getProperty ("change", "").toString();
        juce::Array<Change*> targets;
        if (which == "all" || which.isEmpty())
        {
            if (command == "reject" && which.isEmpty()) throw CommandError ("say which change to reject (its id), or \"all\"");
            for (auto& c : session.changes) if (c.status == Change::pending) targets.add (&c);
        }
        else if (auto* c = session.findChange (which.getIntValue())) targets.add (c);
        else throw CommandError ("there's no change " + which.toStdString());
        int done = 0;
        juce::StringArray couldnt;
        if (command == "keep")
            for (auto* c : targets) { c->status = Change::kept; ++done; }
        else
        {
            // newest first, so changes that build on each other come apart in the right order
            std::sort (targets.begin(), targets.end(), [] (Change* x, Change* y) { return x->id > y->id; });
            for (auto* c : targets)
            {
                if (c->status == Change::rejected) continue;
                if (c->inverse.isVoid()) { couldnt.add (juce::String (c->id)); continue; }
                session.edit().getUndoManager().beginNewTransaction ("Reject: " + c->what);
                try
                {
                    for (auto& st : *c->inverse.getArray()) change (st["command"].toString(), st);
                    c->status = Change::rejected;
                    ++done;
                }
                catch (const std::exception&) { couldnt.add (juce::String (c->id)); }
            }
        }
        if (session.onChangesChanged) session.onChangesChanged();
        auto r = describeChanges();
        r.getDynamicObject()->setProperty (command == "keep" ? "kept" : "rejected", done);
        if (! couldnt.isEmpty()) r.getDynamicObject()->setProperty ("only_undo", "changes " + couldnt.joinIntoString (", ") + " can only be taken back with undo");
        r.getDynamicObject()->setProperty ("session", describe());
        return r;
    }

    juce::var references (const juce::var& a)
    {
        const auto action = a.getProperty ("action", "list").toString();
        if (action == "add")
        {
            auto f = fileArg (a, "path");
            if (f.isDirectory()) { for (auto& k : audioFilesIn ({ f.getFullPathName() })) session.addReference (k); }
            else if (! session.addReference (f)) throw CommandError ("that isn't an audio file");
        }
        else if (action == "remove") session.removeReference (fileArg (a, "path"));
        else if (action == "select")
        {
            auto f = absolute (a.getProperty ("path", "").toString());
            if (! session.references().contains (f)) throw CommandError ("that isn't one of the session's references (add it first)");
            session.setActiveReference (f);
        }
        else if (action != "list" && action != "check") throw CommandError ("references action is list, add, remove, select or check");
        juce::Array<juce::var> refs;
        for (auto& f : session.references()) refs.add (f.getFullPathName());
        auto out = obj ({ { "references", refs }, { "active", session.activeReference().getFullPathName() } });
        // a reference that's added, picked or asked about: how well it fits the song, shown in CHANGES
        if ((action == "add" || action == "select" || action == "check") && session.activeReference().existsAsFile())
        {
            auto fit = RefFit::check (run ("session", {}), session.activeReference());
            RefFit::store (session.edit().state, fit);
            if (session.onChangesChanged) session.onChangesChanged();
            out.getDynamicObject()->setProperty ("fit", fit);
        }
        return out;
    }

    juce::var versionsCmd (const juce::var& a)
    {
        const auto action = a.getProperty ("action", "list").toString();
        const auto name = a.getProperty ("name", "").toString().trim();
        if (action == "save")
        {
            if (name.isEmpty()) throw CommandError ("give the version a name");
            session.saveVersion (name);
        }
        else if (action == "load")
        {
            if (! session.loadVersion (name)) throw CommandError ("there's no version '" + name.toStdString() + "'");
        }
        else if (action == "delete") session.deleteVersion (name);
        else if (action != "list") throw CommandError ("versions action is list, save, load or delete");
        return obj ({ { "versions", juce::var (session.versions()) }, { "current", session.currentVersion() } });
    }

    juce::var change (const juce::String& command, const juce::var& a)
    {
        if (command == "folders")
        {
            const auto action = a.getProperty ("action", "group").toString();
            if (action == "group") session.placeInFolders();
            else if (action == "ungroup") session.removeFolders();
            else throw CommandError ("folders action is group or ungroup");
            return obj ({ { "folders", describeFolders() } });
        }
        if (command == "set-folder")
        {
            auto& f = folder (a);
            if (a.hasProperty ("volume_db")) Session::setFolderVolumeDb (f, (double) a["volume_db"]);
            else if (a.hasProperty ("change_db")) Session::setFolderVolumeDb (f, Session::folderVolumeDb (f) + (double) a["change_db"]);
            if (a.hasProperty ("mute")) Session::setFolderMute (f, (bool) a["mute"]);
            if (a.hasProperty ("solo")) Session::setFolderSolo (f, (bool) a["solo"]);
            return obj ({ { "folders", describeFolders() } });
        }
        if (command == "add-effect")
        {
            const auto type = a.getProperty ("type", "").toString();
            const int pos = a.hasProperty ("position") ? (int) a["position"] - 1 : -1;
            auto* bus = busArg (a);
            auto* fx = isMaster (a) ? session.addMasterEffect (type, pos) : bus != nullptr ? Session::addBusEffect (*bus, type, pos)
                                                                        : Session::addEffect (track (a), type, pos);
            if (fx == nullptr)
            {
                juce::StringArray kinds; for (auto& et : effectTypes()) kinds.add (et.kind);
                throw CommandError ("no effect type '" + type.toStdString() + "'. Types: " + kinds.joinIntoString (", ").toStdString());
            }
            Session::clearRemoved (*fx);   // added back: no longer "removed on purpose"
            applyEffectSettings (*fx, a);
            return describeEffect (*fx, Session::chainOf (*fx).indexOf (fx) + 1);
        }
        if (command == "set-effect")
        {
            auto& fx = effect (a);
            applyEffectSettings (fx, a);
            return describeEffect (fx, Session::chainOf (fx).indexOf (&fx) + 1);
        }
        if (command == "remove-effect")
        {
            auto& fx = effect (a);
            const juce::String k (fx.kind());
            const auto who = ownerName (a);
            if ((bool) a.getProperty ("by_crucible", false)) Session::removeEffect (fx);   // Crucible's own housekeeping
            else Session::removeOnPurpose (fx);                                            // you (or Claude, with your OK): REFINE leaves it out
            return obj ({ { "removed", k }, { "track", who } });
        }
        if (command == "move-effect")
        {
            auto& fx = effect (a);
            if (! a.hasProperty ("position")) throw CommandError ("move-effect needs position (1 = first in the chain)");
            Session::moveEffect (fx, (int) a["position"] - 1);
            return describeChainOf (Session::chainOf (fx));
        }
        if (command == "adjust-master")
        {   // how the next MASTER is made (it builds its own chain): kept until the reference changes
            auto& st = session.edit().state;
            int n = 0;
            for (auto& [arg, prop, lo, hi] : masterAdjusts())
                if (a.hasProperty (arg))
                {
                    ++n;
                    if (a[arg].toString() == "auto") st.removeProperty (prop, &session.edit().getUndoManager());
                    else st.setProperty (prop, juce::jlimit (lo, hi, (double) a[arg]), &session.edit().getUndoManager());
                }
            if (n == 0) throw CommandError ("adjust-master needs width_db (-4 to 4), clippers (0 to 1.5) or glue (0 to 0.4); \"auto\" gives it back to Crucible");
            return masterAdjustNow();
        }
        if (command == "set-master")
        {
            if (a.hasProperty ("volume_db")) session.setMasterVolumeDb ((double) a["volume_db"]);
            else if (a.hasProperty ("change_db")) session.setMasterVolumeDb (session.masterVolumeDb() + (double) a["change_db"]);
            else throw CommandError ("set-master needs volume_db or change_db");
            return obj ({ { "volume_db", round3 (session.masterVolumeDb()) } });
        }
        if (command == "add-stems")
        {
            juce::StringArray paths;
            if (auto* arr = a.getProperty ("paths", {}).getArray())
                for (auto& p : *arr) paths.add (absolute (p.toString()).getFullPathName());
            else if (a.hasProperty ("path")) paths.add (absolute (a["path"].toString()).getFullPathName());
            auto files = audioFilesIn (paths);
            juce::Array<juce::var> lossy;
            for (int i = files.size(); --i >= 0;) if (! isLosslessFile (files[i])) { lossy.insert (0, files[i].getFileName()); files.remove (i); }
            if (files.isEmpty()) throw CommandError (lossy.isEmpty() ? "no audio files there (WAV, AIFF, FLAC, CAF, or a folder of them)" : losslessNote);
            auto made = session.addStems (files, te::TimePosition::fromSeconds (seconds (a, "start", 0.0)));
            juce::Array<juce::var> ids;
            for (auto* c : made) ids.add (c->itemID.toString());
            auto r = obj ({ { "added", made.size() }, { "clips", ids } });
            if (! lossy.isEmpty()) { r.getDynamicObject()->setProperty ("skipped_lossy", lossy); r.getDynamicObject()->setProperty ("note", losslessNote); }
            return r;
        }
        if (command == "add-clip")
        {
            auto& t = track (a);
            auto f = fileArg (a, "path");
            auto* c = session.addClip (t, f, te::TimePosition::fromSeconds (seconds (a, "start", 0.0)));
            if (c == nullptr) throw CommandError (! isLosslessFile (f) ? std::string (losslessNote) : "couldn't read " + f.getFullPathName().toStdString() + " as audio");
            return obj ({ { "clip", c->itemID.toString() } });
        }
        if (command == "move-clip")
        {
            auto& c = clip (a);
            if (! a.hasProperty ("start")) throw CommandError ("move-clip needs start (seconds)");
            Session::moveClip (c, te::TimePosition::fromSeconds (seconds (a, "start", 0.0)));
            return clipInfo (c);
        }
        if (command == "fade-clip")
        {   // fade_in / fade_out in seconds (0 = none), shape_in / shape_out: linear, fast, slow, s-curve
            auto& c = clip (a);
            auto* ac = dynamic_cast<te::AudioClipBase*> (&c);
            if (ac == nullptr) throw CommandError ("that clip can't fade");
            if (! a.hasProperty ("fade_in") && ! a.hasProperty ("fade_out") && ! a.hasProperty ("shape_in") && ! a.hasProperty ("shape_out"))
                throw CommandError ("fade-clip needs fade_in and/or fade_out (seconds), or shape_in / shape_out");
            for (auto* k : { "shape_in", "shape_out" })
                if (a.hasProperty (k) && ! Session::fadeShapes().contains (a[k].toString().toLowerCase()))
                    throw CommandError (std::string (k) + " is linear, fast, slow or s-curve");
            // a fade in starts where the sound starts, a fade out ends where it ends (silence at that end is trimmed off)
            Session::trimSilenceFor (c, (double) a.getProperty ("fade_in", 0.0) > 0.0, (double) a.getProperty ("fade_out", 0.0) > 0.0);
            if (a.hasProperty ("fade_in") && a.hasProperty ("fade_out")) Session::setFades (c, 0.0, 0.0);   // both at once: neither squeezes the other
            Session::setFades (c, a.hasProperty ("fade_in") ? juce::jmax (0.0, seconds (a, "fade_in", 0.0)) : -1.0,
                               a.hasProperty ("fade_out") ? juce::jmax (0.0, seconds (a, "fade_out", 0.0)) : -1.0);
            if (a.hasProperty ("shape_in")) ac->setFadeInType (Session::fadeShape (a["shape_in"]));
            if (a.hasProperty ("shape_out")) ac->setFadeOutType (Session::fadeShape (a["shape_out"]));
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

    juce::var describeSong()
    {
        const auto lp = session.loop();
        return obj ({ { "tempo", round3 (session.tempo()) }, { "time_signature", session.timeSig() }, { "key", session.key() },
                      { "set_by", session.tempoKeySource().isEmpty() ? juce::String ("not yet read") : session.tempoKeySource() == "user" ? juce::String ("user") : juce::String ("read from the stems") },
                      { "loop", obj ({ { "on", session.looping() }, { "start", round3 (lp.first) }, { "end", round3 (lp.second) } }) },
                      { "lead_in", round3 (session.leadIn()) }, { "tail", round3 (session.songTail()) } });
    }
    /** The song's tempo, time signature, key and loop: shows them, or sets any that are given. */
    /** Mastering targets: list (presets and custom, which are ticked for export, which is the main one MASTER aims at),
        tick / untick for export, main, add (a custom one: name, lufs, true_peak_db, bits, sample_rate), remove (custom). */
    juce::var targetsCmd (const juce::var& a)
    {
        const auto action = a.getProperty ("action", "list").toString();
        auto& st = session.edit().state;
        auto* um = &session.edit().getUndoManager();
        auto find = [&] (const juce::String& key)
        {
            auto t = Targets::find (key);
            if (t.id.isEmpty()) throw CommandError ("no target '" + key.toStdString() + "'");
            return t;
        };
        const auto key = a.getProperty ("target", a.getProperty ("name", "")).toString();
        if (action == "tick" || action == "untick")
        {
            auto t = find (key);
            auto ids = Targets::ticked (st);
            if (action == "tick") ids.addIfNotAlreadyThere (t.id); else ids.removeString (t.id);
            Targets::setTicked (st, ids, um);
        }
        else if (action == "main") Targets::setMain (st, find (key).id, um);
        else if (action == "add")
        {
            Target t;
            t.name = a.getProperty ("name", "").toString().trim();
            if (t.name.isEmpty()) throw CommandError ("a custom target needs a name");
            if (Targets::find (t.name).id.isNotEmpty() && Targets::find (t.name).preset) throw CommandError ("that's a preset's name: choose another");
            t.id = Targets::find (t.name).id;   // the same name: changed in place
            t.lufs = (double) a.getProperty ("lufs", -14.0); t.peakDb = (double) a.getProperty ("true_peak_db", -1.0);
            t.bits = (int) a.getProperty ("bits", 24); t.rate = (double) a.getProperty ("sample_rate", 0.0);
            auto id = Targets::putCustom (t);
            auto ids = Targets::ticked (st); ids.addIfNotAlreadyThere (id); Targets::setTicked (st, ids, um);
        }
        else if (action == "remove")
        {
            auto t = find (key);
            if (t.preset) throw CommandError ("presets can't be removed (untick it instead)");
            Targets::removeCustom (t.id);
        }
        else if (action != "list") throw CommandError ("action: list, tick, untick, main, add or remove");
        juce::Array<juce::var> list;
        const auto ticked = Targets::ticked (st);
        const auto mainId = Targets::main (st).id;
        for (auto& t : Targets::all())
        {
            auto v = t.toVar();
            v.getDynamicObject()->setProperty ("ticked", ticked.contains (t.id));
            v.getDynamicObject()->setProperty ("main", t.id == mainId);
            list.add (v);
        }
        return obj ({ { "targets", juce::var (list) }, { "main", mainId } });
    }

    juce::var song (const juce::var& a)
    {
        bool user = false;
        if (a.hasProperty ("tempo"))
        {
            const double bpm = (double) a["tempo"];
            if (bpm < 20.0 || bpm > 300.0) throw CommandError ("tempo is 20 to 300 BPM");
            session.setTempo (bpm); user = true;
        }
        if (a.hasProperty ("time_signature"))
        {
            const auto ts = a["time_signature"].toString().trim();
            const int n = ts.upToFirstOccurrenceOf ("/", false, false).getIntValue(), d = ts.fromFirstOccurrenceOf ("/", false, false).getIntValue();
            if (n < 1 || n > 32 || (d != 2 && d != 4 && d != 8 && d != 16)) throw CommandError ("time_signature looks like 4/4, 3/4, 6/8 or 7/8");
            session.setTimeSig (juce::String (n) + "/" + juce::String (d)); user = true;
        }
        if (a.hasProperty ("key"))
        {
            int t = -1; bool m = false;
            if (! tempokey::parseKey (a["key"].toString(), t, m)) throw CommandError ("key looks like E, Em, F#m or Bb");
            session.setKey (tempokey::keyName (t, m)); user = true;
        }
        if (user) session.setTempoKeySource ("user");
        if (a.hasProperty ("lead_in") || a.hasProperty ("tail")) session.edit().getUndoManager().beginNewTransaction ("Lead-in and tail");
        if (a.hasProperty ("lead_in"))
        {
            const double was = session.leadIn(), want = juce::jlimit (0.0, 30.0, (double) a["lead_in"]);
            if (std::abs (want - was) >= 0.0005)
            {
                session.setLeadIn (want);
                session.addChange ("Lead-in " + juce::String (was, 2) + " s -> " + juce::String (want, 2) + " s",
                                   a.getProperty ("reason", "Silence before the song: every stem, section and marker moved together").toString(), {});
            }
        }
        if (a.hasProperty ("tail"))
        {
            session.setSongTail ((double) a["tail"]);
            session.addChange ("Tail " + juce::String (session.songTail(), 2) + " s",
                               a.getProperty ("reason", "Silence after the song, so its last chord and echoes fade away").toString(), {});
        }
        if (auto* lo = a.getProperty ("loop", {}).getDynamicObject())
        {
            auto lp = session.loop();
            if (lo->hasProperty ("start") || lo->hasProperty ("end"))
                session.setLoop (lo->hasProperty ("start") ? (double) lo->getProperty ("start") : lp.first,
                                 lo->hasProperty ("end") ? (double) lo->getProperty ("end") : lp.second);
            if (lo->hasProperty ("on")) session.setLooping ((bool) lo->getProperty ("on"));
        }
        return describeSong();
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
            auto dir = session.isProject() ? session.bouncesFolder()   // a project keeps its renders in Bounces/
                                           : juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Overlord").getChildFile ("Bounces");
            dir.createDirectory();
            auto base = session.file() != juce::File() ? session.file().getFileNameWithoutExtension() : juce::String ("Mix");
            out = dir.getNonexistentChildFile (base + " " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H%M%S"), ".wav", false);
        }
        const int bits = (int) a.getProperty ("bits", 24);
        if (bits != 16 && bits != 24 && bits != 32) throw CommandError ("bits is 16, 24 or 32 (float)");
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        const bool one = a.hasProperty ("track");
        if (one ? ! session.renderTrack (track (a), out, bits) : ! session.renderMix (out, bits))
            throw CommandError ("the render failed (" + out.getFullPathName().toStdString() + ")");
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
                      { "peak_db", db (peak) }, { "rms_db", db (n > 0 ? std::sqrt (rmsSum / (double) n) : 0.0) },
                      { "loudness", round3 (loudnessOf (out)) }, { "track", one ? juce::var (track (a).getName()) : juce::var() } });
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

    /** "master" names the master's chain. */
    static bool isMaster (const juce::var& a) { return a.getProperty ("track", {}).toString().trim().equalsIgnoreCase ("master"); }
    juce::Array<CDEffect*> chainFor (const juce::var& a)
    {
        if (isMaster (a)) return session.masterChain();
        if (auto* f = busArg (a)) return Session::busChain (*f);
        return Session::chain (track (a));
    }
    /** A folder's chain (its bus): folder = its name, or track = the folder's id (how a change is taken back). */
    te::FolderTrack* busArg (const juce::var& a)
    {
        if (a.hasProperty ("folder") && ! a.hasProperty ("track")) return &folder (a);
        const auto v = a.getProperty ("track", {}).toString().trim();
        if (v.startsWithIgnoreCase ("folder:")) return &folder (obj ({ { "folder", v.fromFirstOccurrenceOf (":", false, false).trim() } }));
        for (auto* f : session.folders()) if (f->itemID.toString() == v) return f;
        return nullptr;
    }
    juce::String ownerName (const juce::var& a)
    {
        if (isMaster (a)) return "the master";
        if (auto* f = busArg (a)) return "the " + f->getName() + " folder";
        return track (a).getName();
    }
    static juce::String ownerId (CDEffect& fx) { if (auto* t = fx.getOwnerTrack()) return t->itemID.toString(); return "master"; }
    /** An effect in a track's (or the master's) chain: its number (1 = first), its id, or its type if there's only one of it. */
    CDEffect& effect (const juce::var& a)
    {
        auto c = chainFor (a);
        struct Owner { juce::String n; juce::String getName() const { return n; } } t { ownerName (a) };
        const auto v = a.getProperty ("effect", {});
        if (c.isEmpty()) throw CommandError ("'" + t.getName().toStdString() + "' has no effects");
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
        if (s.containsOnly ("0123456789")) { auto b = a.clone(); b.getDynamicObject()->setProperty ("effect", s.getIntValue()); return effect (b); }
        throw CommandError (same.isEmpty() ? "no " + s.toStdString() + " on '" + t.getName().toStdString() + "'"
                                           : "there's more than one " + s.toStdString() + " on '" + t.getName().toStdString() + "': use its number");
    }
    void applyEffectSettings (CDEffect& fx, const juce::var& a)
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
                if (nv.name.toString() == "mode")
                {
                    if (auto* co = dynamic_cast<CompressorEffect*> (&fx)) co->modeChosen();
                    if (auto* sa = dynamic_cast<SaturationEffect*> (&fx)) sa->modeChosen();
                }
                if (nv.name.toString() == "character")
                    if (auto* eq = dynamic_cast<EqEffect*> (&fx)) eq->characterChosen();
                if (nv.value.isString() && ! nv.value.toString().containsOnly ("0123456789.-"))
                {   // a choice by its name ("mode": "Opto")
                    const auto choices = juce::StringArray::fromTokens (fx.getParamDefs()[(size_t) i].unit, "|", "");
                    int c = -1;
                    for (int k = 0; k < choices.size(); ++k) if (choices[k].equalsIgnoreCase (nv.value.toString().trim())) c = k;
                    if (c < 0) throw CommandError (nv.name.toString().toStdString() + " is one of: " + choices.joinIntoString (", ").toStdString());
                    fx.set (i, (float) c);
                    continue;
                }
                fx.set (i, (float) (double) nv.value);
            }
        if (a.hasProperty ("mix")) fx.set (fx.indexOf ("mix"), (float) (double) a["mix"]);
        if (a.hasProperty ("on")) fx.setOn ((bool) a["on"]);
        if (a.hasProperty ("section")) fx.setSections (rangesFrom (a["section"]));
        if (a.hasProperty ("key"))
        {
            if (! fx.keyed()) throw CommandError (std::string ("a ") + fx.kind() + " doesn't listen to another track (dynamic-eq and ducker do)");
            const auto k = a["key"];
            if (k.isVoid() || k.toString().isEmpty() || k.toString().equalsIgnoreCase ("none")) Session::setKey (fx, nullptr);
            else Session::setKey (fx, &track (obj ({ { "track", k } })));
        }
    }

    /** "Chorus" (each chorus), a section id, {start, end}, or a list of those; "none" or null: the whole track. */
    std::vector<juce::Range<double>> rangesFrom (const juce::var& v)
    {
        std::vector<juce::Range<double>> out;
        if (v.isVoid() || v.toString().equalsIgnoreCase ("none") || v.toString().isEmpty() && ! v.isObject() && ! v.isArray()) return out;
        auto one = [&] (const juce::var& x)
        {
            if (x.isObject())
            {
                const double a = x["start"], b = x["end"];
                if (b <= a) throw CommandError ("a section's end comes after its start");
                out.push_back ({ a, b });
                return;
            }
            auto r = session.sectionRanges (x.toString());
            if (r.empty())
            {
                juce::StringArray names; for (auto c : session.sections()) names.add (c["name"].toString());
                throw CommandError ("no section '" + x.toString().toStdString() + "'" + (names.isEmpty() ? std::string (": the song has no sections yet (sections add)")
                                                                                           : ". Sections: " + names.joinIntoString (", ").toStdString()));
            }
            out.insert (out.end(), r.begin(), r.end());
        };
        if (auto* arr = v.getArray()) for (auto& x : *arr) one (x); else one (v);
        return out;
    }

    juce::var describeSections()
    {
        juce::Array<juce::var> out;
        for (auto c : session.sections())
            out.add (obj ({ { "id", c["id"] }, { "name", c["name"] }, { "start", round3 ((double) c["start"]) }, { "end", round3 ((double) c["end"]) },
                            { "directions", c["directions"] }, { "gain_db", round3 (Session::sectionGainDb (c)) } }));
        return out;
    }
    juce::var describeMarkers()
    {
        juce::Array<juce::var> out;
        for (auto m : session.markers()) out.add (obj ({ { "id", m["id"] }, { "time", round3 ((double) m["time"]) } }));
        return out;
    }
    juce::var describeNotes()
    {
        juce::Array<juce::var> out;
        for (auto c : session.notes())
            out.add (obj ({ { "id", c["id"] }, { "text", c["text"] }, { "start", round3 ((double) c["start"]) }, { "end", round3 ((double) c["end"]) },
                            { "track", [&] { auto id = c["track"].toString(); for (auto* t : session.tracks()) if (t->itemID.toString() == id) return juce::var (t->getName()); return juce::var(); }() },
                            { "done", (bool) c["done"] } }));
        return out;
    }
    juce::var describeFolders()
    {
        juce::Array<juce::var> out;
        for (auto* f : session.folders())
        {
            juce::Array<juce::var> names;
            for (auto* t : f->getAllSubTracks (false)) names.add (t->getName());
            out.add (obj ({ { "name", f->getName() }, { "id", f->itemID.toString() }, { "volume_db", round3 (Session::folderVolumeDb (*f)) }, { "mute", f->isMuted (false) },
                            { "solo", f->isSolo (false) }, { "tracks", names }, { "chain", describeChainOf (Session::busChain (*f)) } }));
        }
        return out;
    }
    /** Song sections: list, add {name, start, end, directions}, set {section, name, start, end, directions}, remove {section}. */
    juce::var sectionsCmd (const juce::var& a)
    {
        const auto action = a.getProperty ("action", "list").toString();
        auto& um = session.edit().getUndoManager();
        if (action == "add")
        {
            const auto name = a.getProperty ("name", "").toString().trim();
            if (name.isEmpty()) throw CommandError ("give the section a name (Intro, Verse 1, Chorus...)");
            if (! a.hasProperty ("start") || ! a.hasProperty ("end")) throw CommandError ("a section needs start and end (seconds)");
            um.beginNewTransaction ("Add section");
            auto sec = session.addSection (name, (double) a["start"], (double) a["end"], a.getProperty ("directions", "").toString());
            if (a.hasProperty ("gain_db")) sec.setProperty ("gainDb", juce::jlimit (-12.0, 12.0, (double) a["gain_db"]), &um);
        }
        else if (action == "set" || action == "remove")
        {
            auto c = session.findItem (session.sectionsTree(), a.getProperty ("section", "").toString());
            if (! c.isValid()) throw CommandError ("no such section: give its id or name (sections list)");
            um.beginNewTransaction (action == "set" ? "Change section" : "Remove section");
            if (action == "remove") session.sectionsTree().removeChild (c, &um);
            else
            {
                for (auto* k : { "name", "start", "end", "directions" })
                    if (a.hasProperty (k)) c.setProperty (k, a[k], &um);
                if (a.hasProperty ("gain_db")) c.setProperty ("gainDb", juce::jlimit (-12.0, 12.0, (double) a["gain_db"]), &um);
            }
        }
        else if (action == "add-marker")
        {
            um.beginNewTransaction ("Marker");
            if (! session.addMarker ((double) a.getProperty ("time", -1.0)).isValid()) throw CommandError ("a marker needs a time inside the song, not at its very start or end");
        }
        else if (action == "move-marker" || action == "remove-marker")
        {
            auto m = session.findItem (session.markersTree(), a.getProperty ("marker", "").toString());
            if (! m.isValid()) throw CommandError ("no such marker: give its id (sections list shows the markers)");
            um.beginNewTransaction ("Marker");
            if (action == "remove-marker") session.removeMarker (m); else session.moveMarker (m, (double) a.getProperty ("time", (double) m["time"]));
        }
        else if (action != "list") throw CommandError ("sections action is list, add, set, remove, add-marker, move-marker or remove-marker");
        if (action != "list") session.syncSectionLevels();
        return obj ({ { "sections", describeSections() }, { "markers", describeMarkers() } });
    }
    /** Notes on the timeline: list, add {text, start, end, track}, done {note}, reopen {note}, remove {note}. */
    juce::var notesCmd (const juce::var& a)
    {
        const auto action = a.getProperty ("action", "list").toString();
        auto& um = session.edit().getUndoManager();
        if (action == "add")
        {
            const auto text = a.getProperty ("text", "").toString().trim();
            if (text.isEmpty() || ! a.hasProperty ("start")) throw CommandError ("a note needs text and start (seconds); end for a range");
            juce::String tid;
            if (a.hasProperty ("track") && a["track"].toString().isNotEmpty()) tid = track (a).itemID.toString();
            um.beginNewTransaction ("Add note");
            session.addNote (text, (double) a["start"], (double) a.getProperty ("end", a["start"]), tid);
        }
        else if (action == "done" || action == "reopen" || action == "remove")
        {
            auto c = session.findItem (session.notesTree(), a.getProperty ("note", "").toString());
            if (! c.isValid()) throw CommandError ("no such note: give its id (notes list)");
            um.beginNewTransaction ("Note");
            if (action == "remove") session.notesTree().removeChild (c, &um);
            else c.setProperty ("done", action == "done", &um);
        }
        else if (action != "list") throw CommandError ("notes action is list, add, done, reopen or remove");
        return obj ({ { "notes", describeNotes() } });
    }
    //==============================================================================
    // Claude's review of the mix: everything to judge it by in one answer (the context), and its findings (post),
    // shown in CHANGES. REVIEW in Crucible leaves a request Claude sees in the session.
    static juce::var measureVar (const Measure& m)
    {
        auto* bands = new juce::DynamicObject();
        for (int k = 0; k < Measure::numBands; ++k) bands->setProperty (Measure::bandNames[k], round3 (m.share[k]));
        return obj ({ { "lufs", round3 (m.lufs) }, { "true_peak_db", round3 (m.truePeakDb) }, { "peak_to_loudness_db", round3 (m.plr) },
                      { "loudness_range_lu", round3 (m.lra) }, { "punch_db", round3 (m.punchDb) }, { "side_to_mid_db", round3 (m.sideToMidDb) }, { "side_to_mid_200_2000_hz_db", round3 (m.bodyWidthDb) }, { "side_to_mid_above_2_khz_db", round3 (m.topWidthDb) }, { "band_share_db", juce::var (bands) } });
    }
    juce::String stageNow()
    {
        juce::String st = "stems";
        if (onStage) { try { st = onStage ("mix-status", {})["stage"].toString(); } catch (...) {} }
        return st == "mastered" ? "after_master" : st == "stems" ? "before_mix" : "after_mix";
    }
    /** What Crucible's own steps did that could have hurt a track, measured, for the review to check first: a review that
        only compares the finished sound to the reference can't see a sung note that was silenced or a voice cut thin
        (from "Droid - Boss Fight", Dec 2026: both were there and the review named neither). */
    juce::var whatWasDone()
    {
        juce::Array<juce::var> risks;
        auto risk = [&] (te::AudioTrack& t, const juce::String& what, const juce::String& putBack, double at = -1)
        {
            auto* o = new juce::DynamicObject();
            juce::var r (o);
            o->setProperty ("track", t.getName()); o->setProperty ("type", Session::role (t)); o->setProperty ("what", what);
            if (at >= 0) o->setProperty ("time", round3 (at));
            o->setProperty ("put_back", putBack);
            risks.add (r);
        };
        auto clock = [] (double s) { return juce::String ((int) s / 60) + ":" + juce::String (std::fmod (s, 60.0), 1).paddedLeft ('0', 4); };
        const bool solo = session.anySolo();
        for (auto* t : session.tracks())
        {
            if (! Session::heard (*t, solo)) continue;
            // 1. Clean-up: a stretch it silenced where the stem isn't far under its own loud parts
            if (auto* cu = dynamic_cast<CleanupEffect*> (Session::firstOfKind (*t, "cleanup")); cu != nullptr && cu->isEnabled())
            {
                const double rate = Session::stemRate (*t);
                auto lv = rate > 0 ? cleanup::levels10ms (Session::stemMono (*t, 0.0, session.length().inSeconds(), rate), rate) : std::vector<float>();
                std::vector<float> heard; for (auto l : lv) if (l > -90.0f) heard.push_back (l);
                const float loud = cleanup::percentile (heard, 0.95);
                for (auto& q : cu->quiet())
                {
                    if (q.breath || heard.empty()) continue;
                    int over = 0, first = -1; float most = -120.0f;
                    for (int i = juce::jmax (0, (int) (q.start * 100)); i < juce::jmin ((int) lv.size(), (int) (q.end * 100)); ++i)
                        if (lv[(size_t) i] > loud - 20.0f) { ++over; if (first < 0) first = i; most = juce::jmax (most, lv[(size_t) i]); }
                    if (over >= 15)   // 0.15 s of it
                        risk (*t, "Clean-up silenced " + clock (q.start) + " to " + clock (q.end) + ", and there's sound there only "
                                    + juce::String (juce::roundToInt (loud - most)) + " dB under the track's loud parts: probably part of the performance, not bleed",
                              "clean-up off on this track (daw_cleanup off), or run it again", first * 0.01);
                }
            }
            // 2. deep EQ moves; a lead vocal's body goes thin sooner
            for (auto* fx : Session::chain (*t))
            {
                if (juce::String (fx->kind()) != "eq" || ! fx->isEnabled()) continue;
                const auto set = describeEffect (*fx, 1)["settings"];
                for (auto& [db, hz] : { std::pair { "low_db", "low_hz" }, { "mid1_db", "mid1_hz" }, { "mid2_db", "mid2_hz" }, { "mid3_db", "mid3_hz" }, { "mid4_db", "mid4_hz" }, { "high_db", "high_hz" } })
                {
                    const double g = set.getProperty (db, 0.0), f = set.getProperty (hz, 0.0);
                    const bool body = Session::role (*t) == "Lead Vocal" && f >= 150 && f <= 600;
                    if (g <= (body ? -4.5 : -6.0) || g >= 5.5)
                        risk (*t, "EQ " + juce::String (g > 0 ? "boost" : "cut") + " of " + juce::String (std::abs (g), 1) + " dB at " + juce::String (juce::roundToInt (f)) + " Hz"
                                    + (g > 0 ? ": can sound harsh or forced" : body ? ": can make the voice thin and hollow" : ": can take the body or character out of the track"),
                              "about half of it (effect " + fx->itemID.toString() + ", " + db + ")");
                }
            }
            // 3. nothing left in the fader
            if (auto* v = t->getVolumePlugin(); v != nullptr && v->getVolumeDb() >= 5.95f)
                risk (*t, "its fader is at the top (+6 dB): it may still be too quiet, and can't come up any more", "bring the tracks around it down");
        }
        return obj ({ { "how", "Crucible can't hear: these are measured, and some will be right for the song. An empty list means none of these was found, not that nothing went wrong." },
                      { "risks", risks } });
    }
    /** The commands a review's changes may use (review post, changes): tracks, their effects and the buses. */
    static juce::StringArray reviewCommands()
    {
        return { "set-track", "add-effect", "set-effect", "remove-effect", "move-effect", "set-folder", "adjust-master" };
    }
    struct MasterAdjust { const char* arg; const char* prop; double lo, hi; };
    static std::array<MasterAdjust, 3> masterAdjusts()
    { return { { { "width_db", "cdMasterWidth", -4.0, 4.0 }, { "clippers", "cdMasterClippers", 0.0, 1.5 }, { "glue", "cdMasterGlue", 0.0, 0.4 } } }; }
    juce::var masterAdjustNow()
    {
        auto* o = new juce::DynamicObject();
        for (auto& [arg, prop, lo, hi] : masterAdjusts())
            o->setProperty (arg, session.edit().state.hasProperty (prop) ? session.edit().state[prop] : juce::var ("auto"));
        return juce::var (o);
    }
    /** How a review writes its changes (API Mode). */
    static juce::String reviewEditGuide()
    {
        return "Each change is {command, ..., reason}. reason: one short line the user reads in CHANGES.\n"
               "- set-track {track, volume_db | change_db, pan (-1 left..1 right), mute, solo}\n"
               "- add-effect {track, type, position (1 = first; default last), settings {name: value}, mix (0-1), on}\n"
               "- set-effect {track, effect, settings {name: value}, mix, on}\n"
               "- remove-effect {track, effect}, move-effect {track, effect, position}\n"
               "- set-folder {folder, volume_db | change_db, mute}: a bus's level\n"
               "add-effect and set-effect also take section: a song section's name (\"Chorus\" = every chorus) or [{start, end}] in seconds; "
               "the effect then works on just those parts. trim with gain_db +2 in the choruses = the chorus 2 dB louder on that track.\n"
               "folder (a bus's name, e.g. \"Drums\") in place of track works on that bus's own chain.\n"
               "track = its number (1 = top), name or id. effect = its number in the chain (1 = first), its type if there's only one, or its id. "
               "Effect types and their settings (least to most and unit, then the default) are in effect_types; use only those names and stay in range.\n"
               "- adjust-master {width_db (-4 to 4), clippers (0 to 1.5), glue (0 to 0.4)}: how the next MASTER is made. width_db lifts the sides "
               "(that much between 200 Hz and 2 kHz, half of it above; the low end stays mono): use it when the master is still more than 2 dB narrower than the reference "
               "after panning. clippers scales their drive (1 = as now, 0.5 = half, for flattened drums). glue is the mastering glue's discipline.\n"
               "Never change the master bus's effects: MASTER builds them each time. Change the tracks and buses, or adjust-master, so the next MASTER does better.";
    }
    juce::var reviewCmd (const juce::var& a)
    {
        const auto action = a.getProperty ("action", "context").toString();
        auto& state = session.edit().state;
        const auto stage = a.getProperty ("stage", "").toString().isNotEmpty() ? a["stage"].toString() : stageNow();
        if (! juce::StringArray { "before_mix", "after_mix", "after_master" }.contains (stage))
            throw CommandError ("stage is before_mix, after_mix or after_master");
        if (action == "request")
        {
            state.setProperty ("cdReviewRequest", stage, nullptr);
            return obj ({ { "requested", stage } });
        }
        if (action == "clear")
        {
            state.removeChild (state.getChildWithName ("CDREVIEW"), nullptr);
            state.removeProperty ("cdReviewRequest", nullptr);
            return obj ({ { "cleared", true } });
        }
        if (action == "post")
        {
            // changes that come with the review (API Mode): made now, each with its reason, as one undo step where they can be
            juce::Array<juce::var> made, skipped;
            if (auto* ch = a.getProperty ("changes", {}).getArray(); ch != nullptr && ! ch->isEmpty())
            {
                if (busyWith) if (const auto what = busyWith(); what.isNotEmpty())
                    throw CommandError ("Crucible is working (" + what.toStdString() + "): the review's changes have to wait until it's done");
                juce::Array<juce::var> ok;
                for (auto& st : *ch)
                {
                    const auto c = st.getProperty ("command", "").toString();
                    if (! reviewCommands().contains (c))
                        skipped.add (obj ({ { "change", st }, { "why", "a review changes tracks, effects and buses only (" + reviewCommands().joinIntoString (", ") + ")" } }));
                    else if (st.getProperty ("track", "").toString().equalsIgnoreCase ("master"))
                        skipped.add (obj ({ { "change", st }, { "why", "MASTER builds the master bus itself: change the mix instead" } }));
                    else
                    {
                        auto copy = juce::JSON::parse (juce::JSON::toString (st, true));   // its own copy, with a reason
                        if (copy.getProperty ("reason", "").toString().isEmpty())
                            if (auto* o = copy.getDynamicObject()) o->setProperty ("reason", "From Claude's review");
                        ok.add (copy);
                    }
                }
                if (! ok.isEmpty())
                {
                    Session::ClaudeAtWork claude (session);
                    const bool only = untouchedMix && untouchedMix();
                    if (reviewStarts) reviewStarts();
                    try { run ("batch", obj ({ { "steps", ok }, { "reason", "From Claude's review" } })); made = ok; }
                    catch (const std::exception&)
                    {   // one change Crucible can't make (a track name that isn't there, a setting out of range): the rest, one by one
                        for (auto& st : ok)
                        {
                            try { run ("batch", obj ({ { "steps", juce::Array<juce::var> { st } } })); made.add (st); }
                            catch (const std::exception& e) { skipped.add (obj ({ { "change", st }, { "why", juce::String (e.what()) } })); }
                        }
                    }
                    if (reviewEnds) reviewEnds();
                    if (only && ! made.isEmpty() && reviewFixed) reviewFixed();
                }
            }
            juce::ValueTree rv ("CDREVIEW");
            rv.setProperty ("stage", stage, nullptr);
            {
                auto sum = a.getProperty ("summary", "").toString();
                if (! made.isEmpty())
                    sum << (sum.isEmpty() ? "" : " ") << "Claude made " << made.size() << (made.size() == 1 ? " change" : " changes")
                        << " from this review (in CHANGES, each with its reason)"
                        << (skipped.isEmpty() ? juce::String (".") : "; " + juce::String (skipped.size()) + " couldn't be made.");
                else if (! skipped.isEmpty())
                    sum << (sum.isEmpty() ? "" : " ") << "None of its " << skipped.size() << " changes could be made.";
                rv.setProperty ("summary", sum, nullptr);
            }
            rv.setProperty ("made", made.size(), nullptr);
            if (measuredAt == stage && measured.isObject()) rv.setProperty ("numbers", juce::JSON::toString (measured, true), nullptr);   // what it was judged by (SendReview)
            rv.setProperty ("when", juce::Time::getCurrentTime().formatted ("%b %d, %H:%M"), nullptr);
            if (auto* f = a.getProperty ("findings", {}).getArray())
                for (auto& x : *f)
                {
                    juce::ValueTree item ("FINDING");
                    const auto kind = x.getProperty ("kind", "suggestion").toString();
                    item.setProperty ("kind", juce::StringArray { "issue", "good", "suggestion" }.contains (kind) ? kind : juce::String ("suggestion"), nullptr);
                    item.setProperty ("text", x.isObject() ? x.getProperty ("text", "").toString() : x.toString(), nullptr);
                    item.setProperty ("track", x.getProperty ("track", "").toString(), nullptr);
                    rv.appendChild (item, nullptr);
                }
            if (rv.getNumChildren() == 0 && rv["summary"].toString().isEmpty()) throw CommandError ("post a summary and/or findings [{kind: issue|good|suggestion, text, track}]");
            state.removeChild (state.getChildWithName ("CDREVIEW"), nullptr);
            state.appendChild (rv, nullptr);
            state.removeProperty ("cdReviewRequest", nullptr);
            if (session.onChangesChanged) session.onChangesChanged();
            return obj ({ { "posted", rv.getNumChildren() }, { "stage", stage }, { "made", made.size() }, { "skipped", skipped } });
        }
        if (action != "context") throw CommandError ("review action is context, request, post or clear");
        reviewing = stage != "before_mix";

        // the context: what Claude judges the mix by
        static const std::map<juce::String, juce::StringArray> checklist {
            { "before_mix", { "Each track's type (role) fits what's on it; names can mislead (a 'Lead' that's a guitar, a DI that should be muted).",
                              "The reference suits this song: genre, tempo, key, density and loudness. Say if another would serve better.",
                              "The user's section directions and open notes: plan how each will be done.",
                              "Anything the user asked for in the conversation (what's the focus, dry or wet, how loud).",
                              "Fix the setup with daw_edit (each change with its reason), then press MIX (daw_stage mix)." } },
            { "after_mix", { "What was done to get here, before anything else: go through what_was_done (what Crucible's own steps did that could have hurt a "
                             "track, measured) and the chains in session. Crucible gets things wrong: a sung note silenced as bleed, a voice or guitar "
                             "thinned by a deep cut, a track pushed to its limit. Each one that isn't clearly right for the song is a finding (issue, with "
                             "the track and the time), with what puts it back.",
                             "The mix against the reference: tone by band, loudness range, peak-to-loudness, width. Name what stands out and why "
                             "(the reference may differ for a reason that doesn't apply: a different arrangement, a bass-heavy master).",
                             "Balance: the lead (vocal, or what the user named) on top and clear; anything buried or too loud.",
                             "Tracks pushed too far: big EQ moves, compressors at their limits, clippers shaving a lot.",
                             "Pans and width, the low end centred; doubles either side.",
                             "Section directions and open notes not done yet.",
                             "Post the findings (review post), propose the changes, make the ones the user agrees to (daw_edit with reasons), "
                             "then REFINE: with nothing changed by the user it keeps the fixes exactly as made, touches nothing else, and the mix is ready for MASTER." } },
            { "after_master", { "What was done to get here, before anything else: go through what_was_done (what Crucible's own steps did that could have hurt a "
                             "track, measured) and the chains in session. Crucible gets things wrong: a sung note silenced as bleed, a voice or guitar "
                             "thinned by a deep cut, a track pushed to its limit. Each one that isn't clearly right for the song is a finding (issue, with "
                             "the track and the time), with what puts it back.",
                                "The master against the reference: loudness, true peak, tone, width. A master's peak-to-loudness is set by its target, not by how it was "
                                "made: at -9 LUFS with peaks at -1 dBFS it can't be over 8 dB, whatever the reference has. Judge density by punch_db (how far "
                                "the hits stand over the sound around them: each half second's loudest 5 ms against its average; it doesn't change with level), "
                                "by the loudness range and by how hard the clippers, limiters and glue work. A master a dB or more under the reference's punch_db "
                                "is flatter than it: ease the clippers or the glue (adjust-master), or the compression on the drums. One well over it is spikier, "
                                "which is fine unless MASTER stopped short of its loudness.",
                                "Did MASTER stop short of -9 LUFS (the report says)? Then the mix needs more control first: say which tracks.",
                                "Squashed? A master far denser than the reference sounds flat; harsh highs or a boomy low end show up after limiting.",
                                "Say whether to REFINE and MASTER again, and what to change first." } } };
        auto out = new juce::DynamicObject();
        juce::var result (out);
        out->setProperty ("stage", stage);
        out->setProperty ("checklist", juce::var (checklist.at (stage)));
        out->setProperty ("session", describe());
        if (stage != "before_mix") out->setProperty ("what_was_done", whatWasDone());
        if (stage != "before_mix") out->setProperty ("master_adjust", masterAdjustNow());
        if (onStage) { try { out->setProperty ("mix_status", onStage ("mix-status", {})); } catch (...) {} }
        if ((bool) a.getProperty ("with_edit_guide", false))
        {   // API Mode: Claude answers with the changes themselves, so it needs the commands and every effect's settings
            out->setProperty ("how_to_change", reviewEditGuide());
            out->setProperty ("effect_types", shortTypes (describeTypes()));
            out->setProperty ("session", shortSession (out->getProperty ("session")));   // (API Mode pays for every word)
        }
        const auto ref = session.activeReference();
        Measure refM;
        if (const int i = session.sound(); i > 0)
        {   // a sound was picked: the numbers it stands for
            refM = soundProfiles()[(size_t) (i - 1)].measure();
            out->setProperty ("reference", obj ({ { "file", "no song: the user picked the sound '" + session.soundName() + "' (" + soundProfiles()[(size_t) (i - 1)].words
                                                            + "). These are its target numbers; it also chose the starting effects" }, { "measure", measureVar (refM) } }));
        }
        else if (ref.existsAsFile())
        {
            refM = analysis::measureFile (ref);
            if (refM.ok) out->setProperty ("reference", obj ({ { "file", ref.getFileName() }, { "measure", measureVar (refM) } }));
        }
        else out->setProperty ("reference", "none yet: the user can pick a built-in sound (the SOUND lane; daw_stage sound) or add a song to aim at");
        if (stage != "before_mix" && ! session.tracks().isEmpty())
        {
            auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("crucible-review-mix.wav");
            juce::File heardFile = tmp;
            if (stage == "after_master")
                if (auto mf = juce::File (out->getProperty ("mix_status")["master_file"].toString()); mf.existsAsFile()) heardFile = mf;
            if (heardFile == tmp && ! session.renderMix (tmp, 32)) throw CommandError ("the mix couldn't be rendered for the review");
            auto m = analysis::measureFile (heardFile);
            if (m.ok)
            {
                out->setProperty (stage == "after_master" ? "master" : "mix", measureVar (m));
                if (refM.ok)
                {
                    auto* d = new juce::DynamicObject();
                    for (int k = 0; k < Measure::numBands; ++k) d->setProperty (Measure::bandNames[k], round3 (m.share[k] - refM.share[k]));
                    out->setProperty ("against_reference", obj ({ { "band_share_db", juce::var (d) },
                                                                  { "peak_to_loudness_db", round3 (m.plr - refM.plr) },
                                                                  { "loudness_range_lu", round3 (m.lra - refM.lra) },
                                                                  { "punch_db", round3 (m.punchDb - refM.punchDb) },
                                                                  { "side_to_mid_db", round3 (m.sideToMidDb - refM.sideToMidDb) } }));
                }
            }
            tmp.deleteFile();
        }
        // kept for the review that follows: the measurements alone, without the reference's name
        measuredAt = stage;
        measured = obj ({});
        if (refM.ok) measured.getDynamicObject()->setProperty ("reference", measureVar (refM));
        for (auto* k : { "mix", "master", "against_reference" })
            if (out->hasProperty (k)) measured.getDynamicObject()->setProperty (k, out->getProperty (k));
        return result;
    }
    juce::String measuredAt;
    juce::var measured;

    //==============================================================================
    // Reference suggestions: the user presses SUGGEST in the REFERENCE lane; Claude reads the song's profile (context),
    // picks real songs in the stems' own genre and posts them, shown in CHANGES. No links: the user adds the file.
    juce::var suggestCmd (const juce::var& a)
    {
        const auto action = a.getProperty ("action", "context").toString();
        auto& state = session.edit().state;
        if (action == "request") { state.setProperty ("cdSuggestRequest", true, nullptr); return obj ({ { "requested", true } }); }
        if (action == "clear")
        {
            state.removeChild (state.getChildWithName ("CDSUGGEST"), nullptr);
            state.removeProperty ("cdSuggestRequest", nullptr);
            if (session.onChangesChanged) session.onChangesChanged();
            return obj ({ { "cleared", true } });
        }
        if (action == "post")
        {
            juce::ValueTree sg ("CDSUGGEST");
            sg.setProperty ("genre", a.getProperty ("genre", "").toString(), nullptr);
            {   // where the vocals sit in these songs: Claude's recommendation, which the user can take with one press
                const auto v = a.getProperty ("vocals", "").toString().trim();
                if (v.isNotEmpty())
                {
                    static const juce::StringArray names { "Buried", "In the band", "Balanced", "Forward", "Up front" };
                    int i = -1; for (int k = 0; k < names.size(); ++k) if (names[k].equalsIgnoreCase (v.replace ("_", " "))) i = k;
                    if (i < 0) throw CommandError ("vocals: one of Buried, In the band, Balanced, Forward, Up front");
                    sg.setProperty ("vocals", names[i], nullptr);
                    sg.setProperty ("vocals_why", a.getProperty ("vocals_why", "").toString(), nullptr);
                }
            }
            sg.setProperty ("when", juce::Time::getCurrentTime().formatted ("%b %d, %H:%M"), nullptr);
            // each one is measured on its 30-second preview against the song first: one that doesn't fit isn't listed,
            // so the user never buys a song only to hear it's a poor reference (RefFit::previewFit)
            juce::Array<juce::var> rejected;
            int offered = 0;
            if (! suggestSong.ok) suggestSong = measureMixNow();
            if (auto* list = a.getProperty ("suggestions", {}).getArray())
                for (auto& x : *list)
                {
                    const auto artist = x.getProperty ("artist", "").toString(), title = x.getProperty ("title", "").toString();
                    if (artist.isEmpty() || title.isEmpty()) continue;
                    ++offered;
                    auto fit = RefFit::previewFit (suggestSong, artist, title);
                    if (! (bool) fit["ok"])
                    {
                        rejected.add (obj ({ { "artist", artist }, { "title", title }, { "issues", fit["issues"] } }));
                        continue;
                    }
                    juce::ValueTree song ("SONG");
                    for (auto* k : { "artist", "title", "album", "year", "why" }) song.setProperty (k, x.getProperty (k, "").toString(), nullptr);
                    song.setProperty ("checked", fit["note"].toString(), nullptr);
                    if (fit["preview"].toString().isNotEmpty()) song.setProperty ("preview", fit["preview"].toString(), nullptr);   // for PLAY
                    sg.appendChild (song, nullptr);
                }
            if (offered == 0) throw CommandError ("post suggestions [{artist, title, album, year, why}] and the genre");
            if (sg.getNumChildren() == 0)
            {
                juce::StringArray why;
                for (auto& r : rejected)
                {
                    juce::StringArray is; if (auto* i = r["issues"].getArray()) for (auto& v : *i) is.add (v.toString());
                    why.add (r["artist"].toString() + " / " + r["title"].toString() + " (" + is.joinIntoString ("; ") + ")");
                }
                throw CommandError ("none of these fit the song when measured on their 30-second previews: " + why.joinIntoString (", ").toStdString()
                                    + ". Suggest others whose band and energy match the stems (see lineup and sound_now), and post again.");
            }
            {   // previews of songs no longer listed go
                juce::StringArray keep;
                for (auto song : sg) if (song["preview"].toString().isNotEmpty()) keep.add (song["preview"].toString());
                for (auto song : state.getChildWithName ("CDSUGGEST"))
                {
                    const auto p = song["preview"].toString();
                    if (p.isNotEmpty() && ! keep.contains (p) && juce::File (p).isAChildOf (RefFit::previewFolder())) juce::File (p).deleteFile();
                }
                RefFit::tidyPreviews (keep);
            }
            state.removeChild (state.getChildWithName ("CDSUGGEST"), nullptr);
            state.appendChild (sg, nullptr);
            state.removeProperty ("cdSuggestRequest", nullptr);
            if (session.onChangesChanged) session.onChangesChanged();
            return obj ({ { "posted", sg.getNumChildren() }, { "genre", sg["genre"] }, { "left_out", rejected } });
        }
        if (action != "context") throw CommandError ("suggest action is context, request, post or clear");

        auto out = new juce::DynamicObject();
        juce::var result (out);
        out->setProperty ("how", juce::var (juce::StringArray {
            "Decide the genre (and style within it) from what's in the stems: the track names and types, the tempo and key, the sound "
            "measured below and the user's notes. Any genre: rock, metal, pop, country, hip-hop, electronic, jazz, folk... Match the stems, "
            "not a house style. If it's genuinely unclear, ask the user before suggesting.",
            "Match the energy and the line-up first. lineup says how much of the song the full band plays (full_band_share: drums, "
            "bass and electric guitars all at once; drums_share; without_drums_share). Crucible mixes toward the reference, so its "
            "band has to play like this one does: if the stems' band plays through most of the song (full_band_share 0.5 or more, "
            "or drums_share 0.7 or more), suggest only songs where the full band plays through most of the song too. Never a "
            "ballad, an acoustic or piano-and-strings piece, or a song whose band only comes in near the end, even in the same "
            "genre, by the same artist or at the same tempo. A song with mostly quiet parts gets a song like that.",
            "Then the sound (sound_now: how heavy the low end is, how bright the top is, how much the loudness moves), then the "
            "tempo: within about 10%, or half or double time with the same feel. A close key is a bonus, not a must.",
            "Suggest 3 to 5 real, commercially released studio recordings, known for a good mix and master (no live versions, "
            "demos or covers), from a similar era. In each why, say how its band and energy match (\"full band all the way, "
            "two rhythm guitars, strings on top\"), not only the tempo or key.",
            "Check anything you're not sure of (that the song exists, its album and year) with a web search. Never invent one.",
            "Leave out songs already among the references.",
            "Say where the vocal sits against the band in these songs, as one of Buried (the voice is one of the instruments: "
            "shoegaze, some doom and sludge), In the band (wall of guitars, the vocal inside it: a lot of metal), Balanced (just on "
            "top: the default), Forward (the singer leads: classic and hard rock, most radio rock), Up front (well over everything: "
            "ballads, singer-led songs); judge it from the songs you pick, not the genre alone. It's shown as your recommendation; "
            "the user decides.",
            "Post them: suggest {action: post, genre, vocals, vocals_why, suggestions: [{artist, title, album, year, why}]} where why is one line on what "
            "matches and vocals_why one line on where the vocal sits in them. No links. Crucible measures each on its 30-second preview against the song and leaves out any that don't fit "
            "(left_out in the answer, with why); if fewer than 3 are left, suggest others and post again (all of them). Then tell the "
            "user, briefly; they add the file they own by dropping it on the SOUND lane, and that they don't need one: Crucible has built-in sounds there too." }));
        out->setProperty ("song", describeSong());
        if (onStage) { try { out->setProperty ("lineup", onStage ("lineup", {})); } catch (...) {} }
        out->setProperty ("length_seconds", round3 (session.length().inSeconds()));
        out->setProperty ("sections", describeSections());
        out->setProperty ("notes", describeNotes());
        juce::Array<juce::var> tracks;
        for (auto* t : session.tracks())
            tracks.add (obj ({ { "name", t->getName() }, { "role", Session::role (*t) }, { "muted", t->isMuted (false) } }));
        out->setProperty ("tracks", tracks);
        juce::Array<juce::var> refs;
        for (auto& f : session.references()) refs.add (f.getFileNameWithoutExtension());
        out->setProperty ("references_already", refs);
        // the stems together as they play now: the tone, dynamics and width hint at the style (and the suggestions'
        // previews are measured against it when they're posted)
        suggestSong = measureMixNow();
        if (suggestSong.ok) out->setProperty ("sound_now", measureVar (suggestSong));
        return result;
    }
    Measure suggestSong;   // the song as it sounded when suggestions were asked for
public:
    Measure measureMixNowForTests() { return measureMixNow(); }
private:
    Measure measureMixNow()
    {
        if (session.tracks().isEmpty()) return {};
        auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("crucible-suggest-mix.wav");
        Measure m;
        if (session.renderMix (tmp, 32)) m = analysis::measureFile (tmp);
        tmp.deleteFile();
        return m;
    }

    te::FolderTrack& folder (const juce::var& a)
    {
        const auto name = a.getProperty ("folder", "").toString();
        if (auto* f = session.folderNamed (name)) return *f;
        for (auto* f : session.folders()) if (f->getName().containsIgnoreCase (name) && name.isNotEmpty()) return *f;
        juce::StringArray names; for (auto* f : session.folders()) names.add (f->getName());
        throw CommandError (names.isEmpty() ? "the tracks aren't in folders yet (folders {action: group})"
                                            : "no folder '" + name.toStdString() + "'. Folders: " + names.joinIntoString (", ").toStdString());
    }

    static juce::var clipInfo (te::Clip& c)
    {
        auto pos = c.getPosition();
        auto* t = dynamic_cast<te::Track*> (c.getClipTrack());
        auto out = obj ({ { "clip", c.itemID.toString() }, { "name", c.getName() }, { "track", t ? t->getName() : juce::String() },
                          { "start", round3 (pos.getStart().inSeconds()) }, { "end", round3 (pos.getEnd().inSeconds()) } });
        if (auto* ac = dynamic_cast<te::AudioClipBase*> (&c))
        {
            out.getDynamicObject()->setProperty ("fade_in", round3 (ac->getFadeIn().inSeconds()));
            out.getDynamicObject()->setProperty ("fade_out", round3 (ac->getFadeOut().inSeconds()));
        }
        return out;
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

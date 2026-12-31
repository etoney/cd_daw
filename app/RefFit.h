#pragma once
// How well a reference song fits the song being mixed (Dec 19, 2026).
//
// From "Freedom - Johnny Swain": the reference was "My Immortal", a piano ballad whose band only comes in near the end,
// for a song with a full kit, ten rhythm guitars, bass, choir and horns. MIX and REFINE spent four passes cutting the
// low end and the top of everything, and the mix stayed about 9 dB over the reference's sub.
//
// The check measures the stems as they come (every part at its own level, no effects: a plain sum of the source files)
// against the reference: the low end, the top end and how much the loudness moves. A gap a mix can't close is flagged,
// in CHANGES, before MIX works toward it. It reads files only, so it runs off the message thread.
#include "Analysis.h"
#include "SoundProfiles.h"

#if JUCE_WINDOWS
/** MediaFoundationDecode.cpp: decodes an audio file (AAC .m4a included) to interleaved floats. */
bool cddMediaFoundationDecode (const wchar_t* path, std::vector<float>& out, int& channels, int& sampleRate);
#endif

namespace cdd
{
struct RefFit
{
    static constexpr double bandGapDb = 9.0;   // a band this far from the reference: more than EQ moves should close
    static constexpr double lraGapLu = 5.0;    // loudness that moves this much more (or less) than the reference's

    /** The song's parts summed as they come: each unmuted track's clips at 0 dB, at their places on the timeline.
        DI tracks (a recording source, never part of the mix) are left out. */
    static juce::AudioBuffer<float> rawSum (const juce::var& session, double& sampleRate, int maxSeconds = 600)
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        double sr = (double) session.getProperty ("sample_rate", 0.0);
        double end = 0;
        if (auto* ts = session["tracks"].getArray())
            for (auto& t : *ts)
                if (auto* cs = t["clips"].getArray())
                    for (auto& c : *cs) end = juce::jmax (end, (double) c["end"]);
        end = juce::jmin (end, (double) maxSeconds);
        juce::AudioBuffer<float> out;
        if (end <= 1.0) return out;
        bool sized = false;
        if (auto* ts = session["tracks"].getArray())
            for (auto& t : *ts)
            {
                if ((bool) t["mute"] || isDi (t["name"].toString())) continue;
                if (auto* cs = t["clips"].getArray())
                    for (auto& c : *cs)
                    {
                        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (juce::File (c["file"].toString())));
                        if (rd == nullptr || rd->sampleRate <= 0) continue;
                        if (sr <= 0) sr = rd->sampleRate;
                        if (std::abs (rd->sampleRate - sr) > 1.0) continue;   // a stem at another rate: left out of this rough sum
                        if (! sized) { out.setSize (2, (int) std::ceil (end * sr)); out.clear(); sized = true; }
                        const auto at = (juce::int64) std::round ((double) c["start"] * sr);
                        const auto from = (juce::int64) std::round ((double) c.getProperty ("offset", 0.0) * sr);
                        auto len = juce::jmin ((juce::int64) std::round (((double) c["end"] - (double) c["start"]) * sr),
                                               rd->lengthInSamples - from, (juce::int64) out.getNumSamples() - at);
                        if (len <= 0 || at < 0) continue;
                        const int block = 1 << 16;
                        juce::AudioBuffer<float> b ((int) juce::jmin (2u, rd->numChannels), block);
                        for (juce::int64 p = 0; p < len; p += block)
                        {
                            const int n = (int) juce::jmin ((juce::int64) block, len - p);
                            rd->read (&b, 0, n, from + p, true, true);
                            for (int ch = 0; ch < 2; ++ch)
                                out.addFrom (ch, (int) (at + p), b, juce::jmin (ch, b.getNumChannels() - 1), 0, n);
                        }
                    }
            }
        sampleRate = sr;
        return out;
    }

    /** {ok, reference, issues[], song, ref}: each issue one plain line. */
    static juce::var check (const juce::var& session, const juce::File& reference)
    {
        auto* o = new juce::DynamicObject();
        juce::var result (o);
        o->setProperty ("reference", reference.getFileNameWithoutExtension());
        const auto ref = analysis::measureFile (reference);
        double sr = 0;
        auto sum = rawSum (session, sr);
        if (! ref.ok || sum.getNumSamples() == 0 || sr <= 0) { o->setProperty ("ok", true); o->setProperty ("measured", false); return result; }
        const auto song = analysis::measure (sum, sr);
        if (! song.ok) { o->setProperty ("ok", true); o->setProperty ("measured", false); return result; }
        juce::StringArray issues;
        auto band = [&] (int k)
        {
            const double d = song.share[k] - ref.share[k];
            if (std::abs (d) >= bandGapDb)
                issues.add (juce::String (Measure::bandWords[k]).substring (0, 1).toUpperCase() + juce::String (Measure::bandWords[k]).substring (1)
                            + ": the song has " + juce::String (std::abs (d), 1) + " dB " + (d > 0 ? "more" : "less") + " than the reference ("
                            + Measure::bandHints[k] + ").");
        };
        for (int k : { 0, 1, 5, 6 }) band (k);   // the low end (sub, bass) and the top (presence, air)
        const double dL = song.lra - ref.lra;
        if (dL <= -lraGapLu)
            issues.add ("Loudness range: the reference's loudness moves " + juce::String (-dL, 1) + " LU more than the song's ("
                        + juce::String (ref.lra, 1) + " against " + juce::String (song.lra, 1) + "): it's quiet for long stretches, "
                        "like a ballad or a song whose band comes in late.");
        else if (dL >= lraGapLu)
            issues.add ("Loudness range: the song's loudness moves " + juce::String (dL, 1) + " LU more than the reference's ("
                        + juce::String (song.lra, 1) + " against " + juce::String (ref.lra, 1) + "): the reference is busier and flatter all through.");
        o->setProperty ("ok", issues.isEmpty());
        o->setProperty ("measured", true);
        o->setProperty ("issues", juce::var (issues));
        auto bands = [] (const Measure& m)
        {
            auto* b = new juce::DynamicObject();
            for (int k = 0; k < Measure::numBands; ++k) b->setProperty (Measure::bandNames[k], std::round (m.share[k] * 10.0) / 10.0);
            return juce::var (b);
        };
        o->setProperty ("song", juce::var (new juce::DynamicObject()));
        o->getProperty ("song").getDynamicObject()->setProperty ("band_share_db", bands (song));
        o->getProperty ("song").getDynamicObject()->setProperty ("loudness_range_lu", std::round (song.lra * 10.0) / 10.0);
        o->setProperty ("ref", juce::var (new juce::DynamicObject()));
        o->getProperty ("ref").getDynamicObject()->setProperty ("band_share_db", bands (ref));
        o->getProperty ("ref").getDynamicObject()->setProperty ("loudness_range_lu", std::round (ref.lra * 10.0) / 10.0);
        return result;
    }

    /** Which built-in sound suits the stems best, before anything is mixed: {sound (1 to 3, 0 when it can't tell), why}.
        A first, rough rule: the sound whose tone is nearest to the stems as they come, leaning on the line-up and the
        tempo. Reads files only, so it runs off the message thread. */
    static juce::var bestSound (const juce::var& session, double bpm)
    {
        double sr = 0;
        auto sum = rawSum (session, sr);
        if (sum.getNumSamples() == 0 || sr <= 0) return soundVar (0, {});
        const auto song = analysis::measure (sum, sr);
        if (! song.ok) return soundVar (0, {});
        int heavy = 0, soft = 0;
        if (auto* ts = session["tracks"].getArray())
            for (auto& t : *ts)
            {
                if (isDi (t["name"].toString())) continue;
                const auto role = t["role"].toString();
                if (role == "Rhythm Guitar") ++heavy;
                if (role == "Acoustic Guitar" || role == "Piano" || role == "Strings") ++soft;
            }
        return pickSound (song, heavy, soft, bpm);
    }
    static juce::var soundVar (int sound, const juce::String& why)
    {
        auto* o = new juce::DynamicObject(); juce::var v (o);
        o->setProperty ("sound", sound); o->setProperty ("why", why);
        return v;
    }
    static juce::var pickSound (const Measure& song, int heavyGuitars, int softParts, double bpm)
    {
        std::array<double, 3> off {};
        for (size_t i = 0; i < off.size(); ++i)
        {
            for (int k = 0; k < Measure::numBands; ++k) off[i] += juce::jmin (8.0, std::abs (song.share[k] - soundProfiles()[i].share[k]));
            off[i] /= Measure::numBands;
        }
        const bool fast = bpm >= 140.0, slow = bpm > 0 && bpm <= 95.0, soft = softParts > heavyGuitars, wall = heavyGuitars >= 3;
        if (fast) off[0] -= 0.4;
        if (slow && ! soft) off[1] -= 0.4;
        if (wall) off[1] -= 0.4;
        if (soft) off[2] -= 0.8;
        const int best = (int) (std::min_element (off.begin(), off.end()) - off.begin());
        juce::StringArray why;
        why.add ("its tone is " + juce::String (best == 0 ? "bright" : best == 1 ? "low and heavy" : "round and warm") + ", like your stems");
        if (best == 0 && fast) why.set (0, "the song is fast, and this keeps quick parts clear");
        if (best == 1 && wall) why.set (0, "it suits a wall of rhythm guitars");
        else if (best == 1 && slow) why.set (0, "the song is slow, with room for weight");
        if (best == 2 && soft) why.set (0, "it suits acoustic guitar, piano and strings");
        return soundVar (best + 1, why[0]);
    }

    /** Puts a check's result where CHANGES shows it (a poor fit only; a good one clears the card). */
    static void store (juce::ValueTree state, const juce::var& r)
    {
        state.removeChild (state.getChildWithName ("CDREFCHECK"), nullptr);
        if ((bool) r.getProperty ("ok", true)) return;
        juce::ValueTree v ("CDREFCHECK");
        v.setProperty ("reference", r["reference"].toString(), nullptr);
        v.setProperty ("when", juce::Time::getCurrentTime().formatted ("%b %d, %H:%M"), nullptr);
        if (auto* is = r["issues"].getArray())
            for (auto& i : *is) { juce::ValueTree line ("ISSUE"); line.setProperty ("text", i.toString(), nullptr); v.appendChild (line, nullptr); }
        state.appendChild (v, nullptr);
    }

    /** A band MIX or REFINE couldn't bring closer pass after pass: added to the card (made if there's none). */
    static void noteStuck (juce::ValueTree state, const juce::String& reference, const juce::String& text)
    {
        auto v = state.getChildWithName ("CDREFCHECK");
        if (! v.isValid()) { v = juce::ValueTree ("CDREFCHECK"); v.setProperty ("reference", reference, nullptr); state.appendChild (v, nullptr); }
        v.setProperty ("when", juce::Time::getCurrentTime().formatted ("%b %d, %H:%M"), nullptr);
        for (auto c : v) if (c["text"].toString() == text) return;
        juce::ValueTree line ("STUCK"); line.setProperty ("text", text, nullptr); v.appendChild (line, nullptr);
    }

    //==============================================================================
    // Suggestions checked before they're shown (Dec 19, 2026): a suggested song is one the user would have to buy to
    // use, so each is measured first on Apple's free 30-second preview (the iTunes Search API, no account or key) against
    // the song, and one that doesn't fit isn't listed. 30 seconds tells the low end, the top and the band's weight,
    // not the whole song's loudness range, so only the bands are compared.

    /** Any file the computer can decode (Apple's .m4a previews included) as a 16-bit WAV. */
    static bool decodeToWav (const juce::File& in, const juce::File& out)
    {
        juce::AudioBuffer<float> buf;
        double sr = 0;
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        if (std::unique_ptr<juce::AudioFormatReader> rd { fm.createReaderFor (in) })
        {
            if (rd->lengthInSamples <= 0 || rd->lengthInSamples > (juce::int64) (rd->sampleRate * 600)) return false;
            buf.setSize ((int) juce::jlimit (1u, 2u, rd->numChannels), (int) rd->lengthInSamples);
            rd->read (&buf, 0, buf.getNumSamples(), 0, true, buf.getNumChannels() > 1);
            sr = rd->sampleRate;
        }
       #if JUCE_WINDOWS
        else
        {
            std::vector<float> data; int ch = 0, rate = 0;
            if (! cddMediaFoundationDecode (in.getFullPathName().toWideCharPointer(), data, ch, rate) || ch <= 0 || rate <= 0) return false;
            const int n = (int) (data.size() / (size_t) ch), keep = juce::jmin (ch, 2);
            if (n <= 0 || n > rate * 600) return false;
            buf.setSize (keep, n);
            for (int c = 0; c < keep; ++c)
                for (int i = 0; i < n; ++i) buf.setSample (c, i, data[(size_t) i * (size_t) ch + (size_t) c]);
            sr = rate;
        }
       #endif
        if (sr <= 0 || buf.getNumSamples() == 0) return false;
        out.deleteFile();
        juce::WavAudioFormat wavFormat;
        std::unique_ptr<juce::OutputStream> os (out.createOutputStream().release());
        if (os == nullptr) return false;
        auto w = wavFormat.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (buf.getNumChannels()).withBitsPerSample (16));
        if (w == nullptr) return false;
        const bool ok = w->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples());
        w.reset();
        return ok && out.getSize() > 1000;
    }

    /** Where the previews of the listed suggestions are kept, for PLAY. */
    static juce::File previewFolder()
    {
       #if JUCE_MAC
        auto base = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Application Support/Castle Danger");
       #else
        auto base = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Castle Danger");
       #endif
        return base.getChildFile ("Crucible").getChildFile ("Previews");
    }
    /** Clears out previews no longer listed (and any over 30 days old). */
    static void tidyPreviews (const juce::StringArray& keep)
    {
        const auto cutoff = juce::Time::getCurrentTime() - juce::RelativeTime::days (30);
        for (auto& f : previewFolder().findChildFiles (juce::File::findFiles, false, "*.wav"))
            if (! keep.contains (f.getFullPathName()) && f.getLastModificationTime() < cutoff) f.deleteFile();
    }

    /** Finds a song's preview and saves it to a temporary file; an empty File if there's none (or no connection).
        Replaceable (the checks give it local files). */
    static inline std::function<juce::File (const juce::String& artist, const juce::String& title)> fetchPreview =
        [] (const juce::String& artist, const juce::String& title) -> juce::File
    {
        auto norm = [] (juce::String x)
        {
            x = x.toLowerCase().upToFirstOccurrenceOf (" (", false, false).upToFirstOccurrenceOf (" - ", false, false);
            return x.retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789 ").trim();
        };
        juce::URL search ("https://itunes.apple.com/search");
        search = search.withParameter ("term", artist + " " + title).withParameter ("media", "music")
                       .withParameter ("entity", "song").withParameter ("limit", "15");
        auto in = search.createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress).withConnectionTimeoutMs (8000));
        if (in == nullptr) return {};
        auto found = juce::JSON::parse (in->readEntireStreamAsString());
        juce::String preview;
        if (auto* rs = found["results"].getArray())
            for (auto& r : *rs)
            {
                const auto a = norm (r["artistName"].toString()), t = norm (r["trackName"].toString());
                if (r["previewUrl"].toString().isEmpty()) continue;
                if ((a.contains (norm (artist)) || norm (artist).contains (a)) && (t == norm (title) || t.startsWith (norm (title))))
                { preview = r["previewUrl"].toString(); break; }
            }
        if (preview.isEmpty()) return {};
        auto f = juce::File::getSpecialLocation (juce::File::tempDirectory)
                    .getChildFile ("crucible-preview-" + juce::String::toHexString ((artist + "|" + title).hashCode64()) + ".m4a");
        auto dl = juce::URL (preview).createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress).withConnectionTimeoutMs (8000));
        if (dl == nullptr) return {};
        f.deleteFile();
        juce::FileOutputStream out (f);
        if (! out.openedOk()) return {};
        out.writeFromInputStream (*dl, 8 * 1024 * 1024);
        out.flush();
        if (f.getSize() <= 10000) { f.deleteFile(); return {}; }
        // a WAV of it: the Mac reads Apple's AAC itself, Windows through Media Foundation; the check and PLAY both read the WAV
        auto wav = f.withFileExtension ("wav");
        const bool ok = decodeToWav (f, wav);
        f.deleteFile();
        return ok ? wav : juce::File();
    };

    /** {checked, ok, issues[], note}: the song's preview against the song (the low end and the top, 9 dB or more apart = not a fit). */
    static juce::var previewFit (const Measure& song, const juce::String& artist, const juce::String& title)
    {
        auto* o = new juce::DynamicObject();
        juce::var r (o);
        auto f = fetchPreview ? fetchPreview (artist, title) : juce::File();
        if (! f.existsAsFile()) { o->setProperty ("checked", false); o->setProperty ("ok", true); o->setProperty ("note", "no preview found to check it on"); return r; }
        const auto ref = analysis::measureFile (f);
        const bool downloaded = f.getFileName().startsWith ("crucible-preview-");
        if (! ref.ok || ! song.ok)
        {
            if (downloaded) f.deleteFile();
            o->setProperty ("checked", false); o->setProperty ("ok", true); o->setProperty ("note", "its preview couldn't be read on this computer"); return r;
        }
        juce::StringArray issues;
        for (int k : { 0, 1, 5, 6 })
        {
            const double d = song.share[k] - ref.share[k];
            if (std::abs (d) >= bandGapDb)
                issues.add (juce::String (Measure::bandWords[k]) + ": the song has " + juce::String (std::abs (d), 1) + " dB " + (d > 0 ? "more" : "less"));
        }
        o->setProperty ("checked", true);
        o->setProperty ("ok", issues.isEmpty());
        if (issues.isEmpty())
        {   // kept, for PLAY on the suggestion
            auto kept = f;
            if (downloaded)
            {
                previewFolder().createDirectory();
                kept = previewFolder().getChildFile (f.getFileName());
                kept.deleteFile();
                if (! f.moveFileTo (kept)) kept = juce::File();
            }
            if (kept.existsAsFile()) o->setProperty ("preview", kept.getFullPathName());
        }
        else if (downloaded) f.deleteFile();
        o->setProperty ("issues", juce::var (issues));
        o->setProperty ("note", "checked on a 30-second preview");
        return r;
    }

    static bool isDi (const juce::String& name)
    {
        auto isLetter = [] (juce::juce_wchar c) { return juce::CharacterFunctions::isLetter (c); };
        const int n = name.length();
        for (int i = 0; i + 1 < n; ++i)
        {
            const auto a = name[i], b = name[i + 1];
            const bool after = i + 2 >= n || ! isLetter (name[i + 2]);
            if (! after) continue;
            const bool beforeOk = i == 0 || ! isLetter (name[i - 1]);
            if (a == 'D' && b == 'I' && (beforeOk || juce::CharacterFunctions::isLowerCase (name[i - 1]))) return true;
            if (juce::CharacterFunctions::toLowerCase (a) == 'd' && juce::CharacterFunctions::toLowerCase (b) == 'i' && beforeOk) return true;
        }
        return false;
    }
};
} // namespace cdd

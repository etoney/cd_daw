#pragma once
// ============================================================================
//  CASTLE DANGER UPDATE CHECK  (manifest schema 1)
//  Tells the user when a newer version of this plugin is on castledangermusic.com.
//
//  The same file is copied into every Castle Danger plugin. Keep the copies identical.
//
//  How it works
//   * When an editor opens, a background thread reads one small JSON file from the site
//     (kManifestUrl). The answer is cached on disk and shared by every Castle Danger
//     plugin on the computer, so the site is asked at most once a day (once an hour
//     after a failed attempt), whichever plugin asks first.
//   * If the site lists a newer version for this plugin, a small "UPDATE" lamp appears
//     on the Castle Danger plate. Clicking it opens the plugin's download page in the
//     browser. Nothing is ever downloaded or installed by the plugin itself.
//   * Offline, blocked or a broken manifest: nothing happens, silently.
//   * Never touches the audio thread.
//   * To turn the check off on a studio machine, create an empty file named
//     "no-update-check" in the cache folder (see cacheFolder() below).
//
//  The manifest (kept on the site, see README "Update checker"):
//   { "schema": 1,
//     "plugins": { "torment": { "name": "Torment", "version": "1.13.0",
//                               "url": "https://castledangermusic.com/project/torment/#download" }, ... } }
// ============================================================================
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

namespace cdupdate
{
constexpr int kSchema = 1;
inline const char* kManifestUrl = "https://castledangermusic.com/wp-content/uploads/cdm/plugin-versions.json";
inline const char* kSiteRoot    = "https://castledangermusic.com/";
constexpr double kCheckEveryHours = 24.0, kRetryAfterFailHours = 1.0;
constexpr int kTimeoutMs = 5000;
// How old the cached answer may be before the site is asked again. A day, unless the app sets it (before Checker::get()).
inline double& checkEveryHours() { static double h = kCheckEveryHours; return h; }

// ~/Library/Application Support/Castle Danger (macOS), %APPDATA%\Castle Danger (Windows)
inline juce::File cacheFolder()
{
   #if JUCE_MAC
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Application Support/Castle Danger");
   #else
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Castle Danger");
   #endif
}

// "1.10.2" > "1.9.9"; missing parts count as 0; anything after a '-' or '+' is ignored
inline int compareVersions (const juce::String& a, const juce::String& b)
{
    auto parts = [] (const juce::String& v)
    {
        juce::StringArray s;
        s.addTokens (v.trim().trimCharactersAtStart ("vV").upToFirstOccurrenceOf ("-", false, false)
                               .upToFirstOccurrenceOf ("+", false, false), ".", {});
        return s;
    };
    const auto x = parts (a), y = parts (b);
    for (int i = 0; i < juce::jmax (x.size(), y.size()); ++i)
    {
        const int p = x[i].getIntValue(), q = y[i].getIntValue();
        if (p != q) return p < q ? -1 : 1;
    }
    return 0;
}

// What the manifest says about one plugin, if a newer version exists (else latest is empty)
struct Result
{
    juce::String latest, url;
    bool available() const { return latest.isNotEmpty(); }
};

// Pure: read a parsed manifest. Only links into castledangermusic.com are accepted.
inline Result evaluate (const juce::var& manifest, const juce::String& key, const juce::String& current, const juce::String& fallbackUrl)
{
    if ((int) manifest.getProperty ("schema", 0) != kSchema) return {};
    const auto entry = manifest.getProperty ("plugins", {}).getProperty (key, {});
    const auto latest = entry.getProperty ("version", "").toString().trim();
    if (latest.isEmpty() || compareVersions (latest, current) <= 0) return {};
    auto url = entry.getProperty ("url", "").toString().trim();
    if (! url.startsWith (kSiteRoot)) url = fallbackUrl;
    return { latest, url };
}

//==============================================================================
// One per plugin binary, alive while any of its editors is open.
class Checker : private juce::Thread, public std::enable_shared_from_this<Checker>
{
public:
    static std::shared_ptr<Checker> get()
    {
        static std::weak_ptr<Checker> w;
        if (auto s = w.lock()) return s;
        auto s = std::shared_ptr<Checker> (new Checker());
        w = s;
        s->startThread (juce::Thread::Priority::low);
        return s;
    }

    ~Checker() override
    {
        signalThreadShouldExit();
        {
            const juce::ScopedLock sl (streamLock);
            if (stream != nullptr) stream->cancel();
        }
        stopThread (kTimeoutMs + 1000);
    }

    // message thread: called once the manifest is known (immediately if it already is)
    void whenReady (std::function<void (const juce::var& manifest)> f)
    {
        if (done) { f (manifest); return; }
        waiting.push_back (std::move (f));
    }

private:
    Checker() : juce::Thread ("Castle Danger update check") {}

    void run() override
    {
        auto folder = cacheFolder();
        if (folder.getChildFile ("no-update-check").exists()) return;
        const auto cache = folder.getChildFile ("update-check.json");
        const auto now = juce::Time::currentTimeMillis();
        auto cached = juce::JSON::parse (cache.loadFileAsString());

        auto m = cached.getProperty ("manifest", {});
        const auto fetchedAt = (juce::int64) (double) cached.getProperty ("fetchedAt", 0.0);
        const auto triedAt   = (juce::int64) (double) cached.getProperty ("triedAt", 0.0);
        const bool fresh = m.isObject() && now - fetchedAt < (juce::int64) (checkEveryHours() * 3600000.0);
        const bool backoff = triedAt > fetchedAt && now - triedAt < (juce::int64) (kRetryAfterFailHours * 3600000.0);

        if (! fresh && ! backoff)
        {
            auto* o = new juce::DynamicObject();
            juce::var next (o);
            o->setProperty ("triedAt", (double) now);
            o->setProperty ("fetchedAt", (double) fetchedAt);
            if (m.isObject()) o->setProperty ("manifest", m);

            const auto fetched = fetch();
            if (threadShouldExit()) return;
            if (fetched.isObject())
            {
                m = fetched;
                o->setProperty ("fetchedAt", (double) now);
                o->setProperty ("manifest", m);
            }
            if (folder.createDirectory()) cache.replaceWithText (juce::JSON::toString (next));
        }
        if (threadShouldExit() || ! m.isObject()) return;

        juce::MessageManager::callAsync ([w = weak_from_this(), m]
        {
            if (auto s = w.lock())
            {
                s->manifest = m;
                s->done = true;
                for (auto& f : s->waiting) f (m);
                s->waiting.clear();
            }
        });
    }

    juce::var fetch()
    {
        auto ws = std::make_unique<juce::WebInputStream> (juce::URL (kManifestUrl), false);
        ws->withConnectionTimeout (kTimeoutMs).withNumRedirectsToFollow (3)
          .withExtraHeaders ("Cache-Control: no-cache\r\nUser-Agent: CastleDangerPlugin/1");
        {
            const juce::ScopedLock sl (streamLock);
            if (threadShouldExit()) return {};
            stream = ws.get();
        }
        juce::var result;
        if (ws->connect (nullptr) && ws->getStatusCode() == 200 && ws->getTotalLength() < 256 * 1024)
        {
            const auto text = ws->readString();
            auto v = juce::JSON::parse (text);
            if (v.getProperty ("plugins", {}).isObject()) result = v;
        }
        const juce::ScopedLock sl (streamLock);
        stream = nullptr;
        return result;
    }

    juce::CriticalSection streamLock;
    juce::WebInputStream* stream = nullptr;
    juce::var manifest;
    bool done = false;
    std::vector<std::function<void (const juce::var&)>> waiting;
};

//==============================================================================
// The lamp on the Castle Danger plate. Invisible until an update is found.
// Place it over the "WE MAKE MUSIC" line of the plate; it covers that line when shown.
class Badge : public juce::Component, private juce::Timer
{
public:
    // key: this plugin's entry in the manifest; downloadPage: where to send the user if the
    // manifest gives no (valid) link
    Badge (const juce::String& key, const juce::String& currentVersion, const juce::String& downloadPage)
        : checker (Checker::get())
    {
        setVisible (false);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        juce::Component::SafePointer<Badge> safe (this);
        checker->whenReady ([safe, key, currentVersion, downloadPage] (const juce::var& m)
        {
            if (safe != nullptr) safe->show (evaluate (m, key, currentVersion, downloadPage));
        });
    }
    ~Badge() override { stopTimer(); }

    // e.g. tex::stencil (13.0f), so the lamp matches the plugin's lettering
    void setFont (juce::Font f) { font = f; repaint(); }
    // headless snapshot tests: show the lamp without asking the site
    void showForTesting (const juce::String& version) { show ({ version, kSiteRoot }); }
    const Result& getResult() const { return result; }

    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat().reduced (0.5f);
        const float pulse = 0.5f + 0.5f * std::sin (phase);
        const float glow = hover ? 1.0f : 0.55f + 0.45f * pulse;

        // a small riveted iron tag over the plate
        g.setColour (juce::Colour (0xff1d1815));
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (juce::Colour (0xffd2452a).withAlpha (hover ? 0.95f : 0.55f + 0.25f * pulse));
        g.drawRoundedRectangle (r, 3.0f, 1.2f);

        // the lamp
        const float d = r.getHeight() - 7.0f;
        const auto lamp = juce::Rectangle<float> (r.getX() + 5.0f, r.getCentreY() - d * 0.5f, d, d);
        g.setColour (juce::Colour (0xffff6a3d).withAlpha (0.35f * glow));
        g.fillEllipse (lamp.expanded (3.0f * glow));
        g.setColour (juce::Colour (0xff4a1d0c).interpolatedWith (juce::Colour (0xffff6a3d), glow));
        g.fillEllipse (lamp);
        g.setColour (juce::Colours::white.withAlpha (0.45f * glow));
        g.fillEllipse (lamp.withSizeKeepingCentre (d * 0.35f, d * 0.35f).translated (-d * 0.15f, -d * 0.15f));

        // UPDATE  V1.13.0 >
        auto text = r.withTrimmedLeft (lamp.getRight() - r.getX() + 6.0f).withTrimmedRight (5.0f);
        g.setFont (font);
        g.setColour (juce::Colour (0xffeadfc4).withAlpha (hover ? 1.0f : 0.9f));
        g.drawFittedText ("UPDATE  V" + result.latest + "  >", text.toNearestInt(), juce::Justification::centredLeft, 1, 0.7f);
    }

    void mouseEnter (const juce::MouseEvent&) override { hover = true; repaint(); }
    void mouseExit (const juce::MouseEvent&) override { hover = false; repaint(); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (result.available() && getLocalBounds().contains (e.getPosition()))
            juce::URL (result.url).launchInDefaultBrowser();
    }

private:
    void show (const Result& r)
    {
        result = r;
        setVisible (r.available());
        setTitle (r.available() ? "Update available: version " + r.latest + ". Opens the download page." : juce::String());
        setHelpText (getTitle());
        if (r.available()) startTimerHz (20); else stopTimer();
        repaint();
    }
    void timerCallback() override { phase += 0.16f; repaint(); }

    std::shared_ptr<Checker> checker;
    Result result;
    juce::Font font { juce::FontOptions (12.0f, juce::Font::bold) };
    float phase = 0;
    bool hover = false;
};
} // namespace cdupdate

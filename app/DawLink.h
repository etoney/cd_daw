#pragma once
// The DAW on Castle Danger Link (kind "daw"), so Overlord can run it.
//   Overlord -> DAW: daw-command {request, body, sig}: signed (see LinkLock.h); body holds {request, time, command, args}
//   DAW -> Overlord: daw-result  {request, command, ok, error?, result}
//   DAW -> everyone: status (every second) {name, version, extra: {file, tracks, length, playing}}
#include "CDLink.h"
#include "DawControl.h"
#include "LinkLock.h"

namespace cdd
{
class DawLink : private juce::Timer
{
public:
    DawLink (Session& s, std::shared_ptr<cdlink::Node> node = {})
        : control (s), session (s),
          endpoint ("daw", [this] (const juce::var& m) { handle (m); }, std::move (node))
    {
        startTimer (1000);
        sendStatus ("*");
    }
    ~DawLink() override { stopTimer(); }

    bool isOnline() const { return endpoint.isOnline(); }
    /** Overlord was heard from in the last few seconds (it says hello every 2 s while it runs). */
    bool overlordNearby() const { return lastOverlordMs > 0 && juce::Time::getMillisecondCounter() - lastOverlordMs < 5000; }
    DawControl& getControl() { return control; }

    /** After every command from Overlord (on the message thread): what it was and whether it worked. */
    std::function<void (const juce::String& command, bool ok)> onCommand;

private:
    void timerCallback() override { sendStatus ("*"); }

    void sendStatus (const juce::String& to)
    {
        auto m = cdlink::Endpoint::makeMessage ("status");
        m->setProperty ("name", appName);
        m->setProperty ("version", CD_DAW_VERSION);
        m->setProperty ("params", juce::var (new juce::DynamicObject()));
        m->setProperty ("extra", obj ({ { "file", session.file().getFullPathName() },
                                        { "tracks", session.tracks().size() },
                                        { "length", round3 (session.length().inSeconds()) },
                                        { "playing", session.transport().isPlaying() } }));
        endpoint.send (m, to);
    }

    void handle (const juce::var& m)
    {
        const auto type = m.getProperty ("type", "").toString();
        const auto from = m.getProperty ("from", "").toString();
        if (m.getProperty ("kind", "").toString() == "overlord") lastOverlordMs = juce::Time::getMillisecondCounter();
        if (type == "hello") { sendStatus (from); return; }
        if (type != "daw-command") return;

        juce::String command;
        auto reply = cdlink::Endpoint::makeMessage ("daw-result");
        reply->setProperty ("request", m.getProperty ("request", ""));
        bool ok = false;
        try
        {
            const auto asked = lock.open (m);   // only what's signed with this user's key
            command = asked.getProperty ("command", "").toString();
            reply->setProperty ("command", command);
            reply->setProperty ("result", control.runFromOutside (command, asked.getProperty ("args", juce::var (new juce::DynamicObject()))));
            ok = true;
        }
        catch (const std::exception& e)
        {
            reply->setProperty ("error", juce::String (e.what()));
        }
        reply->setProperty ("ok", ok);
        endpoint.send (reply, from);
        if (onCommand && command.isNotEmpty()) onCommand (command, ok);
    }

    DawControl control;
    LinkLock lock;
    Session& session;
    juce::uint32 lastOverlordMs = 0;
    cdlink::Endpoint endpoint;
};
} // namespace cdd

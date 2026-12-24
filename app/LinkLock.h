#pragma once
// The lock on Crucible's link. Crucible listens on this computer only, but any program on it could connect and send
// commands (open, save, render to a path). Now a command counts only when it's signed with a key that is kept in the
// user's own folder, where another user's programs can't read it. The link is a shared line (every Castle Danger plugin
// hears every message), so the key itself is never sent: each command carries an HMAC-SHA256 of its text, a time and a
// number used once, so a copied message doesn't work a second time.
//   daw-command {request, body, sig}
//   body: the JSON text {"request", "time" (ms since 1970), "command", "args"}
//   sig:  HMAC-SHA256 (key, body), in hex
// Overlord's side is linklock.py. What it doesn't stop: a program running as the same user can read that user's files,
// this key too.
#include <juce_cryptography/juce_cryptography.h>
#include "CDUpdate.h"
#include <random>
#if JUCE_MAC || JUCE_LINUX
 #include <fcntl.h>
 #include <sys/stat.h>
 #include <unistd.h>
#endif

namespace cdd
{
class LinkLock
{
public:
    static juce::File keyFile()
    {
       #if JUCE_MAC
        auto base = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Application Support/Castle Danger");
       #else
        auto base = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Castle Danger");
       #endif
        return base.getChildFile ("Crucible").getChildFile ("link.key");
    }
    explicit LinkLock (const juce::File& f = keyFile()) : key (readOrMake (f)) {}
    bool ready() const { return key.isNotEmpty(); }

    static juce::String sign (const juce::String& k, const juce::String& text)
    {
        juce::uint8 inner[64], outer[64];
        for (auto* p : { inner, outer }) juce::zeromem (p, 64);
        const auto kn = (size_t) juce::jmin (64, (int) k.getNumBytesAsUTF8());   // (the key is 64 hex characters: one block)
        std::memcpy (inner, k.toRawUTF8(), kn); std::memcpy (outer, k.toRawUTF8(), kn);
        for (int i = 0; i < 64; ++i) { inner[i] ^= 0x36; outer[i] ^= 0x5c; }
        juce::MemoryBlock a (inner, 64);
        a.append (text.toRawUTF8(), text.getNumBytesAsUTF8());
        const auto first = juce::SHA256 (a).getRawData();
        juce::MemoryBlock b (outer, 64);
        b.append (first.getData(), first.getSize());
        return juce::SHA256 (b).toHexString();
    }

    /** What a command message asks for ({command, args}), when it's signed, recent and new. Throws with a plain reason. */
    juce::var open (const juce::var& m, juce::int64 nowMs = juce::Time::currentTimeMillis())
    {
        if (! ready()) throw std::runtime_error ("Crucible couldn't make its link key (" + keyFile().getFullPathName().toStdString() + "), so it takes no commands. Can that folder be written to?");
        const auto body = m.getProperty ("body", "").toString(), sig = m.getProperty ("sig", "").toString();
        if (body.isEmpty() || sig.isEmpty())
            throw std::runtime_error ("this version of Crucible takes only signed commands, and this one wasn't: Overlord is older than Crucible. "
                                      "Quit Claude completely and open it again so it starts the Overlord that came with this Crucible. (It has to be Crucible's own, "
                                      "called crucible in Claude: the separate Overlord for the Mix System and Studio Pro can't run Crucible any more)");
        if (! same (sign (key, body), sig.toLowerCase()))
            throw std::runtime_error ("the command's signature is wrong, so it wasn't run. Quit Claude completely and open it again");
        const auto b = juce::JSON::parse (body);
        const auto request = b.getProperty ("request", "").toString();
        const auto sent = (juce::int64) b.getProperty ("time", 0);
        if (request.isEmpty() || request != m.getProperty ("request", "").toString()) throw std::runtime_error ("the command and its signature don't belong together");
        if (std::abs (nowMs - sent) > window) throw std::runtime_error ("the command is too old");
        for (auto it = used.begin(); it != used.end();) { if (nowMs - it->second > 2 * window) it = used.erase (it); else ++it; }
        if (! used.emplace (request, nowMs).second) throw std::runtime_error ("the command was already run");
        return b;
    }

private:
    static constexpr juce::int64 window = 120000;
    juce::String key;
    std::map<juce::String, juce::int64> used;

    static bool same (const juce::String& a, const juce::String& b)
    {
        if (a.length() != b.length()) return false;
        int d = 0;
        for (int i = 0; i < a.length(); ++i) d |= (int) (a[i] ^ b[i]);
        return d == 0;
    }
    static bool good (const juce::String& k) { return k.length() == 64 && k.containsOnly ("0123456789abcdef"); }
    static juce::String readOrMake (const juce::File& f)
    {
        auto read = [&f] { return f.existsAsFile() ? f.loadFileAsString().trim() : juce::String(); };
        if (const auto k = read(); good (k)) { onlyMine (f); return k; }
        std::random_device rd;   // the system's own secure random numbers (on Mac, Windows and Linux)
        juce::String k;
        for (int i = 0; i < 8; ++i) k << juce::String::toHexString ((juce::int64) (juce::uint32) rd()).paddedLeft ('0', 8);
        if (! f.getParentDirectory().createDirectory()) return {};
        f.deleteFile();   // (missing or damaged)
       #if JUCE_MAC || JUCE_LINUX
        const int fd = ::open (f.getFullPathName().toRawUTF8(), O_CREAT | O_EXCL | O_WRONLY, 0600);
        if (fd < 0) { const auto theirs = read(); return good (theirs) ? theirs : juce::String(); }   // another Crucible just made it
        const bool ok = ::write (fd, k.toRawUTF8(), 64) == 64;
        ::close (fd);
        return ok ? k : juce::String();
       #else
        return f.replaceWithText (k) ? k : juce::String();   // (a Windows user's AppData can't be read by other users)
       #endif
    }
    static void onlyMine (const juce::File& f)
    {
       #if JUCE_MAC || JUCE_LINUX
        ::chmod (f.getFullPathName().toRawUTF8(), 0600);
       #else
        juce::ignoreUnused (f);
       #endif
    }
};
} // namespace cdd

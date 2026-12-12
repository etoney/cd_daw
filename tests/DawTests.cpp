// Headless checks for the DAW: stems in, lining up, levels, mutes, render, save/open, and pictures of the window.
//   DawTests [folder for the window pictures]
#include "DawView.h"

namespace te = tracktion;
using namespace std::literals;

static int fails = 0, passes = 0;
static void check (bool ok, const juce::String& what)
{
    std::printf ("%s  %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    (ok ? passes : fails)++;
}

// a mono WAV: silence with one click (a single full-scale sample) at `clickAt` seconds, or a tone burst
static juce::File writeWav (const juce::File& f, double seconds, double clickAt, float amp = 1.0f, double toneHz = 0.0)
{
    const double sr = 44100.0;
    juce::AudioBuffer<float> b (1, (int) (seconds * sr));
    b.clear();
    if (toneHz > 0)
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const double t = i / sr;
            const double env = std::pow (std::abs (std::sin (juce::MathConstants<double>::pi * t * 1.5)), 3.0) * (0.4 + 0.6 * std::abs (std::sin (t * 0.7)));
            b.setSample (0, i, (float) (amp * env * std::sin (2.0 * juce::MathConstants<double>::pi * toneHz * t)));
        }
    else
        b.setSample (0, (int) (clickAt * sr), amp);
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
    auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (1).withBitsPerSample (24));
    if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    return f;
}

struct Rendered { double sr = 0; juce::AudioBuffer<float> buf; };
static Rendered readWav (const juce::File& f)
{
    Rendered r;
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
    if (rd == nullptr) return r;
    r.sr = rd->sampleRate;
    r.buf.setSize ((int) rd->numChannels, (int) rd->lengthInSamples);
    rd->read (&r.buf, 0, (int) rd->lengthInSamples, 0, true, true);
    return r;
}
// times (s) of samples louder than `thr` on channel 0, merged within 5 ms
static juce::Array<double> clicks (const Rendered& r, float thr = 0.2f)
{
    juce::Array<double> out;
    int last = -100000;
    for (int i = 0; i < r.buf.getNumSamples(); ++i)
        if (std::abs (r.buf.getSample (0, i)) > thr)
        {
            if (i - last > (int) (0.005 * r.sr)) out.add (i / r.sr);
            last = i;
        }
    return out;
}
static float peak (const Rendered& r) { return r.buf.getNumSamples() > 0 ? r.buf.getMagnitude (0, 0, r.buf.getNumSamples()) : 0.0f; }

static void pump (int ms)
{
    auto end = juce::Time::getMillisecondCounter() + (juce::uint32) ms;
    while (juce::Time::getMillisecondCounter() < end)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
}

static void snapshot (juce::Component& c, const juce::File& png)
{
    auto img = c.createComponentSnapshot (c.getLocalBounds(), true, 1.0f);
    png.deleteFile();
    juce::FileOutputStream os (png);
    juce::PNGImageFormat().writeImageToStream (img, os);
    std::printf ("wrote %s\n", png.getFullPathName().toRawUTF8());
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    auto shots = argc > 1 ? juce::File (juce::String (argv[1])) : juce::File();
    auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("cd_daw_tests");
    dir.deleteRecursively(); dir.createDirectory();

    {
        auto enginePtr = cdd::makeEngine ("DawTests");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        check (s.tracks().isEmpty(), "a new session starts with no tracks");

        // stems: a folder drop picks up the audio files only, sorted
        auto stems = dir.getChildFile ("stems"); stems.createDirectory();
        writeWav (stems.getChildFile ("Kick.wav"), 2.0, 0.5);
        writeWav (stems.getChildFile ("Bass.wav"), 2.0, 0.5, 0.5f);
        stems.getChildFile ("notes.txt").replaceWithText ("not audio");
        auto files = cdd::audioFilesIn ({ stems.getFullPathName() });
        check (files.size() == 2 && files[0].getFileName() == "Bass.wav", "a dropped folder gives its audio files, sorted");

        auto made = s.addStems (files);
        check (made.size() == 2 && s.tracks().size() == 2, "each stem gets its own track");
        check (s.tracks()[0]->getName() == "Bass" && s.tracks()[1]->getName() == "Kick", "tracks are named after the files");
        check (made[0]->getPosition().getStart() == 0s && made[1]->getPosition().getStart() == 0s, "stems start at 0:00");
        check (std::abs (s.length().inSeconds() - 2.0) < 0.001, "the session is as long as the stems");
        check (s.tracks()[0]->getColour() != s.tracks()[1]->getColour(), "each track gets its own colour");

        // render: both clicks land together at 0.5 s
        auto mix = dir.getChildFile ("mix1.wav");
        check (s.renderMix (mix, 32) && mix.existsAsFile(), "the mix renders to a WAV");
        auto r = readWav (mix);
        auto c = clicks (r);
        check (c.size() == 1 && std::abs (c[0] - 0.5) < 0.0005, "lined up: one click at 0.5 s (" + juce::String (c.size()) + " found)");
        const float bothPeak = peak (r);
        check (bothPeak > 0.9f && bothPeak < 1.2f, "both stems at 0 dB add up, centred (peak " + juce::String (bothPeak, 3) + ")");

        // align: move the Kick 250 ms later
        auto* kick = made[1];
        cdd::Session::moveClip (*kick, 0.25s);
        check (kick->getPosition().getStart() == 0.25s, "a clip moves to a new start");
        check (std::abs (kick->getPosition().getLength().inSeconds() - 2.0) < 1e-6, "moving keeps the clip's length");
        s.renderMix (mix = dir.getChildFile ("mix2.wav"), 32); r = readWav (mix);
        c = clicks (r);
        check (c.size() == 2 && std::abs (c[0] - 0.5) < 0.0005 && std::abs (c[1] - 0.75) < 0.0005,
               "moved 250 ms: the Kick's click follows to 0.75 s");
        cdd::Session::moveClip (*kick, -1.0s);
        check (kick->getPosition().getStart() == 0s, "a clip can't go before 0:00");
        cdd::Session::moveClip (*kick, 0.25s);

        // snapping targets
        auto pts = s.snapPoints (kick);
        check (pts.contains (0s) && pts.contains (2s) && ! pts.contains (0.25s), "snap points: 0:00 and the other clips' edges, not its own");

        // level, pan, mute
        s.tracks()[1]->getVolumePlugin()->setVolumeDb (-6.0206f);
        s.renderMix (mix = dir.getChildFile ("mix3.wav"), 32); r = readWav (mix);
        c = clicks (r, 0.1f);
        float kickPeak = 0, kick0 = bothPeak / 1.5f;   // the Kick alone at 0 dB
        for (int i = (int) (0.74 * r.sr); i < (int) (0.76 * r.sr); ++i) kickPeak = std::max (kickPeak, std::abs (r.buf.getSample (0, i)));
        check (std::abs (kickPeak - kick0 * 0.5f) < 0.02f, "the Kick at -6 dB peaks at half (" + juce::String (kickPeak, 3) + " vs " + juce::String (kick0, 3) + ")");
        s.tracks()[1]->setMute (true);
        s.renderMix (mix = dir.getChildFile ("mix4.wav"), 32); r = readWav (mix);
        c = clicks (r, 0.1f);
        check (c.size() == 1 && std::abs (c[0] - 0.5) < 0.0005, "muted: the Kick is gone from the mix (" + juce::String (c.size()) + " clicks, peak " + juce::String (peak (r), 3) + ")");
        s.tracks()[1]->setMute (false);
        s.tracks()[0]->setSolo (true);
        s.renderMix (mix = dir.getChildFile ("mix5.wav"), 32); r = readWav (mix);
        c = clicks (r, 0.1f);
        check (c.size() == 1 && std::abs (c[0] - 0.5) < 0.0005, "solo: only the Bass plays (" + juce::String (c.size()) + " clicks: " + (c.size() ? juce::String (c[0], 3) + (c.size() > 1 ? " " + juce::String (c[1], 3) : juce::String()) : juce::String()) + ")");
        s.tracks()[0]->setSolo (false);
        s.tracks()[0]->getVolumePlugin()->setPan (-1.0f);
        s.renderMix (mix = dir.getChildFile ("mix6.wav"), 32); r = readWav (mix);
        float lBass = 0, rBass = 0;
        for (int i = (int) (0.49 * r.sr); i < (int) (0.51 * r.sr); ++i)
        {
            lBass = std::max (lBass, std::abs (r.buf.getSample (0, i)));
            if (r.buf.getNumChannels() > 1) rBass = std::max (rBass, std::abs (r.buf.getSample (1, i)));
        }
        check (r.buf.getNumChannels() == 2 && lBass > 0.3f && rBass < 0.01f, "panned hard left: the Bass is only on the left");

        // one file dropped onto a track, part-way in
        auto extra = writeWav (dir.getChildFile ("Kick 2.wav"), 1.0, 0.1);
        auto* clip3 = s.addClip (*s.tracks()[1], extra, 3.0s);
        check (clip3 != nullptr && s.tracks()[1]->getClips().size() == 2 && clip3->getPosition().getStart() == 3s,
               "a file dropped on a track lands there, where it was dropped");
        check (std::abs (s.length().inSeconds() - 4.0) < 0.001, "the session grows to the last clip");
        clip3->moveTo (*s.tracks()[0]);
        check (s.tracks()[0]->getClips().size() == 2 && clip3->getClipTrack() == s.tracks()[0], "a clip moves to another track");

        // save and open
        auto sf = dir.getChildFile ("Song");
        check (s.saveAs (sf) && s.file().getFileName() == "Song.cdsession", "saves as a .cdsession");
        cdd::Session s2 (engine);
        check (s2.open (s.file()), "opens again");
        auto t2 = s2.tracks();
        check (t2.size() == 2 && t2[0]->getName() == "Bass" && t2[1]->getName() == "Kick", "tracks come back, in order, with names");
        bool startOk = t2.size() == 2 && t2[1]->getClips().size() == 1 && t2[1]->getClips()[0]->getPosition().getStart() == 0.25s;
        check (startOk, "the Kick is still 250 ms late after opening");
        check (t2.size() == 2 && std::abs (t2[1]->getVolumePlugin()->getVolumeDb() + 6.02f) < 0.05f
                              && std::abs (t2[0]->getVolumePlugin()->getPan() + 1.0f) < 0.01f, "levels and pans come back");
        s2.renderMix (mix = dir.getChildFile ("mix7.wav"), 32); r = readWav (mix);
        c = clicks (r, 0.1f);
        check (c.size() >= 2 && std::abs (c[0] - 0.5) < 0.0005 && std::abs (c[1] - 0.75) < 0.0005, "the opened session renders the same");
        s.newSession();
        check (s.tracks().isEmpty() && s.file() == juce::File(), "NEW starts again, empty");
    }

    // the window
    if (shots != juce::File())
    {
        shots.createDirectory();
        auto enginePtr = cdd::makeEngine ("DawTestsGui");
        auto& engine = *enginePtr;
        cdd::Session s (engine);
        {
            cdd::DawView v (engine, s);
            v.setSize (1400, 820);
            pump (200);
            snapshot (v, shots.getChildFile ("daw_empty.png"));
        }
        auto st = dir.getChildFile ("song"); st.createDirectory();
        const char* names[] { "Drums", "Bass", "Rhythm Guitar L", "Rhythm Guitar R", "Lead Vocal", "Lead Guitar" };
        const double hz[] { 70, 55, 196, 220, 330, 440 };
        juce::Array<juce::File> fs;
        for (int i = 0; i < 6; ++i)
            fs.add (writeWav (st.getChildFile (juce::String (names[i]) + ".wav"), i == 5 ? 12.0 : 36.0, 0, 0.8f, hz[i]));
        s.addStems (fs);
        cdd::Session::moveClip (*s.tracks()[5]->getClips()[0], 14.5s);
        s.tracks()[2]->getVolumePlugin()->setPan (-0.7f);
        s.tracks()[3]->getVolumePlugin()->setPan (0.7f);
        s.tracks()[4]->getVolumePlugin()->setVolumeDb (-2.5f);
        s.tracks()[3]->setMute (true);
        s.transport().setPosition (9.0s);
        cdd::DawView v (engine, s);
        v.setSize (1400, 820);
        v.getView().select (s.tracks()[5]->getClips()[0]);
        for (int i = 0; i < 100 && ! te::SmartThumbnail::areThumbnailsFullyLoaded (engine); ++i) pump (50);
        pump (300);
        check (v.getSession().tracks().size() == 6, "the window shows the session's tracks");
        snapshot (v, shots.getChildFile ("daw_stems.png"));
    }

    std::printf ("\n%d passed, %d failed\n", passes, fails);
    dir.deleteRecursively();
    return fails == 0 ? 0 : 1;
}

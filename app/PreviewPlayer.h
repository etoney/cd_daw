#pragma once
// Plays a suggested reference song's 30-second preview (Dec 20, 2026). Crucible already measures each suggestion on
// Apple's free preview before listing it; the preview it measured is kept (as a WAV, so both computers can read it)
// and a PLAY button on the suggestion plays it. It plays on its own, outside the song: the song stops while it plays.
#include "Session.h"

namespace cdd
{
class PreviewPlayer : private juce::Timer
{
public:
    /** Called when what's playing changes (started, stopped, ran out). */
    std::function<void()> onChange;

    explicit PreviewPlayer (te::Engine& e) : engine (e)
    {
        formats.registerBasicFormats();
        player.setSource (&transport);
    }
    ~PreviewPlayer() override { stop(); detach(); player.setSource (nullptr); transport.setSource (nullptr); }

    /** Plays this file (stops whatever preview was playing). False if it can't be read. */
    bool play (const juce::File& f)
    {
        stop();
        std::unique_ptr<juce::AudioFormatReader> rd { formats.createReaderFor (f) };
        if (rd == nullptr) return false;
        const double rate = rd->sampleRate;
        auto src = std::make_unique<juce::AudioFormatReaderSource> (rd.release(), true);
        transport.setSource (src.get(), 0, nullptr, rate, 2);
        source = std::move (src);
        attach();
        transport.setGain (0.7f);   // a mastered song: a little under full, so it doesn't jump out at you
        transport.setPosition (0);
        transport.start();
        playing = f;
        startTimerHz (5);
        if (onChange) onChange();
        return true;
    }
    void stop()
    {
        stopTimer();
        const bool was = playing != juce::File();
        transport.stop();
        transport.setSource (nullptr);
        source.reset();
        playing = juce::File();
        if (was && onChange) onChange();
    }
    /** The preview playing now (none: an empty File). */
    juce::File current() const { return playing; }
    /** 0..1 through it. */
    double progress() const { const double len = transport.getLengthInSeconds(); return len > 0 ? transport.getCurrentPosition() / len : 0.0; }

private:
    void timerCallback() override
    {
        if (playing != juce::File() && (transport.hasStreamFinished() || ! transport.isPlaying())) { stop(); return; }
        if (onChange) onChange();   // the button's progress
    }
    void attach() { if (! attached) { engine.getDeviceManager().deviceManager.addAudioCallback (&player); attached = true; } }
    void detach() { if (attached) { engine.getDeviceManager().deviceManager.removeAudioCallback (&player); attached = false; } }

    te::Engine& engine;
    juce::AudioFormatManager formats;
    juce::AudioTransportSource transport;
    juce::AudioSourcePlayer player;
    std::unique_ptr<juce::AudioFormatReaderSource> source;
    juce::File playing;
    bool attached = false;
};
} // namespace cdd

#pragma once
// Plays the active reference song from the same spot as the mix, turned to the mix's loudness,
// so switching between them compares the sound, not the volume.
#include "Session.h"

namespace cdd
{
class ReferencePlayer
{
public:
    explicit ReferencePlayer (te::Engine& e) : engine (e)
    {
        formats.registerBasicFormats();
        player.setSource (&transport);
        engine.getDeviceManager().deviceManager.addAudioCallback (&player);
    }
    ~ReferencePlayer()
    {
        engine.getDeviceManager().deviceManager.removeAudioCallback (&player);
        transport.setSource (nullptr);
        player.setSource (nullptr);
    }

    bool load (const juce::File& f)
    {
        if (f == file && source != nullptr) return true;
        transport.stop();
        transport.setSource (nullptr);
        source.reset();
        file = f;
        auto* rd = formats.createReaderFor (f);
        if (rd == nullptr) { file = juce::File(); return false; }
        source = std::make_unique<juce::AudioFormatReaderSource> (rd, true);
        transport.setSource (source.get(), 0, nullptr, rd->sampleRate, 2);
        referenceLoudness = loudnessOf (f);
        return true;
    }
    const juce::File& getFile() const { return file; }

    /** The reference's level change so it sounds as loud as the mix. */
    void matchTo (double mixLoudness)
    {
        matchDb = juce::jlimit (-30.0, 30.0, mixLoudness - referenceLoudness);
        transport.setGain ((float) juce::Decibels::decibelsToGain (matchDb));
    }
    double getMatchDb() const { return matchDb; }

    void play (double fromSeconds)
    {
        if (source == nullptr) return;
        transport.setPosition (juce::jmax (0.0, fromSeconds));
        transport.start();
    }
    void stop() { transport.stop(); }
    void setPosition (double s) { transport.setPosition (juce::jmax (0.0, s)); }
    double getPosition() const { return transport.getCurrentPosition(); }
    bool isPlaying() const { return transport.isPlaying(); }
    double getLength() const { return transport.getLengthInSeconds(); }

private:
    te::Engine& engine;
    juce::AudioFormatManager formats;
    juce::AudioSourcePlayer player;
    juce::AudioTransportSource transport;
    std::unique_ptr<juce::AudioFormatReaderSource> source;
    juce::File file;
    double referenceLoudness = -100.0, matchDb = 0.0;
};
} // namespace cdd

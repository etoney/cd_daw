#pragma once
// Instant comparisons: BEFORE (the stems as they came in: no effects, every level at 0 dB, centred),
// AFTER (the mix) and the REFERENCE play together in sync, and a button only changes which one you hear.
// Before and the reference are turned to the mix's loudness, so you compare the sound, not the volume.
#include "Session.h"

namespace cdd
{
/** Writes BEFORE: every heard track's clips summed with no effects, at 0 dB and centred
    (a mono stem at the same centre level as the DAW's pan). Returns false if there's nothing to write. */
inline bool renderBefore (Session& s, const juce::File& out)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    struct Src { std::unique_ptr<juce::AudioFormatReader> rd; double start, offset, length; };
    std::vector<Src> srcs;
    double rate = 0;
    bool anySolo = false;
    for (auto* t : s.tracks()) anySolo = anySolo || t->isSolo (false);
    for (auto* t : s.tracks())
    {
        if (t->isMuted (false) || (anySolo && ! t->isSolo (false))) continue;
        for (auto* c : t->getClips())
            if (auto* w = dynamic_cast<te::WaveAudioClip*> (c))
                if (std::unique_ptr<juce::AudioFormatReader> rd { fm.createReaderFor (w->getOriginalFile()) })
                {
                    if (rate == 0) rate = rd->sampleRate;
                    auto pos = c->getPosition();
                    srcs.push_back ({ std::move (rd), pos.getStart().inSeconds(), pos.getOffset().inSeconds(), pos.getLength().inSeconds() });
                }
    }
    if (srcs.empty() || rate <= 0) return false;
    const auto total = (juce::int64) std::ceil (s.length().inSeconds() * rate);
    out.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os (out.createOutputStream().release());
    if (os == nullptr) return false;
    auto writer = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (2).withBitsPerSample (32));
    if (writer == nullptr) return false;
    const int chunk = 65536;
    juce::AudioBuffer<float> mix (2, chunk), tmp (2, chunk);
    const float centre = 0.70710678f;
    for (juce::int64 pos = 0; pos < total; pos += chunk)
    {
        const int len = (int) juce::jmin ((juce::int64) chunk, total - pos);
        mix.clear();
        for (auto& sc : srcs)
        {
            const auto clipStart = (juce::int64) std::llround (sc.start * rate);
            const auto clipEnd = clipStart + (juce::int64) std::llround (sc.length * rate);
            const auto from = juce::jmax (pos, clipStart), to = juce::jmin (pos + len, clipEnd);
            if (to <= from) continue;
            const auto fileStart = (juce::int64) std::llround (sc.offset * sc.rd->sampleRate) + (from - clipStart);
            const int n = (int) (to - from);
            tmp.clear();
            sc.rd->read (&tmp, 0, n, fileStart, true, true);
            const bool mono = sc.rd->numChannels == 1;
            for (int ch = 0; ch < 2; ++ch)
                mix.addFrom (ch, (int) (from - pos), tmp, mono ? 0 : ch, 0, n, mono ? centre : 1.0f);
        }
        writer->writeFromAudioSampleBuffer (mix, 0, len);
    }
    return true;
}

class ReferencePlayer
{
public:
    enum Which { before = 0, after = 1, reference = 2 };

    explicit ReferencePlayer (te::Engine& e) : engine (e)
    {
        formats.registerBasicFormats();
        player.setSource (&tri);
        engine.getDeviceManager().deviceManager.addAudioCallback (&player);
    }
    ~ReferencePlayer()
    {
        engine.getDeviceManager().deviceManager.removeAudioCallback (&player);
        player.setSource (nullptr);
        tri.clear();
    }

    /** Loads the three files; `matchDb` turns each one (before, after, reference) to the mix's loudness. */
    bool load (const juce::File& beforeFile, const juce::File& afterFile, const juce::File& refFile, std::array<double, 3> matchDb)
    {
        tri.clear();
        std::array<juce::File, 3> files { beforeFile, afterFile, refFile };
        bool any = false;
        for (int i = 0; i < 3; ++i)
            if (files[(size_t) i].existsAsFile())
                if (auto* rd = formats.createReaderFor (files[(size_t) i]))
                {
                    tri.set (i, std::make_unique<juce::AudioFormatReaderSource> (rd, true), rd->sampleRate);
                    any = true;
                }
        match = matchDb;
        for (int i = 0; i < 3; ++i) tri.setMatch (i, (float) juce::Decibels::decibelsToGain (match[(size_t) i]));
        return any;
    }
    bool has (Which w) const { return tri.has ((int) w); }
    double getMatchDb (Which w) const { return match[(size_t) w]; }

    /** Which one you hear: instant (a 10 ms crossfade, no gap). */
    void hear (Which w) { listening = w; tri.select ((int) w); }
    Which hearing() const { return listening; }

    void play (double fromSeconds) { tri.start (fromSeconds); }
    void stop() { tri.stop(); }
    void setPosition (double s) { tri.setPosition (s); }
    double getPosition() const { return tri.getPosition(); }
    bool isPlaying() const { return tri.isPlaying(); }

private:
    /** Three transports that always move together (started, stopped and moved under one lock, so they stay sample-locked). */
    struct Tri : public juce::AudioSource
    {
        std::array<std::unique_ptr<juce::AudioFormatReaderSource>, 3> src;
        std::array<std::unique_ptr<juce::AudioTransportSource>, 3> tp;
        std::array<float, 3> target { 0, 1, 0 }, gain { 0, 1, 0 }, matchGain { 1, 1, 1 };
        juce::AudioBuffer<float> tmp;
        double rate = 44100; int block = 512;
        bool prepared = false;
        juce::CriticalSection lock;

        void set (int i, std::unique_ptr<juce::AudioFormatReaderSource> s, double fileRate)
        {
            auto t = std::make_unique<juce::AudioTransportSource>();
            t->setSource (s.get(), 0, nullptr, fileRate, 2);
            if (prepared) t->prepareToPlay (block, rate);
            const juce::ScopedLock sl (lock);
            tp[(size_t) i] = std::move (t);
            src[(size_t) i] = std::move (s);
        }
        void clear()
        {
            std::array<std::unique_ptr<juce::AudioTransportSource>, 3> oldT;
            std::array<std::unique_ptr<juce::AudioFormatReaderSource>, 3> oldS;
            {
                const juce::ScopedLock sl (lock);
                oldT.swap (tp); oldS.swap (src);
            }
            for (auto& t : oldT) if (t) t->setSource (nullptr);
        }
        bool has (int i) const { return tp[(size_t) i] != nullptr; }
        void setMatch (int i, float g) { const juce::ScopedLock sl (lock); matchGain[(size_t) i] = g; }
        void select (int w) { const juce::ScopedLock sl (lock); for (int i = 0; i < 3; ++i) target[(size_t) i] = i == w ? 1.0f : 0.0f; }
        void start (double from)
        {
            const juce::ScopedLock sl (lock);
            for (auto& t : tp) if (t) { t->setPosition (juce::jmax (0.0, from)); t->start(); }
        }
        void stop() { const juce::ScopedLock sl (lock); for (auto& t : tp) if (t) t->stop(); }
        void setPosition (double s) { const juce::ScopedLock sl (lock); for (auto& t : tp) if (t) t->setPosition (juce::jmax (0.0, s)); }
        double getPosition() const { for (auto& t : tp) if (t) return t->getCurrentPosition(); return 0; }
        bool isPlaying() const { for (auto& t : tp) if (t && t->isPlaying()) return true; return false; }

        void prepareToPlay (int b, double sr) override
        {
            block = b; rate = sr; prepared = true;
            tmp.setSize (2, juce::jmax (b, 4096));
            const juce::ScopedLock sl (lock);
            for (auto& t : tp) if (t) t->prepareToPlay (b, sr);
        }
        void releaseResources() override { const juce::ScopedLock sl (lock); for (auto& t : tp) if (t) t->releaseResources(); prepared = false; }
        void getNextAudioBlock (const juce::AudioSourceChannelInfo& info) override
        {
            info.clearActiveBufferRegion();
            const juce::ScopedLock sl (lock);
            const int n = info.numSamples;
            if (tmp.getNumSamples() < n) return;   // never allocate here
            const float step = 1.0f / (float) juce::jmax (1.0, rate * 0.01);   // 10 ms
            for (int i = 0; i < 3; ++i)
            {
                auto& t = tp[(size_t) i];
                if (! t) continue;
                juce::AudioSourceChannelInfo sub (&tmp, 0, n);
                t->getNextAudioBlock (sub);   // every transport runs, heard or not: that keeps them locked together
                for (int s = 0; s < n; ++s)
                {
                    float& g = gain[(size_t) i];
                    const float to = target[(size_t) i];
                    g = g < to ? juce::jmin (to, g + step) : juce::jmax (to, g - step);
                    if (g <= 0.0f) continue;
                    for (int ch = 0; ch < juce::jmin (2, info.buffer->getNumChannels()); ++ch)
                        info.buffer->addSample (ch, info.startSample + s, tmp.getSample (ch, s) * g * matchGain[(size_t) i]);
                }
            }
        }
    };

    te::Engine& engine;
    juce::AudioFormatManager formats;
    juce::AudioSourcePlayer player;
    Tri tri;
    std::array<double, 3> match { 0, 0, 0 };
    Which listening = after;
};
} // namespace cdd

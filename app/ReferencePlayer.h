#pragma once
// Hold to hear: while BEFORE (or B) is held you hear the stems as they came in; while REF (or R) is held you
// hear the reference song. Let go and you're back on the live mix, which never stopped. Both play inside the
// DAW's own output, in step with the playhead, so the switch is instant (a 10 ms crossfade, no gap).
// BEFORE is turned to the mix's loudness over the last few seconds; the reference to the mix's loudness so far.
#include "Session.h"

namespace cdd
{
//==============================================================================
/** What BEFORE is made from: every heard clip, as it sits on the timeline. Taken on the message thread. */
struct BeforeSnapshot
{
    struct Clip { juce::File file; double start = 0, offset = 0, length = 0; };
    std::vector<Clip> clips;
    double length = 0;
    /** Changes only when something BEFORE depends on changes (clips, mutes, solos), not with levels or effects. */
    juce::String signature() const
    {
        juce::String s (length, 3);
        for (auto& c : clips) s << "|" << c.file.getFullPathName() << "@" << juce::String (c.start, 4) << "+" << juce::String (c.offset, 4) << "~" << juce::String (c.length, 4);
        return s;
    }
};

inline BeforeSnapshot snapshotBefore (Session& s)
{
    BeforeSnapshot snap;
    bool anySolo = false;
    for (auto* t : s.tracks()) anySolo = anySolo || t->isSolo (false);
    for (auto* t : s.tracks())
    {
        if (t->isMuted (false) || (anySolo && ! t->isSolo (false))) continue;
        for (auto* c : t->getClips())
            if (auto* w = dynamic_cast<te::WaveAudioClip*> (c))
            {
                auto pos = c->getPosition();
                snap.clips.push_back ({ w->getOriginalFile(), pos.getStart().inSeconds(), pos.getOffset().inSeconds(), pos.getLength().inSeconds() });
            }
    }
    snap.length = s.length().inSeconds();
    return snap;
}

/** Writes BEFORE: the clips summed with no effects, at 0 dB and centred (a mono stem at the same centre
    level as the DAW's pan). Safe on any thread. Returns false if there's nothing to write. */
inline bool renderBefore (const BeforeSnapshot& snap, const juce::File& out)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    struct Src { std::unique_ptr<juce::AudioFormatReader> rd; double start, offset, length; };
    std::vector<Src> srcs;
    double rate = 0;
    for (auto& c : snap.clips)
        if (std::unique_ptr<juce::AudioFormatReader> rd { fm.createReaderFor (c.file) })
        {
            if (rate == 0) rate = rd->sampleRate;
            srcs.push_back ({ std::move (rd), c.start, c.offset, c.length });
        }
    if (srcs.empty() || rate <= 0) return false;
    const auto total = (juce::int64) std::ceil (snap.length * rate);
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
inline bool renderBefore (Session& s, const juce::File& out) { return renderBefore (snapshotBefore (s), out); }

//==============================================================================
/** A running K-weighted loudness: over the last few seconds, and over everything since reset. */
class LoudnessMeter
{
public:
    void prepare (double sr)
    {
        rate = sr;
        auto shelf = juce::dsp::IIR::Coefficients<float>::makeHighShelf (sr, 1681.0, 0.71f, juce::Decibels::decibelsToGain (4.0f));
        auto hp = juce::dsp::IIR::Coefficients<float>::makeHighPass (sr, 38.0, 0.5f);
        for (int ch = 0; ch < 2; ++ch) { *a[ch].coefficients = *shelf; *b[ch].coefficients = *hp; a[ch].reset(); b[ch].reset(); }
        blockLen = juce::jmax (1, (int) (sr * 0.1));
        reset();
    }
    void reset() { acc = 0; accN = 0; ring.fill (-1.0); ringPos = 0; totalSum = 0; totalBlocks = 0; }
    /** Audio thread. */
    void add (const float* l, const float* r, int n)
    {
        for (int i = 0; i < n; ++i)
        {
            const float x0 = b[0].processSample (a[0].processSample (l[i]));
            const float x1 = r != nullptr ? b[1].processSample (a[1].processSample (r[i])) : x0;
            acc += (double) x0 * x0 + (double) x1 * x1;
            if (++accN >= blockLen)
            {
                const double ms = acc / accN;
                ring[(size_t) ringPos] = ms; ringPos = (ringPos + 1) % (int) ring.size();
                if (ms > 1.0e-7) { totalSum += ms; ++totalBlocks; }   // silence doesn't pull the level down
                acc = 0; accN = 0;
                double s = 0; int c = 0;
                for (auto v : ring) if (v > 1.0e-7) { s += v; ++c; }
                recentDb = c > 0 ? (float) (-0.691 + 10.0 * std::log10 (s / c)) : -100.0f;
                overallDb = totalBlocks > 0 ? (float) (-0.691 + 10.0 * std::log10 (totalSum / totalBlocks)) : -100.0f;
            }
        }
    }
    std::atomic<float> recentDb { -100.0f }, overallDb { -100.0f };
private:
    double rate = 44100;
    juce::dsp::IIR::Filter<float> a[2], b[2];
    int blockLen = 4410, accN = 0, ringPos = 0;
    double acc = 0, totalSum = 0; juce::int64 totalBlocks = 0;
    std::array<double, 30> ring {};   // 3 seconds
};

//==============================================================================
/** Sits on the DAW's final output. Lets the live mix through, or swaps in BEFORE or the reference while held. */
class CompareOutput : public juce::AudioProcessor
{
public:
    enum Which { live = 0, before = 1, reference = 2 };

    CompareOutput() : juce::AudioProcessor (BusesProperties().withOutput ("Out", juce::AudioChannelSet::stereo(), true)) { formats.registerBasicFormats(); }
    ~CompareOutput() override { for (auto& f : feeds) if (f.tp) f.tp->setSource (nullptr); }

    /** Message thread: what to play for BEFORE / the reference (an empty file clears it). */
    bool setFile (Which w, const juce::File& file)
    {
        if (w == live) return false;
        std::unique_ptr<juce::AudioFormatReaderSource> src;
        std::unique_ptr<juce::AudioTransportSource> tp;
        if (file.existsAsFile())
            if (auto* rd = formats.createReaderFor (file))
            {
                src = std::make_unique<juce::AudioFormatReaderSource> (rd, true);
                tp = std::make_unique<juce::AudioTransportSource>();
                tp->setSource (src.get(), 0, nullptr, rd->sampleRate, 2);
                if (prepared) tp->prepareToPlay (block, rate);
                if (running) { tp->setPosition (otherPosition (w)); tp->start(); }
            }
        Feed old;
        {
            const juce::ScopedLock sl (lock);
            auto& f = feeds[(size_t) w];
            old.src = std::move (f.src); old.tp = std::move (f.tp);
            f.src = std::move (src); f.tp = std::move (tp);
        }
        if (w == before) beforeMeter.reset();
        if (old.tp) old.tp->setSource (nullptr);
        return feeds[(size_t) w].tp != nullptr;
    }
    bool has (Which w) const { return w == live || feeds[(size_t) w].tp != nullptr; }

    /** Message thread: the feeds follow the playhead. */
    void start (double seconds)
    {
        const juce::ScopedLock sl (lock);
        for (auto& f : feeds) if (f.tp) { f.tp->setPosition (juce::jmax (0.0, seconds)); f.tp->start(); }
        running = true; lastStart = seconds;
    }
    void stop() { const juce::ScopedLock sl (lock); for (auto& f : feeds) if (f.tp) f.tp->stop(); running = false; liveMeterArmed = false; }
    void seek (double seconds) { const juce::ScopedLock sl (lock); lastStart = seconds; for (auto& f : feeds) if (f.tp) f.tp->setPosition (juce::jmax (0.0, seconds)); }
    bool isRunning() const { return running; }
    double position() const { for (auto& f : feeds) if (f.tp) return f.tp->getCurrentPosition(); return 0; }

    /** What you hear: instant. */
    void hold (Which w) { holding = (int) w; }
    Which held() const { return (Which) holding.load(); }

    void setMatchDb (Which w, float db) { matchGain[(size_t) w] = juce::Decibels::decibelsToGain (db); matchDb[(size_t) w] = db; }
    float getMatchDb (Which w) const { return matchDb[(size_t) w]; }
    /** A new playthrough: the mix's "loudness so far" starts again. */
    void restartMixLoudness() { liveMeterArmed = false; }

    LoudnessMeter liveMeter, beforeMeter;

    // meters of what you hear (the mix, before BEFORE or REF are swapped in)
    std::atomic<float> truePeakDb { -100.0f }, peakHoldDb { -100.0f }, correlation { 1.0f };
    std::atomic<float> levelL { -100.0f }, levelR { -100.0f };   // each side's peak, for the header meter
    static constexpr int scopeSize = 4096;
    std::array<float, scopeSize> scope {};   // the last samples (mono), for the spectrum
    std::atomic<int> scopePos { 0 };
    void resetPeakHold() { peakHoldDb = -100.0f; }
    double getRate() const { return rate; }

    //==============================================================================
    void prepareToPlay (double sr, int blockSize) override
    {
        const juce::ScopedLock sl (lock);
        if (sr <= 0) sr = 44100;
        if (blockSize <= 0) blockSize = 512;
        rate = sr; block = blockSize; prepared = true;
        tmp[0].setSize (2, juce::jmax (blockSize, 8192)); tmp[1].setSize (2, juce::jmax (blockSize, 8192));
        meterBuf.setSize (2, juce::jmax (blockSize, 8192));
        oversampler = std::make_unique<juce::dsp::Oversampling<float>> (2, 2, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, false, false);
        oversampler->initProcessing ((size_t) juce::jmax (blockSize, 8192));
        corrA = 1.0 - std::exp (-1.0 / (sr * 0.3));
        for (auto& f : feeds) if (f.tp) f.tp->prepareToPlay (blockSize, sr);
        liveMeter.prepare (sr); beforeMeter.prepare (sr);
    }
    void releaseResources() override { const juce::ScopedLock sl (lock); for (auto& f : feeds) if (f.tp) f.tp->releaseResources(); prepared = false; }

    void processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override
    {
        const int n = buf.getNumSamples(), chans = juce::jmin (2, buf.getNumChannels());
        if (n <= 0 || chans <= 0) return;
        if (! liveMeterArmed.exchange (true)) liveMeter.reset();
        liveMeter.add (buf.getReadPointer (0), chans > 1 ? buf.getReadPointer (1) : nullptr, n);
        meter (buf, n, chans);
        const int want = holding.load();
        const juce::ScopedTryLock sl (lock);
        if (! sl.isLocked() || n > tmp[0].getNumSamples()) { glideTo (live, n, nullptr); return; }
        bool got[3] { true, false, false };
        for (int i = 1; i < 3; ++i)
        {
            auto& f = feeds[(size_t) i];
            if (! f.tp) continue;
            juce::AudioSourceChannelInfo sub (&tmp[i - 1], 0, n);
            f.tp->getNextAudioBlock (sub);   // runs whether heard or not, so it stays in step
            got[i] = true;
            if (i == before && running) beforeMeter.add (tmp[0].getReadPointer (0), tmp[0].getReadPointer (1), n);
        }
        glideTo (got[want] ? (Which) want : live, n, &buf);
    }

    const juce::String getName() const override { return "Crucible compare"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override { return true; }

private:
    struct Feed { std::unique_ptr<juce::AudioFormatReaderSource> src; std::unique_ptr<juce::AudioTransportSource> tp; };
    std::array<Feed, 3> feeds;   // [0] unused: live is the DAW's own output
    juce::AudioBuffer<float> tmp[2];
    std::array<float, 3> gain { 1, 0, 0 };
    std::array<std::atomic<float>, 3> matchGain { 1.0f, 1.0f, 1.0f }, matchDb { 0.0f, 0.0f, 0.0f };
    std::atomic<int> holding { live };
    std::atomic<bool> liveMeterArmed { false };
    juce::CriticalSection lock;
    juce::AudioFormatManager formats;
    double rate = 44100; int block = 512;
    bool prepared = false, running = false;

    juce::AudioBuffer<float> meterBuf;
    std::unique_ptr<juce::dsp::Oversampling<float>> oversampler;
    double corrA = 0.001, sLR = 0, sLL = 0, sRR = 0;   // double: the slow averages drift in float
    float peakDecay = -100.0f;
    void meter (const juce::AudioBuffer<float>& buf, int n, int chans)
    {
        if (oversampler == nullptr || n > meterBuf.getNumSamples()) return;
        const auto* l = buf.getReadPointer (0);
        const auto* r = chans > 1 ? buf.getReadPointer (1) : l;
        int sp = scopePos.load();
        for (int i = 0; i < n; ++i)
        {
            sLR += corrA * ((double) l[i] * r[i] - sLR); sLL += corrA * ((double) l[i] * l[i] - sLL); sRR += corrA * ((double) r[i] * r[i] - sRR);
            scope[(size_t) sp] = 0.5f * (l[i] + r[i]);
            sp = (sp + 1) % scopeSize;
        }
        scopePos = sp;
        correlation = (sLL > 1e-9 && sRR > 1e-9) ? (float) juce::jlimit (-1.0, 1.0, sLR / std::sqrt (sLL * sRR)) : 1.0f;
        // true peak: 4x oversampled
        meterBuf.copyFrom (0, 0, l, n); meterBuf.copyFrom (1, 0, r, n);
        juce::dsp::AudioBlock<float> blk (meterBuf.getArrayOfWritePointers(), 2, (size_t) n);
        auto up = oversampler->processSamplesUp (blk);
        float pk = 0;
        for (size_t c = 0; c < up.getNumChannels(); ++c)
            for (size_t i = 0; i < up.getNumSamples(); ++i) pk = juce::jmax (pk, std::abs (up.getSample ((int) c, (int) i)));
        const float db = juce::Decibels::gainToDecibels (pk, -100.0f);
        peakDecay = juce::jmax (db, peakDecay - 20.0f * (float) n / (float) rate);   // falls back 20 dB a second
        truePeakDb = peakDecay;
        if (db > peakHoldDb.load()) peakHoldDb = db;
        // each side's level for the meter in the header (falls back 20 dB a second)
        for (int c = 0; c < 2; ++c)
        {
            const auto* d = c == 0 ? l : r;
            float m = 0; for (int i = 0; i < n; ++i) m = juce::jmax (m, std::abs (d[i]));
            auto& lv = c == 0 ? levelL : levelR;
            lv = juce::jmax (juce::Decibels::gainToDecibels (m, -100.0f), lv.load() - 20.0f * (float) n / (float) rate);
        }
    }
    double otherPosition (Which w) const
    {
        for (int i = 1; i < 3; ++i) if (i != (int) w && feeds[(size_t) i].tp) return feeds[(size_t) i].tp->getCurrentPosition();
        return lastStart;
    }
    double lastStart = 0;

    /** 10 ms crossfade from what was heard to `w`. With no buffer (busy), only the live mix passes. */
    void glideTo (Which w, int n, juce::AudioBuffer<float>* buf)
    {
        if (buf == nullptr) { gain = { 1, 0, 0 }; return; }
        const float step = 1.0f / (float) juce::jmax (1.0, rate * 0.01);
        const int chans = juce::jmin (2, buf->getNumChannels());
        const float mb = matchGain[1], mr = matchGain[2];
        if (w == live && gain[0] >= 1.0f && gain[1] <= 0.0f && gain[2] <= 0.0f) return;   // the usual case: untouched
        for (int s = 0; s < n; ++s)
        {
            for (int i = 0; i < 3; ++i)
            {
                const float to = i == (int) w ? 1.0f : 0.0f;
                auto& g = gain[(size_t) i];
                g = g < to ? juce::jmin (to, g + step) : juce::jmax (to, g - step);
            }
            for (int ch = 0; ch < chans; ++ch)
            {
                float v = buf->getSample (ch, s) * gain[0];
                if (gain[1] > 0) v += tmp[0].getSample (ch, s) * gain[1] * mb;
                if (gain[2] > 0) v += tmp[1].getSample (ch, s) * gain[2] * mr;
                buf->setSample (ch, s, v);
            }
        }
    }
};

//==============================================================================
/** The DAW's side of it: keeps BEFORE made (in the background, only when the clips change), the reference
    loaded and measured, the feeds following the playhead, and the loudness matched. */
class ReferencePlayer : private juce::Timer
{
public:
    using Which = CompareOutput::Which;
    static constexpr Which live = CompareOutput::live, before = CompareOutput::before, reference = CompareOutput::reference;

    /** With `installOnOutput` false (tests) the processor isn't put on the audio device; drive it with `output()`. */
    explicit ReferencePlayer (te::Engine& e, bool installOnOutput = true) : engine (e), installed (installOnOutput)
    {
        owned = std::make_unique<CompareOutput>();
        out = owned.get();
        if (installed)
        {   // the device owns only a small forwarder, so replacing it never deletes our processor
            auto fw = std::make_unique<Forwarder> (*out);
            forwarder = fw.get();
            engine.getDeviceManager().setGlobalOutputAudioProcessor (std::move (fw));
        }
        startTimerHz (10);
    }
    ~ReferencePlayer() override
    {
        stopTimer();
        pool.removeAllJobs (true, 10000);
        if (installed && engine.getDeviceManager().getGlobalOutputAudioProcessor() == forwarder)
            engine.getDeviceManager().setGlobalOutputAudioProcessor (nullptr);
    }
    CompareOutput& output() { return *out; }

    /** Message thread, cheap: call whenever the session may have changed. BEFORE is remade only if its clips did. */
    void sessionChanged (Session& s)
    {
        auto snap = snapshotBefore (s);
        const auto sig = snap.signature();
        if (sig == wantedSig) return;
        wantedSig = sig;
        if (snap.clips.empty()) { out->setFile (before, {}); readySig = sig; return; }
        const int n = ++jobCounter;
        auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("crucible_before_" + juce::String (juce::Time::currentTimeMillis()) + "_" + juce::String (n) + ".wav");
        pool.addJob ([this, snap, file, sig, n]
        {
            const bool ok = renderBefore (snap, file);
            const juce::ScopedLock sl (doneLock);
            if (n == jobCounter) done = { ok ? file : juce::File(), sig, true };
            else file.deleteFile();
        });
    }
    /** Message thread: the reference you'd hear (measured in the background). */
    void setReference (const juce::File& f)
    {
        if (f == refFile) return;
        refFile = f;
        out->setFile (reference, f);
        refLoudness = std::numeric_limits<double>::quiet_NaN();
        if (f.existsAsFile())
            pool.addJob ([this, f] { const double l = loudnessOf (f); const juce::ScopedLock sl (doneLock); if (f == refFile) refMeasured = l; });
    }
    /** True once BEFORE is made for the current clips. */
    bool beforeReady() const { return readySig == wantedSig && out->has (before); }
    bool makingBefore() const { return readySig != wantedSig; }
    bool hasReference() const { return out->has (reference); }

    /** Message thread: keep the feeds with the playhead (call often). */
    void follow (bool playing, double seconds)
    {
        if (playing && ! out->isRunning()) { out->start (seconds); out->restartMixLoudness(); }
        else if (! playing && out->isRunning()) out->stop();
        else if (playing && std::abs (out->position() - seconds) > 0.08) out->seek (seconds);   // a jump or loop
    }

    void hold (Which w) { out->hold (w); }
    Which hearing() const { return out->held(); }
    double getMatchDb (Which w) const { return out->getMatchDb (w); }

    /** For tests: wait for the background work, then pick it up. */
    void finishPending() { while (pool.getNumJobs() > 0) juce::Thread::sleep (5); poll(); }

private:
    /** What the audio device holds: passes everything to our CompareOutput. */
    struct Forwarder : public CompareOutput
    {
        explicit Forwarder (CompareOutput& t) : target (t) {}
        void prepareToPlay (double sr, int bs) override { target.prepareToPlay (sr, bs); }
        void releaseResources() override { target.releaseResources(); }
        void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer& m) override { target.processBlock (b, m); }
        CompareOutput& target;
    };
    te::Engine& engine;
    bool installed;
    Forwarder* forwarder = nullptr;
    std::unique_ptr<CompareOutput> owned;
    CompareOutput* out = nullptr;
    juce::ThreadPool pool { 1 };
    juce::CriticalSection doneLock;
    struct Done { juce::File file; juce::String sig; bool fresh = false; } done;
    std::atomic<int> jobCounter { 0 };
    juce::String wantedSig, readySig;
    juce::File refFile, beforeFile;
    double refLoudness = std::numeric_limits<double>::quiet_NaN(), refMeasured = std::numeric_limits<double>::quiet_NaN();
    float beforeMatch = 0;

    void timerCallback() override { poll(); }
    void poll()
    {
        Done d;
        {
            const juce::ScopedLock sl (doneLock);
            std::swap (d, done);
            if (! std::isnan (refMeasured)) { refLoudness = refMeasured; refMeasured = std::numeric_limits<double>::quiet_NaN(); }
        }
        if (d.fresh)
        {
            out->setFile (before, d.file);
            if (beforeFile != juce::File()) beforeFile.deleteFile();
            beforeFile = d.file;
            readySig = d.sig;
        }
        // BEFORE against the mix over the last few seconds; the reference against the mix so far
        const float lr = out->liveMeter.recentDb, br = out->beforeMeter.recentDb, lo = out->liveMeter.overallDb;
        if (lr > -70 && br > -70)
        {
            const float target = juce::jlimit (-30.0f, 30.0f, lr - br);
            beforeMatch += (target - beforeMatch) * (out->held() == before ? 0.05f : 0.3f);   // barely moves while you listen
            out->setMatchDb (before, beforeMatch);
        }
        if (! std::isnan (refLoudness) && lo > -70)
            out->setMatchDb (reference, juce::jlimit (-30.0f, 30.0f, (float) (lo - refLoudness)));
    }
};
} // namespace cdd

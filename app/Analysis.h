#pragma once
// Measurements Crucible mixes by: the same ones Overlord uses (cd_mix_system/overlord/analysis.py), so the
// numbers agree. Loudness (BS.1770, gated), true peak (4x), peak-to-loudness, tone in seven bands, stereo width.
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

namespace cdd
{
struct Measure
{
    static constexpr int numBands = 7;
    static inline const char* bandNames[numBands] { "sub", "bass", "low_mids", "mids", "upper_mids", "presence", "air" };
    static inline const char* bandWords[numBands] { "sub", "bass", "low mids", "mids", "upper mids", "presence", "air" };
    static inline const char* bandHints[numBands] {
        "kick and bass fundamentals, rumble", "bass guitar, kick body, low guitar chug",
        "mud and boxiness: guitars, bass, room, toms", "body and honk: vocals, guitars, snare",
        "bite and edge: vocals, guitars, snare crack", "clarity and attack, sibilance", "air and sparkle: cymbals, breath" };
    static constexpr double bandLo[numBands] { 20, 60, 200, 500, 2000, 4000, 8000 };
    static constexpr double bandHi[numBands] { 60, 200, 500, 2000, 4000, 8000, 20000 };

    bool ok = false;
    double lufs = -100;           // integrated, gated
    double truePeakDb = -100;
    double plr = 0;               // true peak minus integrated loudness
    double lra = 0;               // loudness range (LU): how much the 3-second loudness moves
    double share[numBands] {};    // each band's share of the whole (dB)
    double level[numBands] {};    // each band's power (dB, comparable between measurements)
    // third octaves, 31.5 Hz to 12.5 kHz (centres 1 kHz x 2^(i/3)): a narrow hump inside a band shows here even when
    // the band's average is in line (Error 404: 500-800 Hz 3 dB over with the whole mids band only 1.5 over)
    static constexpr int numThirds = 27, firstThird = -15;
    static double thirdHz (int i) { return 1000.0 * std::pow (2.0, (firstThird + i) / 3.0); }
    double thirdShare[numThirds] {};   // dB, each third's share of the whole
    double thirdLevel[numThirds] {};   // dB, comparable between measurements
    double sideToMidDb = -100;
    double topLufs = -100;      // its loudest 400 ms
    double activeLufs = -100;   // how loud it is while it plays: the middle of its 400 ms blocks within 20 dB of its loudest
                                // (a tom or crash that hits now and then measures as its hits, not its silence or bleed)
    double seconds = 0;
};

namespace analysis
{
/** The K-weighted power of each sample, summed over the channels (BS.1770). */
/** Long measurements call this now and then: while MIX runs on the message thread, the window (its working overlay and
    STOP) gets a moment, and a STOP ends the step. Nothing is hooked in the tests. */
inline std::function<void()>& breatheHook() { static std::function<void()> h; return h; }
inline void breathe() { if (auto& h = breatheHook()) h(); }

inline std::vector<double> kWeightedPower (const juce::AudioBuffer<float>& b, double sr)
{
    const int chans = juce::jmin (2, b.getNumChannels()), n = b.getNumSamples();
    if (chans == 0) return {};
    // the K-weighting filters of BS.1770, worked out for this sample rate (as libebur128 does)
    double sb[3], sa[3], hb[3] { 1.0, -2.0, 1.0 }, ha[3];
    {
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan (juce::MathConstants<double>::pi * f0 / sr), Vh = std::pow (10.0, G / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        sb[0] = (Vh + Vb * K / Q + K * K) / a0; sb[1] = 2.0 * (K * K - Vh) / a0; sb[2] = (Vh - Vb * K / Q + K * K) / a0;
        sa[0] = 1.0; sa[1] = 2.0 * (K * K - 1.0) / a0; sa[2] = (1.0 - K / Q + K * K) / a0;
    }
    {
        const double f0 = 38.13547087602444, Q = 0.5003270373238773;
        const double K = std::tan (juce::MathConstants<double>::pi * f0 / sr), d = 1.0 + K / Q + K * K;
        ha[0] = 1.0; ha[1] = 2.0 * (K * K - 1.0) / d; ha[2] = (1.0 - K / Q + K * K) / d;
    }
    std::vector<double> ms ((size_t) n, 0.0);
    for (int c = 0; c < chans; ++c)
    {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0, z1 = 0, z2 = 0;
        auto* d = b.getReadPointer (c);
        for (int i = 0; i < n; ++i)
        {
            if ((i & 0x1ffff) == 0) breathe();
            const double x = d[i];
            const double y = sb[0] * x + sb[1] * x1 + sb[2] * x2 - sa[1] * y1 - sa[2] * y2;
            x2 = x1; x1 = x; 
            const double z = hb[0] * y + hb[1] * y1 + hb[2] * y2 - ha[1] * z1 - ha[2] * z2;
            y2 = y1; y1 = y; z2 = z1; z1 = z;
            ms[(size_t) i] += z * z;
        }
    }
    if (chans == 1) for (auto& v : ms) v *= 2.0;   // a mono file is heard on both sides
    return ms;
}
inline double lkfs (double z) { return -0.691 + 10.0 * std::log10 (z + 1e-20); }

/** Mean power in windows of `win` seconds every `hop` seconds. */
inline std::vector<double> windows (const std::vector<double>& ms, double sr, double win, double hop)
{
    std::vector<double> out;
    const int n = (int) ms.size(), w = (int) (win * sr), h = juce::jmax (1, (int) (hop * sr));
    if (n < w || w <= 0) return out;
    double run = 0; for (int i = 0; i < w; ++i) run += ms[(size_t) i];
    for (int s = 0; s + w <= n; s += h)
    {
        if (s > 0) { for (int i = s - h; i < s; ++i) run -= ms[(size_t) i]; for (int i = s + w - h; i < s + w; ++i) run += ms[(size_t) i]; }
        out.push_back (run / w);
    }
    return out;
}

/** BS.1770 integrated loudness, gated (-70 LUFS, then -10 LU). */
inline double integratedFromPower (const std::vector<double>& ms, double sr)
{
    if (ms.size() < (size_t) (0.4 * sr)) return -100.0;
    auto blocks = windows (ms, sr, 0.4, 0.1);
    auto lk = lkfs;
    double sum = 0; int cnt = 0;
    for (auto z : blocks) if (lk (z) > -70.0) { sum += z; ++cnt; }
    if (cnt == 0) return -100.0;
    const double rel = lk (sum / cnt) - 10.0;
    sum = 0; cnt = 0;
    for (auto z : blocks) if (lk (z) > rel) { sum += z; ++cnt; }
    return cnt > 0 ? lk (sum / cnt) : -100.0;
}

/** Loudness range (EBU Tech 3342): how much the 3-second loudness moves, 10th to 95th percentile, gated. */
inline double loudnessRange (const std::vector<double>& ms, double sr)
{
    auto st = windows (ms, sr, 3.0, 0.5);
    std::vector<double> l;
    double sum = 0; int cnt = 0;
    for (auto z : st) if (lkfs (z) > -70.0) { sum += z; ++cnt; }
    if (cnt < 3) return 0.0;
    const double rel = lkfs (sum / cnt) - 20.0;
    for (auto z : st) if (lkfs (z) > rel) l.push_back (lkfs (z));
    if (l.size() < 3) return 0.0;
    std::sort (l.begin(), l.end());
    auto at = [&] (double q) { return l[(size_t) juce::jlimit (0.0, (double) l.size() - 1, std::round (q * (l.size() - 1)))]; };
    return at (0.95) - at (0.10);
}

inline double integratedLufs (const juce::AudioBuffer<float>& b, double sr)
{
    return integratedFromPower (kWeightedPower (b, sr), sr);
}

inline double truePeakDb (const juce::AudioBuffer<float>& b)
{
    const int chans = juce::jmin (2, b.getNumChannels()), n = b.getNumSamples(), block = 8192;
    if (n == 0 || chans == 0) return -100.0;
    juce::dsp::Oversampling<float> os ((size_t) chans, 2, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, false);
    os.initProcessing ((size_t) block);
    juce::AudioBuffer<float> tmp (chans, block);
    float peak = 0;
    for (int pos = 0; pos < n + block; pos += block)
    {
        if ((pos / block) % 16 == 0) breathe();
        tmp.clear();
        const int len = juce::jlimit (0, block, n - pos);
        for (int c = 0; c < chans; ++c) if (len > 0) tmp.copyFrom (c, 0, b, c, pos, len);
        juce::dsp::AudioBlock<float> blk (tmp);
        auto up = os.processSamplesUp (blk);
        for (size_t c = 0; c < up.getNumChannels(); ++c)
            for (size_t i = 0; i < up.getNumSamples(); ++i) peak = juce::jmax (peak, std::abs (up.getSample ((int) c, (int) i)));
    }
    return juce::Decibels::gainToDecibels ((double) peak, -100.0);
}

/** Welch power spectrum (8192-point Hann, 50 % overlap) of `x`. Returns power per bin (0 .. N/2). */
inline std::vector<double> psd (const std::vector<float>& x)
{
    constexpr int order = 13, N = 1 << order;
    juce::dsp::FFT fft (order);
    juce::dsp::WindowingFunction<float> win ((size_t) N, juce::dsp::WindowingFunction<float>::hann, false);
    std::vector<double> p ((size_t) N / 2 + 1, 0.0);
    std::vector<float> work ((size_t) N * 2);
    int frames = 0;
    for (size_t s = 0; s + (size_t) N <= x.size(); s += N / 2)
    {
        std::fill (work.begin(), work.end(), 0.0f);
        std::copy (x.begin() + (long) s, x.begin() + (long) s + N, work.begin());
        win.multiplyWithWindowingTable (work.data(), (size_t) N);
        fft.performFrequencyOnlyForwardTransform (work.data());
        for (int k = 0; k <= N / 2; ++k) p[(size_t) k] += (double) work[(size_t) k] * work[(size_t) k];
        ++frames;
    }
    if (frames > 0) for (auto& v : p) v /= frames;
    return p;
}
inline double bandPower (const std::vector<double>& p, double sr, double lo, double hi)
{
    const double binHz = sr / ((double) (p.size() - 1) * 2.0);
    double sum = 0;
    for (size_t k = 0; k < p.size(); ++k) { const double f = (double) k * binHz; if (f >= lo && f < hi) sum += p[k]; }
    return sum;
}

inline Measure measure (const juce::AudioBuffer<float>& b, double sr)
{
    Measure m;
    const int chans = juce::jmin (2, b.getNumChannels()), n = b.getNumSamples();
    if (n < (int) sr || chans == 0) return m;
    m.seconds = n / sr;
    {
        const auto ms = kWeightedPower (b, sr);
        m.lufs = integratedFromPower (ms, sr);
        m.lra = loudnessRange (ms, sr);
        auto blocks = windows (ms, sr, 0.4, 0.1);
        std::vector<double> l;
        double top = -200;
        for (auto z : blocks) top = juce::jmax (top, lkfs (z));
        m.topLufs = top > -150 ? top : -100;
        for (auto z : blocks) if (lkfs (z) > -70.0 && lkfs (z) > top - 20.0) l.push_back (lkfs (z));
        if (! l.empty()) { std::nth_element (l.begin(), l.begin() + (long) (l.size() / 2), l.end()); m.activeLufs = l[l.size() / 2]; }
    }
    m.truePeakDb = truePeakDb (b);
    m.plr = m.lufs > -99 ? m.truePeakDb - m.lufs : 0;
    std::vector<float> mono ((size_t) n), side ((size_t) n, 0.0f);
    for (int i = 0; i < n; ++i)
    {
        if ((i & 0x1ffff) == 0) breathe();
        const float l = b.getSample (0, i), r = chans > 1 ? b.getSample (1, i) : l;
        mono[(size_t) i] = 0.5f * (l + r); side[(size_t) i] = 0.5f * (l - r);
    }
    auto p = psd (mono);
    // the tone is everything that's heard: the centre and the sides together (left's power plus right's), so a part
    // panned to one side, or a wide double, counts for what it is and not only for what reaches the centre
    auto all = p;
    if (chans > 1)
    {
        auto ps = psd (side);
        double sm = 0, ss = 0; for (size_t k = 0; k < p.size(); ++k) { sm += p[k]; ss += ps[k]; all[k] += ps[k]; }
        m.sideToMidDb = 10.0 * std::log10 (ss / juce::jmax (1e-20, sm) + 1e-20);
    }
    const double total = juce::jmax (1e-20, bandPower (all, sr, 20, 20000));
    for (int k = 0; k < Measure::numBands; ++k)
    {
        const double bp = bandPower (all, sr, Measure::bandLo[k], juce::jmin (Measure::bandHi[k], sr / 2));
        m.share[k] = 10.0 * std::log10 (bp / total + 1e-20);
        m.level[k] = 10.0 * std::log10 (bp + 1e-20);
    }
    for (int i = 0; i < Measure::numThirds; ++i)
    {
        const double fc = Measure::thirdHz (i), lo = fc * std::pow (2.0, -1.0 / 6.0), hi = juce::jmin (fc * std::pow (2.0, 1.0 / 6.0), sr / 2);
        const double bp = hi > lo ? bandPower (all, sr, lo, hi) : 0.0;
        m.thirdShare[i] = 10.0 * std::log10 (bp / total + 1e-20);
        m.thirdLevel[i] = 10.0 * std::log10 (bp + 1e-20);
    }
    m.ok = true;
    return m;
}

/** Reads a file (or part of it: from `start` for `length` seconds; length 0 = to the end) and measures it. */
inline Measure measureFile (const juce::File& f, double start = 0, double length = 0)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
    if (rd == nullptr) return {};
    const auto from = (juce::int64) (start * rd->sampleRate);
    auto len = length > 0 ? (juce::int64) (length * rd->sampleRate) : rd->lengthInSamples - from;
    len = juce::jmin (len, rd->lengthInSamples - from);
    if (len <= 0) return {};
    juce::AudioBuffer<float> b ((int) juce::jmin (2u, rd->numChannels), (int) len);
    rd->read (&b, 0, (int) len, from, true, true);
    return measure (b, rd->sampleRate);
}

/** A whole song for the mastering page: its measurements, and its short-term loudness (3 s) every half second. */
struct SongLoudness
{
    Measure m;
    std::vector<float> shortTerm;   // LUFS, every 0.5 s
    double seconds = 0;
    bool ok = false;
};
inline SongLoudness songLoudness (const juce::File& f)
{
    SongLoudness out;
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
    if (rd == nullptr || rd->lengthInSamples <= 0) return out;
    juce::AudioBuffer<float> b ((int) juce::jmin (2u, rd->numChannels), (int) rd->lengthInSamples);
    rd->read (&b, 0, (int) rd->lengthInSamples, 0, true, true);
    out.m = measure (b, rd->sampleRate);
    out.seconds = rd->lengthInSamples / rd->sampleRate;
    for (auto z : windows (kWeightedPower (b, rd->sampleRate), rd->sampleRate, 3.0, 0.5)) out.shortTerm.push_back ((float) lkfs (z));
    out.ok = out.m.ok;
    return out;
}

/** The loudest `seconds` of a file (by 1 s loudness): where to look closely. Returns its start. */
inline double loudestWindow (const juce::File& f, double seconds)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
    if (rd == nullptr) return 0;
    const double total = rd->lengthInSamples / rd->sampleRate;
    if (total <= seconds) return 0;
    const int secs = (int) total;
    std::vector<double> e ((size_t) secs, 0.0);
    juce::AudioBuffer<float> b ((int) juce::jmin (2u, rd->numChannels), (int) rd->sampleRate);
    for (int s = 0; s < secs; ++s)
    {
        rd->read (&b, 0, b.getNumSamples(), (juce::int64) (s * rd->sampleRate), true, true);
        for (int c = 0; c < b.getNumChannels(); ++c) e[(size_t) s] += (double) b.getRMSLevel (c, 0, b.getNumSamples());
    }
    const int w = (int) seconds;
    double best = -1, run = 0; int at = 0;
    for (int s = 0; s < secs; ++s)
    {
        run += e[(size_t) s] * e[(size_t) s];
        if (s >= w) run -= e[(size_t) (s - w)] * e[(size_t) (s - w)];
        if (s >= w - 1 && run > best) { best = run; at = s - w + 1; }
    }
    return at;
}
} // namespace analysis
} // namespace cdd

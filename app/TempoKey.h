#pragma once
// The song's tempo and key, read from the stems.
// Tempo: an onset curve (spectral flux) from the drums (or every stem when there are none), its autocorrelation,
// and a fine search for the beat length that lines up best over eight beats. Key: a pitch-class profile from the
// pitched stems, matched against the Krumhansl-Kessler major and minor profiles.
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <functional>
#include <vector>
#include <cmath>

namespace cdd::tempokey
{
struct Stem { juce::File file; double offset = 0; bool drums = false; bool pitched = true; };
struct Result { double bpm = 0; double bpmConfidence = 0; int tonic = -1; bool minor = false; double keyConfidence = 0; };

inline const juce::StringArray& noteNames()
{
    static const juce::StringArray n { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    return n;
}
inline juce::String keyName (int tonic, bool minor)
{
    if (tonic < 0) return {};
    return noteNames()[tonic % 12] + (minor ? "m" : "");
}
/** "Em", "F#", "Bbm" -> tonic and mode; false if it isn't a key. */
inline bool parseKey (juce::String s, int& tonic, bool& minor)
{
    s = s.trim().replace ("min", "m").replace (" minor", "m").replace (" major", "").replace ("maj", "");
    minor = s.endsWithIgnoreCase ("m");
    if (minor) s = s.dropLastCharacters (1);
    static const char* alt[] { "C", "Db", "D", "D#", "E", "F", "Gb", "G", "G#", "A", "A#", "B" };
    for (int i = 0; i < 12; ++i)
        if (s.equalsIgnoreCase (noteNames()[i]) || s.equalsIgnoreCase (alt[i])) { tonic = i; return true; }
    return false;
}

/** Up to `maxSeconds` of a file, mixed to mono. */
inline std::vector<float> readMono (const juce::File& f, double maxSeconds, double& sr)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
    if (rd == nullptr || rd->sampleRate <= 0) return {};
    sr = rd->sampleRate;
    const auto n = (int) juce::jmin ((juce::int64) (maxSeconds * sr), rd->lengthInSamples);
    if (n <= 0) return {};
    juce::AudioBuffer<float> b ((int) juce::jmax (1u, rd->numChannels), n);
    rd->read (&b, 0, n, 0, true, true);
    std::vector<float> m ((size_t) n, 0.0f);
    for (int c = 0; c < b.getNumChannels(); ++c)
    {
        auto* d = b.getReadPointer (c);
        for (int i = 0; i < n; ++i) m[(size_t) i] += d[i] / (float) b.getNumChannels();
    }
    return m;
}

constexpr double envRate = 200.0;   // onset curve frames per second

/** Spectral flux (log magnitude, positive differences), resampled to envRate frames a second from the stem's start. */
inline std::vector<float> onsetCurve (const std::vector<float>& x, double sr)
{
    constexpr int order = 10, n = 1 << order;
    juce::dsp::FFT fft (order);
    juce::dsp::WindowingFunction<float> win ((size_t) n, juce::dsp::WindowingFunction<float>::hann);
    const double hop = sr / envRate;
    const int frames = (int) ((double) x.size() / hop);
    std::vector<float> out ((size_t) juce::jmax (0, frames), 0.0f), prev (n / 2, 0.0f), work ((size_t) n * 2);
    for (int f = 0; f < frames; ++f)
    {
        const auto at = (size_t) (f * hop);
        std::fill (work.begin(), work.end(), 0.0f);
        for (int i = 0; i < n && at + (size_t) i < x.size(); ++i) work[(size_t) i] = x[at + (size_t) i];
        win.multiplyWithWindowingTable (work.data(), (size_t) n);
        fft.performFrequencyOnlyForwardTransform (work.data());
        float flux = 0;
        for (int k = 1; k < n / 2; ++k)
        {
            const float v = std::log1p (100.0f * work[(size_t) k]);
            flux += juce::jmax (0.0f, v - prev[(size_t) k]);
            prev[(size_t) k] = v;
        }
        out[(size_t) f] = flux;
    }
    return out;
}

/** Beats a minute from an onset curve (envRate frames a second), and how sure (0..1). */
inline double tempoFromCurve (std::vector<float> env, double& confidence)
{
    confidence = 0;
    if (env.size() < (size_t) (envRate * 8)) return 0;
    // take away the slow movement, keep the onsets
    const int w = (int) (envRate * 0.5);
    std::vector<float> hp (env.size());
    double run = 0;
    for (size_t i = 0; i < env.size(); ++i)
    {
        run += env[i];
        if (i >= (size_t) w) run -= env[i - (size_t) w];
        hp[i] = juce::jmax (0.0f, env[i] - (float) (run / juce::jmin ((double) w, (double) i + 1)));
    }
    const int maxLag = (int) (envRate * 60.0 / 40.0) * 8 + 4;   // eight beats at 40 BPM
    std::vector<double> ac ((size_t) maxLag + 1, 0.0);
    const size_t len = hp.size();
    for (int lag = 0; lag <= maxLag && (size_t) lag < len; ++lag)
    {
        double s = 0;
        for (size_t i = (size_t) lag; i < len; ++i) s += (double) hp[i] * hp[i - (size_t) lag];
        ac[(size_t) lag] = s / (double) (len - (size_t) lag);
    }
    if (ac[0] <= 0) return 0;
    auto at = [&] (double l)
    {
        const int i = (int) l; const double f = l - i;
        if (i + 1 >= (int) ac.size()) return 0.0;
        return ac[(size_t) i] * (1.0 - f) + ac[(size_t) i + 1] * f;
    };
    // a beat length that lines up over eight beats, leaning toward rock's usual 80..180 BPM
    auto score = [&] (double lag)
    {
        double s = 0;
        for (int k = 1; k <= 8; ++k) s += at (lag * k) / (double) k;
        return s;
    };
    double best = 0, bestScore = -1;
    for (double bpm = 60.0; bpm <= 200.0; bpm += 0.25)
    {
        const double lag = envRate * 60.0 / bpm;
        const double lean = std::exp (-0.5 * std::pow (std::log2 (bpm / 120.0) / 0.9, 2.0));
        const double sc = score (lag) * lean;
        if (sc > bestScore) { bestScore = sc; best = bpm; }
    }
    // finer: fold the whole onset curve at each beat length near the best; the right one stacks the hits
    // in a few phases (a sharp histogram), a slightly wrong one smears them over the song's length
    auto folded = [&] (double bpm)
    {
        constexpr int bins = 64;
        std::array<double, bins> h {};
        const double period = envRate * 60.0 / bpm;
        for (size_t i = 0; i < hp.size(); ++i)
        {
            const double ph = std::fmod ((double) i, period) / period * bins;
            h[(size_t) juce::jlimit (0, bins - 1, (int) ph)] += hp[i];
        }
        double sum = 0, sq = 0;
        for (auto v : h) { sum += v; sq += v * v; }
        return sum > 0 ? sq / (sum * sum) : 0.0;
    };
    double fine = best, fineScore = -1;
    for (double bpm = best - 0.6; bpm <= best + 0.6; bpm += 0.01)
    {
        const double sc = folded (bpm);
        if (sc > fineScore) { fineScore = sc; fine = bpm; }
    }
    // how far the best beat stands above the curve's floor
    double mean = 0; int cnt = 0;
    for (int lag = (int) (envRate * 0.25); lag < (int) (envRate * 1.5); ++lag) { mean += ac[(size_t) lag]; ++cnt; }
    mean /= juce::jmax (1, cnt);
    confidence = juce::jlimit (0.0, 1.0, (at (envRate * 60.0 / fine) / juce::jmax (1e-12, mean) - 1.0) / 2.0);
    if (std::abs (fine - std::round (fine)) < 0.12) fine = std::round (fine);   // most songs are played to a whole-number click
    return std::round (fine * 100.0) / 100.0;
}

/** The pitch-class profile of a stem (energy in each of the 12 notes, 55 Hz .. 2 kHz). */
inline std::array<double, 12> chroma (const std::vector<float>& x, double sr)
{
    std::array<double, 12> c {};
    constexpr int order = 15, n = 1 << order;   // 1.3 Hz apart at 44.1 kHz: the low notes are a few hertz apart
    juce::dsp::FFT fft (order);
    juce::dsp::WindowingFunction<float> win ((size_t) n, juce::dsp::WindowingFunction<float>::hann);
    std::vector<float> work ((size_t) n * 2);
    const double binHz = sr / n;
    std::vector<int> pc ((size_t) n / 2, -1);
    for (int k = 1; k < n / 2; ++k)
    {
        const double hz = k * binHz;
        if (hz < 55.0 || hz > 2000.0) continue;
        const double midi = 69.0 + 12.0 * std::log2 (hz / 440.0);
        const double near = std::round (midi);
        if (std::abs (midi - near) > 0.35) continue;   // between notes
        pc[(size_t) k] = ((int) near % 12 + 12) % 12;
    }
    for (size_t at = 0; at + (size_t) n <= x.size(); at += (size_t) n / 2)
    {
        std::fill (work.begin(), work.end(), 0.0f);
        std::copy (x.begin() + (long) at, x.begin() + (long) at + n, work.begin());
        win.multiplyWithWindowingTable (work.data(), (size_t) n);
        fft.performFrequencyOnlyForwardTransform (work.data());
        std::array<double, 12> fr {};
        double tot = 0;
        for (int k = 1; k < n / 2; ++k)
            if (pc[(size_t) k] >= 0)
            {   // the low notes (the bass, the roots) count double: they say most about where home is
                const double e = (double) work[(size_t) k] * work[(size_t) k] * (k * binHz < 250.0 ? 2.0 : 1.0);
                fr[(size_t) pc[(size_t) k]] += e; tot += e;
            }
        if (tot <= 1e-9) continue;
        for (int i = 0; i < 12; ++i) c[(size_t) i] += std::sqrt (fr[(size_t) i] / tot);   // each frame counts the same, whatever its level
    }
    return c;
}

/** The best-matching key for a pitch-class profile. */
inline void keyFromChroma (const std::array<double, 12>& c, int& tonic, bool& minor, double& confidence)
{
    static const double major[] { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    static const double minorP[] { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };
    auto corr = [&] (const double* p, int t)
    {
        double mx = 0, my = 0;
        for (int i = 0; i < 12; ++i) { mx += c[(size_t) ((i + t) % 12)]; my += p[i]; }
        mx /= 12; my /= 12;
        double sxy = 0, sxx = 0, syy = 0;
        for (int i = 0; i < 12; ++i)
        {
            const double a = c[(size_t) ((i + t) % 12)] - mx, b = p[i] - my;
            sxy += a * b; sxx += a * a; syy += b * b;
        }
        return sxx > 0 && syy > 0 ? sxy / std::sqrt (sxx * syy) : 0.0;
    };
    double best = -2, second = -2;
    tonic = -1;
    for (int t = 0; t < 12; ++t)
        for (int m = 0; m < 2; ++m)
        {
            const double r = corr (m ? minorP : major, t);
            if (r > best) { second = best; best = r; tonic = t; minor = m == 1; }
            else if (r > second) second = r;
        }
    confidence = juce::jlimit (0.0, 1.0, best - second + juce::jmax (0.0, best) * 0.5);
}

/** Tempo and key from the session's stems (on a background thread: this takes a few seconds). */
inline Result analyse (const std::vector<Stem>& stems, std::function<bool()> shouldStop = {})
{
    Result r;
    constexpr double seconds = 150.0;
    bool anyDrums = false;
    for (auto& s : stems) anyDrums = anyDrums || s.drums;
    std::vector<float> env;
    std::array<double, 12> ch {};
    for (auto& s : stems)
    {
        if (shouldStop && shouldStop()) return r;
        const bool forTempo = anyDrums ? s.drums : true;
        if (! forTempo && ! s.pitched) continue;
        double sr = 0;
        auto x = readMono (s.file, seconds, sr);
        if (x.empty()) continue;
        if (forTempo)
        {
            auto e = onsetCurve (x, sr);
            const auto start = (size_t) juce::jmax (0.0, s.offset * envRate);
            if (env.size() < start + e.size()) env.resize (start + e.size(), 0.0f);
            float peak = 0; for (auto v : e) peak = juce::jmax (peak, v);
            if (peak > 0) for (size_t i = 0; i < e.size(); ++i) env[start + i] += e[i] / peak;   // each stem counts the same
        }
        if (s.pitched)
        {
            const auto c = chroma (x, sr);
            double tot = 0; for (auto v : c) tot += v;
            if (tot > 0) for (int i = 0; i < 12; ++i) ch[(size_t) i] += c[(size_t) i] / tot;
        }
    }
    r.bpm = tempoFromCurve (env, r.bpmConfidence);
    double tot = 0; for (auto v : ch) tot += v;
    if (tot > 0) keyFromChroma (ch, r.tonic, r.minor, r.keyConfidence);
    return r;
}
} // namespace cdd::tempokey

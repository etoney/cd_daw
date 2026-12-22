#pragma once
// The Castle Danger Compressor: one compressor, five characters.
//   Digital  clean and exact (the old compressor's sound when its knee is 0: peak follower, each side on its own)
//   Opto     an optical compressor (LA-2A style): slow and smooth, wide soft knee, lets go fast then slowly,
//            and the longer it has worked the slower it lets go
//   FET      a transistor compressor (1176 style): fast peak catching, bite; at 20:1 it's "all buttons" (crushes,
//            over-compresses the hits and grits up)
//   VCA      a console bus compressor (SSL style): tight, RMS, a firm knee
//   Vari-Mu  a tube compressor (Fairchild style): the harder it's hit the more it squeezes; thick and warm
// All but Digital link the two sides (the image stays put) and add their own colour after the gain (COLOUR).
#include <juce_dsp/juce_dsp.h>
#include <cmath>
#include <algorithm>

namespace cdd::comp
{
enum Mode { digital = 0, opto, fet, vca, varimu };
inline const char* modeChoices() { return "Digital|Opto|FET|VCA|Vari-Mu"; }
inline const char* modeName (int m) { static const char* n[] { "Digital", "Opto", "FET", "VCA", "Vari-Mu" }; return n[std::clamp (m, 0, 4)]; }

struct Settings
{
    int mode = digital;
    float thresholdDb = -18, ratio = 4, attackMs = 10, releaseMs = 120;
    float kneeDb = 0;        // the knob; each analog mode has a knee of its own at least this soft
    float scHpfHz = 20;      // the detector's high-pass (20 = off): the low end doesn't drive it
    float colour = 0.5f;     // how much of the mode's character is heard (not Digital)
    bool autoMakeup = false;
    float makeupDb = 0;
};

/** FET at 20:1 is "all buttons". */
inline bool allButtons (const Settings& s) { return s.mode == fet && s.ratio >= 19.5f; }

/** The knee the mode actually uses (dB). */
inline float kneeOf (const Settings& s)
{
    switch (s.mode)
    {
        case opto:   return std::max (s.kneeDb, 12.0f);
        case fet:    return allButtons (s) ? 0.0f : std::max (s.kneeDb, 1.0f);
        case vca:    return std::max (s.kneeDb, 2.0f);
        case varimu: return std::max (s.kneeDb, 20.0f);
        default:     return s.kneeDb;
    }
}

/** The static curve: how far a steady level (dBFS) is turned down (dB, <= 0). */
inline float reductionFor (float levelDb, const Settings& s)
{
    const float r = allButtons (s) ? 40.0f : std::max (1.0f, s.ratio);
    const float slope = 1.0f / r - 1.0f;   // <= 0
    const float over = levelDb - s.thresholdDb, w = kneeOf (s);
    if (s.mode == varimu)
    {   // the ratio rises with the level: barely anything at first, the full ratio well past the threshold
        const float x = std::max (0.0f, over + 0.15f * w);
        return slope * x * x / (x + w);
    }
    float gr;
    if (w <= 0.0f) gr = over > 0 ? slope * over : 0.0f;
    else if (2.0f * over < -w) gr = 0.0f;
    else if (2.0f * over <= w) gr = slope * (over + 0.5f * w) * (over + 0.5f * w) / (2.0f * w);
    else gr = slope * over;
    if (allButtons (s)) gr *= 1.15f;   // all buttons in: past full limiting
    return gr;
}

/** The make-up the AUTO button adds: half of what a peak at 0 dBFS loses, roughly what the track loses on average. */
inline float autoMakeupDb (const Settings& s)
{
    return s.thresholdDb < 0 ? -0.5f * reductionFor (0.0f, s) : 0.0f;
}

class Core
{
public:
    void prepare (double rate)
    {
        sr = rate;
        const juce::dsp::ProcessSpec spec { rate, 512, 1 };
        for (auto& f : sc) f.prepare (spec);
        scHzNow = -1;
        reset();
    }
    void reset()
    {
        env[0] = env[1] = 0; power = 0; gr = grFast = grSlow = 0; memory = 0;
        for (auto& f : sc) f.reset();
        for (int c = 0; c < 2; ++c) dcX[c] = dcY[c] = lpA[c] = lpB[c] = 0;
        lastGr = 0;
    }
    /** The most it turned down in the last block (dB, <= 0). */
    float reductionDb() const { return lastGr; }

    /** In place, on one or two channels. */
    void process (float* const* ch, int numCh, int n, const Settings& s)
    {
        numCh = std::min (numCh, 2);
        if (numCh <= 0 || n <= 0) return;
        const bool useSc = s.scHpfHz > 20.5f;
        if (useSc && std::abs (s.scHpfHz - scHzNow) > 0.5f)
        {
            auto c = juce::dsp::IIR::Coefficients<float>::makeHighPass (sr, std::min ((double) s.scHpfHz, sr * 0.45));
            for (auto& f : sc) *f.coefficients = *c;
            scHzNow = s.scHpfHz;
        }
        const float makeup = juce::Decibels::decibelsToGain (s.makeupDb + (s.autoMakeup ? autoMakeupDb (s) : 0.0f));
        float most = 0;
        if (s.mode == digital) most = processDigital (ch, numCh, n, s, useSc);
        else most = processAnalog (ch, numCh, n, s, useSc);
        if (makeup != 1.0f)
            for (int c = 0; c < numCh; ++c) juce::FloatVectorOperations::multiply (ch[c], makeup, n);
        lastGr = most;
    }

private:
    double sr = 44100;
    juce::dsp::IIR::Filter<float> sc[2];
    float scHzNow = -1;
    float env[2] {}, power = 0, gr = 0, grFast = 0, grSlow = 0, memory = 0, lastGr = 0;
    float dcX[2] {}, dcY[2] {}, lpA[2] {}, lpB[2] {};

    float coeff (float ms) const { return ms < 1.0e-3f ? 0.0f : (float) std::exp (-1.0 / (ms * 1.0e-3 * sr)); }
    /** JUCE's ballistics constant, so Digital with a hard knee is the old compressor exactly. */
    float juceCte (float ms) const { return ms < 1.0e-3f ? 0.0f : (float) std::exp (-2.0 * juce::MathConstants<double>::pi * 1000.0 / sr / ms); }

    float processDigital (float* const* ch, int numCh, int n, const Settings& s, bool useSc)
    {   // a peak follower on each side, the old compressor's: with no knee and no side-chain filter it's the same
        const float cA = juceCte (s.attackMs), cR = juceCte (s.releaseMs);
        const float thrLin = juce::Decibels::decibelsToGain (s.thresholdDb, -200.0f), invR = 1.0f / std::max (1.0f, s.ratio);
        const bool hard = s.kneeDb <= 0.0f;
        float most = 0;
        for (int c = 0; c < numCh; ++c)
        {
            float y = env[c];
            auto* d = ch[c];
            for (int i = 0; i < n; ++i)
            {
                const float x = d[i];
                const float in = std::abs (useSc ? sc[c].processSample (x) : x);
                y = in + (in > y ? cA : cR) * (y - in);
                float g;
                if (hard) g = y < thrLin ? 1.0f : std::pow (y * (1.0f / thrLin), invR - 1.0f);
                else g = juce::Decibels::decibelsToGain (reductionFor (juce::Decibels::gainToDecibels (y, -200.0f), s));
                d[i] = x * g;
                if (g < 1.0f) most = std::min (most, juce::Decibels::gainToDecibels (g));
            }
            env[c] = y;
        }
        return most;
    }

    float processAnalog (float* const* ch, int numCh, int n, const Settings& s, bool useSc)
    {
        const int m = s.mode;
        const bool all = allButtons (s);
        // the detector: FET catches peaks; the others listen to the power (RMS), read as a peak level for a steady tone
        const float rmsMs = m == vca ? 5.0f : m == opto ? 10.0f : 15.0f;
        const float pC = coeff (rmsMs);
        const float attMs = std::max (m == opto ? 3.0f : 0.05f, s.attackMs * (all ? 0.5f : 1.0f));
        const float aA = coeff (attMs), aR = coeff (std::max (5.0f, s.releaseMs));
        // Opto: 75% of what it turned down lets go quickly (about half the release), the rest slowly (0.4 s to 2 s,
        // longer the longer it has been working)
        const float relScale = std::max (5.0f, s.releaseMs) / 120.0f;
        const float aFast = coeff (60.0f * relScale);
        const float aMem = coeff (3000.0f), aForget = coeff (10000.0f);
        // the colour: tube-like (even) for Opto and Vari-Mu, transistor (odd) for FET, a touch for VCA
        static const float driveOf[] { 0.0f, 0.5f, 0.9f, 0.25f, 0.8f };
        static const float biasOf[] { 0.0f, 0.18f, 0.02f, 0.05f, 0.3f };
        const float colour = juce::jlimit (0.0f, 1.0f, s.colour) * (all ? 2.0f : 1.0f);
        const float bias = biasOf[m], tb = std::tanh (bias), slope0 = 1.0f - tb * tb;
        const float lpG = 1.0f - (float) std::exp (-2.0 * juce::MathConstants<double>::pi * std::min (6000.0, sr * 0.14) / sr);
        const float dcC = (float) std::exp (-2.0 * juce::MathConstants<double>::pi * 3.5 / sr);   // 3.5 Hz at any sample rate
        float most = 0;
        for (int i = 0; i < n; ++i)
        {
            float a = 0;
            for (int c = 0; c < numCh; ++c)
                a = std::max (a, std::abs (useSc ? sc[c].processSample (ch[c][i]) : ch[c][i]));
            float level;
            if (m == fet) level = juce::Decibels::gainToDecibels (a, -120.0f);
            else
            {
                power = a * a + pC * (power - a * a);
                level = 10.0f * std::log10 (power + 1.0e-12f) + 3.0f;   // a sine's power read as its peak
            }
            const float target = reductionFor (level, s);
            if (m == opto)
            {
                const float tf = 0.75f * target, ts = 0.25f * target;
                grFast = tf < grFast ? tf + aA * (grFast - tf) : tf + aFast * (grFast - tf);
                const float aSlow = coeff (1000.0f * (0.4f + 1.6f * memory) * relScale);
                grSlow = ts < grSlow ? ts + aA * (grSlow - ts) : ts + aSlow * (grSlow - ts);
                gr = grFast + grSlow;
                const float busy = gr < -1.0f ? 1.0f : 0.0f;
                memory = busy > memory ? busy + aMem * (memory - busy) : busy + aForget * (memory - busy);
            }
            else gr = target < gr ? target + aA * (gr - target) : target + aR * (gr - target);
            most = std::min (most, gr);
            const float g = juce::Decibels::decibelsToGain (gr);
            // the colour grows with how hard it's working (a tube or transistor pushed further)
            const float drive = colour * driveOf[m] * (1.0f + std::min (1.0f, -gr / 12.0f));
            for (int c = 0; c < numCh; ++c)
            {
                float x = ch[c][i] * g;
                if (drive > 1.0e-4f)
                {
                    // the colour is made from the sound below about 6 kHz and added to the whole: its harmonics stay
                    // under the top of the range, so none fold back down as harshness (cymbals and "s" sounds driven
                    // hard did, at the plain sample rate), and the top end passes as it is
                    const float l1 = lpA[c] + lpG * (x - lpA[c]); lpA[c] = l1;
                    const float v = lpB[c] + lpG * (l1 - lpB[c]); lpB[c] = v;
                    const float k = 1.0f + drive;
                    const float added = (std::tanh (k * v + bias) - tb) / (k * slope0) - v;
                    // the even harmonics leave a little DC: a very low high-pass takes it out (of what's added only)
                    const float out = added - dcX[c] + dcC * dcY[c];
                    dcX[c] = added; dcY[c] = out;
                    x += out;
                }
                ch[c][i] = x;
            }
        }
        return most;
    }
};
} // namespace cdd::comp

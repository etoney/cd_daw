#pragma once
// Matched EQ filters: second-order digital filters whose curves follow the analog ones all the way up, without the
// "cramping" of the usual (bilinear) designs, where a bell or shelf set high (10 to 16 kHz) comes out narrower and
// steeper than an analog EQ's because everything is squeezed toward the top of the range.
//
// The method (after M. Vicanek, "Matched Second Order Digital Filters", 2016): the poles come from the analog ones by
// impulse invariance, and the zeros are solved so the digital curve equals the analog one exactly at 0 Hz, at the top
// of the range (half the sample rate) and at the filter's own frequency. Below about 5 kHz it's the same as before.
#include <juce_dsp/juce_dsp.h>
#include <cmath>
#include <array>
#include <algorithm>

namespace cdd::eqd
{
enum Type { bell = 0, lowShelf, highShelf, highPass, lowPass };

/** The analog curve, squared, at W (analog frequency over the filter's frequency). */
inline double analogMag2 (Type t, double W, double q, double gain)
{
    const double A = std::sqrt (gain), W2 = W * W, x = 1.0 - W2;
    switch (t)
    {
        case bell:
        {   // (s^2 + s A/Q + 1) / (s^2 + s /(A Q) + 1)
            const double n = x * x + (A * W / q) * (A * W / q), d = x * x + (W / (A * q)) * (W / (A * q));
            return n / d;
        }
        case lowShelf:
        {   // A (s^2 + s sqrt(A)/Q + A) / (A s^2 + s sqrt(A)/Q + 1)
            const double sa = std::sqrt (A);
            const double n = (A - W2) * (A - W2) + (sa * W / q) * (sa * W / q), d = (1.0 - A * W2) * (1.0 - A * W2) + (sa * W / q) * (sa * W / q);
            return A * A * n / d;
        }
        case highShelf:
        {   // A (A s^2 + s sqrt(A)/Q + 1) / (s^2 + s sqrt(A)/Q + A)
            const double sa = std::sqrt (A);
            const double n = (1.0 - A * W2) * (1.0 - A * W2) + (sa * W / q) * (sa * W / q), d = (A - W2) * (A - W2) + (sa * W / q) * (sa * W / q);
            return A * A * n / d;
        }
        case highPass: return W2 * W2 / (x * x + W2 / (q * q));
        default:       return 1.0 / (x * x + W2 / (q * q));
    }
}

/** b0, b1, b2, a1, a2 (a0 = 1). f in Hz, q the analog Q, gain linear (bell and shelves). */
inline std::array<double, 5> design (Type t, double sr, double f, double q, double gain)
{
    if (t == highShelf && gain > 1.0)
    {   // a high shelf boost's analog poles sit above its frequency (beyond the top for a high, big boost): it's made as
        // the exact inverse of the matching cut, whose poles sit safely below
        const auto c = design (highShelf, sr, f, q, 1.0 / gain);
        const double n = c[0] > 1.0e-12 ? c[0] : 1.0;
        return { 1.0 / n, c[3] / n, c[4] / n, c[1] / n, c[2] / n };
    }
    const double pi = juce::MathConstants<double>::pi;
    f = std::clamp (f, 1.0, sr * 0.499);
    q = std::max (0.05, q);
    gain = std::max (1.0e-6, gain);
    const double w0 = 2 * pi * f / sr, A = std::sqrt (gain);
    // the analog poles: where (relative to f) and how damped
    double wp = w0, qp = q;
    if (t == bell) qp = A * q;
    else if (t == lowShelf) wp = w0 / std::sqrt (A);
    else if (t == highShelf) wp = w0 * std::sqrt (A);
    wp = std::min (wp, 0.95 * pi);
    const double zeta = 1.0 / (2.0 * qp);
    double a1, a2 = std::exp (-2.0 * zeta * wp);
    if (zeta <= 1.0) a1 = -2.0 * std::exp (-zeta * wp) * std::cos (std::sqrt (1.0 - zeta * zeta) * wp);
    else             a1 = -2.0 * std::exp (-zeta * wp) * std::cosh (std::sqrt (zeta * zeta - 1.0) * wp);
    // the zeros: match the analog curve at 0 Hz, at the top and at the filter's frequency
    const double A0 = (1 + a1 + a2) * (1 + a1 + a2), A1 = (1 - a1 + a2) * (1 - a1 + a2), A2 = -4 * a2;
    const double wm = std::min (w0, 0.9 * pi);
    const double s = std::sin (wm / 2), p1 = s * s, p0 = 1 - p1, p2 = 4 * p0 * p1;
    const double h0 = analogMag2 (t, 0.0, q, gain), hN = analogMag2 (t, pi / w0, q, gain), hM = analogMag2 (t, wm / w0, q, gain);
    const double B0 = A0 * h0, B1 = A1 * hN;
    const double B2 = (hM * (A0 * p0 + A1 * p1 + A2 * p2) - B0 * p0 - B1 * p1) / p2;
    const double sB0 = std::sqrt (std::max (0.0, B0)), sB1 = std::sqrt (std::max (0.0, B1));
    const double W = 0.5 * (sB0 + sB1);
    const double b0 = 0.5 * (W + std::sqrt (std::max (0.0, W * W + B2)));
    const double b1 = 0.5 * (sB0 - sB1);
    const double b2 = b0 > 1.0e-12 ? -B2 / (4.0 * b0) : 0.0;
    return { b0, b1, b2, a1, a2 };
}

/** A second-order filter that keeps its numbers and its memory in 64-bit (a 20 Hz cut at 96 kHz stays where it's set)
    and glides to new numbers over a few samples instead of stepping: for filters that move while the sound plays
    (dynamic EQ, de-esser, ducker, resonance). Nothing is allocated when it changes. Up to two channels. */
struct Biquad
{
    double c[5] { 1, 0, 0, 0, 0 }, to[5] { 1, 0, 0, 0, 0 }, step[5] {};
    double s1[2] {}, s2[2] {};
    int left = 0;
    void reset() { s1[0] = s1[1] = s2[0] = s2[1] = 0; for (int k = 0; k < 5; ++k) c[k] = to[k]; left = 0; }
    /** At once. */
    void set (const std::array<double, 5>& n) { for (int k = 0; k < 5; ++k) c[k] = to[k] = n[(size_t) k]; left = 0; }
    /** Over the next `samples` samples. */
    void glideTo (const std::array<double, 5>& n, int samples)
    {
        if (samples <= 1) { set (n); return; }
        for (int k = 0; k < 5; ++k) { to[k] = n[(size_t) k]; step[k] = (to[k] - c[k]) / samples; }
        left = samples;
    }
    void process (float* const* ch, int chans, int n)
    {
        chans = std::min (chans, 2);
        for (int i = 0; i < n; ++i)
        {
            if (left > 0) { if (--left == 0) for (int k = 0; k < 5; ++k) c[k] = to[k]; else for (int k = 0; k < 5; ++k) c[k] += step[k]; }
            for (int h = 0; h < chans; ++h)
            {
                const double x = ch[h][i], y = c[0] * x + s1[h];
                s1[h] = c[1] * x - c[3] * y + s2[h];
                s2[h] = c[2] * x - c[4] * y;
                ch[h][i] = (float) y;
            }
        }
        for (int h = 0; h < 2; ++h) { if (std::abs (s1[h]) < 1.0e-30) s1[h] = 0; if (std::abs (s2[h]) < 1.0e-30) s2[h] = 0; }
    }
    void process (float* d, int n) { float* one[1] { d }; process (one, 1, n); }
};

inline juce::dsp::IIR::Coefficients<float>::Ptr coefficients (Type t, double sr, double f, double q, double gain)
{
    const auto c = design (t, sr, f, q, gain);
    return new juce::dsp::IIR::Coefficients<float> ((float) c[0], (float) c[1], (float) c[2], 1.0f, (float) c[3], (float) c[4]);
}

/** Drop-in for JUCE's makePeakFilter / makeLowShelf / makeHighShelf / makeHighPass / makeLowPass, matched. */
inline juce::dsp::IIR::Coefficients<float>::Ptr peak (double sr, double f, double q, double gain)      { return coefficients (bell, sr, f, q, gain); }
inline juce::dsp::IIR::Coefficients<float>::Ptr lowShelfC (double sr, double f, double q, double gain) { return coefficients (lowShelf, sr, f, q, gain); }
inline juce::dsp::IIR::Coefficients<float>::Ptr highShelfC (double sr, double f, double q, double gain){ return coefficients (highShelf, sr, f, q, gain); }
inline juce::dsp::IIR::Coefficients<float>::Ptr highPassC (double sr, double f, double q = 0.7071)    { return coefficients (highPass, sr, f, q, 1.0); }
inline juce::dsp::IIR::Coefficients<float>::Ptr lowPassC (double sr, double f, double q = 0.7071)     { return coefficients (lowPass, sr, f, q, 1.0); }

/** EQ characters: Clean (exact), Broad (wide, gentle bells; shelves that lift with a little give, the classic
    passive-EQ way), Console (bells that tighten the more they're pushed, punchy shelves, the British desk way). */
enum Character { clean = 0, broad, console };
inline const char* characterChoices() { return "Clean|Broad|Console"; }
inline const char* characterName (int c) { static const char* n[] { "Clean", "Broad", "Console" }; return n[std::clamp (c, 0, 2)]; }

/** The Q a band actually uses in a character (shelves: their slope Q). */
inline double characterQ (int character, Type t, double q, double db)
{
    switch (character)
    {
        case broad:
            if (t == bell) return q * 0.55;
            if (t == lowShelf) return db > 0 ? 1.1 : 0.6;    // a lift with a little bump, the old passive-EQ low end
            if (t == highShelf) return 0.55;                  // a long, gentle rise into the air
            return q;
        case console:
            if (t == bell) return q * std::clamp (0.7 + 0.08 * std::abs (db), 0.7, 2.2);   // tighter the harder it's pushed
            if (t == lowShelf || t == highShelf) return 0.9;
            return q;
        default: return q;
    }
}
} // namespace cdd::eqd

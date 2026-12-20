#pragma once
// Castle Danger Saturation: four characters, run at four times the sample rate so hard drive stays clean (the
// harmonics it makes above the top of the audio band are filtered off instead of folding back down as grit).
//   Tape        soft, rounded peaks, a touch of low-end bump and a slightly softened top; mostly odd, a little even
//   Tube        a triode: asymmetric, warm, even harmonics first
//   Transistor  firmer: odd harmonics, edgier as it's pushed
//   Console     a mixing desk's channel: subtle, adds density without sounding driven
#include <juce_dsp/juce_dsp.h>
#include <cmath>
#include <algorithm>

namespace cdd::sat
{
enum Mode { tape = 0, tube, transistor, console };
inline const char* modeChoices() { return "Tape|Tube|Transistor|Console"; }
inline const char* modeName (int m) { static const char* n[] { "Tape", "Tube", "Transistor", "Console" }; return n[std::clamp (m, 0, 3)]; }

/** The curve itself: what one sample becomes, after the drive (x already multiplied by it). Unity slope at 0. */
inline float shape (int mode, float x)
{
    switch (mode)
    {
        case tube:
        {   // a triode: pushed harder on one side than the other (even harmonics); the offset is taken back out
            const float b = 0.6f, g = 0.6f, tb = std::tanh (b);
            return (std::tanh (g * x + b) - tb) / (g * (1.0f - tb * tb));
        }
        case transistor:
        {   // a cubic soft clip that flattens at +-2/3 of full drive: firm, odd harmonics
            const float u = std::clamp (x * (2.0f / 3.0f), -1.0f, 1.0f);
            return 1.5f * (u - u * u * u / 3.0f);
        }
        case console:
        {   // gentle: a little third and a hint of second, then rounding
            const float g = 0.35f, u = g * x;
            return std::tanh (u + 0.05f * u * u) / g;
        }
        default:
        {   // tape: arctangent, rounder than a tube, with a slight lean (a little even)
            const float b = 0.06f, g = 0.6f;
            const float k = juce::MathConstants<float>::halfPi;
            const float a0 = std::atan (k * b);
            return (std::atan (k * (g * x + b)) - a0) / (g * k / (1.0f + k * k * b * b));
        }
    }
}

struct Settings
{
    int mode = tape;
    float driveDb = 6, toneHz = 12000, outputDb = 0;
    bool autoGain = true;
};

class Engine
{
public:
    void prepare (double rate, int maxBlock)
    {
        sr = rate;
        // linear-phase filters: the saturated sound stays in time with the dry one (a MIX under 100% doesn't comb)
        os = std::make_unique<juce::dsp::Oversampling<float>> (2, 2, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true);
        os->initProcessing ((size_t) maxBlock);
        const juce::dsp::ProcessSpec spec { rate, (juce::uint32) maxBlock, 1 };
        for (auto* f : { &lp[0], &lp[1], &bump[0], &bump[1] }) f->prepare (spec);
        tone = bumpNow = -1;
        reset();
    }
    /** Samples the 4x filters delay the sound (reported so the engine and the dry path line up). */
    int latency() const { return os ? (int) std::lround (os->getLatencyInSamples()) : 0; }
    void reset()
    {
        if (os) os->reset();
        for (auto* f : { &lp[0], &lp[1], &bump[0], &bump[1] }) f->reset();
        for (int c = 0; c < 2; ++c) dcX[c] = dcY[c] = 0;
        inPow = outPow = 0; gainNow = 1;
    }

    void process (juce::dsp::AudioBlock<float>& blk, const Settings& s)
    {
        const int chans = (int) std::min ((size_t) 2, blk.getNumChannels()), n = (int) blk.getNumSamples();
        if (os == nullptr || chans == 0 || n == 0) return;
        updateFilters (s);
        const float drive = juce::Decibels::decibelsToGain (s.driveDb);
        // the level going in (for the auto gain)
        double inSum = 0;
        for (int c = 0; c < chans; ++c) for (int i = 0; i < n; ++i) inSum += (double) blk.getSample (c, i) * blk.getSample (c, i);
        // tape's low-end bump, before it saturates (more with more drive)
        if (s.mode == tape && s.driveDb > 0.5f)
            for (int c = 0; c < chans; ++c) { auto* d = blk.getChannelPointer ((size_t) c); for (int i = 0; i < n; ++i) d[i] = bump[c].processSample (d[i]); }
        // up to 4x, the curve, back down
        auto sub = blk.getSubsetChannelBlock (0, (size_t) chans);
        auto up = os->processSamplesUp (sub);
        const int m = s.mode;
        for (size_t c = 0; c < up.getNumChannels(); ++c)
        {
            auto* d = up.getChannelPointer (c);
            for (size_t i = 0; i < up.getNumSamples(); ++i) d[i] = shape (m, d[i] * drive);
        }
        os->processSamplesDown (sub);
        // the even harmonics leave a little DC; then the tone (a gentle top roll-off)
        for (int c = 0; c < chans; ++c)
        {
            auto* d = blk.getChannelPointer ((size_t) c);
            for (int i = 0; i < n; ++i)
            {
                const float y = d[i] - dcX[c] + 0.9995f * dcY[c];
                dcX[c] = d[i]; dcY[c] = y;
                d[i] = s.toneHz < 19900.0f ? lp[c].processSample (y) : y;
            }
        }
        double outSum = 0;
        for (int c = 0; c < chans; ++c) for (int i = 0; i < n; ++i) outSum += (double) blk.getSample (c, i) * blk.getSample (c, i);
        // the auto gain: as loud coming out as going in (followed over about a third of a second), then the output
        float target = 1.0f;
        if (s.autoGain)
        {
            const double a = std::exp (-(double) n / (0.35 * sr));
            inPow = (float) (inSum / (n * chans) + a * (inPow - inSum / (n * chans)));
            outPow = (float) (outSum / (n * chans) + a * (outPow - outSum / (n * chans)));
            if (outPow > 1.0e-10f && inPow > 1.0e-10f) target = std::clamp (std::sqrt (inPow / outPow), 0.06f, 4.0f);
            else target = gainNow;
        }
        target *= juce::Decibels::decibelsToGain (s.outputDb);
        // glide to it across the block (no steps)
        const float g0 = gainNow, step = (target - g0) / (float) n;
        for (int c = 0; c < chans; ++c)
        {
            auto* d = blk.getChannelPointer ((size_t) c);
            for (int i = 0; i < n; ++i) d[i] *= g0 + step * (float) (i + 1);
        }
        gainNow = target;
    }

private:
    double sr = 44100;
    std::unique_ptr<juce::dsp::Oversampling<float>> os;
    juce::dsp::IIR::Filter<float> lp[2], bump[2];
    float tone = -1, bumpNow = -1;
    float dcX[2] {}, dcY[2] {};
    float inPow = 0, outPow = 0, gainNow = 1;

    void updateFilters (const Settings& s)
    {
        if (s.toneHz != tone)
        {
            tone = s.toneHz;
            auto c = juce::dsp::IIR::Coefficients<float>::makeLowPass (sr, std::min ((double) tone, sr * 0.45));
            for (auto& f : lp) *f.coefficients = *c;
        }
        const float b = std::min (2.0f, s.driveDb / 8.0f);   // up to +2 dB around 70 Hz
        if (b != bumpNow)
        {
            bumpNow = b;
            auto c = juce::dsp::IIR::Coefficients<float>::makePeakFilter (sr, 70.0, 0.8, juce::Decibels::decibelsToGain (b));
            for (auto& f : bump) *f.coefficients = *c;
        }
    }
};
} // namespace cdd::sat

#pragma once
// The mastering page's live meters: a listening point at the very end of the master's chain (after every effect,
// before nothing but the master fader). It changes nothing; it measures loudness (momentary, short-term and
// integrated, ITU-R BS.1770), true peak, and how wide and how in phase the stereo is.
#include "Effects.h"

namespace cdd
{
class MeterTap : public te::Plugin
{
public:
    explicit MeterTap (te::PluginCreationInfo info) : te::Plugin (info) {}
    ~MeterTap() override { notifyListenersOfDeletion(); }

    static const char* getPluginName() { return "Meters"; }
    static inline const char* xmlTypeName = "cdMeterTap";
    juce::String getName() const override { return "Meters"; }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return "Meters"; }
    int getNumOutputChannelsGivenInputs (int) override { return 2; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    bool canBeAddedToClip() override { return false; }
    bool canBeAddedToRack() override { return false; }

    void initialise (const te::PluginInitialisationInfo& info) override
    {
        // the engine starts its graph again now and then (after a render, a new effect): the readings carry on
        // unless the rate changed
        if (std::abs (info.sampleRate - sr) < 1.0 && prepared) return;
        prepared = true;
        sr = info.sampleRate;
        for (auto& k : kw) k.prepare (sr);
        loud.prepare (sr);
        aCorr = std::exp (-1.0 / (sr * 0.3));
        for (auto& h : hist) for (auto& v : h) v = 0.0f;
    }
    void deinitialise() override {}
    void reset() override { for (auto& k : kw) k.reset(); }

    void applyToBuffer (const te::PluginRenderContext& fc) override
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0) return;
        auto& b = *fc.destBuffer;
        const int start = fc.bufferStartSample, n = fc.bufferNumSamples, chans = juce::jmin (2, b.getNumChannels());
        if (chans == 0) return;
        const float* L = b.getReadPointer (0, start);
        const float* R = chans > 1 ? b.getReadPointer (1, start) : L;
        double sum = 0;
        float pk[2] { 0, 0 };
        for (int i = 0; i < n; ++i)
        {
            const float x[2] { L[i], R[i] };
            for (int c = 0; c < 2; ++c)
            {
                const float k = kw[(size_t) c].process (x[c]);
                sum += (double) k * k;
                // the peak between samples too (what a converter plays back): a cubic through the last four
                auto& h = hist[(size_t) c];
                h[0] = h[1]; h[1] = h[2]; h[2] = h[3]; h[3] = x[c];
                float p = std::abs (x[c]);
                for (float t : { 0.25f, 0.5f, 0.75f })
                {
                    const float v = 0.5f * (2.0f * h[1] + (h[2] - h[0]) * t + (2.0f * h[0] - 5.0f * h[1] + 4.0f * h[2] - h[3]) * t * t
                                            + (3.0f * h[1] - h[0] - 3.0f * h[2] + h[3]) * t * t * t);
                    p = juce::jmax (p, std::abs (v));
                }
                pk[c] = juce::jmax (pk[c], p);
            }
            const double m = 0.5 * (x[0] + x[1]), s = 0.5 * (x[0] - x[1]);
            cLR = x[0] * (double) x[1] + aCorr * (cLR - x[0] * (double) x[1]);
            cLL = x[0] * (double) x[0] + aCorr * (cLL - x[0] * (double) x[0]);
            cRR = x[1] * (double) x[1] + aCorr * (cRR - x[1] * (double) x[1]);
            eM = m * m + aCorr * (eM - m * m);
            eS = s * s + aCorr * (eS - s * s);
        }
        loud.addPower (sum, n);
        for (int c = 0; c < 2; ++c)
        {
            float prev = peak[c].load();
            while (pk[c] > prev && ! peak[c].compare_exchange_weak (prev, pk[c])) {}
            float top = truePeakMax.load();
            while (pk[c] > top && ! truePeakMax.compare_exchange_weak (top, pk[c])) {}
        }
        correlation.store (cLL * cRR > 1e-14 ? (float) juce::jlimit (-1.0, 1.0, cLR / std::sqrt (cLL * cRR)) : 1.0f);
        width.store (eM > 1e-14 ? (float) juce::jlimit (0.0, 4.0, std::sqrt (eS / eM)) : 0.0f);
        fed.store (true);
    }

    // read on the message thread
    float momentary() const { return loud.getMomentary(); }
    float shortTerm() const { return loud.getShortTerm(); }
    float integrated() const { return loud.computeIntegrated(); }
    /** The highest true peak since the last call (linear), per channel. */
    float takePeak (int c) { return peak[c].exchange (0.0f); }
    /** The highest true peak since the meters were reset (dBFS). */
    float maxTruePeakDb() const { return juce::Decibels::gainToDecibels (truePeakMax.load(), -100.0f); }
    float getCorrelation() const { return correlation.load(); }
    /** Side against mid: 0 mono, about 0.5 a normal wide mix, 1 as much side as centre. */
    float getWidth() const { return width.load(); }
    void resetMeters() { loud.requestReset(); truePeakMax.store (0.0f); }
    bool hasSignal() const { return fed.load(); }

private:
    double sr = 44100.0;
    std::array<dom::KWeight, 2> kw;
    dom::LoudnessMeter loud;
    std::array<std::array<float, 4>, 2> hist {};
    std::atomic<float> peak[2] { 0.0f, 0.0f };
    std::atomic<float> truePeakMax { 0.0f }, correlation { 1.0f }, width { 0.0f };
    std::atomic<bool> fed { false };
    bool prepared = false;
    double cLR = 0, cLL = 0, cRR = 0, eM = 0, eS = 0, aCorr = 0.999;
};
} // namespace cdd

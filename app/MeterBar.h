#pragma once
// The meters under the tracks: what you're hearing, as a mastering engineer would read it.
// Loudness (short-term and so far), true peak (with the -6 dBFS mix target), stereo correlation and the spectrum.
#include "ReferencePlayer.h"
#include "NeonTheme.h"

namespace cdd
{
class MeterBar : public juce::Component, public juce::TooltipClient, private juce::Timer
{
public:
    static constexpr int height = 44;
    explicit MeterBar (CompareOutput& o) : out (o) { startTimerHz (20); }
    juce::String getTooltip() override
    {
        return "Loudness of what you hear (3 seconds, and since you pressed play), true peak now / highest (click to reset; "
               "Claude ends the mix at -6 dBFS for mastering), stereo correlation (-1 cancels in mono, +1 is mono) and the spectrum.";
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (peakArea.contains (e.getPosition())) { out.resetPeakHold(); repaint(); }   // click the peak to reset its hold
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds();
        g.setColour (neo::bgTop.withAlpha (0.95f)); g.fillRect (r);
        g.setColour (neo::edge); g.drawHorizontalLine (0, 0, (float) getWidth());
        r = r.reduced (12, 6);
        auto label = [&] (juce::Rectangle<int> a, const juce::String& name, const juce::String& value, juce::Colour c)
        {
            g.setFont (neo::caps (8.5f)); g.setColour (neo::textFaint);
            g.drawText (name, a.removeFromTop (12), juce::Justification::centredLeft);
            g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 15.0f, juce::Font::bold)));
            g.setColour (c);
            g.drawText (value, a, juce::Justification::centredLeft);
        };
        auto fmt = [] (float v, const char* unit) { return v <= -99.0f ? juce::String ("-") : juce::String (v, 1) + unit; };
        label (r.removeFromLeft (110), "LOUDNESS (3 S)", fmt (out.liveMeter.recentDb.load(), " LU"), neo::text);
        label (r.removeFromLeft (110), "SO FAR", fmt (out.liveMeter.overallDb.load(), " LU"), neo::textDim);
        peakArea = r.removeFromLeft (150);
        const float tp = out.truePeakDb.load(), hold = out.peakHoldDb.load();
        label (peakArea, "TRUE PEAK  (MIX ENDS AT -6)", fmt (tp, "") + "  / " + fmt (hold, ""),
               hold > 0.0f ? neo::magenta : hold > -6.05f ? neo::amber : neo::teal);
        // correlation: -1 (cancelling) .. +1 (mono)
        auto cr = r.removeFromLeft (150).reduced (8, 0);
        g.setFont (neo::caps (8.5f)); g.setColour (neo::textFaint);
        g.drawText ("STEREO  -1 ... +1", cr.removeFromTop (12), juce::Justification::centredLeft);
        auto bar = cr.reduced (0, 6).toFloat();
        g.setColour (neo::well); g.fillRoundedRectangle (bar, 3.0f);
        g.setColour (neo::edge); g.drawVerticalLine ((int) bar.getCentreX(), bar.getY(), bar.getBottom());
        const float c = out.correlation.load();
        const float x = bar.getX() + (c + 1.0f) * 0.5f * bar.getWidth();
        g.setColour (c < 0.0f ? neo::magenta : neo::teal);
        g.fillRect (juce::Rectangle<float> (juce::jmin (x, bar.getCentreX()), bar.getY() + 2, std::abs (x - bar.getCentreX()) + 2, bar.getHeight() - 4));
        // spectrum
        auto sp = r.reduced (8, 0);
        g.setFont (neo::caps (8.5f)); g.setColour (neo::textFaint);
        g.drawText ("SPECTRUM", sp.removeFromTop (12), juce::Justification::centredLeft);
        auto area = sp.toFloat();
        g.setColour (neo::well); g.fillRoundedRectangle (area, 3.0f);
        const int nb = (int) bands.size();
        const float bw = area.getWidth() / (float) nb;
        for (int b = 0; b < nb; ++b)
        {
            const float v = juce::jlimit (0.0f, 1.0f, (bands[(size_t) b] + 72.0f) / 66.0f);
            auto col = area.withX (area.getX() + b * bw + 1).withWidth (juce::jmax (1.0f, bw - 2));
            g.setColour (neo::cyan.withAlpha (0.85f));
            g.fillRect (col.withTrimmedTop (col.getHeight() * (1.0f - v)));
        }
    }

private:
    CompareOutput& out;
    juce::Rectangle<int> peakArea;
    juce::dsp::FFT fft { 12 };
    juce::dsp::WindowingFunction<float> window { 4096, juce::dsp::WindowingFunction<float>::hann };
    std::array<float, 8192> work {};
    std::array<float, 31> bands = [] { std::array<float, 31> a; a.fill (-100.0f); return a; }();   // third octaves, 20 Hz .. 20 kHz

    void timerCallback() override
    {
        const int pos = out.scopePos.load();
        for (int i = 0; i < 4096; ++i) work[(size_t) i] = out.scope[(size_t) ((pos + i) % CompareOutput::scopeSize)];
        std::fill (work.begin() + 4096, work.end(), 0.0f);
        window.multiplyWithWindowingTable (work.data(), 4096);
        fft.performFrequencyOnlyForwardTransform (work.data());
        const double sr = out.getRate() > 0 ? out.getRate() : 44100.0, binHz = sr / 4096.0;
        for (int b = 0; b < (int) bands.size(); ++b)
        {
            const double fc = 20.0 * std::pow (2.0, b / 3.0), lo = fc / std::pow (2.0, 1.0 / 6.0), hi = fc * std::pow (2.0, 1.0 / 6.0);
            double sum = 0; int n = 0;
            for (int k = juce::jmax (1, (int) (lo / binHz)); k <= juce::jmin (2047, (int) (hi / binHz)); ++k) { sum += (double) work[(size_t) k] * work[(size_t) k]; ++n; }
            const float db = n > 0 ? (float) (10.0 * std::log10 (sum / 2048.0 / 2048.0 + 1e-12)) : bands[(size_t) b];
            bands[(size_t) b] = juce::jmax (db, bands[(size_t) b] - 3.0f);   // falls back smoothly
        }
        repaint();
    }
};
} // namespace cdd

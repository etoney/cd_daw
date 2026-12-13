#pragma once
// The DAW's own effects: separate units for a track's chain. Every one has a MIX knob (0 = dry, 1 = all effect),
// so parallel tracks are never needed, and every setting has a plain name Claude can set.
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <tracktion_engine/tracktion_engine.h>

namespace cdd
{
namespace te = tracktion;

struct ParamDef
{
    const char* id;      // what Claude calls it ("threshold_db")
    const char* name;    // what the screen shows ("Threshold")
    float min, max, def;
    const char* unit;    // "dB", "Hz", "ms", "%", "x", "" (a plain amount)
    float mid = 0;       // a value at the knob's middle, for a natural feel (0: linear)
};

/** Base for every Castle Danger effect: settings stored in the session (one undo step each), a MIX that blends
    the effect with the dry sound, and an on/off. Subclasses process a stereo block. */
class CDEffect : public te::Plugin
{
public:
    CDEffect (te::PluginCreationInfo info, std::vector<ParamDef> defs, float defaultMix)
        : te::Plugin (info), paramDefs (std::move (defs))
    {
        auto* um = getUndoManager();
        paramDefs.push_back ({ "mix", "Mix", 0.0f, 1.0f, defaultMix, "%" });
        for (auto& d : paramDefs)
        {
            auto cv = std::make_unique<juce::CachedValue<float>>();
            cv->referTo (state, juce::Identifier (d.id), um, d.def);
            juce::NormalisableRange<float> range (d.min, d.max);
            if (d.mid > d.min && d.mid < d.max) range.setSkewForCentre (d.mid);
            auto unit = juce::String (d.unit);
            auto p = addParam (d.id, d.name, range,
                               [unit] (float v) { return unit == "%" ? juce::String (juce::roundToInt (v * 100)) + "%"
                                                                     : juce::String (v, std::abs (v) < 10 ? 2 : 1) + (unit.isEmpty() ? "" : " " + unit); },
                               [] (const juce::String& s) { return s.getFloatValue(); });
            p->attachToCurrentValue (*cv);
            params.push_back (p);
            values.push_back (std::move (cv));
        }
    }
    ~CDEffect() override
    {
        notifyListenersOfDeletion();
        for (auto& p : params) p->detachFromCurrentValue();
    }

    //==============================================================================
    const std::vector<ParamDef>& getParamDefs() const { return paramDefs; }
    int indexOf (const juce::String& id) const
    {
        for (size_t i = 0; i < paramDefs.size(); ++i) if (id.equalsIgnoreCase (paramDefs[i].id)) return (int) i;
        return -1;
    }
    float get (int i) const { return params[(size_t) i]->getCurrentValue(); }
    float stored (int i) const { return values[(size_t) i]->get(); }
    /** Stored in the session (undoable) and heard at once. */
    void set (int i, float v)
    {
        auto& d = paramDefs[(size_t) i];
        v = juce::jlimit (d.min, d.max, v);
        state.setProperty (juce::Identifier (d.id), v, getUndoManager());
        params[(size_t) i]->setParameter (v, juce::dontSendNotification);
    }
    /** After an undo or redo: the engine hears what's stored. */
    void syncFromState()
    {
        for (size_t i = 0; i < params.size(); ++i) params[i]->setParameter (values[i]->get(), juce::dontSendNotification);
    }
    void setOn (bool on) { state.setProperty (te::IDs::enabled, on, getUndoManager()); }

    virtual const char* kind() const = 0;          // "eq", "compressor", ... (what Claude asks for)
    /** Listens to another track (the key): a vocal for a dynamic EQ on a guitar, the kick for a ducker on the bass. */
    virtual bool keyed() const { return false; }
    void getChannelNames (juce::StringArray* ins, juce::StringArray* outs) override
    {
        te::Plugin::getChannelNames (ins, outs);
        if (keyed() && ins != nullptr) ins->add ("Key");
    }
    virtual double tailSeconds() const { return 0.0; }

    //==============================================================================
    int getNumOutputChannelsGivenInputs (int) override { return 2; }
    BusLayout getBusses() const override               { return BusLayout::singleStereoInOut(); }
    double getTailLength() const override              { return tailSeconds(); }

    void initialise (const te::PluginInitialisationInfo& info) override
    {
        sampleRate = info.sampleRate;
        maxBlock = juce::jmax (512, info.blockSizeSamples);
        dry.setSize (2, maxBlock, false, false, true);
        mixSmoothed.reset (sampleRate, 0.03);
        mixSmoothed.setCurrentAndTargetValue (get (indexOf ("mix")));
        prepare ({ sampleRate, (juce::uint32) maxBlock, 2 });
    }
    void deinitialise() override {}
    void reset() override { resetState(); }

    void applyToBuffer (const te::PluginRenderContext& fc) override
    {
        if (fc.destBuffer == nullptr) return;
        auto& b = *fc.destBuffer;
        const int start = fc.bufferStartSample, n = fc.bufferNumSamples;
        if (n <= 0) return;
        const int chans = juce::jmin (2, b.getNumChannels());
        for (int pos = 0; pos < n; pos += maxBlock)
        {
            const int len = juce::jmin (maxBlock, n - pos);
            for (int c = 0; c < chans; ++c) dry.copyFrom (c, 0, b, c, start + pos, len);
            keyData = (keyed() && b.getNumChannels() > 2 && getSidechainSourceID().isValid()) ? b.getReadPointer (2, start + pos) : nullptr;
            juce::dsp::AudioBlock<float> block (b.getArrayOfWritePointers(), (size_t) chans, (size_t) (start + pos), (size_t) len);
            process (block);
            mixSmoothed.setTargetValue (get (indexOf ("mix")));
            for (int i = 0; i < len; ++i)
            {
                const float m = mixSmoothed.getNextValue();
                for (int c = 0; c < chans; ++c)
                {
                    auto* w = b.getWritePointer (c, start + pos);
                    w[i] = dry.getSample (c, i) * (1.0f - m) + w[i] * m;
                }
            }
        }
        te::sanitiseValues (b, start, n, 4.0f);
    }

    void restorePluginStateFromValueTree (const juce::ValueTree& v) override
    {
        for (auto& d : paramDefs)
            if (v.hasProperty (d.id)) state.setProperty (d.id, v[d.id], nullptr);
        syncFromState();
    }

protected:
    virtual void prepare (const juce::dsp::ProcessSpec&) = 0;
    virtual void process (juce::dsp::AudioBlock<float>&) = 0;
    virtual void resetState() {}
    float p (const char* id) const { return get (indexOf (id)); }

    const float* keyData = nullptr;   // the key track's sound for this block (keyed effects; null: no key)
    double sampleRate = 44100.0;
    int maxBlock = 512;

private:
    std::vector<ParamDef> paramDefs;
    std::vector<te::AutomatableParameter::Ptr> params;
    std::vector<std::unique_ptr<juce::CachedValue<float>>> values;
    juce::AudioBuffer<float> dry;
    juce::SmoothedValue<float> mixSmoothed;
};

#define CDD_EFFECT(Cls, xml, display, kindName) \
    static const char* getPluginName() { return display; } \
    static inline const char* xmlTypeName = xml; \
    juce::String getName() const override { return display; } \
    juce::String getPluginType() override { return xmlTypeName; } \
    juce::String getSelectableDescription() override { return display; } \
    const char* kind() const override { return kindName; }

//==============================================================================
class EqEffect : public CDEffect
{
public:
    explicit EqEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "highpass_hz", "High-pass", 20, 1000, 20, "Hz", 120 },
        { "low_hz", "Low freq", 40, 500, 120, "Hz", 140 },
        { "low_db", "Low", -18, 18, 0, "dB" },
        { "mid1_hz", "Mid 1 freq", 100, 8000, 500, "Hz", 900 },
        { "mid1_db", "Mid 1", -18, 18, 0, "dB" },
        { "mid1_q", "Mid 1 width (Q)", 0.3f, 8, 1, "", 1.2f },
        { "mid2_hz", "Mid 2 freq", 500, 16000, 3000, "Hz", 3000 },
        { "mid2_db", "Mid 2", -18, 18, 0, "dB" },
        { "mid2_q", "Mid 2 width (Q)", 0.3f, 8, 1, "", 1.2f },
        { "high_hz", "High freq", 2000, 16000, 8000, "Hz", 6000 },
        { "high_db", "High", -18, 18, 0, "dB" },
        { "lowpass_hz", "Low-pass", 1000, 20000, 20000, "Hz", 8000 } }, 1.0f) {}
    CDD_EFFECT (EqEffect, "cdEq", "EQ", "eq")
private:
    using F = juce::dsp::IIR::Filter<float>;
    using C = juce::dsp::IIR::Coefficients<float>;
    F f[6][2];
    float last[12] {};
    void prepare (const juce::dsp::ProcessSpec&) override { for (auto& b : f) for (auto& x : b) x.reset(); std::fill (std::begin (last), std::end (last), -1.0f); }
    void resetState() override { for (auto& b : f) for (auto& x : b) x.reset(); }
    void update()
    {
        float now[12];
        for (int i = 0; i < 12; ++i) now[i] = get (i);
        if (std::equal (std::begin (now), std::end (now), std::begin (last))) return;
        std::copy (std::begin (now), std::end (now), std::begin (last));
        const double sr = sampleRate, nyq = sr * 0.49;
        auto g = [] (float db) { return juce::Decibels::decibelsToGain (db); };
        C::Ptr c[6] = {
            C::makeHighPass (sr, juce::jmin ((double) now[0], nyq)),
            C::makeLowShelf (sr, juce::jmin ((double) now[1], nyq), 0.71f, g (now[2])),
            C::makePeakFilter (sr, juce::jmin ((double) now[3], nyq), now[5], g (now[4])),
            C::makePeakFilter (sr, juce::jmin ((double) now[6], nyq), now[8], g (now[7])),
            C::makeHighShelf (sr, juce::jmin ((double) now[9], nyq), 0.71f, g (now[10])),
            C::makeLowPass (sr, juce::jmin ((double) now[11], nyq)) };
        for (int b = 0; b < 6; ++b) for (auto& x : f[b]) *x.coefficients = *c[b];
    }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        update();
        const bool used[6] = { last[0] > 20.5f, std::abs (last[2]) > 0.01f, std::abs (last[4]) > 0.01f,
                               std::abs (last[7]) > 0.01f, std::abs (last[10]) > 0.01f, last[11] < 19990.0f };
        for (size_t ch = 0; ch < blk.getNumChannels(); ++ch)
        {
            auto* d = blk.getChannelPointer (ch);
            for (int b = 0; b < 6; ++b)
                if (used[b])
                    for (size_t i = 0; i < blk.getNumSamples(); ++i) d[i] = f[b][ch].processSample (d[i]);
        }
    }
};

class CompressorEffect : public CDEffect
{
public:
    explicit CompressorEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "threshold_db", "Threshold", -60, 0, -18, "dB" },
        { "ratio", "Ratio", 1, 20, 4, "x", 4 },
        { "attack_ms", "Attack", 0.1f, 100, 10, "ms", 10 },
        { "release_ms", "Release", 10, 1000, 120, "ms", 120 },
        { "makeup_db", "Make-up", 0, 24, 0, "dB" } }, 1.0f) {}
    CDD_EFFECT (CompressorEffect, "cdCompressor", "Compressor", "compressor")
private:
    juce::dsp::Compressor<float> comp;
    void prepare (const juce::dsp::ProcessSpec& s) override { comp.prepare (s); }
    void resetState() override { comp.reset(); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        comp.setThreshold (p ("threshold_db")); comp.setRatio (p ("ratio"));
        comp.setAttack (p ("attack_ms")); comp.setRelease (p ("release_ms"));
        juce::dsp::ProcessContextReplacing<float> ctx (blk);
        comp.process (ctx);
        blk.multiplyBy (juce::Decibels::decibelsToGain (p ("makeup_db")));
    }
};

class GateEffect : public CDEffect
{
public:
    explicit GateEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "threshold_db", "Threshold", -90, 0, -50, "dB" },
        { "ratio", "Ratio", 1, 100, 10, "x", 10 },
        { "attack_ms", "Attack", 0.1f, 50, 1, "ms", 5 },
        { "release_ms", "Release", 5, 1000, 100, "ms", 100 } }, 1.0f) {}
    CDD_EFFECT (GateEffect, "cdGate", "Gate", "gate")
private:
    juce::dsp::NoiseGate<float> gate;
    void prepare (const juce::dsp::ProcessSpec& s) override { gate.prepare (s); }
    void resetState() override { gate.reset(); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        gate.setThreshold (p ("threshold_db")); gate.setRatio (p ("ratio"));
        gate.setAttack (p ("attack_ms")); gate.setRelease (p ("release_ms"));
        juce::dsp::ProcessContextReplacing<float> ctx (blk);
        gate.process (ctx);
    }
};

class ReverbEffect : public CDEffect
{
public:
    explicit ReverbEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "size", "Size", 0, 1, 0.6f, "" },
        { "damping", "Damping", 0, 1, 0.4f, "" },
        { "width", "Width", 0, 1, 1, "" },
        { "predelay_ms", "Pre-delay", 0, 200, 15, "ms", 40 },
        { "lowcut_hz", "Low cut", 20, 1000, 200, "Hz", 200 } }, 0.25f) {}
    CDD_EFFECT (ReverbEffect, "cdReverb", "Reverb", "reverb")
    double tailSeconds() const override { return 0.8 + stored (indexOf ("size")) * 7.0 + stored (indexOf ("predelay_ms")) / 1000.0; }
private:
    juce::dsp::Reverb verb;
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear> pre { 48000 };
    juce::dsp::IIR::Filter<float> hp[2];
    float lastCut = -1;
    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        verb.prepare (s); pre.prepare (s); pre.setMaximumDelayInSamples ((int) (s.sampleRate * 0.25));
        for (auto& h : hp) h.reset();
        lastCut = -1;
    }
    void resetState() override { verb.reset(); pre.reset(); for (auto& h : hp) h.reset(); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        juce::dsp::Reverb::Parameters r;
        r.roomSize = p ("size"); r.damping = p ("damping"); r.width = p ("width");
        r.wetLevel = 1.0f / 3.0f; r.dryLevel = 0.0f;   // all reverb: MIX blends in the dry
        verb.setParameters (r);
        const float cut = p ("lowcut_hz");
        if (cut != lastCut)
        {
            lastCut = cut;
            auto c = juce::dsp::IIR::Coefficients<float>::makeHighPass (sampleRate, cut);
            for (auto& h : hp) *h.coefficients = *c;
        }
        pre.setDelay ((float) (p ("predelay_ms") * sampleRate / 1000.0));
        for (size_t ch = 0; ch < blk.getNumChannels(); ++ch)
        {
            auto* d = blk.getChannelPointer (ch);
            for (size_t i = 0; i < blk.getNumSamples(); ++i)
            {
                pre.pushSample ((int) ch, hp[ch].processSample (d[i]));
                d[i] = pre.popSample ((int) ch);
            }
        }
        juce::dsp::ProcessContextReplacing<float> ctx (blk);
        verb.process (ctx);
    }
};

class DelayEffect : public CDEffect
{
public:
    explicit DelayEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "time_ms", "Time", 1, 2000, 375, "ms", 300 },
        { "feedback", "Feedback", 0, 0.95f, 0.35f, "" },
        { "tone_hz", "Tone", 1000, 20000, 6000, "Hz", 5000 },
        { "pingpong", "Ping-pong", 0, 1, 0, "" } }, 0.25f) {}
    CDD_EFFECT (DelayEffect, "cdDelay", "Delay", "delay")
    double tailSeconds() const override
    {
        const double t = stored (indexOf ("time_ms")) / 1000.0, fb = juce::jmax (0.01f, stored (indexOf ("feedback")));
        return juce::jmin (15.0, t * (1.0 + std::log (0.001) / std::log (fb)));
    }
private:
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear> line { 192000 };
    juce::dsp::IIR::Filter<float> lp[2];
    float lastTone = -1;
    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        line.prepare (s); line.setMaximumDelayInSamples ((int) (s.sampleRate * 2.1));
        for (auto& f : lp) f.reset();
        lastTone = -1;
    }
    void resetState() override { line.reset(); for (auto& f : lp) f.reset(); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const float tone = p ("tone_hz");
        if (tone != lastTone)
        {
            lastTone = tone;
            auto c = juce::dsp::IIR::Coefficients<float>::makeLowPass (sampleRate, juce::jmin ((double) tone, sampleRate * 0.45));
            for (auto& f : lp) *f.coefficients = *c;
        }
        line.setDelay ((float) (p ("time_ms") * sampleRate / 1000.0));
        const float fb = p ("feedback");
        const bool ping = p ("pingpong") >= 0.5f && blk.getNumChannels() == 2;
        auto* l = blk.getChannelPointer (0);
        auto* r = blk.getNumChannels() > 1 ? blk.getChannelPointer (1) : nullptr;
        for (size_t i = 0; i < blk.getNumSamples(); ++i)
        {
            const float dl = line.popSample (0), dr = r ? line.popSample (1) : 0.0f;
            const float inL = l[i], inR = r ? r[i] : 0.0f;
            if (ping)
            {   // the echoes bounce side to side
                line.pushSample (0, lp[0].processSample (0.5f * (inL + inR) + dr * fb));
                line.pushSample (1, lp[1].processSample (dl * fb));
            }
            else
            {
                line.pushSample (0, lp[0].processSample (inL + dl * fb));
                if (r) line.pushSample (1, lp[1].processSample (inR + dr * fb));
            }
            l[i] = dl;
            if (r) r[i] = dr;
        }
    }
};

/** Chorus and flanger share the modulated delay; they differ in their ranges. */
class ModEffect : public CDEffect
{
public:
    ModEffect (te::PluginCreationInfo i, std::vector<ParamDef> d, float mix) : CDEffect (i, std::move (d), mix) {}
protected:
    juce::dsp::Chorus<float> mod;
    void prepare (const juce::dsp::ProcessSpec& s) override { mod.prepare (s); }
    void resetState() override { mod.reset(); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        mod.setRate (p ("rate_hz")); mod.setDepth (p ("depth"));
        mod.setCentreDelay (p ("delay_ms")); mod.setFeedback (p ("feedback")); mod.setMix (1.0f);
        juce::dsp::ProcessContextReplacing<float> ctx (blk);
        mod.process (ctx);
    }
};
class ChorusEffect : public ModEffect
{
public:
    explicit ChorusEffect (te::PluginCreationInfo i) : ModEffect (i, {
        { "rate_hz", "Rate", 0.05f, 5, 0.8f, "Hz", 1 },
        { "depth", "Depth", 0, 1, 0.4f, "" },
        { "delay_ms", "Delay", 5, 30, 12, "ms" },
        { "feedback", "Feedback", -0.9f, 0.9f, 0, "" } }, 0.5f) {}
    CDD_EFFECT (ChorusEffect, "cdChorus", "Chorus", "chorus")
};
class FlangerEffect : public ModEffect
{
public:
    explicit FlangerEffect (te::PluginCreationInfo i) : ModEffect (i, {
        { "rate_hz", "Rate", 0.02f, 5, 0.25f, "Hz", 0.5f },
        { "depth", "Depth", 0, 1, 0.7f, "" },
        { "delay_ms", "Delay", 1, 8, 2.5f, "ms" },
        { "feedback", "Feedback", -0.95f, 0.95f, 0.5f, "" } }, 0.5f) {}
    CDD_EFFECT (FlangerEffect, "cdFlanger", "Flanger", "flanger")
};

class PhaserEffect : public CDEffect
{
public:
    explicit PhaserEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "rate_hz", "Rate", 0.02f, 5, 0.4f, "Hz", 0.8f },
        { "depth", "Depth", 0, 1, 0.7f, "" },
        { "centre_hz", "Centre", 100, 5000, 1000, "Hz", 900 },
        { "feedback", "Feedback", -0.95f, 0.95f, 0.5f, "" } }, 0.5f) {}
    CDD_EFFECT (PhaserEffect, "cdPhaser", "Phaser", "phaser")
private:
    juce::dsp::Phaser<float> ph;
    void prepare (const juce::dsp::ProcessSpec& s) override { ph.prepare (s); }
    void resetState() override { ph.reset(); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        ph.setRate (p ("rate_hz")); ph.setDepth (p ("depth")); ph.setCentreFrequency (p ("centre_hz"));
        ph.setFeedback (p ("feedback")); ph.setMix (1.0f);
        juce::dsp::ProcessContextReplacing<float> ctx (blk);
        ph.process (ctx);
    }
};

/** The input trim: the first thing on every track. Claude sets it so each stem reaches its chain at the same
    healthy level (gain staging), so compressors and the other level-driven effects respond as they're set. */
class TrimEffect : public CDEffect
{
public:
    explicit TrimEffect (te::PluginCreationInfo i) : CDEffect (i, { { "gain_db", "Trim", -24, 24, 0, "dB" } }, 1.0f) {}
    CDD_EFFECT (TrimEffect, "cdTrim", "Input Trim", "trim")
private:
    float g = 1.0f;
    void prepare (const juce::dsp::ProcessSpec&) override { g = juce::Decibels::decibelsToGain (p ("gain_db")); }
    void resetState() override {}
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const float to = juce::Decibels::decibelsToGain (p ("gain_db"));
        const int n = (int) blk.getNumSamples();
        const float step = (to - g) / (float) juce::jmax (1, n);   // a change glides over one block, no click
        for (size_t ch = 0; ch < blk.getNumChannels(); ++ch)
        {
            auto* d = blk.getChannelPointer (ch);
            float gg = g;
            for (int i = 0; i < n; ++i) { gg += step; d[i] *= gg; }
        }
        g = to;
    }
};

class SaturationEffect : public CDEffect
{
public:
    explicit SaturationEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "drive_db", "Drive", 0, 36, 12, "dB" },
        { "tone_hz", "Tone", 1000, 20000, 12000, "Hz", 6000 },
        { "output_db", "Output", -24, 6, -6, "dB" } }, 1.0f) {}
    CDD_EFFECT (SaturationEffect, "cdSaturation", "Saturation", "saturation")
private:
    juce::dsp::IIR::Filter<float> lp[2];
    float lastTone = -1;
    void prepare (const juce::dsp::ProcessSpec&) override { for (auto& f : lp) f.reset(); lastTone = -1; }
    void resetState() override { for (auto& f : lp) f.reset(); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const float tone = p ("tone_hz");
        if (tone != lastTone)
        {
            lastTone = tone;
            auto c = juce::dsp::IIR::Coefficients<float>::makeLowPass (sampleRate, juce::jmin ((double) tone, sampleRate * 0.45));
            for (auto& f : lp) *f.coefficients = *c;
        }
        const float drive = juce::Decibels::decibelsToGain (p ("drive_db")), out = juce::Decibels::decibelsToGain (p ("output_db"));
        for (size_t ch = 0; ch < blk.getNumChannels(); ++ch)
        {
            auto* d = blk.getChannelPointer (ch);
            for (size_t i = 0; i < blk.getNumSamples(); ++i)
                d[i] = lp[ch].processSample (std::tanh (d[i] * drive)) * out;
        }
    }
};

//==============================================================================
/** A dynamic EQ: cuts up to two bands only while they're busy. With a key track (the vocal), it listens there,
    so a guitar makes room for the vocal exactly when the vocal is singing and gives it back in between. */
class DynamicEqEffect : public CDEffect
{
public:
    explicit DynamicEqEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "band1_hz", "Band 1 freq", 100, 12000, 2500, "Hz", 1500 },
        { "band1_db", "Band 1 cut (most)", 0, 12, 4, "dB" },
        { "band1_q", "Band 1 width (Q)", 0.3f, 6, 1.2f, "", 1.2f },
        { "band2_hz", "Band 2 freq", 100, 12000, 1000, "Hz", 1500 },
        { "band2_db", "Band 2 cut (most)", 0, 12, 0, "dB" },
        { "band2_q", "Band 2 width (Q)", 0.3f, 6, 1.0f, "", 1.2f },
        { "threshold_db", "Threshold", -70, 0, -40, "dB" },
        { "attack_ms", "Attack", 0.5f, 100, 5, "ms", 10 },
        { "release_ms", "Release", 10, 1000, 150, "ms", 150 } }, 1.0f) {}
    CDD_EFFECT (DynamicEqEffect, "cdDynamicEq", "Dynamic EQ", "dynamic-eq")
    bool keyed() const override { return true; }
    /** How much each band is cutting right now (dB), for the screen. */
    std::atomic<float> cutNow[2] { 0.0f, 0.0f };
private:
    using F = juce::dsp::IIR::Filter<float>;
    using C = juce::dsp::IIR::Coefficients<float>;
    F detect[2], cut[2][2];
    float env[2] {}, lastHz[2] { -1, -1 }, lastQ[2] {}, lastCut[2] { 99, 99 };
    void prepare (const juce::dsp::ProcessSpec&) override { resetState(); }
    void resetState() override
    {
        for (auto& d : detect) d.reset();
        for (auto& b : cut) for (auto& f : b) f.reset();
        env[0] = env[1] = 0; lastHz[0] = lastHz[1] = -1; lastCut[0] = lastCut[1] = 99;
    }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const float thr = p ("threshold_db");
        const float att = std::exp (-1.0f / (float) (p ("attack_ms") * 0.001 * sampleRate));
        const float rel = std::exp (-1.0f / (float) (p ("release_ms") * 0.001 * sampleRate));
        const int n = (int) blk.getNumSamples(), chans = (int) blk.getNumChannels();
        const char* hz[2] = { "band1_hz", "band2_hz" }; const char* db[2] = { "band1_db", "band2_db" }; const char* qs[2] = { "band1_q", "band2_q" };
        for (int b = 0; b < 2; ++b)
        {
            const float depth = p (db[b]);
            const float f = (float) juce::jmin ((double) p (hz[b]), sampleRate * 0.45), q = p (qs[b]);
            if (f != lastHz[b] || q != lastQ[b])
            {
                lastHz[b] = f; lastQ[b] = q;
                *detect[b].coefficients = *C::makeBandPass (sampleRate, f, q);
                lastCut[b] = 99;
            }
            if (depth <= 0.01f) { cutNow[b] = 0; continue; }
            for (int pos = 0; pos < n; pos += 32)
            {
                const int len = juce::jmin (32, n - pos);
                for (int i = 0; i < len; ++i)
                {   // what the key (or this track itself) has in the band
                    float x = keyData != nullptr ? keyData[pos + i] : blk.getSample (0, pos + i) * (chans > 1 ? 0.5f : 1.0f)
                                                                       + (chans > 1 ? blk.getSample (1, pos + i) * 0.5f : 0.0f);
                    x = std::abs (detect[b].processSample (x));
                    env[b] = x > env[b] ? att * env[b] + (1 - att) * x : rel * env[b] + (1 - rel) * x;
                }
                const float level = juce::Decibels::gainToDecibels (env[b] * 1.414f, -120.0f);
                const float c = juce::jlimit (0.0f, depth, (level - thr) * 0.5f);   // 2:1 above the threshold, at most the depth
                cutNow[b] = c;
                if (std::abs (c - lastCut[b]) > 0.05f)
                {
                    lastCut[b] = c;
                    auto co = C::makePeakFilter (sampleRate, f, q, juce::Decibels::decibelsToGain (-c));
                    for (auto& fl : cut[b]) *fl.coefficients = *co;
                }
                for (int ch = 0; ch < chans; ++ch)
                {
                    auto* d = blk.getChannelPointer ((size_t) ch) + pos;
                    for (int i = 0; i < len; ++i) d[i] = cut[b][ch].processSample (d[i]);
                }
            }
        }
    }
};

/** A ducker: turns this track's low end down while the key track hits (the bass under the kick), so they don't fight. */
class DuckerEffect : public CDEffect
{
public:
    explicit DuckerEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "depth_db", "Depth", 0, 24, 6, "dB" },
        { "crossover_hz", "Below", 40, 20000, 150, "Hz", 300 },
        { "threshold_db", "Threshold", -60, 0, -30, "dB" },
        { "attack_ms", "Attack", 0.1f, 50, 1, "ms", 5 },
        { "release_ms", "Release", 10, 500, 90, "ms", 90 } }, 1.0f) {}
    CDD_EFFECT (DuckerEffect, "cdDucker", "Ducker", "ducker")
    bool keyed() const override { return true; }
    std::atomic<float> duckNow { 0.0f };
private:
    // the low end comes down with a low shelf that moves with the key: no phase trouble from splitting the sound
    juce::dsp::IIR::Filter<float> shelf[2];
    float env = 0, lastDuck = -1, lastHz = -1, gainNow = 1;
    void prepare (const juce::dsp::ProcessSpec&) override { resetState(); }
    void resetState() override { for (auto& f : shelf) f.reset(); env = 0; lastDuck = -1; lastHz = -1; gainNow = 1; }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        if (keyData == nullptr) { duckNow = 0; return; }   // nothing to listen to: the track goes through as it is
        const float hz = p ("crossover_hz");
        const bool whole = hz >= 19000.0f;
        const float thr = p ("threshold_db"), depth = p ("depth_db");
        const float att = std::exp (-1.0f / (float) (p ("attack_ms") * 0.001 * sampleRate));
        const float rel = std::exp (-1.0f / (float) (p ("release_ms") * 0.001 * sampleRate));
        const int n = (int) blk.getNumSamples(), chans = (int) blk.getNumChannels();
        for (int pos = 0; pos < n; pos += 16)
        {
            const int len = juce::jmin (16, n - pos);
            for (int i = 0; i < len; ++i)
            {
                const float x = std::abs (keyData[pos + i]);
                env = x > env ? att * env + (1 - att) * x : rel * env + (1 - rel) * x;
            }
            const float level = juce::Decibels::gainToDecibels (env, -120.0f);
            const float duck = depth * juce::jlimit (0.0f, 1.0f, (level - thr) / 6.0f);
            duckNow = duck;
            if (whole)
            {
                const float g = juce::Decibels::decibelsToGain (-duck);
                for (int ch = 0; ch < chans; ++ch)
                {
                    auto* d = blk.getChannelPointer ((size_t) ch) + pos;
                    for (int i = 0; i < len; ++i) { const float gi = gainNow + (g - gainNow) * (float) (i + 1) / (float) len; d[i] *= gi; }
                }
                gainNow = g;
                continue;
            }
            if (std::abs (duck - lastDuck) > 0.1f || hz != lastHz)
            {
                lastDuck = duck; lastHz = hz;
                auto c = juce::dsp::IIR::Coefficients<float>::makeLowShelf (sampleRate, juce::jmin ((double) hz, sampleRate * 0.45), 0.71f,
                                                                            juce::Decibels::decibelsToGain (-duck));
                for (auto& f : shelf) *f.coefficients = *c;
            }
            for (int ch = 0; ch < chans; ++ch)
            {
                auto* d = blk.getChannelPointer ((size_t) ch) + pos;
                for (int i = 0; i < len; ++i) d[i] = shelf[ch].processSample (d[i]);
            }
        }
    }
};

//==============================================================================
/** A de-esser: turns down the "s" and "t" range only while one is happening. It compares that range with the
    rest of the voice, so quiet and loud lines are treated the same. LISTEN plays only what it takes out. */
class DeEsserEffect : public CDEffect
{
public:
    explicit DeEsserEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "freq_hz", "From", 3000, 12000, 5500, "Hz", 6000 },
        { "amount_db", "Most cut", 0, 18, 8, "dB" },
        { "threshold_db", "Sensitivity", -30, 10, -10, "dB" },
        { "release_ms", "Release", 10, 300, 60, "ms", 60 },
        { "listen", "Listen", 0, 1, 0, "" } }, 1.0f) {}
    CDD_EFFECT (DeEsserEffect, "cdDeEsser", "De-esser", "de-esser")
    std::atomic<float> cutNow { 0.0f };
private:
    using C = juce::dsp::IIR::Coefficients<float>;
    juce::dsp::IIR::Filter<float> detect, shelf[2];
    float envS = 0, envF = 0, lastCut = -1, lastHz = -1;
    juce::AudioBuffer<float> orig;
    void prepare (const juce::dsp::ProcessSpec& s) override { orig.setSize (2, (int) s.maximumBlockSize); resetState(); }
    void resetState() override { detect.reset(); for (auto& f : shelf) f.reset(); envS = envF = 0; lastCut = lastHz = -1; }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const float hz = (float) juce::jmin ((double) p ("freq_hz"), sampleRate * 0.45);
        if (hz != lastHz) { lastHz = hz; *detect.coefficients = *C::makeHighPass (sampleRate, hz, 0.7f); lastCut = -1; }
        const float thr = p ("threshold_db"), most = p ("amount_db");
        const float att = std::exp (-1.0f / (float) (0.0008 * sampleRate));
        const float rel = std::exp (-1.0f / (float) (p ("release_ms") * 0.001 * sampleRate));
        const bool listen = p ("listen") >= 0.5f;
        const int n = (int) blk.getNumSamples(), chans = (int) blk.getNumChannels();
        if (listen) for (int ch = 0; ch < chans; ++ch) orig.copyFrom (ch, 0, blk.getChannelPointer ((size_t) ch), n);
        for (int pos = 0; pos < n; pos += 16)
        {
            const int len = juce::jmin (16, n - pos);
            for (int i = 0; i < len; ++i)
            {
                const float x = chans > 1 ? 0.5f * (blk.getSample (0, pos + i) + blk.getSample (1, pos + i)) : blk.getSample (0, pos + i);
                const float s = std::abs (detect.processSample (x)), f = std::abs (x);
                envS = s > envS ? att * envS + (1 - att) * s : rel * envS + (1 - rel) * s;
                envF = f > envF ? att * envF + (1 - att) * f : rel * envF + (1 - rel) * f;
            }
            // how loud the "s" range is against the whole voice; silence never triggers it
            const float ratio = envF > 1.0e-4f ? juce::Decibels::gainToDecibels (envS / envF) : -100.0f;
            const float cut = juce::jlimit (0.0f, most, ratio - thr);
            cutNow = cut;
            if (std::abs (cut - lastCut) > 0.1f)
            {
                lastCut = cut;
                auto c = C::makeHighShelf (sampleRate, hz, 0.71f, juce::Decibels::decibelsToGain (-cut));
                for (auto& f : shelf) *f.coefficients = *c;
            }
            for (int ch = 0; ch < chans; ++ch)
            {
                auto* d = blk.getChannelPointer ((size_t) ch) + pos;
                for (int i = 0; i < len; ++i) d[i] = shelf[ch].processSample (d[i]);
            }
        }
        if (listen)   // only what was taken out
            for (int ch = 0; ch < chans; ++ch)
            {
                auto* d = blk.getChannelPointer ((size_t) ch);
                auto* o = orig.getReadPointer (ch);
                for (int i = 0; i < n; ++i) d[i] = o[i] - d[i];
            }
    }
};

/** A resonance suppressor: watches the whole spectrum and briefly cuts any narrow peak that sticks out above
    its neighbours (harsh guitar fizz, a ringing room note, a honky vocal), wherever it is, then lets go. */
class ResonanceEffect : public CDEffect
{
public:
    explicit ResonanceEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "depth_db", "Most cut", 0, 12, 5, "dB" },
        { "sensitivity_db", "Sticks out by", 2, 15, 6, "dB" },
        { "sharpness", "Sharpness (Q)", 1, 16, 6, "", 5 },
        { "speed_ms", "Speed", 10, 500, 80, "ms", 80 },
        { "low_hz", "From", 80, 4000, 200, "Hz", 400 },
        { "high_hz", "To", 1000, 18000, 12000, "Hz", 6000 } }, 1.0f) {}
    CDD_EFFECT (ResonanceEffect, "cdResonance", "Resonance Suppressor", "resonance")
    static constexpr int slots = 8;
    /** The peaks it's holding down right now (Hz, dB cut), for the screen. */
    std::atomic<float> slotHz[slots] {}, slotCut[slots] {};
private:
    static constexpr int fftOrder = 11, fftSize = 1 << fftOrder, hop = 512;
    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { (size_t) fftSize, juce::dsp::WindowingFunction<float>::hann };
    std::vector<float> ring = std::vector<float> ((size_t) fftSize, 0.0f), work = std::vector<float> ((size_t) fftSize * 2, 0.0f);
    std::vector<float> mag = std::vector<float> ((size_t) fftSize / 2, 0.0f), avgPow = std::vector<float> ((size_t) fftSize / 2, 0.0f), smooth = std::vector<float> ((size_t) fftSize / 2, 0.0f);
    int ringPos = 0, sinceHop = 0;
    struct Slot { float hz = 0, target = 0, cut = 0, lastCut = -1, lastHz = -1, lastQ = -1; juce::dsp::IIR::Filter<float> f[2]; };
    Slot slot[slots];
    void prepare (const juce::dsp::ProcessSpec&) override { resetState(); }
    void resetState() override
    {
        std::fill (ring.begin(), ring.end(), 0.0f); std::fill (avgPow.begin(), avgPow.end(), 0.0f); ringPos = sinceHop = 0;
        for (auto& s : slot) { s = Slot(); }
    }
    void analyse()
    {
        for (int i = 0; i < fftSize; ++i) work[(size_t) i] = ring[(size_t) ((ringPos + i) % fftSize)];
        std::fill (work.begin() + fftSize, work.end(), 0.0f);
        window.multiplyWithWindowingTable (work.data(), (size_t) fftSize);
        fft.performFrequencyOnlyForwardTransform (work.data());
        const int bins = fftSize / 2;
        // averaged over the last few looks, so the natural flicker of noise and cymbals isn't mistaken for a ring
        for (int k = 0; k < bins; ++k)
        {
            const float pw = work[(size_t) k] * work[(size_t) k];
            avgPow[(size_t) k] = avgPow[(size_t) k] * 0.85f + pw * 0.15f;
            mag[(size_t) k] = 10.0f * std::log10 (avgPow[(size_t) k] + 1.0e-18f);
        }
        // the spectrum's general shape: each bin against about a third of an octave around it
        for (int k = 1; k < bins; ++k)
        {
            const int w = juce::jmax (2, k / 8);
            float sum = 0; int cnt = 0;
            for (int j = juce::jmax (1, k - w); j <= juce::jmin (bins - 1, k + w); ++j) { sum += mag[(size_t) j]; ++cnt; }
            smooth[(size_t) k] = sum / (float) cnt;
        }
        const double binHz = sampleRate / fftSize;
        const float lo = p ("low_hz"), hi = juce::jmin (p ("high_hz"), (float) (sampleRate * 0.45));
        const float sens = p ("sensitivity_db"), depth = p ("depth_db");
        const float floorDb = -70.0f;   // nothing to tame in near-silence
        struct Peak { float hz, excess; };
        std::vector<Peak> peaks;
        for (int k = 2; k < bins - 2; ++k)
        {
            const float f = (float) (k * binHz);
            if (f < lo || f > hi) continue;
            const float e = mag[(size_t) k] - smooth[(size_t) k];
            if (e > sens && mag[(size_t) k] > floorDb && mag[(size_t) k] >= mag[(size_t) k - 1] && mag[(size_t) k] >= mag[(size_t) k + 1])
                peaks.push_back ({ f, e });
        }
        std::sort (peaks.begin(), peaks.end(), [] (const Peak& a, const Peak& b) { return a.excess > b.excess; });
        if ((int) peaks.size() > slots) peaks.resize (slots);
        bool used[slots] {};
        for (auto& pk : peaks)
        {   // the slot already near this frequency, else a free one
            int best = -1; float bestD = 1.0e9f;
            for (int s = 0; s < slots; ++s)
                if (! used[s] && slot[s].target > 0 && std::abs (std::log2 (slot[s].hz / pk.hz)) < 0.15f && std::abs (slot[s].hz - pk.hz) < bestD)
                { best = s; bestD = std::abs (slot[s].hz - pk.hz); }
            if (best < 0) for (int s = 0; s < slots && best < 0; ++s) if (! used[s] && slot[s].cut < 0.05f) best = s;
            if (best < 0) continue;
            used[best] = true;
            slot[best].hz = pk.hz;
            slot[best].target = juce::jmin (depth, (pk.excess - sens) * 0.8f + 1.0f);
        }
        for (int s = 0; s < slots; ++s) if (! used[s]) slot[s].target = 0;
    }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const int n = (int) blk.getNumSamples(), chans = (int) blk.getNumChannels();
        const float q = p ("sharpness");
        const float speed = std::exp (-16.0f / (float) (p ("speed_ms") * 0.001 * sampleRate));   // per 16 samples
        for (int pos = 0; pos < n; pos += 16)
        {
            const int len = juce::jmin (16, n - pos);
            for (int i = 0; i < len; ++i)
            {
                ring[(size_t) ringPos] = chans > 1 ? 0.5f * (blk.getSample (0, pos + i) + blk.getSample (1, pos + i)) : blk.getSample (0, pos + i);
                ringPos = (ringPos + 1) % fftSize;
            }
            sinceHop += len;
            if (sinceHop >= hop) { sinceHop = 0; analyse(); }
            for (int s = 0; s < slots; ++s)
            {
                auto& sl = slot[s];
                sl.cut = sl.target + (sl.cut - sl.target) * speed;
                slotHz[s] = sl.hz; slotCut[s] = sl.cut;
                if (sl.cut < 0.05f && sl.target <= 0) continue;
                if (std::abs (sl.cut - sl.lastCut) > 0.1f || sl.hz != sl.lastHz || q != sl.lastQ)
                {
                    sl.lastCut = sl.cut; sl.lastHz = sl.hz; sl.lastQ = q;
                    auto c = juce::dsp::IIR::Coefficients<float>::makePeakFilter (sampleRate, sl.hz, q, juce::Decibels::decibelsToGain (-sl.cut));
                    for (auto& f : sl.f) *f.coefficients = *c;
                }
                for (int ch = 0; ch < chans; ++ch)
                {
                    auto* d = blk.getChannelPointer ((size_t) ch) + pos;
                    for (int i = 0; i < len; ++i) d[i] = sl.f[ch].processSample (d[i]);
                }
            }
        }
    }
};

//==============================================================================
/** Every effect type: what Claude asks for, what the menu shows, and its session type name. */
struct EffectType { const char* kind; const char* display; const char* xml; };
inline const std::vector<EffectType>& effectTypes()
{
    static const std::vector<EffectType> t {
        { "eq", "EQ", EqEffect::xmlTypeName }, { "compressor", "Compressor", CompressorEffect::xmlTypeName },
        { "gate", "Gate", GateEffect::xmlTypeName }, { "saturation", "Saturation", SaturationEffect::xmlTypeName },
        { "reverb", "Reverb", ReverbEffect::xmlTypeName }, { "delay", "Delay", DelayEffect::xmlTypeName },
        { "chorus", "Chorus", ChorusEffect::xmlTypeName }, { "flanger", "Flanger", FlangerEffect::xmlTypeName },
        { "phaser", "Phaser", PhaserEffect::xmlTypeName },
        { "dynamic-eq", "Dynamic EQ", DynamicEqEffect::xmlTypeName }, { "ducker", "Ducker", DuckerEffect::xmlTypeName },
        { "trim", "Input Trim", TrimEffect::xmlTypeName },
        { "de-esser", "De-esser", DeEsserEffect::xmlTypeName }, { "resonance", "Resonance Suppressor", ResonanceEffect::xmlTypeName } };
    return t;
}

inline void registerEffects (te::Engine& e)
{
    auto& pm = e.getPluginManager();
    pm.createBuiltInType<EqEffect>();
    pm.createBuiltInType<CompressorEffect>();
    pm.createBuiltInType<GateEffect>();
    pm.createBuiltInType<SaturationEffect>();
    pm.createBuiltInType<ReverbEffect>();
    pm.createBuiltInType<DelayEffect>();
    pm.createBuiltInType<ChorusEffect>();
    pm.createBuiltInType<FlangerEffect>();
    pm.createBuiltInType<PhaserEffect>();
    pm.createBuiltInType<DynamicEqEffect>();
    pm.createBuiltInType<DuckerEffect>();
    pm.createBuiltInType<DeEsserEffect>();
    pm.createBuiltInType<TrimEffect>();
    pm.createBuiltInType<ResonanceEffect>();
}

//==============================================================================
/** What's on a track. It tells Claude what the track should sound like and what its chain needs. */
inline const juce::StringArray& trackRoles()
{
    static const juce::StringArray r { "Lead Vocal", "Backing Vocal", "Lead Guitar", "Rhythm Guitar", "Acoustic Guitar", "Bass",
                                       "Kick", "Snare", "Toms", "Overheads", "Room", "Drums", "Percussion",
                                       "Keys", "Piano", "Synth", "Strings", "FX", "Other" };
    return r;
}
/** A first guess from the track's name (the user or Claude can change it). */
inline juce::String guessRole (const juce::String& name)
{
    auto n = name.toLowerCase();
    auto has = [&n] (std::initializer_list<const char*> words) { for (auto* w : words) if (n.contains (w)) return true; return false; };
    if (has ({ "kick", "bd " })) return "Kick";
    if (has ({ "snare", "snr" })) return "Snare";
    if (has ({ "tom" })) return "Toms";
    if (has ({ "overhead", "oh ", " oh", "cymbal", "hat" })) return "Overheads";
    if (has ({ "room" })) return "Room";
    if (has ({ "drum", "kit" })) return "Drums";
    if (has ({ "perc", "shaker", "tamb", "clap" })) return "Percussion";
    if (has ({ "bass" })) return "Bass";
    if (has ({ "acoustic", "acc gtr", "ac gtr" })) return "Acoustic Guitar";
    if (has ({ "lead g", "lead gtr", "solo", "ldgtr", "ld gtr" })) return "Lead Guitar";
    if (has ({ "gtr", "guitar", "rhythm", "rhy" })) return "Rhythm Guitar";
    if (has ({ "bv", "backing", "bgv", "harmony", "choir", "dbl", "double" })) return "Backing Vocal";
    if (has ({ "vox", "vocal", "voc", "lead", "sing" })) return "Lead Vocal";
    if (has ({ "piano" })) return "Piano";
    if (has ({ "key", "organ", "rhodes" })) return "Keys";
    if (has ({ "synth", "pad", "lead syn" })) return "Synth";
    if (has ({ "string", "violin", "cello" })) return "Strings";
    if (has ({ "fx", "sfx", "riser", "noise" })) return "FX";
    return "Other";
}
} // namespace cdd

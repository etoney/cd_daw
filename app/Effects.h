#pragma once
// The DAW's own effects: separate units for a track's chain. Every one has a MIX knob (0 = dry, 1 = all effect),
// so parallel tracks are never needed, and every setting has a plain name Claude can set.
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <tracktion_engine/tracktion_engine.h>
#include "CutthroatEngine.h"
#include "DominatrixEngine.h"
#include "FlatlinerEngine.h"
#include "DeadAirEngine.h"
#include "CompressorEngine.h"
#include "SaturationEngine.h"
#include "EqDesign.h"
#include "afterlife/AfterlifeEngine.h"

namespace cdd
{
/** Where it is, for finding a hang on a build machine (the tests switch it on). */
inline std::atomic<bool>& traceOn() { static std::atomic<bool> on { false }; return on; }
inline void trace (const juce::String& what)
{
    if (traceOn().load()) { std::fprintf (stderr, "  [trace %u] %s\n", juce::Time::getMillisecondCounter(), what.toRawUTF8()); std::fflush (stderr); }
}

namespace te = tracktion;

/** Set while a mix or a track is being rendered to a file: effects that need a moment to read the take first do it
    before the render starts, so a render never depends on timing. */
inline std::atomic<int>& offlineRenders() { static std::atomic<int> n { 0 }; return n; }
struct OfflineRender { OfflineRender() { ++offlineRenders(); } ~OfflineRender() { --offlineRenders(); } };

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
                               [unit] (float v) { if (unit == "key") { static const char* k[] { "Song", "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
                                                                        return juce::String (k[juce::jlimit (0, 12, juce::roundToInt (v))]); }
                                                  if (unit == "voices") return juce::String (juce::roundToInt (v)) + " voices";
                                                  return unit == "%" ? juce::String (juce::roundToInt (v * 100)) + "%"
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
    /** By its exact name, without building a string: what the audio thread uses. */
    int indexOf (const char* id) const
    {
        for (size_t i = 0; i < paramDefs.size(); ++i) if (std::strcmp (id, paramDefs[i].id) == 0) return (int) i;
        return indexOf (juce::String (id));   // another case: the slow way (never from the audio thread's own names)
    }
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
    /** For a moment (an export trying settings), outside the undo history. */
    void setQuietly (int i, float v)
    {
        auto& d = paramDefs[(size_t) i];
        v = juce::jlimit (d.min, d.max, v);
        state.setProperty (juce::Identifier (d.id), v, nullptr);
        params[(size_t) i]->setParameter (v, juce::dontSendNotification);
    }
    void setOnQuietly (bool on) { state.setProperty (te::IDs::enabled, on, nullptr); }
    /** Put aside for a moment by a stage (MASTER working on a stand-in, the passes measuring without the section
        moves), and back again. Marked, so a session that was closed in between gets it back when it opens. */
    void setAside (bool aside)
    {
        state.setProperty (te::IDs::enabled, ! aside, nullptr);
        if (aside) state.setProperty ("cdAside", true, nullptr); else state.removeProperty ("cdAside", nullptr);
    }
    bool isAside() const { return (bool) state.getProperty ("cdAside", false); }
    /** After an undo or redo: the engine hears what's stored. */
    void syncFromState()
    {
        for (size_t i = 0; i < params.size(); ++i) params[i]->setParameter (values[i]->get(), juce::dontSendNotification);
        readSections();
    }

    //==============================================================================
    // A section effect works on part of the track only: only the sound inside its ranges (seconds on the timeline)
    // feeds it, so a reverb or echo on one phrase rings out after it, and anything else (EQ, a level change...)
    // applies just there. Kept in the session as "start-end;start-end". No ranges: the whole track, as usual.
    static inline const juce::Identifier sectionId { "cdSection" };
    std::vector<juce::Range<double>> sections() const
    {
        std::vector<juce::Range<double>> out;
        for (auto& part : juce::StringArray::fromTokens (state.getProperty (sectionId).toString(), ";", ""))
        {
            const double a = part.upToFirstOccurrenceOf ("-", false, false).getDoubleValue(), b = part.fromFirstOccurrenceOf ("-", false, false).getDoubleValue();
            if (b > a) out.push_back ({ a, b });
        }
        return out;
    }
    void setSections (const std::vector<juce::Range<double>>& r)
    {
        juce::StringArray parts;
        for (auto& x : r) parts.add (juce::String (x.getStart(), 3) + "-" + juce::String (x.getEnd(), 3));
        if (parts.isEmpty()) state.removeProperty (sectionId, getUndoManager());
        else state.setProperty (sectionId, parts.joinIntoString (";"), getUndoManager());
        readSections();
    }
    bool isSectionEffect() const { return state.hasProperty (sectionId); }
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
    /** The song moved later or earlier on the timeline (a lead-in): effects that keep times of their own move them too. */
    virtual void shiftTimes (double) {}
    /** Samples the effect's output lags its input (the engine lines every track up for it). */
    virtual int latencySamples() const { return 0; }
    double getLatencySeconds() override { return sampleRate > 0 ? latencySamples() / sampleRate : 0.0; }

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
        for (auto& r : dryRing) r.assign ((size_t) juce::jmax (1, latencySamples()), 0.0f);
        ringPos = 0;
        gateBuf.setSize (1, maxBlock, false, false, true);
        readSections();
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
        const int nSec = numSections.load();
        for (int pos = 0; pos < n; pos += maxBlock)
        {
            const int len = juce::jmin (maxBlock, n - pos);
            // MIX at 100% on the whole track: all effect, so the dry sound isn't kept or blended
            const float mixWanted = get ((int) paramDefs.size() - 1);   // mix is always the last setting
            const bool allEffect = nSec == 0 && mixWanted >= 0.9999f && ! mixSmoothed.isSmoothing() && mixSmoothed.getCurrentValue() >= 0.9999f;
            if (! allEffect) for (int c = 0; c < chans; ++c) dry.copyFrom (c, 0, b, c, start + pos, len);
            float* gate = nullptr;
            if (nSec > 0)
            {   // a section effect: its input is the sound inside its ranges only (10 ms fades in and out)
                gate = gateBuf.getWritePointer (0);
                const double t0 = fc.editTime.getStart().inSeconds() + pos / sampleRate, ramp = 0.01;
                for (int i = 0; i < len; ++i)
                {
                    const double t = t0 + i / sampleRate;
                    float g = 0.0f;
                    for (int k = 0; k < nSec; ++k)
                    {
                        const double a = secStart[(size_t) k], e = secEnd[(size_t) k];
                        if (t <= a - ramp || t >= e + ramp) continue;
                        g = juce::jmax (g, (float) juce::jlimit (0.0, 1.0, juce::jmin ((t - (a - ramp)) / ramp, ((e + ramp) - t) / ramp)));
                    }
                    gate[i] = g;
                }
                for (int c = 0; c < chans; ++c) juce::FloatVectorOperations::multiply (b.getWritePointer (c, start + pos), gate, len);
            }
            keyData = (keyed() && b.getNumChannels() > 2 && getSidechainSourceID().isValid()) ? b.getReadPointer (2, start + pos) : nullptr;
            blockTime = fc.editTime.getStart().inSeconds() + pos / sampleRate;   // where on the timeline this block starts
            juce::dsp::AudioBlock<float> block (b.getArrayOfWritePointers(), (size_t) chans, (size_t) (start + pos), (size_t) len);
            // rendering to a file: nobody's watching the panel's meters
            const bool metered = offlineRenders().load (std::memory_order_relaxed) == 0;
            const double msIn = metered ? meanSquare (b, chans, start + pos, len) : 0.0;
            process (block);
            if (metered)
            {   // what goes in and comes out (before MIX), for the chain panel: about 300 ms of memory
                const double msOut = meanSquare (b, chans, start + pos, len);
                const float k = (float) (1.0 - std::exp (-len / (0.3 * sampleRate)));
                levelIn.store (levelIn.load (std::memory_order_relaxed) + k * ((float) msIn - levelIn.load (std::memory_order_relaxed)), std::memory_order_relaxed);
                levelOut.store (levelOut.load (std::memory_order_relaxed) + k * ((float) msOut - levelOut.load (std::memory_order_relaxed)), std::memory_order_relaxed);
            }
            if (allEffect) { dryStale = true; continue; }
            mixSmoothed.setTargetValue (mixWanted);
            const int lat = latencySamples();
            if (dryStale) { dryStale = false; for (auto& r : dryRing) std::fill (r.begin(), r.end(), 0.0f); }   // the dry sound wasn't being kept
            for (int i = 0; i < len; ++i)
            {
                const float m = mixSmoothed.getNextValue();
                for (int c = 0; c < chans; ++c)
                {
                    auto* w = b.getWritePointer (c, start + pos);
                    float d = dry.getSample (c, i);
                    if (lat > 0 && (int) dryRing[c].size() == lat)   // the dry sound waits as long as the effect does
                    {
                        const float delayed = dryRing[c][(size_t) ringPos];
                        dryRing[c][(size_t) ringPos] = d;
                        d = delayed;
                    }
                    // outside a section the dry sound passes untouched and the effect adds only what's still ringing
                    w[i] = gate != nullptr ? d * (1.0f - m * gate[i]) + w[i] * m : d * (1.0f - m) + w[i] * m;
                }
                if (lat > 0) ringPos = (ringPos + 1) % lat;
            }
        }
        te::sanitiseValues (b, start, n, 64.0f);   // only a runaway (+36 dBFS) is stopped: a hot track with a big boost isn't clipped
    }

    /** The level going in and coming out of the effect (before MIX), dBFS RMS over about 300 ms; -100 when silent. */
    float inDb() const  { return 10.0f * std::log10 (levelIn.load (std::memory_order_relaxed) + 1.0e-10f); }
    float outDb() const { return 10.0f * std::log10 (levelOut.load (std::memory_order_relaxed) + 1.0e-10f); }

    void restorePluginStateFromValueTree (const juce::ValueTree& v) override
    {
        for (auto& d : paramDefs)
            if (v.hasProperty (d.id)) state.setProperty (d.id, v[d.id], nullptr);
        if (v.hasProperty (sectionId)) state.setProperty (sectionId, v[sectionId], nullptr);
        syncFromState();
    }

protected:
    std::atomic<float> levelIn { 0.0f }, levelOut { 0.0f };
    static double meanSquare (const juce::AudioBuffer<float>& b, int chans, int start, int len)
    {
        double sum = 0;
        for (int c = 0; c < chans; ++c) { auto* d = b.getReadPointer (c, start); for (int i = 0; i < len; ++i) sum += (double) d[i] * d[i]; }
        return sum / juce::jmax (1, chans * len);
    }
    virtual void prepare (const juce::dsp::ProcessSpec&) = 0;
    virtual void process (juce::dsp::AudioBlock<float>&) = 0;
    virtual void resetState() {}
    float p (const char* id) const { return get (indexOf (id)); }

    std::vector<float> dryRing[2];
    int ringPos = 0;
    bool dryStale = false;
    // the section ranges, read on the message thread (load, undo, change) for the audio thread
    static constexpr int maxSections = 32;
    std::array<double, maxSections> secStart {}, secEnd {};
    std::atomic<int> numSections { 0 };
    juce::AudioBuffer<float> gateBuf;
    void readSections()
    {
        auto r = sections();
        numSections = 0;
        const int n = juce::jmin ((int) r.size(), maxSections);
        for (int k = 0; k < n; ++k) { secStart[(size_t) k] = r[(size_t) k].getStart(); secEnd[(size_t) k] = r[(size_t) k].getEnd(); }
        numSections = n;
    }
    const float* keyData = nullptr;   // the key track's sound for this block (keyed effects; null: no key)
    double blockTime = 0;             // the timeline time (seconds) of the block being processed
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
        { "character", "Character", 0, 2, 0, eqd::characterChoices() },
        { "highpass_hz", "High-pass", 20, 1000, 20, "Hz", 120 },
        { "low_hz", "Low freq", 40, 500, 120, "Hz", 140 },
        { "low_db", "Low", -18, 18, 0, "dB" },
        { "mid1_hz", "Mid 1 freq", 100, 8000, 500, "Hz", 900 },
        { "mid1_db", "Mid 1", -18, 18, 0, "dB" },
        { "mid1_q", "Mid 1 width (Q)", 0.3f, 8, 1, "", 1.2f },
        { "mid2_hz", "Mid 2 freq", 500, 16000, 3000, "Hz", 3000 },
        { "mid2_db", "Mid 2", -18, 18, 0, "dB" },
        { "mid2_q", "Mid 2 width (Q)", 0.3f, 8, 1, "", 1.2f },
        { "mid3_hz", "Mid 3 freq", 40, 16000, 250, "Hz", 900 },
        { "mid3_db", "Mid 3", -18, 18, 0, "dB" },
        { "mid3_q", "Mid 3 width (Q)", 0.3f, 16, 4, "", 2.0f },
        { "mid4_hz", "Mid 4 freq", 40, 16000, 5000, "Hz", 3000 },
        { "mid4_db", "Mid 4", -18, 18, 0, "dB" },
        { "mid4_q", "Mid 4 width (Q)", 0.3f, 16, 4, "", 2.0f },
        { "high_hz", "High freq", 2000, 16000, 8000, "Hz", 6000 },
        { "high_db", "High", -18, 18, 0, "dB" },
        { "lowpass_hz", "Low-pass", 1000, 20000, 20000, "Hz", 8000 } }, 1.0f)
    {   // opened from a session saved before the characters: its settings are there but no character (it stays Clean)
        if (! state.hasProperty ("character") && state.getNumProperties() > 3)
            for (auto* id : { "low_db", "mid1_db", "mid2_db", "high_db", "highpass_hz", "mid1_hz", "low_hz" })
                if (state.hasProperty (id)) { state.setProperty (beforeCharId, true, nullptr); break; }
    }
    CDD_EFFECT (EqEffect, "cdEq", "EQ", "eq")
    static inline const juce::Identifier beforeCharId { "cdBeforeCharacters" };
    bool fromBeforeCharacters() const { return (bool) state.getProperty (beforeCharId, false) && juce::roundToInt (p ("character")) == eqd::clean; }
    void characterChosen() { state.removeProperty (beforeCharId, nullptr); }
private:
    using F = juce::dsp::IIR::Filter<float>;
    using C = juce::dsp::IIR::Coefficients<float>;
    static constexpr int bands = 8;
    static constexpr int nv = 19;
    eqd::Biquad f[bands];   // 64-bit: a low cut at 20 Hz stays exact at any sample rate
    float last[nv] {};
    bool used[bands] {};
    void prepare (const juce::dsp::ProcessSpec&) override { for (auto& b : f) b.reset(); std::fill (std::begin (last), std::end (last), -1.0f); }
    void resetState() override { for (auto& b : f) b.reset(); }
public:
    /** Band b's filter (0 high-pass, 1 low shelf, 2-5 bells, 6 high shelf, 7 low-pass) for settings v, in its character. */
    static C::Ptr band (int b, const float* v, double sr)
    {
        const auto c = bandNumbers (b, v, sr);
        return new C ((float) c[0], (float) c[1], (float) c[2], 1.0f, (float) c[3], (float) c[4]);
    }
    /** The same filter as its numbers (b0, b1, b2, a1, a2), in 64-bit: what the sound goes through. */
    static std::array<double, 5> bandNumbers (int b, const float* v, double sr)
    {
        const int ch = juce::jlimit (0, 2, juce::roundToInt (v[0]));
        const double nyq = sr * 0.499;
        auto hz = [nyq] (float x) { return juce::jmin ((double) x, nyq); };
        auto g = [] (float db) { return (double) juce::Decibels::decibelsToGain (db); };
        switch (b)
        {
            case 0: return eqd::design (eqd::highPass, sr, hz (v[1]), 0.7071, 1.0);
            case 1: return eqd::design (eqd::lowShelf, sr, hz (v[2]), eqd::characterQ (ch, eqd::lowShelf, 0.71, v[3]), g (v[3]));
            case 6: return eqd::design (eqd::highShelf, sr, hz (v[16]), eqd::characterQ (ch, eqd::highShelf, 0.71, v[17]), g (v[17]));
            case 7: return eqd::design (eqd::lowPass, sr, hz (v[18]), 0.7071, 1.0);
            default:
            {
                const int k = 4 + (b - 2) * 3;   // mid1 at v[4..6], mid2 at v[7..9], ...
                return eqd::design (eqd::bell, sr, hz (v[k]), eqd::characterQ (ch, eqd::bell, v[k + 2], v[k + 1]), g (v[k + 1]));
            }
        }
    }
    /** All the settings, in band()'s order. */
    void settingsInto (float* v) const
    {
        static const char* ids[nv] { "character", "highpass_hz", "low_hz", "low_db", "mid1_hz", "mid1_db", "mid1_q", "mid2_hz", "mid2_db", "mid2_q",
                                     "mid3_hz", "mid3_db", "mid3_q", "mid4_hz", "mid4_db", "mid4_q", "high_hz", "high_db", "lowpass_hz" };
        for (int i = 0; i < nv; ++i) v[i] = stored (indexOf (ids[i]));
    }
private:
    void update()
    {
        static const char* ids[nv] { "character", "highpass_hz", "low_hz", "low_db", "mid1_hz", "mid1_db", "mid1_q", "mid2_hz", "mid2_db", "mid2_q",
                                     "mid3_hz", "mid3_db", "mid3_q", "mid4_hz", "mid4_db", "mid4_q", "high_hz", "high_db", "lowpass_hz" };
        float v[nv];
        for (int i = 0; i < nv; ++i) v[i] = p (ids[i]);
        if (std::equal (std::begin (v), std::end (v), std::begin (last))) return;
        std::copy (std::begin (v), std::end (v), std::begin (last));
        const double sr = sampleRate;
        for (int b = 0; b < bands; ++b) f[b].set (bandNumbers (b, v, sr));
        const bool u[bands] = { v[1] > 20.5f, std::abs (v[3]) > 0.01f, std::abs (v[5]) > 0.01f, std::abs (v[8]) > 0.01f,
                                std::abs (v[11]) > 0.01f, std::abs (v[14]) > 0.01f, std::abs (v[17]) > 0.01f, v[18] < 19990.0f };
        std::copy (std::begin (u), std::end (u), std::begin (used));
    }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        update();
        float* ch[2] { blk.getChannelPointer (0), blk.getNumChannels() > 1 ? blk.getChannelPointer (1) : nullptr };
        for (int b = 0; b < bands; ++b)
            if (used[b]) f[b].process (ch, (int) juce::jmin ((size_t) 2, blk.getNumChannels()), (int) blk.getNumSamples());
    }
};

/** The Castle Danger Compressor (CompressorEngine.h): Digital, Opto, FET, VCA or Vari-Mu. MIX picks the mode by
    what's on the track. One saved before the modes has no MODE in the session: it opens as Digital with a hard knee,
    which is the old compressor's sound exactly. */
class CompressorEffect : public CDEffect
{
public:
    explicit CompressorEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "mode", "Mode", 0, 4, 0, comp::modeChoices() },
        { "threshold_db", "Threshold", -60, 0, -18, "dB" },
        { "ratio", "Ratio", 1, 20, 4, "x", 4 },
        { "attack_ms", "Attack", 0.1f, 100, 10, "ms", 10 },
        { "release_ms", "Release", 10, 1000, 120, "ms", 120 },
        { "knee_db", "Knee", 0, 24, 0, "dB" },
        { "sc_hpf_hz", "SC high-pass", 20, 500, 20, "Hz", 100 },
        { "colour", "Colour", 0, 1, 0.5f, "%" },
        { "auto_makeup", "Auto make-up", 0, 1, 0, "Off|On" },
        { "makeup_db", "Make-up", 0, 24, 0, "dB" } }, 1.0f)
    {   // opened from a session saved before the modes: its settings are there but no mode
        if (! state.hasProperty ("mode") && (state.hasProperty ("threshold_db") || state.hasProperty ("ratio")))
            state.setProperty (beforeModesId, true, nullptr);
    }
    CDD_EFFECT (CompressorEffect, "cdCompressor", "Compressor", "compressor")
    static inline const juce::Identifier beforeModesId { "cdBeforeModes" };
    /** Saved before the compressor had modes, and no mode picked since (a new MIX gives it its track's mode). */
    bool fromBeforeModes() const { return (bool) state.getProperty (beforeModesId, false) && juce::roundToInt (p ("mode")) == comp::digital; }
    /** Someone picked its mode: it's no longer the old one. */
    void modeChosen() { state.removeProperty (beforeModesId, nullptr); }
    comp::Settings settings() const
    {
        comp::Settings s;
        s.mode = juce::jlimit (0, 4, juce::roundToInt (p ("mode")));
        s.thresholdDb = p ("threshold_db"); s.ratio = p ("ratio"); s.attackMs = p ("attack_ms"); s.releaseMs = p ("release_ms");
        s.kneeDb = p ("knee_db"); s.scHpfHz = p ("sc_hpf_hz"); s.colour = p ("colour");
        s.autoMakeup = p ("auto_makeup") > 0.5f; s.makeupDb = p ("makeup_db");
        return s;
    }
private:
    comp::Core core;
    void prepare (const juce::dsp::ProcessSpec& s) override { core.prepare (s.sampleRate); }
    void resetState() override { core.reset(); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        float* ch[2] { blk.getChannelPointer (0), blk.getNumChannels() > 1 ? blk.getChannelPointer (1) : nullptr };
        core.process (ch, (int) juce::jmin ((size_t) 2, blk.getNumChannels()), (int) blk.getNumSamples(), settings());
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

/** Afterlife's convolution reverb: rooms grown as impulse responses. The first eight are the Afterlife plugin's
    (Chamber, Crypt, Catacomb, Cathedral, Cistern, Iron Plate, Mausoleum, The Void). The studio spaces after them are
    made for a job in a mix: Silver Plate (vocals), Gold Foil (snare, toms, percussion), Confessional (a booth), Attic
    (a timber room), Great Hall (a drum room), Chapel (a soft hall for vocals) and Opera House (keys, strings, a lead).
    In those every octave has its own decay, so the tail darkens as it fades (afterlife/StudioSpaces.h).
    Size sets how long the tail lasts (0.3 to 8 seconds; 0.5 is about 3), pre-delay the gap before it, low and high
    cut trim what it adds, width how wide it spreads (0.5 is as the space is; 1 doubles the sides). Duck turns the
    reverb down while the sound it's on is playing, so it blooms in the gaps. Its MIX is how much of it. */
class ReverbEffect : public CDEffect, private juce::AsyncUpdater
{
public:
    ~ReverbEffect() override { trace ("reverb going"); cancelPendingUpdate(); }
    explicit ReverbEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "space", "Space", 0, 14, 0, "Chamber|Crypt|Catacomb|Cathedral|Cistern|Iron Plate|Mausoleum|The Void|Silver Plate|Gold Foil|Confessional|Attic|Great Hall|Chapel|Opera House" },
        { "size", "Size", 0, 1, 0.4f, "" },
        { "predelay_ms", "Pre-delay", 0, 200, 15, "ms", 40 },
        { "lowcut_hz", "Low cut", 20, 1000, 200, "Hz", 200 },
        { "highcut_hz", "High cut", 2000, 20000, 9000, "Hz", 8000 },
        { "width", "Width", 0, 1, 1, "" },
        { "duck", "Duck", 0, 1, 0, "%" },
        { "sync", "Sync to tempo", 0, 1, 0, "Off|On" } }, 0.25f) {}
    CDD_EFFECT (ReverbEffect, "cdReverb", "Reverb (Afterlife)", "reverb")
    static double decayFor (double size) { return 0.3 + std::pow (juce::jlimit (0.0, 1.0, size), 1.5) * 7.7; }   // 0.3 to 8 s
    static double sizeFor (double decaySeconds) { return std::pow (juce::jlimit (0.0, 7.7, decaySeconds - 0.3) / 7.7, 2.0 / 3.0); }   // the SIZE that gives this tail
    double tailSeconds() const override { const auto t = timingNow(); return t.decay * 1.15 + t.predelayMs / 1000.0 + 0.2; }

    /** How long the reverb waits and rings. With SYNC on, both are pulled to the song: the pre-delay to the nearest note
        value, and the tail so that it has faded out (60 dB down) on a beat, or on a bar line once it's longer than two bars,
        counted from the dry sound. SIZE and PRE-DELAY still choose which one; they move in musical steps. */
    struct Timing { double decay = 1.0, predelayMs = 0; double beats = 0; const char* preNote = ""; };   // beats 0: free
    static Timing timing (double size, double predelayMs, bool sync, double bpm, double beatsPerBar)
    {
        Timing t { decayFor (size), predelayMs, 0, "" };
        if (! sync) return t;
        const double beat = 60.0 / juce::jlimit (20.0, 400.0, bpm), bar = juce::jlimit (1.0, 16.0, beatsPerBar);
        auto apart = [] (double a, double b) { return std::abs (std::log (a / b)); };   // near as the ear counts it: by ratio
        if (predelayMs >= 3.0)   // next to none stays as it is
        {
            struct Note { double beats; const char* name; };
            static const Note notes[] { { 1.0 / 128, "1/512" }, { 1.0 / 64, "1/256" }, { 1.0 / 32, "1/128" }, { 1.0 / 16, "1/64" }, { 1.0 / 8, "1/32" }, { 1.0 / 6, "1/16T" }, { 0.25, "1/16" }, { 1.0 / 3, "1/8T" }, { 0.5, "1/8" } };
            double best = 1.0e9;
            for (auto& n : notes)
                if (const double ms = n.beats * beat * 1000.0; ms <= 200.0 && apart (ms, predelayMs) < best) { best = apart (ms, predelayMs); t.predelayMs = ms; t.preNote = n.name; }
        }
        const double pre = t.predelayMs / 1000.0, want = t.decay + pre;
        double best = 1.0e9;
        auto offer = [&] (double beats)
        {
            const double d = beats * beat - pre;
            if (d >= 0.3 && d <= 8.0 && apart (d + pre, want) < best) { best = apart (d + pre, want); t.decay = d; t.beats = beats; }
        };
        offer (0.5);
        double b = 1.0;
        for (; b <= 2.0 * bar; b += 1.0) offer (b);
        for (b = 3.0 * bar; b * beat < 9.0; b += bar) offer (b);
        return t;
    }
    /** As it's set in the session, at the song's tempo. */
    Timing timingNow() const { return timingFor (stored (indexOf ("size")), stored (indexOf ("predelay_ms")), stored (indexOf ("sync"))); }
    /** "3 beats", "1 bar", "2 bars" ("" when free). */
    juce::String tailInBeats() const
    {
        const auto t = timingNow();
        if (t.beats <= 0) return {};
        const double bar = beatsPerBar(), bars = t.beats / bar;
        if (std::abs (bars - std::round (bars)) < 1.0e-6) return juce::String (juce::roundToInt (bars)) + (juce::roundToInt (bars) == 1 ? " bar" : " bars");
        return t.beats < 1.0 ? juce::String ("half a beat") : juce::String (juce::roundToInt (t.beats)) + (t.beats < 1.5 ? " beat" : " beats");
    }
    /** From a session saved before SYNC: nobody has chosen it either way. */
    bool syncNeverSet() const { return ! state.hasProperty ("sync"); }
private:
    double beatsPerBar() const   // in quarter notes, as the tempo counts
    {
        if (auto* ts = edit.tempoSequence.getTimeSig (0)) return ts->numerator.get() * 4.0 / juce::jmax (1, ts->denominator.get());
        return 4.0;
    }
    Timing timingFor (double size, double predelayMs, double sync) const
    {
        double bpm = 120.0;
        if (auto* t = edit.tempoSequence.getTempo (0)) bpm = t->getBpm();
        return timing (size, predelayMs, sync >= 0.5, bpm, beatsPerBar());
    }
    after::Engine engine;
    after::Params afterParams() const
    {
        after::Params q;
        q.rvOn = true; q.dlOn = false; q.lanes = false;
        q.space = juce::jlimit (0, after::numBuiltInSpaces() - 1, juce::roundToInt (p ("space")));
        q.rvDuck = juce::jlimit (0.0f, 1.0f, p ("duck"));
        const auto t = timingFor (p ("size"), p ("predelay_ms"), p ("sync"));
        q.decay = (float) t.decay;
        q.predelayMs = (float) t.predelayMs; q.rvLowCut = p ("lowcut_hz"); q.rvHighCut = p ("highcut_hz");
        q.width = 2.0f * juce::jlimit (0.0f, 1.0f, p ("width"));   // Afterlife's width: 0 mono, 1 as recorded, 2 wider
        q.rvSend = 1.0f; q.rvLevelDb = 0.0f; q.dry = 0.0f; q.outputDb = 0.0f;   // all wet: the chain's MIX blends it
        return q;
    }
    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        engine.backgroundBuild = false;   // the space is built here (and on the message thread when it changes), no thread of its own
        trace ("reverb prepare " + juce::String (s.sampleRate) + " / " + juce::String ((int) s.maximumBlockSize));
        engine.setParams (afterParams());
        engine.prepare (s.sampleRate, (int) s.maximumBlockSize);
        trace ("reverb prepared");
    }
    void resetState() override { engine.reset(); }
    void handleAsyncUpdate() override { engine.rebuildIfChanged(); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        engine.setParams (afterParams());
        if (engine.spaceOutOfDate()) triggerAsyncUpdate();   // a new space or size: built on the message thread
        float* ch[2] = { blk.getChannelPointer (0), blk.getNumChannels() > 1 ? blk.getChannelPointer (1) : blk.getChannelPointer (0) };
        engine.process (ch, (int) juce::jmin ((size_t) 2, blk.getNumChannels()), (int) blk.getNumSamples(), {}, nullptr);
    }
};

/** Afterlife's delay, four ways: Clean (a plain echo), Analog (darker, warm and a little gritty, like a bucket-
    brigade pedal), Tape (wow and flutter, saturated repeats that lose their top) and Ping-pong (left, right, left).
    Sync follows the song's tempo (Free: the TIME setting); Drive adds grit and wobble to any of them. */
class DelayEffect : public CDEffect
{
public:
    explicit DelayEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "mode", "Mode", 0, 3, 0, "Clean|Analog|Tape|Ping-pong" },
        { "sync", "Sync", 0, 9, 0, "Free|1/16|1/8T|1/8|1/8.|1/4T|1/4|1/4.|1/2|1/1" },
        { "time_ms", "Time", 1, 2000, 375, "ms", 300 },
        { "feedback", "Feedback", 0, 0.95f, 0.35f, "" },
        { "tone_hz", "Tone", 1000, 20000, 6000, "Hz", 5000 },
        { "lowcut_hz", "Low cut", 20, 1000, 150, "Hz", 150 },
        { "drive", "Drive", 0, 1, 0, "%" } }, 0.25f) {}
    CDD_EFFECT (DelayEffect, "cdDelay", "Delay (Afterlife)", "delay")
    double tailSeconds() const override
    {
        const double t = juce::jmin (6.0, seconds (stored (indexOf ("sync")), stored (indexOf ("time_ms")))),
                     fb = juce::jmax (0.01f, stored (indexOf ("feedback")));
        return juce::jmin (15.0, t * (1.0 + std::log (0.001) / std::log (fb)));
    }
private:
    after::Echo echo;
    double bpm = 120.0;
    double seconds (float sync, float timeMs) const
    {
        static const double quarters[] { 0, 0.25, 1.0 / 3.0, 0.5, 0.75, 2.0 / 3.0, 1.0, 1.5, 2.0, 4.0 };
        const int k = juce::jlimit (0, 9, juce::roundToInt (sync));
        return k == 0 ? timeMs * 0.001 : quarters[k] * 60.0 / juce::jlimit (20.0, 400.0, bpm);
    }
    void readTempo()
    {
        if (auto* t = edit.tempoSequence.getTempo (0)) bpm = t->getBpm();
    }
    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        readTempo();
        echo.prepare (s.sampleRate, 6.5);
    }
    void resetState() override { echo.reset(); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        readTempo();
        const int mode = juce::jlimit (0, 3, juce::roundToInt (p ("mode")));
        const float drive = juce::jlimit (0.0f, 1.0f, p ("drive"));
        float tone = p ("tone_hz"), low = p ("lowcut_hz"), dirt = 0.6f * drive;
        int em = after::kStereo;
        switch (mode)
        {
            case 1: tone = juce::jmin (tone, 3800.0f); dirt = 0.2f + 0.5f * drive; break;          // analog: dark and warm
            case 2: tone = juce::jmin (tone, 7000.0f); low = juce::jmax (low, 90.0f); dirt = 0.45f + 0.55f * drive; break;   // tape
            case 3: em = after::kPingPong; break;
            default: break;
        }
        echo.setFilters (tone, low);
        echo.setTime ((float) (seconds (p ("sync"), p ("time_ms")) * sampleRate), false);
        after::Echo::Cfg cfg { juce::jlimit (0.0f, 0.95f, p ("feedback")), em, dirt };
        const int n = (int) blk.getNumSamples();
        auto* L = blk.getChannelPointer (0);
        auto* R = blk.getNumChannels() > 1 ? blk.getChannelPointer (1) : nullptr;
        for (int i = 0; i < n; ++i)
        {
            float oL, oR;
            echo.tick (L[i], R != nullptr ? R[i] : L[i], oL, oR, cfg);
            L[i] = oL;   // all wet: the chain's MIX blends it
            if (R != nullptr) R[i] = oR;
        }
    }
};

/** Chorus and flanger share the modulated delay; they differ in their ranges. (The flanger is kept only so older
    sessions still open and play; it's no longer offered.) */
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

/** Castle Danger's chorus: up to eight voices, each a copy of the sound a few milliseconds late, each delay swaying on
    its own (a sine, a second faster ripple, a slow random drift), spread across the stereo field from the middle
    out. The low end stays out of it (it would only smear), feedback runs through the tone filter, and the dry sound
    stays where it was: MIX blends the voices in around it. Inspired by multi-voice modulation units such as
    ValhallaÜberMod, written from scratch.
    Modes: Lush (sine with some drift), Ensemble (the string-machine shimmer: a slow sway and a fast ripple),
    Dimension (subtle: shallow, slow, voices in opposite pairs, mostly width) and Vintage (a darker, bucket-brigade
    colour with drift and a soft edge on the feedback). */
class ChorusEffect : public CDEffect
{
public:
    explicit ChorusEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "mode", "Mode", 0, 3, 0, "Lush|Ensemble|Dimension|Vintage" },
        { "voices", "Voices", 2, 8, 4, "voices" },
        { "rate_hz", "Rate", 0.05f, 5, 0.6f, "Hz", 0.8f },
        { "depth", "Depth", 0, 1, 0.5f, "%" },
        { "delay_ms", "Delay", 3, 30, 12, "ms", 12 },
        { "spread", "Spread", 0, 1, 0.5f, "%" },
        { "width", "Width", 0, 1, 1.0f, "%" },
        { "feedback", "Feedback", -0.7f, 0.7f, 0, "" },
        { "tone_hz", "Tone", 1000, 16000, 9000, "Hz", 6000 },
        { "lowcut_hz", "Low cut", 20, 500, 150, "Hz", 150 } }, 0.35f) {}
    CDD_EFFECT (ChorusEffect, "cdChorus", "Chorus", "chorus")

    static constexpr int maxVoices = 8;
    /** Where voice v of n sits (-1 left .. +1 right, before WIDTH): alternating sides, from near the middle outwards. */
    static float voicePan (int v, int n)
    {
        if (n <= 1) return 0.0f;
        const int pairs = (n + 1) / 2, pair = v / 2;
        const float out = pairs <= 1 ? 1.0f : 0.45f + 0.55f * (float) pair / (float) (pairs - 1);
        return (v % 2 == 0 ? -1.0f : 1.0f) * out;
    }
    /** Voice v's delay (ms) at LFO phase `ph` (0..1) for the picture: the same shape the sound follows, without the drift. */
    float voiceDelayMs (int v, int n, double ph) const
    {
        return (float) delayFor (v, n, ph, 0.0, (int) std::lround (stored (indexOf ("mode"))),
                                 stored (indexOf ("delay_ms")), stored (indexOf ("depth")), stored (indexOf ("spread")));
    }

private:
    static double delayFor (int v, int n, double ph, double drift, int mode, float centreMs, float depth, float spread)
    {
        const double phase = 2.0 * juce::MathConstants<double>::pi * (ph + (mode == 2 ? (v % 2) * 0.5 : (double) v / n));
        double l = std::sin (phase);
        if (mode == 1) l = 0.8 * l + 0.2 * std::sin (6.6 * phase + v);                 // Ensemble: a fast ripple on the sway
        static constexpr double driftAmt[4] { 0.3, 0.1, 0.0, 0.4 };
        l = (1.0 - driftAmt[mode]) * l + driftAmt[mode] * drift;
        const double depthMs = depth * (mode == 2 ? 1.5 : mode == 1 ? 4.0 : 5.0);
        const double offset = n > 1 ? spread * 6.0 * ((double) v / (n - 1) - 0.5) : 0.0;  // the voices apart in time
        return juce::jmax (1.0, centreMs + offset + depthMs * l);
    }

    static constexpr int ringSize = 1 << 14;   // about 340 ms at 48 kHz, 85 ms at 192 kHz: room for 30 ms + offsets + depth
    std::vector<float> ring[2];
    int writePos = 0;
    double lfoPhase = 0;
    // each voice's slow random wander
    std::array<double, maxVoices> driftNow {}, driftTarget {};
    double driftClock = 0;
    juce::Random rng { 0x5eed };
    // filters: one-pole TPT stages (two each: 12 dB/octave)
    struct OnePole { float s = 0; float lp (float x, float g) { const float v = (x - s) * g; const float y = v + s; s = y + v; return y; } };
    OnePole hp[2][2], lpOut[2][2], lpFb[2];
    float fb[2] {};
    juce::SmoothedValue<float> rateS, depthS, delayS, spreadS, widthS;

    void prepare (const juce::dsp::ProcessSpec&) override
    {
        for (auto& r : ring) r.assign ((size_t) ringSize, 0.0f);
        for (auto* sv : { &rateS, &depthS, &delayS, &spreadS, &widthS }) sv->reset (sampleRate, 0.05);
        rateS.setCurrentAndTargetValue (p ("rate_hz")); depthS.setCurrentAndTargetValue (p ("depth"));
        delayS.setCurrentAndTargetValue (p ("delay_ms")); spreadS.setCurrentAndTargetValue (p ("spread"));
        widthS.setCurrentAndTargetValue (p ("width"));
        resetState();
    }
    void resetState() override
    {
        for (auto& r : ring) std::fill (r.begin(), r.end(), 0.0f);
        writePos = 0; lfoPhase = 0; driftClock = 0;
        for (int v = 0; v < maxVoices; ++v) { driftNow[(size_t) v] = 0; driftTarget[(size_t) v] = rng.nextDouble() * 2 - 1; }
        for (auto& a : hp) for (auto& f : a) f.s = 0;
        for (auto& a : lpOut) for (auto& f : a) f.s = 0;
        for (auto& f : lpFb) f.s = 0;
        fb[0] = fb[1] = 0;
    }
    static float gFor (double hz, double sr) { return (float) (std::tan (juce::MathConstants<double>::pi * juce::jlimit (5.0, sr * 0.45, hz) / sr) / (1.0 + std::tan (juce::MathConstants<double>::pi * juce::jlimit (5.0, sr * 0.45, hz) / sr))); }
    float readAt (int c, double delaySamples) const
    {   // 4-point Hermite between samples
        double pos = (double) writePos - delaySamples;
        while (pos < 0) pos += ringSize;
        const int i1 = (int) pos; const float t = (float) (pos - i1);
        const auto& r = ring[c];
        const float y0 = r[(size_t) ((i1 - 1) & (ringSize - 1))], y1 = r[(size_t) (i1 & (ringSize - 1))],
                    y2 = r[(size_t) ((i1 + 1) & (ringSize - 1))], y3 = r[(size_t) ((i1 + 2) & (ringSize - 1))];
        const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * t + c2) * t + c1) * t + y1;
    }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const int chans = (int) blk.getNumChannels(), len = (int) blk.getNumSamples();
        if (chans < 1 || ring[0].empty()) return;
        const int mode = juce::jlimit (0, 3, (int) std::lround (p ("mode")));
        const int n = juce::jlimit (2, maxVoices, (int) std::lround (p ("voices")));
        rateS.setTargetValue (p ("rate_hz")); depthS.setTargetValue (p ("depth")); delayS.setTargetValue (p ("delay_ms"));
        spreadS.setTargetValue (p ("spread")); widthS.setTargetValue (p ("width"));
        const float feedback = juce::jlimit (-0.7f, 0.7f, p ("feedback"));
        const double toneHz = p ("tone_hz") * (mode == 3 ? 0.6 : 1.0);
        const float gHp = gFor (p ("lowcut_hz"), sampleRate), gLp = gFor (toneHz, sampleRate), gFbLp = gFor (toneHz * 0.8, sampleRate);
        const float norm = std::sqrt (2.0f / (float) n);   // as loud as the dry sound, whatever the number of voices
        float panL[maxVoices], panR[maxVoices];
        auto* L = blk.getChannelPointer (0);
        auto* R = chans > 1 ? blk.getChannelPointer (1) : L;
        for (int i = 0; i < len; ++i)
        {
            const float rate = rateS.getNextValue(), depth = depthS.getNextValue(), centre = delayS.getNextValue(),
                        spread = spreadS.getNextValue(), width = widthS.getNextValue();
            if (i == 0 || (i & 31) == 0)
                for (int v = 0; v < n; ++v)
                {   // equal-power placement
                    const float a = (juce::jlimit (-1.0f, 1.0f, voicePan (v, n) * width) + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
                    panL[v] = std::cos (a); panR[v] = std::sin (a);
                }
            // what goes into the voices: the sound above the low cut, plus the feedback
            const float inL = L[i], inR = R[i];
            // two high-pass stages (each: the sound minus its own low-passed copy), 12 dB per octave
            const float h1L = inL - hp[0][0].lp (inL, gHp), h1R = inR - hp[1][0].lp (inR, gHp);
            const float hL = h1L - hp[0][1].lp (h1L, gHp), hR = h1R - hp[1][1].lp (h1R, gHp);
            float wL = hL + fb[0], wR = hR + fb[1];
            if (mode == 3) { wL = std::tanh (wL); wR = std::tanh (wR); }   // Vintage: a soft edge
            ring[0][(size_t) writePos] = wL; ring[1][(size_t) writePos] = wR;
            // the voices
            float oL = 0, oR = 0, avg = 0;
            for (int v = 0; v < n; ++v)
            {
                const double ms = delayFor (v, n, lfoPhase, driftNow[(size_t) v], mode, centre, depth, spread);
                const double d = ms * 0.001 * sampleRate;
                // each voice hears both sides, leaning to its own (a stereo source keeps its picture)
                const float x = voicePan (v, n) < 0 ? 0.75f * readAt (0, d) + 0.25f * readAt (1, d) : 0.25f * readAt (0, d) + 0.75f * readAt (1, d);
                oL += x * panL[v]; oR += x * panR[v]; avg += x;
            }
            oL *= norm; oR *= norm;
            // feedback: the voices' average (never more than one voice's worth, so it can't run away), through a
            // darker filter, back into both sides
            avg /= (float) n;
            fb[0] = fb[1] = feedback * lpFb[0].lp (avg, gFbLp);
            // tone
            oL = lpOut[0][1].lp (lpOut[0][0].lp (oL, gLp), gLp);
            oR = lpOut[1][1].lp (lpOut[1][0].lp (oR, gLp), gLp);
            L[i] = oL;
            if (chans > 1) R[i] = oR;
            writePos = (writePos + 1) & (ringSize - 1);
            lfoPhase += rate / sampleRate; if (lfoPhase >= 1.0) lfoPhase -= 1.0;
            // drift: each voice glides toward a new random place about twice per LFO cycle
            driftClock += rate / sampleRate;
            if (driftClock >= 0.5) { driftClock -= 0.5; for (int v = 0; v < n; ++v) driftTarget[(size_t) v] = rng.nextDouble() * 2 - 1; }
            const double k = 1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi * rate * 0.7 / sampleRate);
            for (int v = 0; v < n; ++v) driftNow[(size_t) v] += k * (driftTarget[(size_t) v] - driftNow[(size_t) v]);
        }
    }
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

/** A transient shaper: turns the start of each hit (attack) and what rings after it (sustain) up or down,
    whatever the level, so drums get more snap or less ring without a compressor changing the tone. */
class TransientEffect : public CDEffect
{
public:
    explicit TransientEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "attack_db", "Attack", -12, 12, 0, "dB" },
        { "sustain_db", "Sustain", -12, 12, 0, "dB" },
        { "speed_ms", "Hit length", 5, 60, 20, "ms", 20 } }, 1.0f) {}
    CDD_EFFECT (TransientEffect, "cdTransient", "Transient Shaper", "transient")
private:
    float fast = 0, slow = 0, hold = 0, gainDb = 0;
    void prepare (const juce::dsp::ProcessSpec&) override { resetState(); }
    void resetState() override { fast = slow = hold = 0; gainDb = 0; }
    static float coef (double sr, double ms) { return (float) std::exp (-1.0 / (sr * ms * 0.001)); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const float atk = p ("attack_db"), sus = p ("sustain_db"), len = p ("speed_ms");
        const float fA = coef (sampleRate, 0.3), fR = coef (sampleRate, len);          // follows the hit closely
        const float sA = coef (sampleRate, len), sR = coef (sampleRate, len);            // lags behind the start of each hit
        const float hA = coef (sampleRate, 0.3), hR = coef (sampleRate, len * 12.0);     // holds on through the ring
        const float smooth = coef (sampleRate, 1.0);
        const int n = (int) blk.getNumSamples(), chans = (int) blk.getNumChannels();
        for (int i = 0; i < n; ++i)
        {
            float x = 0;
            for (int ch = 0; ch < chans; ++ch) x = juce::jmax (x, std::abs (blk.getSample (ch, i)));
            fast = x > fast ? fA * fast + (1 - fA) * x : fR * fast + (1 - fR) * x;
            slow = x > slow ? sA * slow + (1 - sA) * x : sR * slow + (1 - sR) * x;
            hold = x > hold ? hA * hold + (1 - hA) * x : hR * hold + (1 - hR) * x;
            const float dF = juce::Decibels::gainToDecibels (fast + 1.0e-9f), dS = juce::Decibels::gainToDecibels (slow + 1.0e-9f),
                        dH = juce::Decibels::gainToDecibels (hold + 1.0e-9f);
            const bool heard = fast > 1.0e-4f;   // nothing to shape in silence
            const float onset = heard ? juce::jlimit (0.0f, 1.0f, (dF - dS) / 6.0f) : 0.0f;
            const float ring  = heard ? juce::jlimit (0.0f, 1.0f, (dH - dF) / 6.0f) : 0.0f;
            const float want = atk * onset + sus * ring;
            gainDb = want + (gainDb - want) * smooth;
            const float g = juce::Decibels::decibelsToGain (gainDb);
            for (int ch = 0; ch < chans; ++ch) blk.setSample (ch, i, blk.getSample (ch, i) * g);
        }
    }
};

/** A 3-band compressor: the lows, mids and highs each get their own compressor, so a booming bass note
    or chugging low end is held down without squashing the rest. All ratios at 1 and gains at 0 is flat. */
/** Three bands (low, mid, high), each through its own Castle Danger Compressor in the mode picked (CompressorEngine.h).
    Digital is the old multiband's sound exactly, so older sessions don't change. Linkwitz-Riley crossovers: the bands
    add back up flat. */
class MultibandEffect : public CDEffect
{
public:
    explicit MultibandEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "mode", "Mode", 0, 4, 0, comp::modeChoices() },
        { "low_hz", "Low / mid", 40, 600, 150, "Hz", 150 },
        { "high_hz", "Mid / high", 800, 12000, 3000, "Hz", 3000 },
        { "low_threshold_db", "Low threshold", -60, 0, -20, "dB" },
        { "low_ratio", "Low ratio", 1, 10, 3, "x", 3 },
        { "low_gain_db", "Low gain", -12, 12, 0, "dB" },
        { "mid_threshold_db", "Mid threshold", -60, 0, -20, "dB" },
        { "mid_ratio", "Mid ratio", 1, 10, 1, "x", 3 },
        { "mid_gain_db", "Mid gain", -12, 12, 0, "dB" },
        { "high_threshold_db", "High threshold", -60, 0, -20, "dB" },
        { "high_ratio", "High ratio", 1, 10, 1, "x", 3 },
        { "high_gain_db", "High gain", -12, 12, 0, "dB" },
        { "attack_ms", "Attack", 0.5f, 100, 10, "ms", 10 },
        { "release_ms", "Release", 20, 1000, 150, "ms", 150 },
        { "knee_db", "Knee", 0, 24, 0, "dB" },
        { "colour", "Colour", 0, 1, 0.5f, "%" } }, 1.0f)
    {
        static const char* ids[3][3] { { "low_threshold_db", "low_ratio", "low_gain_db" }, { "mid_threshold_db", "mid_ratio", "mid_gain_db" },
                                       { "high_threshold_db", "high_ratio", "high_gain_db" } };
        for (int b = 0; b < 3; ++b) for (int k = 0; k < 3; ++k) idx[b][k] = indexOf (ids[b][k]);
        iMode = indexOf ("mode"); iLow = indexOf ("low_hz"); iHigh = indexOf ("high_hz"); iAtt = indexOf ("attack_ms");
        iRel = indexOf ("release_ms"); iKnee = indexOf ("knee_db"); iColour = indexOf ("colour");
    }
    CDD_EFFECT (MultibandEffect, "cdMultiband", "Multiband Compressor", "multiband")
    std::atomic<float> reductionDb[3] {};
    /** Band b's compressor settings (b: 0 low, 1 mid, 2 high). */
    comp::Settings bandSettings (int b) const
    {
        comp::Settings st;
        st.mode = juce::jlimit (0, 4, juce::roundToInt (get (iMode)));
        st.thresholdDb = get (idx[b][0]); st.ratio = get (idx[b][1]);
        st.attackMs = get (iAtt); st.releaseMs = get (iRel); st.kneeDb = get (iKnee); st.colour = get (iColour);
        return st;
    }
private:
    using LR = juce::dsp::LinkwitzRileyFilter<float>;
    LR lp1, hp1, ap2, lp2, hp2;
    comp::Core core[3];
    juce::AudioBuffer<float> band[3];
    int idx[3][3] {}, iMode = 0, iLow = 0, iHigh = 0, iAtt = 0, iRel = 0, iKnee = 0, iColour = 0;
    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        for (auto* f : { &lp1, &hp1, &ap2, &lp2, &hp2 }) f->prepare (s);
        lp1.setType (LR::Type::lowpass); hp1.setType (LR::Type::highpass); ap2.setType (LR::Type::allpass);
        lp2.setType (LR::Type::lowpass); hp2.setType (LR::Type::highpass);
        for (auto& c : core) c.prepare (s.sampleRate);
        for (auto& b : band) b.setSize ((int) s.numChannels, (int) s.maximumBlockSize);
    }
    void resetState() override { for (auto* f : { &lp1, &hp1, &ap2, &lp2, &hp2 }) f->reset(); for (auto& c : core) c.reset(); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const float f1 = juce::jlimit (20.0f, (float) (sampleRate * 0.2), get (iLow));
        const float f2 = juce::jlimit (f1 * 1.5f, (float) (sampleRate * 0.45), get (iHigh));
        lp1.setCutoffFrequency (f1); hp1.setCutoffFrequency (f1);
        ap2.setCutoffFrequency (f2); lp2.setCutoffFrequency (f2); hp2.setCutoffFrequency (f2);
        const int n = (int) blk.getNumSamples(), chans = (int) blk.getNumChannels();
        if (n > band[0].getNumSamples() || chans > band[0].getNumChannels()) return;
        for (int ch = 0; ch < chans; ++ch)
        {
            auto* in = blk.getChannelPointer ((size_t) ch);
            auto* lo = band[0].getWritePointer (ch); auto* mi = band[1].getWritePointer (ch); auto* hi = band[2].getWritePointer (ch);
            for (int i = 0; i < n; ++i)
            {
                const float x = in[i];
                lo[i] = ap2.processSample (ch, lp1.processSample (ch, x));   // the allpass keeps the three bands summing flat
                const float rest = hp1.processSample (ch, x);
                mi[i] = lp2.processSample (ch, rest);
                hi[i] = hp2.processSample (ch, rest);
            }
        }
        for (int b = 0; b < 3; ++b)
        {
            float before = 0, after = 0;
            for (int ch = 0; ch < chans; ++ch) before += band[b].getRMSLevel (ch, 0, n);
            const auto st = bandSettings (b);
            if (st.ratio > 1.001f) core[b].process (band[b].getArrayOfWritePointers(), chans, n, st);   // 1:1 is off
            for (int ch = 0; ch < chans; ++ch) after += band[b].getRMSLevel (ch, 0, n);
            reductionDb[b] = before > 1.0e-6f ? juce::Decibels::gainToDecibels (after / before) : 0.0f;
            const float g = juce::Decibels::decibelsToGain (get (idx[b][2]));
            if (g != 1.0f) for (int ch = 0; ch < chans; ++ch) band[b].applyGain (ch, 0, n, g);
        }
        blk.clear();
        for (int b = 0; b < 3; ++b)
            for (int ch = 0; ch < chans; ++ch)
                juce::FloatVectorOperations::add (blk.getChannelPointer ((size_t) ch), band[b].getReadPointer (ch), n);
    }
};

/** Phase: flips the polarity and/or delays the track by a fraction of a millisecond, to line up
    microphones on the same source (close drums against overheads, a guitar DI against its amp). */
class PhaseEffect : public CDEffect
{
public:
    explicit PhaseEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "invert", "Polarity flip", 0, 1, 0, "" },
        { "delay_ms", "Delay", 0, 20, 0, "ms", 2 } }, 1.0f) {}
    CDD_EFFECT (PhaseEffect, "cdPhase", "Phase", "phase")
private:
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Lagrange3rd> delay { 4096 };
    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        delay.setMaximumDelayInSamples ((int) std::ceil (s.sampleRate * 0.021) + 8);
        delay.prepare (s);
    }
    void resetState() override { delay.reset(); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const float d = (float) (p ("delay_ms") * 0.001 * sampleRate);
        const float sign = p ("invert") >= 0.5f ? -1.0f : 1.0f;
        delay.setDelay (d);
        const int n = (int) blk.getNumSamples();
        for (size_t ch = 0; ch < blk.getNumChannels(); ++ch)
        {
            auto* x = blk.getChannelPointer (ch);
            for (int i = 0; i < n; ++i)
            {
                delay.pushSample ((int) ch, x[i]);
                x[i] = sign * delay.popSample ((int) ch);
            }
        }
    }
};

/** Stereo width: narrower (0% is mono) or wider (up to 200%), and the low end kept in mono below a frequency,
    so the bass and kick stay solid in the centre. */
class WidthEffect : public CDEffect
{
public:
    explicit WidthEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "width", "Width", 0, 200, 100, "%" },
        { "mono_below_hz", "Mono below", 0, 300, 0, "Hz", 100 },
        { "swap", "Swap L/R", 0, 1, 0, "Off|On" } }, 1.0f) {}   // left and right traded (a drum stem from the other perspective)
    CDD_EFFECT (WidthEffect, "cdWidth", "Stereo Width", "width")
private:
    juce::dsp::IIR::Filter<float> sideHp, sideHp2;
    float lastHz = -1;
    void prepare (const juce::dsp::ProcessSpec&) override { resetState(); }
    void resetState() override { sideHp.reset(); sideHp2.reset(); lastHz = -1; }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        if (blk.getNumChannels() < 2) return;
        const float w = p ("width") / 100.0f * (p ("swap") >= 0.5f ? -1.0f : 1.0f), hz = p ("mono_below_hz");
        if (hz != lastHz && hz >= 20.0f)
        {
            lastHz = hz;
            auto c = juce::dsp::IIR::Coefficients<float>::makeHighPass (sampleRate, hz, 0.7071f);
            *sideHp.coefficients = *c; *sideHp2.coefficients = *c;
        }
        auto* l = blk.getChannelPointer (0); auto* r = blk.getChannelPointer (1);
        for (size_t i = 0; i < blk.getNumSamples(); ++i)
        {
            const float m = 0.5f * (l[i] + r[i]);
            float sd = 0.5f * (l[i] - r[i]) * w;
            if (hz >= 20.0f) sd = sideHp2.processSample (sideHp.processSample (sd));   // no stereo spread below hz
            l[i] = m + sd; r[i] = m - sd;
        }
    }
};

/** Mid/Side EQ: separate EQ for the centre (mid: vocal, kick, snare, bass) and the sides (what's panned or wide).
    A high shelf on the sides opens up the top, a low cut on the sides keeps the bottom mono, a presence lift on the
    mid brings the vocal forward; SIDES moves the whole width. */
class MidSideEqEffect : public CDEffect
{
public:
    explicit MidSideEqEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "mid_low_hz", "Mid low freq", 40, 500, 120, "Hz", 140 },
        { "mid_low_db", "Mid low", -12, 12, 0, "dB" },
        { "mid_mid_hz", "Mid presence freq", 300, 8000, 2500, "Hz", 2000 },
        { "mid_mid_db", "Mid presence", -12, 12, 0, "dB" },
        { "mid_high_hz", "Mid high freq", 2000, 16000, 8000, "Hz", 6000 },
        { "mid_high_db", "Mid high", -12, 12, 0, "dB" },
        { "side_cut_hz", "Sides low cut", 0, 400, 0, "Hz", 120 },
        { "side_mid_hz", "Sides mid freq", 300, 8000, 1000, "Hz", 2000 },
        { "side_mid_db", "Sides mid", -12, 12, 0, "dB" },
        { "side_high_hz", "Sides high freq", 500, 16000, 4000, "Hz", 4000 },
        { "side_high_db", "Sides high", -12, 12, 0, "dB" },
        { "side_db", "Sides", -12, 6, 0, "dB" } }, 1.0f) {}
    CDD_EFFECT (MidSideEqEffect, "cdMidSideEq", "Mid/Side EQ", "ms-eq")

    /** The response (dB) at hz: mid (which = 0) or sides (which = 1), for the card's picture. */
    double responseDb (int which, double hz, double sr = 48000.0) const
    {
        using C = juce::dsp::IIR::Coefficients<float>;
        auto g = [] (float d) { return juce::Decibels::decibelsToGain (d); };
        auto v = [this] (const char* id) { return stored (indexOf (id)); };
        const double nyq = sr * 0.49; auto f = [nyq] (float x) { return (float) juce::jmin ((double) x, nyq); };
        double mag = 1.0;
        if (which == 0)
        {
            mag *= eqd::lowShelfC (sr, f (v ("mid_low_hz")), 0.71f, g (v ("mid_low_db")))->getMagnitudeForFrequency (hz, sr);
            mag *= eqd::peak (sr, f (v ("mid_mid_hz")), 0.9f, g (v ("mid_mid_db")))->getMagnitudeForFrequency (hz, sr);
            mag *= eqd::highShelfC (sr, f (v ("mid_high_hz")), 0.71f, g (v ("mid_high_db")))->getMagnitudeForFrequency (hz, sr);
        }
        else
        {
            if (v ("side_cut_hz") >= 20.0f) mag *= std::pow (C::makeHighPass (sr, f (v ("side_cut_hz")))->getMagnitudeForFrequency (hz, sr), 2.0);
            mag *= eqd::peak (sr, f (v ("side_mid_hz")), 0.9f, g (v ("side_mid_db")))->getMagnitudeForFrequency (hz, sr);
            mag *= eqd::highShelfC (sr, f (v ("side_high_hz")), 0.71f, g (v ("side_high_db")))->getMagnitudeForFrequency (hz, sr);
            mag *= g (v ("side_db"));
        }
        return juce::Decibels::gainToDecibels (mag, -60.0);
    }
private:
    using F = juce::dsp::IIR::Filter<float>;
    using C = juce::dsp::IIR::Coefficients<float>;
    F mLow, mMid, mHigh, sCut1, sCut2, sMid, sHigh;
    float last[12] {};
    void prepare (const juce::dsp::ProcessSpec&) override { resetState(); std::fill (std::begin (last), std::end (last), -999.0f); }
    void resetState() override { for (auto* x : { &mLow, &mMid, &mHigh, &sCut1, &sCut2, &sMid, &sHigh }) x->reset(); }
    void update()
    {
        static const char* ids[12] { "mid_low_hz", "mid_low_db", "mid_mid_hz", "mid_mid_db", "mid_high_hz", "mid_high_db",
                                     "side_cut_hz", "side_mid_hz", "side_mid_db", "side_high_hz", "side_high_db", "side_db" };
        float v[12]; for (int i = 0; i < 12; ++i) v[i] = p (ids[i]);
        if (std::equal (std::begin (v), std::end (v), std::begin (last))) return;
        std::copy (std::begin (v), std::end (v), std::begin (last));
        const double sr = sampleRate, nyq = sr * 0.49;
        auto g = [] (float d) { return juce::Decibels::decibelsToGain (d); };
        auto hz = [nyq] (float x) { return juce::jmin ((double) x, nyq); };
        *mLow.coefficients = *eqd::lowShelfC (sr, hz (v[0]), 0.71f, g (v[1]));
        *mMid.coefficients = *eqd::peak (sr, hz (v[2]), 0.9f, g (v[3]));
        *mHigh.coefficients = *eqd::highShelfC (sr, hz (v[4]), 0.71f, g (v[5]));
        auto hp = C::makeHighPass (sr, hz (juce::jmax (20.0f, v[6])));
        *sCut1.coefficients = *hp; *sCut2.coefficients = *hp;
        *sMid.coefficients = *eqd::peak (sr, hz (v[7]), 0.9f, g (v[8]));
        *sHigh.coefficients = *eqd::highShelfC (sr, hz (v[9]), 0.71f, g (v[10]));
    }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        if (blk.getNumChannels() < 2) return;
        update();
        const bool cut = p ("side_cut_hz") >= 20.0f;
        const float sg = juce::Decibels::decibelsToGain (p ("side_db"));
        auto* l = blk.getChannelPointer (0); auto* r = blk.getChannelPointer (1);
        for (size_t i = 0; i < blk.getNumSamples(); ++i)
        {
            float m = 0.5f * (l[i] + r[i]), sd = 0.5f * (l[i] - r[i]);
            m = mHigh.processSample (mMid.processSample (mLow.processSample (m)));
            if (cut) sd = sCut2.processSample (sCut1.processSample (sd));
            sd = sHigh.processSample (sMid.processSample (sd)) * sg;
            l[i] = m + sd; r[i] = m - sd;
        }
    }
};

/** Pitch: pitch correction for a vocal (phase one). It reads the whole take first (like Dead Air), finds the sung
    note at every moment, and pulls each note toward the nearest note of the song's key. Natural keeps vibrato, slides
    and scoops (each note moves as a whole); Hard snaps every moment to the note (the robotic effect). Speed is how fast
    it moves between corrections, Amount how much of the gap it closes, Tolerance how close a note may be and be left
    alone. The voice keeps its character: the shift is pitch-synchronous (PSOLA), so the formants don't move. */
class PitchEffect : public CDEffect, private juce::AsyncUpdater
{
public:
    explicit PitchEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "style", "Style", 0, 1, 0, "Natural|Hard" },
        { "speed_ms", "Speed", 0, 400, 60, "ms", 80 },
        { "amount", "Amount", 0, 1, 0.8f, "%" },
        { "tolerance_cents", "Tolerance", 0, 50, 15, "cents" },
        { "key", "Key", 0, 12, 0, "key" },
        { "scale", "Scale", 0, 3, 0, "Song|Major|Minor|All" } }, 1.0f) {}
    CDD_EFFECT (PitchEffect, "cdPitch", "Pitch", "pitch")
    ~PitchEffect() override { cancelPendingUpdate(); }
    int latencySamples() const override { return lat; }

    static constexpr double hop = 0.01;   // the pitch is read every 10 ms
    /** The sung pitch of a mono signal every 10 ms (Hz; 0 where nothing is sung). YIN, on a 12 kHz copy. */
    static std::vector<float> detect (const std::vector<float>& x, double rate)
    {
        const int D = juce::jmax (1, (int) std::lround (rate / 12000.0));
        const double r = rate / D;
        std::vector<float> y;
        {   // low-passed, then every D-th sample
            const int taps = 31; std::vector<float> h ((size_t) taps);
            const double fc = 0.45 / D;
            double sum = 0;
            for (int k = 0; k < taps; ++k)
            {
                const double m = k - (taps - 1) / 2.0, w = 0.54 - 0.46 * std::cos (2 * juce::MathConstants<double>::pi * k / (taps - 1));
                h[(size_t) k] = (float) (w * (m == 0 ? 2 * fc : std::sin (2 * juce::MathConstants<double>::pi * fc * m) / (juce::MathConstants<double>::pi * m)));
                sum += h[(size_t) k];
            }
            for (auto& v : h) v = (float) (v / sum);
            y.resize (x.size() / (size_t) D);
            for (size_t j = 0; j < y.size(); ++j)
            {
                const long c = (long) (j * (size_t) D);
                double acc = 0;
                for (int k = 0; k < taps; ++k) { const long i = c + k - taps / 2; if (i >= 0 && i < (long) x.size()) acc += h[(size_t) k] * x[(size_t) i]; }
                y[j] = (float) acc;
            }
        }
        const int W = (int) std::lround (0.04 * r), minTau = (int) (r / 1000.0), maxTau = (int) (r / 60.0);
        const int step = juce::jmax (1, (int) std::lround (hop * r));
        const size_t frames = x.size() / (size_t) juce::jmax (1, (int) std::lround (hop * rate));
        std::vector<float> f0 (frames, 0.0f);
        std::vector<double> d ((size_t) maxTau + 2);
        for (size_t f = 0; f < frames; ++f)
        {
            const long s0 = (long) f * step - W / 2;
            if (s0 < 0 || s0 + W + maxTau >= (long) y.size()) continue;
            double e = 0; for (int i = 0; i < W; ++i) e += (double) y[(size_t) (s0 + i)] * y[(size_t) (s0 + i)];
            if (e / W < 1.0e-6) continue;   // under -60 dBFS: nothing sung
            d[0] = 1; double run = 0; int tau = -1;
            for (int t = 1; t <= maxTau; ++t)
            {
                double acc = 0;
                for (int i = 0; i < W; ++i) { const double v = (double) y[(size_t) (s0 + i)] - y[(size_t) (s0 + i + t)]; acc += v * v; }
                run += acc;
                d[(size_t) t] = run > 0 ? acc * t / run : 1.0;
                if (tau < 0 && t >= minTau && t > 2 && d[(size_t) t - 1] < 0.15 && d[(size_t) t - 1] <= d[(size_t) t]) tau = t - 1;
            }
            if (tau < 0)
            {   // no dip under 0.15 (a gritty or breathy note): the deepest dip, if it's still clearly one (under 0.35),
                // or the first dip nearly as deep (the period, not a multiple of it)
                double lo = 0.35;
                for (int t = juce::jmax (minTau, 3); t < maxTau; ++t)
                    if (d[(size_t) t] < lo && d[(size_t) t] <= d[(size_t) t - 1] && d[(size_t) t] <= d[(size_t) t + 1]) { lo = d[(size_t) t]; tau = t; }
                if (tau > 0)
                    for (int t = juce::jmax (minTau, 3); t < tau; ++t)
                        if (d[(size_t) t] < lo + 0.1 && d[(size_t) t] <= d[(size_t) t - 1] && d[(size_t) t] <= d[(size_t) t + 1]) { tau = t; break; }
            }
            if (tau < 0) continue;   // no clear pitch: breath, consonant, noise
            const double a = d[(size_t) tau - 1], b = d[(size_t) tau], c = d[(size_t) tau + 1], den = a - 2 * b + c;
            const double t = tau + (std::abs (den) > 1e-12 ? juce::jlimit (-0.5, 0.5, 0.5 * (a - c) / den) : 0.0);
            f0[f] = (float) (r / t);
        }
        // a lone frame an octave off (a common slip) is smoothed out with its neighbours
        std::vector<float> out = f0;
        for (size_t f = 2; f + 2 < f0.size(); ++f)
        {
            if (f0[f] <= 0) continue;
            std::vector<float> w; for (size_t k = f - 2; k <= f + 2; ++k) if (f0[k] > 0) w.push_back (f0[k]);
            std::nth_element (w.begin(), w.begin() + (long) w.size() / 2, w.end());
            const float med = w[w.size() / 2];
            if (std::abs (std::log2 (f0[f] / med)) > 0.5) out[f] = med;
        }
        // a gap of up to 80 ms inside a note (the reading slipped, the voice didn't) is filled in from both sides
        for (size_t f = 1; f < out.size(); ++f)
        {
            if (out[f] > 0 || out[f - 1] <= 0) continue;
            size_t g = f; while (g < out.size() && out[g] <= 0) ++g;
            if (g < out.size() && g - f <= 8 && std::abs (std::log2 (out[g] / out[f - 1])) < 1.0 / 12.0)
                for (size_t j = f; j < g; ++j) out[j] = out[f - 1] * std::pow (out[g] / out[f - 1], (float) (j - f + 1) / (float) (g - f + 1));
            f = g;
        }
        return out;
    }
    /** What it does over time: the sung note and the note it ends up on (MIDI note numbers, 0 = nothing sung), every
        10 ms of the timeline. */
    struct Curve { std::vector<float> sung, cents; std::vector<char> active; int notes = 0, fixed = 0; double meanCents = 0;
                   struct Moved { double time, length, cents; };   // each note it moves: where, how long, and by how much (+ = was flat)
                   std::vector<Moved> moved; };
    std::shared_ptr<const Curve> curve() const { return std::atomic_load (&shown); }
    /** For the card: the notes it moved (and of how many), and by how much on average. */
    juce::String summary() const
    {
        auto c = curve();
        if (c == nullptr) return "reading the take";
        if (c->notes == 0) return "nothing sung";
        return juce::String (c->fixed) + " of " + juce::String (c->notes) + " notes moved, " + juce::String (c->meanCents, 0) + " cents on average";
    }
    /** The pitch classes in the key it pulls toward (0 = C). */
    std::array<bool, 12> scaleNotes() const
    {
        return scaleFor (edit, (int) std::lround (stored (indexOf ("key"))), (int) std::lround (stored (indexOf ("scale"))));
    }
    /** The pitch classes for a key setting (0 = the song's, 1-12 = C to B) and scale (0 = the song's, Major, Minor, All). */
    static std::array<bool, 12> scaleFor (te::Edit& ed, int keySetting, int sc)
    {
        std::array<bool, 12> on {};
        int root = keySetting - 1;
        bool minor = false;
        if (root < 0 || sc == 0)
        {   // the song's key (the KEY box)
            int t = 0; bool m = false;
            if (parse (ed.state.getProperty ("cdKey").toString(), t, m)) { if (root < 0) root = t; if (sc == 0) minor = m; }
            else { for (auto& v : on) v = true; return on; }   // no key yet: every note
        }
        if (sc == 3) { for (auto& v : on) v = true; return on; }
        if (sc == 2) minor = true; else if (sc == 1) minor = false;
        static const int major[] { 0, 2, 4, 5, 7, 9, 11 }, minorSteps[] { 0, 2, 3, 5, 7, 8, 10 };
        for (int k = 0; k < 7; ++k) on[(size_t) ((root + (minor ? minorSteps[k] : major[k])) % 12)] = true;
        return on;
    }

private:
    static bool parse (juce::String s, int& tonic, bool& minor)
    {
        s = s.trim().replace (" minor", "m").replace ("min", "m").replace (" major", "").replace ("maj", "");
        minor = s.length() > 1 && s.endsWithIgnoreCase ("m");
        if (minor) s = s.dropLastCharacters (1);
        static const char* sharp[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        static const char* flat[] { "C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B" };
        for (int i = 0; i < 12; ++i) if (s.equalsIgnoreCase (sharp[i]) || s.equalsIgnoreCase (flat[i])) { tonic = i; return true; }
        return false;
    }
    // the sung pitch of each take (read once per file, then kept)
    static std::map<juce::String, std::vector<float>>& cache() { static std::map<juce::String, std::vector<float>> c; return c; }
    static juce::CriticalSection& cacheLock() { static juce::CriticalSection l; return l; }
    static std::vector<float> pitchOfFile (const juce::File& f, double& rate)
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
        if (rd == nullptr || rd->sampleRate <= 0) return {};
        rate = rd->sampleRate;
        const auto key = f.getFullPathName() + "|" + juce::String (f.getSize()) + "|" + juce::String (f.getLastModificationTime().toMilliseconds());
        {
            const juce::ScopedLock sl (cacheLock());
            if (auto it = cache().find (key); it != cache().end()) return it->second;
        }
        const int n = (int) rd->lengthInSamples;
        juce::AudioBuffer<float> b ((int) juce::jmax (1u, rd->numChannels), n);
        rd->read (&b, 0, n, 0, true, true);
        std::vector<float> mono ((size_t) n);
        for (int i = 0; i < n; ++i) { float v = 0; for (int c = 0; c < b.getNumChannels(); ++c) v += b.getSample (c, i); mono[(size_t) i] = v / b.getNumChannels(); }
        auto f0 = detect (mono, rate);
        const juce::ScopedLock sl (cacheLock());
        cache()[key] = f0;
        return f0;
    }
    struct Take { double start, offset, length; std::vector<float> f0; juce::File file; };
    /** Where the takes sit on the timeline (read on the message thread; their pitch is read after). */
    std::vector<Take> takeList()
    {
        if (auto* t = dynamic_cast<te::AudioTrack*> (getOwnerTrack())) return takesOf (*t);
        return {};
    }
    static std::vector<Take> takesOf (te::AudioTrack& tr)
    {
        std::vector<Take> out;
        {
            auto* t = &tr;
            for (auto* c : t->getClips())
                if (auto* w = dynamic_cast<te::AudioClipBase*> (c))
                    if (auto f = w->getAudioFile().getFile(); f.existsAsFile())
                    {
                        const auto pos = c->getPosition();
                        out.push_back ({ pos.getStart().inSeconds(), pos.getOffset().inSeconds(), pos.getLength().inSeconds(), {}, f });
                    }
        }
        return out;
    }
    static std::vector<Take> readPitch (std::vector<Take> list)
    {
        for (auto& t : list) { double rate = 0; t.f0 = pitchOfFile (t.file, rate); }
        return list;
    }
    static bool allRead (const std::vector<Take>& list)
    {
        const juce::ScopedTryLock sl (cacheLock());
        if (! sl.isLocked()) return false;
        for (auto& t : list)
            if (cache().find (t.file.getFullPathName() + "|" + juce::String (t.file.getSize()) + "|" + juce::String (t.file.getLastModificationTime().toMilliseconds())) == cache().end())
                return false;
        return true;
    }
    struct Settings { bool hard; double speedMs, amount, tolerance; std::array<bool, 12> scale; };
    Settings settingsNow() const
    {
        return { stored (indexOf ("style")) >= 0.5f, stored (indexOf ("speed_ms")), stored (indexOf ("amount")), stored (indexOf ("tolerance_cents")), scaleNotes() };
    }
    /** The correction (cents, every 10 ms of the timeline) from the takes' pitch and the settings. */
    static std::shared_ptr<Curve> build (const std::vector<Take>& takes, const Settings& st)
    {
        auto cv = std::make_shared<Curve>();
        double end = 0; for (auto& t : takes) end = juce::jmax (end, t.start + t.length);
        const size_t frames = (size_t) std::ceil (end / hop) + 1;
        cv->sung.assign (frames, 0.0f); cv->cents.assign (frames, 0.0f); cv->active.assign (frames, 0);
        for (auto& t : takes)
            for (size_t k = 0; k < frames; ++k)
            {
                const double tl = k * hop;
                if (tl < t.start || tl >= t.start + t.length) continue;
                const auto fi = (size_t) std::lround ((tl - t.start + t.offset) / hop);
                if (fi < t.f0.size() && t.f0[fi] > 0) cv->sung[k] = (float) (69.0 + 12.0 * std::log2 (t.f0[fi] / 440.0));
            }
        auto nearest = [&st] (double midi)
        {
            double best = midi, bd = 1e9;
            for (int n = (int) std::floor (midi) - 6; n <= (int) std::ceil (midi) + 6; ++n)
                if (st.scale[(size_t) (((n % 12) + 12) % 12)] && std::abs (n - midi) < bd) { bd = std::abs (n - midi); best = n; }
            // a note well away from every note of the key (a passing note, a blue note, or the key's set wrong) isn't
            // dragged a semitone to the key: it's tuned to its own nearest note
            return st.hard || bd <= 0.7 ? best : std::round (midi);   // (Hard snaps to the key, as asked)
        };
        // smoothed sung pitch (45 ms median), for finding notes
        std::vector<float> sm (frames, 0.0f);
        for (size_t k = 0; k < frames; ++k)
        {
            if (cv->sung[k] <= 0) continue;
            std::vector<float> w; for (size_t j = k >= 2 ? k - 2 : 0; j <= k + 2 && j < frames; ++j) if (cv->sung[j] > 0) w.push_back (cv->sung[j]);
            std::nth_element (w.begin(), w.begin() + (long) w.size() / 2, w.end());
            sm[k] = w[w.size() / 2];
        }
        std::vector<float> want (frames, 0.0f);   // the move it aims for, before Speed and Amount (cents)
        double sumMoved = 0;
        for (size_t k = 0; k < frames;)
        {
            if (sm[k] <= 0) { ++k; continue; }
            size_t e = k; while (e < frames && sm[e] > 0) ++e;   // a sung phrase
            if (st.hard)
                for (size_t j = k; j < e; ++j)
                {
                    const double d = (nearest (sm[j]) - cv->sung[j]) * 100.0;
                    want[j] = (float) (std::abs (d) < st.tolerance ? 0.0 : d);
                }
            // notes: a new one where the smoothed pitch settles more than 60 cents from the current note for 60 ms
            size_t a = k;
            while (a < e)
            {
                size_t b = a + 1;
                double centre = sm[a];
                for (; b < e; ++b)
                {
                    size_t away = 0; while (b + away < e && std::abs (sm[b + away] - centre) > 0.6) ++away;
                    if (away >= 6) break;
                    centre += (sm[b] - centre) / (double) (b - a + 1);
                }
                std::vector<float> note (sm.begin() + (long) a, sm.begin() + (long) b);
                std::nth_element (note.begin(), note.begin() + (long) note.size() / 2, note.end());
                const double med = note[note.size() / 2];
                // Natural moves only held notes: long enough (120 ms) and steady (half its frames within 30 cents of the
                // middle, vibrato included). Slides, scoops and spoken or rapid passages are left as they are.
                std::vector<float> dev; for (auto v : note) dev.push_back (std::abs (v - (float) med));
                std::nth_element (dev.begin(), dev.begin() + (long) dev.size() / 2, dev.end());
                const bool held = b - a >= 12 && dev[dev.size() / 2] < 0.3f;
                const double d = (nearest (med) - med) * 100.0;
                const bool moves = std::abs (d) >= st.tolerance && (st.hard || held);
                if (b - a >= 5)
                {
                    ++cv->notes;
                    if (moves && st.amount > 0) { ++cv->fixed; sumMoved += std::abs (d) * st.amount; cv->moved.push_back ({ a * hop, (b - a) * hop, d }); }
                }
                if (! st.hard)
                    for (size_t j = a; j < b; ++j) want[j] = (float) (moves ? d : 0.0);
                a = b;
            }
            k = e;
        }
        // Speed: how fast the move follows (both ways); Amount: how much of the gap it closes
        const double coef = st.speedMs <= 0.5 ? 0.0 : std::exp (-hop * 1000.0 / st.speedMs);
        double c = 0;
        for (size_t k = 0; k < frames; ++k)
        {
            c = want[k] + (c - want[k]) * coef;
            cv->cents[k] = (float) (c * st.amount);
            cv->active[k] = (st.amount > 0 && want[k] != 0.0f) || std::abs (cv->cents[k]) >= 0.5f;   // correcting here
        }
        cv->meanCents = cv->fixed > 0 ? sumMoved / cv->fixed : 0.0;
        return cv;
    }
    void refresh()
    {
        lastSettings = settingsKey();
        for (int i = 0; i < 6; ++i) heardValues[(size_t) i] = get (i);
        auto cv = build (takes, settingsNow());
        std::atomic_store (&shown, std::shared_ptr<const Curve> (cv));
    }
    juce::String settingsKey() const
    {
        juce::String k; for (int i = 0; i < 6; ++i) k << stored (i) << ",";
        return k + edit.state.getProperty ("cdKey").toString();
    }
    void handleAsyncUpdate() override { checkSettings(); }
    std::atomic<bool> reading { false };
    void startReading (bool now)
    {
        auto list = takeList();
        if (now || allRead (list)) { takes = readPitch (std::move (list)); refresh(); return; }
        if (reading.exchange (true)) return;
        te::Plugin::Ptr self (this);
        juce::Thread::launch ([self, list]
        {
            auto read = readPitch (list);
            juce::MessageManager::callAsync ([self, read]
            {
                if (auto* me = dynamic_cast<PitchEffect*> (self.get())) { me->takes = read; me->reading = false; me->refresh(); }
            });
        });
    }
public:
    /** What Pitch would do to a track with its starting settings (Natural, the song's key), read now. MIX uses it to
        decide whether a vocal needs it at all. Message thread; reads every take (cached per file). */
    static std::shared_ptr<Curve> check (te::AudioTrack& tr)
    {
        return build (readPitch (takesOf (tr)), { false, 60.0, 0.8, 15.0, scaleFor (tr.edit, 0, 0) });
    }
    /** The card wants to show it before the song has played: the take is read now (in the background). */
    void ensureRead() { if (curve() == nullptr || takes.empty()) startReading (false); }
    bool isReading() const { return reading.load(); }
    /** The settings (or the song's key) changed: the correction is worked out again. Message thread. */
    void checkSettings()
    {
        if (settingsKey() != lastSettings) refresh();
        else for (int i = 0; i < 6; ++i) heardValues[(size_t) i] = get (i);
    }
private:
    std::array<float, 6> heardValues {};   // the settings the curve was made with (compared on the audio thread, no strings)

    std::vector<Take> takes;
    std::shared_ptr<const Curve> shown;
    juce::String lastSettings;
    int lat = 0;
    // The shifter (PSOLA). The voice's pitch periods ("epochs": the same point of the wave each cycle) are followed as
    // the sound comes in; each output pitch mark takes a two-period slice centred on the nearest epoch. Where nothing
    // is corrected the marks sit exactly on the epochs, so the voice comes out untouched (no switching, no clicks);
    // where a note is corrected the marks are spaced at the new pitch.
    static constexpr int ringSize = 1 << 15, ringMask = ringSize - 1, epochRing = 1 << 12, epochMask = epochRing - 1;
    std::vector<float> inL, inR, lp, accL, accR, wsum;
    std::vector<juce::int64> epochs;
    juce::int64 k = 0, epochCount = 0, nearest = 0, outMark = 0;
    double markAt = 0, lpState = 0, lpCoef = 0, polarity = 0;
    double timeAt0 = 0;   // the timeline time of input sample 0 (since the last jump)
    double expectTime = 0;
    bool running = false;   // since the last reset: the next block's time is known
    int tMax = 0, dflt = 0;

    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        tMax = (int) std::ceil (s.sampleRate / 60.0);
        dflt = (int) std::lround (s.sampleRate * 0.005);
        lat = (int) std::ceil (2.6 * tMax);
        lpCoef = std::exp (-2.0 * juce::MathConstants<double>::pi * 600.0 / s.sampleRate);   // epochs are found on a smoothed copy
        for (auto* v : { &inL, &inR, &lp, &accL, &accR, &wsum }) v->assign ((size_t) ringSize, 0.0f);
        epochs.assign ((size_t) epochRing, 0);
        // read the take first: a render waits for it; playback starts at once and corrects from when it's read
        startReading (offlineRenders().load() > 0 || ! juce::MessageManager::existsAndIsCurrentThread());
        resetState();
    }
    void resetState() override
    {
        for (auto* v : { &inL, &inR, &lp, &accL, &accR, &wsum }) std::fill (v->begin(), v->end(), 0.0f);
        k = 0; epochCount = 0; nearest = 0; outMark = 0; markAt = 0; lpState = 0; running = false;
        addEpoch (0);
    }
    void addEpoch (juce::int64 at) { epochs[(size_t) (epochCount & epochMask)] = at; ++epochCount; }
    juce::int64 epoch (juce::int64 i) const { return epochs[(size_t) (i & epochMask)]; }
    double timeOf (juce::int64 idx) const { return timeAt0 + (double) idx / sampleRate; }
    static float at (const std::vector<float>& v, double t) { const auto i = (long) std::lround (t / hop); return i >= 0 && i < (long) v.size() ? v[(size_t) i] : 0.0f; }
    /** The pitch period (samples) at an input sample, and whether anything's sung there. */
    int periodAt (const Curve* cv, juce::int64 idx, bool& voiced) const
    {
        const float sung = cv != nullptr ? at (cv->sung, timeOf (idx)) : 0.0f;
        voiced = sung > 0;
        return voiced ? juce::jlimit (8, tMax, (int) std::lround (sampleRate / (440.0 * std::pow (2.0, (sung - 69.0) / 12.0)))) : dflt;
    }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        for (int i = 0; i < 6; ++i)
            if (get (i) != heardValues[(size_t) i]) { triggerAsyncUpdate(); break; }   // a setting changed while playing: worked out off the audio thread
        auto cvp = std::atomic_load (&shown);
        const Curve* cv = cvp.get();
        const int n = (int) blk.getNumSamples();
        const double gap = blockTime - expectTime;
        // the engine makes up for this effect's latency by handing it the audio that much early: the input that
        // arrives with a block's time is from `lat` samples later on the timeline (without this, every correction
        // landed 43 ms late, and the start of each note got the last note's correction)
        if (! running || std::abs (gap) > 0.05) { if (traceOn().load()) trace ("pitch: jump " + juce::String (gap, 6) + " at " + juce::String (blockTime, 4)); resetState(); timeAt0 = blockTime + lat / sampleRate; }   // a jump (start, a new position, a loop)
        else if (std::abs (gap) > 1.0e-6) { if (traceOn().load()) trace ("pitch: hair " + juce::String (gap, 7) + " at " + juce::String (blockTime, 4) + " n " + juce::String (n)); timeAt0 += gap; }   // a hair off: keep going, keep the times right
        expectTime = blockTime + n / sampleRate;
        running = true;
        auto* L = blk.getChannelPointer (0);
        auto* R = blk.getNumChannels() > 1 ? blk.getChannelPointer (1) : nullptr;
        for (int i = 0; i < n; ++i, ++k)
        {
            const auto w = (size_t) (k & ringMask);
            inL[w] = L[i]; inR[w] = R != nullptr ? R[i] : L[i];
            lpState = (1.0 - lpCoef) * 0.5 * (inL[w] + inR[w]) + lpCoef * lpState;
            lp[w] = (float) lpState;
            // follow the epochs: the next is about one period after the last, at the same point of the wave
            for (;;)
            {
                const auto last = epoch (epochCount - 1);
                bool voiced = false;
                const int T = periodAt (cv, last, voiced);
                const juce::int64 centre = last + T, reach = voiced ? T / 4 : 0;
                if (centre + reach + T / 2 >= k) break;   // the cycle after it has to be in
                juce::int64 best = centre;
                if (voiced)
                {   // where the wave looks most like it did one cycle back (the same point of the cycle, every cycle)
                    double top = -1.0e30;
                    const int half = juce::jmax (4, T / 2);
                    for (juce::int64 j = centre - reach; j <= centre + reach; ++j)
                    {
                        double acc = 0;
                        for (int m = -half; m < half; m += 2)
                            acc += (double) lp[(size_t) ((last + m) & ringMask)] * lp[(size_t) ((j + m) & ringMask)];
                        if (acc > top) { top = acc; best = j; }
                    }
                }
                addEpoch (best);
            }
            const juce::int64 e = k - lat;   // the sample that goes out now
            // grains: one per output pitch mark, placed before they're heard
            while (outMark <= e + tMax)
            {
                // the input epoch nearest this mark
                if (nearest < epochCount - epochRing + 8) nearest = epochCount - epochRing + 8;
                while (nearest + 1 < epochCount && std::abs (epoch (nearest + 1) - outMark) <= std::abs (epoch (nearest) - outMark)) ++nearest;
                if (nearest + 1 >= epochCount) break;   // the epoch after this one isn't known yet: a few samples more (there's time)
                const juce::int64 c = epoch (nearest);
                const juce::int64 prev = nearest > 0 ? epoch (nearest - 1) : c - dflt, next = epoch (nearest + 1);
                const int T = juce::jlimit (8, tMax, (int) juce::jmax (c - prev, next - c));   // the slice covers both neighbours
                const float cents = cv != nullptr ? at (cv->cents, timeOf (c)) : 0.0f;
                // corrects only where a note is sung: in breaths and consonants the marks stay on the epochs (shifting
                // noise on a fixed grid of slices is what makes it buzz)
                const bool active = cv != nullptr && [&] { const auto fi = (long) std::lround (timeOf (c) / hop); return fi >= 0 && fi < (long) cv->active.size() && cv->active[(size_t) fi] && cv->sung[(size_t) fi] > 0; }();
                for (int j = -T; j <= T; ++j)
                {
                    const float h = 0.5f + 0.5f * std::cos (juce::MathConstants<float>::pi * (float) j / (float) T);
                    const auto src = (size_t) ((c + j) & ringMask), dst = (size_t) ((outMark + j) & ringMask);
                    accL[dst] += h * inL[src]; accR[dst] += h * inR[src]; wsum[dst] += h;
                }
                if (! active)
                {   // nothing to correct: the marks go back onto the epochs (gently, after a correction: no jump, no click),
                    // and once they're on them the voice comes out exactly as it went in
                    const double off = (markAt - (double) c) * 0.8;
                    markAt = (double) next + (std::abs (off) < 0.5 ? 0.0 : off);
                    outMark = juce::jmax (outMark + 1, (juce::int64) std::lround (markAt));
                }
                else
                {
                    const double r = std::pow (2.0, cents / 1200.0);
                    // the length of the very cycle this slice copies (its epoch to the next). Not the 10 ms pitch
                    // reading: that one is coarse and slips on gritty notes, and spacing the marks by it stamps its
                    // steps and slips onto the voice (the robot sound and the jumps). Cycle by cycle, a rough voice
                    // keeps its roughness: only its pitch moves
                    const double Tx = juce::jlimit (8.0, (double) tMax, (double) (next - c));
                    markAt += juce::jmax (4.0, Tx / r);
                    outMark = juce::jmax (outMark + 1, (juce::int64) std::lround (markAt));
                }
            }
            if (e < 0) { L[i] = 0; if (R != nullptr) R[i] = 0; continue; }
            const auto o = (size_t) (e & ringMask);
            // the slices' windows add up to about one; where they add up to less (between slices spaced wider than they
            // are long) the sound isn't blown up to make up for it, which would turn the joins into clicks
            const float ws = wsum[o], norm = 1.0f / juce::jmax (0.75f, ws);
            L[i] = ws > 1.0e-3f ? accL[o] * norm : inL[o];
            if (R != nullptr) R[i] = ws > 1.0e-3f ? accR[o] * norm : inR[o];
            accL[o] = accR[o] = wsum[o] = 0.0f;
        }
    }
};

/** Flatliner, the leveler: rides the track's level like a hand on the fader, phrase by phrase, within RANGE dB:
    quiet lines come up and loud ones come down, smoother than a compressor. SECTIONS on (the default): it aims at
    where the track has sat over the last few seconds, so it evens out the phrases while a louder chorus stays louder;
    off: one fixed TARGET. Below GATE (breaths, gaps) it holds. Cuts move faster than boosts. Same engine as the
    Flatliner plugin.
    In Crucible it also reads the takes ahead (once per file, in the background) and plans its moves over the whole
    take, so a phrase that fades at the end is already coming up as it fades, instead of the fader still climbing back
    from the loud words before it. Played live (Sections off, or a take not read yet) it rides as the plugin does. */
class RiderEffect : public CDEffect, private juce::AsyncUpdater
{
public:
    explicit RiderEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "target_db", "Target", -40, 0, -18, "dB" },
        { "range_db", "Range", 0, 18, 6, "dB" },
        { "speed", "Speed", 0, 1, 0.5f, "%" },
        { "gate_db", "Gate", -80, -20, -55, "dB" },
        { "sections", "Sections", 0, 1, 1, "Off|On" },
        { "output_db", "Output", -12, 12, 0, "dB" } }, 1.0f) {}
    CDD_EFFECT (RiderEffect, "cdRider", "Leveler (Flatliner)", "leveler")
    ~RiderEffect() override { cancelPendingUpdate(); }
    int latencySamples() const override { return lat; }
    /** Where the fader is now (dB): cuts below 0, boosts above. */
    float rideDb() const { return planned.load() ? plannedDb.load() : engine.faderDb.load(); }

    static constexpr double hop = 0.01;   // the plan has a fader position every 10 ms of the timeline
    /** The level of a mono signal every 10 ms (dB), heard as Flatliner hears it: 120 Hz high-pass, 10 ms mean square,
        15 ms attack, 150 ms release. */
    static std::vector<float> levelOf (const std::vector<float>& x, double rate)
    {
        const double hpC = 1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi * 120.0 / rate), fC = 1.0 - std::exp (-1.0 / (0.010 * rate)),
                     aC = 1.0 - std::exp (-1.0 / (0.015 * rate)), rC = 1.0 - std::exp (-1.0 / (0.150 * rate));
        const int step = juce::jmax (1, (int) std::lround (hop * rate));
        std::vector<float> out (x.size() / (size_t) step + 1, -100.0f);
        double hp = 0, fast = 0, ms = 0;
        for (size_t i = 0; i < x.size(); ++i)
        {
            hp += hpC * (x[i] - hp);
            const double y = x[i] - hp;
            fast += fC * (y * y - fast);
            ms += (fast > ms ? aC : rC) * (fast - ms);
            if (i % (size_t) step == 0) out[i / (size_t) step] = (float) (10.0 * std::log10 (ms + 1.0e-10));
        }
        return out;
    }
    struct Plan { std::vector<float> fader; };   // dB, every 10 ms of the timeline
    struct PlanSettings { float rangeDb, speed, gateDb; };
    /** The fader over the whole timeline, from the takes' levels (dB every 10 ms of the timeline, -100 where nothing
        plays). It aims at where the track sits over ~6 s around each moment (centred: before and after), holds below
        the gate, and its moves are smoothed both ways in time, so it starts moving before a change, not after.
        Boosts ease in over ~60% of the live rider's boost time, cuts over its cut time (Speed). Public for the tests. */
    static std::vector<float> planFader (const std::vector<float>& level, const PlanSettings& st)
    {
        const size_t n = level.size();
        std::vector<float> fader (n, 0.0f);
        if (n == 0) return fader;
        const int win = (int) std::lround (6.0 / hop);
        std::vector<double> sum (n + 1, 0.0), cnt (n + 1, 0.0);
        for (size_t k = 0; k < n; ++k)
        {
            const bool on = level[k] > st.gateDb;
            sum[k + 1] = sum[k] + (on ? level[k] : 0.0); cnt[k + 1] = cnt[k] + (on ? 1.0 : 0.0);
        }
        std::vector<float> want (n, 0.0f);
        float last = 0.0f;
        for (size_t k = 0; k < n; ++k)
        {
            if (level[k] > st.gateDb)
            {
                const size_t a = k >= (size_t) win / 2 ? k - (size_t) win / 2 : 0, b = juce::jmin (n, k + (size_t) win / 2 + 1);
                const double line = (sum[b] - sum[a]) / juce::jmax (1.0, cnt[b] - cnt[a]);
                last = juce::jlimit (-st.rangeDb, st.rangeDb, (float) (line - level[k]));
            }
            want[k] = last;   // gate closed: hold
        }
        const float s = juce::jlimit (0.0f, 1.0f, st.speed);
        const double downS = 0.001 * (400.0 + (25.0 - 400.0) * s), upS = 0.6 * 0.001 * (1800.0 + (120.0 - 1800.0) * s);
        auto pass = [&] (bool back)
        {
            std::vector<float> y (n);
            double g = back ? want[n - 1] : want[0];
            for (size_t j = 0; j < n; ++j)
            {
                const size_t k = back ? n - 1 - j : j;
                const double c = juce::jmin (1.0, hop / (want[k] < g ? downS : upS));
                g += (want[k] - g) * c; y[k] = (float) g;
            }
            return y;
        };
        const auto f = pass (false), bk = pass (true);
        for (size_t k = 0; k < n; ++k) fader[k] = 0.5f * (f[k] + bk[k]);
        return fader;
    }

private:
    flat::Engine engine;
    int lat = 0;
    std::atomic<bool> planned { false };
    std::atomic<float> plannedDb { 0.0f };
    struct Take { double start, offset, length; std::vector<float> level; juce::File file; };
    std::vector<Take> takes;
    std::shared_ptr<const Plan> plan;
    std::array<float, 4> planFor { -1, -1, -1, -1 };   // range, speed, gate, sections the plan was made with
    std::atomic<bool> reading { false };
    juce::CriticalSection takesLock;   // takes are set on a render's thread or the message thread

    flat::Params riderParams (bool ride) const
    {
        flat::Params q;
        q.targetDb = p ("target_db"); q.rangeDb = p ("range_db"); q.speed = juce::jlimit (0.0f, 1.0f, p ("speed"));
        q.gateDb = p ("gate_db"); q.follow = p ("sections") >= 0.5f; q.outputDb = p ("output_db");
        q.lookaheadMs = 10.0f; q.music = 0.0f; q.ride = ride;
        return q;
    }
    static juce::String keyOf (const juce::File& f)
    {
        return f.getFullPathName() + "|" + juce::String (f.getSize()) + "|" + juce::String (f.getLastModificationTime().toMilliseconds());
    }
    static std::map<juce::String, std::vector<float>>& cache() { static std::map<juce::String, std::vector<float>> c; return c; }
    static juce::CriticalSection& cacheLock() { static juce::CriticalSection l; return l; }
    static std::vector<float> levelOfFile (const juce::File& f)
    {
        const auto key = keyOf (f);
        {
            const juce::ScopedLock sl (cacheLock());
            if (auto it = cache().find (key); it != cache().end()) return it->second;
        }
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
        if (rd == nullptr || rd->sampleRate <= 0) return {};
        const int n = (int) rd->lengthInSamples;
        juce::AudioBuffer<float> b ((int) juce::jmax (1u, rd->numChannels), n);
        rd->read (&b, 0, n, 0, true, true);
        std::vector<float> mono ((size_t) n);
        for (int i = 0; i < n; ++i) { float v = 0; for (int c = 0; c < b.getNumChannels(); ++c) v += b.getSample (c, i); mono[(size_t) i] = v / b.getNumChannels(); }
        auto lv = levelOf (mono, rd->sampleRate);
        const juce::ScopedLock sl (cacheLock());
        cache()[key] = lv;
        return lv;
    }
    std::vector<Take> takeList()
    {
        std::vector<Take> out;
        if (auto* t = dynamic_cast<te::AudioTrack*> (getOwnerTrack()))
            for (auto* c : t->getClips())
                if (auto* w = dynamic_cast<te::AudioClipBase*> (c))
                    if (auto f = w->getAudioFile().getFile(); f.existsAsFile())
                    {
                        const auto pos = c->getPosition();
                        out.push_back ({ pos.getStart().inSeconds(), pos.getOffset().inSeconds(), pos.getLength().inSeconds(), {}, f });
                    }
        return out;
    }
    static std::vector<Take> readLevels (std::vector<Take> list) { for (auto& t : list) t.level = levelOfFile (t.file); return list; }
    static bool allRead (const std::vector<Take>& list)
    {
        const juce::ScopedTryLock sl (cacheLock());
        if (! sl.isLocked()) return false;
        for (auto& t : list) if (cache().find (keyOf (t.file)) == cache().end()) return false;
        return true;
    }
    /** The plan from the takes and the settings now. Message thread (or a render's own thread). */
    void refresh()
    {
        const PlanSettings st { stored (indexOf ("range_db")), stored (indexOf ("speed")), stored (indexOf ("gate_db")) };
        planFor = { st.rangeDb, st.speed, st.gateDb, stored (indexOf ("sections")) };
        const juce::ScopedLock sl (takesLock);
        double end = 0; for (auto& t : takes) end = juce::jmax (end, t.start + t.length);
        std::shared_ptr<Plan> pl;
        if (! takes.empty() && end > 0)
        {
            const size_t frames = (size_t) std::ceil (end / hop) + 1;
            std::vector<float> level (frames, -100.0f);
            for (auto& t : takes)
                for (size_t k = 0; k < frames; ++k)
                {
                    const double tl = k * hop;
                    if (tl < t.start || tl >= t.start + t.length) continue;
                    const auto fi = (size_t) std::lround ((tl - t.start + t.offset) / hop);
                    if (fi < t.level.size()) level[k] = t.level[fi];
                }
            pl = std::make_shared<Plan>();
            pl->fader = planFader (level, st);
        }
        std::atomic_store (&plan, std::shared_ptr<const Plan> (pl));
        trace ("rider: planned " + juce::String (takes.size()) + " takes, " + juce::String (pl != nullptr ? (int) pl->fader.size() : -1) + " frames");
    }
    void startReading (bool now)
    {
        auto list = takeList();
        if (now || allRead (list)) { { auto read = readLevels (std::move (list)); const juce::ScopedLock sl (takesLock); takes = std::move (read); } refresh(); return; }
        if (reading.exchange (true)) return;
        te::Plugin::Ptr self (this);
        juce::Thread::launch ([self, list]
        {
            auto read = readLevels (list);
            juce::MessageManager::callAsync ([self, read]
            {
                if (auto* me = dynamic_cast<RiderEffect*> (self.get())) { { const juce::ScopedLock sl (me->takesLock); me->takes = read; } me->reading = false; me->refresh(); }
            });
        });
    }
    void handleAsyncUpdate() override { refresh(); }
    bool settingsMoved() const
    {
        return std::abs (get (indexOf ("range_db")) - planFor[0]) > 1.0e-4f || std::abs (get (indexOf ("speed")) - planFor[1]) > 1.0e-4f
            || std::abs (get (indexOf ("gate_db")) - planFor[2]) > 1.0e-4f || std::abs (get (indexOf ("sections")) - planFor[3]) > 1.0e-4f;
    }
    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        engine.prepare (s.sampleRate, (int) s.maximumBlockSize);
        engine.setParams (riderParams (true), true);
        lat = engine.getLatency();
        trace ("rider: prepare, offline " + juce::String (offlineRenders().load()) + ", message thread " + juce::String ((int) juce::MessageManager::existsAndIsCurrentThread()));
        startReading (offlineRenders().load() > 0 || ! juce::MessageManager::existsAndIsCurrentThread());
    }
    void resetState() override { engine.prepare (sampleRate, maxBlock); engine.setParams (riderParams (true), true); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const bool follow = p ("sections") >= 0.5f;
        auto pl = std::atomic_load (&plan);
        if (pl != nullptr && settingsMoved()) triggerAsyncUpdate();   // the plan is redone off the audio thread
        const bool usePlan = follow && pl != nullptr && ! pl->fader.empty();
        planned = usePlan;
        engine.setParams (riderParams (! usePlan));   // with the plan: the engine only delays the audio (its look-ahead)
        float* ch[2] = { blk.getChannelPointer (0), blk.getNumChannels() > 1 ? blk.getChannelPointer (1) : nullptr };
        const int n = (int) blk.getNumSamples();
        engine.process (ch, blk.getNumChannels() > 1 ? 2 : 1, nullptr, 0, n);
        if (! usePlan) return;
        // the engine's delay and the engine's latency cancel: what comes out now is the audio at this block's time
        const auto& f = pl->fader;
        float last = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const double pos = (blockTime + i / sampleRate) / hop;
            const auto k = (size_t) juce::jmax (0.0, std::floor (pos));
            const float a = k < f.size() ? f[k] : 0.0f, b = k + 1 < f.size() ? f[k + 1] : a;
            last = a + (b - a) * (float) (pos - std::floor (pos));
            const float g = juce::Decibels::decibelsToGain (last);
            for (int c = 0; c < (int) blk.getNumChannels(); ++c) blk.getChannelPointer ((size_t) c)[i] *= g;
        }
        plannedDb = last;
    }
};

/** Dead Air, the guitar gate: while the guitar plays it does nothing at all; between notes it shuts the amp's hum,
    hiss and buzz out. A palm mute or choke clamps it within a few milliseconds; a ringing note is followed down
    through its harmonics and let go gently (RELEASE: Natural to Tight). Before playing it reads the whole take and
    learns the amp's noise from its longest quiet stretch, so the first gap is already clean. 5 ms look-ahead, so
    attacks are never clipped. Same engine as the Dead Air plugin. HEAR REMOVED plays only what it takes out. */
class DeadAirEffect : public CDEffect
{
public:
    explicit DeadAirEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "release", "Release", 0, 1, 0.35f, "%" },   // 0 natural (gentle tails), 1 tight
        { "hear_removed", "Hear removed", 0, 1, 0, "Off|On" } }, 1.0f) {}
    CDD_EFFECT (DeadAirEffect, "cdDeadAir", "Gate (Dead Air)", "deadair")
    int latencySamples() const override { return lat; }
    /** What it has learned about the noise (dBFS), and whether it knows it yet. */
    float noiseFloorDb() const { return engine.tele.floorDb.load(); }
    bool knowsTheNoise() const { return engine.isLearned(); }
    /** 0 listening, 1 playing, 2 letting go, 3 shut (dead air). */
    int gateState() const { return engine.tele.state.load(); }
    /** Its view of the sound for the panel: what comes in, what gets through and the learned noise, per FFT bin (dB). */
    int bins() const { return engine.tele.numBins.load(); }
    float binHz() const { return engine.tele.binHz.load(); }
    float inBinDb (int b) const { return engine.tele.inSpec[b].load(); }
    float outBinDb (int b) const { return engine.tele.outSpec[b].load(); }
    float noiseBinDb (int b) const { return engine.tele.noiseSpec[b].load(); }
    /** How far it turned the sound down at most since the last call (dB, 0 = untouched). */
    float takeCutDb() { return cutDb.exchange (0.0f); }

    /** The noise learned from the takes on this track (read once per file, then kept). Public for the tests. */
    static bkill::NoiseProfile learnFromFiles (const juce::Array<juce::File>& files, double rate)
    {
        bkill::NoiseProfile best;
        for (auto& f : files)
        {
            const auto key = keyOf (f, rate);
            bkill::NoiseProfile prof;
            {
                const juce::ScopedLock sl (cacheLock());
                auto it = cache().find (key);
                if (it != cache().end()) prof = it->second;
                else
                {
                    prof = learnFromFile (f, rate);
                    cache()[key] = prof;
                }
            }
            if (prof.valid() && (! best.valid() || prof.quietSeconds > best.quietSeconds)) best = prof;
        }
        return best;
    }

private:
    bkill::Engine engine;
    int lat = 0;
    struct Slot { bkill::NoiseProfile profile; std::atomic<bool> ready { false }; };
    std::shared_ptr<Slot> slot;
    std::atomic<float> cutDb { 0.0f };

    static juce::String keyOf (const juce::File& f, double rate)
    {
        return f.getFullPathName() + "|" + juce::String (f.getSize()) + "|" + juce::String (f.getLastModificationTime().toMilliseconds()) + "|" + juce::String (rate, 1);
    }
    static bool allKnown (const juce::Array<juce::File>& files, double rate)
    {
        const juce::ScopedTryLock sl (cacheLock());   // busy reading another take: not known yet
        if (! sl.isLocked()) return false;
        for (auto& f : files) if (cache().find (keyOf (f, rate)) == cache().end()) return false;
        return true;
    }

    static std::map<juce::String, bkill::NoiseProfile>& cache() { static std::map<juce::String, bkill::NoiseProfile> c; return c; }
    static juce::CriticalSection& cacheLock() { static juce::CriticalSection l; return l; }
    static bkill::NoiseProfile learnFromFile (const juce::File& f, double rate)
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
        if (r == nullptr || std::abs (r->sampleRate - rate) > 0.5) return {};   // another rate: it learns as it plays
        bkill::Engine e;
        e.prepare (r->sampleRate);
        e.setCaptureBest (true);
        const int chans = juce::jlimit (1, 2, (int) r->numChannels), block = 16384;
        juce::AudioBuffer<float> buf (chans, block);
        for (juce::int64 pos = 0; pos < r->lengthInSamples; pos += block)
        {
            const int n = (int) juce::jmin ((juce::int64) block, r->lengthInSamples - pos);
            r->read (&buf, 0, n, pos, true, chans > 1);
            e.process (buf.getWritePointer (0), chans > 1 ? buf.getWritePointer (1) : nullptr, n);
        }
        return e.takeBestProfile();
    }
    juce::Array<juce::File> takeFiles()
    {
        juce::Array<juce::File> files;
        if (auto* t = dynamic_cast<te::AudioTrack*> (getOwnerTrack()))
            for (auto* c : t->getClips())
                if (auto* w = dynamic_cast<te::AudioClipBase*> (c))
                    if (auto f = w->getAudioFile().getFile(); f.existsAsFile()) files.addIfNotAlreadyThere (f);
        return files;
    }
    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        engine.prepare (s.sampleRate);
        lat = engine.latencySamples();
        // Reading a long take takes a moment. A render waits for it (the result must not depend on timing); playback
        // starts at once, listening as it plays, and the take's noise is used from the next start of playback.
        const auto files = takeFiles();
        const double rate = s.sampleRate;
        auto sl = std::make_shared<Slot>();
        slot = sl;
        if (offlineRenders().load() > 0 || ! juce::MessageManager::existsAndIsCurrentThread() || allKnown (files, rate))
        {
            sl->profile = learnFromFiles (files, rate);
            sl->ready = true;
        }
        else
            juce::Thread::launch ([sl, files, rate] { sl->profile = learnFromFiles (files, rate); sl->ready = true; });
        resetState();
    }
    void resetState() override
    {
        engine.prepare (sampleRate);
        engine.setTightness (juce::jlimit (0.0f, 1.0f, p ("release")));
        if (slot != nullptr && slot->ready.load() && slot->profile.valid()) engine.primeWith (slot->profile);
    }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        engine.setTightness (juce::jlimit (0.0f, 1.0f, p ("release")));
        engine.setListenRemoved (p ("hear_removed") >= 0.5f);
        engine.process (blk.getChannelPointer (0), blk.getNumChannels() > 1 ? blk.getChannelPointer (1) : nullptr, (int) blk.getNumSamples());
        const float cut = engine.tele.removedDb.load();
        float prev = cutDb.load();
        while (cut > prev && ! cutDb.compare_exchange_weak (prev, cut)) {}
    }
};

/** Noise and hum removal: notches out mains hum (50 or 60 Hz and its harmonics), and turns down the steady hiss
    under the playing. It learns the noise floor by itself from the quiet moments, so sustain and palm mutes stay. */
class DenoiseEffect : public CDEffect
{
public:
    explicit DenoiseEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "hum", "Hum (0 off, 1 = 50 Hz, 2 = 60 Hz)", 0, 2, 0, "" },
        { "hiss_db", "Hiss reduction", 0, 30, 12, "dB" },
        { "sensitivity_db", "Above the noise by", 0, 12, 6, "dB" } }, 1.0f) {}
    CDD_EFFECT (DenoiseEffect, "cdDenoise", "Noise Removal", "denoise")
    int latencySamples() const override { return N; }
private:
    static constexpr int order = 11, N = 1 << order, hop = N / 4, harmonics = 6;
    juce::dsp::FFT fft { order };
    std::vector<float> win, in[2], out[2], work, floorMag, gainS, mag, psd, subMin;
    std::array<std::vector<float>, 6> history;   // 6 stretches of ~0.75 s
    int subCount = 0, histPos = 0, histFilled = 0, framesSeen = 0;
    static constexpr int subLen = 64;
    int count = 0;
    bool learnt = false;
    juce::dsp::IIR::Filter<float> notch[harmonics][2];
    int lastHum = -1;
    void prepare (const juce::dsp::ProcessSpec&) override
    {
        win.resize (N);
        for (int i = 0; i < N; ++i) win[(size_t) i] = std::sqrt (0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * i / N));
        for (int c = 0; c < 2; ++c) { in[c].assign (N, 0.0f); out[c].assign (N, 0.0f); }
        work.assign ((size_t) N * 2, 0.0f);
        floorMag.assign (N / 2 + 1, 0.0f); gainS.assign (N / 2 + 1, 1.0f); mag.assign (N / 2 + 1, 0.0f); psd.assign (N / 2 + 1, 0.0f);
        subMin.assign (N / 2 + 1, 1.0e30f);
        for (auto& h : history) h.assign (N / 2 + 1, 1.0e30f);
        resetState();
    }
    void resetState() override
    {
        for (int c = 0; c < 2; ++c) { std::fill (in[c].begin(), in[c].end(), 0.0f); std::fill (out[c].begin(), out[c].end(), 0.0f); }
        std::fill (floorMag.begin(), floorMag.end(), 0.0f); std::fill (gainS.begin(), gainS.end(), 1.0f);
        count = 0; learnt = false; lastHum = -1; subCount = 0; histPos = 0; histFilled = 0; framesSeen = 0;
        std::fill (subMin.begin(), subMin.end(), 1.0e30f);
        for (auto& h : notch) for (auto& f : h) f.reset();
    }
    void frame (int chans)
    {
        const int bins = N / 2 + 1;
        const float minGain = juce::Decibels::decibelsToGain (-p ("hiss_db"));
        const float sens = juce::Decibels::decibelsToGain (p ("sensitivity_db"));
        // the level in each bin, both channels together
        std::fill (mag.begin(), mag.end(), 0.0f);
        std::vector<std::vector<float>> spec ((size_t) chans);
        for (int c = 0; c < chans; ++c)
        {
            std::fill (work.begin(), work.end(), 0.0f);
            for (int i = 0; i < N; ++i) work[(size_t) i] = in[c][(size_t) i] * win[(size_t) i];
            fft.performRealOnlyForwardTransform (work.data(), false);   // the full spectrum: the inverse needs both halves
            spec[(size_t) c] = work;
            for (int k = 0; k < bins; ++k) mag[(size_t) k] += std::hypot (work[(size_t) (2 * k)], work[(size_t) (2 * k + 1)]) / (float) chans;
        }
        // each bin's level averaged over a few looks, and the noise floor under it: drops quickly to the
        // quietest the bin gets, creeps back up slowly (so it follows a changing noise, never the playing)
        for (int k = 0; k < bins; ++k)
        {
            float& ps = psd[(size_t) k];
            const float m2 = mag[(size_t) k] * mag[(size_t) k];
            ps = (learnt && ps > 1.0e-20f) ? 0.75f * ps + 0.25f * m2 : m2;
            // the lowest it has been over the last few seconds (silence aside): that's the noise
            float& cur = subMin[(size_t) k];
            if (ps > 1.0e-20f && framesSeen > N / hop + 8) cur = juce::jmin (cur, ps);   // not while sound is still arriving
        }
        learnt = true;
        {   // frames only count once there's been sound for a while (the start of a render is part silence)
            float e = 0; for (int k = 1; k < bins; ++k) e += mag[(size_t) k];
            framesSeen = e > 1.0e-6f ? framesSeen + 1 : 0;
        }
        if (++subCount >= subLen)
        {   // a new stretch: remember this one's lows, forget the oldest
            subCount = 0;
            history[(size_t) histPos] = subMin;
            histPos = (histPos + 1) % (int) history.size();
            histFilled = juce::jmin ((int) history.size(), histFilled + 1);
            std::fill (subMin.begin(), subMin.end(), 1.0e30f);
        }
        for (int k = 0; k < bins; ++k)
        {
            float m = subMin[(size_t) k];
            for (int h = 0; h < histFilled; ++h) m = juce::jmin (m, history[(size_t) h][(size_t) k]);
            floorMag[(size_t) k] = m < 1.0e29f ? m * 2.0f : 0.0f;   // the lows of a noisy bin sit about 3 dB under its average
        }
        // how much of each bin is noise (Wiener-style); smoothed in time and across neighbours so it doesn't warble
        for (int k = 0; k < bins; ++k)
        {
            const float ps = psd[(size_t) k], noise = floorMag[(size_t) k] * sens * sens;
            float g = ps > 1e-18f ? juce::jlimit (minGain, 1.0f, 1.0f - noise / ps) : minGain;
            float& gs = gainS[(size_t) k];
            gs = g > gs ? 0.5f * gs + 0.5f * g : 0.85f * gs + 0.15f * g;   // opens quickly, closes slowly
        }
        for (int c = 0; c < chans; ++c)
        {
            auto& w = spec[(size_t) c];
            for (int k = 0; k < bins; ++k)
            {
                const float g = (gainS[(size_t) juce::jmax (0, k - 1)] + gainS[(size_t) k] + gainS[(size_t) juce::jmin (bins - 1, k + 1)]) / 3.0f;
                w[(size_t) (2 * k)] *= g; w[(size_t) (2 * k + 1)] *= g;
                if (k > 0 && k < N / 2) { w[(size_t) (2 * (N - k))] *= g; w[(size_t) (2 * (N - k) + 1)] *= g; }   // its mirror
            }
            fft.performRealOnlyInverseTransform (w.data());
            std::memmove (out[c].data(), out[c].data() + hop, sizeof (float) * (size_t) (N - hop));
            std::fill (out[c].begin() + (N - hop), out[c].end(), 0.0f);
            for (int i = 0; i < N; ++i) out[c][(size_t) i] += w[(size_t) i] * win[(size_t) i] * 0.5f;   // sqrt-Hann twice at 75% overlap sums to 2
            std::memmove (in[c].data(), in[c].data() + hop, sizeof (float) * (size_t) (N - hop));
        }
    }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const int chans = juce::jmin (2, (int) blk.getNumChannels()), n = (int) blk.getNumSamples();
        const int hum = juce::roundToInt (p ("hum"));
        if (hum != lastHum)
        {
            lastHum = hum;
            const double base = hum == 1 ? 50.0 : 60.0;
            for (int h = 0; h < harmonics; ++h)
                if (hum > 0 && base * (h + 1) < sampleRate * 0.45)
                {
                    auto c = juce::dsp::IIR::Coefficients<float>::makeNotch (sampleRate, base * (h + 1), 45.0f);   // narrow, so notes near the hum keep their level
                    for (auto& f : notch[h]) *f.coefficients = *c;
                }
        }
        const bool hissOn = p ("hiss_db") > 0.05f;
        for (int i = 0; i < n; ++i)
        {
            for (int c = 0; c < chans; ++c)
            {
                float x = blk.getSample (c, i);
                if (hum > 0)
                    for (int h = 0; h < harmonics; ++h)
                        if ((hum == 1 ? 50.0 : 60.0) * (h + 1) < sampleRate * 0.45) x = notch[h][c].processSample (x);
                in[c][(size_t) (N - hop + count)] = x;
                blk.setSample (c, i, out[c][(size_t) count]);
            }
            if (++count == hop)
            {
                count = 0;
                if (hissOn) frame (chans);
                else
                    for (int c = 0; c < chans; ++c)
                    {   // no hiss reduction: the sound passes through the same delay, untouched
                        std::memmove (out[c].data(), out[c].data() + hop, sizeof (float) * (size_t) (N - hop));
                        std::memcpy (out[c].data() + (N - hop), in[c].data(), sizeof (float) * (size_t) hop);
                        std::memmove (in[c].data(), in[c].data() + hop, sizeof (float) * (size_t) (N - hop));
                    }
            }
        }
    }
};

/** The input trim: the first thing on every track. Claude sets it so each stem reaches its chain at the same
    healthy level (gain staging), so compressors and the other level-driven effects respond as they're set. */
class TrimEffect : public CDEffect
{
public:
    explicit TrimEffect (te::PluginCreationInfo i) : CDEffect (i, { { "gain_db", "Trim", -24, 24, 0, "dB" } }, 1.0f) {}
    static const char* getPluginName() { return "Input Trim"; }
    static inline const char* xmlTypeName = "cdTrim";
    // (the master bus can hold up to three trims with different jobs: each says which)
    juce::String getName() const override
    {
        return (bool) state["cdMixLevel"] ? "Mix Level" : (bool) state["cdMastering"] ? "Master Input" : state.hasProperty ("cdSectionLevel") ? "Section Level" : "Input Trim";
    }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getName(); }
    const char* kind() const override { return "trim"; }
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

/** Castle Danger Saturation (SaturationEngine.h): Tape, Tube, Transistor or Console, at 4x the sample rate, with an
    auto gain that keeps it as loud as what goes in. One saved before the modes keeps its old sound exactly (a plain
    tanh at the session's rate), delayed by the same few samples so the timing never changes. */
class SaturationEffect : public CDEffect
{
public:
    explicit SaturationEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "mode", "Mode", 0, 3, 0, sat::modeChoices() },
        { "drive_db", "Drive", 0, 36, 12, "dB" },
        { "tone_hz", "Tone", 1000, 20000, 12000, "Hz", 6000 },
        { "auto_gain", "Auto gain", 0, 1, 0, "Off|On" },
        { "output_db", "Output", -24, 6, -6, "dB" } }, 1.0f)
    {   // opened from a session saved before the modes: its settings are there but no mode
        if (! state.hasProperty ("mode") && (state.hasProperty ("drive_db") || state.hasProperty ("output_db") || state.hasProperty ("tone_hz")))
            state.setProperty (beforeModesId, true, nullptr);
    }
    CDD_EFFECT (SaturationEffect, "cdSaturation", "Saturation", "saturation")
    static inline const juce::Identifier beforeModesId { "cdBeforeModes" };
    bool fromBeforeModes() const { return (bool) state.getProperty (beforeModesId, false); }
    void modeChosen() { state.removeProperty (beforeModesId, nullptr); }
    /** A new one (not from an older session): Tape, 6 dB of drive, as loud as it went in. */
    void startNew()
    {
        setQuietly (indexOf ("mode"), (float) sat::tape); setQuietly (indexOf ("drive_db"), 6.0f);
        setQuietly (indexOf ("auto_gain"), 1.0f); setQuietly (indexOf ("output_db"), 0.0f);
    }
    sat::Settings settings() const
    {
        sat::Settings st;
        st.mode = juce::jlimit (0, 3, juce::roundToInt (p ("mode")));
        st.driveDb = p ("drive_db"); st.toneHz = p ("tone_hz"); st.outputDb = p ("output_db"); st.autoGain = p ("auto_gain") > 0.5f;
        return st;
    }
    int latencySamples() const override { return lat; }
private:
    sat::Engine engine;
    int lat = 0;
    juce::dsp::IIR::Filter<float> lp[2];   // the old sound's tone
    float lastTone = -1;
    std::vector<float> delay[2];
    int dPos = 0;
    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        engine.prepare (s.sampleRate, (int) s.maximumBlockSize);
        lat = engine.latency();
        for (auto& d : delay) d.assign ((size_t) juce::jmax (1, lat), 0.0f);
        dPos = 0;
        for (auto& f : lp) f.reset();
        lastTone = -1;
    }
    void resetState() override { engine.reset(); for (auto& f : lp) f.reset(); for (auto& d : delay) std::fill (d.begin(), d.end(), 0.0f); }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        if (! fromBeforeModes()) { engine.process (blk, settings()); return; }
        // the old saturation, exactly, then delayed to match the new one's timing
        const float tone = p ("tone_hz");
        if (tone != lastTone)
        {
            lastTone = tone;
            auto c = juce::dsp::IIR::Coefficients<float>::makeLowPass (sampleRate, juce::jmin ((double) tone, sampleRate * 0.45));
            for (auto& f : lp) *f.coefficients = *c;
        }
        const float drive = juce::Decibels::decibelsToGain (p ("drive_db")), out = juce::Decibels::decibelsToGain (p ("output_db"));
        const int chans = (int) juce::jmin ((size_t) 2, blk.getNumChannels());
        int pos = dPos;
        for (int ch = 0; ch < chans; ++ch)
        {
            auto* d = blk.getChannelPointer ((size_t) ch);
            pos = dPos;
            for (size_t i = 0; i < blk.getNumSamples(); ++i)
            {
                const float y = lp[ch].processSample (std::tanh (d[i] * drive)) * out;
                if (lat > 0) { d[i] = delay[ch][(size_t) pos]; delay[ch][(size_t) pos] = y; pos = (pos + 1) % lat; }
                else d[i] = y;
            }
        }
        dPos = pos;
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
    F detect[2];
    eqd::Biquad cut[2];
    float env[2] {}, lastHz[2] { -1, -1 }, lastQ[2] {}, lastCut[2] { 99, 99 };
    void prepare (const juce::dsp::ProcessSpec&) override { resetState(); }
    void resetState() override
    {
        for (auto& d : detect) d.reset();
        for (auto& b : cut) b.reset();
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
                if (std::abs (c - lastCut[b]) > 0.02f)
                {   // the cut glides there over these samples (no steps to hear)
                    const bool first = lastCut[b] > 98.0f;
                    lastCut[b] = c;
                    const auto co = eqd::design (eqd::bell, sampleRate, f, q, juce::Decibels::decibelsToGain (-c));
                    if (first) cut[b].set (co); else cut[b].glideTo (co, len);
                }
                float* ptrs[2] { blk.getChannelPointer (0) + pos, chans > 1 ? blk.getChannelPointer (1) + pos : nullptr };
                cut[b].process (ptrs, juce::jmin (2, chans), len);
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
    eqd::Biquad shelf;
    float env = 0, lastDuck = -1, lastHz = -1, gainNow = 1;
    void prepare (const juce::dsp::ProcessSpec&) override { resetState(); }
    void resetState() override { shelf.reset(); env = 0; lastDuck = -1; lastHz = -1; gainNow = 1; }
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
            if (std::abs (duck - lastDuck) > 0.03f || hz != lastHz)
            {
                const bool first = lastDuck < 0;
                lastDuck = duck; lastHz = hz;
                const auto c = eqd::design (eqd::lowShelf, sampleRate, juce::jmin ((double) hz, sampleRate * 0.45), 0.71, juce::Decibels::decibelsToGain (-duck));
                if (first) shelf.set (c); else shelf.glideTo (c, len);
            }
            float* ptrs[2] { blk.getChannelPointer (0) + pos, chans > 1 ? blk.getChannelPointer (1) + pos : nullptr };
            shelf.process (ptrs, juce::jmin (2, chans), len);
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
    juce::dsp::IIR::Filter<float> detect, detectR;
    eqd::Biquad shelf;
    float envS = 0, envF = 0, lastCut = -1, lastHz = -1;
    juce::AudioBuffer<float> orig;
    void prepare (const juce::dsp::ProcessSpec& s) override { orig.setSize (2, (int) s.maximumBlockSize); resetState(); }
    void resetState() override { detect.reset(); detectR.reset(); shelf.reset(); envS = envF = 0; lastCut = lastHz = -1; }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const float hz = (float) juce::jmin ((double) p ("freq_hz"), sampleRate * 0.45);
        if (hz != lastHz) { lastHz = hz; auto dc = C::makeHighPass (sampleRate, hz, 0.7f); *detect.coefficients = *dc; *detectR.coefficients = *dc; lastCut = -1; }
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
                // each side on its own (their power together), so an "s" panned to one side, or out of phase between
                // the sides, counts for what it is; a centred voice reads exactly as before
                float s, f;
                if (chans > 1)
                {
                    const float l = blk.getSample (0, pos + i), r = blk.getSample (1, pos + i);
                    const float sl = detect.processSample (l), sr2 = detectR.processSample (r);
                    s = std::sqrt (0.5f * (sl * sl + sr2 * sr2)); f = std::sqrt (0.5f * (l * l + r * r));
                }
                else { const float x = blk.getSample (0, pos + i); s = std::abs (detect.processSample (x)); f = std::abs (x); }
                envS = s > envS ? att * envS + (1 - att) * s : rel * envS + (1 - rel) * s;
                envF = f > envF ? att * envF + (1 - att) * f : rel * envF + (1 - rel) * f;
            }
            // how loud the "s" range is against the whole voice; silence never triggers it
            const float ratio = envF > 1.0e-4f ? juce::Decibels::gainToDecibels (envS / envF) : -100.0f;
            const float cut = juce::jlimit (0.0f, most, ratio - thr);
            cutNow = cut;
            if (std::abs (cut - lastCut) > 0.03f)
            {
                const bool first = lastCut < 0;
                lastCut = cut;
                const auto c = eqd::design (eqd::highShelf, sampleRate, hz, 0.71, juce::Decibels::decibelsToGain (-cut));
                if (first) shelf.set (c); else shelf.glideTo (c, len);
            }
            float* ptrs[2] { blk.getChannelPointer (0) + pos, chans > 1 ? blk.getChannelPointer (1) + pos : nullptr };
            shelf.process (ptrs, juce::jmin (2, chans), len);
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
    // the look: 2048 points at 44.1/48 kHz, 4096 at 88.2/96, 8192 above, so it sees the same detail at any sample rate
    int fftOrder = 11, fftSize = 1 << 11, hop = 512;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::unique_ptr<juce::dsp::WindowingFunction<float>> window;
    std::vector<float> ring[2], work, mag, avgPow, smooth, sums;
    int ringPos = 0, sinceHop = 0, heardChans = 1;
    struct Slot { float hz = 0, target = 0, cut = 0, lastCut = -1, lastHz = -1, lastQ = -1; eqd::Biquad f; };
    Slot slot[slots];
    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        fftOrder = s.sampleRate > 100000.0 ? 13 : s.sampleRate > 50000.0 ? 12 : 11;
        fftSize = 1 << fftOrder; hop = fftSize / 4;
        fft = std::make_unique<juce::dsp::FFT> (fftOrder);
        window = std::make_unique<juce::dsp::WindowingFunction<float>> ((size_t) fftSize, juce::dsp::WindowingFunction<float>::hann);
        for (auto& r : ring) r.assign ((size_t) fftSize, 0.0f);
        work.assign ((size_t) fftSize * 2, 0.0f);
        for (auto* v : { &mag, &avgPow, &smooth }) v->assign ((size_t) fftSize / 2, 0.0f);
        sums.assign ((size_t) fftSize / 2 + 1, 0.0f);
        resetState();
    }
    void resetState() override
    {
        for (auto& r : ring) std::fill (r.begin(), r.end(), 0.0f);
        std::fill (avgPow.begin(), avgPow.end(), 0.0f); ringPos = sinceHop = 0;
        for (auto& s : slot) { s = Slot(); }
    }
    void analyse()
    {
        const int bins = fftSize / 2;
        // each side on its own, their power together: a ring on a part panned to one side, or out of phase between
        // the sides, counts for what it is (a centred sound reads exactly as it did)
        for (int c = 0; c < heardChans; ++c)
        {
            for (int i = 0; i < fftSize; ++i) work[(size_t) i] = ring[c][(size_t) ((ringPos + i) & (fftSize - 1))];
            std::fill (work.begin() + fftSize, work.end(), 0.0f);
            window->multiplyWithWindowingTable (work.data(), (size_t) fftSize);
            fft->performFrequencyOnlyForwardTransform (work.data());
            const float w = heardChans > 1 ? 0.5f : 1.0f;
            for (int k = 0; k < bins; ++k) { const float pw = w * work[(size_t) k] * work[(size_t) k]; if (c == 0) smooth[(size_t) k] = pw; else smooth[(size_t) k] += pw; }
        }
        // the size of the look doesn't change the numbers (a 4096-point look reads 6 dB higher than a 2048 one otherwise)
        const float norm = (2048.0f / (float) fftSize) * (2048.0f / (float) fftSize);
        // averaged over the last few looks, so the natural flicker of noise and cymbals isn't mistaken for a ring
        for (int k = 0; k < bins; ++k)
        {
            avgPow[(size_t) k] = avgPow[(size_t) k] * 0.85f + smooth[(size_t) k] * norm * 0.15f;
            mag[(size_t) k] = 10.0f * std::log10 (avgPow[(size_t) k] + 1.0e-18f);
        }
        // the spectrum's general shape: each bin against about a third of an octave around it (a running sum)
        sums[0] = 0; for (int k = 0; k < bins; ++k) sums[(size_t) k + 1] = sums[(size_t) k] + mag[(size_t) k];
        for (int k = 1; k < bins; ++k)
        {
            const int w = juce::jmax (2, k / 8), a = juce::jmax (1, k - w), b = juce::jmin (bins - 1, k + w);
            smooth[(size_t) k] = (sums[(size_t) b + 1] - sums[(size_t) a]) / (float) (b - a + 1);
        }
        const double binHz = sampleRate / fftSize;
        const float lo = p ("low_hz"), hi = juce::jmin (p ("high_hz"), (float) (sampleRate * 0.45));
        const float sens = p ("sensitivity_db"), depth = p ("depth_db");
        const float floorDb = -70.0f;   // nothing to tame in near-silence
        struct Peak { float hz = 0, excess = 0; };
        Peak peaks[slots]; int numPeaks = 0;   // the biggest few, kept in order (nothing allocated)
        for (int k = 2; k < bins - 2; ++k)
        {
            const float f = (float) (k * binHz);
            if (f < lo || f > hi) continue;
            const float e = mag[(size_t) k] - smooth[(size_t) k];
            if (e > sens && mag[(size_t) k] > floorDb && mag[(size_t) k] >= mag[(size_t) k - 1] && mag[(size_t) k] >= mag[(size_t) k + 1])
            {
                int at = numPeaks;
                while (at > 0 && peaks[at - 1].excess < e) --at;
                if (at >= slots) continue;
                for (int j = juce::jmin (numPeaks, slots - 1); j > at; --j) peaks[j] = peaks[j - 1];
                peaks[at] = { f, e };
                numPeaks = juce::jmin (slots, numPeaks + 1);
            }
        }
        bool used[slots] {};
        for (int n = 0; n < numPeaks; ++n)
        {   // the slot already near this frequency, else a free one
            const auto& pk = peaks[n];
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
        if (fft == nullptr || chans < 1) return;
        heardChans = juce::jmin (2, chans);
        const float q = p ("sharpness");
        const float speed = std::exp (-16.0f / (float) (p ("speed_ms") * 0.001 * sampleRate));   // per 16 samples
        for (int pos = 0; pos < n; pos += 16)
        {
            const int len = juce::jmin (16, n - pos);
            for (int i = 0; i < len; ++i)
            {
                ring[0][(size_t) ringPos] = blk.getSample (0, pos + i);
                if (chans > 1) ring[1][(size_t) ringPos] = blk.getSample (1, pos + i);
                ringPos = (ringPos + 1) & (fftSize - 1);
            }
            sinceHop += len;
            if (sinceHop >= hop) { sinceHop = 0; analyse(); }
            float* ptrs[2] { blk.getChannelPointer (0) + pos, chans > 1 ? blk.getChannelPointer (1) + pos : nullptr };
            for (int s = 0; s < slots; ++s)
            {
                auto& sl = slot[s];
                sl.cut = sl.target + (sl.cut - sl.target) * speed;
                slotHz[s] = sl.hz; slotCut[s] = sl.cut;
                if (sl.cut < 0.05f && sl.target <= 0) continue;
                if (std::abs (sl.cut - sl.lastCut) > 0.03f || sl.hz != sl.lastHz || q != sl.lastQ)
                {   // a cut that's already working glides; one just starting (or moved to a new peak while idle) is set
                    const bool moved = sl.hz != sl.lastHz || q != sl.lastQ;
                    const bool atOnce = sl.lastCut < 0 || (moved && sl.cut < 0.3f);
                    sl.lastCut = sl.cut; sl.lastHz = sl.hz; sl.lastQ = q;
                    const auto c = eqd::design (eqd::bell, sampleRate, sl.hz, q, juce::Decibels::decibelsToGain (-sl.cut));
                    if (atOnce) sl.f.set (c); else sl.f.glideTo (c, len);
                }
                sl.f.process (ptrs, heardChans, len);
            }
        }
    }
};

//==============================================================================
/** Every effect type: what Claude asks for, what the menu shows, and its session type name. */
//==============================================================================
/** Cutthroat, the Castle Danger clipper: shaves off the tops of the loudest peaks (drum hits, the odd spike) so the
    rest can be louder. drive_db pushes the sound into the ceiling; mode 0 is Master (transparent), 1 Aggressive
    (crunchy, dense: drums with attitude); shape 0 hard, 1 soft (a rounded corner); color adds harmonic saturation
    (0 none). Works at 4x the sample rate, so the shaved tops don't fold back as harshness. Same engine as the
    Cutthroat plugin. Its kind stays "clipper", so older sessions and Claude's commands keep working. */
class ClipperEffect : public CDEffect
{
public:
    explicit ClipperEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "drive_db", "Drive", 0, 24, 0, "dB" },
        { "ceiling_db", "Ceiling", -36, 0, -1, "dB" },
        { "mode", "Mode", 0, 1, 0, "Master|Aggressive" },
        { "shape", "Shape", 0, 1, 1, "Hard|Soft" },
        { "color", "Color", 0, 1, 0, "%" },
        { "output_db", "Output", -24, 12, 0, "dB" } }, 1.0f) {}
    CDD_EFFECT (ClipperEffect, "cdClipper", "Clipper (Cutthroat)", "clipper")
    int latencySamples() const override { return lat; }
    /** How far over its ceiling it was driven (dB) since the last call: what it shaved off. */
    float takeChopDb() { return engine.chopDb.exchange (0.0f); }
private:
    chop::Engine engine;
    int lat = 0;
    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        engine.prepare (s.sampleRate, (int) s.maximumBlockSize);
        engine.setParams (cutParams(), true);
        float* none[2] = { nullptr, nullptr };
        engine.process (none, 2, 0);   // settles the oversampling (4x), so the latency is known now
        lat = engine.getLatency();
    }
    void resetState() override { engine.setParams (cutParams(), true); }
    chop::Params cutParams() const
    {
        chop::Params q;
        q.mode = p ("mode") >= 0.5f ? chop::aggressive : chop::master;
        q.shape = p ("shape") >= 0.5f ? chop::soft : chop::hard;
        q.oversample = 2;   // 4x
        q.inputDb = p ("drive_db"); q.ceilingDb = p ("ceiling_db"); q.color = juce::jlimit (0.0f, 1.0f, p ("color"));
        q.mix = 1.0f;       // the chain's MIX blends it
        q.outputDb = p ("output_db");
        return q;
    }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        engine.setParams (cutParams());
        float* ch[2] = { blk.getChannelPointer (0), blk.getNumChannels() > 1 ? blk.getChannelPointer (1) : blk.getChannelPointer (0) };
        engine.process (ch, (int) juce::jmin ((size_t) 2, blk.getNumChannels()), (int) blk.getNumSamples());
    }
};

//==============================================================================
/** Dominatrix, the Castle Danger glue: an automatic bus compressor (its threshold follows the mix's own level, attack
    and release follow the material, makeup is automatic) that DISCIPLINE sets from gentle (0) to total control (1),
    then saturation (Tape, Tube, Iron, Console, Whip), an analog stage (tape wobble, tone, a little hiss) and a soft
    clipper at -1 dB, -6 dB or off. Same engine as the Dominatrix plugin, at 4x the sample rate. */
class DominatrixEffect : public CDEffect
{
public:
    explicit DominatrixEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "discipline", "Discipline", 0, 1, 0.3f, "%" },
        { "saturation", "Saturation", 0, 1, 0.2f, "%" },
        { "type", "Type", 0, 4, 0, "Tape|Tube|Iron|Console|Whip" },
        { "analog", "Analog", 0, 1, 0, "%" },
        { "ceiling", "Ceiling", 0, 2, 2, "-1 dB|-6 dB|Off" },
        { "output_db", "Output", -12, 12, 0, "dB" } }, 1.0f) {}
    CDD_EFFECT (DominatrixEffect, "cdDominatrix", "Glue (Dominatrix)", "dominatrix")
    int latencySamples() const override { return lat; }
private:
    dom::Engine engine;
    int lat = 0;
    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        engine.prepare (s.sampleRate, (int) s.maximumBlockSize);
        engine.setParams (domParams());
        lat = engine.latencyFor (1);
    }
    void resetState() override {}
    dom::Params domParams() const
    {
        dom::Params q;
        q.discipline = juce::jlimit (0.0f, 1.0f, p ("discipline"));
        q.saturation = juce::jlimit (0.0f, 1.0f, p ("saturation"));
        q.satType = juce::jlimit (0, 4, juce::roundToInt (p ("type")));
        q.analog = juce::jlimit (0.0f, 1.0f, p ("analog"));
        q.ceiling = juce::jlimit (0, 2, juce::roundToInt (p ("ceiling")));
        q.outputDb = p ("output_db");
        q.quality = 1;      // 4x
        q.mix = 1.0f;       // the chain's MIX blends it
        return q;
    }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        engine.setParams (domParams());
        float* ch[2] = { blk.getChannelPointer (0), blk.getNumChannels() > 1 ? blk.getChannelPointer (1) : blk.getChannelPointer (0) };
        engine.process (ch, (int) juce::jmin ((size_t) 2, blk.getNumChannels()), (int) blk.getNumSamples());
    }
};

//==============================================================================
/** The last thing on a master: brings the level up (gain) and never lets a peak past the ceiling.
    Looks ahead 5 ms, so the gain comes down smoothly before each peak instead of clipping it. */
class LimiterEffect : public CDEffect
{
public:
    explicit LimiterEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "gain_db", "Gain", 0, 30, 0, "dB" },
        { "ceiling_db", "Ceiling", -12, 0, -1, "dB" },
        { "release_ms", "Release", 10, 1000, 100, "ms", 100 },
        { "output_db", "Output", -30, 0, 0, "dB" } }, 1.0f) {}   // on a track: gain in, the same out, so only the peaks change
    CDD_EFFECT (LimiterEffect, "cdLimiter", "Limiter", "limiter")
    int latencySamples() const override { return look + truePeak.latency(); }
    /** The most it turned the sound down (dB) since the last call: the mastering page's gain-reduction meter. */
    float takeReductionDb() { return reduction.exchange (0.0f); }
private:
    int look = 240;                                   // lookahead (samples)
    std::vector<float> delayL, delayR, box, minVal;   // the delayed signal, the gain smoother, the sliding minimum
    std::vector<int> minIdx;
    int pos = 0, head = 0, tail = 0, idx = 0;
    double boxSum = 0;
    float rel = 1.0f;
    float hist[2][4] {};
    dom::TruePeakStage truePeak;   // the last word on the ceiling: measured at 4x, held with a short look-ahead dip
    void prepare (const juce::dsp::ProcessSpec& s) override
    {
        truePeak.prepare (s.sampleRate, (int) s.maximumBlockSize);
        look = juce::jmax (8, (int) std::lround (s.sampleRate * 0.005));
        delayL.assign ((size_t) look, 0.0f); delayR.assign ((size_t) look, 0.0f);
        box.assign ((size_t) look, 1.0f);
        minVal.assign ((size_t) look + 2, 1.0f); minIdx.assign ((size_t) look + 2, 0);
        resetState();
    }
    void resetState() override
    {
        std::fill (delayL.begin(), delayL.end(), 0.0f); std::fill (delayR.begin(), delayR.end(), 0.0f);
        std::fill (box.begin(), box.end(), 1.0f);
        boxSum = look; pos = 0; head = tail = 0; idx = 0; rel = 1.0f;
        for (auto& h : hist) for (auto& v : h) v = 0.0f;
    }
    void process (juce::dsp::AudioBlock<float>& blk) override
    {
        const float gain = juce::Decibels::decibelsToGain (p ("gain_db")), ceiling = juce::Decibels::decibelsToGain (p ("ceiling_db"));
        const float relC = (float) std::exp (-1.0 / (sampleRate * juce::jmax (1.0f, p ("release_ms")) * 0.001));
        const int cap = (int) minVal.size();
        const float outG = juce::Decibels::decibelsToGain (p ("output_db"));
        float lowest = 1.0f;
        auto* L = blk.getChannelPointer (0);
        auto* R = blk.getNumChannels() > 1 ? blk.getChannelPointer (1) : nullptr;
        for (size_t i = 0; i < blk.getNumSamples(); ++i)
        {
            const float l = L[i] * gain, r = R != nullptr ? R[i] * gain : l;
            // the peak, between samples too (what a converter plays back): a cubic through the last four
            float pk = juce::jmax (std::abs (l), std::abs (r));
            for (int c = 0; c < 2; ++c)
            {
                auto& h = hist[c];
                h[0] = h[1]; h[1] = h[2]; h[2] = h[3]; h[3] = c == 0 ? l : r;
                for (float t : { 0.25f, 0.5f, 0.75f })
                {
                    const float v = 0.5f * (2.0f * h[1] + (h[2] - h[0]) * t + (2.0f * h[0] - 5.0f * h[1] + 4.0f * h[2] - h[3]) * t * t
                                            + (3.0f * h[1] - h[0] - 3.0f * h[2] + h[3]) * t * t * t);
                    pk = juce::jmax (pk, std::abs (v));
                }
            }
            const float req = pk > ceiling ? ceiling / pk : 1.0f;
            rel = req < rel ? req : req + (rel - req) * relC;            // down at once, back up over the release
            // the lowest gain over the last look+1 samples (a monotonic queue)
            while (head != tail && minVal[(size_t) ((tail - 1 + cap) % cap)] >= rel) tail = (tail - 1 + cap) % cap;
            minVal[(size_t) tail] = rel; minIdx[(size_t) tail] = idx; tail = (tail + 1) % cap;
            while (minIdx[(size_t) head] <= idx - (look + 1)) head = (head + 1) % cap;
            const float m = minVal[(size_t) head];
            ++idx;
            if (idx > (1 << 30)) { for (auto& k : minIdx) k -= (1 << 29); idx -= (1 << 29); }
            // averaged over the lookahead, so the gain glides down and is fully down when the peak arrives
            boxSum += (double) m - (double) box[(size_t) pos]; box[(size_t) pos] = m;
            const float g = (float) (boxSum / look);
            lowest = juce::jmin (lowest, g);
            const float outL = delayL[(size_t) pos] * g, outR = delayR[(size_t) pos] * g;
            delayL[(size_t) pos] = l; delayR[(size_t) pos] = r;
            pos = (pos + 1) % look;
            L[i] = outL;
            if (R != nullptr) R[i] = outR;
        }
        // what slips past the estimate above (a high note whose samples miss its peaks) is caught here, between the
        // samples too, without clipping: the ceiling holds as a true peak
        {
            float* ptrs[2] { L, R != nullptr ? R : L };
            truePeak.process (ptrs, R != nullptr ? 2 : 1, (int) blk.getNumSamples(), ceiling * 0.999f, true);
        }
        if (outG != 1.0f) blk.multiplyBy (outG);
        const float red = -juce::Decibels::gainToDecibels (juce::jmax (1.0e-6f, lowest));
        float prev = reduction.load();
        while (red > prev && ! reduction.compare_exchange_weak (prev, red)) {}
    }
    std::atomic<float> reduction { 0.0f };
};

//==============================================================================
/** Clean-up: silences the stretches of a track where it has nothing of its own (bleed from other instruments, hum,
    headphone spill) with short fades, and lowers breaths instead of cutting them. The stretches are found from the
    whole take before the mix (MIX, or Claude's clean-up command) and kept in the session; nothing is deleted. */
class CleanupEffect : public CDEffect
{
public:
    explicit CleanupEffect (te::PluginCreationInfo i) : CDEffect (i, {
        { "breaths_db", "Breaths", -30, 0, -8, "dB" },
        { "fade_in_ms", "Fade in", 1, 50, 8, "ms", 10 },
        { "fade_out_ms", "Fade out", 5, 300, 40, "ms", 60 } }, 1.0f) {}
    CDD_EFFECT (CleanupEffect, "cdCleanup", "Clean-up", "cleanup")

    struct Quiet { double start, end; bool breath; };
    static inline const juce::Identifier quietId { "cdQuiet" };
    std::vector<Quiet> quiet() const
    {
        std::vector<Quiet> out;
        for (auto& part : juce::StringArray::fromTokens (state.getProperty (quietId).toString(), ";", ""))
        {
            auto bits = juce::StringArray::fromTokens (part, ",", "");
            if (bits.size() < 2) continue;
            const double a = bits[0].getDoubleValue(), b = bits[1].getDoubleValue();
            if (b > a) out.push_back ({ a, b, bits.size() > 2 && bits[2] == "b" });
        }
        return out;
    }
    void setQuiet (const std::vector<Quiet>& q)
    {
        juce::StringArray parts;
        for (auto& x : q) parts.add (juce::String (x.start, 3) + "," + juce::String (x.end, 3) + (x.breath ? ",b" : ""));
        state.setProperty (quietId, parts.joinIntoString (";"), getUndoManager());
        readQuiet();
    }
    /** How much is silenced (seconds) and how many breaths are lowered. */
    std::pair<double, int> totals() const
    {
        double secs = 0; int breaths = 0;
        for (auto& x : quiet()) { if (x.breath) ++breaths; else secs += x.end - x.start; }
        return { secs, breaths };
    }
    void shiftTimes (double by) override
    {
        auto q = quiet();
        if (q.empty()) return;
        for (auto& x : q) { x.start = juce::jmax (0.0, x.start + by); x.end = juce::jmax (0.0, x.end + by); }
        setQuiet (q);
    }
    void restorePluginStateFromValueTree (const juce::ValueTree& v) override
    {
        if (v.hasProperty (quietId)) state.setProperty (quietId, v[quietId], nullptr);
        CDEffect::restorePluginStateFromValueTree (v);
        readQuiet();
    }
    void initialise (const te::PluginInitialisationInfo& info) override { CDEffect::initialise (info); readQuiet(); }

    /** The gain at time t (1 = untouched) inside stretch k: 0 silenced, the breath level on a breath, with fades. */
    float gainIn (int k, double t, float breath, double fin, double fout) const
    {
        const double a = qStart[(size_t) k], e = qEnd[(size_t) k];
        if (t <= a || t >= e) return 1.0f;
        const float floor = qBreath[(size_t) k] ? breath : 0.0f;
        const double into = (t - a) / fout, outOf = (e - t) / fin;   // fades down over fout, back up over fin before the end
        const float w = (float) juce::jlimit (0.0, 1.0, juce::jmin (into, outOf));
        return 1.0f - w * (1.0f - floor);
    }
    void applyToBuffer (const te::PluginRenderContext& fc) override
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0) return;
        auto& b = *fc.destBuffer;
        const int start = fc.bufferStartSample, n = fc.bufferNumSamples, chans = juce::jmin (2, b.getNumChannels());
        const double msIn = meanSquare (b, chans, start, n);
        const int nq = numQuiet.load();
        if (nq > 0)
        {
            const float breath = juce::Decibels::decibelsToGain (p ("breaths_db"));
            const double fin = juce::jmax (0.001, p ("fade_in_ms") / 1000.0), fout = juce::jmax (0.001, p ("fade_out_ms") / 1000.0);
            const float mix = p ("mix");
            const double t0 = fc.editTime.getStart().inSeconds();
            // the stretches are in time order and don't overlap: walk them alongside the samples
            int k = (int) (std::lower_bound (qEnd.begin(), qEnd.begin() + nq, t0) - qEnd.begin());
            for (int i = 0; i < n && k < nq; ++i)
            {
                const double t = t0 + i / sampleRate;
                while (k < nq && qEnd[(size_t) k] <= t) ++k;
                if (k >= nq) break;
                if (t <= qStart[(size_t) k]) continue;
                const float g = 1.0f - mix * (1.0f - gainIn (k, t, breath, fin, fout));
                for (int c = 0; c < chans; ++c) b.getWritePointer (c, start)[i] *= g;
            }
        }
        const double msOut = meanSquare (b, chans, start, n);
        const float k = (float) (1.0 - std::exp (-n / (0.3 * sampleRate)));
        levelIn.store (levelIn.load() + k * ((float) msIn - levelIn.load()));
        levelOut.store (levelOut.load() + k * ((float) msOut - levelOut.load()));
    }
private:
    void prepare (const juce::dsp::ProcessSpec&) override {}
    void process (juce::dsp::AudioBlock<float>&) override {}
    static constexpr int maxQuiet = 4096;
    std::vector<double> qStart = std::vector<double> (maxQuiet), qEnd = std::vector<double> (maxQuiet);
    std::vector<char> qBreath = std::vector<char> (maxQuiet);
    std::atomic<int> numQuiet { 0 };
    void readQuiet()
    {
        auto q = quiet();
        std::sort (q.begin(), q.end(), [] (const Quiet& a, const Quiet& b) { return a.start < b.start; });
        numQuiet = 0;
        const int n = juce::jmin ((int) q.size(), maxQuiet);
        for (int k = 0; k < n; ++k) { qStart[(size_t) k] = q[(size_t) k].start; qEnd[(size_t) k] = q[(size_t) k].end; qBreath[(size_t) k] = q[(size_t) k].breath; }
        numQuiet = n;
    }
};

struct EffectType { const char* kind; const char* display; const char* xml; };
inline const std::vector<EffectType>& effectTypes()
{
    static const std::vector<EffectType> t {
        { "eq", "EQ", EqEffect::xmlTypeName }, { "compressor", "Compressor", CompressorEffect::xmlTypeName },
        { "saturation", "Saturation", SaturationEffect::xmlTypeName },
        { "reverb", "Reverb (Afterlife)", ReverbEffect::xmlTypeName }, { "delay", "Delay (Afterlife)", DelayEffect::xmlTypeName },
        { "chorus", "Chorus", ChorusEffect::xmlTypeName },   // (the plain gate, flanger and phaser are still registered below so older sessions open)
        { "dynamic-eq", "Dynamic EQ", DynamicEqEffect::xmlTypeName }, { "ducker", "Ducker", DuckerEffect::xmlTypeName },
        { "trim", "Input Trim", TrimEffect::xmlTypeName },
        { "transient", "Transient Shaper", TransientEffect::xmlTypeName },
        { "multiband", "Multiband Compressor", MultibandEffect::xmlTypeName },
        { "phase", "Phase", PhaseEffect::xmlTypeName },
        { "width", "Stereo Width", WidthEffect::xmlTypeName }, { "ms-eq", "Mid/Side EQ", MidSideEqEffect::xmlTypeName }, { "pitch", "Pitch", PitchEffect::xmlTypeName },
        { "leveler", "Leveler (Flatliner)", RiderEffect::xmlTypeName }, { "deadair", "Gate (Dead Air)", DeadAirEffect::xmlTypeName },
        { "denoise", "Noise Removal", DenoiseEffect::xmlTypeName }, { "cleanup", "Clean-up", CleanupEffect::xmlTypeName },
        { "de-esser", "De-esser", DeEsserEffect::xmlTypeName }, { "resonance", "Resonance Suppressor", ResonanceEffect::xmlTypeName },
        { "limiter", "Limiter", LimiterEffect::xmlTypeName }, { "clipper", "Clipper (Cutthroat)", ClipperEffect::xmlTypeName }, { "dominatrix", "Glue (Dominatrix)", DominatrixEffect::xmlTypeName } };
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
    pm.createBuiltInType<TransientEffect>();
    pm.createBuiltInType<MultibandEffect>();
    pm.createBuiltInType<PhaseEffect>();
    pm.createBuiltInType<WidthEffect>();
    pm.createBuiltInType<MidSideEqEffect>();
    pm.createBuiltInType<PitchEffect>();
    pm.createBuiltInType<RiderEffect>();
    pm.createBuiltInType<DeadAirEffect>();
    pm.createBuiltInType<DenoiseEffect>();
    pm.createBuiltInType<CleanupEffect>();
    pm.createBuiltInType<ResonanceEffect>();
    pm.createBuiltInType<LimiterEffect>();
    pm.createBuiltInType<ClipperEffect>();
    pm.createBuiltInType<DominatrixEffect>();
}

//==============================================================================
/** What's on a track. It tells Claude what the track should sound like and what its chain needs. */
inline const juce::StringArray& trackRoles()
{
    static const juce::StringArray r { "Lead Vocal", "Backing Vocal", "Lead Guitar", "Rhythm Guitar", "Acoustic Guitar", "Bass",
                                       "Kick", "Snare", "Toms", "Hi-Hat", "Cymbals", "Overheads", "Room", "Drums", "Percussion",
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
    if (has ({ "hihat", "hi-hat", "hi hat", "hat", "hh " }) || n.endsWith ("hh")) return "Hi-Hat";
    if (has ({ "ride", "crash", "china", "splash", "cymbal" })) return "Cymbals";
    if (has ({ "overhead", "oh ", " oh" })) return "Overheads";
    if (has ({ "room" })) return "Room";
    if (has ({ "drum", "kit" })) return "Drums";
    if (has ({ "perc", "shaker", "tamb", "clap" })) return "Percussion";
    if (has ({ "bass" })) return "Bass";
    if (has ({ "acoustic", "acc gtr", "ac gtr" })) return "Acoustic Guitar";
    if (has ({ "lead g", "lead gtr", "solo", "ldgtr", "ld gtr" })) return "Lead Guitar";
    if (has ({ "gtr", "guitar", "rhythm", "rhy" })) return "Rhythm Guitar";
    if (has ({ "bv", "backing", "bgv", "harmony", "choir", "whisper" })) return "Backing Vocal";
    if (has ({ "vox", "vocal", "voc", "lead", "sing" })) return "Lead Vocal";
    if (has ({ "piano" })) return "Piano";
    if (has ({ "key", "organ", "rhodes" })) return "Keys";
    if (has ({ "synth", "pad", "lead syn" })) return "Synth";
    if (has ({ "string", "violin", "cello" })) return "Strings";
    if (has ({ "fx", "sfx", "riser", "noise" })) return "FX";
    return "Other";
}
} // namespace cdd

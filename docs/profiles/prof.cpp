#include "DawView.h"
#include <cstdio>
using namespace cdd;
static juce::var toVar (const Measure& m)
{
    auto o = new juce::DynamicObject();
    auto arr = [] (const double* p, int n) { juce::Array<juce::var> a; for (int i = 0; i < n; ++i) a.add (p[i]); return juce::var (a); };
    o->setProperty ("share", arr (m.share, Measure::numBands)); o->setProperty ("thirds", arr (m.thirdShare, Measure::numThirds));
    o->setProperty ("lufs", m.lufs); o->setProperty ("plr", m.plr); o->setProperty ("lra", m.lra); o->setProperty ("punch", m.punchDb);
    o->setProperty ("side", m.sideToMidDb); o->setProperty ("body", m.bodyWidthDb); o->setProperty ("top", m.topWidthDb);
    return juce::var (o);
}
static Measure fromVar (const juce::var& v)
{
    Measure m; m.ok = true;
    m.lufs = v["lufs"]; m.plr = v["plr"]; m.lra = v["lra"]; m.punchDb = v["punch"]; m.truePeakDb = m.lufs + m.plr;
    m.sideToMidDb = v["side"]; m.bodyWidthDb = v["body"]; m.topWidthDb = v["top"]; m.topLufs = m.lufs + 2; m.activeLufs = m.lufs; m.seconds = 30;
    for (int i = 0; i < Measure::numBands; ++i) { m.share[i] = v["share"][i]; m.level[i] = m.share[i] + m.lufs; }
    for (int i = 0; i < Measure::numThirds; ++i) { m.thirdShare[i] = v["thirds"][i]; m.thirdLevel[i] = m.thirdShare[i] + m.lufs; }
    return m;
}
int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    if (juce::String (argv[1]) == "measure")
    {
        for (int i = 2; i < argc; ++i)
        {
            auto v = toVar (analysis::measureFile (juce::File (juce::String (juce::CharPointer_UTF8 (argv[i])))));
            v.getDynamicObject()->setProperty ("name", juce::File (juce::String (juce::CharPointer_UTF8 (argv[i]))).getFileNameWithoutExtension());
            std::printf ("%s\n", juce::JSON::toString (v, true).toRawUTF8()); std::fflush (stdout);
        }
        return 0;
    }
    // mix <stems> <profile.json> <out.wav>
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    auto e = makeEngine (juce::String ("Prof") + juce::File (argv[3]).getFileNameWithoutExtension());
    Session s (*e); DawControl ai (s); AutoMix am (s, ai);
    ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
    juce::Array<juce::File> stems = juce::File (argv[2]).findChildFiles (juce::File::findFiles, false, "*.wav"); stems.sort();
    s.setTempo (115.0);
    s.addStems (stems);
    am.soundProfile = fromVar (juce::JSON::parse (juce::File (argv[3])));
    am.soundStyle = argc > 5 ? juce::String (argv[5]).getIntValue() : 0;
    const double t1 = juce::Time::getMillisecondCounterHiRes();
    am.runNow ("mix");
    const double t2 = juce::Time::getMillisecondCounterHiRes();
    juce::File out (argv[4]); out.deleteFile(); s.renderMix (out, 24);
    std::printf ("TIME load %.1f mix %.1f\n| %s\n", (t1 - t0) / 1000, (t2 - t1) / 1000, am.report().joinIntoString ("\n| ").toRawUTF8());
    std::printf ("%s\n", juce::JSON::toString (toVar (analysis::measureFile (out)), true).toRawUTF8());
    juce::File (juce::String (argv[4]) + ".session.json").replaceWithText (juce::JSON::toString (ai.run ("session", {})));
    std::fflush (stdout);
    return 0;
}

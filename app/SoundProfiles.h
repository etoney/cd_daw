#pragma once
// Sound profiles (Dec 30, 2026): what MIX, REFINE and MASTER aim at when the user picks a sound instead of a reference song.
// Only measurements, the same ones a reference song gives. Drafts: measured from the reference songs in the user's own
// projects and drawn apart a little, the third filled in by judgment (docs/profiles). Each also has its own effects:
// AutoMix::styled and AutoMix::styleLevel, by the same number.
#include "Analysis.h"

namespace cdd
{
struct SoundProfile
{
    const char* name; const char* words;
    double share[Measure::numBands], thirds[Measure::numThirds];
    double lufs, plr, lra, punch, side, body, top;

    Measure measure() const
    {
        Measure m;
        m.ok = true;
        m.lufs = m.activeLufs = lufs; m.topLufs = lufs + 2.0; m.plr = plr; m.truePeakDb = lufs + plr; m.lra = lra; m.punchDb = punch;
        m.sideToMidDb = side; m.bodyWidthDb = body; m.topWidthDb = top; m.seconds = 30.0;
        for (int i = 0; i < Measure::numBands; ++i) { m.share[i] = share[i]; m.level[i] = share[i] + lufs; }
        for (int i = 0; i < Measure::numThirds; ++i) { m.thirdShare[i] = thirds[i]; m.thirdLevel[i] = thirds[i] + lufs; }
        return m;
    }
};
/** Sound 1, 2, 3 (0 is the user's own reference song). */
inline const std::array<SoundProfile, 3>& soundProfiles()
{
    static const std::array<SoundProfile, 3> all { {
        { "Tight and Bright", "Bite and clarity: quick compressors, sharp drum hits, short bright reverb",
          { -13.52, -4.04, -9.99, -7.43, -7.42, -12.11, -18.72 },
          { -31.68, -21.30, -17.31, -12.44, -12.37, -10.50, -10.29, -12.44, -14.31, -14.63, -16.64, -15.97, -17.31, -17.78, -15.51, -16.04, -14.22, -13.84, -13.40, -11.25, -12.40, -13.92, -16.03, -18.77, -20.40, -22.87, -25.64 },
          -7.3, 8.2, 4.1, 7.5, -5.6, -4.0, -2.0 },
        { "Deep and Heavy", "Weight: the most low end, tube and tape, a big drum room",
          { -9.67, -4.39, -8.81, -6.57, -10.10, -14.34, -20.35 },
          { -21.72, -15.23, -13.61, -11.96, -11.85, -10.56, -10.44, -13.50, -13.77, -14.92, -15.22, -15.24, -15.36, -14.02, -13.69, -14.73, -15.60, -14.45, -13.97, -14.29, -15.77, -16.70, -19.04, -20.47, -22.14, -23.79, -27.77 },
          -6.7, 7.5, 5.1, 6.0, -6.9, -5.6, -4.8 },
        { "Warm and Vintage", "Round and smooth: slow compressors, tape, a longer dark reverb",
          { -13.95, -6.32, -5.55, -4.49, -11.08, -16.69, -19.17 },
          { -28.02, -15.31, -17.73, -16.44, -13.25, -14.35, -14.35, -13.73, -11.38, -11.31, -12.99, -11.13, -9.40, -12.97, -11.90, -13.44, -14.39, -13.34, -14.31, -15.70, -16.53, -18.28, -20.59, -21.97, -22.53, -22.82, -22.79 },
          -8.9, 11.0, 5.1, 7.5, -10.0, -11.0, -9.0 }
    } };
    return all;
}
}

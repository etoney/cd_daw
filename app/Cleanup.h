#pragma once
// Clean-up and sync, read from the stems before the mix: where each track has nothing of its own (only bleed, hum or
// spill), and whether a whole stem came out a little late or early against the drums.
#include "Analysis.h"
#include "Effects.h"

namespace cdd::cleanup
{
/** The tracks clean-up works on, and how: how far under the track's own loud parts the bleed sits (dB), how long a
    note or a tom rings on (s), and the shortest gap worth silencing (s). Overheads, room, cymbals and hi-hat keep their
    bleed (it's their job); guitars have Dead Air. sure: whatever is less than this far under the loud parts is always
    the track's own, however the bleed reads. */
struct Rule { double below, hold, minGap; bool breaths, sustain; double sure; };
inline const Rule* ruleFor (const juce::String& role)
{
    static const Rule toms { 18.0, 0.30, 0.25, false, false, 8.0 }, vocal { 30.0, 0.25, 0.50, true, true, 20.0 }, bass { 32.0, 0.20, 0.40, false, true, 25.0 };
    if (role == "Toms") return &toms;
    if (role == "Lead Vocal" || role == "Backing Vocal") return &vocal;
    if (role == "Bass") return &bass;
    return nullptr;
}

/** 10 ms levels (dBFS) of a mono signal. */
inline std::vector<float> levels10ms (const std::vector<float>& x, double rate)
{
    const int hop = juce::jmax (1, (int) std::lround (rate * 0.01));
    std::vector<float> out (x.size() / (size_t) hop);
    for (size_t f = 0; f < out.size(); ++f)
    {
        double ms = 0;
        for (int i = 0; i < hop; ++i) { const double v = x[f * (size_t) hop + (size_t) i]; ms += v * v; }
        out[f] = (float) (10.0 * std::log10 (ms / hop + 1.0e-12));
        if ((f & 0x3fff) == 0) analysis::breathe();
    }
    return out;
}
inline float percentile (std::vector<float> v, double p)
{
    if (v.empty()) return -120.0f;
    const auto k = (size_t) juce::jlimit (0.0, (double) v.size() - 1, p * (double) (v.size() - 1));
    std::nth_element (v.begin(), v.begin() + (long) k, v.end());
    return v[k];
}

/** The stretches to silence (and the breaths to lower) on a track, from its stems as they sit on the timeline. */
inline std::vector<CleanupEffect::Quiet> findQuiet (const std::vector<float>& mono, double rate, const Rule& rule)
{
    std::vector<CleanupEffect::Quiet> out;
    auto lv = levels10ms (mono, rate);
    std::vector<float> heard;
    for (auto l : lv) if (l > -90.0f) heard.push_back (l);
    if (heard.size() < 100) return out;
    // A stem that's already been edited (silent between the parts) has hardly any bleed left: its quietest tenth is the
    // singer's own soft notes, not spill. Only the very quietest of it is read as bleed then. (From "Droid - Boss Fight",
    // Dec 2026: a held note 10 dB under the loud singing was taken for spill and silenced.)
    const bool edited = (double) heard.size() < 0.9 * (double) lv.size();
    const float loud = percentile (heard, 0.95), floor = percentile (heard, edited ? 0.02 : 0.10);
    if (loud - floor < 12.0f) return out;   // the track's own sound and its bleed can't be told apart: leave it
    // and a take that sings (or plays) all through has no bleed in the clear at all: what's near its loud parts is always kept
    const float open = juce::jmin (juce::jmax (floor + 10.0f, loud - (float) rule.below), loud - (float) rule.sure);
    // A held note (sustain): read over 50 ms so its wobble doesn't close it, and it stays the track's own down to
    // 3 dB over the bleed, however far under the loud parts that is
    const float close = rule.sustain ? juce::jmin (juce::jmax (floor + 3.0f, open - 12.0f), open - 3.0f) : open - 6.0f;
    std::vector<float> sm = lv;
    if (rule.sustain)
        for (size_t i = 0; i < lv.size(); ++i)
        {
            double p = 0; int c = 0;
            for (long k = (long) i - 2; k <= (long) i + 2; ++k)
                if (k >= 0 && k < (long) lv.size()) { p += std::pow (10.0, lv[(size_t) k] / 10.0); ++c; }
            sm[i] = (float) (10.0 * std::log10 (p / c + 1.0e-12));
        }
    // what's the track's own: opens above `open`, stays open until it falls under `close`, rings on for `hold`
    std::vector<char> own (lv.size(), 0);
    bool on = false;
    for (size_t i = 0; i < lv.size(); ++i)
    {
        on = on ? sm[i] > close : sm[i] > open;
        own[i] = on ? 1 : 0;
    }
    if (rule.sustain)   // a note dying away: followed down while it only falls (bleed comes back up with each hit), up to 3 s
        for (size_t i = 1; i < own.size(); ++i)
        {
            if (! (own[i - 1] == 1 && own[i] == 0)) continue;
            float most = sm[i - 1];
            size_t j = i;
            while (j < own.size() && own[j] == 0 && sm[j] > -70.0f && sm[j] <= most + 2.0f && j - i < 300
                   && ! (j - i >= 10 && sm[j] > sm[j - 10] - 0.5f))   // and it keeps falling: steady spill isn't a tail
            {
                most = juce::jmin (most, sm[j]);
                own[j++] = 1;
            }
            i = j;
        }
    if (rule.breaths)   // a breath: short, and well under the singing. Marked 2: lowered, not kept, not cut
        for (size_t i = 0; i < own.size();)
        {
            if (own[i] != 1) { ++i; continue; }
            size_t j = i;
            float most = -120.0f;
            while (j < own.size() && own[j] == 1) most = juce::jmax (most, lv[j++]);
            if ((j - i) * 0.01 <= 0.9 && most < loud - 15.0f) for (size_t k = i; k < j; ++k) own[k] = 2;
            i = j;
        }
    const int hold = (int) std::lround (rule.hold / 0.01), pre = 3;   // 30 ms before each start
    std::vector<char> keep (own.size(), 0);
    for (size_t i = 0; i < own.size(); ++i)
        if (own[i] == 1)
            for (int k = -pre; k <= hold; ++k)
            {
                const long j = (long) i + k;
                if (j >= 0 && j < (long) keep.size()) keep[(size_t) j] = 1;
            }
    // the gaps: long enough, and with something in them (silence that's already silent is left alone)
    const int minGap = (int) std::lround (rule.minGap / 0.01);
    for (size_t i = 0; i < keep.size();)
    {
        if (keep[i]) { ++i; continue; }
        size_t j = i;
        while (j < keep.size() && ! keep[j]) ++j;
        float most = -120.0f;
        for (size_t k = i; k < j; ++k) most = juce::jmax (most, lv[k]);
        size_t last = j;   // the stretch ends where there's last anything to silence (past a clip's end is already silent)
        while (last > i && lv[last - 1] <= -70.0f) --last;
        if (last < j) last = juce::jmin (j, last + 5);
        if ((int) (j - i) >= minGap && most > -70.0f)
        {
            const double a = i * 0.01, e = last * 0.01;
            if (! rule.breaths) out.push_back ({ a, e, false });
            else
            {   // the breaths in the gap (marked above) are lowered, not cut
                double at = a;
                for (size_t k = i; k < j;)
                {
                    if (own[k] != 2) { ++k; continue; }
                    size_t m = k;
                    while (m < j && own[m] == 2) ++m;
                    const double len = (m - k) * 0.01;
                    if (len >= 0.05)
                    {
                        const double bs = juce::jmax (at, k * 0.01 - 0.03), be = juce::jmin (e, m * 0.01 + 0.03);
                        if (bs - at >= 0.15) out.push_back ({ at, bs, false });
                        out.push_back ({ bs, be, true });
                        at = be;
                    }
                    k = m;
                }
                if (e - at >= 0.15) out.push_back ({ at, e, false });
            }
        }
        i = j;
    }
    return out;
}

/** Onsets at 1 ms: how fast the level rises (dB over 5 ms), rises only. */
inline std::vector<float> onsets1ms (const std::vector<float>& x, double rate)
{
    // the level over the last 20 ms, every 1 ms (smooth enough that a low note's own waves aren't onsets);
    // an onset is the level rising more than 6 dB over 15 ms
    const int hop = juce::jmax (1, (int) std::lround (rate * 0.001)), win = 20, back = 15;
    const size_t n = x.size() / (size_t) hop;
    std::vector<double> e (n + 1, 0.0);
    for (size_t f = 0; f < n; ++f)
    {
        double ms = 0;
        for (int i = 0; i < hop; ++i) { const double v = x[f * (size_t) hop + (size_t) i]; ms += v * v; }
        e[f + 1] = e[f] + ms;
    }
    std::vector<float> env (n), on (n, 0.0f);
    for (size_t f = 0; f < n; ++f)
        env[f] = (float) (10.0 * std::log10 ((e[f + 1] - e[f + 1 >= (size_t) win ? f + 1 - (size_t) win : 0]) / (win * hop) + 1.0e-10));
    for (size_t f = back; f < n; ++f) on[f] = juce::jmax (0.0f, env[f] - env[f - back] - 6.0f);
    return on;
}
/** How many ms `x` is late against `ref` (positive: late), with how sure it is (0..1); 0 when it isn't clear.
    Read in three places of the song: a whole stem that came out late is late by the same amount everywhere, while a
    player's feel moves around. */
struct Lag { double ms = 0; double sure = 0; };
inline Lag stemLag (const std::vector<float>& x, const std::vector<float>& ref, double rate, int maxMs = 50)
{
    auto a = onsets1ms (x, rate), b = onsets1ms (ref, rate);
    const size_t n = juce::jmin (a.size(), b.size());
    if (n < 6000) return {};   // at least 6 s of song
    std::vector<double> lags;
    double sureSum = 0;
    for (double where : { 0.25, 0.5, 0.75 })
    {
        const size_t len = juce::jmin ((size_t) 20000, n / 4), from = (size_t) (where * (double) n) - len / 2;
        double best = -1, zero = 0, ea = 0, eb = 0; int bestLag = 0;
        for (size_t i = from; i < from + len; ++i) { ea += (double) a[i] * a[i]; eb += (double) b[i] * b[i]; }
        if (ea <= 0 || eb <= 0) return {};
        for (int l = -maxMs; l <= maxMs; ++l)
        {
            double c = 0;
            for (size_t i = from; i < from + len; ++i)
            {
                const long j = (long) i - l;   // x late by l ms: x[i] lines up with ref[i - l]
                if (j >= 0 && j < (long) n) c += (double) a[i] * b[(size_t) j];
            }
            if (l == 0) zero = c;
            if (c > best) { best = c; bestLag = l; }
        }
        analysis::breathe();
        const double r = best / std::sqrt (ea * eb);
        if (r < 0.15 || best < 1.3 * juce::jmax (zero, 1.0e-12)) return {};   // weak, or not clearly better than as it is
        lags.push_back (bestLag);
        sureSum += r;
    }
    std::sort (lags.begin(), lags.end());
    if (lags.back() - lags.front() > 2.0) return {};   // not the same everywhere: the player's feel, left alone
    Lag out;
    out.ms = lags[1];
    out.sure = juce::jlimit (0.0, 1.0, sureSum / 3.0);
    return std::abs (out.ms) >= 4.0 ? out : Lag {};
}
} // namespace cdd::cleanup

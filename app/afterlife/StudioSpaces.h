// Crucible: Afterlife's studio spaces (December 2026). Not in the Afterlife plugin yet: copy this file there when it's next updated.
#pragma once
// AFTERLIFE - THE STUDIO SPACES
// Spaces made for a job in a mix: a damped plate for vocals, a foil plate for snares, a booth, a wood room, a live
// room for drums, a small hall for voices and a concert hall. Like the first eight they are generated here, the same
// every time, with no recordings bundled, but they are built the way a real space behaves:
//   - every octave has its own decay (the top dies sooner than the middle, as it does in air and on a damped plate),
//     and its own level, so a tail gets darker as it fades instead of hissing all the way down;
//   - a room's first reflections come from a box room worked out wall by wall (the image method), each bounce a
//     little duller and more blurred than the last, heard by two microphones; the wash takes over from them;
//   - a plate has no walls: it is dense from the first instant, and its lows arrive a few milliseconds after its
//     highs (a plate's own 'whip');
//   - left and right are different rooms' worth of echoes in the middle and top, and close to alike in the lows.
// DECAY is the tail at 500 Hz to 1 kHz. A room grows and shrinks a little with it.
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <juce_dsp/juce_dsp.h>
#include <cmath>
#include <vector>

namespace after
{
namespace studio
{
constexpr int kBands = 9;   // 62.5 Hz to 16 kHz, an octave apart

struct Def
{
    const char* name;
    const char* use;             // what it's for, in a word or two (shown beside its name in a list)
    const char* blurb;
    float decay;                 // default decay (s)
    bool plate;                  // a plate: no walls, dense at once. Otherwise a box room.
    float decayAt[kBands];       // each octave's decay, as a share of DECAY
    float levelDb[kBands];       // each octave's level as the tail starts (dB against 1 kHz)
    float disperseMs;            // plates: how much later 100 Hz arrives than the very top
    float attackMs;              // the wash swells in over this
    float room[3];               // the room, metres (at the default decay)
    float source[3], micL[3], micR[3];   // where the sound and the two microphones are, as shares of the room
    float earlyDb;               // the first reflections against the wash (0 = as the room gives them)
    float smearMs;               // how far a wall blurs a reflection
    float gentleMs;              // the reflections come up over this (a hall's first ones are soft; a drum room's hit at once)
    float washMs;                // by when the wash has taken over from the reflections
    float lowAlike;              // how alike left and right are below 150 Hz (0 to 1)
    float width;
};

inline const std::vector<Def>& defs()
{
    static const std::vector<Def> s {
        { "SILVER PLATE", "vocals", "A damped studio plate. Smooth and warm: a vocal's sheen without the splash.", 1.6f, true,
          { 1.25f, 1.25f, 1.15f, 1.05f, 1.00f, 0.88f, 0.68f, 0.48f, 0.32f },
          { -9.0f, -4.0f, -1.5f, 0.0f, 0.0f, -0.3f, -0.8f, -2.0f, -5.0f },
          9.0f, 1.5f, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, 0.0f, 0.0f, 0.0f, 0.0f, 0.30f, 1.00f },
        { "GOLD FOIL", "snare, toms, percussion", "A small foil plate. Short, tight and dense: snares, toms and percussion.", 1.0f, true,
          { 1.10f, 1.10f, 1.05f, 1.00f, 1.00f, 0.92f, 0.78f, 0.60f, 0.42f },
          { -12.0f, -6.0f, -2.0f, 0.0f, 0.0f, 0.0f, -0.5f, -2.0f, -5.0f },
          4.0f, 0.5f, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, 0.0f, 0.0f, 0.0f, 0.0f, 0.20f, 1.00f },
        { "CONFESSIONAL", "a dry booth", "A padded booth. Close and dry: a little air around a voice or a guitar.", 0.35f, false,
          { 1.40f, 1.30f, 1.15f, 1.00f, 0.95f, 0.85f, 0.75f, 0.60f, 0.45f },
          { -4.0f, -2.0f, -1.0f, 0.0f, 0.0f, -0.5f, -1.5f, -3.0f, -6.0f },
          0.0f, 0.0f, { 3.4f, 2.7f, 2.4f }, { 0.42f, 0.36f, 0.55f }, { 0.63f, 0.71f, 0.52f }, { 0.31f, 0.74f, 0.50f }, 0.0f, 2.5f, 0.0f, 25.0f, 0.50f, 0.90f },
        { "ATTIC", "a timber room", "A timber room under the roof. Warm and lively: guitars, keys and percussion.", 0.7f, false,
          { 1.25f, 1.20f, 1.10f, 1.00f, 0.95f, 0.85f, 0.70f, 0.55f, 0.40f },
          { -3.0f, -1.5f, -0.5f, 0.0f, 0.0f, -0.5f, -1.5f, -3.0f, -6.0f },
          0.0f, 0.0f, { 6.6f, 4.9f, 3.1f }, { 0.36f, 0.31f, 0.40f }, { 0.67f, 0.78f, 0.55f }, { 0.28f, 0.80f, 0.52f }, 0.0f, 3.0f, 0.0f, 45.0f, 0.45f, 1.00f },
        { "GREAT HALL", "drums", "A big live room of wood and stone. The punch behind a drum kit.", 1.3f, false,
          { 1.20f, 1.15f, 1.10f, 1.00f, 0.95f, 0.85f, 0.70f, 0.50f, 0.35f },
          { -2.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f, -2.5f, -5.0f },
          0.0f, 2.0f, { 14.2f, 9.8f, 6.1f }, { 0.34f, 0.28f, 0.22f }, { 0.68f, 0.76f, 0.55f }, { 0.30f, 0.81f, 0.50f }, 2.0f, 4.0f, 0.0f, 80.0f, 0.40f, 1.00f },
        { "CHAPEL", "vocals, a soft hall", "A small stone chapel with a wooden roof. A soft hall for lead and backing vocals.", 2.0f, false,
          { 1.20f, 1.15f, 1.10f, 1.00f, 0.95f, 0.85f, 0.68f, 0.48f, 0.32f },
          { -5.0f, -2.5f, -1.0f, 0.0f, 0.0f, -0.5f, -1.5f, -3.5f, -7.0f },
          0.0f, 12.0f, { 18.3f, 11.2f, 8.9f }, { 0.30f, 0.44f, 0.20f }, { 0.72f, 0.70f, 0.45f }, { 0.75f, 0.27f, 0.47f }, -6.0f, 7.0f, 25.0f, 110.0f, 0.35f, 1.00f },
        { "OPERA HOUSE", "keys, strings, a lead", "A concert hall, plush and even. Keys, strings and a lead guitar that needs room.", 2.4f, false,
          { 1.30f, 1.20f, 1.10f, 1.00f, 0.95f, 0.85f, 0.70f, 0.50f, 0.33f },
          { -3.0f, -1.5f, -0.5f, 0.0f, 0.0f, -0.5f, -2.0f, -4.0f, -8.0f },
          0.0f, 25.0f, { 32.5f, 21.8f, 15.7f }, { 0.22f, 0.47f, 0.12f }, { 0.61f, 0.36f, 0.30f }, { 0.60f, 0.66f, 0.31f }, -4.0f, 9.0f, 40.0f, 150.0f, 0.35f, 1.00f },
    };
    return s;
}
inline int count() { return (int) defs().size(); }

namespace detail
{
constexpr float k60 = 6.9078f;   // ln(1000): -60 dB

/** A setting given per octave, read at any frequency (between the octaves: a straight line on a log frequency scale). */
inline float atHz (const float* table, float hz)
{
    const float pos = std::log2 (juce::jmax (20.0f, hz) / 62.5f);
    if (pos <= 0.0f) return table[0];
    if (pos >= (float) (kBands - 1)) return table[kBands - 1];
    const int i = (int) pos;
    return table[i] + (pos - (float) i) * (table[i + 1] - table[i]);
}

/** Noise with a bell-shaped spread of values (what a dense wash of echoes looks like), the same every time for a seed. */
struct Bell
{
    explicit Bell (juce::int64 seed) : rnd (seed) {}
    juce::Random rnd;
    float operator()()
    {   // twelve dice: near enough a bell curve, and the same on every machine (no log or cosine to round differently)
        float s = 0;
        for (int i = 0; i < 12; ++i) s += rnd.nextFloat();
        return s - 6.0f;
    }
};

struct OnePoleLow
{
    float a = 0, z = 0;
    void setHz (float hz, double sr) { a = (float) std::exp (-juce::MathConstants<double>::twoPi * juce::jmin ((double) hz, sr * 0.45) / sr); }
    float operator() (float x) { z = (1.0f - a) * x + a * z; return z; }
};

/** The wash: noise where every frequency starts at its own level and falls at its own rate. Made a slice at a time
    (short overlapping pieces, each one's spectrum turned down by how long that frequency has been ringing), so the
    statistics are those of a real tail: bell-shaped, dense, never repeating. Left and right share a third noise in
    the lows. It starts at the first sample. */
inline void wash (juce::AudioBuffer<float>& out, const Def& d, float rt, double sr, int index)
{
    const int n = out.getNumSamples();
    const int order = sr > 100000.0 ? 12 : sr > 50000.0 ? 11 : 10;
    const int N = 1 << order, hop = N / 4, half = N / 2;
    juce::dsp::FFT fft (order);

    float slowest = 0.0f;
    for (float m : d.decayAt) slowest = juce::jmax (slowest, rt * m);
    std::vector<float> level ((size_t) half + 1), fall ((size_t) half + 1), shared ((size_t) half + 1), own ((size_t) half + 1);
    for (int k = 0; k <= half; ++k)
    {
        const float hz = (float) (k * sr / N);
        const float t = rt * atHz (d.decayAt, hz);
        // an octave of white noise holds twice the energy of the one below: the levels here are per octave
        float lv = juce::Decibels::decibelsToGain (atHz (d.levelDb, hz)) / std::sqrt (juce::jmax (30.0f, hz) / 1000.0f);
        if (hz < 40.0f) lv *= (hz / 40.0f) * (hz / 40.0f);   // nothing subsonic
        level[(size_t) k] = lv;
        fall[(size_t) k] = std::exp (-k60 * (1.0f / t - 1.0f / slowest) * (float) (hop / sr));   // per slice, against the slowest octave
        const float a = d.lowAlike * (hz <= 150.0f ? 1.0f : hz >= 600.0f ? 0.0f : 0.5f + 0.5f * std::cos (juce::MathConstants<float>::pi * std::log2 (hz / 150.0f) / 2.0f));
        shared[(size_t) k] = std::sqrt (a); own[(size_t) k] = std::sqrt (1.0f - a);
    }

    // three noises: left's, right's, and the one they share. N samples of silence first, so the first slices fade nothing in.
    const int total = n + 2 * N;
    std::vector<float> noise[3];
    for (int c = 0; c < 3; ++c)
    {
        Bell bell ((juce::int64) (424243 + index * 1013 + c * 7919));
        noise[c].assign ((size_t) total, 0.0f);
        for (int i = 0; i < n; ++i) noise[c][(size_t) (N + i)] = bell();
    }
    std::vector<float> window ((size_t) N);
    for (int i = 0; i < N; ++i) window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) N);

    std::vector<float> acc[2] { std::vector<float> ((size_t) total, 0.0f), std::vector<float> ((size_t) total, 0.0f) };
    std::vector<float> spec[3] { std::vector<float> ((size_t) N * 2), std::vector<float> ((size_t) N * 2), std::vector<float> ((size_t) N * 2) };
    std::vector<float> work ((size_t) N * 2);
    std::vector<float> gain (level);
    for (int s = 0; s + N <= total; s += hop)
    {
        for (int c = 0; c < 3; ++c)
        {
            auto& sp = spec[c];
            for (int i = 0; i < N; ++i) sp[(size_t) i] = noise[c][(size_t) (s + i)] * window[(size_t) i];
            std::fill (sp.begin() + N, sp.end(), 0.0f);
            fft.performRealOnlyForwardTransform (sp.data(), true);
        }
        for (int ch = 0; ch < 2; ++ch)
        {
            for (int k = 0; k <= half; ++k)
            {
                const float g = gain[(size_t) k], o = own[(size_t) k], sh = shared[(size_t) k];
                work[(size_t) (2 * k)]     = g * (o * spec[ch][(size_t) (2 * k)]     + sh * spec[2][(size_t) (2 * k)]);
                work[(size_t) (2 * k + 1)] = g * (o * spec[ch][(size_t) (2 * k + 1)] + sh * spec[2][(size_t) (2 * k + 1)]);
            }
            std::fill (work.begin() + N + 2, work.end(), 0.0f);
            fft.performRealOnlyInverseTransform (work.data());
            auto& a = acc[ch];
            for (int i = 0; i < N; ++i) a[(size_t) (s + i)] += work[(size_t) i] * window[(size_t) i];
        }
        // this slice's middle sits at (s + N/2 - N) samples into the tail: from there on every frequency keeps falling
        if (s + half - N >= 0) for (int k = 0; k <= half; ++k) gain[(size_t) k] *= fall[(size_t) k];
    }
    // the slowest octave's own fall, and the swell in, sample by sample
    const float attack = d.attackMs * 0.001f;
    for (int ch = 0; ch < 2; ++ch)
    {
        float* h = out.getWritePointer (ch);
        for (int i = 0; i < n; ++i)
        {
            const float t = (float) (i / sr);
            const float onset = attack > 0.0f ? 1.0f - std::exp (-t / attack) : 1.0f;
            h[i] = acc[ch][(size_t) (N + i)] * onset * std::exp (-k60 * t / slowest);
        }
    }
}

/** A plate's whip: every frequency arrives a little later the lower it is (delay = ms * sqrt (100 Hz / f)). */
inline void disperse (juce::AudioBuffer<float>& ir, float ms, double sr)
{
    if (ms <= 0.0f) return;
    const int n = ir.getNumSamples();
    int order = 8;
    while ((1 << order) < n + (int) (ms * 0.004 * sr) + 64 && order < 22) ++order;
    const int N = 1 << order;
    juce::dsp::FFT fft (order);
    std::vector<float> buf ((size_t) N * 2);
    for (int ch = 0; ch < ir.getNumChannels(); ++ch)
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        std::copy (ir.getReadPointer (ch), ir.getReadPointer (ch) + juce::jmin (n, N), buf.begin());
        fft.performRealOnlyForwardTransform (buf.data(), true);
        for (int k = 1; k <= N / 2; ++k)
        {
            const double hz = k * sr / N;
            // the phase whose slope is that delay: -4 pi * ms * sqrt (100 * f)
            const double ph = -4.0 * juce::MathConstants<double>::pi * (ms * 0.001) * std::sqrt (100.0 * hz);
            const float c = (float) std::cos (ph), s = (float) std::sin (ph);
            const float re = buf[(size_t) (2 * k)], im = buf[(size_t) (2 * k + 1)];
            buf[(size_t) (2 * k)] = re * c - im * s; buf[(size_t) (2 * k + 1)] = re * s + im * c;
        }
        std::fill (buf.begin() + N + 2, buf.end(), 0.0f);
        fft.performRealOnlyInverseTransform (buf.data());
        std::copy (buf.begin(), buf.begin() + juce::jmin (n, N), ir.getWritePointer (ch));
    }
}

/** A room's first reflections: a box room worked out wall by wall (the image method) for a sound and two microphones.
    Every bounce loses what the walls take (set so the room rings for 'rt'), a little more of its top, and is blurred a
    little further, the way real walls scatter. The walls aren't quite square. Time counts from when the sound itself
    reaches the nearer microphone (the chain's dry side is that sound). Returns when the first reflection arrives (s). */
inline float early (juce::AudioBuffer<float>& out, const Def& d, float rt, float scale, double sr, float tEnd, int index)
{
    const float c = 343.0f;
    const int n = out.getNumSamples();
    float L[3], src[3], mic[2][3];
    for (int i = 0; i < 3; ++i)
    {
        L[i] = d.room[i] * scale;
        src[i] = d.source[i] * L[i]; mic[0][i] = d.micL[i] * L[i]; mic[1][i] = d.micR[i] * L[i];
    }
    // what the walls take at each bounce, from the room's size and how long it rings (Eyring)
    const float V = L[0] * L[1] * L[2], S = 2.0f * (L[0] * L[1] + L[1] * L[2] + L[0] * L[2]);
    const float keep = std::exp (-0.5f * juce::jlimit (0.02f, 2.5f, 0.161f * V / (S * rt)));   // amplitude kept per bounce

    constexpr int groups = 6;
    std::vector<float> bus[2][groups];
    for (auto& m : bus) for (auto& b : m) b.assign ((size_t) n, 0.0f);
    // the blur a wall adds: a short burst of noise that dies away, different for each microphone
    std::vector<float> blur[2][groups];
    float blurShare[groups];
    for (int g = 0; g < groups; ++g)
    {
        blurShare[g] = juce::jmin (0.94f, 0.55f + 0.1f * (float) g);
        const int len = juce::jmax (4, (int) (d.smearMs * 0.001f * (1.0f + 0.6f * (float) g) * sr));
        for (int m = 0; m < 2; ++m)
        {
            Bell bell ((juce::int64) (77003 + index * 311 + g * 53 + m * 9973));
            auto& k = blur[m][g];
            k.resize ((size_t) len);
            double e = 0;
            for (int i = 0; i < len; ++i) { k[(size_t) i] = bell() * std::exp (-4.0f * (float) i / (float) len); e += (double) k[(size_t) i] * k[(size_t) i]; }
            const float norm = (float) (1.0 / std::sqrt (juce::jmax (1.0e-12, e)));
            for (auto& v : k) v *= norm;
        }
    }

    juce::Random rnd ((juce::int64) (55001 + index * 173));
    float direct = 1.0e9f;   // how long the sound itself takes to the nearer microphone
    for (int k = 0; k < 2; ++k)
    {
        const float dx = src[0] - mic[k][0], dy = src[1] - mic[k][1], dz = src[2] - mic[k][2];
        direct = juce::jmin (direct, std::sqrt (dx * dx + dy * dy + dz * dz) / c);
    }
    const float reach = (tEnd + direct) * c;
    const float gap = juce::jmax (0.0015f, 0.04f * d.washMs * 0.001f * scale);
    int R[3];
    for (int i = 0; i < 3; ++i) R[i] = (int) std::ceil (reach / (2.0f * L[i])) + 1;
    float first = tEnd;
    for (int l = -R[0]; l <= R[0]; ++l)
        for (int m = -R[1]; m <= R[1]; ++m)
            for (int q = -R[2]; q <= R[2]; ++q)
                for (int uvw = 0; uvw < 8; ++uvw)
                {
                    const int u = uvw & 1, v = (uvw >> 1) & 1, w = (uvw >> 2) & 1;
                    const int bounces = std::abs (l - u) + std::abs (l) + std::abs (m - v) + std::abs (m) + std::abs (q - w) + std::abs (q);
                    // the walls aren't quite square: each image sits a little off where a perfect box would put it
                    const float jx = (rnd.nextFloat() - 0.5f) * 0.08f * L[0], jy = (rnd.nextFloat() - 0.5f) * 0.08f * L[1], jz = (rnd.nextFloat() - 0.5f) * 0.08f * L[2];
                    if (bounces == 0) continue;   // the sound itself: the chain's dry side
                    const float img[3] { (float) (1 - 2 * u) * src[0] + 2.0f * (float) l * L[0] + jx,
                                         (float) (1 - 2 * v) * src[1] + 2.0f * (float) m * L[1] + jy,
                                         (float) (1 - 2 * w) * src[2] + 2.0f * (float) q * L[2] + jz };
                    const int g = juce::jmin (bounces, groups) - 1;
                    const float lost = std::pow (keep, (float) bounces);
                    for (int k = 0; k < 2; ++k)
                    {
                        const float dx = img[0] - mic[k][0], dy = img[1] - mic[k][1], dz = img[2] - mic[k][2];
                        const float dist = std::sqrt (dx * dx + dy * dy + dz * dz);
                        const float t = dist / c - direct;
                        // a reflection that lands within a few milliseconds of the sound itself (off the floor, mostly) only
                        // colours it: the bigger the room, the longer the gap before the first one that counts
                        if (t < gap || t >= tEnd) continue;
                        first = juce::jmin (first, t);
                        const float amp = lost / juce::jmax (0.5f, dist);
                        const float pos = t * (float) sr;
                        const int i0 = (int) pos;
                        const float fr = pos - (float) i0;
                        auto& b = bus[k][g];
                        const float mirrored = amp * (1.0f - blurShare[g]);
                        if (i0 + 1 < n) { b[(size_t) i0] += mirrored * (1.0f - fr); b[(size_t) (i0 + 1)] += mirrored * fr; }
                        const auto& bl = blur[k][g];
                        const float scattered = amp * blurShare[g];
                        for (int i = 0; i < (int) bl.size() && i0 + i < n; ++i) b[(size_t) (i0 + i)] += scattered * bl[(size_t) i];
                    }
                }
    for (int k = 0; k < 2; ++k)
    {
        float* h = out.getWritePointer (k);
        for (int g = 0; g < groups; ++g)
        {
            OnePoleLow a, b2;
            const float hz = 11000.0f * std::pow (0.74f, (float) g);
            a.setHz (hz, sr); b2.setHz (hz, sr);
            for (int i = 0; i < n; ++i) h[i] += b2 (a (bus[k][g][(size_t) i]));
        }
    }
    return first;
}

inline double energy (const juce::AudioBuffer<float>& b, int from, int to)
{
    double e = 0;
    from = juce::jlimit (0, b.getNumSamples(), from); to = juce::jlimit (from, b.getNumSamples(), to);
    for (int ch = 0; ch < b.getNumChannels(); ++ch)
    {
        const float* d = b.getReadPointer (ch);
        for (int i = from; i < to; ++i) e += (double) d[i] * d[i];
    }
    return e;
}
} // namespace detail

/** A studio space at the given decay (seconds for 500 Hz to 1 kHz to fall 60 dB), stereo, at the given sample rate.
    Not yet levelled or faded: the caller does that, as it does for the first eight. */
inline juce::AudioBuffer<float> build (int index, float decaySec, double sr)
{
    using namespace detail;
    index = juce::jlimit (0, count() - 1, index);
    const auto& d = defs()[(size_t) index];
    const float rt = juce::jlimit (0.1f, 15.0f, decaySec);
    const float scale = d.plate ? 1.0f : juce::jlimit (0.7f, 1.5f, std::sqrt (rt / d.decay));   // SIZE: the room grows with its tail
    const int len = juce::jmax (256, juce::jmin ((int) ((rt * 1.15f + d.attackMs * 0.002f + d.disperseMs * 0.004f + 0.05f) * sr), (int) (16.0 * sr)));
    juce::AudioBuffer<float> ir (2, len);
    ir.clear();
    wash (ir, d, rt, sr, index);

    if (! d.plate)
    {
        const float washAt = d.washMs * 0.001f * scale;   // the wash has taken over by here
        const float gentle = d.gentleMs * 0.001f * scale;
        const float tEnd = juce::jmin (washAt * 1.6f, (float) (len / sr));
        juce::AudioBuffer<float> er (2, juce::jmin (len, (int) (tEnd * sr) + 8));
        er.clear();
        const float first = early (er, d, rt, scale, sr, tEnd, index);
        // the reflections are as loud as the wash they hand over to (and then EARLY up or down)
        const int a = (int) (0.5f * washAt * sr), b = (int) (washAt * sr);
        const double eWash = energy (ir, a, b), eEarly = energy (er, a, b);
        const float g = eEarly > 1.0e-20 ? (float) std::sqrt (eWash / eEarly) * juce::Decibels::decibelsToGain (d.earlyDb) : 0.0f;
        for (int ch = 0; ch < 2; ++ch)
        {
            float* h = ir.getWritePointer (ch);
            const float* e = er.getReadPointer (ch);
            for (int i = 0; i < len; ++i)
            {
                const float t = (float) (i / sr);
                // the wash comes up from the first reflection to washAt; the reflections fade from 0.6 washAt to their end
                const float x = juce::jlimit (0.0f, 1.0f, (t - first) / juce::jmax (0.001f, washAt - first));
                const float up = x * x * (3.0f - 2.0f * x);
                float sum = h[i] * up;
                if (i < er.getNumSamples())
                {
                    const float y = juce::jlimit (0.0f, 1.0f, (t - 0.6f * washAt) / juce::jmax (0.001f, tEnd - 0.6f * washAt));
                    const float z = gentle > 0.0f ? juce::jlimit (0.0f, 1.0f, t / gentle) : 1.0f;
                    sum += e[i] * g * (0.5f + 0.5f * std::cos (juce::MathConstants<float>::pi * y)) * (0.25f + 0.75f * z * z * (3.0f - 2.0f * z));
                }
                h[i] = sum;
            }
        }
    }
    disperse (ir, d.disperseMs, sr);

    // no DC
    for (int ch = 0; ch < 2; ++ch)
    {
        OnePoleLow dc; dc.setHz (20.0f, sr);
        float* h = ir.getWritePointer (ch);
        for (int i = 0; i < len; ++i) h[i] -= dc (h[i]);
    }
    if (d.width < 0.999f)
    {
        float* l = ir.getWritePointer (0); float* r = ir.getWritePointer (1);
        for (int i = 0; i < len; ++i)
        {
            const float m = 0.5f * (l[i] + r[i]), s = 0.5f * (l[i] - r[i]) * d.width;
            l[i] = m + s; r[i] = m - s;
        }
    }
    return ir;
}
} // namespace studio
} // namespace after

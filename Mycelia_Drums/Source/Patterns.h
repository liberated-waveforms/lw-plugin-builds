// Mycelia — what each slot plays (the step data) and the rules that make new patterns.
#pragma once
#include "Library.h"
#include <array>

namespace myc {

constexpr int kMaxBars = 8, kMaxGrid = 32, kMaxSteps = kMaxBars * kMaxGrid;
enum : juce::uint8 { kRev = 1, kMute = 2 };

struct ShotPat {
    juce::String path;
    int grid = 16;                                  // steps per bar: 8, 16 or 32
    std::array<juce::uint8, kMaxSteps> vel {};      // 0 = no hit, 1..255 = how loud
};

struct LoopPat {
    juce::String path;
    double bpm = 0.0;
    int beats = 0;
    int grid = 16;                                  // the loop is cut into this many slices per bar
    std::array<juce::int16, kMaxSteps> src;         // which slice a step plays, -1 = the loop's own slice
    std::array<juce::uint8, kMaxSteps> flags {};    // kRev, kMute
    LoopPat() { src.fill(-1); }
    int slices() const { return beats * grid / 4; }
    int sliceAt(int step) const {
        const int L = slices();
        if (L <= 0) return 0;
        const int s = src[(size_t) step] < 0 ? step : (int) src[(size_t) step];
        return ((s % L) + L) % L;
    }
};

struct SlotModel { bool loopMode = false, locked = false; ShotPat shot; LoopPat loop; };
struct Model { std::array<SlotModel, (size_t) kNumSlots> slots; };

// ---- small helpers ------------------------------------------------------------------------------------
inline bool chance(juce::Random& r, double p) { return r.nextDouble() < p; }
inline int jitter(juce::Random& r, double amount) { return (int) std::lround((r.nextDouble() * 2.0 - 1.0) * amount); }
inline int pickWeighted(juce::Random& r, const double* w, int n, int except = -1) {
    double total = 0.0;
    for (int i = 0; i < n; ++i) if (i != except) total += w[i];
    if (total <= 0.0) return except >= 0 ? except : 0;
    double x = r.nextDouble() * total;
    for (int i = 0; i < n; ++i) { if (i == except) continue; if ((x -= w[i]) < 0.0) return i; }
    for (int i = n - 1; i >= 0; --i) if (i != except && w[i] > 0.0) return i;
    return 0;
}
// How strongly a bar ends a phrase (0 = not at all). Fills, drops and rolls go there.
inline double phraseEnd(int bar, int bars) {
    if (bars <= 1) return 0.0;
    if (bar == bars - 1) return bars == 2 ? 0.5 : 1.0;
    if (bars == 8 && bar == 3) return 0.6;
    if (bars >= 4 && (bar % 2) == 1) return 0.25;
    return 0.0;
}
inline double fillChance(double strength, double v) { return std::min(1.0, strength * v * 1.25); }

struct Grid32 {   // a pattern at 32 steps per bar, used while building one
    std::array<juce::uint8, kMaxSteps> v {};
    void put(int bar, int pos, int vel) { const int i = bar * 32 + pos; if (i >= 0 && i < kMaxSteps) v[(size_t) i] = (juce::uint8) juce::jlimit(1, 255, vel); }
    void clear(int bar, int pos) { const int i = bar * 32 + pos; if (i >= 0 && i < kMaxSteps) v[(size_t) i] = 0; }
    bool at(int bar, int pos) const { const int i = bar * 32 + pos; return i >= 0 && i < kMaxSteps && v[(size_t) i] != 0; }
};

// ---- one-shot patterns (positions are 32nd notes: 8 per beat, 0 = on the kick) ------------------------
inline void genKick(Grid32& p, int, int bars, double v, juce::Random& r) {
    for (int b = 0; b < bars; ++b) {
        for (int beat = 0; beat < 4; ++beat) p.put(b, beat * 8, 255);
        const double s = phraseEnd(b, bars);
        if (s <= 0.0 || !chance(r, fillChance(s, v))) continue;
        switch (r.nextInt(s >= 1.0 ? 4 : 3)) {
            case 0:  p.clear(b, 24); break;                                        // last kick out
            case 1:  p.put(b, 26, 150); p.put(b, 28, 190); p.put(b, 30, 225); break; // 16th roll into the next bar
            case 2:  p.put(b, 30, 210); break;                                     // extra kick just before the bar line
            default: p.clear(b, 16); p.clear(b, 24); break;                        // two-beat gap
        }
    }
}

// Bass shapes: bit n = the bass plays the n-th 32nd note of the beat (bit 0 is the kick and is never used).
constexpr int kBassShapes[8] = {
    0x10,   // offbeat          K . . . B . . .
    0x50,   // K-BB             K . . . B . B .
    0x54,   // rolling K-BBB    K . B . B . B .
    0x44,   // K-B-B            K . B . . . B .
    0x5C,   // gallop           K . B B B . B .
    0xFC,   // 32nd roll        K . B B B B B B
    0xEC,   // 32nd broken      K . B B . B B B
    0xDC,   // dark half-roll   K . B B B . B B
};
constexpr double kBassWeights[kNumStyles][8] = {
    { 5.0, 2.0, 1.0, 3.0, 0.0, 0.0, 0.0, 0.0 },   // Progressive
    { 0.5, 3.0, 5.0, 1.0, 2.0, 0.0, 0.0, 0.0 },   // Full-On
    { 0.0, 0.0, 1.0, 0.0, 3.0, 3.0, 2.0, 3.0 },   // Dark / Forest
    { 0.0, 0.0, 0.0, 0.0, 1.0, 5.0, 3.0, 3.0 },   // Hi-Tech
    { 2.0, 3.0, 4.0, 2.0, 1.0, 0.0, 0.0, 0.0 },   // Goa
};

inline void genBass(Grid32& p, const Grid32* kick, int style, int bars, double v, juce::Random& r) {
    const double* w = kBassWeights[juce::jlimit(0, kNumStyles - 1, style)];
    const int main = pickWeighted(r, w, 8);
    for (int b = 0; b < bars; ++b) {
        const double s = phraseEnd(b, bars);
        const bool fill = s > 0.0 && chance(r, fillChance(s, v));
        const int fillType = r.nextInt(s >= 1.0 ? 3 : 2);   // 0 drop the last beat, 1 roll it, 2 drop the last two
        for (int beat = 0; beat < 4; ++beat) {
            const int shape = chance(r, v * 0.35) ? pickWeighted(r, w, 8, main) : main;
            int mask = kBassShapes[shape];
            if (fill && beat == 3) mask = fillType == 1 ? 0xFC : 0;
            if (fill && fillType == 2 && beat == 2) mask = 0;
            for (int pos = 1; pos < 8; ++pos) {
                if ((mask & (1 << pos)) == 0) continue;
                const int at = beat * 8 + pos;
                if (kick != nullptr && kick->at(b, at)) continue;   // the bass never sits on a kick
                p.put(b, at, ((pos & 1) ? 185 : 225) + jitter(r, 15.0 * v));
            }
        }
    }
}

inline void genHats(Grid32& p, int style, int bars, double v, juce::Random& r) {
    static const double modeW[kNumStyles][3] = { { 6, 3, 1 }, { 3, 3, 4 }, { 0, 3, 7 }, { 0, 1, 9 }, { 4, 3, 3 } };
    static const double burstP[kNumStyles] = { 0.05, 0.1, 0.25, 0.4, 0.1 };
    const int st = juce::jlimit(0, kNumStyles - 1, style);
    const int mode = pickWeighted(r, modeW[st], 3);   // 0 offbeat, 1 offbeat + the 16th after, 2 all 16ths
    for (int b = 0; b < bars; ++b) {
        const double s = phraseEnd(b, bars);
        const bool fill = s > 0.0 && chance(r, fillChance(s, v));
        for (int beat = 0; beat < 4; ++beat) {
            auto hit = [&] (int pos, int vel) { p.put(b, beat * 8 + pos, vel + jitter(r, 25.0 * v)); };
            hit(4, 235);
            if (mode == 1) hit(6, 120);
            if (mode == 2) { if (!chance(r, v * 0.15)) hit(0, 90); hit(2, 140); hit(6, 140); }
            if (chance(r, burstP[st] * v)) { if (r.nextBool()) { hit(5, 110); hit(7, 150); } else { hit(1, 90); hit(3, 120); } }
            if (fill && beat == 3) for (int pos = 0; pos < 8; ++pos) hit(pos, 90 + pos * 20);   // roll up into the next bar
        }
    }
}

inline void genClap(Grid32& p, int style, int bars, double v, juce::Random& r) {
    const bool fast = style == DarkForest || style == HiTech;
    for (int b = 0; b < bars; ++b) {
        p.put(b, 8, 240); p.put(b, 24, 240);
        if (chance(r, v * 0.5)) p.put(b, 30, 95);   // ghost just before the bar line
        if (chance(r, v * 0.2)) p.put(b, 14, 80);   // ghost before beat 3
        const double s = phraseEnd(b, bars);
        if (s > 0.0 && chance(r, fillChance(s, v))) {
            if (fast) for (int pos = 0; pos < 8; ++pos) p.put(b, 24 + pos, 110 + pos * 18);
            else      for (int k = 0; k < 4; ++k) p.put(b, 24 + k * 2, 140 + k * 33);
        }
    }
}

inline void genPerc(Grid32& p, int, int bars, double v, juce::Random& r) {
    const int k = 3 + r.nextInt(5), rot = r.nextInt(16);
    std::array<bool, 16> e {};
    for (int i = 0; i < 16; ++i) e[(size_t) ((i + rot) % 16)] = ((i * k) % 16) < k;   // k hits spread evenly over 16
    std::array<int, 16> one {};
    for (int i = 0; i < 16; ++i) {
        if (!e[(size_t) i]) continue;
        int at = i;
        if (at % 4 == 0 && chance(r, 0.7)) { at = i + 1; if (e[(size_t) at]) continue; }   // mostly keep off the kick
        one[(size_t) at] = 150 + r.nextInt(90);
    }
    for (int b = 0; b < bars; ++b) {
        auto cur = one;
        if (b > 0 && chance(r, v * 0.3)) {
            if (r.nextBool()) {
                std::array<int, 16> moved {};
                const int d = r.nextBool() ? 1 : 15;
                for (int i = 0; i < 16; ++i) moved[(size_t) ((i + d) % 16)] = cur[(size_t) i];
                cur = moved;
            } else {
                int i; do { i = r.nextInt(16); } while (i % 4 == 0);
                cur[(size_t) i] = cur[(size_t) i] != 0 ? 0 : 140 + r.nextInt(80);
            }
        }
        const double s = phraseEnd(b, bars);
        if (s > 0.0 && chance(r, fillChance(s, v)))
            for (int i = 13; i < 16; ++i) cur[(size_t) i] = 150 + (i - 13) * 35;
        for (int i = 0; i < 16; ++i) if (cur[(size_t) i] != 0) p.put(b, i * 2, cur[(size_t) i]);
    }
}

inline void genFx(Grid32& p, int, int bars, double v, juce::Random& r) {
    const int block = bars >= 2 ? 2 : 1;
    std::vector<std::pair<int, int>> first;   // (16th inside the block, loudness)
    for (int b0 = 0; b0 < bars; b0 += block) {
        std::vector<std::pair<int, int>> hits;
        if (b0 > 0 && !chance(r, v)) hits = first;   // repeat the first block unless variation says otherwise
        else {
            const int count = 1 + ((block == 2 && chance(r, v)) ? 1 : 0);
            for (int c = 0; c < count; ++c) {
                int j; do { j = r.nextInt(16 * block); } while (j % 4 == 0 || (j % 4 != 2 && r.nextBool()));   // off the kick, mostly the off-beat
                hits.push_back({ j, 200 + r.nextInt(56) });
            }
            if (b0 == 0) first = hits;
        }
        for (auto [j, vel] : hits) p.put(b0 + j / 16, (j % 16) * 2, vel);
    }
}

// ---- Part B: FX and percussion ------------------------------------------------------------------------
// Hand drums: a Euclidean call (5-7 hits spread over 16, turned), answered by the next bar with its second
// half turned by one or two 16ths. Accents fall on the first hit after a gap and never on the kick; ghost
// notes fill in by style, a soft 32nd flams some accents, and phrase ends roll.
inline void genEthnic(Grid32& p, int style, int bars, double v, juce::Random& r) {
    static const double ghostRate[kNumStyles] = { 0.12, 0.25, 0.3, 0.2, 0.35 };
    const bool fast = style == DarkForest || style == HiTech;
    const int k = 5 + r.nextInt(3), rot = r.nextInt(16), turn = 1 + r.nextInt(2);
    std::array<int, 16> call {};
    for (int i = 0; i < 16; ++i) if (((i * k) % 16) < k) call[(size_t) ((i + rot) % 16)] = 1;
    std::array<int, 16> vel {};
    for (int i = 0; i < 16; ++i) {
        if (call[(size_t) i] == 0) continue;
        const bool accent = i % 4 != 0 && call[(size_t) ((i + 15) % 16)] == 0;
        vel[(size_t) i] = i % 4 == 0 ? 115 + r.nextInt(30) : accent ? 210 + r.nextInt(45) : 150 + r.nextInt(40);
    }
    std::array<int, 16> answer = vel;
    for (int i = 0; i < 8; ++i) answer[(size_t) (8 + (i + turn) % 8)] = vel[(size_t) (8 + i)];
    for (int i : { 8, 12 }) if (answer[(size_t) i] > 145) answer[(size_t) i] = 115 + r.nextInt(30);   // accents stay off the kick
    const double ghosts = ghostRate[juce::jlimit(0, kNumStyles - 1, style)] * (0.5 + v);
    for (int b = 0; b < bars; ++b) {
        auto cur = (b % 2 == 1) ? answer : vel;
        if (b >= 2 && chance(r, v * 0.3)) {   // later bars: one hit comes or goes (never on the kick)
            int i; do { i = r.nextInt(16); } while (i % 4 == 0);
            cur[(size_t) i] = cur[(size_t) i] != 0 ? 0 : 150 + r.nextInt(60);
        }
        for (int i = 0; i < 16; ++i)
            if (cur[(size_t) i] == 0 && i % 4 != 0 && chance(r, ghosts)) cur[(size_t) i] = 55 + r.nextInt(40);
        const double s = phraseEnd(b, bars);
        const bool roll = s > 0.0 && chance(r, fillChance(s, v));
        for (int i = 0; i < (roll ? 12 : 16); ++i) {
            if (cur[(size_t) i] == 0) continue;
            p.put(b, i * 2, cur[(size_t) i]);
            if (cur[(size_t) i] >= 210 && chance(r, 0.15 + 0.35 * v)) p.put(b, i * 2 - 1, 60 + r.nextInt(30));   // flam
        }
        if (roll) {   // the last beat rolls into the next phrase
            if (fast) for (int pos = 24; pos < 32; ++pos) p.put(b, pos, 90 + (pos - 24) * 22);
            else      for (int pos = 24; pos < 32; pos += 2) p.put(b, pos, 120 + (pos - 24) * 16);
        }
    }
}

// Toms: two or three syncopated strokes (on 16ths 3, 6, 7, 10, 11 and 14); the answer bar moves one to the
// next spot or drops it. Phrase ends fill with 3-3-2 or a 16th crescendo; the last bar fills more often than not.
inline void genToms(Grid32& p, int, int bars, double v, juce::Random& r) {
    static const int spots[] = { 3, 6, 7, 10, 11, 14 };
    std::array<int, 16> call {};
    for (int n = 2 + (chance(r, 0.3 + 0.4 * v) ? 1 : 0); n > 0;) {
        const int at = spots[r.nextInt(6)];
        if (call[(size_t) at] == 0) { call[(size_t) at] = 180 + r.nextInt(60); --n; }
    }
    auto answer = call;
    std::vector<int> on;
    for (int i = 0; i < 6; ++i) if (call[(size_t) spots[i]] != 0) on.push_back(i);
    const int from = on[(size_t) r.nextInt((int) on.size())], to = juce::jlimit(0, 5, from + (r.nextBool() ? 1 : -1));
    if (r.nextBool() && answer[(size_t) spots[to]] == 0) answer[(size_t) spots[to]] = call[(size_t) spots[from]];   // moves...
    answer[(size_t) spots[from]] = 0;                                                                            // ...or drops
    for (int b = 0; b < bars; ++b) {
        auto cur = (b % 2 == 1) ? answer : call;
        const double s = phraseEnd(b, bars);
        const double fill = (bars > 1 && b == bars - 1) ? 0.6 + 0.4 * v : s > 0.0 ? fillChance(s, v) : 0.0;
        if (fill > 0.0 && chance(r, fill)) {
            const int f0 = (bars >= 4 && b == bars - 1) ? 0 : 8;   // a long phrase's last bar fills all through
            for (int i = f0; i < 16; ++i) cur[(size_t) i] = 0;
            if (r.nextBool())
                for (int g = f0; g < 16; g += 8) { cur[(size_t) g] = 200; cur[(size_t) g + 3] = 220; cur[(size_t) g + 6] = 245; }   // 3-3-2
            else
                for (int i = f0; i < 16; ++i) cur[(size_t) i] = 100 + (i - f0) * 150 / (15 - f0);   // 16th crescendo
        }
        for (int i = 0; i < 16; ++i) if (cur[(size_t) i] != 0) p.put(b, i * 2, cur[(size_t) i]);
    }
}

// Shaker: every 16th, shaped by an accent contour the style leans to (off-beat push, rolling or late push);
// Dark and Hi-Tech add 32nd pickups before the accents. Phrase ends either breathe (the last beat drops out)
// or swell into the next bar.
inline void genShaker(Grid32& p, int style, int bars, double v, juce::Random& r) {
    static const int contour[3][4] = { { 120, 70, 230, 80 }, { 90, 150, 230, 150 }, { 100, 70, 150, 235 } };
    static const double lean[kNumStyles][3] = { { 0.6, 0.2, 0.2 }, { 0.3, 0.5, 0.2 }, { 0.2, 0.3, 0.5 }, { 0.2, 0.5, 0.3 }, { 0.4, 0.4, 0.2 } };
    const int c = pickWeighted(r, lean[juce::jlimit(0, kNumStyles - 1, style)], 3);
    const bool fast = style == DarkForest || style == HiTech;
    for (int b = 0; b < bars; ++b) {
        const double s = phraseEnd(b, bars);
        const int end = (s > 0.0 && chance(r, fillChance(s, v))) ? 1 + r.nextInt(2) : 0;   // 1 = breath, 2 = swell
        for (int i = 0; i < 16; ++i) {
            if (end == 1 && i >= 12) break;
            const int base = contour[c][i % 4];
            p.put(b, i * 2, end == 2 && i >= 8 ? 80 + (i - 8) * 24 : base + jitter(r, 6.0 + 14.0 * v));
            if (fast && base >= 230 && chance(r, 0.2 + 0.3 * v)) p.put(b, i * 2 - 1, 60 + r.nextInt(30));
        }
    }
}

// Glitch: most bars stay empty but for a stray tick on an odd 32nd. Bursts of 3-10 32nds (fading, growing or
// gated) gather at phrase ends, running into the next bar line.
inline void genGlitch(Grid32& p, int, int bars, double v, juce::Random& r) {
    for (int b = 0; b < bars; ++b) {
        if (chance(r, 0.2 + 0.3 * v))
            for (int t = chance(r, v * 0.5) ? 2 : 1; t > 0; --t) p.put(b, 1 + 2 * r.nextInt(16), 90 + r.nextInt(80));
        const double s = phraseEnd(b, bars);
        const bool atEnd = s > 0.0 || bars == 1;
        const double burst = s > 0.0 ? fillChance(s, v) : bars == 1 ? 0.4 + 0.4 * v : 0.08 + 0.12 * v;
        if (!chance(r, burst)) continue;
        const int len = 3 + r.nextInt(8), kind = r.nextInt(3);   // 0 fades, 1 grows, 2 gates
        const int start = atEnd ? 32 - len : 1 + r.nextInt(31 - len);
        for (int k = 0; k < len; ++k) {
            if (kind == 2 && k > 0 && chance(r, 0.35)) continue;
            const double t = (double) k / (len - 1);
            p.put(b, start + k, kind == 0 ? (int) (250 - 160 * t) : kind == 1 ? (int) (90 + 160 * t) : 220);
        }
    }
}

// Zaps: a call in beats 1-2 answered in beats 3-4, or one bar calling and the next answering. Some hits
// double, a 16th apart (a 32nd for Dark and Hi-Tech), and the last phrase end gets a triple.
inline void genZap(Grid32& p, int style, int bars, double v, juce::Random& r) {
    const bool fast = style == DarkForest || style == HiTech;
    const int gap = fast ? 1 : 2, span = (bars >= 2 && r.nextBool()) ? 32 : 16;   // span = how long the call is, in 32nds
    std::vector<std::pair<int, int>> call;   // (32nd inside the call, loudness)
    for (int n = chance(r, 0.2 + 0.5 * v) ? 2 : 1; n > 0; --n) {
        int j; do { j = 2 * r.nextInt(span / 2); } while (j % 8 == 0 || j + gap >= span);   // a 16th off the kick
        call.push_back({ j, 190 + r.nextInt(60) });
        if (chance(r, 0.25 + 0.35 * v)) call.push_back({ j + gap, 150 + r.nextInt(50) });   // a double
    }
    auto answer = call;
    for (auto& h : answer) h.second = h.second * 4 / 5;   // the answer is a little softer...
    if (chance(r, 0.5 + 0.4 * v)) {                       // ...and often moves one hit by a 16th
        auto& h = answer[(size_t) r.nextInt((int) answer.size())];
        const int to = h.first + (r.nextBool() ? 2 : -2);
        if (to > 0 && to < span && to % 8 != 0) h.first = to;
    }
    for (int c0 = 0; c0 < bars * 32; c0 += 2 * span) {
        for (auto [j, vel] : call) p.put(0, c0 + j, vel);
        for (auto [j, vel] : answer) if (c0 + span + j < bars * 32) p.put(0, c0 + span + j, vel);
    }
    const int last = bars - 1;
    if (chance(r, bars == 1 ? 0.3 * v : fillChance(phraseEnd(last, bars), v))) {   // a triple into the next phrase
        for (int pos = 24; pos < 32; ++pos) p.clear(last, pos);
        for (int k = 0; k < 3; ++k) p.put(last, 32 - (3 - k) * gap, 170 + k * 40);
    }
}

// Sweep: one hit per pattern, early enough that the sound's loudest point lands on the pattern's downbeat.
// stepsToPeak = 32nds from the start of the sound to that point, at the song's tempo and the row's pitch.
inline void genSweep(Grid32& p, int bars, int stepsToPeak) {
    const int n = bars * 32;
    p.put(0, (n - std::max(0, stepsToPeak) % n) % n, 255);
}

// ---- converting and copying ---------------------------------------------------------------------------
inline Grid32 toGrid32(const ShotPat& s) {
    Grid32 g;
    const int step = 32 / s.grid;
    for (int i = 0; i < kMaxBars * s.grid; ++i) g.v[(size_t) (i * step)] = s.vel[(size_t) i];
    return g;
}
inline void tileShot(ShotPat& s, int n) {   // the steps after the pattern repeat it, so longer lengths keep it
    for (int i = n; i < kMaxBars * s.grid; ++i) s.vel[(size_t) i] = s.vel[(size_t) (i % n)];
}
inline void tileLoop(LoopPat& p, int n) {
    for (int i = n; i < kMaxBars * p.grid; ++i) { p.src[(size_t) i] = p.src[(size_t) (i % n)]; p.flags[(size_t) i] = p.flags[(size_t) (i % n)]; }
}
inline void toShot(const Grid32& p, int bars, ShotPat& out) {
    bool odd = false;
    for (int i = 1; i < bars * 32; i += 2) odd = odd || p.v[(size_t) i] != 0;
    out.grid = odd ? 32 : 16;   // a new pattern picks the grid it needs
    out.vel.fill(0);
    const int n = bars * out.grid, step = 32 / out.grid;
    for (int i = 0; i < n; ++i) out.vel[(size_t) i] = p.v[(size_t) (i * step)];
    tileShot(out, n);
}
inline void regridShot(ShotPat& s, int g) {
    if (g == s.grid) return;
    std::array<juce::uint8, kMaxSteps> out {};
    for (int i = 0; i < kMaxBars * s.grid; ++i)
        if (s.vel[(size_t) i] != 0) { const int j = i * g / s.grid; out[(size_t) j] = std::max(out[(size_t) j], s.vel[(size_t) i]); }
    s.vel = out; s.grid = g;
}
inline void regridLoop(LoopPat& p, int g) {
    if (g == p.grid) return;
    LoopPat q = p;
    q.grid = g; q.src.fill(-1); q.flags.fill(0);
    if (g > p.grid) {   // finer: each slice splits; a reversed slice plays its parts back to front
        const int k = g / p.grid;
        for (int j = 0; j < kMaxBars * g; ++j) {
            const int i = j / k, sub = j % k;
            const bool rev = (p.flags[(size_t) i] & kRev) != 0;
            q.flags[(size_t) j] = p.flags[(size_t) i];
            if (p.src[(size_t) i] >= 0) q.src[(size_t) j] = (juce::int16) (p.src[(size_t) i] * k + (rev ? k - 1 - sub : sub));
            else if (rev) q.src[(size_t) j] = (juce::int16) (i * k + (k - 1 - sub));
        }
    } else {            // coarser: a step keeps the slice its first part came from
        const int k = p.grid / g;
        for (int j = 0; j < kMaxBars * g; ++j) {
            const int i = j * k;
            q.flags[(size_t) j] = p.flags[(size_t) i];
            if (p.src[(size_t) i] >= 0) q.src[(size_t) j] = (juce::int16) (p.src[(size_t) i] / k);
        }
    }
    p = q;
}

// ---- the dice -----------------------------------------------------------------------------------------
// stepsToPeak: for a sweep, the 32nds from the start of its sound to the loudest point (see genSweep).
inline void rollShot(int slot, ShotPat& out, const ShotPat* kick, int style, int bars, double v, juce::Random& r, int stepsToPeak = 0) {
    Grid32 p;
    Grid32 k;
    if (kick != nullptr) k = toGrid32(*kick);
    switch (slot) {
        case Kick: genKick(p, style, bars, v, r); break;
        case Bass: genBass(p, kick != nullptr ? &k : nullptr, style, bars, v, r); break;
        case Hats: genHats(p, style, bars, v, r); break;
        case Clap: genClap(p, style, bars, v, r); break;
        case Perc: genPerc(p, style, bars, v, r); break;
        case Ethnic: genEthnic(p, style, bars, v, r); break;
        case Toms:   genToms(p, style, bars, v, r); break;
        case Shaker: genShaker(p, style, bars, v, r); break;
        case Glitch: genGlitch(p, style, bars, v, r); break;
        case Zap:    genZap(p, style, bars, v, r); break;
        case Sweep:  genSweep(p, bars, stepsToPeak); break;
        default:   genFx(p, style, bars, v, r); break;
    }
    toShot(p, bars, out);
}

// Loop dice: slices only swap with slices from the same spot in a beat (so kicks stay on the beat), and
// repeats, reverses and rolls gather at the ends of phrases. Bar 1 changes least, so the loop stays known.
// shuffle > 1 cuts harder (glitch loops get 2).
inline void rollLoop(LoopPat& p, int bars, double v, juce::Random& r, double shuffle = 1.0) {
    p.src.fill(-1); p.flags.fill(0);
    const int L = p.slices(), spb = p.grid / 4, n = bars * p.grid;
    if (L <= 0 || spb <= 0) return;
    const int beatsInLoop = std::max(1, L / spb);
    for (int i = 0; i < n; ++i) {
        const int bar = i / p.grid, beat = (i % p.grid) / spb, inBeat = i % spb;
        const double s = phraseEnd(bar, bars);
        const bool zone = s > 0.0 && (beat == 3 || (s >= 1.0 && beat == 2));
        const double k = (bar == 0 ? 0.5 : 1.0) * v * shuffle;
        if (beatsInLoop > 1 && chance(r, (inBeat == 0 ? 0.3 : 0.4) * k))
            p.src[(size_t) i] = (juce::int16) (r.nextInt(beatsInLoop) * spb + inBeat);
        if (inBeat != 0 && chance(r, (zone ? 0.6 * s : 0.15) * k)) {
            p.src[(size_t) i] = (juce::int16) p.sliceAt(i - 1);
            p.flags[(size_t) i] = (juce::uint8) (p.flags[(size_t) (i - 1)] & kRev);
        }
        if (chance(r, (zone ? 0.4 * s : 0.06) * k)) p.flags[(size_t) i] ^= kRev;
        if (inBeat != 0 && chance(r, 0.05 * k)) p.flags[(size_t) i] |= kMute;
    }
    tileLoop(p, n);
}

} // namespace myc

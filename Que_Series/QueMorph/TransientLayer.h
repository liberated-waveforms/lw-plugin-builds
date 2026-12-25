#pragma once
// TransientLayer — QueSlide's fast layer: exact transients and per-bin attack/release (as MMorph's).
//
// The main engine looks through windows up to 8192 (lows 2048, highs 1024..8192), so a hit is smeared over
// 25..90 ms. This layer runs on the engine's output with a 256-sample window and a hop of 64
// (1.5 ms at 44.1 kHz). For y (engine output), A and B (both delayed to line up with y), per bin k:
//   raw    = |X(k)| of this short frame (power averaged over bins k-1..k+1, so one noisy bin can't flicker)
//   follow = raw through an attack/release follower (A and B knobs; 0 ms = raw, exact)
//   slow   = Hann-weighted average of follow^2 (raw^2 for y) over +-2048 samples around the frame
//            (centred, uses lookahead)
// The output's fine envelope becomes
//   slowY * ((1-r) followA/slowA + r followB/slowB)
// i.e. y's bins get G = that / rawY (clamped -40..+12 dB). Everything slower than the slow window
// stays as the engine made it; everything faster comes from A and B, by the ratio (Morph x Dynamics A/B).
// Loudness: the engine matches y to A's level, so the whole frame is also scaled by (slow B power /
// slow y power)^(r/2): at r = 1 the output has B's broadband loudness (clamped -60..+24 dB).
// r = 0 with A's knobs at 0: G = 1, up to how close the engine output is to A.
// Smear gate: where this short frame of A is more than 18 dB below y, y follows A down (squared), so
// the engine's time spread can't sound in A's gaps.
// Latency: kSpan * kHop + kN = 2304 samples on top of the engine.
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace trans {
constexpr int kOrder = 8, kN = 1 << kOrder, kHop = kN / 4, kBins = kN / 2 + 1;
constexpr int kSpan = 32;                    // frames on each side of the centre (32 * 64 = 2048 samples)
constexpr int kRing = 128;                   // frame ring, >= 2 * kSpan + 1
constexpr int kLatency = kSpan * kHop + kN;  // 2304
constexpr int kOut = 4096;                   // output queue, power of 2, > kN
constexpr float kFullScale = (kN / 4.f) * (kN / 4.f) * 1.5f; // power of a full-scale sine in one frame
}

class TransientLayer {
public:
    struct Params {
        float ratio = 0.5f;
        float attackAms = 0.f, releaseAms = 0.f, attackBms = 0.f, releaseBms = 0.f;
        float bGateDb = -70.f;
        bool bypass = false;  // solo modes: y passes through (same latency)
        double sampleRate = 44100.0;
    };

    // alignDelay = the engine's latency: A and B are delayed by it so they line up with y.
    // maxAlign: room for a larger delay later, set with setAlign() (no allocation, for the audio thread)
    void prepare(int alignDelay, int maxAlign = 0) {
        using namespace trans;
        delA.assign((size_t) std::max(alignDelay, maxAlign), 0.f); delB = delA; alignN = alignDelay;
        ring.assign((size_t) kRing, Frame {});
        fbuf.assign((size_t) (2 * kN), 0.f);
        for (int i = 0; i < kN; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos(2.f * juce::MathConstants<float>::pi * (float) i / (float) kN);
        double ws = 0.0;
        for (int d = -kSpan; d <= kSpan; ++d) ws += (slowW[(size_t) (d + kSpan)] = 0.5f + 0.5f * std::cos(juce::MathConstants<float>::pi * (float) d / (float) (kSpan + 1)));
        for (auto& w : slowW) w = (float) (w / ws);
        reset();
    }

    void setAlign(int alignDelay) { alignN = std::min(alignDelay, (int) delA.size()); reset(); }

    void reset() {
        std::fill(delA.begin(), delA.end(), 0.f); std::fill(delB.begin(), delB.end(), 0.f);
        for (auto& f : ring) f = Frame {};
        inY.fill(0.f); inA.fill(0.f); inB.fill(0.f); outQ.fill(0.f);
        folA.fill(0.f); folB.fill(0.f);
        dPos = inPos = outPos = hop = 0; frames = 0; presence = 0.f;
    }

    float process(float y, float a, float b, const Params& p) {
        using namespace trans;
        const float out = outQ[(size_t) outPos]; outQ[(size_t) outPos] = 0.f; outPos = (outPos + 1) & (kOut - 1);
        float ad = a, bd = b;
        if (alignN > 0) {
            ad = delA[(size_t) dPos]; delA[(size_t) dPos] = a;
            bd = delB[(size_t) dPos]; delB[(size_t) dPos] = b;
            if (++dPos >= alignN) dPos = 0;
        }
        inY[(size_t) inPos] = y; inA[(size_t) inPos] = ad; inB[(size_t) inPos] = bd; inPos = (inPos + 1) & (kN - 1);
        if (++hop == kHop) { hop = 0; doFrame(p); }
        return out;
    }

private:
    using Bins = std::array<float, trans::kBins>;
    struct Frame { std::array<float, 2 * trans::kBins> Y {}; Bins pY {}, pA {}, pB {}, fA {}, fB {}; };

    void analyse(const std::array<float, trans::kN>& in, Bins& pw, std::array<float, 2 * trans::kBins>* keep) {
        using namespace trans;
        for (int i = 0; i < kN; ++i) fbuf[(size_t) i] = in[(size_t) ((inPos + i) & (kN - 1))] * win[(size_t) i];
        std::fill(fbuf.begin() + kN, fbuf.end(), 0.f);
        fft.performRealOnlyForwardTransform(fbuf.data(), true);
        if (keep != nullptr) std::copy(fbuf.begin(), fbuf.begin() + 2 * kBins, keep->begin());
        for (int k = 0; k < kBins; ++k) P[(size_t) k] = fbuf[(size_t) (2 * k)] * fbuf[(size_t) (2 * k)] + fbuf[(size_t) (2 * k + 1)] * fbuf[(size_t) (2 * k + 1)];
        for (int k = 0; k < kBins; ++k) {
            const float l = P[(size_t) std::abs(k - 1)], r = P[(size_t) (k + 1 < kBins ? k + 1 : kBins - 2)];
            pw[(size_t) k] = 0.25f * (l + 2.f * P[(size_t) k] + r);
        }
    }

    static void follow(const Bins& pw, Bins& st, Bins& out, float ca, float cr) {
        for (int k = 0; k < trans::kBins; ++k) {
            const float x = std::sqrt(pw[(size_t) k]);
            float& v = st[(size_t) k];
            v += (x > v ? ca : cr) * (x - v);
            out[(size_t) k] = v;
        }
    }

    void doFrame(const Params& p) {
        using namespace trans;
        const int j = (int) (frames & (kRing - 1));
        Frame& F = ring[(size_t) j];
        analyse(inY, F.pY, &F.Y);
        analyse(inA, F.pA, nullptr);
        analyse(inB, F.pB, nullptr);
        const float hopMs = (float) (1000.0 * kHop / p.sampleRate);
        auto coef = [hopMs] (float ms) { return ms > 0.f ? 1.f - std::exp(-hopMs / ms) : 1.f; };
        follow(F.pA, folA, F.fA, coef(p.attackAms), coef(p.releaseAms));
        follow(F.pB, folB, F.fB, coef(p.attackBms), coef(p.releaseBms));
        ++frames;

        // the frame kSpan behind the newest is the one written out; slow = centred average around it
        const Frame& C = ring[(size_t) ((j - kSpan) & (kRing - 1))];
        Bins sY {}, sA {}, sB {};
        for (int d = -kSpan; d <= kSpan; ++d) {
            const Frame& Q = ring[(size_t) ((j - kSpan + d) & (kRing - 1))];
            const float w = slowW[(size_t) (d + kSpan)];
            for (int k = 0; k < kBins; ++k) { // A and B: slow of the followed level, so a long release doesn't read as a boost
                sY[(size_t) k] += w * Q.pY[(size_t) k];
                sA[(size_t) k] += w * Q.fA[(size_t) k] * Q.fA[(size_t) k]; sB[(size_t) k] += w * Q.fB[(size_t) k] * Q.fB[(size_t) k];
            }
        }
        double eB = 0.0, eY = 0.0; for (int k = 0; k < kBins; ++k) { eB += sB[(size_t) k]; eY += sY[(size_t) k]; }
        const float levB = 10.f * std::log10((float) (eB / kFullScale) + 1.0e-30f);
        presence += 0.05f * ((levB > p.bGateDb ? 1.f : 0.f) - presence);
        const float re = p.ratio * presence;
        // loudness: y comes out at A's level (engine auto level); move it toward B's broadband level by re
        const float loud = eY > 1.0e-20 ? std::clamp((float) std::pow(eB / eY, 0.5 * re), 1.0e-3f, 16.f) : 1.f;
        // smear gate: y can't sound where A is silent. The engine's big windows spread a note 25..90 ms
        // to each side, and the loudness above would lift that spread to B's level in A's gaps.
        // Unity while this frame of A is within 18 dB of y (Harmonics / Noise / auto level stay inside
        // that), below it y falls with the square of the shortfall.
        double eAf = 0.0, eYf = 0.0; for (int k = 0; k < kBins; ++k) { eAf += C.pA[(size_t) k]; eYf += C.pY[(size_t) k]; }
        const float q = eYf > 1.0e-20 ? 8.f * (float) std::sqrt(eAf / eYf) : 1.f, gate = q >= 1.f ? 1.f : q * q;

        for (int k = 0; k < kBins; ++k) {
            float g = 1.f;
            if (!p.bypass) {
                constexpr float eps = 1.0e-9f;
                const float slY = std::sqrt(sY[(size_t) k]), slA = std::sqrt(sA[(size_t) k]), slB = std::sqrt(sB[(size_t) k]);
                const float rawY = std::sqrt(C.pY[(size_t) k]);
                const float target = slY * ((1.f - re) * (C.fA[(size_t) k] + eps) / (slA + eps) + re * (C.fB[(size_t) k] + eps) / (slB + eps));
                g = std::clamp(target / std::max(rawY, 1.0e-6f * slY + 1.0e-12f), 0.01f, 4.f) * loud * gate;
            }
            fbuf[(size_t) (2 * k)] = C.Y[(size_t) (2 * k)] * g;
            fbuf[(size_t) (2 * k + 1)] = C.Y[(size_t) (2 * k + 1)] * g;
        }
        std::fill(fbuf.begin() + 2 * kBins, fbuf.end(), 0.f);
        fft.performRealOnlyInverseTransform(fbuf.data());
        constexpr float norm = 2.f / 3.f; // Hann x Hann at hop N/4 sums to 1.5
        for (int i = 0; i < kN; ++i) outQ[(size_t) ((outPos + i) & (kOut - 1))] += fbuf[(size_t) i] * win[(size_t) i] * norm;
    }

    juce::dsp::FFT fft { trans::kOrder };
    std::vector<float> delA, delB, fbuf;
    std::vector<Frame> ring;
    std::array<float, trans::kN> inY {}, inA {}, inB {}, win {};
    std::array<float, trans::kOut> outQ {};
    std::array<float, 2 * trans::kSpan + 1> slowW {};
    Bins P {}, folA {}, folB {};
    int dPos = 0, inPos = 0, outPos = 0, hop = 0, alignN = 0;
    long long frames = 0;
    float presence = 0.f;
};

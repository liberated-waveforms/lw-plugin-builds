// QueSlide — experimental morph, A (main input) x B (sidechain). One channel.
// Two layers only: formants (the envelope) and harmonic content (A's spectral peaks). No pitch or note
// detection, no oscillators: the output is A's own spectrum, reshaped.
//
// Per hop of 512 samples (256 at the smallest Resolution), two analysis paths over the same moment:
//   lows  window 2048 at every Resolution: the few, wide-apart low harmonics stay in a few wide bands;
//   highs window 1024..8192 (the Resolution; default 4096, 10.8 Hz bins) above the crossover
//   (200..400 Hz, raised cosine). Both sit centred in one 8192-sample buffer, so latency is 8192 at
//   every Resolution (prepare(sr, orderS, ringN)).
//   Highs regions follow the harmonic series: harmonics are evenly spaced in Hz, so their count grows
//   with frequency, and that is where a bigger window spends its detail. A region is at least
//   2^(k (1 - w)) bins wide, k = orderS - 10, w = 0 at 400 Hz .. 1 at the top, linear in Hz:
//   near the crossover regions stay as wide as at 1024 (43 Hz), at the top every bin can be one.
// Each path, for A and B:
//   1. FFT (periodic Hann).
//   2. Formants: the true envelope (Robel & Rodet 2005): cepstral smoothing (Cutoff = lifter quefrency)
//      repeated with max(spectrum, last envelope) until it lies on top of the peaks (within 2 dB).
//      The lifter is fixed in Hz, so on the octave axis it follows more detail the higher it goes.
//      Computed on the short path only; the long path reads it (same quefrency = same detail).
//   3. Harmonic content (A only): every local maximum that reaches within 15 dB of the envelope is a
//      peak; the bins out to the dips on either side are its region. Partials are evenly spaced in Hz,
//      so the regions crowd together toward the top: most of the cuts are in the high end.
//   4. Morph, QueMorph's formula, evaluated at each region's peak and applied to the whole region:
//        W(f) = ((1-r) + r meanA/envA(f)) * ((1-r) + r envB(f)/meanB)   (linear means over bins)
//      B gives its envelope only. A keeps every bin's phase and position, so nothing moves in pitch.
//      Auto level matches A's magnitude sum per path (+-12 dB, smoothed).
//   5. Harmonics / Noise: in each region, bins within 12 dB of its peak are the harmonic part, more
//      than 24 dB below are noise, linear in between.
// r = 0 gives A back (both paths sum to A through the crossover). Latency 8192 samples (ringN).
#pragma once
#include <juce_dsp/juce_dsp.h>
#include <vector>
#include <cmath>
#include <algorithm>

namespace slide {
constexpr int kOrderL = 11, kNL = 1 << kOrderL;   // lows window, the same at every Resolution
constexpr int kOrderS = 12, kNS = 1 << kOrderS;   // highs window (default Resolution)
constexpr int kOrderMax = 13, kN = 1 << kOrderMax; // biggest highs window = buffer = latency
constexpr int kHop = 512;                         // hop (a quarter of the smaller window)
constexpr float kRefHop = 1024.f;                 // per-frame smoothing below is set for this hop
constexpr int kGrid = 256;
constexpr float kGridLo = 30.f;
constexpr int kMarks = 8192;                      // region peaks sent to the display
constexpr float kXLo = 200.f, kXHi = 400.f;       // crossover between the paths
constexpr float kMarkSplit = 283.f;               // display: long path's peaks below, short path's above
}

struct SlideSnapshot {
    juce::SpinLock lock;
    float envA[slide::kGrid] {}, envB[slide::kGrid] {}, envM[slide::kGrid] {}; // natural log of amplitude
    float gridHz[slide::kGrid] {};
    float peakHz[slide::kMarks] {};   // A's region peaks
    int nPeaks = 0;
    float ratio = 0.f, presenceB = 0.f, cutoffMs = 0.f;
    bool fresh = false;
};

class SlideEngine {
public:
    struct Params {
        float ratio = 0.5f;          // 0..1
        float cutoffSamples = 64.f;  // lifter cutoff in quefrency samples
        float harmLevel = 1.f, noiseLevel = 1.f;
        float bGateDb = -70.f;       // B below this counts as silent -> output falls back to A
        bool soloA = false, soloB = false;
        float attackAms = 0.f, releaseAms = 0.f, attackBms = 0.f, releaseBms = 0.f; // per-bin followers, 0 = off
        double sampleRate = 44100.0;
    };

    // orderS = the highs window (2^orderS); the lows window is 2048 always; hop = a quarter of the
    // smaller one. Both are centred in a buffer of ringN (default 8192, at least the bigger window); latency() = that.
    void prepare(double sampleRate, int orderS = slide::kOrderS, int ringN = slide::kN) {
        using namespace slide;
        sr = sampleRate;
        nS = 1 << orderS; nL = std::max({ ringN, nS, kNL }); hopN = std::min(nS, kNL) / 4;
        // each path steps a quarter of its own window: the lows every 512 samples, the highs every nS / 4
        pl.every = kNL / 4 / hopN; ps.every = nS / 4 / hopN;
        setup(pl, kOrderL, (nL - kNL) / 2, (nL - kNL) / 2, true);
        setup(ps, orderS, (nL - nS) / 2, (nL - nS) / 2, false);
        {   // highs: minimum region width along the harmonic series (linear in Hz)
            const int k = std::max(0, orderS - 10);
            const float fTop = (float) std::min(20000.0, 0.5 * sr);
            for (int b = 0; b < ps.bins; ++b) {
                const float w = juce::jlimit(0.f, 1.f, ((float) b * ps.binHz - kXHi) / (fTop - kXHi));
                ps.minW[(size_t) b] = std::max(1, (int) std::lround(std::pow(2.f, (float) k * (1.f - w))));
            }
        }
        ringA.assign((size_t) nL, 0.f); ringB = ringA; outQ = ringA;
        fHi = (float) std::min(20000.0, 0.49 * sr);
        for (int g = 0; g < kGrid; ++g) gridHz[g] = kGridLo * std::pow(fHi / kGridLo, (float) g / (float) (kGrid - 1));
        reset();
    }

    void reset() {
        std::fill(ringA.begin(), ringA.end(), 0.f); std::fill(ringB.begin(), ringB.end(), 0.f);
        std::fill(outQ.begin(), outQ.end(), 0.f);
        inPos = outPos = hop = 0; frame = 0; presence = 0.f; smoothedCut = -1.f;
        pl.levelCorr = ps.levelCorr = 0.f;
        for (auto* s : { &pl.a, &pl.b, &ps.a, &ps.b }) std::fill(s->fol.begin(), s->fol.end(), 0.f);
    }

    float process(float a, float b, const Params& p, SlideSnapshot* snap) {
        using namespace slide;
        ringA[(size_t) inPos] = a; ringB[(size_t) inPos] = b; inPos = (inPos + 1) & (nL - 1);
        const float y = outQ[(size_t) outPos]; outQ[(size_t) outPos] = 0.f; outPos = (outPos + 1) & (nL - 1);
        if (++hop == hopN) { hop = 0; doFrame(p, snap); }
        return y;
    }

    int latency() const { return nL; }

    // for the tests: number of regions per path in the last frame
    int lastRegionsLong() const { return (int) pl.regPk.size(); }
    int lastRegionsShort() const { return (int) ps.regPk.size(); }
    // for the tests: region peaks of the last frame, in Hz, each path inside its own band
    void regionHz(std::vector<float>& out) const {
        out.clear();
        for (int k : pl.regPk) if (k * pl.binHz < slide::kMarkSplit) out.push_back(k * pl.binHz);
        for (int k : ps.regPk) if (k * ps.binHz >= slide::kMarkSplit) out.push_back(k * ps.binHz);
    }

private:
    // mag = raw |X| through the side's attack/release follower (ca = cr = 1: mag is raw)
    struct Spec { std::vector<float> spec, mag, logMag, env, raw, fol; float level = -120.f, ca = 1.f, cr = 1.f; };
    struct Path {
        int n = 0, bins = 0, ringOff = 0, outOff = 0; float norm = 1.f, binHz = 1.f;
        std::unique_ptr<juce::dsp::FFT> fft;
        std::vector<float> win, lifter, band, wBin, gain, harmW, cur, work;
        std::vector<int> peaks, regPk, minW; // raw peaks; one loudest peak per region; min region width
        Spec a, b;
        float levelCorr = 0.f, lg = 1.f, smoothC = 0.3f;
        int every = 1, hop = 1024;
    };

    static float lowWeight(float f) {
        using namespace slide;
        if (f <= kXLo) return 1.f;
        if (f >= kXHi) return 0.f;
        return 0.5f + 0.5f * std::cos(juce::MathConstants<float>::pi * std::log2(f / kXLo) / std::log2(kXHi / kXLo));
    }

    void setup(Path& P, int order, int ringOff, int outOff, bool low) {
        P.n = 1 << order; P.bins = P.n / 2 + 1; P.ringOff = ringOff; P.outOff = outOff;
        P.hop = hopN * P.every;
        P.norm = (float) P.hop / (0.375f * (float) P.n);   // Hann analysis x Hann synthesis
        P.smoothC = 1.f - std::pow(0.7f, (float) P.hop / slide::kRefHop); // 0.3 per 1024-sample hop, in time
        P.binHz = (float) (sr / P.n);
        P.fft = std::make_unique<juce::dsp::FFT>(order);
        P.win.resize((size_t) P.n);
        for (int i = 0; i < P.n; ++i) P.win[(size_t) i] = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * (float) i / (float) P.n);
        P.lifter.assign((size_t) P.bins, 0.f); P.band.resize((size_t) P.bins);
        for (int k = 0; k < P.bins; ++k) { const float w = lowWeight((float) k * P.binHz); P.band[(size_t) k] = low ? w : 1.f - w; }
        P.wBin.assign((size_t) P.bins, 1.f); P.gain = P.wBin; P.harmW.assign((size_t) P.bins, 0.f); P.cur = P.harmW;
        P.work.assign((size_t) (2 * P.n), 0.f);
        P.peaks.clear(); P.peaks.reserve((size_t) P.bins); P.regPk.clear(); P.regPk.reserve((size_t) P.bins);
        P.minW.assign((size_t) P.bins, 1);
        for (auto* s : { &P.a, &P.b }) {
            s->spec.assign((size_t) (2 * P.n), 0.f);
            s->mag.assign((size_t) P.bins, 0.f); s->logMag = s->mag; s->env = s->mag; s->raw = s->mag; s->fol = s->mag;
        }
    }

    // cepstral smoothing of P.cur into out
    void smooth(Path& P, std::vector<float>& out) {
        std::fill(P.work.begin(), P.work.end(), 0.f);
        for (int k = 0; k < P.bins; ++k) P.work[(size_t) (2 * k)] = P.cur[(size_t) k];
        P.fft->performRealOnlyInverseTransform(P.work.data());
        for (int m = 0; m < P.n; ++m) P.work[(size_t) m] *= P.lifter[(size_t) (m <= P.n / 2 ? m : P.n - m)];
        std::fill(P.work.begin() + P.n, P.work.end(), 0.f);
        P.fft->performRealOnlyForwardTransform(P.work.data(), true);
        for (int k = 0; k < P.bins; ++k) out[(size_t) k] = P.work[(size_t) (2 * k)];
    }

    void analyse(Path& P, Spec& s, const std::vector<float>& ring, const Path* envFrom = nullptr, const Spec* envSpec = nullptr) {
        using namespace slide;
        float energy = 0.f;
        for (int i = 0; i < P.n; ++i) {
            const float v = ring[(size_t) ((inPos + P.ringOff + i) & (nL - 1))] * P.win[(size_t) i];
            s.spec[(size_t) i] = v; energy += v * v;
        }
        std::fill(s.spec.begin() + P.n, s.spec.end(), 0.f);
        P.fft->performRealOnlyForwardTransform(s.spec.data(), true);
        const float sc = 4.f / (float) P.n; // sine of amplitude a -> a
        for (int k = 0; k < P.bins; ++k) {
            const float re = s.spec[(size_t) (2 * k)], im = s.spec[(size_t) (2 * k + 1)];
            const float m0 = sc * std::sqrt(re * re + im * im);
            float& v = s.fol[(size_t) k];
            v += (m0 > v ? s.ca : s.cr) * (m0 - v); // attack / release per bin (MMorph)
            s.raw[(size_t) k] = m0; s.mag[(size_t) k] = v;
            s.logMag[(size_t) k] = std::log(v + 1.0e-9f);
        }
        s.level = 10.f * std::log10(energy / (0.375f * (float) P.n) + 1.0e-12f);
        if (envFrom != nullptr) { // same lifter quefrency = same envelope detail: take it from the short path
            for (int k = 0; k < P.bins; ++k) s.env[(size_t) k] = at(*envFrom, envSpec->env, (float) k * P.binHz);
            return;
        }

        // true envelope: smooth, lift the spectrum to the envelope where it lies below, repeat
        constexpr int kIter = 12;
        const float kTol = 2.f * std::log(10.f) / 20.f; // 2 dB
        std::copy(s.logMag.begin(), s.logMag.end(), P.cur.begin());
        for (int it = 0; it < kIter; ++it) {
            smooth(P, s.env);
            float over = 0.f;
            for (int k = 1; k < P.bins - 1; ++k) over = std::max(over, s.logMag[(size_t) k] - s.env[(size_t) k]);
            if (over < kTol) break;
            for (int k = 0; k < P.bins; ++k) P.cur[(size_t) k] = std::max(P.cur[(size_t) k], s.env[(size_t) k]);
        }
    }

    // regions of A, W at each region's peak, A's spectrum reshaped and overlap-added
    void morphPath(Path& P, float r, float rb, const Params& p) {
        using namespace slide;
        const auto& A = P.a; const auto& B = P.b;
        double meanA = 0.0, meanB = 0.0; float maxA = 0.f;
        for (int k = 0; k < P.bins; ++k) {
            const float ea = std::exp(A.env[(size_t) k]);
            meanA += ea; maxA = std::max(maxA, ea); meanB += std::exp(B.env[(size_t) k]);
        }
        meanA /= P.bins; meanB /= P.bins;
        const float floorA = maxA * 1.0e-3f + 1.0e-12f;
        const float rB = meanB > 1.0e-8 ? rb : 0.f;
        for (int k = 0; k < P.bins; ++k) {
            const float wa = (1.f - r) + r * (float) meanA / std::max(std::exp(A.env[(size_t) k]), floorA);
            const float wb = rB > 0.f ? (1.f - rB) + rB * std::exp(B.env[(size_t) k]) / (float) meanB : 1.f;
            P.wBin[(size_t) k] = wa * wb;
        }

        // peaks: local maxima reaching within 15 dB of the envelope
        const float kReach = 15.f * std::log(10.f) / 20.f;
        P.peaks.clear();
        for (int k = 1; k < P.bins - 1; ++k) {
            const float m = A.mag[(size_t) k];
            if (m > A.mag[(size_t) (k - 1)] && m >= A.mag[(size_t) (k + 1)] && m > 1.0e-7f
                && A.logMag[(size_t) k] >= A.env[(size_t) k] - kReach) P.peaks.push_back(k);
        }
        const float k24 = 24.f * std::log(10.f) / 20.f, k12 = 12.f * std::log(10.f) / 20.f;
        if (P.peaks.empty()) {
            P.regPk.clear();
            std::copy(P.wBin.begin(), P.wBin.end(), P.gain.begin());
            std::fill(P.harmW.begin(), P.harmW.end(), 0.f);
        } else {
            // cut at the dip between neighbouring peaks; a cut that would leave a region narrower than
            // minW (at its loudest peak) is skipped, so neighbours merge. The merged region takes the
            // morph gain of its loudest peak; harmonic / noise weights stay per peak.
            P.regPk.clear();
            const int np = (int) P.peaks.size();
            int lo = 0, i = 0;
            while (i < np) {
                int best = P.peaks[(size_t) i], j = i, hi = P.bins - 1, sub = lo;
                for (;;) {
                    const int pk = P.peaks[(size_t) j];
                    if (A.mag[(size_t) pk] > A.mag[(size_t) best]) best = pk;
                    int cut = P.bins - 1;
                    if (j + 1 < np) {
                        const int nx = P.peaks[(size_t) (j + 1)];
                        cut = pk + 1;
                        for (int k = pk + 1; k < nx; ++k) if (A.mag[(size_t) k] < A.mag[(size_t) cut]) cut = k;
                    }
                    const float top = A.logMag[(size_t) pk];
                    for (int k = sub; k <= cut; ++k)
                        P.harmW[(size_t) k] = juce::jlimit(0.f, 1.f, (A.logMag[(size_t) k] - (top - k24)) / k12);
                    sub = cut + 1; hi = cut;
                    if (j + 1 >= np || cut - lo + 1 >= P.minW[(size_t) best]) break;
                    ++j;
                }
                const float G = P.wBin[(size_t) best];
                for (int k = lo; k <= hi; ++k) P.gain[(size_t) k] = G;
                P.regPk.push_back(best);
                lo = hi + 1; i = j + 1;
            }
        }

        // auto level over this path's band (from the morph gain only, so Harmonics / Noise stay as set)
        double sumA = 0.0, sumO = 0.0;
        for (int k = 0; k < P.bins; ++k) {
            const double m = (double) A.mag[(size_t) k] * P.band[(size_t) k];
            sumA += m; sumO += m * P.gain[(size_t) k];
        }
        const float corr = (sumO < 1.0e-9 || sumA < 1.0e-9) ? 0.f : juce::jlimit(-12.f, 12.f, (float) (20.0 * std::log10(sumA / sumO)));
        P.levelCorr += P.smoothC * (corr - P.levelCorr);
        P.lg = std::pow(10.f, P.levelCorr / 20.f);

        const bool folA = A.ca < 1.f || A.cr < 1.f;
        for (int k = 0; k < P.bins; ++k) {
            const float hw = P.harmW[(size_t) k];
            // A's own attack / release reaches the output: its bins carry the followed level (max +-24 dB)
            const float fa = folA ? juce::jlimit(0.0625f, 16.f, A.mag[(size_t) k] / std::max(A.raw[(size_t) k], 1.0e-9f)) : 1.f;
            const float s = fa * P.band[(size_t) k] * P.gain[(size_t) k] * P.lg * (p.harmLevel * hw + p.noiseLevel * (1.f - hw));
            P.work[(size_t) (2 * k)] = A.spec[(size_t) (2 * k)] * s;
            P.work[(size_t) (2 * k + 1)] = A.spec[(size_t) (2 * k + 1)] * s;
        }
        std::fill(P.work.begin() + 2 * P.bins, P.work.end(), 0.f);
        P.fft->performRealOnlyInverseTransform(P.work.data());
        for (int i = 0; i < P.n; ++i)
            outQ[(size_t) ((outPos + P.outOff + i) & (nL - 1))] += P.work[(size_t) i] * P.win[(size_t) i] * P.norm;
    }

    // value of a per-bin curve of path P at frequency f
    static float at(const Path& P, const std::vector<float>& v, float f) {
        const float pos = juce::jlimit(0.f, (float) (P.bins - 1), f / P.binHz);
        const int i0 = std::min((int) pos, P.bins - 2);
        return v[(size_t) i0] + (v[(size_t) (i0 + 1)] - v[(size_t) i0]) * (pos - (float) i0);
    }

    void doFrame(const Params& p, SlideSnapshot* snap) {
        using namespace slide;
        const bool runS = frame % ps.every == 0, runL = frame % pl.every == 0;
        frame = (frame + 1) % (ps.every * pl.every);
        if (!runS && !runL) return;
        if (runS) {
            // lifter (raised-cosine taper over the last quarter, as in QueMorph); same quefrency on both paths
            const float nc = juce::jlimit(2.f, (float) (nS / 2 - 2), p.cutoffSamples);
            smoothedCut = smoothedCut < 0.f ? nc : smoothedCut + ps.smoothC * (nc - smoothedCut);
            const float taper = std::max(1.f, 0.25f * smoothedCut), start = smoothedCut - taper;
            for (auto* P : { &pl, &ps })
                for (int m = 0; m < P->bins; ++m) {
                    const float fm = (float) m;
                    P->lifter[(size_t) m] = fm <= start ? 1.f : fm >= smoothedCut ? 0.f
                                          : 0.5f + 0.5f * std::cos(juce::MathConstants<float>::pi * (fm - start) / taper);
                }

        }
        for (auto* P : { &ps, &pl }) {
            const float hopMs = (float) (1000.0 * P->hop / sr);
            auto coef = [hopMs] (float ms) { return ms > 0.f ? 1.f - std::exp(-hopMs / ms) : 1.f; };
            P->a.ca = coef(p.attackAms); P->a.cr = coef(p.releaseAms);
            P->b.ca = coef(p.attackBms); P->b.cr = coef(p.releaseBms);
        }
        if (runS) {
            analyse(ps, ps.a, ringA); analyse(ps, ps.b, ringB);
            presence += ps.smoothC * ((ps.b.level > p.bGateDb ? 1.f : 0.f) - presence);
        }
        if (runL) { analyse(pl, pl.a, ringA, &ps, &ps.a); analyse(pl, pl.b, ringB, &ps, &ps.b); }
        float r = juce::jlimit(0.f, 1.f, p.ratio) * presence;
        if (p.soloA) r = 0.f; else if (p.soloB) r = 1.f;
        if (runL) morphPath(pl, r, r, p);
        if (runS) morphPath(ps, r, r, p);
        if (!runS) return; // the display follows the highs' frames

        if (snap != nullptr) {
            const juce::SpinLock::ScopedTryLockType sl(snap->lock);
            if (sl.isLocked()) {
                for (int g = 0; g < kGrid; ++g) {
                    const float f = gridHz[g], w = lowWeight(f);
                    auto mix = [&] (float lo, float hi) { return w * lo + (1.f - w) * hi; };
                    snap->envA[g] = mix(at(pl, pl.a.env, f), at(ps, ps.a.env, f));
                    snap->envB[g] = mix(at(pl, pl.b.env, f), at(ps, ps.b.env, f));
                    snap->envM[g] = snap->envA[g] + mix(std::log(at(pl, pl.wBin, f) * pl.lg + 1.0e-12f), std::log(at(ps, ps.wBin, f) * ps.lg + 1.0e-12f));
                    snap->gridHz[g] = f;
                }
                int n = 0;
                for (int k : pl.regPk) if (k * pl.binHz < kMarkSplit && n < kMarks) snap->peakHz[n++] = k * pl.binHz;
                for (int k : ps.regPk) if (k * ps.binHz >= kMarkSplit && n < kMarks) snap->peakHz[n++] = k * ps.binHz;
                snap->nPeaks = n;
                snap->ratio = r; snap->presenceB = presence;
                snap->cutoffMs = (float) (smoothedCut * 1000.0 / sr);
                snap->fresh = true;
            }
        }
    }

    double sr = 44100.0;
    int nL = slide::kN, nS = slide::kNS, hopN = slide::kHop, frame = 0;
    float fHi = 20000.f;
    Path pl, ps;
    std::vector<float> ringA, ringB, outQ;
    float gridHz[slide::kGrid] {};
    float presence = 0.f, smoothedCut = -1.f;
    int inPos = 0, outPos = 0, hop = 0;
};

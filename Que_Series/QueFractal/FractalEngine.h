// QueFractal — cepstral fractal filter (Liberated Waveforms)
//
// One channel (the plugin feeds it Mid). STFT with a periodic Hann window, hop N/4,
// overlap-add scaled by 2/3, latency exactly N. Analysis is Quefrency's:
//   L = log|FFT(x)|, c = IFFT(L), f0 from the cepstral peak (60 Hz .. 1 kHz, voiced only),
//   envelope E = FFT(c * lifter) with the lifter cut below the pitch period = "the filter shape".
//
// Shape table S(t), t in [0,1): the envelope from 0 .. fTop squeezed into one harmonic gap,
// normalised to its peak (so S <= 1), then bent by Shape: s(t) = 1 + shape * (S(t) - 1).
//
// Fractal layer (additive, new partials that were not in the input):
//   every harmonic k (frequency and level read from the spectral peak near k*f0) is copied to
//   k-th harmonic * Spread^n for n = 1 .. Recursions: the whole harmonic series multiplied up the
//   spectrum, and that copy multiplied again. A copy keeps its source harmonic's level (the filter
//   shape stretches with it); Shape 0 makes the copies flat. Each recursion gets equal power, and
//   the layer together is as loud as the input's harmonics at Amount 100 %.
//
// Filter stage (on the input itself): target T(f)^2 = mean over n = 0 .. Recursions of E(f / Spread^n)^2,
//   the envelope plus its copies stretched up by Spread^n at the original's gain. Gain G = T / E,
//   limited to -60 .. +30 dB, applied as G^filter, then the frame is brought back to its loudness.
//
// Amount 0 and Filter 0 -> output equals input delayed by N.
//
// Partials are complex rotators, frequency constant per hop, amplitude ramped linearly.
// Each partial has a key (harmonic, path of j's); the block at output time t ramps from the
// frame centred at the block start to the frame centred at its end (frames i-2 -> i-1),
// so the layer lines up with the delayed input. New keys fade in, vanished keys fade out.
//
// juce::dsp::FFT: forward is unscaled, inverse is scaled by 1/N (vDSP backend on macOS).
#pragma once
#include <juce_dsp/juce_dsp.h>
#include <vector>
#include <cmath>
#include <algorithm>
#include <cstdint>

struct FractalSnapshot {
    juce::SpinLock lock;
    std::vector<float> logMag, env, freq, amp;
    int bins = 0, count = 0, harmonics = 0;
    double sampleRate = 48000.0;
    float f0 = 0.f, binHz = 0.f;
    bool fresh = false;
    void allocate(int maxBins, int maxPartials) {
        logMag.assign((size_t) maxBins, 0.f); env = logMag;
        freq.assign((size_t) maxPartials, 0.f); amp = freq;
    }
};

class FractalEngine {
public:
    struct Params {
        float spread = 3.f;     // 1.5 .. 8, gap is split into 1/spread steps
        int recursions = 2;     // 1 .. kMaxRecursions
        float amount = 0.5f;    // 0 .. 1, level of each copy relative to its parent
        float shape = 1.f;      // 0 .. 1, how much the copies follow the filter shape
        float filter = 0.f;     // 0 .. 1, fractal filter on the input itself
        int maxPartials = 2048;
        double sampleRate = 48000.0;
    };
    static constexpr int kMaxRecursions = 6, kShapeRes = 512, kGenCap = 32768, kMaxPartials = 4096;

    void prepare(int fftOrder) {
        order = fftOrder; N = 1 << order; H = N / 4; bins = N / 2 + 1;
        fft = std::make_unique<juce::dsp::FFT>(order);
        win.resize((size_t) N);
        for (int i = 0; i < N; ++i)
            win[(size_t) i] = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * (float) i / (float) N);
        inRing.assign((size_t) N, 0.f); outQ.assign((size_t) N, 0.f);
        spec.assign((size_t) (2 * N), 0.f); work.assign((size_t) (2 * N), 0.f);
        ceps.assign((size_t) N, 0.f); ce.assign((size_t) N, 0.f);
        logMag.assign((size_t) bins, 0.f); env.assign((size_t) bins, 0.f);
        shapeT.assign((size_t) kShapeRes + 1, 1.f); logShapeT = shapeT;
        layer.assign((size_t) H, 0.f);
        for (auto* v : { &listA, &listB, &listNew }) { v->clear(); v->reserve((size_t) kGenCap); }
        state.reserve((size_t) kMaxPartials * 2); newState.reserve((size_t) kMaxPartials * 2);
        const size_t cap = (size_t) kMaxPartials * 2;
        oKey.resize(cap); oRe.resize(cap); oIm.resize(cap); oWr.resize(cap); oWi.resize(cap); oA.resize(cap); oDa.resize(cap); oKeep.resize(cap);
        reset();
    }

    void reset() {
        std::fill(inRing.begin(), inRing.end(), 0.f);
        std::fill(outQ.begin(), outQ.end(), 0.f);
        std::fill(layer.begin(), layer.end(), 0.f);
        listA.clear(); listB.clear(); listNew.clear(); state.clear();
        inPos = outPos = hop = 0; f0 = 0.f; lastCount = 0;
    }

    int size() const { return N; }
    int partialCount() const { return lastCount; }

    // returns the (filtered) input delayed by N; `added` gets only the new fractal partials
    float process(float x, const Params& p, FractalSnapshot* snap, float& added) {
        inRing[(size_t) inPos] = x; inPos = (inPos + 1) & (N - 1);
        const float y = outQ[(size_t) outPos];
        added = layer[(size_t) hop];
        outQ[(size_t) outPos] = 0.f; outPos = (outPos + 1) & (N - 1);
        if (++hop == H) { hop = 0; doFrame(p, snap); }
        return y;
    }

private:
    struct Partial { uint64_t key; float f, a; };
    struct Osc { uint64_t key; float re, im; };

    void doFrame(const Params& p, FractalSnapshot* snap) {
        const double sr = p.sampleRate;
        const float binHz = (float) (sr / N);
        const float R = juce::jlimit(1.05f, 8.f, p.spread);
        const int depth = juce::jlimit(1, kMaxRecursions, p.recursions);

        // 1. analysis
        for (int i = 0; i < N; ++i) spec[(size_t) i] = inRing[(size_t) ((inPos + i) & (N - 1))] * win[(size_t) i];
        std::fill(spec.begin() + N, spec.end(), 0.f);
        fft->performRealOnlyForwardTransform(spec.data(), true);
        for (int k = 0; k < bins; ++k) {
            const float re = spec[(size_t) (2 * k)], im = spec[(size_t) (2 * k + 1)];
            logMag[(size_t) k] = std::log(std::sqrt(re * re + im * im) + 1.0e-9f);
        }
        std::fill(work.begin(), work.end(), 0.f);
        for (int k = 0; k < bins; ++k) work[(size_t) (2 * k)] = logMag[(size_t) k];
        fft->performRealOnlyInverseTransform(work.data());
        std::copy(work.begin(), work.begin() + N, ceps.begin());

        // 2. pitch from the cepstral peak, parabolic refinement
        const int qMin = std::max(2, (int) (sr / 1000.0)), qMax = std::min(N / 2 - 2, (int) (sr / 60.0));
        int best = qMin;
        for (int n = qMin + 1; n <= qMax; ++n) if (ceps[(size_t) n] > ceps[(size_t) best]) best = n;
        const bool voiced = ceps[(size_t) best] > kVoicing;
        f0 = 0.f;
        if (voiced) {
            const float ym = ceps[(size_t) (best - 1)], y0 = ceps[(size_t) best], yp = ceps[(size_t) (best + 1)];
            const float den = ym - 2.f * y0 + yp;
            const float d = std::abs(den) > 1.0e-9f ? juce::jlimit(-0.5f, 0.5f, 0.5f * (ym - yp) / den) : 0.f;
            f0 = (float) (sr / ((float) best + d));
        }

        // 3. envelope ("the filter shape") and its table squeezed into one gap
        const float fTop = (float) std::min(16000.0, 0.45 * sr);
        const float topBin = fTop / binHz;
        if (voiced) {
            const float cut = std::max(4.f, 0.7f * (float) best), taper = std::max(1.f, 0.25f * cut), start = cut - taper;
            for (int n = 0; n < N; ++n) {
                const float m = (float) (n <= N / 2 ? n : N - n);
                const float w = m <= start ? 1.f : m >= cut ? 0.f
                              : 0.5f + 0.5f * std::cos(juce::MathConstants<float>::pi * (m - start) / taper);
                ce[(size_t) n] = ceps[(size_t) n] * w;
            }
            std::copy(ce.begin(), ce.end(), work.begin());
            std::fill(work.begin() + N, work.end(), 0.f);
            fft->performRealOnlyForwardTransform(work.data(), true);
            float maxE = -1.0e9f;
            for (int k = 0; k < bins; ++k) {
                env[(size_t) k] = work[(size_t) (2 * k)];
                if (k >= 1 && (float) k <= topBin) maxE = std::max(maxE, env[(size_t) k]);
            }
            const float shp = juce::jlimit(0.f, 1.f, p.shape);
            for (int i = 0; i <= kShapeRes; ++i) {
                const float src = std::max(1.f, topBin * (float) i / (float) kShapeRes);
                const int i0 = std::min((int) src, bins - 2);
                const float e = env[(size_t) i0] + (env[(size_t) (i0 + 1)] - env[(size_t) i0]) * (src - (float) i0);
                const float S = std::exp(std::min(0.f, e - maxE));
                const float s = 1.f + shp * (S - 1.f);
                shapeT[(size_t) i] = s;
                logShapeT[(size_t) i] = std::log(std::max(1.0e-6f, s));
            }
        }

        // 4. filter stage on the input, then resynthesis + overlap-add (gain 1 = transparent)
        bool filtered = false;
        if (voiced && p.filter > 1.0e-4f) {
            // target shape = the envelope plus its copies stretched by Spread^n (n = 1 .. Recursions),
            // each copy at the original's gain (power sum); the input is pushed toward it, so above the
            // original's top the stretched copies keep the filter going instead of cutting off
            float inv[kMaxRecursions + 1];
            inv[0] = 1.f;
            for (int n = 1; n <= depth; ++n) inv[n] = inv[n - 1] / R;
            const float normLn = 0.5f * std::log((float) (depth + 1));
            constexpr float lgMax = 3.4538776f, lgMin = -6.9077553f; // +30 dB, -60 dB
            for (int k = 0; k < bins; ++k) {
                float sum = 0.f;
                const float e0 = env[(size_t) k];
                for (int n = 0; n <= depth; ++n) {
                    const float src = (float) k * inv[n];
                    const int i0 = std::min((int) src, bins - 2);
                    const float e = env[(size_t) i0] + (env[(size_t) (i0 + 1)] - env[(size_t) i0]) * (src - (float) i0);
                    sum += std::exp(std::min(20.f, 2.f * (e - e0)));
                }
                const float lg = juce::jlimit(lgMin, lgMax, 0.5f * std::log(sum) - normLn);
                const float g = std::exp(p.filter * lg);
                const float re = spec[(size_t) (2 * k)], im = spec[(size_t) (2 * k + 1)];
                spec[(size_t) (2 * k)] = re * g; spec[(size_t) (2 * k + 1)] = im * g;
            }
            filtered = true;
        }
        fft->performRealOnlyInverseTransform(spec.data());
        constexpr float norm = 2.f / 3.f;
        if (filtered) {
            // bring the frame back to the loudness
            // the untouched frame would have after the synthesis window (measured there, so energy the
            // sharp filter smears toward the frame edges is counted the way it comes out)
            double pRef = 0.0, pOut = 0.0;
            for (int i = 0; i < N; ++i) {
                const float w = win[(size_t) i], xr = inRing[(size_t) ((inPos + i) & (N - 1))] * w * w, yo = spec[(size_t) i] * w;
                pRef += (double) xr * xr; pOut += (double) yo * yo;
            }
            const float makeup = pOut > 1.0e-20 ? (float) std::min(1000.0, std::sqrt(pRef / pOut)) : 1.f;
            for (int i = 0; i < N; ++i) spec[(size_t) i] *= makeup;
        }
        for (int i = 0; i < N; ++i) outQ[(size_t) ((outPos + i) & (N - 1))] += spec[(size_t) i] * win[(size_t) i] * norm;

        // 5. this frame's partial list
        listNew.clear();
        int harmonics = 0;
        if (voiced && p.amount > 1.0e-4f) {
            const float amount = juce::jlimit(0.f, 1.f, p.amount);
            float maxA = 0.f;
            struct H_ { float f, a; };
            H_ hs[512];
            for (int k = 1; k < 512 && (float) k * f0 < fTop; ++k) {
                const float c = (float) k * f0 / binHz, half = 0.3f * f0 / binHz;
                const int lo = juce::jlimit(1, bins - 2, (int) std::floor(c - half)), hi = juce::jlimit(1, bins - 2, (int) std::ceil(c + half));
                int b = lo;
                for (int i = lo + 1; i <= hi; ++i) if (logMag[(size_t) i] > logMag[(size_t) b]) b = i;
                const float ym = logMag[(size_t) (b - 1)], y0 = logMag[(size_t) b], yp = logMag[(size_t) (b + 1)];
                const float den = ym - 2.f * y0 + yp;
                const float d = std::abs(den) > 1.0e-9f ? juce::jlimit(-0.5f, 0.5f, 0.5f * (ym - yp) / den) : 0.f;
                const float a = std::exp(y0 - 0.25f * (ym - yp) * d) * 4.f / (float) N;
                hs[k] = { ((float) b + d) * binHz, a };
                maxA = std::max(maxA, a);
                harmonics = k;
            }
            // layer n = every harmonic multiplied by Spread^n (n = 1 .. Recursions): the whole harmonic
            // series copied up the spectrum, each copy copied again. A copy keeps the level of the
            // harmonic it came from, so the filter shape is stretched along with it; Shape 0 = flat copies.
            double pH = 0.0, lnSum = 0.0;
            for (int k = 1; k <= harmonics; ++k) { pH += (double) hs[k].a * hs[k].a; lnSum += std::log((double) hs[k].a + 1.0e-12); }
            const float lnMean = harmonics > 0 ? (float) (lnSum / harmonics) : 0.f;
            const float shape = juce::jlimit(0.f, 1.f, p.shape), floorA = std::max(1.0e-7f, maxA * 1.0e-5f);
            float mult = 1.f;
            for (int n = 1; n <= depth; ++n) {
                mult *= R;
                const size_t first = listNew.size();
                double pL = 0.0;
                for (int k = 1; k <= harmonics; ++k) {
                    const float fc = hs[k].f * mult;
                    if (fc >= fTop) break;
                    const float ac = std::exp(shape * std::log(hs[k].a + 1.0e-12f) + (1.f - shape) * lnMean);
                    if (ac < floorA) continue;
                    listNew.push_back({ ((uint64_t) n << 40) | (uint64_t) k, fc, ac });
                    pL += (double) ac * ac;
                }
                // every recursion as loud as the others, also when part of it lands above the top
                if (pL > 1.0e-30) {
                    const float g = (float) std::sqrt(pH / ((double) depth * pL));
                    for (size_t i = first; i < listNew.size(); ++i) listNew[i].a *= g;
                }
            }
            const size_t cap = (size_t) juce::jlimit(1, kMaxPartials, p.maxPartials);
            if (listNew.size() > cap) {
                std::nth_element(listNew.begin(), listNew.begin() + (long) cap, listNew.end(),
                                 [] (const Partial& x, const Partial& y) { return x.a > y.a; });
                listNew.resize(cap);
                std::sort(listNew.begin(), listNew.end(), [] (const Partial& x, const Partial& y) { return x.key < y.key; });
            }
            // loudness match: all added partials together = the input's harmonics x amount
            double pC = 0.0;
            for (auto& c : listNew) pC += (double) c.a * c.a;
            if (pC > 1.0e-30) {
                const float g = amount * (float) std::sqrt(pH / pC);
                for (auto& c : listNew) c.a *= g;
            }
        }

        // 6. render the next hop of the layer: frame i-2 -> frame i-1
        render(sr);
        std::swap(listA, listB);
        std::swap(listB, listNew);

        if (snap != nullptr) {
            const juce::SpinLock::ScopedTryLockType sl(snap->lock);
            if (sl.isLocked() && (int) snap->logMag.size() >= bins) {
                std::copy(logMag.begin(), logMag.end(), snap->logMag.begin());
                if (voiced) std::copy(env.begin(), env.end(), snap->env.begin());
                else std::fill(snap->env.begin(), snap->env.begin() + bins, -20.f);
                const int n = std::min((int) listB.size(), (int) snap->freq.size());
                for (int i = 0; i < n; ++i) { snap->freq[(size_t) i] = listB[(size_t) i].f; snap->amp[(size_t) i] = listB[(size_t) i].a; }
                snap->count = n; snap->harmonics = harmonics;
                snap->bins = bins; snap->sampleRate = sr; snap->binHz = binHz; snap->f0 = f0;
                snap->fresh = true;
            }
        }
    }

    static float lookup(const std::vector<float>& t, float x) { // x in [0,1]
        const float s = juce::jlimit(0.f, 1.f, x) * (float) kShapeRes;
        const int i = std::min((int) s, kShapeRes - 1);
        return t[(size_t) i] + (t[(size_t) (i + 1)] - t[(size_t) i]) * (s - (float) i);
    }

    void render(double sr) {
        std::fill(layer.begin(), layer.end(), 0.f);
        // merge listA (start), listB (end) and the rotor state, all sorted by key
        size_t ia = 0, ib = 0, is = 0; int n = 0;
        const float twoPiOverSr = (float) (juce::MathConstants<double>::twoPi / sr), invH = 1.f / (float) H;
        const int cap = (int) oKey.size();
        while ((ia < listA.size() || ib < listB.size()) && n < cap) {
            uint64_t key; float a0 = 0.f, a1 = 0.f, f;
            const bool takeA = ia < listA.size() && (ib >= listB.size() || listA[ia].key <= listB[ib].key);
            const bool takeB = ib < listB.size() && (ia >= listA.size() || listB[ib].key <= listA[ia].key);
            if (takeA && takeB) { key = listA[ia].key; a0 = listA[ia].a; a1 = listB[ib].a; f = 0.5f * (listA[ia].f + listB[ib].f); ++ia; ++ib; }
            else if (takeA) { key = listA[ia].key; a0 = listA[ia].a; f = listA[ia].f; ++ia; }
            else { key = listB[ib].key; a1 = listB[ib].a; f = listB[ib].f; ++ib; }
            while (is < state.size() && state[is].key < key) ++is;
            float re, im;
            if (is < state.size() && state[is].key == key) { re = state[is].re; im = state[is].im; }
            else { // fresh partial: phase from the key, so the sum is not one big in-phase spike
                const double ph = std::fmod((double) (key * 0x9E3779B97F4A7C15ull >> 11) * 0x1.0p-53, 1.0) * juce::MathConstants<double>::twoPi;
                re = (float) std::cos(ph); im = (float) std::sin(ph);
            }
            const float w = f * twoPiOverSr;
            oKey[(size_t) n] = key; oRe[(size_t) n] = re; oIm[(size_t) n] = im;
            oWr[(size_t) n] = std::cos(w); oWi[(size_t) n] = std::sin(w);
            oA[(size_t) n] = a0; oDa[(size_t) n] = (a1 - a0) * invH; oKeep[(size_t) n] = a1 > 0.f ? 1 : 0;
            ++n;
        }
        // 8 partials per pass so the lane loop vectorises
        constexpr int L = 8;
        for (int base = 0; base < n; base += L) {
            float zr[L], zi[L], wr[L], wi[L], a[L], da[L], prod[L];
            for (int l = 0; l < L; ++l) {
                const int o = base + l;
                const bool on = o < n;
                zr[l] = on ? oRe[(size_t) o] : 0.f; zi[l] = on ? oIm[(size_t) o] : 0.f;
                wr[l] = on ? oWr[(size_t) o] : 1.f; wi[l] = on ? oWi[(size_t) o] : 0.f;
                a[l] = on ? oA[(size_t) o] : 0.f; da[l] = on ? oDa[(size_t) o] : 0.f;
            }
            for (int t = 0; t < H; ++t) {
                for (int l = 0; l < L; ++l) {
                    prod[l] = a[l] * zr[l];
                    const float nr = zr[l] * wr[l] - zi[l] * wi[l];
                    zi[l] = zr[l] * wi[l] + zi[l] * wr[l];
                    zr[l] = nr;
                    a[l] += da[l];
                }
                layer[(size_t) t] += ((prod[0] + prod[1]) + (prod[2] + prod[3])) + ((prod[4] + prod[5]) + (prod[6] + prod[7]));
            }
            for (int l = 0; l < L && base + l < n; ++l) {
                const float m = 1.f / std::sqrt(zr[l] * zr[l] + zi[l] * zi[l] + 1.0e-20f);
                oRe[(size_t) (base + l)] = zr[l] * m; oIm[(size_t) (base + l)] = zi[l] * m;
            }
        }
        newState.clear();
        for (int o = 0; o < n; ++o)
            if (oKeep[(size_t) o]) newState.push_back({ oKey[(size_t) o], oRe[(size_t) o], oIm[(size_t) o] });
        std::swap(state, newState);
        lastCount = n;
    }

    static constexpr float kVoicing = 0.06f;
    int order = 12, N = 4096, H = 1024, bins = 2049;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> win, inRing, outQ, spec, work, ceps, ce, logMag, env, shapeT, logShapeT, layer;
    std::vector<Partial> listA, listB, listNew;
    std::vector<Osc> state, newState;
    std::vector<uint64_t> oKey;
    std::vector<float> oRe, oIm, oWr, oWi, oA, oDa;
    std::vector<uint8_t> oKeep;
    int inPos = 0, outPos = 0, hop = 0, lastCount = 0;
    float f0 = 0.f;
};
